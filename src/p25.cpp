// APCO P25 phase 1 (C4FM): network access code, talk group, source and voice.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "fec.h"
#include "fsk4.h"
#include "p25_tables.h"
#include "vocoder.h"

namespace {
class P25 : public Decoder {
public:
    explicit P25(Sink& s) : Decoder(s, "P25"), rx_(4800, 0, Fsk4Receiver::Boxcar, 600, 0.86f), rsLc_(6, 0x43, 12), rsEs_(6, 0x43, 8) {
        rx_.addPattern(0, 0x5575F5FF77FF, 24);
        panels.resize(1);
        panels[0].title = "P25 call";
    }
    void reset() override {
        rx_.reset(); samples = 0; have_ = false; expect_ = 0; pend_.clear(); lastSync = -1e9; summary.clear();
        endRow(row_); panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1; voc_.reset(); alg_ = 0x80; nac_ = -1;
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            rx_.push(hz[i], [&](const SyncHit& h) { pend_.push_back(h); });
            samples++;
            if (samples & 15) continue;
            if (!pend_.empty() && double(rx_.count()) > pend_[0].t + 35 * 10) {
                SyncHit h = pend_[0];
                pend_.erase(pend_.begin());
                // A new sync replaces a frame that is still being collected only when that frame is done or lost.
                if (!have_ || std::fabs(h.t - cur_.t) > 20) nid(h, false);
            }
            if (have_ && double(rx_.count()) > cur_.t + (864 - 24) * 10 + 4) { have_ = false; ldu(); expect_ = cur_.t + 8640; }
            if (expect_ > 0 && double(rx_.count()) > expect_ + 45 * 10) flywheel();
            if (row_.id && now() - lastVoice_ > 0.8) finish();
        }
    }
private:
    Fsk4Receiver rx_;
    ReedSolomon rsLc_, rsEs_;
    std::vector<SyncHit> pend_;
    SyncHit cur_;
    bool have_ = false;
    int duid_ = 0, nac_ = -1, alg_ = 0x80;
    double lastVoice_ = -1e9;
    CallRow row_;
    Vocoder voc_;

    // Dibits after the sync word with the status dibits (every 36th) removed.
    std::vector<uint8_t> dibits(const SyncHit& h, int count) {
        std::vector<uint8_t> v;
        for (int k = 24; int(v.size()) < count; k++) {
            if (k % 36 == 35) continue;
            float s;
            rx_.symbols(h.t + (k - 23) * 10, 1, h, &s);
            v.push_back(uint8_t(sliceDibit(s)));
        }
        return v;
    }
    bool nid(SyncHit h, bool expected) {
        auto d = dibits(h, 32);
        uint64_t w = 0;
        for (int x : d) w = w << 2 | unsigned(x);
        int nac, duid, e = p25Nid(w, nac, duid);
        if (e < 0 || (expected && nac != nac_)) return false;
        if (nac != nac_ && e > 5) return false;
        nac_ = nac; duid_ = duid; cur_ = h;
        lastSync = now();
        summary = fmt("NAC %03X", nac);
        Panel& p = panels[0];
        p.set("NAC", fmt("%03X", nac));
        p.lastHeard = now();
        if (duid == 0x5 || duid == 0xA) have_ = true;
        else if (duid == 0x3 || duid == 0xF) finish();
        else if (duid == 0x7) p.set("State", "Trunking control channel");
        else if (duid == 0xC) p.set("State", "Data");
        return true;
    }
    double expect_ = 0;                                 // where the next frame should start, or 0
    void flywheel() {                                   // carry on through a damaged sync word
        double t = expect_;
        expect_ = 0;
        if (have_ && std::fabs(cur_.t - t) < 40) return;
        SyncHit h = rx_.probe(0, t, 3);
        if (h.corr > 0.6f) nid(h, true);
    }

    void ldu() {
        auto d = dibits(cur_, 840 - 24);
        size_t pos = 32;
        std::vector<int> hex;
        Panel& p = panels[0];
        if (!row_.id) {
            p.clear();
            for (const char* k : {"NAC", "Talk group", "From", "State"}) p.set(k, "-");
            p.set("NAC", fmt("%03X", nac_));
            beginRow(row_, "P25");
            row_.code = fmt("NAC %03X", nac_);
            touchRow(row_);
        }
        lastVoice_ = p.lastHeard = now(); p.active = true;
        int errs = 0;
        for (int v = 0; v < 9; v++) {
            if (v >= 2 && v <= 7)
                for (int k = 0; k < 4; k++) {
                    int w = 0;
                    for (int i = 0; i < 5; i++) w = w << 2 | d[pos++];
                    hex.push_back(hamming10_6(w));
                }
            if (v == 8) pos += 16;                       // low speed data
            char fr[8][23] = {};
            for (int i = 0; i < 72; i++) {
                int x = d[pos++];
                fr[iW[i]][iX[i]] = char(x >> 1);
                fr[iY[i]][iZ[i]] = char(x & 1);
            }
            float pcm[160];
            errs += voc_.imbe4400(fr, pcm);
            if (alg_ != 0x80) std::fill(pcm, pcm + 160, 0.f);
            sink.audio(0, pcm, 160);
        }
        if (duid_ == 0x5 && rsLc_.decode(hex) >= 0) {
            uint8_t b[72];
            for (int i = 0; i < 72; i++) b[i] = hex[i / 6] >> (5 - i % 6) & 1;
            int lco = int(bitsToInt(b, 8));
            if (lco == 0 || lco == 3) {
                uint32_t to = lco == 0 ? bitsToInt(b + 32, 16) : bitsToInt(b + 24, 24), from = bitsToInt(b + 48, 24);
                row_.to = (lco == 0 ? "TG " : "Private ") + std::to_string(to);
                row_.from = std::to_string(from);
                p.set("Talk group", row_.to);
                p.set("From", row_.from);
                if (b[16]) p.set("Priority", "Emergency");
                touchRow(row_);
            }
        } else if (duid_ == 0xA && rsEs_.decode(hex) >= 0) {
            alg_ = hex[12] << 2 | hex[13] >> 4;
            int kid = (hex[13] & 15) << 12 | hex[14] << 6 | hex[15];
            p.encrypted = alg_ != 0x80;
            if (p.encrypted) {
                p.set("Encryption", fmt("Algorithm %02X, key %04X", alg_, kid));
                row_.info = "Encrypted";
                touchRow(row_);
            }
        }
        p.set("State", p.encrypted ? "Encrypted voice (muted)" : "Voice");
        p.set("Bit errors", fmt("%.1f%%", errs * 100.0 / (9 * 144)));
    }
    void finish() {
        if (!row_.id) return;
        endRow(row_);
        panels[0].active = false;
        panels[0].set("State", "Ended");
        voc_.reset(); alg_ = 0x80;
    }
};
}  // namespace
std::unique_ptr<Decoder> makeP25(Sink& s) { return std::make_unique<P25>(s); }
