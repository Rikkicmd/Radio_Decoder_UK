// D-STAR and Yaesu System Fusion through the DSDcc library.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "dsd_decoder.h"
#include <algorithm>
#include <cmath>

namespace {
using DSDcc::DSDDecoder;

class DsdModes : public Decoder {
public:
    DsdModes(Sink& s, DsdMode m) : Decoder(s, label(m)), mode_(m) { panels.resize(1); panels[0].title = name + " call"; make(); }
    void reset() override {
        endRow(row_); make(); samples = 0; lastSync = -1e9; summary.clear(); lastCheck_ = -1e9;
        panels[0].clear(); panels[0].active = false; panels[0].lastHeard = -1;
    }
    void process(const float* hz, int n) override {
        for (int i = 0; i < n; i++) {
            // DSDcc measures the level itself and treats an exact zero as closed squelch.
            float x = std::clamp(hz[i] * 5.f, -32000.f, 32000.f);
            short v = short(x);
            unsigned before = DSDcc::g_goodChecks;
            d_->run(hz[i] == 0 ? short(0) : v == 0 ? short(1) : v);
            if (DSDcc::g_goodChecks != before) { checks_ = now() - lastCheck_ < 1 ? checks_ + 1 : 1; lastCheck_ = now(); }
            samples++;
            int na = 0;
            short* a = d_->getAudio1(na);
            if (na > 0) {
                if (row_.id && now() - lastSync < 0.5) {
                    float out[960];
                    na = std::min(na, 960);
                    for (int k = 0; k < na; k++) out[k] = a[k] / 32768.f * 0.75f;
                    sink.audio(0, out, na);
                }
                d_->resetAudio1();
            }
            if (samples % 960 == 0) poll();
        }
    }
private:
    DsdMode mode_;
    std::unique_ptr<DSDDecoder> d_;
    CallRow row_;
    double lastCheck_ = -1e9;
    int checks_ = 0;
    std::string key_;

    static std::string label(DsdMode m) {
        switch (m) {
        case DsdMode::DStar: return "D-STAR";
        default: return "Fusion (C4FM)";
        }
    }
    void make() {
        d_ = std::make_unique<DSDDecoder>();
        d_->setQuiet();
        d_->setUpsampling(0);
        d_->setStereo(false);
        d_->setDecodeMode(DSDDecoder::DSDDecodeNone, true);
        static const DSDDecoder::DSDDecodeMode m[] = {DSDDecoder::DSDDecodeDStar, DSDDecoder::DSDDecodeYSF};
        d_->setDecodeMode(m[int(mode_)], true);
        d_->setAudioGain(0);
    }
    static std::string clean(std::string s) {
        s = cleanText(s);
        for (char c : s) if (c != '*' && c != '_' && c != ' ' && c != '.') return s;
        return "";
    }
    void poll() {
        // A call is shown only while sync words and checksums keep being verified.
        bool ok = d_->inFrame() && now() - lastCheck_ < 0.9;
        // The D-STAR sync word alone is short: ask for two in a row, unless a header came with a valid checksum.
        if (mode_ == DsdMode::DStar && checks_ < 2 && clean(d_->getDStarDecoder().getMySign()).empty()) ok = false;
        std::vector<Field> f;
        std::string to, from, code, info, slot;
        auto add = [&](const char* k, const std::string& v) { f.push_back({k, v.empty() ? "-" : v}); };
        if (ok) switch (mode_) {
        case DsdMode::DStar: {
            auto& s = d_->getDStarDecoder();
            from = clean(s.getMySign()); to = clean(s.getYourSign());
            code = clean(s.getRpt1());
            std::string r2 = clean(s.getRpt2());
            info = clean(s.getInfoText());
            add("From", from); add("To", to); add("Repeater 1", code); add("Repeater 2", r2); add("Message", info);
            std::string loc = clean(s.getLocator());
            if (!loc.empty()) add("Locator", loc);
            break;
        }
        case DsdMode::Ysf: {
            auto& s = d_->getYSFDecoder();
            auto& h = s.getFICH();
            static const char* types[4] = {"Voice and data 1", "Data, full rate", "Voice and data 2", "Voice, full rate"};
            from = clean(s.getSrc()); to = s.radioIdMode() ? clean(s.getDestId()) : clean(s.getDest());
            code = fmt("DG-ID %02d", h.getSquelchCode());
            add("From", from); add("To", to);
            add("DG-ID", h.isSquelchCodeEnabled() || h.getSquelchCode() ? fmt("%02d", h.getSquelchCode()) : "00 (open)");
            add("Repeater uplink", clean(s.getUplink())); add("Repeater downlink", clean(s.getDownlink()));
            add("Type", types[int(h.getDataType())]);
            add("Deviation", h.isNarrowMode() ? "Narrow" : "Wide");
            add("Path", h.isInternetPath() ? "Internet" : "Local");
            info = types[int(h.getDataType())];
            break;
        }
        }
        Panel& p = panels[0];
        if (ok) {
            lastSync = now();
            if (!row_.id) { p.clear(); beginRow(row_, name); }
            for (auto& x : f) if (x.value != "-" || p.get(x.key).empty()) p.set(x.key, x.value);
            p.set("State", "Receiving");
            p.active = true; p.lastHeard = now();
            if (!to.empty()) row_.to = to;
            if (!from.empty()) row_.from = from;
            if (!code.empty()) row_.code = code;
            if (!info.empty()) row_.info = info;
            summary = mode_ == DsdMode::DStar ? "" : code;
            std::string k = row_.to + "|" + row_.from + "|" + row_.code + "|" + row_.info;
            row_.last = now();
            if (k != key_ || samples % (kChanRate / 2) == 0) { key_ = k; touchRow(row_); }
        } else if (row_.id && now() - lastSync > 0.7) {
            endRow(row_); key_.clear();
            p.active = false; p.set("State", "Ended");
        }
    }
};
}  // namespace
std::unique_ptr<Decoder> makeDsd(Sink& s, DsdMode m) { return std::make_unique<DsdModes>(s, m); }
