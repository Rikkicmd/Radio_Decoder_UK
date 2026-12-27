// M17: callsigns, channel access number, text and position metadata, Codec 2 voice.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "fec.h"
#include "fsk4.h"
#include "m17_tables.h"
#include <algorithm>
#include <cmath>
extern "C" {
#include "codec2.h"
}

namespace {
enum { SyncLsf, SyncStream, SyncPacket };

std::string callsign(const uint8_t* bits) {
    uint64_t v = 0;
    for (int i = 0; i < 48; i++) v = v << 1 | bits[i];
    if (v == 0xFFFFFFFFFFFFull) return "ALL";
    if (v == 0 || v >= 262144000000000ull) return "-";
    static const char* a = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    std::string s;
    for (; v; v /= 40) s += a[v % 40];
    return trim(s);
}
uint16_t crcM17(const uint8_t* bits, int bytes) {
    uint16_t c = 0xFFFF;
    for (int i = 0; i < bytes * 8; i++) {
        bool x = (c >> 15 & 1) ^ bits[i];
        c = uint16_t(c << 1);
        if (x) c ^= 0x5935;
    }
    return c;
}

class M17 : public Decoder {
public:
    explicit M17(Sink& s) : Decoder(s, "M17"), rx_(4800, 0.5, Fsk4Receiver::RRC, 800, 0.93f) {
        rx_.addPattern(SyncLsf, 0x55F7, 8);
        rx_.addPattern(SyncStream, 0xFF5D, 8);
        rx_.addPattern(SyncPacket, 0x75FF, 8);
        panels.resize(1);
        panels[0].title = "M17 call";
        c32_ = codec2_create(CODEC2_MODE_3200);
        c16_ = codec2_create(CODEC2_MODE_1600);
    }
    ~M17() override { codec2_destroy(c32_); codec2_destroy(c16_); }
    void reset() override {
        rx_.reset(); samples = 0; pend_.clear(); expect_ = 0; lichMask_ = 0; lastSync = -1e9; summary.clear(); haveLsf_ = false; packet_.clear();
        endRow(row_); panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1;
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            rx_.push(hz[i], [&](const SyncHit& h) { pend_.push_back(h); });
            samples++;
            if (samples & 15) continue;
            while (!pend_.empty() && double(rx_.count()) > pend_[0].t + 186 * 10) {
                SyncHit h = pend_[0];
                pend_.erase(pend_.begin());
                if (expect_ > 0 && std::fabs(h.t - expect_) > 6 && h.t < expect_ + 1000) continue;   // inside a known frame
                frame(h, expect_ > 0 && std::fabs(h.t - expect_) <= 6);
            }
            if (expect_ > 0 && double(rx_.count()) > expect_ + 187 * 10 + 8) {     // sync word damaged
                double t = expect_;
                expect_ = 0;
                SyncHit h = rx_.probe(want_, t, 2);
                if (h.corr > 0.5f && misses_++ < 5) { SyncHit g = ref_; g.t = h.t; g.id = want_; g.corr = h.corr; frame(g, true); }
            }
            if (row_.id && now() - lastSync > 0.6) finish();
        }
    }
private:
    Fsk4Receiver rx_;
    std::vector<SyncHit> pend_;
    double expect_ = 0;
    int want_ = SyncStream, misses_ = 0;
    SyncHit ref_;
    uint8_t lsf_[240] = {}, lich_[240] = {};
    int lichMask_ = 0;
    bool haveLsf_ = false;
    std::vector<uint8_t> packet_;
    CallRow row_;
    CODEC2 *c32_, *c16_;
    float level_ = 3000;

    void frame(SyncHit h, bool expected) {
        rx_.refine(h.t - 7 * 10, 192, h);
        float sym[184];
        rx_.symbols(h.t + 10, 184, h, sym);
        float raw[368], soft[368];
        for (int i = 0; i < 184; i++) {
            raw[2 * i] = std::clamp(-sym[i], -1.f, 1.f);
            raw[2 * i + 1] = std::clamp(std::fabs(sym[i]) - 2, -1.f, 1.f);
        }
        for (int i = 0; i < 368; i++) if (kM17Rand[i] == '1') raw[i] = -raw[i];
        for (int i = 0; i < 368; i++) soft[i] = raw[(45 * i + 92 * i * i) % 368];
        bool ok = h.id == SyncLsf ? lsfFrame(soft) : h.id == SyncStream ? streamFrame(soft, expected) : packetFrame(soft);
        if (ok) {
            if (h.corr > 0.8f) misses_ = 0;
            ref_ = h; lastSync = now();
            expect_ = end_ ? 0 : h.t + 1920;
        } else if (expected && misses_ < 5) { misses_++; expect_ = h.t + 1920; }
    }
    bool end_ = false;

    bool lsfFrame(const float* s) {
        std::vector<float> c(488, 0.f);
        int k = 0;
        for (int i = 0; i < 488; i++) {                 // P1: 46 of every 61 bits are sent
            int m = i % 61;
            if (!(m > 1 && (m - 2) % 4 == 0)) { if (k < 368) c[i] = s[k]; k++; }
        }
        auto b = viterbiK5(c);
        if (crcM17(b.data(), 30)) return false;
        std::copy(b.begin(), b.begin() + 240, lsf_);
        finish();
        haveLsf_ = true; end_ = false; packet_.clear();
        want_ = lsf_[111] ? SyncStream : SyncPacket;
        show();
        return true;
    }
    void show() {
        Panel& p = panels[0];
        int type = int(bitsToInt(lsf_ + 96, 16));
        if (!row_.id) { p.clear(); beginRow(row_, "M17"); }
        row_.to = callsign(lsf_);
        row_.from = callsign(lsf_ + 48);
        int can = type >> 7 & 15, enc = type >> 3 & 3;
        row_.code = fmt("CAN %d", can);
        summary = fmt("Channel access number %d", can);
        p.set("From", row_.from);
        p.set("To", row_.to);
        p.set("Channel access number", std::to_string(can));
        static const char* kinds[4] = {"Reserved", "Data", "Voice", "Voice and data"};
        p.encrypted = enc != 0;
        p.set("State", !(type & 1) ? "Packet" : p.encrypted ? "Encrypted voice (muted)" : kinds[type >> 1 & 3]);
        if (!enc && (type >> 5 & 3) == 0) {             // text in the metadata
            std::string t;
            for (int i = 1; i < 14; i++) t += char(bitsToInt(lsf_ + 112 + 8 * i, 8));
            t = cleanText(t);
            if (bitsToInt(lsf_ + 112, 8) && !t.empty()) { p.set("Text", t); row_.info = t; }
        }
        p.active = true; p.lastHeard = now();
        touchRow(row_);
    }
    bool streamFrame(const float* s, bool expected) {
        uint8_t lich[48];
        int errs = 0;
        bool lichOk = true;
        for (int g = 0; g < 4; g++) {
            uint32_t w = 0;
            for (int i = 0; i < 24; i++) w = w << 1 | (s[24 * g + i] > 0);
            int d = 0, e = golay24_12(w, 3, d);
            if (e < 0) { lichOk = false; e = 4; }
            errs += e;
            for (int i = 0; i < 12; i++) lich[12 * g + i] = d >> (11 - i) & 1;
        }
        if (!expected && (!lichOk || errs > 4)) return false;
        if (expected && !lichOk && errs > 12) return false;
        std::vector<float> c(296, 0.f);
        int k = 96;
        for (int i = 0; i < 296 && k < 368; i++) if (i % 12 != 11) c[i] = s[k++];
        auto b = viterbiK5(c);
        end_ = b[0];
        want_ = SyncStream;
        if (lichOk) {
            int n = int(bitsToInt(lich + 40, 3));
            if (n < 6) {
                std::copy(lich, lich + 40, lich_ + 40 * n);
                lichMask_ |= 1 << n;
                if (lichMask_ == 63 && n == 5) {
                    lichMask_ = 0;
                    if (!crcM17(lich_, 30) && (!haveLsf_ || !std::equal(lich_, lich_ + 240, lsf_))) {
                        std::copy(lich_, lich_ + 240, lsf_);
                        haveLsf_ = true;
                        show();
                    }
                }
            }
        }
        Panel& p = panels[0];
        p.active = true; p.lastHeard = now();
        int type = int(bitsToInt(lsf_ + 96, 16));
        if (haveLsf_ && !p.encrypted && (type & 4)) voice(&b[16], (type & 6) == 6);
        if (row_.id) row_.last = now();
        if (end_) { lastSync = now(); finish(); }
        return true;
    }
    void voice(const uint8_t* bits, bool half) {
        unsigned char by[16];
        for (int i = 0; i < 16; i++) by[i] = uint8_t(bitsToInt(bits + 8 * i, 8));
        short pcm[320];
        if (half) codec2_decode(c16_, pcm, by);
        else { codec2_decode(c32_, pcm, by); codec2_decode(c32_, pcm + 160, by + 8); }
        float out[320], peak = 0;
        for (short v : pcm) peak = std::max(peak, std::fabs(float(v)));
        level_ = std::max({peak, level_ * 0.97f, 2000.f});
        for (int i = 0; i < 320; i++) out[i] = pcm[i] * 0.7f / level_;
        sink.audio(0, out, 320);
    }
    bool packetFrame(const float* s) {
        if (!haveLsf_) return false;
        std::vector<float> c(420, 0.f);
        int k = 0;
        for (int i = 0; i < 420 && k < 368; i++) if (i % 8 != 7) c[i] = s[k++];
        auto b = viterbiK5(c);
        bool eof = b[200];
        int n = int(bitsToInt(&b[201], 5));
        int len = eof ? std::min(n, 25) : 25;
        for (int i = 0; i < len; i++) packet_.push_back(uint8_t(bitsToInt(&b[8 * i], 8)));
        want_ = SyncPacket; end_ = eof || packet_.size() > 900;
        if (eof && packet_.size() > 3) {
            std::vector<uint8_t> bits;
            for (uint8_t x : packet_) for (int i = 7; i >= 0; i--) bits.push_back(x >> i & 1);
            if (!crcM17(bits.data(), int(packet_.size())) && packet_[0] == 5) {
                std::string t = cleanText(std::string(packet_.begin() + 1, packet_.end() - 2));
                panels[0].set("Message", t);
                row_.info = t;
                if (row_.id) touchRow(row_);
            }
            packet_.clear();
            finish();
        }
        return true;
    }
    void finish() {
        if (!row_.id) return;
        endRow(row_);
        panels[0].active = false; panels[0].set("State", "Ended");
        haveLsf_ = false; lichMask_ = 0;
    }
};
}  // namespace
std::unique_ptr<Decoder> makeM17(Sink& s) { return std::make_unique<M17>(s); }
