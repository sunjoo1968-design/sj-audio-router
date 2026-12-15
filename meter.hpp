#pragma once
#include <QPainter>
#include <QWidget>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <obs-audio-controls.h>

// libobs provides post-fader dB readings. Only numbers cross the audio/UI boundary.
struct MeterFeed {
    struct Channel {
        std::atomic<float> peak{-60}, rms{-60};
    };
    Channel channel[2];
    std::atomic<bool> muted{false};
    obs_volmeter_t *handle = nullptr;

    static void receive(void *ctx, const float *rms, const float *peak, const float *) {
        auto &feed = *static_cast<MeterFeed *>(ctx);
        for (int i = 0; i < 2; i++) {
            auto &c = feed.channel[i];
            c.rms.store(std::clamp(rms[i], -60.f, 0.f), std::memory_order_relaxed);
            float sample = std::clamp(peak[i], -60.f, 0.f);
            float prev = c.peak.load(std::memory_order_relaxed);
            while (prev < sample && !c.peak.compare_exchange_weak(prev, sample, std::memory_order_relaxed)) {
            }
        }
    }
    explicit MeterFeed(obs_source_t *source) {
        handle = obs_volmeter_create(OBS_FADER_LOG);
        if (handle) {
            obs_volmeter_add_callback(handle, receive, this);
            obs_volmeter_attach_source(handle, source);
        }
    }
    ~MeterFeed() {
        if (handle) {
            obs_volmeter_remove_callback(handle, receive, this);
            obs_volmeter_destroy(handle);
        }
    }
};

struct MeterBar : QWidget {
    struct Lane {
        float peak = -60, rms = -60, hold = -60;
        qint64 heldAt = -20001, clipUntil = 0;
        bool clip = false;
        void advance(float sample, float average, float elapsed, qint64 now) {
            peak = std::max(sample, peak - elapsed * 11.76f);
            rms += (average - rms) * (1.f - std::exp(-elapsed * 15.35f));
            if (rms < -59.9f)
                rms = -60;
            if (sample >= hold || now - heldAt >= 20000) {
                hold = sample;
                heldAt = now;
            }
            if (sample >= 0)
                clipUntil = now + 1000;
            clip = now < clipUntil;
        }
    };
    Lane lanes[2];
    qint64 last = -1, lastAudio = -1000;
    bool muted = false;
    explicit MeterBar() {
        setFixedHeight(14);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void tick(MeterFeed &feed, qint64 now) {
        float elapsed = last < 0 ? .016f : float(now - last) * .001f;
        last = now;
        bool changed = muted != feed.muted.load();
        muted = feed.muted.load();
        for (int i = 0; i < 2; i++) {
            auto &c = feed.channel[i];
            float sample = c.peak.exchange(-60.f, std::memory_order_relaxed);
            if (sample > -60)
                lastAudio = now;
            float rms = now - lastAudio > 80 ? -60.f : c.rms.load(std::memory_order_relaxed);
            auto old = lanes[i];
            lanes[i].advance(sample, rms, elapsed, now);
            changed |= old.peak != lanes[i].peak || old.rms != lanes[i].rms || old.hold != lanes[i].hold ||
                       old.clip != lanes[i].clip;
        }
        if (changed)
            update();
    }
    void paintEvent(QPaintEvent *) override {
        if (width() < 12)
            return;
        QPainter p(this);
        int span = width() - 6;
        auto x = [span](float db) { return qRound((db + 60) * span / 60.f); };
        constexpr float stops[] = {-60, -20, -9, 0};
        const QColor fg[] = {QColor("#41d45c"), QColor("#f8d244"), QColor("#fa534b")};
        const QColor bg[] = {QColor("#213f2d"), QColor("#524823"), QColor("#522b2d")};
        for (int i = 0; i < 2; i++) {
            auto &lane = lanes[i];
            int y = i * 8;
            for (int k = 0; k < 3; k++) {
                int a = x(stops[k]), b = x(stops[k + 1]);
                p.fillRect(a, y, b - a, 6, muted ? QColor("#373a41") : bg[k]);
                int end = std::clamp(x(lane.peak), a, b);
                p.fillRect(a, y, end - a, 6, muted ? QColor("#777d87") : fg[k]);
            }
            if (lane.rms > -60)
                p.fillRect(std::max(0, x(lane.rms) - 2), y, 2, 6, QColor("#122130"));
            if (lane.hold > -60)
                p.fillRect(std::max(0, x(lane.hold) - 2), y, 2, 6,
                           muted ? QColor("#9a9da3") : QColor("#ecf3fb"));
            p.fillRect(span + 2, y, 4, 6, lane.clip && !muted ? QColor("#ff3939") : QColor("#454956"));
        }
    }
};
