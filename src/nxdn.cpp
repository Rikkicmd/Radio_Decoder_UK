// NXDN at 6.25 kHz (2400 baud) and 12.5 kHz (4800 baud): radio access number, talk group, unit ID and voice.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "ambe_tables.h"
#include "fec.h"
#include "fsk4.h"
#include "vocoder.h"
#include <algorithm>
#include <cmath>

namespace {
class Nxdn : public Decoder {
public:
    Nxdn(Sink& s, bool wide) : Decoder(s, wide ? "NXDN 12.5k" : "NXDN 6.25k"), wide_(wide),
        rx_(wide ? 4800 : 2400, 0.2, Fsk4Receiver::RRC, wide ? 800.f : 350.f, 0.90f), sps_(rx_.sps()) {
        rx_.addPattern(0, 0xCDF59, 10);
        panels.resize(1);
        panels[0].title = "NXDN call";
        int sr = 0xE4;
        for (auto& b : pn_) { b = uint8_t(sr & 1); sr = sr >> 1 | ((sr >> 4 ^ sr) & 1) << 8; }
    }
    void reset() override {
        rx_.reset(); samples = 0; pend_.clear(); expect_ = 0; misses_ = 0; ran_ = -1; ranNew_ = -1; ranAt_ = -1e9; good_ = 0; sfMask_ = 0; lastSync = -1e9; summary.clear();
        endRow(row_); panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1; full_ = enc_ = false; voc_.reset();
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            rx_.push(hz[i], [&](const SyncHit& h) { pend_.push_back(h); });
            samples++;
            if (samples & 15) continue;
            while (!pend_.empty() && double(rx_.count()) > pend_[0].t + 183 * sps_) {
                SyncHit h = pend_[0];
                pend_.erase(pend_.begin());
                bool exp = expect_ > 0 && std::fabs(h.t - expect_) < sps_ * 0.6;
                if (expect_ > 0 && !exp && h.t < expect_ + sps_ * 20 && misses_ < 2) continue;    // chance match inside a frame
                frame(h, exp);
            }
            if (expect_ > 0 && double(rx_.count()) > expect_ + 184 * sps_ + 8) {
                double t = expect_;
                expect_ = 0;
                SyncHit h = rx_.probe(0, t, 2);
                if (h.corr > 0.55f && misses_ < 4) { SyncHit g = ref_; g.t = h.t; g.corr = h.corr; frame(g, true); }
            }
            if (row_.id && now() - lastSync > 0.8) finish();
        }
    }
private:
    bool wide_;
    Fsk4Receiver rx_;
    double sps_;
    uint8_t pn_[256];
    std::vector<SyncHit> pend_;
    double expect_ = 0;
    int misses_ = 0, ran_ = -1, ranNew_ = -1, good_ = 0;
    double ranAt_ = -1e9;
    SyncHit ref_;
    uint8_t sf_[72] = {};
    int sfMask_ = 0;
    bool full_ = false, enc_ = false;
    CallRow row_;
    Vocoder voc_;

    // Deinterleaves (width w, depth d), restores the punctured bits and decodes. soft: + is a one.
    static std::vector<uint8_t> fec(const float* s, int w, int d, std::initializer_list<int> gaps, int group) {
        std::vector<float> a(size_t(w * d)), c;
        for (int i = 0; i < w * d; i++) a[size_t((i % w) * d + i / w)] = s[i];
        size_t k = 0;
        for (int g = 0; k < a.size(); g = (g + 1) % group) {
            if (std::find(gaps.begin(), gaps.end(), g) != gaps.end()) c.push_back(0);
            else c.push_back(a[k++]);
        }
        while (c.size() % size_t(group)) c.push_back(0);
        return viterbiK5(c);
    }
    static int crc(const uint8_t* b, int n, int width, int poly) {
        int c = (1 << width) - 1;
        for (int i = 0; i < n; i++) {
            bool x = (c >> (width - 1) & 1) ^ b[i];
            c = c << 1 & ((1 << width) - 1);
            if (x) c ^= poly;
        }
        return c;
    }

    void frame(SyncHit h, bool expected) {
        rx_.refine(h.t - 9 * sps_, 192, h);
        float sym[182], soft[364];
        rx_.symbols(h.t + sps_, 182, h, sym);
        for (int i = 0; i < 182; i++) {
            if (pn_[i]) sym[i] = -sym[i];
            soft[2 * i] = std::clamp(-sym[i], -1.f, 1.f);
            soft[2 * i + 1] = std::clamp(std::fabs(sym[i]) - 2, -1.f, 1.f);
        }
        int lich = 0;
        for (int i = 0; i < 8; i++) lich = lich << 1 | (soft[2 * i] > 0);
        bool par = __builtin_popcount(unsigned(lich >> 4)) % 2 == (lich & 1);
        int rf = lich >> 6 & 3, fn = lich >> 4 & 3, opt = lich >> 2 & 3;
        bool ok = false;
        const float* body = soft + 16;
        if (par) {
            if (rf == 0) {                                              // control channel
                auto b = fec(body, 12, 25, {3, 11}, 14);
                if (lich >> 1 & 1 && crcCcitt(b.data(), 155, 0xFFFF) == bitsToInt(&b[155], 16)) {
                    ok = true;
                    ran(int(bitsToInt(&b[2], 6)));
                    panels[0].set("State", "Trunking control channel");
                    panels[0].lastHeard = now();
                }
            } else if (fn == 1) {                                       // whole-frame data
                auto b = fec(body, 12, 29, {3, 11}, 14);
                if (crcNxdn15(b.data(), 184) == int(bitsToInt(&b[184], 15))) { ok = true; ran(int(bitsToInt(&b[2], 6))); message(&b[8]); }
            } else ok = traffic(body, fn, opt);
        }
        if (ok) { misses_ = 0; ref_ = h; expect_ = h.t + 192 * sps_; }
        else if (expected && misses_ < 4) { misses_++; expect_ = h.t + 192 * sps_; }
    }
    static int crcNxdn15(const uint8_t* b, int n) { return crc(b, n, 15, 0x4CC5); }

    bool traffic(const float* body, int fn, int opt) {
        bool ok = false;
        auto s = fec(body, 5, 12, {5}, 6);
        if (crc(s.data(), 26, 6, 0x27) == int(bitsToInt(&s[26], 6))) {
            ok = true;
            ran(int(bitsToInt(&s[2], 6)));
            if (fn == 2) {                                              // four pieces make one message
                int k = 3 - int(bitsToInt(s.data(), 2));
                if (k == 0) sfMask_ = 0;
                std::copy(&s[8], &s[26], sf_ + 18 * k);
                sfMask_ |= 1 << k;
                if (k == 3 && sfMask_ == 15) message(sf_);
            }
        } else sfMask_ = 0;
        bool voice = false;
        for (int half = 0; half < 2; half++) {
            const float* x = body + 60 + 144 * half;
            bool stolen = opt == 0 || (opt == 1 && half == 0) || (opt == 2 && half == 1);
            if (stolen) {
                auto b = fec(x, 9, 16, {1}, 4);
                if (crc(b.data(), 80, 12, 0x80F) == int(bitsToInt(&b[80], 12))) { ok = true; message(b.data()); }
                continue;
            }
            if (fn == 3) continue;
            voice = true;
            bool trusted = ran_ >= 0 && now() - lastSync < 0.4;
            for (int f = 0; f < 2; f++) {
                uint8_t b[72];
                float pcm[160] = {};
                for (int i = 0; i < 72; i++) b[i] = x[72 * f + i] > 0;
                if (!full_) ambeFrame(voc_, b, pcm);
                if (enc_) std::fill(pcm, pcm + 160, 0.f);
                if (trusted && !(full_ && f)) sink.audio(0, pcm, 160);
            }
        }
        if (voice && ran_ >= 0 && ok) {
            begin();
            panels[0].set("State", enc_ ? "Encrypted voice (muted)" : full_ ? "Voice, full rate (no audio)" : "Voice");
        }
        return ok;
    }
    void ran(int r) {
        // The check on a single frame is short, so a new number has to repeat in one of the next frames of the same signal.
        bool follows = r == ranNew_ && now() - ranAt_ < (wide_ ? 0.18 : 0.36);
        ranNew_ = r; ranAt_ = now();
        if (!follows && !(r == ran_ && now() - lastSync < 1.0)) return;
        ran_ = r;
        lastSync = now();
        summary = fmt("RAN %d", r);
        panels[0].set("Radio access number", std::to_string(r));
        if (row_.id) { row_.last = now(); row_.code = summary; }
    }
    void begin() {
        Panel& p = panels[0];
        p.active = true; p.lastHeard = now();
        if (row_.id) return;
        p.clear();
        for (const char* k : {"Radio access number", "Talk group", "From", "State"}) p.set(k, "-");
        p.set("Radio access number", std::to_string(ran_));
        beginRow(row_, "NXDN");
        row_.code = fmt("RAN %d", ran_);
        touchRow(row_);
    }
    void message(const uint8_t* b) {
        int type = int(bitsToInt(b + 2, 6));
        if (type == 0x08 || type == 0x11) { finish(); return; }          // transmission or call released
        if (type != 0x01 || ran_ < 0) return;
        begin();
        int call = int(bitsToInt(b + 16, 3));
        uint32_t from = bitsToInt(b + 24, 16), to = bitsToInt(b + 40, 16);
        int cipher = int(bitsToInt(b + 56, 2));
        full_ = wide_ && b[23];                                         // 9600 bps, full rate vocoder
        Panel& p = panels[0];
        enc_ = p.encrypted = cipher != 0;
        row_.to = (call & 4 ? "Unit " : "TG ") + std::to_string(to);
        row_.from = std::to_string(from);
        if (enc_) row_.info = "Encrypted";
        p.set("Talk group", row_.to);
        p.set("From", row_.from);
        if (b[8]) p.set("Priority", "Emergency");
        touchRow(row_);
    }
    void finish() {
        if (!row_.id) return;
        endRow(row_);
        panels[0].active = false; panels[0].set("State", "Ended");
        full_ = enc_ = false; sfMask_ = 0; voc_.reset();
    }
};
}  // namespace
std::unique_ptr<Decoder> makeNxdn(Sink& s, bool wide) { return std::make_unique<Nxdn>(s, wide); }
