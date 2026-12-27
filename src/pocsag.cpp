// POCSAG paging at 512, 1200 and 2400 baud (used by the amateur DAPNET network on 439.9875 MHz).
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "fec.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace {
constexpr uint32_t kSync = 0x7CD215D8, kIdle = 0x7A89C197;

class Receiver {
public:
    using Cb = std::function<void(int baud, uint32_t ric, int func, const std::vector<uint32_t>& data)>;
    using Seen = std::function<void(int baud)>;
    Receiver(int baud, Cb cb, Seen seen) : baud_(baud), sps_(double(kChanRate) / baud), len_(int(sps_ * 0.8)), hist_(size_t(len_), 0.f), cb_(std::move(cb)), seen_(std::move(seen)) {}
    void reset() { word_ = -1; reg_ = 0; have_ = false; data_.clear(); }
    void sample(float x) {
        sum_ += x - hist_[size_t(pos_)];
        hist_[size_t(pos_)] = x;
        pos_ = (pos_ + 1) % len_;
        float y = float(sum_ / len_);
        // Slicing level: half way between the slowly decaying peaks
        float leak = float(1.0 / (sps_ * 40));
        hi_ += y > hi_ ? (y - hi_) * 0.3f : (y - hi_) * leak;
        lo_ += y < lo_ ? (y - lo_) * 0.3f : (y - lo_) * leak;
        bool level = y > (hi_ + lo_) / 2;
        phase_ += 1 / sps_;
        if (level != last_) {
            last_ = level;
            double e = phase_ > 0.5 ? phase_ - 1 : phase_;       // transitions belong at phase 0
            phase_ -= e * 0.12;
        }
        if (phase_ >= 0.5 && !taken_) { taken_ = true; bit(level); }
        if (phase_ >= 1) { phase_ -= 1; taken_ = false; }
    }
private:
    int baud_; double sps_; int len_;
    std::vector<float> hist_; int pos_ = 0; double sum_ = 0;
    float hi_ = 0, lo_ = 0;
    double phase_ = 0; bool last_ = false, taken_ = false;
    Cb cb_; Seen seen_;
    uint32_t reg_ = 0; bool inv_ = false;
    int word_ = -1, nbits_ = 0, bad_ = 0;                        // word_: -1 searching, 0..15 in a batch, 16 = expecting sync
    bool have_ = false; uint32_t ric_ = 0; int func_ = 0; std::vector<uint32_t> data_, start_;

    void bit(bool level) {
        // The lower frequency is a one.
        reg_ = reg_ << 1 | uint32_t(level ? 0 : 1);
        if (word_ < 0) {
            int e = __builtin_popcount(reg_ ^ kSync);
            if (e <= 2 || e >= 30) { inv_ = e >= 30; word_ = 0; nbits_ = 0; bad_ = 0; start_.clear(); }
            return;
        }
        if (++nbits_ < 32) return;
        nbits_ = 0;
        uint32_t w = inv_ ? ~reg_ : reg_;
        if (word_ == 16) {
            if (__builtin_popcount(w ^ kSync) <= 4) { word_ = 0; seen_(baud_); } else { flush(); word_ = -1; }
            return;
        }
        word_++;
        if (start_.size() < 4) {
            // Noise can imitate a sync word, so the first four words must be nearly clean before anything is shown.
            start_.push_back(w);
            if (start_.size() < 4) return;
            int errs = 0;
            for (uint32_t x : start_) { int e = bch31_21(x); errs += e < 0 ? 9 : e; }
            if (errs > 4) { word_ = -1; return; }
            seen_(baud_);
            for (int i = 0; i < 4; i++) handle(start_[size_t(i)], i / 2);
            return;
        }
        handle(w, (word_ - 1) / 2);
    }
    void handle(uint32_t w, int frame) {
        if (bch31_21(w) < 0) {
            if (++bad_ > 6) { flush(); word_ = -1; } else if (have_) data_.push_back(0xFFFFFFFF);
            return;
        }
        bad_ = 0;
        if (w == kIdle || (w >> 1) == (kIdle >> 1)) { flush(); return; }
        if (!(w >> 31)) {
            flush();
            have_ = true;
            ric_ = (w >> 13 & 0x3FFFF) << 3 | uint32_t(frame);
            func_ = w >> 11 & 3;
        } else if (have_) data_.push_back(w >> 11 & 0xFFFFF);
    }
    void flush() { if (have_) cb_(baud_, ric_, func_, data_); have_ = false; data_.clear(); }
};

class Pocsag : public Decoder {
public:
    explicit Pocsag(Sink& s) : Decoder(s, "POCSAG") {
        panels.resize(1);
        panels[0].title = "Last page";
        for (int b : {512, 1200, 2400})
            rx_.emplace_back(b, [this](int bd, uint32_t r, int f, const std::vector<uint32_t>& d) { page(bd, r, f, d); },
                             [this](int bd) { seen(bd); });
    }
    void reset() override {
        samples = 0; lastSync = -1e9; summary.clear();
        for (auto& r : rx_) r.reset();
        panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1;
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            float x = std::clamp(hz[i], -9000.f, 9000.f);
            for (auto& r : rx_) r.sample(x);
            samples++;
        }
        if (panels[0].active && now() - lastSync > 1.5) panels[0].active = false;
    }
private:
    std::vector<Receiver> rx_;
    void seen(int baud) { lastSync = now(); summary = fmt("%d baud", baud); panels[0].active = true; panels[0].lastHeard = now(); }
    void page(int baud, uint32_t ric, int func, const std::vector<uint32_t>& d) {
        std::string alpha, num;
        std::vector<uint8_t> bits;
        for (uint32_t w : d) for (int i = 19; i >= 0; i--) bits.push_back(w == 0xFFFFFFFF ? 0 : w >> i & 1);
        int good = 0, bad = 0;
        for (size_t i = 0; i + 7 <= bits.size(); i += 7) {
            int c = 0;
            for (int k = 6; k >= 0; k--) c = c << 1 | bits[i + size_t(k)];
            if (c == 0 || c == 3 || c == 4 || c == 23) continue;
            if (c >= 32 && c < 127) good++; else if (c != 10 && c != 13) bad++;
            alpha += char(c);
        }
        static const char* dig = "0123456789*U -)(";
        for (size_t i = 0; i + 4 <= bits.size(); i += 4) num += dig[bits[i] | bits[i + 1] << 1 | bits[i + 2] << 2 | bits[i + 3] << 3];
        bool numeric = func == 0 ? !(good > 6 && bad == 0) : bad * 4 > good;
        std::string t = d.empty() ? "(tone only)" : numeric ? trim(num) : cleanText(alpha);
        Panel& p = panels[0];
        p.clear();
        p.set("Pager address (RIC)", std::to_string(ric));
        p.set("Function", std::string(1, char('A' + func)));
        p.set("Speed", fmt("%d baud", baud));
        p.set("Type", d.empty() ? "Tone" : numeric ? "Numeric" : "Text");
        p.set("Message", t);
        CallRow r;
        beginRow(r, "POCSAG");
        r.code = fmt("%d baud", baud); r.slot = std::string(1, char('A' + func)); r.to = std::to_string(ric); r.info = t;
        endRow(r);
    }
};
}  // namespace
std::unique_ptr<Decoder> makePocsag(Sink& s) { return std::make_unique<Pocsag>(s); }
