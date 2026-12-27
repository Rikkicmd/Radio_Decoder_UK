// SPDX-License-Identifier: GPL-3.0-or-later
#include "fsk4.h"
#include "core.h"
#include <algorithm>

Fsk4Receiver::Fsk4Receiver(double baud, double a, Filter f, float nominalHz, float threshold)
    : sps_(kChanRate / baud), nominal_(nominalHz), threshold_(threshold), in_(kBuf), out_(kBuf) {
    if (f == Boxcar) {
        taps_.assign(int(std::lround(sps_)) | 1, 1.f);
        if (int(taps_.size()) > std::lround(sps_)) taps_.front() = taps_.back() = 0.5f;
    } else {
        int half = int(4 * sps_);
        for (int i = -half; i <= half; i++) {
            double t = i / sps_, v;
            if (i == 0) v = 1 + a * (4 / M_PI - 1);
            else if (std::fabs(std::fabs(4 * a * t) - 1) < 1e-6)
                v = a / std::sqrt(2) * ((1 + 2 / M_PI) * std::sin(M_PI / 4 / a) + (1 - 2 / M_PI) * std::cos(M_PI / 4 / a));
            else
                v = (std::sin(M_PI * t * (1 - a)) + 4 * a * t * std::cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
            taps_.push_back(float(v));
        }
    }
    float s = 0;
    for (float t : taps_) s += t;
    for (float& t : taps_) t /= s;
}

void Fsk4Receiver::addPattern(int id, uint64_t bits, int nd) {
    SyncPattern p{id, {}};
    static const float lev[4] = {1, 3, -1, -3};
    for (int i = nd - 1; i >= 0; i--) p.sym.push_back(lev[bits >> (2 * i) & 3]);
    pats_.push_back(p);
}

void Fsk4Receiver::reset() {
    n_ = 0; sinceBest_ = -1; holdOff_ = 0;
    std::fill(in_.begin(), in_.end(), 0.f);
    std::fill(out_.begin(), out_.end(), 0.f);
}

float Fsk4Receiver::sample(double t) const {
    int64_t i = int64_t(std::floor(t));
    if (i < 1 || i + 2 >= n_ || i < n_ - kBuf + 2) return 0;
    float f = float(t - double(i));
    float a = out_[(i - 1) & (kBuf - 1)], b = out_[i & (kBuf - 1)], c = out_[(i + 1) & (kBuf - 1)], d = out_[(i + 2) & (kBuf - 1)];
    return b + 0.5f * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
}

float Fsk4Receiver::corrAt(const SyncPattern& p, double t, float& gain, float& off) const {
    const int n = int(p.sym.size());
    float sx = 0, sxx = 0, sp = 0, spp = 0, sxp = 0;
    const bool whole = t == std::floor(t) && sps_ == std::floor(sps_);
    int64_t base = int64_t(t) - int64_t(n - 1) * int64_t(sps_);
    if (base < 0) return 0;
    for (int k = 0; k < n; k++) {
        float x = whole ? out_[(base + k * int64_t(sps_)) & (kBuf - 1)] : sample(t - (n - 1 - k) * sps_);
        float s = p.sym[k];
        sx += x; sxx += x * x; sp += s; spp += s * s; sxp += x * s;
    }
    float cov = sxp - sx * sp / n, vx = sxx - sx * sx / n, vp = spp - sp * sp / n;
    if (vx < 1) return 0;
    gain = cov / vp;
    off = (sx - gain * sp) / n;
    return cov / std::sqrt(vx * vp);
}

void Fsk4Receiver::push(float hz, const std::function<void(const SyncHit&)>& onHit) {
    // Clicks from noise are limited so that they do not swamp the filter.
    in_[n_ & (kBuf - 1)] = std::clamp(hz, -8 * nominal_, 8 * nominal_);
    float y = 0;
    const int nt = int(taps_.size());
    int64_t i0 = n_ - nt + 1;
    if (i0 >= 0) {
        int a = int(i0 & (kBuf - 1));
        if (a + nt <= kBuf) { const float* x = &in_[a]; for (int k = 0; k < nt; k++) y += taps_[k] * x[k]; }
        else for (int k = 0; k < nt; k++) y += taps_[k] * in_[(i0 + k) & (kBuf - 1)];
    }
    out_[n_ & (kBuf - 1)] = y;
    n_++;
    if (holdOff_ > 0) { holdOff_--; return; }
    for (auto& p : pats_) {
        float g = 0, o = 0;
        float c = corrAt(p, double(n_ - 1), g, o);
        if (c < threshold_ || g < 0.45f * nominal_ || g > 2.4f * nominal_ || std::fabs(o) > 3.5f * nominal_) continue;
        if (sinceBest_ < 0 || c > best_.corr) { best_ = {p.id, double(n_ - 1), g, o, c}; sinceBest_ = 0; }
    }
    if (sinceBest_ >= 0 && ++sinceBest_ > int(sps_ / 2)) {
        sinceBest_ = -1;
        holdOff_ = int(sps_ * 1.5);
        onHit(probe(best_.id, best_.t, 1));
    }
}

SyncHit Fsk4Receiver::probe(int id, double t, double range) const {
    SyncHit h; h.id = id; h.t = t; h.corr = -1;
    for (auto& p : pats_) {
        if (p.id != id) continue;
        for (double d = -range; d <= range + 1e-9; d += 0.25) {
            float g = 0, o = 0, c = corrAt(p, t + d, g, o);
            if (c > h.corr) h = {id, t + d, g, o, c};
        }
    }
    return h;
}

void Fsk4Receiver::symbols(double t, int n, const SyncHit& h, float* out) const {
    for (int i = 0; i < n; i++) out[i] = (sample(t + i * sps_) - h.off) / h.gain;
}

void Fsk4Receiver::refine(double t, int n, SyncHit& h) const {
    static const float lev[4] = {1, 3, -1, -3};
    for (int pass = 0; pass < 2; pass++) {
        double sx = 0, ss = 0, sss = 0, sxs = 0;
        for (int i = 0; i < n; i++) {
            float x = sample(t + i * sps_), s = lev[sliceDibit((x - h.off) / h.gain)];
            sx += x; ss += s; sss += s * s; sxs += x * s;
        }
        double den = sss - ss * ss / n;
        if (den < n) return;
        float g = float((sxs - sx * ss / n) / den);
        if (g < 0.6f * h.gain || g > 1.6f * h.gain) return;
        h.gain = g;
        h.off = float((sx - g * ss) / n);
    }
}

void dibitsToBits(const float* s, int n, uint8_t* b) {
    for (int i = 0; i < n; i++) { int d = sliceDibit(s[i]); b[2 * i] = d >> 1; b[2 * i + 1] = d & 1; }
}
