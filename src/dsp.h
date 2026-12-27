// Signal processing between the radio and the decoders.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core.h"

// Radix-2 FFT, power of two sizes.
class Fft {
public:
    explicit Fft(int n);
    void run(cf32* x) const;
    int size() const { return n_; }
private:
    int n_;
    std::vector<cf32> tw_;
    std::vector<int> rev_;
};

// Shifts one channel to zero, filters it and resamples it to 48 kHz. Works for any input rate from 48 kHz up.
class Channelizer {
public:
    void configure(double inRate, double offsetHz, double bandwidthHz);
    void setOffset(double hz);
    void process(const cf32* in, size_t n, std::vector<cf32>& out);
private:
    static constexpr int kPhases = 128;
    double inRate_ = 0, midRate_ = 0;
    int decim_ = 1, taps1_ = 0, taps2_ = 0;
    std::vector<float> h1_, h2_;                // h2_ holds kPhases+1 rows
    std::vector<cf32> buf1_, buf2_;
    size_t pos1_ = 0;
    double pos2_ = 0;
    cf32 osc_{1, 0}, step_{1, 0};
};

// FM demodulator: output in Hz of deviation.
class FmDemod {
public:
    void process(const std::vector<cf32>& in, std::vector<float>& hz);
private:
    cf32 last_{1, 0};
};

// Plain FM voice for listening to analogue signals: de-emphasis, 300-3000 Hz, 8 kHz output.
class FmAudio {
public:
    void process(const float* hz, size_t n, std::vector<float>& pcm8k);
private:
    float de_ = 0, hpx_ = 0, hpy_ = 0;
    std::vector<float> hist_ = std::vector<float>(96, 0.f);
    int pos_ = 0, k_ = 0;
};
