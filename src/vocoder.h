// AMBE/IMBE speech through mbelib, with automatic level.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
extern "C" {
#include <mbelib.h>
}

class Vocoder {
public:
    Vocoder() { reset(); }
    void reset() { mbe_initMbeParms(&cur_, &prev_, &enh_); level_ = 0; }
    // Both return the number of bit errors corrected in the frame.
    int ambe2450(char fr[4][24], float out[160]) {
        char d[49] = {}, err[64] = {};
        int e = 0, e2 = 0;
        mbe_processAmbe3600x2450Framef(out, &e, &e2, err, fr, d, &cur_, &prev_, &enh_, 3);
        normalise(out);
        return e2;
    }
    int imbe4400(char fr[8][23], float out[160]) {
        char d[88] = {}, err[64] = {};
        int e = 0, e2 = 0;
        mbe_processImbe7200x4400Framef(out, &e, &e2, err, fr, d, &cur_, &prev_, &enh_, 3);
        normalise(out);
        return e2;
    }
private:
    void normalise(float* x) {
        float peak = 0;
        for (int i = 0; i < 160; i++) peak = std::max(peak, std::fabs(x[i]));
        level_ = std::max(peak, level_ * 0.985f);
        float g = std::min(0.7f / std::max(level_, 1.f), 1 / 60.f);
        if (gain_ == 0) gain_ = g;
        for (int i = 0; i < 160; i++) x[i] = std::clamp(x[i] * (gain_ + (g - gain_) * i / 160.f), -1.f, 1.f);
        gain_ = g;
    }
    mbe_parms cur_, prev_, enh_;
    float level_ = 0, gain_ = 0;
};
