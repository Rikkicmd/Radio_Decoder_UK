// AX.25 packet and APRS: 1200 baud AFSK and 9600 baud G3RUH.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>

namespace {
// Bit clock recovery, NRZI, HDLC framing and checksum for one sampled bit stream.
class Hdlc {
public:
    Hdlc(double baud, bool scrambled, std::function<void(const std::vector<uint8_t>&)> cb)
        : step_(uint32_t(baud / kChanRate * 4294967296.0)), scr_(scrambled), cb_(std::move(cb)) {}
    void sample(bool level) {
        uint32_t old = pll_;
        pll_ += step_;
        if (int32_t(old) >= 0 && int32_t(pll_) < 0) bit(level);     // passes half way through the bit
        if (level != last_) {                                       // transitions belong at phase 0
            last_ = level;
            pll_ = uint32_t(int32_t(float(int32_t(pll_)) * 0.75f));
        }
    }
private:
    uint32_t step_, pll_ = 0;
    bool scr_, last_ = false, prev_ = false;
    std::function<void(const std::vector<uint8_t>&)> cb_;
    uint32_t lfsr_ = 0;
    int ones_ = 0, nbit_ = 0;
    uint8_t cur_ = 0;
    bool in_ = false;
    std::vector<uint8_t> buf_;
    void bit(bool level) {
        if (scr_) {
            bool out = level ^ (lfsr_ >> 11 & 1) ^ (lfsr_ >> 16 & 1);
            lfsr_ = lfsr_ << 1 | level;
            level = out;
        }
        bool b = level == prev_;
        prev_ = level;
        if (b) {
            if (++ones_ > 6) { in_ = false; return; }
        } else {
            int n = ones_;
            ones_ = 0;
            if (n == 6) {                                           // flag
                if (in_ && nbit_ == 7 && buf_.size() >= 17) check();
                in_ = true; nbit_ = 0; buf_.clear();
                return;
            }
            if (n == 5) return;                                     // stuffed bit
        }
        if (!in_) return;
        cur_ = uint8_t(cur_ >> 1 | (b ? 0x80 : 0));
        if (++nbit_ == 8) { nbit_ = 0; buf_.push_back(cur_); if (buf_.size() > 400) in_ = false; }
    }
    void check() {
        uint16_t crc = 0xFFFF;
        for (uint8_t c : buf_) for (int i = 0; i < 8; i++) { bool x = (crc ^ (c >> i)) & 1; crc >>= 1; if (x) crc ^= 0x8408; }
        if (crc != 0xF0B8) return;
        buf_.resize(buf_.size() - 2);
        cb_(buf_);
    }
};

struct Ax25 { std::string from, to, via, text; bool ui = false; };

std::string addr(const uint8_t* p, bool& last) {
    std::string s;
    for (int i = 0; i < 6; i++) { char c = char(p[i] >> 1); if (c != ' ') s += c; }
    int ssid = p[6] >> 1 & 15;
    last = p[6] & 1;
    return ssid ? s + "-" + std::to_string(ssid) : s;
}
bool parse(const std::vector<uint8_t>& f, Ax25& a) {
    bool last = false;
    size_t i = 14;
    a.to = addr(&f[0], last);
    a.from = addr(&f[7], last);
    for (char c : a.from) if (!isalnum(uint8_t(c)) && c != '-') return false;
    while (!last && i + 7 <= f.size()) {
        std::string v = addr(&f[i], last);
        if (f[i + 6] & 0x80) v += "*";
        a.via += (a.via.empty() ? "" : ",") + v;
        i += 7;
    }
    if (i >= f.size()) return false;
    a.ui = (f[i] & 0xEF) == 0x03;
    if (a.ui && i + 2 <= f.size()) a.text.assign(f.begin() + long(i) + 2, f.end());
    return true;
}

std::string position(const Ax25& a) {
    const std::string& t = a.text;
    if (t.size() < 2) return "";
    double lat = 0, lon = 0;
    if ((t[0] == '`' || t[0] == '\'') && t.size() >= 9 && a.to.size() >= 6) {      // Mic-E
        int d[6]; bool n = false, off = false, w = false;
        for (int i = 0; i < 6; i++) {
            char c = a.to[size_t(i)];
            bool hi = false;
            if (c >= '0' && c <= '9') d[i] = c - '0';
            else if (c >= 'A' && c <= 'J') d[i] = c - 'A';
            else if (c >= 'P' && c <= 'Y') { d[i] = c - 'P'; hi = true; }
            else if (c == 'K' || c == 'L') d[i] = 0;
            else if (c == 'Z') { d[i] = 0; hi = true; }
            else return "";
            if (i == 3) n = hi;
            if (i == 4) off = hi;
            if (i == 5) w = hi;
        }
        lat = d[0] * 10 + d[1] + (d[2] * 10 + d[3] + (d[4] * 10 + d[5]) / 100.0) / 60;
        if (!n) lat = -lat;
        int g = uint8_t(t[1]) - 28 + (off ? 100 : 0);
        if (g >= 180 && g <= 189) g -= 80; else if (g >= 190 && g <= 199) g -= 190;
        int m = uint8_t(t[2]) - 28; if (m >= 60) m -= 60;
        lon = g + (m + (uint8_t(t[3]) - 28) / 100.0) / 60;
        if (w) lon = -lon;
        return fmt("%.4f, %.4f", lat, lon);
    }
    size_t p = std::string::npos;
    if (t[0] == '!' || t[0] == '=') p = 1;
    else if (t[0] == '/' || t[0] == '@') p = 8;
    else if (t[0] == ';') p = 18;
    if (p == std::string::npos || t.size() < p + 13) return "";
    if (isdigit(uint8_t(t[p]))) {
        int ld, gd; double lm, gm; char ns, ew;
        if (t.size() < p + 18 || sscanf(t.c_str() + p, "%2d%5lf%c%*c%3d%5lf%c", &ld, &lm, &ns, &gd, &gm, &ew) != 6) return "";
        lat = ld + lm / 60; lon = gd + gm / 60;
        if (ns == 'S') lat = -lat;
        if (ew == 'W') lon = -lon;
    } else {
        auto b91 = [&](size_t q) { double v = 0; for (int i = 0; i < 4; i++) v = v * 91 + (uint8_t(t[q + size_t(i)]) - 33); return v; };
        lat = 90 - b91(p + 1) / 380926; lon = -180 + b91(p + 5) / 190463;
    }
    if (std::fabs(lat) > 90 || std::fabs(lon) > 180) return "";
    return fmt("%.4f, %.4f", lat, lon);
}

class Aprs : public Decoder {
public:
    explicit Aprs(Sink& s) : Decoder(s, "APRS / packet") {
        panels.resize(1);
        panels[0].title = "Last packet";
        // Radios send the two tones at different levels, so three tone balances run side by side.
        for (int i = 0; i < 3; i++) afsk_.emplace_back(1200, false, [this](const std::vector<uint8_t>& f) { frame(f, "1200 baud"); });
        fsk_.emplace_back(9600, true, [this](const std::vector<uint8_t>& f) { frame(f, "9600 baud"); });
        for (int i = 0; i < kLen; i++) win_[i] = 0;
        for (int i = 0; i < 40; i++) {
            c1_[i] = std::cos(2 * M_PI * 1200 * i / kChanRate); s1_[i] = std::sin(2 * M_PI * 1200 * i / kChanRate);
        }
        for (int i = 0; i < 240; i++) {
            c2_[i] = std::cos(2 * M_PI * 2200 * i / kChanRate); s2_[i] = std::sin(2 * M_PI * 2200 * i / kChanRate);
        }
    }
    void reset() override {
        samples = 0; m1_ = m2_ = {}; recent_.clear(); lastSync = -1e9; summary.clear();
        std::fill(win_, win_ + kLen, 0.f); std::fill(b1_, b1_ + kLen, cf32()); std::fill(b2_, b2_ + kLen, cf32());
        panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1;
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            float x = std::clamp(hz[i], -9000.f, 9000.f);
            size_t k = samples % kLen;
            // One-bit-long tone correlators
            cf32 a(x * c1_[samples % 40], x * s1_[samples % 40]), b(x * c2_[samples % 240], x * s2_[samples % 240]);
            m1_ += std::complex<double>(a) - std::complex<double>(b1_[k]); b1_[k] = a;
            m2_ += std::complex<double>(b) - std::complex<double>(b2_[k]); b2_[k] = b;
            float mark = float(std::abs(m1_)), space = float(std::abs(m2_));
            static const float bal[3] = {0.6f, 1.0f, 1.8f};
            for (int s = 0; s < 3; s++) afsk_[size_t(s)].sample(mark > bal[s] * space);
            // 9600: short smoothing, then remove the carrier offset
            win_[k] = x;
            float y = (win_[k] + win_[(k + kLen - 1) % kLen] + win_[(k + kLen - 2) % kLen]) / 3;
            dc_ += (y - dc_) * 0.0005f;
            fsk_[0].sample(y > dc_);
            samples++;
            if (panels[0].active && now() - panels[0].lastHeard > 2) panels[0].active = false;
        }
    }
private:
    static constexpr int kLen = 40;
    std::vector<Hdlc> afsk_, fsk_;
    std::complex<double> m1_{}, m2_{};
    cf32 b1_[kLen], b2_[kLen];
    float win_[kLen], dc_ = 0;
    float c1_[40], s1_[40], c2_[240], s2_[240];
    std::deque<std::pair<double, std::vector<uint8_t>>> recent_;

    void frame(const std::vector<uint8_t>& f, const char* speed) {
        while (!recent_.empty() && now() - recent_.front().first > 0.5) recent_.pop_front();
        for (auto& r : recent_) if (r.second == f) return;
        recent_.push_back({now(), f});
        Ax25 a;
        if (f.size() < 16 || !parse(f, a)) return;
        lastSync = now();
        Panel& p = panels[0];
        p.clear();
        p.active = true; p.lastHeard = now();
        p.set("From", a.from);
        p.set("To", a.to);
        if (!a.via.empty()) p.set("Path", a.via);
        p.set("Speed", speed);
        std::string pos = position(a), t = cleanText(a.text);
        if (!pos.empty()) p.set("Position", pos);
        if (!t.empty()) p.set("Text", t);
        CallRow r;
        beginRow(r, "APRS");
        r.code = a.via; r.to = a.to; r.from = a.from;
        r.info = (pos.empty() ? "" : pos + "  ") + t;
        endRow(r);
    }
};
}  // namespace
std::unique_ptr<Decoder> makeAprs(Sink& s) { return std::make_unique<Aprs>(s); }
