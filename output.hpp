#pragma once
#include "signal.hpp"
#include <array>
#include <atomic>
#include <audioclient.h>
#include <memory>
#include <mmdeviceapi.h>
#include <string>
#include <thread>
#include <windows.h>
#include <wrl/client.h>

using Pipe = std::shared_ptr<Queue>;
using Microsoft::WRL::ComPtr;
struct Bus {
    std::atomic<int> volume{70}, delay{0}, state{0};
    std::atomic<bool> mute{false};
    std::atomic<unsigned> reset{0};
    std::mutex mutex;
    std::wstring device;
    std::vector<Pipe> pipes;
    unsigned revision = 0;
    int hz;
    std::jthread worker;
    explicit Bus(int rate) : hz(rate), worker([this](std::stop_token stop) { run(stop); }) {}
    void configure(std::wstring id, std::vector<Pipe> next) {
        std::lock_guard lock(mutex);
        if (id != device || next.empty() != pipes.empty())
            ++revision;
        device = std::move(id);
        pipes = std::move(next);
    }
    void run(std::stop_token stop) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            state = -1;
            return;
        }
        while (!stop.stop_requested()) {
            std::wstring id;
            unsigned rev;
            {
                std::lock_guard lock(mutex);
                if (!pipes.empty())
                    id = device;
                rev = revision;
            }
            delay = 0;
            if (id.empty()) {
                state = 0;
                Sleep(40);
                continue;
            }
            state = 1;
            if (!play(stop, id, rev)) {
                state = -1;
                for (int i = 0; i < 30 && !stop.stop_requested(); i++)
                    Sleep(30);
            }
        }
        CoUninitialize();
    }
    bool play(std::stop_token stop, const std::wstring &id, unsigned rev) {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> endpoint;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioRenderClient> render;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&enumerator))))
            return false;
        if (FAILED(id == L"default" ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &endpoint)
                                    : enumerator->GetDevice(id.c_str(), &endpoint)))
            return false;
        if (FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                      (void **)client.GetAddressOf())))
            return false;
        WAVEFORMATEX fmt{WAVE_FORMAT_IEEE_FLOAT, 2, DWORD(hz), DWORD(hz * 8), 8, 32, 0};
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                      AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                          AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                      300000, 0, &fmt, nullptr)))
            return false;
        UINT32 capacity;
        if (FAILED(client->GetBufferSize(&capacity)) || FAILED(client->GetService(IID_PPV_ARGS(&render))))
            return false;
        std::vector<Frame> mix(capacity);
        std::vector<Pipe> active;
        unsigned generation = reset;
        {
            std::lock_guard lock(mutex);
            for (auto &p : pipes) {
                std::lock_guard guard(p->mutex);
                p->clear();
            }
        }
        if (FAILED(client->Start()))
            return false;
        state = 2;
        float gain = 0;
        while (!stop.stop_requested() && generation == reset) {
            {
                std::lock_guard lock(mutex);
                if (rev != revision)
                    break;
                active = pipes;
            }
            UINT32 padding;
            if (FAILED(client->GetCurrentPadding(&padding)) || padding > capacity)
                return false;
            UINT32 n = capacity - padding;
            if (n) {
                std::fill_n(mix.begin(), n, Frame{});
                int peak = 0;
                for (auto &p : active)
                    peak = std::max(peak, p->mix(mix.data(), n));
                delay = peak;
                BYTE *bytes = nullptr;
                if (FAILED(render->GetBuffer(n, &bytes)))
                    return false;
                auto out = reinterpret_cast<Frame *>(bytes);
                float target = mute ? 0.f : volume.load() * .01f;
                for (UINT32 i = 0; i < n; i++) {
                    gain += std::clamp(target - gain, -.002f, .002f);
                    out[i] = {std::clamp(mix[i].l * gain, -1.f, 1.f), std::clamp(mix[i].r * gain, -1.f, 1.f)};
                }
                if (FAILED(render->ReleaseBuffer(n, 0)))
                    return false;
            }
            Sleep(3);
        }
        client->Stop();
        return true;
    }
};
