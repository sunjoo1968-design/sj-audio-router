#include <QLocalSocket>
#include <QLocalServer>
#include "meter.hpp"
#include "output.hpp"
#include <QtWidgets/QtWidgets>
#include <map>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <set>
OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void) { return "SJ-Audio Router " SJ_VERSION " | SunjooAn"; }
MODULE_EXPORT const char *obs_module_author(void) { return "SunjooAn"; }
static_assert(LIBOBS_API_MAJOR_VER == 33);
namespace {
constexpr auto fid = "sj_audio_router_send";
constexpr const char *keys[] = {"monitor", "pa", "aux", "aux2"};
constexpr const char *names[] = {"모니터", "PA", "AUX A", "AUX B"};
constexpr auto title = "SJ-Audio Router";
constexpr auto credit = "SunjooAn  ·  v" SJ_VERSION;
constexpr int N = 4;
constexpr int firstFilterOutput = 1; // Hide only the monitor controls in filter properties.
QByteArray onKey(int i) { return QByteArray(keys[i]) + "_on"; }
QByteArray deviceKey(int i) { return QByteArray(keys[i]) + "_device"; }
void migrateRoutes(obs_data_t *d) {
    for (int i = 0; i < N; i++) {
        if (obs_data_has_user_value(d, onKey(i)))
            continue;
        bool active = obs_data_has_user_value(d, keys[i]) && obs_data_get_int(d, keys[i]) > 0;
        obs_data_set_bool(d, onKey(i), active);
        if (!active) {
            auto old = obs_data_get_int(d, QByteArray(keys[i]) + "_previous");
            obs_data_set_int(d, keys[i], old > 0 && old <= 100 ? old : 100);
        }
    }
}
bool refreshRouteCard(obs_properties_t *props, obs_property_t *prop, obs_data_t *data) {
    while (auto parent = obs_properties_get_parent(props))
        props = parent;
    for (int i = firstFilterOutput; i < N; i++) {
        if (onKey(i) != obs_property_name(prop))
            continue;
        bool enabled = obs_data_get_bool(data, onKey(i));
        auto level = obs_properties_get(props, keys[i]);
        auto group = obs_properties_get(props, QByteArray(keys[i]) + "_group");
        if (!level || !group)
            return false;
        obs_property_set_enabled(level, enabled);
        auto label = QByteArray(names[i]) + (enabled ? "   ● ON" : "   ○ OFF");
        obs_property_set_description(group, label);
        obs_property_set_description(level, enabled ? "음량" : "음량 (잠김)");
        return true;
    }
    return false;
}
void registerFilter() {
    obs_source_info info{};
    info.id = fid;
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = [](void *) { return title; };
    info.create = [](obs_data_t *d, obs_source_t *s) {
        migrateRoutes(d);
        return (void *)s;
    };
    info.destroy = [](void *) {};
    info.filter_audio = [](void *, obs_audio_data *a) { return a; };
    info.get_defaults = [](obs_data_t *d) {
        obs_data_set_default_bool(d, "followMute", true);
        obs_data_set_default_bool(d, "active", true);
        for (auto key : keys)
            obs_data_set_default_int(d, key, 100);
    };
    info.get_properties = [](void *) {
        auto p = obs_properties_create();
        obs_properties_add_text(p, "warn",
                                "이 소스에만 적용 · 같은 장치 중복 출력 차단 · 마이크 PA 연결 시 하울링 주의",
                                OBS_TEXT_INFO);
        for (int i = firstFilterOutput; i < N; i++) {
            auto group = obs_properties_create();
            auto toggle = obs_properties_add_bool(group, onKey(i), "출력 활성화");
            obs_property_set_modified_callback(toggle, refreshRouteCard);
            auto list = obs_properties_add_list(group, deviceKey(i), "출력 장치", OBS_COMBO_TYPE_LIST,
                                                OBS_COMBO_FORMAT_STRING);
            obs_property_list_add_string(list, "라우터 장치 따름", "");
            obs_enum_audio_monitoring_devices(
                [](void *ctx, const char *name, const char *id) {
                    if (strcmp(id, "default"))
                        obs_property_list_add_string(static_cast<obs_property_t *>(ctx), name, id);
                    return true;
                },
                list);
            auto level = obs_properties_add_int_slider(group, keys[i], "음량", 0, 100, 1);
            obs_property_int_set_suffix(level, "%");
            obs_property_set_enabled(level, false);
            obs_properties_add_group(p, QByteArray(keys[i]) + "_group", names[i], OBS_GROUP_NORMAL, group);
        }
        obs_properties_add_bool(p, "followMute", "OBS 음소거 연동");
        obs_properties_add_bool(p, "followVolume", "OBS 음량 연동");
        obs_properties_add_bool(p, "active", "활성 소스만 출력");
        obs_properties_add_int(p, "extra", "추가 지연 (ms)", 0, 1000, 1);
        obs_properties_add_text(p, "author", credit, OBS_TEXT_INFO);
        return p;
    };
    obs_register_source(&info);
}
OBSSource filter(obs_source_t *s, bool add = false) {
    OBSSource found;
    obs_source_enum_filters(
        s,
        [](obs_source_t *, obs_source_t *f, void *data) {
            if (!strcmp(obs_source_get_unversioned_id(f), fid))
                *static_cast<OBSSource *>(data) = f;
        },
        &found);
    if (!found && add) {
        OBSSourceAutoRelease f = obs_source_create_private(fid, title, nullptr);
        if (f) {
            obs_source_filter_add(s, f);
            found = f;
        }
    }
    return found;
}
struct Item {
    OBSSource source;
    QString id, name;
    bool mic, monitor;
};
using Items = std::vector<Item>;
Items inventory() {
    Items result;
    obs_enum_sources(
        [](void *ptr, obs_source_t *s) {
            if ((obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO) && !obs_source_removed(s)) {
                static_cast<Items *>(ptr)->push_back(
                    {s, obs_source_get_uuid(s), obs_source_get_name(s),
                     !strcmp(obs_source_get_unversioned_id(s), "wasapi_input_capture"),
                     obs_source_get_monitoring_enabled(s)});
            }
            return true;
        },
        &result);
    for (int ch = 3; ch <= 6; ch++) {
        OBSSourceAutoRelease s = obs_get_output_source(ch);
        if (!s)
            continue;
        auto it =
            std::find_if(result.begin(), result.end(), [&](auto &x) { return x.source.Get() == s.Get(); });
        if (it != result.end())
            it->mic = true;
        else
            result.push_back({s.Get(), obs_source_get_uuid(s), obs_source_get_name(s), true,
                              obs_source_get_monitoring_enabled(s)});
    }
    return result;
}
struct Tap {
    OBSWeakSourceAutoRelease weak;
    std::mutex mutex;
    std::array<Pipe, N> pipes;
    int level[N]{};
    bool followMute = true, followVolume = false, active = true;
    ClockTrend trend;
    std::atomic<int> drift{0};
    MeterFeed meter;
    static void capture(void *ctx, obs_source_t *s, const audio_data *a, bool muted) {
        auto &t = *static_cast<Tap *>(ctx);
        auto l = (float *)a->data[0], r = (float *)a->data[1];
        if (!l)
            return;
        if (!r)
            r = l;
        std::lock_guard lock(t.mutex);
        t.drift = t.trend.sample(a->timestamp, obs_get_video_frame_time());
        float gain = t.followVolume ? obs_source_get_volume(s) : 1.f;
        if ((t.followMute && muted) || (t.active && !obs_source_active(s)))
            gain = 0;
        t.meter.muted.store(muted, std::memory_order_relaxed);
        for (int i = 0; i < N; i++)
            if (t.pipes[i])
                t.pipes[i]->push(l, r, a->frames, gain * t.level[i] * .01f);
    }
    explicit Tap(obs_source_t *s) : weak(obs_source_get_weak_source(s)), meter(s) {
        obs_source_add_audio_capture_callback(s, capture, this);
    }
    ~Tap() {
        OBSSourceAutoRelease s = obs_weak_source_get_source(weak);
        if (s)
            obs_source_remove_audio_capture_callback(s, capture, this);
    }
};
QString initials(const QString &s) {
    QString out;
    for (auto c : s) {
        int j = c.unicode() - 0xac00;
        out += j >= 0 && j < 11172 ? QStringLiteral("ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ")[j / 588] : c;
    }
    return out;
}
bool inputMissing(obs_source_t *s) {
    if (strcmp(obs_source_get_unversioned_id(s), "wasapi_input_capture"))
        return false;
    OBSDataAutoRelease d = obs_source_get_settings(s);
    QString id = obs_data_get_string(d, "device_id");
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDevice> dev;
    DWORD state = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))))
        return false;
    auto hr = (id.isEmpty() || id == "default") ? e->GetDefaultAudioEndpoint(eCapture, eCommunications, &dev)
                                                : e->GetDevice(id.toStdWString().c_str(), &dev);
    return FAILED(hr) || FAILED(dev->GetState(&state)) || !(state & DEVICE_STATE_ACTIVE);
}
QString defaultEndpoint() {
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDevice> d;
    LPWSTR id = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) ||
        FAILED(e->GetDefaultAudioEndpoint(eRender, eConsole, &d)) || FAILED(d->GetId(&id)))
        return {};
    auto result = QString::fromWCharArray(id);
    CoTaskMemFree(id);
    return result;
}
struct Row {
    QString id, label, group;
    int kind;
    bool native, enabled;
    std::array<int, N> levels{};
    std::array<bool, N> blocked{}, on{};
    std::array<QString, N> direct{};
};
struct Dock : QWidget {
    std::unique_ptr<Bus> buses[N];
    // Each source override uses its own endpoint but shares the column controls.
    std::map<QString, std::unique_ptr<Bus>> directBuses[N];
    void resetColumn(int i) {
        ++buses[i]->reset;
        for (auto &[id, b] : directBuses[i])
            ++b->reset;
    }
    int columnDelay(int i) const {
        int ms = buses[i]->state == 2 ? buses[i]->delay.load() : -1;
        for (auto &[id, b] : directBuses[i])
            if (b->state == 2)
                ms = std::max(ms, b->delay.load());
        return ms;
    }
    std::map<QString, std::unique_ptr<Tap>> taps;
    QComboBox *devices[N];
    QTreeWidget *summary = new QTreeWidget;
    QMap<QString, QString> endpointNames;
    qint64 lastScan = -5000;
    void scanNames() {
        lastScan = clock.elapsed();
        endpointNames.clear();
        obs_enum_audio_monitoring_devices(
            [](void *ptr, const char *name, const char *id) {
                static_cast<Dock *>(ptr)->endpointNames[id] = name;
                return true;
            },
            this);
    }
    QString displayDevice(QString id) const { return endpointNames.value(id, "미연결 · " + id.right(9)); }
    void summarize(const std::vector<Row> &all) {
        // Summarize every explicit assignment, including OFF and rows outside the selected tab.
        QMap<QString, QStringList> records;
        for (auto &row : all)
            for (int i = 0; i < N; i++) {
                auto id = row.direct[i];
                if (id.isEmpty())
                    continue;
                auto it = directBuses[i].find(id);
                Bus *out = it == directBuses[i].end() ? buses[i].get() : it->second.get();
                QString state = !row.on[i]       ? "OFF"
                                : row.blocked[i] ? "대기"
                                : out->state < 0 ? "재연결"
                                : out->mute      ? "음소거"
                                                 : "ON";
                auto &rec = records[id + ":" + QString::number(i) + ":" + state];
                if (rec.isEmpty())
                    rec = QStringList{displayDevice(id), names[i], state, QString(), id};
                if (!rec[3].isEmpty())
                    rec[3] += ", ";
                rec[3] += row.label + " (" + QString::number(row.levels[i]) + "%)";
            }
        summary->setVisible(!records.empty());
        int count = 0;
        for (auto &rec : records) {
            auto item = summary->topLevelItem(count++);
            if (!item)
                item = new QTreeWidgetItem(summary);
            for (int i = 0; i < 4; i++) {
                item->setText(i, rec[i]);
                item->setToolTip(i, i == 0 ? rec[0] + "\n" + rec[4] : rec[i]);
            }
            item->setForeground(2, QColor(rec[2] == "ON"    ? "#50e1a3"
                                          : rec[2] == "OFF" ? "#a9b3c4"
                                                            : "#ffc76d"));
        }
        while (summary->topLevelItemCount() > count)
            delete summary->takeTopLevelItem(count);
        if (count)
            summary->setFixedHeight(summary->header()->sizeHint().height() +
                                    std::min(count, 4) * std::max(23, summary->sizeHintForRow(0)) + 6);
    }
    QTabBar *view = new QTabBar;
    QSpinBox *percent[N];
    const QString colors[N] = {"#41d5ea", "#ffa543", "#b69aff", "#92b8ff"};
    QElapsedTimer clock;
    QList<qint64> timeline;
    QSlider *master[N];
    QLabel *status[N];
    QPushButton *mute[N];
    QCheckBox *locked = new QCheckBox("방송 잠금");
    QTreeWidget *tree = new QTreeWidget;
    QTimer timer, meterTimer;
    std::map<QString, QPointer<MeterBar>> bars;
    void updateMeters() {
        if (closing)
            return;
        auto now = clock.elapsed();
        for (auto &[id, tap] : taps) {
            auto it = bars.find(id);
            if (it != bars.end() && it->second && it->second->isVisible()) {
                it->second->tick(tap->meter, now);
            } else {
                // Discard hidden peaks so reopening a tab cannot replay a stale clip.
                for (auto &channel : tap->meter.channel)
                    channel.peak.exchange(-60.f, std::memory_order_relaxed);
            }
        }
    }
    QString signature;
    QJsonObject presets;
    std::array<QList<int>, N> history;
    QPointer<QLabel> diagnostic;
    QPointer<QLabel> graph;

    int hz;
    bool closing = false;
    void (*requestSave)();
    explicit Dock(int rate, void (*saveCallback)() = obs_frontend_save)
        : hz(rate), requestSave(saveCallback) {
        clock.start();
        setObjectName("sjRouter");
        setStyleSheet(R"(
        QWidget#sjRouter {background:#1d2027; color:#ecedf1;}
        #sjRouter QLabel, #sjRouter QCheckBox {color:#e5e9ef;}
        #sjRouter QTabBar::tab {padding:7px 8px;color:#bdc4d1;border-bottom:3px solid transparent;}
        #sjRouter QTabBar::tab:selected {color:#5ac1ff;border-bottom-color:#46b1fb;}
        #sjRouter QTreeWidget {background:#20232b; border:1px solid #414753; border-radius:5px; outline:0;}
        #sjRouter QTreeWidget::item {color:#ebedf2;border-bottom:1px solid #353943;}
        #sjRouter QTreeWidget::item:selected {background:#303847;}
        #sjRouter QHeaderView::section {background:#303440; color:#e3e7ef; padding:6px; border:0; border-right:1px solid #414653;}
        #sjRouter QPushButton {background:#343945; color:#eef2f8;border:1px solid #515867;border-radius:5px;padding:4px 7px;}
        #sjRouter QPushButton:hover {border-color:#dce7fa;background:#424b5d;}
        #sjRouter QPushButton:checked {background:#b54348;}
        #sjRouter QPushButton:disabled {color:#959daa;}
        #sjRouter QPushButton[route] {margin:5px 4px; padding:2px; font-weight:600;}
        #sjRouter QPushButton[route="on"] {background:#008658;border-color:#0bb679;color:white;}
        #sjRouter QPushButton[route="native"] {background:#27568b;}
        #sjRouter QPushButton[route="blocked"] {color:#ffca78;}
        #sjRouter QPushButton[route]:hover {border:2px solid white;}
        #sjRouter QPushButton[section="true"] {text-align:left;background:#2d313c;font-weight:bold;}
        #sjRouter QComboBox {background:#2b303b;color:#ecf0f6;border:1px solid #4b5363;border-radius:4px;padding:4px;}
        #sjRouter QSpinBox {background:#232731;color:white;border:1px solid #414757;border-radius:4px;padding:3px;font-weight:bold;}
        )");
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(7, 6, 7, 6);
        root->setSpacing(5);
        auto top = new QHBoxLayout;
        root->addLayout(top);
        for (auto name : {"전체", "모니터", "PA", "AUX A", "AUX B"})
            view->addTab(name);
        view->setExpanding(false);
        view->setUsesScrollButtons(true);
        top->addWidget(view, 1);
        auto add = new QPushButton("＋ 미디어 추가");
        top->addWidget(add);
        top->addWidget(deck);
        initDeck();
        top->addWidget(locked);
        connect(add, &QPushButton::clicked, this, [this] { picker(); });
        connect(locked, &QCheckBox::toggled, add, &QWidget::setDisabled);
        root->addWidget(tree, 1);
        tree->setMinimumHeight(115);
        tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        tree->setColumnCount(6);
        tree->setHeaderLabels({"소스", "피크", "모니터", "PA", "AUX A", "AUX B"});
        tree->setColumnHidden(1, true);
        tree->setIndentation(12);
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree->header()->setMinimumSectionSize(68);
        for (int i = 2; i < 6; i++)
            tree->setColumnWidth(i, 78);
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(tree, &QTreeWidget::customContextMenuRequested, this, [this](QPoint p) { menu(p); });
        connect(view, &QTabBar::currentChanged, this, [this] { sync(); });
        auto section = [this, root](QString label) {
            auto button = new QPushButton("⌄  " + label);
            button->setProperty("section", true);
            root->addWidget(button);
            auto panel = new QWidget;
            root->addWidget(panel);
            connect(button, &QPushButton::clicked, this, [panel, button, label] {
                panel->setVisible(panel->isHidden());
                button->setText((panel->isHidden() ? "›  " : "⌄  ") + label);
            });
            return panel;
        };
        auto grid = new QGridLayout(section("출력 볼륨"));
        grid->setContentsMargins(4, 1, 4, 1);
        grid->setColumnStretch(1, 2);
        grid->setColumnStretch(2, 3);
        for (int i = 0; i < N; i++) {
            buses[i] = std::make_unique<Bus>(hz);
            auto label = new QLabel(names[i]);
            label->setStyleSheet("color:" + colors[i] + "; font-weight:bold");
            grid->addWidget(label, i, 0);
            devices[i] = new QComboBox;
            devices[i]->setMinimumContentsLength(5);
            devices[i]->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            grid->addWidget(devices[i], i, 1);
            master[i] = new QSlider(Qt::Horizontal);
            master[i]->setRange(0, 100);
            master[i]->setValue(70);
            master[i]->setMinimumWidth(52);
            master[i]->setStyleSheet(
                QString("QSlider::groove:horizontal{height:6px;background:#505768;border-radius:3px;} "
                        "QSlider::sub-page:horizontal{background:%1;border-radius:3px;} "
                        "QSlider::handle:horizontal{width:14px;margin:-4px "
                        "0;background:white;border-radius:7px;}")
                    .arg(colors[i]));
            grid->addWidget(master[i], i, 2);
            percent[i] = new QSpinBox;
            percent[i]->setRange(0, 100);
            percent[i]->setButtonSymbols(QAbstractSpinBox::NoButtons);
            percent[i]->setAlignment(Qt::AlignCenter);
            percent[i]->setSuffix("%");
            percent[i]->setValue(70);
            percent[i]->setKeyboardTracking(false);
            percent[i]->setAccessibleName(QString(names[i]) + " 출력 볼륨");
            grid->addWidget(percent[i], i, 3);
            status[i] = new QLabel("대기");
            status[i]->setMinimumWidth(58);
            grid->addWidget(status[i], i, 4);
            mute[i] = new QPushButton("음소거");
            mute[i]->setCheckable(true);
            grid->addWidget(mute[i], i, 5);
            auto reset = new QPushButton("↻");
            reset->setToolTip(QString(names[i]) + " 버퍼 초기화");
            grid->addWidget(reset, i, 6);
            connect(reset, &QPushButton::clicked, this, [this, i] { resetColumn(i); });
            connect(percent[i], &QSpinBox::valueChanged, master[i], &QSlider::setValue);
            connect(master[i], &QSlider::valueChanged, this, [this, i](int v) {
                buses[i]->volume = v;
                for (auto &[id, b] : directBuses[i])
                    b->volume = v;
                percent[i]->setValue(v);
            });
            connect(mute[i], &QPushButton::toggled, this, [this, i](bool v) {
                buses[i]->mute = v;
                for (auto &[id, b] : directBuses[i])
                    b->mute = v;
            });
            connect(locked, &QCheckBox::toggled, devices[i], &QWidget::setDisabled);
            if (i)
                connect(locked, &QCheckBox::toggled, reset, &QWidget::setDisabled);
        }
        summary->setHeaderLabels({"필터 지정 장치", "출력", "상태", "연결 소스 · 음량"});
        summary->setRootIsDecorated(false);
        summary->setUniformRowHeights(true);
        summary->header()->setStretchLastSection(false);
        summary->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        summary->header()->setSectionResizeMode(3, QHeaderView::Stretch);
        summary->setColumnWidth(1, 72);
        summary->setColumnWidth(2, 70);
        root->addWidget(summary);
        summary->hide();
        auto stats = new QVBoxLayout(section("지연 분석   ·   최근 60초   /   SJ 대기 버퍼"));
        stats->setContentsMargins(2, 0, 2, 0);
        diagnostic = new QLabel;
        diagnostic->setAlignment(Qt::AlignCenter);
        graph = new QLabel;
        graph->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        graph->setFixedHeight(118);
        stats->addWidget(diagnostic);
        stats->addWidget(graph);
        auto actions = new QHBoxLayout;
        root->addLayout(actions);
        auto refresh = new QPushButton("장치 새로고침");
        auto saveBtn = new QPushButton("프리셋 저장");
        auto loadBtn = new QPushButton("불러오기");
        actions->addWidget(refresh);
        actions->addWidget(saveBtn);
        actions->addWidget(loadBtn);
        actions->addStretch();
        actions->addWidget(new QLabel(credit));
        connect(refresh, &QPushButton::clicked, this, [this] { listDevices(); });
        connect(locked, &QCheckBox::toggled, refresh, &QWidget::setDisabled);
        connect(locked, &QCheckBox::toggled, loadBtn, &QWidget::setDisabled);
        connect(saveBtn, &QPushButton::clicked, this, [this] {
            auto name = QInputDialog::getText(this, title, "프리셋 이름").trimmed();
            if (name.isEmpty() || closing)
                return;
            if (presets.contains(name) &&
                QMessageBox::question(this, title, "기존 프리셋을 덮어쓸까요?") != QMessageBox::Yes)
                return;
            presets[name] = snapshot();
            requestSave();
        });
        connect(loadBtn, &QPushButton::clicked, this, [this] {
            auto key = QInputDialog::getItem(this, title, "저장된 출력 장치와 현재 등록된 소스의 음량 복원",
                                             presets.keys(), 0, false);
            if (key.isEmpty() || closing || locked->isChecked())
                return;
            if (QMessageBox::warning(this, title, "PA 출력과 음소거 상태가 바뀔 수 있습니다. 적용할까요?",
                                     QMessageBox::Yes | QMessageBox::No,
                                     QMessageBox::No) == QMessageBox::Yes) {
                recall(presets[key].toObject());
                sync();
                requestSave();
            }
        });
        listDevices();
        connect(&timer, &QTimer::timeout, this, [this] { sync(); });
        timer.start(400);
        meterTimer.setTimerType(Qt::PreciseTimer);
        connect(&meterTimer, &QTimer::timeout, this, [this] { updateMeters(); });
        meterTimer.start(16);
    }
    void listDevices() {
        scanNames();
        for (int i = 0; i < N; i++) {
            auto box = devices[i];
            auto old = box->currentData().toString();
            box->clear();
            if (!i)
                box->addItem("OBS 설정 따름", "@obs");
            box->addItem("사용 안 함", "");
            obs_enum_audio_monitoring_devices(
                [](void *p, const char *name, const char *id) {
                    if (strcmp(id, "default"))
                        static_cast<QComboBox *>(p)->addItem(name, QString(id));
                    return true;
                },
                box);
            if (!old.isNull())
                selectDevice(i, old);
        }
    }
    void selectDevice(int i, QString id) {
        auto box = devices[i];
        if (box->findData(id) < 0)
            box->addItem("연결 대기 · " + id, id);
        box->setCurrentIndex(box->findData(id));
    }
    void sync() {
        if (closing)
            return;
        const char *nativeId = nullptr;
        obs_get_audio_monitoring_device(nullptr, &nativeId);
        QString native = nativeId;
        if (native.isEmpty() || native == "default")
            native = defaultEndpoint();
        QString dest[N];
        std::map<QString, std::vector<Pipe>> sends[N];
        for (int i = 0; i < N; i++) {
            dest[i] = devices[i]->currentData().toString();
            if (dest[i] == "@obs")
                dest[i] = native;
        }
        bool conflict[N]{};
        std::set<QString> seen;
        std::vector<Row> rows, assigned;
        for (auto &x : inventory()) {
            auto f = filter(x.source);
            OBSDataAutoRelease settings = f ? obs_source_get_settings(f) : nullptr;
            int kind = category(x.mic, x.monitor || (settings && obs_data_get_bool(settings, "taken")), !!f);
            if (kind < 0 || !seen.insert(x.id).second)
                continue;
            auto &tap = taps[x.id];
            if (!tap || !obs_weak_source_references_source(tap->weak, x.source))
                tap = std::make_unique<Tap>(x.source);
            Row row{x.id, x.name, "", kind, x.monitor, !f || obs_source_enabled(f)};
            OBSDataAutoRelease empty = settings ? nullptr : obs_data_create();
            auto d = settings ? settings.Get() : empty.Get();
            QString alias = obs_data_get_string(d, "alias");
            if (!alias.isEmpty())
                row.label = alias;
            if (x.mic && inputMissing(x.source))
                row.label += " [연결 대기]";
            row.group = obs_data_get_string(d, "group");
            std::set<QString> used;
            if (x.monitor && !native.isEmpty())
                used.insert(native);
            int extra = std::clamp<int>(int(obs_data_get_int(d, "extra")), 0, 1000);
            {
                std::lock_guard lock(tap->mutex);
                tap->followMute = !f || obs_data_get_bool(d, "followMute");
                tap->followVolume = obs_data_get_bool(d, "followVolume");
                tap->active = !f || obs_data_get_bool(d, "active");
                for (int i = 0; i < N; i++) {
                    int value = std::clamp(int(obs_data_get_int(d, keys[i])), 0, 100);
                    row.levels[i] = value;
                    auto &pipe = tap->pipes[i];
                    row.on[i] = obs_data_get_bool(d, onKey(i));

                    row.direct[i] = obs_data_get_string(d, deviceKey(i));
                    QString endpoint = row.direct[i].isEmpty() ? dest[i] : row.direct[i];
                    bool active = row.on[i] && row.enabled && !endpoint.isEmpty();
                    bool blocked = active && ((!i && x.monitor) || !used.insert(endpoint).second);
                    if (blocked && i)
                        conflict[i] = true;
                    row.blocked[i] = row.on[i] && (!active || blocked);
                    if (!active || blocked) {
                        pipe.reset();
                        continue;
                    }
                    int ms = (i ? 60 : 30) + extra;
                    if (!pipe || pipe->target != hz * ms / 1000)
                        pipe = std::make_shared<Queue>(hz, ms);
                    tap->level[i] = value;
                    sends[i][endpoint].push_back(pipe);
                }
            }
            if (std::any_of(row.direct.begin(), row.direct.end(), [](auto &id) { return !id.isEmpty(); }))
                assigned.push_back(row);
            int tab = view->currentIndex();
            if (tab == 0 || (tab >= 1 && tab <= 4 && (row.on[tab - 1] || (tab == 1 && row.native))))
                rows.push_back(row);
        }
        std::erase_if(taps, [&](const auto &kv) { return !seen.contains(kv.first); });
        for (int i = 0; i < N; i++) {
            auto &bus = *buses[i];
            auto &routes = sends[i];
            auto primary = routes.extract(dest[i]);
            bus.configure(dest[i].toStdWString(),
                          primary.empty() ? std::vector<Pipe>{} : std::move(primary.mapped()));
            auto &extras = directBuses[i];
            std::erase_if(extras, [&](const auto &pair) { return !routes.contains(pair.first); });
            int state = primary.empty() ? 0 : bus.state.load();
            for (auto &[id, pipes] : routes) {
                auto &other = extras[id];
                if (!other) {
                    other = std::make_unique<Bus>(hz);
                    other->volume = bus.volume.load();
                    other->mute = bus.mute.load();
                }
                other->configure(id.toStdWString(), std::move(pipes));
                int s = other->state;
                state = (state < 0 || s < 0) ? -1 : std::max(state, s);
            }
            QStringList lines;
            auto describe = [&](const QString &id, Bus &output) {
                const int st = output.state.load();
                auto text = displayDevice(id) + " · " + (st<0 ? "재연결 중" : st==2 ? "연결됨" : st ? "연결 중" : "대기");
                if (output.errors.load()) text += QString(" · 마지막 오류 0x%1 (%2회)")
                    .arg(quint32(output.lastError.load()),8,16,QChar('0')).arg(output.errors.load());
                lines << text;
            };
            if (!dest[i].isEmpty()) describe(dest[i],bus);
            for (auto &[id,out] : extras) describe(id,*out);
            status[i]->setToolTip(lines.join("\n"));
            status[i]->setText(conflict[i]  ? "중복 차단"
                               : state < 0  ? "재연결"
                               : state == 2 ? QString::number(std::max(0, columnDelay(i))) + " ms"
                               : state      ? "연결 중"
                               : dest[i].isEmpty() && extras.empty() ? "미지정"
                                                                     : "대기");
        }
        if (clock.elapsed() - lastScan > 2500) {
            const auto previous = endpointNames;
            scanNames();
            if (previous != endpointNames) {
                for (int i = 0; i < N; ++i) {
                    auto box = devices[i];
                    if (box->view()->isVisible()) { endpointNames = previous; continue; }
                    QSignalBlocker guard(box);
                    for (int j=0; j<box->count(); ++j) {
                        auto id = box->itemData(j).toString();
                        if (!id.isEmpty() && id!="@obs" && id!="default")
                            box->setItemText(j, displayDevice(id));
                    }
                    for (auto it=endpointNames.cbegin(); it!=endpointNames.cend(); ++it)
                        if (box->findData(it.key())<0) box->addItem(it.value(),it.key());
                }
            }
        }
        summarize(assigned);
        draw(rows);
        updateStats();
    }
    void updateStats() {
        qint64 now = clock.elapsed();
        bool append = timeline.empty() || now - timeline.last() >= 300;
        if (append)
            timeline.append(now);
        int high = 60;
        QStringList labels, details;
        for (int i = 0; i < N; i++) {
            auto &h = history[i];
            int value = columnDelay(i);
            if (append)
                h.append(value);
            else
                h.last() = value;
            while (!h.empty() && timeline[timeline.size() - h.size()] < now - 60000)
                h.removeFirst();
            int peak = std::max(0, *std::max_element(h.begin(), h.end()));
            high = std::max(high, peak);
            labels << QString("<span style='color:%1'>■ %2</span>  <b>%3</b>")
                          .arg(colors[i], names[i],
                               value < 0 ? QString("—") : QString::number(value) + " ms");
            int drift = 0;
            unsigned empty = 0, drop = 0;
            for (auto &[id, t] : taps)
                if (auto &q = t->pipes[i]) {
                    std::lock_guard guard(q->mutex);
                    const int delta=t->drift.load();
                    if (std::abs(delta)>std::abs(drift)) drift=delta;
                    empty += q->underruns;
                    drop += q->skips;
                }
            details << QString("%1 · 최고 %2 ms / 소진 %3 / 누적 정리 %4 / A/V 변화 %5 ms")
                           .arg(names[i])
                           .arg(peak)
                           .arg(empty)
                           .arg(drop).arg(drift);
        }
        while (timeline.first() < now - 60000)
            timeline.removeFirst();
        diagnostic->setText(labels.join("&nbsp;&nbsp;&nbsp; "));
        graph->setToolTip(details.join("\n") + "\n장치의 물리 지연 제외 · 소진에는 미디어 종료도 포함");
        if (graph->parentWidget()->isHidden())
            return;
        int w = std::max(200, graph->width()), bottom = 94;
        high = ((high + 29) / 30) * 30;
        QPixmap canvas(w, graph->height());
        canvas.fill(QColor("#191d25"));
        QPainter p(&canvas);
        p.setRenderHint(QPainter::Antialiasing);
        auto font = p.font();
        font.setPixelSize(11);
        p.setFont(font);
        for (int j = 0; j <= 3; j++) {
            int y = bottom - 27 * j;
            p.setPen(QColor("#363c49"));
            p.drawLine(55, y, w - 21, y);
            p.setPen(QColor("#b9c1d0"));
            p.drawText(2, y + 4, QString::number(high * j / 3) + " ms");
        }
        for (int j = 0; j <= 4; j++) {
            int x = 55 + (w - 76) * j / 4;
            p.setPen(QColor("#343844"));
            p.drawLine(x, 13, x, bottom);
            p.setPen(QColor("#b9c1d0"));
            p.drawText(x - 19, 97, 38, 19, Qt::AlignCenter,
                       j == 4 ? "현재" : QString::number(-60 + j * 15) + "초");
        }
        for (int i = 0; i < N; i++) {
            auto &h = history[i];
            p.setPen(QPen(QColor(colors[i]), 2));
            QPointF prev;
            for (int j = 0; j < h.size(); j++) {
                if (h[j] < 0)
                    continue;
                QPointF point(w - 21 - (now - timeline[j]) * (w - 76) / 60000., bottom - h[j] * 81. / high);
                if (j && h[j - 1] >= 0)
                    p.drawLine(prev, point);
                else
                    p.drawPoint(point);
                prev = point;
            }
        }
        p.end();
        graph->setPixmap(canvas);
    }
    QJsonObject snapshot() {
        QJsonObject obj;
        for (int i = 0; i < N; i++)
            obj[keys[i]] =
                QJsonArray{devices[i]->currentData().toString(), master[i]->value(), mute[i]->isChecked()};
        for (auto &x : inventory())
            if (auto f = filter(x.source)) {
                OBSDataAutoRelease d = obs_source_get_settings(f);
                QJsonArray a;
                for (int i = 0; i < N; i++)
                    a.append(QJsonArray{int(obs_data_get_int(d, keys[i])), obs_data_get_bool(d, onKey(i)),
                                        QString(obs_data_get_string(d, deviceKey(i)))});
                obj[x.id] = a;
            }
        return obj;
    }
    void recall(QJsonObject obj) {
        for (int i = 0; i < N; i++) {
            auto a = obj[keys[i]].toArray();
            if (a.size() != 3)
                continue;
            selectDevice(i, a.at(0).toString());
            master[i]->setValue(a.at(1).toInt());
            mute[i]->setChecked(a.at(2).toBool());
        }
        for (auto &x : inventory())
            if (auto f = filter(x.source)) {
                auto a = obj[x.id].toArray();
                if (a.size() != N)
                    continue;
                OBSDataAutoRelease patch = obs_data_create();
                for (int i = 0; i < N; i++) {
                    auto entry = a.at(i);
                    if (entry.isArray()) {
                        auto fields = entry.toArray();
                        if (fields.size() != 3)
                            continue;
                        obs_data_set_int(patch, keys[i], fields.at(0).toInt());
                        obs_data_set_bool(patch, onKey(i), fields.at(1).toBool());

                        obs_data_set_string(patch, deviceKey(i), fields.at(2).toString().toUtf8());
                    } else {
                        int v = entry.toInt();
                        obs_data_set_bool(patch, onKey(i), v > 0);
                        if (v > 0)
                            obs_data_set_int(patch, keys[i], v);
                        obs_data_set_string(patch, deviceKey(i), "");
                    }
                }
                obs_source_update(f, patch);
            }
    }
    void draw(std::vector<Row> &rows) {
        std::sort(rows.begin(), rows.end(), [](auto &a, auto &b) {
            return std::tie(a.kind, a.group, a.label, a.id) < std::tie(b.kind, b.group, b.label, b.id);
        });
        QString key;
        for (auto &r : rows) {
            key += r.id + r.label + r.group + QString::number(1000 * r.kind + 100 * r.native + r.enabled);
            for (int i = 0; i < N; i++)
                key += QString::number(r.on[i]) + r.direct[i] + endpointNames.value(r.direct[i]);
            for (auto v : r.levels)
                key += ":" + QString::number(v);
        }
        for (auto &r : rows)
            for (bool blocked : r.blocked)
                key += blocked ? "b" : "a";
        if (signature != key) {
            int scroll = tree->verticalScrollBar()->value();
            signature = key;
            QSet<QString> collapsed;
            for (int j = 0; j < tree->topLevelItemCount(); j++) {
                auto item = tree->topLevelItem(j);
                if (!item->isExpanded())
                    collapsed.insert(item->text(0));
            }
            bars.clear();
            tree->clear();
            QMap<QString, QTreeWidgetItem *> groups;
            for (auto &r : rows) {
                QString name = QStringList{"외부 마이크", "OBS 모니터링", "사용자 등록"}[r.kind];
                if (!r.group.isEmpty())
                    name += " · " + r.group;
                auto &parent = groups[name];
                if (!parent) {
                    parent = new QTreeWidgetItem(tree, QStringList{name});
                    parent->setFirstColumnSpanned(true);
                    parent->setSizeHint(0, QSize(0, 34));
                    auto section = new QLabel("   " + name);
                    const QString bg[] = {"#193d49", "#273854", "#3a304d"};
                    const QString fg[] = {"#62dbef", "#9dc5ff", "#d0b1ff"};
                    section->setStyleSheet(
                        QString("QLabel {background:%1;color:%2;font-weight:700;border-left:4px solid "
                                "%2;padding-left:3px;}")
                            .arg(bg[r.kind], fg[r.kind]));
                    section->setAttribute(Qt::WA_TransparentForMouseEvents);
                    tree->setItemWidget(parent, 0, section);
                    parent->setExpanded(!collapsed.contains(name));
                }
                auto item = new QTreeWidgetItem(parent);
                item->setData(0, Qt::UserRole, r.id);
                QString label = r.label + (r.enabled ? "" : " [필터 꺼짐]");
                item->setSizeHint(0, QSize(0, std::any_of(r.direct.begin(), r.direct.end(),
                                                          [](auto &id) { return !id.isEmpty(); })
                                                  ? 58
                                                  : 49));
                item->setToolTip(0, label);
                auto cell = new QWidget;
                cell->setAttribute(Qt::WA_TransparentForMouseEvents);
                auto column = new QVBoxLayout(cell);
                column->setContentsMargins(0, 3, 5, 5);
                column->setSpacing(2);
                column->addWidget(new QLabel(label));
                auto meter = new MeterBar;
                bars[r.id] = meter;
                item->setToolTip(0, label + "\nOBS 소스 레벨 L / R · −60 ~ 0 dBFS · 노랑 −20 / 빨강 −9 "
                                            "dB\n흰색은 최대 피크, 검은색은 평균 레벨");
                column->addWidget(meter);
                tree->setItemWidget(item, 0, cell);
                for (int i = 0; i < N; i++) {
                    bool native = i == 0 && r.native;
                    bool on = r.on[i];
                    bool blocked = r.blocked[i] && !native;
                    auto button = new QPushButton(native ? "OBS" : blocked ? "대기" : on ? "✓ ON" : "OFF");
                    button->setProperty("route", native ? "native" : blocked ? "blocked" : on ? "on" : "off");
                    button->setAccessibleName(label + " " + names[i] + " " + button->text());
                    button->setCursor(Qt::PointingHandCursor);
                    button->setToolTip((native ? QString("OBS 모니터링 중 · 클릭 시 SJ 전환 확인")
                                               : QString("%1 · %2%  |  클릭 전환 · 우클릭 음량")
                                                     .arg(names[i])
                                                     .arg(r.levels[i])) +
                                       (blocked ? "\n장치 지정, 필터 활성화 또는 중복 경로 확인" : ""));
                    if (!r.direct[i].isEmpty()) {
                        auto deviceName = displayDevice(r.direct[i]);
                        button->setToolTip(button->toolTip() + "\n필터 장치 · " + deviceName);
                        button->setText(button->text() + "\n" +
                                        button->fontMetrics().elidedText(deviceName, Qt::ElideRight,
                                                                         tree->columnWidth(i + 2) - 20));
                    }
                    button->setEnabled(!locked->isChecked());
                    connect(locked, &QCheckBox::toggled, button, &QWidget::setDisabled);
                    button->setContextMenuPolicy(Qt::CustomContextMenu);
                    connect(button, &QPushButton::clicked, this,
                            [this, id = r.id, i] { edit(id, i, false); });
                    connect(button, &QPushButton::customContextMenuRequested, this,
                            [this, id = r.id, i](QPoint) { edit(id, i, true); });
                    tree->setItemWidget(item, i + 2, button);
                }
            }
            tree->verticalScrollBar()->setValue(scroll);
        }
    }
    void picker() {
        QDialog dlg(this);
        dlg.setWindowTitle("미디어 소스 추가 · " + QString(credit));
        auto layout = new QVBoxLayout(&dlg);
        auto query = new QLineEdit;
        query->setPlaceholderText("미디어 소스 이름 또는 초성 검색");
        auto list = new QListWidget;
        layout->addWidget(query);
        layout->addWidget(list);
        for (auto &x : inventory())
            if (qstrcmp(obs_source_get_unversioned_id(x.source), "ffmpeg_source") == 0 && !filter(x.source)) {
                auto item = new QListWidgetItem(x.name, list);
                item->setData(Qt::UserRole, x.id);
                item->setCheckState(Qt::Unchecked);
            }
        connect(query, &QLineEdit::textChanged, &dlg, [list](QString q) {
            for (int i = 0; i < list->count(); i++) {
                auto item = list->item(i);
                item->setHidden(!item->text().contains(q, Qt::CaseInsensitive) &&
                                !initials(item->text()).contains(q));
            }
        });
        auto ok = new QPushButton("선택 등록 · 출력은 꺼진 상태로 시작");
        if (!list->count()) {
            list->hide();
            query->hide();
            layout->addWidget(new QLabel("추가할 미디어 소스가 없습니다."));
            ok->setEnabled(false);
        }
        layout->addWidget(ok);
        connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
        if (!dlg.exec() || closing)
            return;
        for (int i = 0; i < list->count(); i++)
            if (list->item(i)->checkState() == Qt::Checked) {
                OBSSourceAutoRelease s =
                    obs_get_source_by_uuid(list->item(i)->data(Qt::UserRole).toString().toUtf8());
                if (s)
                    filter(s, true);
            }
        requestSave();
        sync();
    }
    bool loadingDeck = false;
    // Detach the tap and clear queued frames before giving monitoring back to OBS.
    void restoreMonitor(obs_source_t *source) {
        const QString id = obs_source_get_uuid(source);
        ++monitorRevision[id];
        auto it=taps.find(id);
        if(it!=taps.end()){
            std::lock_guard lock(it->second->mutex);
            auto &pipe=it->second->pipes[0];
            if(pipe) {
                auto detached=std::move(pipe);
                std::lock_guard guard(detached->mutex);
                detached->clear();
            }
        }
        obs_source_set_monitoring_enabled(source,true);
    }
    QHash<QString, quint64> monitorRevision;
    QLocalServer *remote = new QLocalServer(this);
    QCheckBox *deck = new QCheckBox("Stream Deck");
    QJsonObject deckRequest(QJsonObject q) {
        auto op = q["op"].toString();
        auto fail = [](QString e){ return QJsonObject{{"error", e}}; };
        if (closing) return fail("종료 중");
        if (op == "list") {
            QJsonArray inputs;
            for (const auto &x : inventory()) inputs.append(x.name);
            return {{"ok", true}, {"inputs", inputs}, {"presets", QJsonArray::fromStringList(presets.keys())}};
        }
        if (locked->isChecked() && op != "status") return fail("방송 잠금");
        if (op == "preset") {
            auto name = q["name"].toString();
            if (!presets.contains(name)) return fail("프리셋 없음");
            recall(presets[name].toObject());
            return {{"ok", true}};
        }
        auto source = q["source"].toString();
        OBSSourceAutoRelease s = obs_get_source_by_name(source.toUtf8());
        if (!s || !(obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO) || obs_source_removed(s))
            return fail("오디오 소스 없음");
        int i = q["bus"].toInt(0);
        if (i < 0 || i >= N) return fail("잘못된 출력");
        auto f = filter(s);
        OBSDataAutoRelease d = f ? obs_source_get_settings(f) : obs_data_create();
        bool obs = !i && obs_source_get_monitoring_enabled(s);
        bool enabled = obs_data_get_bool(d, onKey(i));
        int level = f ? int(obs_data_get_int(d, keys[i])) : 100;
        if (op == "status") {
            QJsonArray levels;
            const auto tap = taps.find(obs_source_get_uuid(s));
            if (tap != taps.end())
                for (auto &lane : tap->second->meter.channel) levels.append(double(lane.rms.load()));
            return {{"ok", true}, {"mode", obs ? "OBS" : enabled && f && obs_source_enabled(f) ? "SJ" : "OFF"},
                    {"level", level}, {"locked", locked->isChecked()}, {"meters", levels}};
        }
        bool mic = op == "mic";
        auto mode = q["mode"].toString();
        if (mic && (i || !QStringList{"OBS","SJ","toggle","OFF"}.contains(mode))) return fail("모니터 설정 오류");
        if (mic && mode == "toggle") mode = obs ? "SJ" : "OBS";
        bool adjust = op == "volume" || op == "delta";
        if (!mic && !adjust && op != "on" && op != "off" && op != "toggle") return fail("지원하지 않는 동작");
        bool next = mic ? mode == "SJ" : adjust ? enabled : op == "on" || (op == "toggle" && !enabled);
        if (next && obs && !mic) return fail("외부 마이크 전환 사용");
        if (next && !enabled && i && !strcmp(obs_source_get_unversioned_id(s), "wasapi_input_capture") &&
            !q["allowSpeaker"].toBool()) return fail("마이크 출력 확인 필요");
        QString endpoint = obs_data_get_string(d, deviceKey(i));
        if (endpoint.isEmpty()) endpoint = devices[i]->currentData().toString();
        if (next && (endpoint.isEmpty() || (f && !obs_source_enabled(f)))) return fail("장치 또는 필터 확인");
        if (adjust) level = std::clamp((op == "delta" ? level : 0) + std::clamp(q["level"].toInt(),-100,100),0,100);
        if (!f && (next || adjust)) f = filter(s,true);
        if (!f && (next || adjust)) return fail("필터 생성 실패");
        if (mic && obs && mode != "OBS") {
            obs_source_set_monitoring_enabled(s,false);
            if(obs_source_get_monitoring_enabled(s))return fail("OBS 모니터 해제 실패");
        }
        if (f) {
            OBSDataAutoRelease patch = obs_data_create();
            obs_data_set_bool(patch,onKey(i),next);
            obs_data_set_int(patch,keys[i],level);
            if (mic) obs_data_set_bool(patch,"taken",next && (obs || obs_data_get_bool(d,"taken")));
            obs_source_update(f,patch);
        }
        if (mic && mode == "OBS") restoreMonitor(s);
        const QString uid = obs_source_get_uuid(s);
        if (!i && !adjust) ++monitorRevision[uid];
        sync();
        if (mic && next && obs) {
            const auto revision = monitorRevision[uid];
            QTimer::singleShot(1800, this, [this, uid, revision] {
                if (closing || monitorRevision.value(uid) != revision) return;
                OBSSourceAutoRelease src = obs_get_source_by_uuid(uid.toUtf8());
                if (!src || obs_source_get_monitoring_enabled(src)) return;
                auto fx = filter(src);
                if (!fx) return;
                OBSDataAutoRelease data = obs_source_get_settings(fx);
                if (!obs_data_get_bool(data,"taken") || !obs_data_get_bool(data,onKey(0))) return;
                QString direct = obs_data_get_string(data,deviceKey(0));
                auto it = directBuses[0].find(direct);
                auto bus = it == directBuses[0].end() ? buses[0].get() : it->second.get();
                if (bus->state.load() == 2 && obs_source_enabled(fx)) return;
                OBSDataAutoRelease patch = obs_data_create();
                obs_data_set_bool(patch,onKey(0),false);
                obs_data_set_bool(patch,"taken",false);
                obs_source_update(fx,patch);
                restoreMonitor(src);
                sync();
                requestSave();
            });
        }
        requestSave();
        return {{"ok", true}};
    }
    void initDeck() {
        remote->setSocketOptions(QLocalServer::UserAccessOption);
        connect(deck,&QCheckBox::toggled,this,[this](bool on){
            remote->close();
            if (on && !remote->listen("SunjooAn.SJAudioRouter.v1")) {
                deck->setChecked(false);
                deck->setToolTip(remote->errorString());
            }
            if (!closing && !loadingDeck) requestSave();
        });
        connect(remote,&QLocalServer::newConnection,this,[this]{
            while (auto socket = remote->nextPendingConnection()) {
                socket->setReadBufferSize(8192);
                connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
                QTimer::singleShot(2000,socket,&QLocalSocket::abort);
                auto read = [this,socket]{
                    if (!socket->canReadLine() || !remote->isListening() || socket->property("done").toBool()) return;
                    socket->setProperty("done",true);
                    auto response = deckRequest(QJsonDocument::fromJson(socket->readLine()).object());
                    socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact)+"\n");
                    socket->disconnectFromServer();
                };
                connect(socket,&QLocalSocket::readyRead,this,read);
                read();
            }
        });
    }
    void edit(QString id, int i, bool adjust) {
        if (locked->isChecked() || closing)
            return;
        OBSSourceAutoRelease s = obs_get_source_by_uuid(id.toUtf8());
        if (!s)
            return;
        auto f = filter(s);
        OBSDataAutoRelease d = f ? obs_source_get_settings(f) : obs_data_create();
        int current = f ? std::clamp(int(obs_data_get_int(d, keys[i])), 0, 100) : 100;
        bool native = !i && obs_source_get_monitoring_enabled(s);
        bool enabled = obs_data_get_bool(d, onKey(i));
        bool next = adjust ? enabled : (native || !enabled);
        bool useDock = QString(obs_data_get_string(d, deviceKey(i))).isEmpty();
        int v = current;
        if (adjust) {
            bool ok = false;
            v = QInputDialog::getInt(this, names[i], QString(obs_source_get_name(s)) + " · 음량 (%)", current,
                                     0, 100, 1, &ok);
            if (!ok || closing || obs_source_removed(s))
                return;
        }
        if (!adjust && next && useDock && devices[i]->currentData().toString().isEmpty()) {
            QMessageBox::information(this, title, "하단에서 출력 장치를 먼저 지정하세요.");
            return;
        }
        if (!adjust && next && i && !strcmp(obs_source_get_unversioned_id(s), "wasapi_input_capture") &&
            QMessageBox::warning(this, title,
                                 "마이크를 스피커로 보내면 하울링이 생길 수 있습니다. 계속할까요?",
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        bool take = !adjust && next && native;
        if (take &&
            ((useDock && devices[0]->currentData().toString().isEmpty()) ||
             QMessageBox::question(this, title,
                                   "OBS 기본 모니터링을 끄고 SJ 모니터 출력으로 전환할까요? 방송 트랙은 "
                                   "유지됩니다. 장치 연결에 실패하면 소스 메뉴에서 복원하세요.",
                                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes))
            return;
        if (closing || obs_source_removed(s))
            return;
        f = filter(s, true);
        if (!f)
            return;
        OBSDataAutoRelease patch = obs_data_create();
        if (take) {
            if (!obs_source_enabled(f)) {
                QMessageBox::warning(this, title, "SJ 필터를 먼저 활성화하세요.");
                return;
            }
            obs_source_set_monitoring_enabled(s, false);
            obs_data_set_bool(patch, "taken", true);
        }
        obs_data_set_bool(patch, onKey(i), next);
        obs_data_set_int(patch, keys[i], v);
        obs_source_update(f, patch);
        requestSave();
        sync();
    }
    void menu(QPoint p) {
        auto item = tree->itemAt(p);
        if (!item || !item->parent() || locked->isChecked())
            return;
        OBSSourceAutoRelease s = obs_get_source_by_uuid(item->data(0, Qt::UserRole).toString().toUtf8());
        if (!s)
            return;
        auto f = filter(s);
        if (!f)
            return;
        OBSDataAutoRelease d = obs_source_get_settings(f);
        bool taken = obs_data_get_bool(d, "taken");
        QMenu m;

        auto alias = m.addAction("별칭 편집");
        m.addAction("그룹 지정");
        auto restore = taken ? m.addAction("OBS 모니터링 복원") : nullptr;
        auto remove = m.addAction("SJ 필터 제거");
        auto choice = m.exec(tree->viewport()->mapToGlobal(p));
        if (!choice || closing)
            return;
        if (choice == remove) {
            if (QMessageBox::question(this, title, "SJ 출력을 제거하고 인계한 OBS 모니터링을 복원할까요?") !=
                QMessageBox::Yes)
                return;
            obs_source_filter_remove(s, f);
            if (taken)
                restoreMonitor(s);
        } else {
            OBSDataAutoRelease patch = obs_data_create();
            if (choice == restore) {
                obs_data_set_bool(patch, "taken", false);
                obs_data_set_bool(patch, onKey(0), false);
                restoreMonitor(s);
            } else {
                auto k = choice == alias ? "alias" : "group";
                bool ok;
                auto text = QInputDialog::getText(this, title, choice->text(), QLineEdit::Normal,
                                                  obs_data_get_string(d, k), &ok);
                if (!ok)
                    return;
                obs_data_set_string(patch, k, text.toUtf8());
            }
            obs_source_update(f, patch);
        }
        requestSave();
        sync();
    }
    void persist(obs_data_t *settings, bool saving) {
        for (int i = 0; i < N; i++) {
            auto key = QByteArray("sj-router-") + keys[i];
            if (saving) {
                obs_data_set_string(settings, key, devices[i]->currentData().toString().toUtf8());
                obs_data_set_int(settings, key + "-gain", master[i]->value());
                obs_data_set_bool(settings, key + "-mute", mute[i]->isChecked());
            } else {
                obs_data_set_default_string(settings, key, i ? "" : "@obs");
                obs_data_set_default_int(settings, key + "-gain", 70);
                selectDevice(i, obs_data_get_string(settings, key));
                master[i]->setValue(int(obs_data_get_int(settings, key + "-gain")));
                mute[i]->setChecked(obs_data_get_bool(settings, key + "-mute"));
            }
        }
        if (saving) {
            obs_data_set_string(settings, "sj-presets",
                                QJsonDocument(presets).toJson(QJsonDocument::Compact));
            obs_data_set_bool(settings, "sj-deck", deck->isChecked());
            obs_data_set_bool(settings, "sj-locked", locked->isChecked());
        } else {
            presets = QJsonDocument::fromJson(obs_data_get_string(settings, "sj-presets")).object();
            
            loadingDeck = true;
            deck->setChecked(obs_data_get_bool(settings, "sj-deck"));
            loadingDeck = false;
            locked->setChecked(obs_data_get_bool(settings, "sj-locked"));
        }
    }
    void shutdown() {
        remote->close();
        closing = true;
        timer.stop();
        meterTimer.stop();
        bars.clear();
        taps.clear();
        for (auto &pool : directBuses)
            pool.clear();
        for (auto &bus : buses)
            bus.reset();
    }
};
QPointer<Dock> dock;
obs_hotkey_id hotkeys[3] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};
void shortcut(void *, obs_hotkey_id id, obs_hotkey_t *, bool pressed) {
    if (!pressed)
        return;
    QMetaObject::invokeMethod(
        qApp,
        [id] {
            if (!dock || dock->closing)
                return;
            if (id == hotkeys[0])
                dock->resetColumn(0);
            if (id == hotkeys[1])
                dock->mute[0]->toggle();
            if (id == hotkeys[2])
                dock->mute[1]->setChecked(true);
        },
        Qt::QueuedConnection);
}
void save(obs_data_t *d, bool saving, void *) {
    if (dock && !dock->closing)
        dock->persist(d, saving);
}
void event(enum obs_frontend_event e, void *) {
    if (dock && e == OBS_FRONTEND_EVENT_EXIT)
        dock->shutdown();
}
} // namespace
bool obs_module_load() {
    if ((obs_get_version() >> 24) != 33)
        return false;
    obs_audio_info info{};
    if (!obs_get_audio_info(&info))
        return false;
    dock = new Dock(int(info.samples_per_sec));
    if (!obs_frontend_add_dock_by_id("sj-audio-router", title, dock)) {
        delete dock;
        return false;
    }
    registerFilter();
    hotkeys[0] =
        obs_hotkey_register_frontend("sj.router.reset", "SJ Router · 모니터 초기화", shortcut, nullptr);
    hotkeys[1] =
        obs_hotkey_register_frontend("sj.router.mute", "SJ Router · 모니터 음소거 전환", shortcut, nullptr);
    hotkeys[2] =
        obs_hotkey_register_frontend("sj.router.pa", "SJ Router · PA 긴급 음소거", shortcut, nullptr);
    obs_frontend_add_save_callback(save, nullptr);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
void obs_module_unload() {
    for (auto id : hotkeys)
        if (id != OBS_INVALID_HOTKEY_ID)
            obs_hotkey_unregister(id);
    obs_frontend_remove_save_callback(save, nullptr);
    obs_frontend_remove_event_callback(event, nullptr);
    if (dock) {
        dock->shutdown();
        obs_frontend_remove_dock("sj-audio-router");
    }
}

