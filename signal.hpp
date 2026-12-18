#pragma once
#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

// Compare slowly changing source/video timestamps, ignoring frame cadence jitter.
struct ClockTrend {
    double baseline = 0, mean = 0;
    long long last = 0, start = 0;
    int sample(long long audio, long long video) {
        if (!audio || !video) return 0;
        const double offset = double(audio - video) / 1000000.;
        if (!last || audio <= last || audio - last > 2000000000LL) {
            start = last = audio;
            baseline = mean = offset;
            return 0;
        }
        mean += (offset - mean) * std::min(1., double(audio - last) / 5000000000.);
        last = audio;
        if (audio - start < 15000000000LL) baseline = mean;
        return int(std::clamp(mean - baseline, -9999., 9999.));
    }
};

struct Frame {
    float l = 0, r = 0;
};
struct Queue {
    std::mutex mutex;
    std::vector<Frame> buf;
    int rate, head = 0, count = 0, target;
    bool playing = false;
    double phase = 0, error = 0;
    unsigned underruns = 0, skips = 0;
    Queue(int hz, int ms) : buf(hz * 2), rate(hz), target(hz * ms / 1000) {}
    void clear() {
        count = head = 0;
        playing = false;
        phase = error = 0;
    }
    void push(const float *l, const float *r, int n, float volume) {
        std::lock_guard lock(mutex);
        for (int i = 0; i < n; i++) {
            if (count == int(buf.size())) {
                head = (head + count - target) % buf.size();
                count = target;
                ++skips;
            }
            buf[(head + count++) % buf.size()] = {l[i] * volume, r[i] * volume};
        }
    }
    // Controller follows queue occupancy, not the host video clock.
    int mix(Frame *out, int n) {
        std::lock_guard lock(mutex);
        if (!playing && !count)
            return 0;
        if (!playing && count < target) {
            // Insert silence before the first sample so a short clip still drains.
            int pad = target - count;
            head = (head + int(buf.size()) - pad) % buf.size();
            for (int i = 0; i < pad; i++)
                buf[(head + i) % buf.size()] = {};
            count = target;
        }
        playing = true;
        if (count > target + rate / 4) {
            head = (head + count - target) % buf.size();
            count = target;
            ++skips;
        }
        error += (count - target - error) * std::min(1., double(n) / rate * 2);
        double step = 1 + std::clamp(error / rate * .12, -.003, .003);
        for (int i = 0; i < n; i++) {
            if (count == 1) {
                out[i].l += buf[head].l;
                out[i].r += buf[head].r;
                clear();
                break;
            }
            if (count < 2) {
                ++underruns;
                clear();
                break;
            }
            auto a = buf[head], b = buf[(head + 1) % buf.size()];
            out[i].l += a.l + (b.l - a.l) * float(phase);
            out[i].r += a.r + (b.r - a.r) * float(phase);
            phase += step;
            int advance = int(phase);
            phase -= advance;
            count -= advance;
            head = (head + advance) % buf.size();
        }
        return count * 1000 / rate;
    }
};
inline int category(bool mic, bool monitored, bool registered) {
    return mic ? 0 : monitored ? 1 : registered ? 2 : -1;
}
