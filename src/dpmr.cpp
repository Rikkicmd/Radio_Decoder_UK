// dPMR (ETSI TS 102 658), 6.25 kHz: colour code, called and own IDs, and voice.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "ambe_tables.h"
#include "dpmr_tables.h"
#include "fec.h"
#include "fsk4.h"
#include "vocoder.h"
#include <algorithm>
#include <cmath>

namespace {
class Dpmr : public Decoder {
public:
    explicit Dpmr(Sink& s) : Decoder(s, "dPMR"), rx_(2400, 0.2, Fsk4Receiver::RRC, 350, 0.90f) {
        rx_.addPattern(2, 0x5FF77D, 12);
        rx_.addPattern(3, 0x7DDFF5, 12);
        panels.resize(1);
        panels[0].title = "dPMR call";
        int sr = 0x3FF;
        for (auto& b : pn_) { sr >>= 1; int r = sr & 1; sr = (sr & 0x1FF) | ((sr >> 4 & 1) ^ r) << 9; b = uint8_t(r); }
    }
    void reset() override {
        rx_.reset(); samples = 0; pend_.clear(); expect_ = 0; misses_ = 0; lastSync = -1e9; summary.clear(); streak_ = 0; have_ = 0; colour_ = -1;
        endRow(row_); panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1; voc_.reset();
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            rx_.push(hz[i], [&](const SyncHit& h) { pend_.push_back(h); });
            samples++;
            if (samples & 15) continue;
            // Each half is decoded as soon as it is complete, to keep the delay down.
            while (!pend_.empty() && (pend_[0].id == 3 || double(rx_.count()) > pend_[0].t + 374 * kSps)) {
                SyncHit h = pend_[0];
                pend_.erase(pend_.begin());
                if (h.id == 3) { if (expect_ > 0 && std::fabs(h.t - expect_) < 14) { finish(); expect_ = 0; } continue; }
                if (expect_ > 0 && std::fabs(h.t - expect_) > 14 && h.t < expect_ + 400 && misses_ < 2) continue;
                block(h, expect_ > 0 && std::fabs(h.t - expect_) <= 14);
            }
            if (expect_ > 0 && double(rx_.count()) > expect_ + 375 * kSps) {
                double t = expect_;
                expect_ = 0;
                SyncHit h = rx_.probe(2, t, 2);
                if (h.corr > 0.55f && misses_ < 3) { SyncHit g = ref_; g.t = h.t; block(g, true); }
            }
            if (row_.id && now() - lastSync > 1.0) finish();
        }
    }
private:
    static constexpr int kSps = 20;
    Fsk4Receiver rx_;
    uint8_t pn_[128];
    std::vector<SyncHit> pend_;
    double expect_ = 0;
    int misses_ = 0, streak_ = 0, colour_ = -1, have_ = 0;
    SyncHit ref_;
    uint32_t id_[4] = {};
    CallRow row_;
    Vocoder voc_;

    static bool hamming12_8(uint8_t* b) {
        static const int row[8] = {14, 7, 10, 5, 11, 12, 6, 3};
        int s = 0;
        for (int i = 0; i < 8; i++) if (b[i]) s ^= row[i];
        for (int i = 0; i < 4; i++) if (b[8 + i]) s ^= 8 >> i;
        if (!s) return true;
        for (int i = 0; i < 8; i++) if (row[i] == s) { b[i] ^= 1; return true; }
        return !(s & (s - 1));
    }
    static bool crc7(const uint8_t* b) {
        uint8_t w[48];
        std::copy(b, b + 41, w);
        std::fill(w + 41, w + 48, uint8_t(0));
        for (int i = 0; i < 41; i++) if (w[i]) { w[i] = 0; w[i + 4] ^= 1; w[i + 7] ^= 1; }
        return std::equal(b + 41, b + 48, w + 41);
    }
    bool cch(const float* sym, uint8_t* out48) {
        uint8_t b[72], d[72];
        dibitsToBits(sym, 36, b);
        for (int i = 0; i < 72; i++) d[12 * (i % 6) + i / 6] = b[i] ^ pn_[i];
        bool ok = true;
        for (int k = 0; k < 6; k++) { ok &= hamming12_8(d + 12 * k); std::copy(d + 12 * k, d + 12 * k + 8, out48 + 8 * k); }
        return ok && crc7(out48);
    }
    void block(SyncHit h, bool expected) {
        rx_.refine(h.t - 11 * kSps, 384, h);
        float s[372];
        rx_.symbols(h.t + kSps, 372, h, s);
        uint8_t c[2][48];
        bool ok[2] = {cch(s, c[0]), cch(s + 192, c[1])};
        int good = ok[0] + ok[1];
        if (!good) {
            streak_ = 0;
            if (expected && misses_ < 3) { misses_++; expect_ = h.t + 384 * kSps; }
            return;
        }
        // One 7-bit checksum alone is weak evidence, so a call starts only on a pair or on two blocks in a row.
        streak_ += good;
        misses_ = 0; ref_ = h; expect_ = h.t + 384 * kSps;
        if (streak_ < 2) return;
        lastSync = now();
        Panel& p = panels[0];
        if (!row_.id) {
            p.clear();
            for (const char* k : {"Colour code", "Called ID", "From", "State"}) p.set(k, "-");
            beginRow(row_, "dPMR");
            have_ = 0; colour_ = -1;
            touchRow(row_);
        }
        p.active = true; p.lastHeard = now();
        unsigned code = 0;
        for (int i = 0; i < 12; i++) code = code << 2 | (s[180 + i] < 0 ? 3u : 1u);
        for (int i = 0; i < 64; i++) if (__builtin_popcount(kDpmrColour[i] ^ code) == 0) {
            colour_ = i;
            summary = row_.code = fmt("CC %d", i);
            p.set("Colour code", std::to_string(i));
        }
        int mode = 0;
        for (int k = 0; k < 2; k++) if (ok[k]) {
            int fn = int(bitsToInt(c[k], 2));
            id_[fn] = bitsToInt(c[k] + 2, 12);
            have_ |= 1 << fn;
            mode = int(bitsToInt(c[k] + 14, 3));
        }
        if ((have_ & 3) == 3) { row_.to = std::to_string(id_[0] << 12 | id_[1]); p.set("Called ID", row_.to); }
        if ((have_ & 12) == 12) { row_.from = std::to_string(id_[2] << 12 | id_[3]); p.set("From", row_.from); }
        bool voice = mode == 0 || mode == 1 || mode == 5;
        p.set("State", voice ? "Voice" : "Data");
        touchRow(row_);
        if (!voice) return;
        for (int k = 0; k < 2; k++) {
            uint8_t b[288];
            dibitsToBits(s + 192 * k + 36, 144, b);
            for (int f = 0; f < 4; f++) {
                float pcm[160];
                ambeFrame(voc_, b + 72 * f, pcm);
                sink.audio(0, pcm, 160);
            }
        }
    }
    void finish() {
        if (!row_.id) return;
        endRow(row_);
        panels[0].active = false; panels[0].set("State", "Ended");
        streak_ = 0; voc_.reset();
    }
};
}  // namespace
std::unique_ptr<Decoder> makeDpmr(Sink& s) { return std::make_unique<Dpmr>(s); }
