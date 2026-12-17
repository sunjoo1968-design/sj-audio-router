#include "router.cpp"
#include <iostream>
int main(int argc, char **argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    QApplication app(argc, argv);
    auto dll = LoadLibraryW(
        (QCoreApplication::applicationDirPath() + "/sj-audio-router.dll").toStdWString().c_str());
    if (!dll || !GetProcAddress(dll, "obs_module_load"))
        return 10;
    using ModuleVersion = uint32_t (*)();
    auto version = reinterpret_cast<ModuleVersion>(GetProcAddress(dll, "obs_module_ver"));
    if (!version || (version() >> 24) != 33 || (obs_get_version() >> 24) != 33)
        return 13;
    std::cout << "Module API 33, runtime " << obs_get_version_string() << "\n";
    FreeLibrary(dll);
    if (!obs_startup("en-US", nullptr, nullptr))
        return 1;
    obs_audio_info audio{48000, SPEAKERS_STEREO};
    if (!obs_reset_audio(&audio))
        return 2;
    registerFilter();
    obs_source_info input{};
    input.id = "sj-test";
    input.type = OBS_SOURCE_TYPE_INPUT;
    input.output_flags = OBS_SOURCE_AUDIO;
    input.get_name = [](void *) { return "SJ test"; };
    input.create = [](obs_data_t *, obs_source_t *s) { return (void *)s; };
    input.destroy = [](void *) {};
    obs_register_source(&input);
    auto mediaType = input;
    mediaType.id = "ffmpeg_source";
    obs_register_source(&mediaType);
    {
        Dock ui(48000, [] {});
        ui.devices[0]->setCurrentIndex(1);
        OBSSourceAutoRelease mic = obs_source_create(input.id, "mic", nullptr, nullptr);
        OBSSourceAutoRelease media = obs_source_create(mediaType.id, "opening", nullptr, nullptr);
        OBSSourceAutoRelease other = obs_source_create(input.id, "hidden", nullptr, nullptr);
        obs_set_output_source(3, mic);
        auto test = [&](QString op, QString mode = "") {
            return ui.deckRequest({{"op",op},{"source","mic"},{"mode",mode}});
        };
        ui.devices[0]->addItem("test","mock-endpoint");
        ui.devices[0]->setCurrentIndex(ui.devices[0]->count()-1);
        auto tracksBefore = obs_source_get_audio_mixers(mic);
        ui.locked->setChecked(true);
        if (test("mic","SJ")["ok"].toBool()) return 80;
        ui.locked->setChecked(false);
        if (!test("mic","OBS")["ok"].toBool() || test("status")["mode"] != "OBS") return 81;
        if (!test("mic","toggle")["ok"].toBool() || test("status")["mode"] != "SJ") return 82;
        if (!test("mic","toggle")["ok"].toBool() || test("status")["mode"] != "OBS") return 83;
        test("mic","OFF");
        ui.devices[0]->setCurrentIndex(1);
        if (obs_source_get_audio_mixers(mic) != tracksBefore) return 84;
        if (auto fx = filter(mic)) obs_source_filter_remove(mic,fx);
        ui.sync();
        if (ui.taps.size() != 1)
            return 3;
        // Drive the real OBS audio callback without opening a hardware endpoint.
        auto &tap = *ui.taps.at(obs_source_get_uuid(mic));
        auto queue = std::make_shared<Queue>(48000, 30);
        tap.pipes[0] = queue;
        tap.level[0] = 50;
        float left[480], right[480];
        std::fill_n(left, 480, .5f);
        std::fill_n(right, 480, -.5f);
        obs_source_audio chunk{};
        chunk.data[0] = (uint8_t *)left;
        chunk.data[1] = (uint8_t *)right;
        chunk.samples_per_sec = 48000;
        chunk.frames = 480;
        chunk.format = AUDIO_FORMAT_FLOAT_PLANAR;
        chunk.speakers = SPEAKERS_STEREO;
        chunk.timestamp = GetTickCount64() * 1000000ULL;
        obs_source_output_audio(mic, &chunk);
        if (queue->count != 480 || queue->buf[0].l != .25f || queue->buf[0].r != -.25f)
            return 12;
        MeterBar testBar;
        testBar.tick(tap.meter, 100);
        if (std::abs(testBar.lanes[0].peak + 6.0206f) > .02f)
            return 40;
        testBar.tick(tap.meter, 600);
        if (std::abs(testBar.lanes[0].peak + 11.9006f) > .03f || testBar.lanes[0].hold < -6.1f)
            return 41;
        float testLevels[2] = {0, -30};
        MeterFeed::receive(&tap.meter, testLevels, testLevels, nullptr);
        testBar.tick(tap.meter, 800);
        if (!testBar.lanes[0].clip || testBar.lanes[1].clip || testBar.lanes[1].peak >= -9)
            return 42;
        testBar.tick(tap.meter, 21000);
        if (testBar.lanes[0].clip || testBar.lanes[0].hold != -60)
            return 43;
        MeterFeed::receive(&tap.meter, testLevels, testLevels, nullptr);
        ui.updateMeters();
        if (tap.meter.channel[0].peak.load() != -60.f)
            return 45;
        auto pickerMatches = [&](int expected) {
            bool matched = false;
            QTimer::singleShot(0, &ui, [&] {
                auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto list = dialog->findChild<QListWidget *>();
                matched =
                    list && list->count() == expected && (!expected || list->item(0)->text() == "opening");
                dialog->reject();
            });
            ui.picker();
            return matched;
        };
        if (!pickerMatches(1))
            return 35;
        auto mask = obs_source_get_audio_mixers(media);
        auto f = filter(media, true);
        if (!f)
            return 4;
        OBSDataAutoRelease d = obs_data_create();
        obs_data_set_int(d, "pa", 75);
        obs_data_set_bool(d, "pa_on", true);
        OBSDataAutoRelease old = obs_data_create();
        obs_data_set_int(old, "monitor", 62);
        obs_data_set_int(old, "pa_previous", 47);
        migrateRoutes(old);
        if (!obs_data_get_bool(old, "monitor_on") || obs_data_get_bool(old, "pa_on") ||
            obs_data_get_int(old, "pa") != 47)
            return 20;
        if (!pickerMatches(0))
            return 36;
        auto props = obs_source_properties(f);
        if (!props || obs_properties_get(props, "star") || obs_properties_get(props, "alias") ||
            obs_properties_get(props, "group"))
            return 21;
        if (obs_properties_get(props, "monitor_group") || obs_properties_get(props, "monitor_on") ||
            obs_properties_get(props, "monitor_device") || obs_properties_get(props, "monitor"))
            return 30;
        const QString expected[] = {"모니터", "PA", "AUX A", "AUX B"};
        for (int i = 0; i < N; i++)
            if (ui.view->tabText(i + 1) != expected[i] || ui.tree->headerItem()->text(i + 2) != expected[i])
                return 31;
        for (int i = 1; i < N; i++) {
            auto group = obs_properties_get(props, QByteArray(keys[i]) + "_group");
            if (!group || !QString(obs_property_description(group)).startsWith(expected[i]))
                return 32;
            auto toggle = obs_properties_get(props, onKey(i));
            auto device = obs_properties_get(props, deviceKey(i));
            if (!toggle || !device || obs_property_get_type(toggle) != OBS_PROPERTY_BOOL ||
                obs_property_get_type(device) != OBS_PROPERTY_LIST)
                return 22;
            auto level = obs_properties_get(props, keys[i]);
            OBSDataAutoRelease card = obs_data_create();
            obs_data_set_int(card, keys[i], 64);
            for (bool active : {false, true, false}) {
                obs_data_set_bool(card, onKey(i), active);
                obs_properties_apply_settings(props, card);
                if (!level || obs_property_enabled(level) != active || !obs_property_enabled(toggle) ||
                    !obs_property_enabled(device) ||
                    !QString(obs_property_description(group)).endsWith(active ? "ON" : "OFF") ||
                    obs_data_get_int(card, keys[i]) != 64)
                    return 44;
            }
        }
        obs_properties_destroy(props);
        obs_data_set_string(d, "monitor_device", "old-monitor");
        obs_data_set_bool(d, "monitor_on", true);
        obs_data_set_int(d, "aux", 43);
        obs_data_set_int(d, "aux2", 64);
        obs_data_set_string(d, "aux_device", "test-A");
        obs_data_set_string(d, "aux2_device", "test-B");
        obs_source_update(f, d);
        ui.sync();
        if (!ui.directBuses[0].contains("old-monitor") || ui.summary->topLevelItemCount() != 3)
            return 33;
        auto savedAux = ui.snapshot();
        obs_data_set_string(d, "aux_device", "");
        obs_data_set_string(d, "aux2_device", "");
        obs_source_update(f, d);
        ui.recall(savedAux);
        OBSDataAutoRelease restored = obs_source_get_settings(f);
        if (QString(obs_data_get_string(restored, "aux_device")) != "test-A" ||
            QString(obs_data_get_string(restored, "aux2_device")) != "test-B" ||
            obs_data_get_int(restored, "aux") != 43 || obs_data_get_int(restored, "aux2") != 64)
            return 34;
        obs_data_set_string(d, "monitor_device", "");
        obs_data_set_bool(d, "monitor_on", false);
        obs_source_update(f, d);
        ui.sync();
        if (ui.taps.size() != 2 || ui.tree->topLevelItemCount() != 2)
            return 5;
        ui.selectDevice(1, "sj-test-no-physical-endpoint");
        ui.sync();
        auto route = [&] {
            return qobject_cast<QPushButton *>(ui.tree->itemWidget(ui.tree->topLevelItem(1)->child(0), 3));
        };
        if (!route() || !route()->text().contains("ON"))
            return 6;
        auto vol = obs_source_get_volume(media);
        auto muted = obs_source_muted(media);
        auto syncOffset = obs_source_get_sync_offset(media);
        ui.locked->setChecked(true);
        if (route()->isEnabled())
            return 14;
        ui.locked->setChecked(false);
        route()->click();
        if (route()->text() != "OFF")
            return 15;
        route()->click();
        OBSDataAutoRelease settings = obs_source_get_settings(f);
        if (obs_data_get_int(settings, "pa") != 75)
            return 16;
        OBSDataAutoRelease patch = obs_data_create();
        obs_data_set_int(patch, "pa", 0);
        obs_data_set_string(patch, "pa_device", "sj-test-direct");
        obs_source_update(f, patch);
        ui.sync();
        if (!route()->text().contains("ON") || !ui.directBuses[1].contains("sj-test-direct"))
            return 23;
        if (ui.summary->topLevelItemCount() != 1 || !ui.summary->topLevelItem(0)->text(3).contains("opening"))
            return 28;
        ui.view->setCurrentIndex(1);
        if (ui.summary->topLevelItemCount() != 1)
            return 29;
        ui.view->setCurrentIndex(0);
        auto snap = ui.snapshot();
        route()->click();
        if (obs_data_get_bool(settings, "pa_on") || !ui.directBuses[1].empty())
            return 24;
        route()->click();
        if (!obs_data_get_bool(settings, "pa_on") || obs_data_get_int(settings, "pa") != 0)
            return 25;
        obs_data_set_int(patch, "pa", 35);
        obs_data_set_string(patch, "pa_device", "");
        obs_source_update(f, patch);
        ui.recall(snap);
        ui.sync();
        if (obs_data_get_int(settings, "pa") != 0 || !ui.directBuses[1].contains("sj-test-direct"))
            return 26;
        ui.percent[1]->setValue(47);
        if (ui.directBuses[1].at("sj-test-direct")->volume != 47)
            return 27;
        if (ui.master[1]->value() != 47 || ui.buses[1]->volume != 47)
            return 17;
        ui.master[1]->setValue(55);
        if (ui.percent[1]->text() != "55%" || ui.graph->window() != &ui || ui.graph->pixmap().isNull())
            return 18;
        ui.mute[1]->click();
        if (obs_source_get_volume(media) != vol || obs_source_muted(media) != muted ||
            obs_source_get_sync_offset(media) != syncOffset || obs_source_get_audio_mixers(media) != mask)
            return 19;
        ui.resize(670, 700);
        ui.setAttribute(Qt::WA_DontShowOnScreen);
        ui.show();
        app.processEvents();
        ui.sync();

        OBSDataAutoRelease saved = obs_save_source(media);
        OBSDataArrayAutoRelease array = obs_data_get_array(saved, "filters");
        if (!array || obs_data_array_count(array) != 1)
            return 7;
        ui.master[1]->setValue(35);
        ui.presets["test"] = ui.snapshot();
        ui.persist(d, true);
        ui.master[1]->setValue(80);
        ui.persist(d, false);
        if (ui.master[1]->value() != 35)
            return 8;
        ui.master[1]->setValue(60);
        ui.recall(ui.presets["test"].toObject());
        if (ui.master[1]->value() != 35)
            return 11;
        obs_source_filter_remove(media, f);
        ui.sync();
        if (ui.taps.size() != 1 || obs_source_get_audio_mixers(media) != mask)
            return 9;
        obs_set_output_source(3, nullptr);
        ui.shutdown();
    }
    if (qEnvironmentVariableIsSet("SJ_UI_PREVIEW")) {
        // Illustrative UI fixture only. No physical device or OBS configuration is opened.
        Dock demo(48000, [] {});
        demo.timer.stop();
        demo.meterTimer.stop();
        demo.resize(740, 970);
        demo.setAttribute(Qt::WA_DontShowOnScreen);
        demo.show();
        app.processEvents();
        std::vector<Row> sample = {{"1", "USB 마이크", "", 0, false, true, {85, 0, 0, 0}},
                                   {"2", "HDMI 오디오", "", 1, false, true, {75, 0, 0, 0}},
                                   {"3", "오프닝 영상", "", 2, false, true, {70, 90, 0, 0}},
                                   {"4", "클로징 영상", "", 2, false, true, {0, 90, 0, 0}},
                                   {"5", "배경음악", "", 2, false, true, {70, 80, 50, 0}}};
        for (auto &row : sample)
            for (int i = 0; i < N; i++)
                row.on[i] = row.levels[i] > 0;
        demo.endpointNames["usb"] = "USB Audio Interface";
        demo.endpointNames["pa"] = "Realtek Speakers";
        sample[4].direct[2] = "usb";
        sample[2].direct[1] = sample[3].direct[1] = "pa";
        demo.summarize(sample);
        demo.draw(sample);
        const char *labels[] = {"USB Audio", "Realtek Audio", "HDMI", "사용 안 함"};
        int gains[] = {75, 90, 50, 0};
        int delays[] = {28, 52, 40, -1};
        for (int j = 0; j < 149; j++)
            demo.timeline.append((j - 149) * 400);
        for (int i = 0; i < N; i++) {
            auto &bus = *demo.buses[i];
            bus.worker.request_stop();
            bus.worker.join();
            bus.delay = delays[i];
            bus.state = i < 3 ? 2 : 0;
            demo.status[i]->setText(i < 3 ? QString::number(delays[i]) + " ms" : "미지정");
            demo.devices[i]->setItemText(demo.devices[i]->currentIndex(), labels[i]);
            demo.master[i]->setValue(gains[i]);
            for (int j = 0; j < 149; j++)
                demo.history[i].append(i == 3 ? -1 : delays[i] + (j * 17 + i * 5) % 3 - 1);
        }
        for (auto &[id, bar] : demo.bars) {
            for (int i = 0; i < 2; i++) {
                auto &lane = bar->lanes[i];
                lane.peak = -4.f - 4.f * id.toInt() - i * 3;
                lane.hold = lane.peak + 5;
                lane.rms = lane.peak - 8;
            }
            bar->update();
        }
        app.processEvents();
        demo.updateStats();
        demo.grab().save("router-preview.png");
        demo.shutdown();
    }
    obs_shutdown();
    CoUninitialize();
    std::cout << "OBS33 matrix, filter persistence and tracks OK\n";
}

