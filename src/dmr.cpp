// DMR (ETSI TS 102 361-1/-2): both time slots, link control, talker alias, GPS and voice.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "fec.h"
#include "fsk4.h"
#include "ambe_tables.h"
#include "vocoder.h"
#include <algorithm>
#include <map>

namespace {
enum Pat { BsVoice, BsData, MsVoice, MsData, Ts1Voice, Ts1Data, Ts2Voice, Ts2Data };
constexpr double kSlot = 1440;            // 30 ms at 48 kHz

struct Slot {
    bool voice = false;
    int frame = 0;                         // position in the superframe, 0..5
    double nextT = 0;                      // sync centre time of the next voice burst
    int missed = 0;
    SyncHit ref;
    uint8_t emb[128] = {};
    int embMask = 0;
    bool encrypted = false, haveLc = false;
    bool group = true;
    uint32_t to = 0, from = 0;
    std::string alias;
    uint8_t aliasBits[4][56] = {};
    int aliasMask = 0;
    double lastVoice = -1e9;
    CallRow row;
    Vocoder voc;
};

class Dmr : public Decoder {
public:
    explicit Dmr(Sink& s) : Decoder(s, "DMR"), rx_(4800, 0.2, Fsk4Receiver::RRC, 648, 0.86f), rs_(8, 0x11D, 3) {
        const std::pair<Pat, uint64_t> p[] = {
            {BsVoice, 0x755FD7DF75F7}, {BsData, 0xDFF57D75DF5D}, {MsVoice, 0x7F7D5DD57DFD}, {MsData, 0xD5D7F77FD757},
            {Ts1Voice, 0x5D577F7757FF}, {Ts1Data, 0xF7FDD5DDFD55}, {Ts2Voice, 0x7DFFD5F55D5F}, {Ts2Data, 0xD7557F5FF7F5}};
        for (auto& x : p) rx_.addPattern(x.first, x.second, 24);
        panels.resize(2);
        panels[0].title = "Time slot 1";
        panels[1].title = "Time slot 2";
    }
    void reset() override {
        rx_.reset(); samples = 0; pend_.clear(); conf_ = 0; anchorSet_ = false; lastSync = -1e9; summary.clear(); cc_ = -1; ccNew_ = -1;
        for (int i = 0; i < 2; i++) { endRow(s_[i].row); s_[i] = Slot(); panels[i].clear(); panels[i].active = false; panels[i].lastHeard = -1; }
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            rx_.push(hz[i], [&](const SyncHit& h) { pend_.push_back(h); });
            samples++;
            // A burst can be read once its second half has arrived.
            while (!pend_.empty() && double(rx_.count()) > pend_.front().t + 55 * 10 + 4) {
                SyncHit h = pend_.front();
                pend_.erase(pend_.begin());
                burst(h);
            }
            if ((samples & 15) == 0) flywheel();
        }
    }

private:
    Fsk4Receiver rx_;
    ReedSolomon rs_;
    std::vector<SyncHit> pend_;
    Slot s_[2];
    bool anchorSet_ = false;
    double anchorT_ = 0;
    int anchorSlot_ = 0, conf_ = 0;
    int cc_ = -1, ccNew_ = -1;

    int slotOf(const SyncHit& h, const float* cach) {
        int s = 0;
        if (anchorSet_) s = anchorSlot_ ^ int(std::llround((h.t - anchorT_) / kSlot) & 1);
        int told = -1;
        if (h.id == Ts1Voice || h.id == Ts1Data) told = 0;
        else if (h.id == Ts2Voice || h.id == Ts2Data) told = 1;
        else if (h.id == BsVoice || h.id == BsData) {
            uint8_t b[24];
            dibitsToBits(cach, 12, b);
            static const int pos[7] = {0, 4, 8, 12, 14, 18, 22};
            uint32_t w = 0;
            for (int p : pos) w = w << 1 | b[p];
            int d;
            if (hamming7_4(w, d) >= 0) told = d >> 2 & 1;
        }
        if (told >= 0) {
            if (!anchorSet_ || conf_ <= 0) { s = told; conf_ = 1; }
            else if (told == s) conf_ = std::min(conf_ + 1, 6);
            else conf_--;
        }
        anchorSet_ = true; anchorT_ = h.t; anchorSlot_ = s;
        return s;
    }
    static bool isMs(int id) { return id == MsVoice || id == MsData; }
    static bool isVoice(int id) { return id == BsVoice || id == MsVoice || id == Ts1Voice || id == Ts2Voice; }

    void colour(int cc, int slot) {
        // Two agreeing bursts are needed, so that a single damaged one never shows a wrong code.
        if (cc != cc_ && cc != ccNew_) { ccNew_ = cc; return; }
        cc_ = ccNew_ = cc;
        lastSync = now();
        summary = fmt("Colour code %d", cc);
        panels[slot].set("Colour code", std::to_string(cc));
        if (s_[slot].row.id) s_[slot].row.code = fmt("CC %d", cc);
    }

    void burst(const SyncHit& h) {
        float sym[144];
        rx_.symbols(h.t - 89 * 10, 144, h, sym);          // CACH (12) + burst (132)
        int slot = slotOf(h, sym);
        const char* src = isMs(h.id) ? "Direct from a radio (slot unknown)" : (h.id >= Ts1Voice ? "Direct from a radio" : "Repeater");
        if (isVoice(h.id)) {
            Slot& s = s_[slot];
            if (!s.voice) { s.voice = true; s.embMask = 0; }
            s.frame = 0; s.missed = 0; s.ref = h; s.nextT = h.t;
            if (cc_ >= 0 && now() - lastSync < 2) panels[slot].set("Source", src);
            voiceBurst(slot, h, sym + 12);
            advance(s);
        } else {
            data(slot, sym + 12, src);
        }
    }
    void advance(Slot& s) { s.frame = (s.frame + 1) % 6; s.nextT += 2 * kSlot; }

    void flywheel() {
        for (int i = 0; i < 2; i++) {
            Slot& s = s_[i];
            if (s.voice && double(rx_.count()) > s.nextT + 55 * 10 + 12) {
                if (s.frame == 0) {
                    SyncHit h = rx_.probe(s.ref.id, s.nextT, 2);
                    if (h.corr > 0.6f) { s.ref = h; s.nextT = h.t; s.missed = 0; }
                    else if (++s.missed > 1) { stopVoice(i); continue; }
                }
                float sym[144];
                SyncHit h = s.ref; h.t = s.nextT;
                rx_.symbols(h.t - 89 * 10, 144, h, sym);
                if (!voiceBurst(i, h, sym + 12)) { stopVoice(i); continue; }
                advance(s);
            }
            if (s.row.id && now() - s.lastVoice > 0.7) finish(i);
        }
    }
    int badEmb_[2] = {0, 0};

    bool voiceBurst(int slot, const SyncHit&, const float* sym) {
        Slot& s = s_[slot];
        uint8_t b[264];
        dibitsToBits(sym, 132, b);
        if (s.frame == 0) { s.embMask = 0; badEmb_[slot] = 0; }
        else {
            uint8_t e[16];
            std::copy(b + 108, b + 116, e);
            std::copy(b + 148, b + 156, e + 8);
            int d = 0;
            // The link control fragments come in a fixed order, which also rules out a steady carrier.
            static const int lcss[5] = {-1, 1, 3, 3, 2};
            bool ok = qr16_7(bitsToInt(e, 16), 2, d) >= 0 && (s.frame == 5 ? d != 0 : (d & 3) == lcss[s.frame]);
            if (s.frame == 5 && d == 0 && cc_ == 0) ok = true;
            if (ok) {
                badEmb_[slot] = 0;
                colour(d >> 3, slot);
                if (s.frame <= 4) {
                    std::copy(b + 116, b + 148, s.emb + 32 * (s.frame - 1));
                    s.embMask |= 1 << (s.frame - 1);
                    if (s.frame == 4 && s.embMask == 15) embeddedLc(slot);
                }
            } else if (++badEmb_[slot] >= 3) return false;     // the transmission has gone
        }
        Panel& p = panels[slot];
        const bool trusted = cc_ >= 0 && now() - lastSync < 0.5;
        if (trusted) {
            if (!s.row.id) startCall(slot);
            p.active = true; p.lastHeard = now(); s.lastVoice = now();
            p.set("State", s.encrypted ? "Encrypted voice (muted)" : "Voice");
        }
        static const int start[3] = {0, 36, 96};
        int errs = 0;
        for (int f = 0; f < 3; f++) {
            char fr[4][24] = {};
            for (int i = 0; i < 36; i++) {
                int k = start[f] + i;
                if (f == 1 && i >= 18) k = 78 + (i - 18);
                fr[rW[i]][rX[i]] = char(b[2 * k]);
                fr[rY[i]][rZ[i]] = char(b[2 * k + 1]);
            }
            float pcm[160];
            errs += s.voc.ambe2450(fr, pcm);
            if (!trusted || s.encrypted) std::fill(pcm, pcm + 160, 0.f);
            if (trusted) sink.audio(slot, pcm, 160);
        }
        if (trusted) p.set("Bit errors", fmt("%.1f%%", errs * 100.0 / 141));
        return true;
    }

    void stopVoice(int slot) { s_[slot].voice = false; s_[slot].embMask = 0; s_[slot].voc.reset(); }

    void startCall(int slot) {
        Slot& s = s_[slot];
        s.encrypted = false; s.haveLc = false; s.alias.clear(); s.aliasMask = 0; s.to = s.from = 0;
        Panel& p = panels[slot];
        std::string src = p.get("Source");
        p.clear();
        for (const char* k : {"Colour code", "Talk group", "From", "State"}) p.set(k, "-");
        if (cc_ >= 0) p.set("Colour code", std::to_string(cc_));
        if (!src.empty()) p.set("Source", src);
        beginRow(s.row, "DMR");
        s.row.slot = isMs(s.ref.id) ? "-" : std::to_string(slot + 1);
        if (cc_ >= 0) s.row.code = fmt("CC %d", cc_);
        s.lastVoice = now();
        touchRow(s.row);
    }
    void finish(int slot) {
        endRow(s_[slot].row);
        panels[slot].active = false;
        panels[slot].set("State", "Ended");
    }

    void linkControl(int slot, const uint8_t* lc) {       // 72 bits
        Slot& s = s_[slot];
        Panel& p = panels[slot];
        int flco = int(bitsToInt(lc + 2, 6)), fid = int(bitsToInt(lc + 8, 8));
        if (flco == 0 || flco == 3) {
            int opt = int(bitsToInt(lc + 16, 8));
            uint32_t to = bitsToInt(lc + 24, 24), from = bitsToInt(lc + 48, 24);
            if (!to && !from) return;
            if (s.haveLc && (to != s.to || from != s.from)) endRow(s.row);
            if (!s.row.id) startCall(slot);
            lastSync = now();
            s.haveLc = true; s.group = flco == 0; s.to = to; s.from = from;
            s.encrypted = p.encrypted = opt & 0x40;
            p.set("Talk group", s.group ? "TG " + std::to_string(to) : "Private call to " + dmrName(to));
            p.set("From", dmrName(from));
            if (opt & 0x80) p.set("Priority", "Emergency");
            s.row.to = s.group ? "TG " + std::to_string(to) : "Private " + dmrName(to);
            s.row.from = dmrName(from);
            if (s.encrypted) s.row.info = "Encrypted";
            touchRow(s.row);
        } else if (flco >= 4 && flco <= 7 && fid == 0) {
            std::copy(lc + 16, lc + 72, s.aliasBits[flco - 4]);
            s.aliasMask |= 1 << (flco - 4);
            alias(slot);
        } else if (flco == 8 && fid == 0) {
            int lon = int(bitsToInt(lc + 23, 25)), lat = int(bitsToInt(lc + 48, 24));
            if (lon & 1 << 24) lon -= 1 << 25;
            if (lat & 1 << 23) lat -= 1 << 24;
            p.set("Position", fmt("%.5f, %.5f", lat * 180.0 / (1 << 24), lon * 360.0 / (1 << 25)));
            if (s.row.id) { s.row.info = p.get("Position"); touchRow(s.row); }
        }
    }
    void alias(int slot) {
        Slot& s = s_[slot];
        if (!(s.aliasMask & 1)) return;
        const uint8_t* h = s.aliasBits[0];
        int format = int(bitsToInt(h, 2)), len = int(bitsToInt(h + 2, 5));
        std::vector<uint8_t> bits(h + (format == 0 ? 7 : 8), h + 56);
        for (int k = 1; k < 4 && (s.aliasMask >> k & 1); k++) bits.insert(bits.end(), s.aliasBits[k], s.aliasBits[k] + 56);
        int w = format == 0 ? 7 : format == 3 ? 16 : 8;
        std::string t;
        for (int i = 0; i < len && size_t(i + 1) * w <= bits.size(); i++) t += char(bitsToInt(&bits[i * w], w) & 0xFF);
        t = cleanText(t);
        if (t.empty()) return;
        s.alias = t;
        panels[slot].set("Talker alias", t);
        if (s.row.id) { s.row.info = t; touchRow(s.row); }
    }

    void embeddedLc(int slot) {
        Slot& s = s_[slot];
        uint8_t m[8][16];
        for (int i = 0; i < 128; i++) m[i % 8][i / 8] = s.emb[i];
        for (int r = 0; r < 7; r++) if (!hamming16_11(m[r])) return;
        for (int c = 0; c < 16; c++) {
            int x = 0;
            for (int r = 0; r < 8; r++) x ^= m[r][c];
            if (x) return;
        }
        uint8_t lc[72];
        int n = 0, cs = 0;
        for (int r = 0; r < 7; r++) for (int c = 0; c < (r < 2 ? 11 : 10); c++) lc[n++] = m[r][c];
        for (int r = 2; r < 7; r++) cs = cs << 1 | m[r][10];
        int sum = 0;
        for (int i = 0; i < 9; i++) sum += int(bitsToInt(lc + 8 * i, 8));
        if (sum % 31 == cs) linkControl(slot, lc);
    }

    static bool bptc(const uint8_t* in, uint8_t* out96) {
        uint8_t d[196];
        for (int i = 0; i < 196; i++) d[i] = in[i * 181 % 196];
        uint8_t m[13][15];
        for (int r = 0; r < 13; r++) for (int c = 0; c < 15; c++) m[r][c] = d[1 + r * 15 + c];
        for (int pass = 0; pass < 5; pass++) {
            bool ok = true;
            for (int c = 0; c < 15; c++) {
                uint8_t v[13];
                for (int r = 0; r < 13; r++) v[r] = m[r][c];
                ok &= hamming13_9(v);
                for (int r = 0; r < 13; r++) { ok &= v[r] == m[r][c]; m[r][c] = v[r]; }
            }
            for (int r = 0; r < 9; r++) {
                uint8_t v[15];
                std::copy(m[r], m[r] + 15, v);
                ok &= hamming15_11(v);
                ok &= std::equal(v, v + 15, m[r]);
                std::copy(v, v + 15, m[r]);
            }
            if (ok) break;
        }
        int n = 0;
        for (int r = 0; r < 9; r++) for (int c = r ? 0 : 3; c < 11; c++) out96[n++] = m[r][c];
        return true;
    }

    static bool crcOk(const uint8_t* b, uint16_t mask) {
        return (uint16_t(~crcCcitt(b, 80, 0)) ^ mask) == bitsToInt(b + 80, 16);
    }

    void data(int slot, const float* sym, const char* src) {
        uint8_t b[264], st[20], in[196], out[96];
        dibitsToBits(sym, 132, b);
        std::copy(b + 98, b + 108, st);
        std::copy(b + 156, b + 166, st + 10);
        int d;
        if (golay20_8(bitsToInt(st, 20), 3, d) < 0) return;
        int type = d & 15;
        colour(d >> 4, slot);
        if (cc_ != d >> 4) return;
        Panel& p = panels[slot];
        if (s_[slot].voice) stopVoice(slot);
        std::copy(b, b + 98, in);
        std::copy(b + 166, b + 264, in + 98);
        if (type == 9) {                                    // idle
            if (!p.active && p.get("State") != "Ended") p.set("State", "Idle");
            return;
        }
        if (type != 1 && type != 2 && type != 3 && type != 6) return;
        bptc(in, out);
        if (type == 1 || type == 2) {
            std::vector<int> w(12);
            int mask = type == 1 ? 0x96 : 0x99;
            for (int i = 0; i < 12; i++) w[i] = int(bitsToInt(out + 8 * i, 8)) ^ (i >= 9 ? mask : 0);
            if (rs_.decode(w) < 0) return;
            uint8_t lc[72];
            for (int i = 0; i < 72; i++) lc[i] = w[i / 8] >> (7 - i % 8) & 1;
            if (type == 1) {
                linkControl(slot, lc);
                p.active = true; p.lastHeard = now(); s_[slot].lastVoice = now();
                p.set("Source", src);
            } else if (s_[slot].row.id) {
                linkControl(slot, lc);
                finish(slot);
            }
        } else if (type == 3) {
            if (!crcOk(out, 0xA5A5)) return;
            int op = int(bitsToInt(out + 2, 6)), fid = int(bitsToInt(out + 8, 8));
            if (fid) return;
            static const std::map<int, const char*> names = {
                {4, "Unit to unit request"}, {5, "Unit to unit answer"}, {38, "Negative response"}, {56, "Repeater wake-up"},
                {61, "Data preamble"}, {25, "Aloha (trunked control)"}, {40, "Announcement (trunked control)"}, {48, "Channel grant (trunked)"}};
            auto it = names.find(op);
            p.lastHeard = now();
            p.set("Signalling", it != names.end() ? it->second : fmt("CSBK %d", op));
            if (op == 4 || op == 5 || op == 61) {
                p.set("From", dmrName(bitsToInt(out + 56, 24)));
                p.set("Talk group", (op == 61 && out[17] ? "TG " : "To ") + std::to_string(bitsToInt(out + 32, 24)));
            } else if (op == 56) p.set("From", dmrName(bitsToInt(out + 56, 24)));
        } else if (type == 6) {
            if (!crcOk(out, 0xCCCC)) return;
            uint32_t to = bitsToInt(out + 16, 24), from = bitsToInt(out + 40, 24);
            bool group = out[0];
            p.lastHeard = now();
            p.set("State", "Data");
            p.set("From", dmrName(from));
            p.set("Talk group", (group ? "TG " : "To ") + std::to_string(to));
            CallRow r;
            beginRow(r, "DMR data");
            r.slot = std::to_string(slot + 1);
            r.code = fmt("CC %d", cc_);
            r.to = group ? "TG " + std::to_string(to) : dmrName(to);
            r.from = dmrName(from);
            r.info = fmt("Data packet, service %d", int(bitsToInt(out + 8, 4)));
            endRow(r);
        }
    }
};
}  // namespace

std::unique_ptr<Decoder> makeDmr(Sink& s) { return std::make_unique<Dmr>(s); }
