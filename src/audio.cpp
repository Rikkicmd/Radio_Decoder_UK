// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

std::vector<std::string> AudioOut::devices() {
    std::vector<std::string> v{"Windows default"};
#ifdef _WIN32
    for (UINT i = 0; i < waveOutGetNumDevs(); i++) {
        WAVEOUTCAPSW c;
        char b[200] = "?";
        if (waveOutGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR) WideCharToMultiByte(CP_UTF8, 0, c.szPname, -1, b, sizeof b, nullptr, nullptr);
        v.push_back(b);
    }
#endif
    return v;
}

void AudioOut::play(const float* p, int n) {
    std::lock_guard<std::mutex> l(m_);
    if (q_.size() < 16000) q_.insert(q_.end(), p, p + n);
}

bool AudioOut::start(int dev) {
    stop();
    void* handle = nullptr;
    bool ok = true;
#ifdef _WIN32
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = 8000; f.wBitsPerSample = 16; f.nBlockAlign = 2; f.nAvgBytesPerSec = 16000;
    HWAVEOUT h = nullptr;
    ok = waveOutOpen(&h, dev <= 0 ? WAVE_MAPPER : UINT(dev - 1), &f, 0, 0, CALLBACK_NULL | (dev > 0 ? WAVE_MAPPED : 0)) == MMSYSERR_NOERROR;
    handle = ok ? h : nullptr;
#else
    (void)dev;
#endif
    quit_ = false;
    t_ = std::thread([this, handle] { run(handle); });
    return ok;
}
void AudioOut::stop() { quit_ = true; if (t_.joinable()) t_.join(); level_ = 0; }

void AudioOut::run(void* handle) {
    constexpr int kBlock = 160, kBlocks = 8;             // 20 ms blocks, at most 160 ms in the sound card
    std::vector<short> buf(kBlock * kBlocks);
#ifdef _WIN32
    HWAVEOUT h = HWAVEOUT(handle);
    WAVEHDR hdr[kBlocks] = {};
    for (int i = 0; i < kBlocks; i++) {
        hdr[i].lpData = reinterpret_cast<char*>(&buf[size_t(i * kBlock)]);
        hdr[i].dwBufferLength = kBlock * 2;
        if (h) waveOutPrepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        hdr[i].dwFlags |= WHDR_DONE;
    }
#else
    (void)handle;
#endif
    bool playing = false;
    int next = 0, idle = 0;
    while (!quit_) {
        float x[kBlock];
        bool have = false;
#ifdef _WIN32
        bool room = !h || (hdr[next].dwFlags & WHDR_DONE);
#else
        bool room = true;
#endif
        if (room) {
            std::lock_guard<std::mutex> l(m_);
            // Digital voice arrives in bursts of 60 to 100 ms, so a little is held back before playing starts.
            if (!playing && (q_.size() >= 1120 || (!q_.empty() && ++idle > 40))) { playing = true; idle = 0; }
            if (playing) {
                if (q_.size() >= kBlock || !q_.empty()) {
                    size_t n = std::min<size_t>(kBlock, q_.size());
                    std::copy(q_.begin(), q_.begin() + long(n), x);
                    std::fill(x + n, x + kBlock, 0.f);
                    q_.erase(q_.begin(), q_.begin() + long(n));
                    have = true;
                } else playing = false;
            }
        }
        if (!have) { level_ = level_ * 0.8f; std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        float pk = 0;
        for (int i = 0; i < kBlock; i++) { pk = std::max(pk, std::fabs(x[i])); buf[size_t(next * kBlock + i)] = short(std::clamp(x[i], -1.f, 1.f) * 32000); }
        level_ = std::max(pk, level_ * 0.8f);
#ifdef _WIN32
        if (h) waveOutWrite(h, &hdr[next], sizeof(WAVEHDR));
        else
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        next = (next + 1) % kBlocks;
    }
#ifdef _WIN32
    if (h) { waveOutReset(h); for (auto& b : hdr) waveOutUnprepareHeader(h, &b, sizeof b); waveOutClose(h); }
#endif
}
