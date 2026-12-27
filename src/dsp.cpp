// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp.h"
#include <algorithm>
#include <cmath>

Fft::Fft(int n) : n_(n), tw_(size_t(n / 2)), rev_(size_t(n)) {
    for (int i = 0; i < n / 2; i++) tw_[size_t(i)] = std::polar(1.f, float(-2 * M_PI * i / n));
    for (int i = 0, j = 0; i < n; i++) {
        rev_[size_t(i)] = j;
        int b = n >> 1;
        for (; b && (j & b); b >>= 1) j ^= b;
        j |= b;
    }
}
void Fft::run(cf32* x) const {
    for (int i = 0; i < n_; i++) if (rev_[size_t(i)] > i) std::swap(x[i], x[rev_[size_t(i)]]);
    for (int len = 2; len <= n_; len <<= 1) {
        int half = len / 2, st = n_ / len;
        for (int i = 0; i < n_; i += len)
            for (int k = 0; k < half; k++) {
                const cf32 w = tw_[size_t(k * st)], b = x[i + k + half], a = x[i + k];
                cf32 t(b.real() * w.real() - b.imag() * w.imag(), b.real() * w.imag() + b.imag() * w.real());
                x[i + k] = a + t;
                x[i + k + half] = a - t;
            }
    }
}

static double blackman(double x) { return 0.42 + 0.5 * std::cos(M_PI * x) + 0.08 * std::cos(2 * M_PI * x); }   // -1..1
static double sinc(double x) { return std::fabs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x); }

void Channelizer::configure(double fs, double offset, double bw) {
    inRate_ = fs;
    decim_ = std::max(1, int(fs / 200000));
    midRate_ = fs / decim_;
    if (decim_ > 1) {
        // First stage only has to protect the wanted channel from aliases.
        taps1_ = decim_ * 8 | 1;
        h1_.assign(size_t(taps1_), 0.f);
        double fc = 0.5 * midRate_ / fs, sum = 0;
        for (int i = 0; i < taps1_; i++) {
            double t = i - taps1_ / 2, v = sinc(2 * fc * t) * blackman(t / (taps1_ / 2 + 1.0));
            h1_[size_t(i)] = float(v); sum += v;
        }
        for (float& v : h1_) v = float(v / sum);
    } else { taps1_ = 1; h1_.assign(1, 1.f); }
    // Second stage: channel filter evaluated at fractional positions. The skirt is about 3 kHz wide.
    double r = midRate_ / kChanRate;
    double fc = std::min(bw / 2, 0.45 * midRate_) / midRate_;
    taps2_ = int(80 * r) | 1;
    h2_.assign(size_t((kPhases + 1) * taps2_), 0.f);
    for (int p = 0; p <= kPhases; p++) {
        double sum = 0;
        float* h = &h2_[size_t(p * taps2_)];
        for (int i = 0; i < taps2_; i++) {
            double t = i - taps2_ / 2 - double(p) / kPhases;
            double w = t / (taps2_ / 2 + 1.0), v = std::fabs(w) >= 1 ? 0 : sinc(2 * fc * t) * blackman(w);
            h[i] = float(v); sum += v;
        }
        for (int i = 0; i < taps2_; i++) h[i] = float(h[i] / sum);
    }
    buf1_.assign(size_t(taps1_ - 1), cf32());
    buf2_.assign(size_t(taps2_), cf32());
    pos1_ = 0; pos2_ = 0;
    osc_ = {1, 0};
    setOffset(offset);
}
void Channelizer::setOffset(double hz) { step_ = std::polar(1.f, float(-2 * M_PI * hz / inRate_)); }

void Channelizer::process(const cf32* in, size_t n, std::vector<cf32>& out) {
    out.clear();
    size_t b0 = buf1_.size();
    buf1_.resize(b0 + n);
    cf32 o = osc_;
    const cf32 s = step_;
    for (size_t i = 0; i < n; i++) {
        const cf32 x = in[i];
        buf1_[b0 + i] = {x.real() * o.real() - x.imag() * o.imag(), x.real() * o.imag() + x.imag() * o.real()};
        o = {o.real() * s.real() - o.imag() * s.imag(), o.real() * s.imag() + o.imag() * s.real()};
        if ((i & 255) == 255) o /= std::abs(o);
    }
    osc_ = o / std::abs(o);
    size_t p = pos1_;
    for (; p + size_t(taps1_) <= buf1_.size(); p += size_t(decim_)) {
        const cf32* x = &buf1_[p];
        float re = 0, im = 0;
        for (int k = 0; k < taps1_; k++) { re += x[k].real() * h1_[size_t(k)]; im += x[k].imag() * h1_[size_t(k)]; }
        buf2_.push_back({re, im});
    }
    size_t drop = std::min(p, buf1_.size());
    buf1_.erase(buf1_.begin(), buf1_.begin() + long(drop));
    pos1_ = p - drop;

    const double adv = midRate_ / kChanRate;
    while (size_t(pos2_) + size_t(taps2_) <= buf2_.size()) {
        size_t i = size_t(pos2_);
        int ph = int((pos2_ - double(i)) * kPhases + 0.5);
        const cf32* x = &buf2_[i];
        const float* h = &h2_[size_t(ph * taps2_)];
        float re = 0, im = 0;
        for (int k = 0; k < taps2_; k++) { re += x[k].real() * h[k]; im += x[k].imag() * h[k]; }
        out.push_back({re, im});
        pos2_ += adv;
    }
    size_t d2 = std::min(size_t(pos2_), buf2_.size());
    buf2_.erase(buf2_.begin(), buf2_.begin() + long(d2));
    pos2_ -= double(d2);
}

void FmDemod::process(const std::vector<cf32>& in, std::vector<float>& hz) {
    hz.resize(in.size());
    for (size_t i = 0; i < in.size(); i++) {
        cf32 d = in[i] * std::conj(last_);
        last_ = in[i];
        hz[i] = std::atan2(d.imag(), d.real()) * float(kChanRate / (2 * M_PI));
    }
}

void FmAudio::process(const float* hz, size_t n, std::vector<float>& out) {
    static const std::vector<float> lp = [] {
        std::vector<float> h(96);
        double s = 0;
        for (int i = 0; i < 96; i++) { double t = i - 47.5; h[size_t(i)] = float(sinc(2 * 3000.0 / kChanRate * t) * blackman(t / 48)); s += h[size_t(i)]; }
        for (float& v : h) v = float(v / s);
        return h;
    }();
    out.clear();
    for (size_t i = 0; i < n; i++) {
        de_ += (hz[i] / 3000.f - de_) * 0.08f;
        hpy_ = 0.965f * (hpy_ + de_ - hpx_);
        hpx_ = de_;
        hist_[size_t(pos_)] = hpy_;
        pos_ = (pos_ + 1) % 96;
        if (++k_ < 6) continue;
        k_ = 0;
        float y = 0;
        for (int k = 0; k < 96; k++) y += lp[size_t(k)] * hist_[size_t((pos_ + k) % 96)];
        out.push_back(std::clamp(y * 1.2f, -1.f, 1.f));
    }
}
