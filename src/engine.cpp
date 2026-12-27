// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>

const ModeInfo kModes[kModeCount] = {
    {"auto", "Auto", "Listens for every digital mode at once and shows the one it hears."},
    {"dmr", "DMR", "Colour code, time slot, talk group, radio ID, talker alias, position"},
    {"dstar", "D-STAR", "Callsigns, repeater route, text message, position"},
    {"ysf", "Fusion", "Yaesu System Fusion C4FM: callsigns, repeater, group ID"},
    {"nxdn48", "NXDN 6.25k", "Radio access number, talk group, unit ID (Kenwood NEXEDGE, Icom IDAS)"},
    {"nxdn96", "NXDN 12.5k", "Radio access number, talk group, unit ID"},
    {"dpmr", "dPMR", "Colour code, called ID, caller ID"},
    {"p25", "P25", "Network access code, talk group, unit ID (Phase 1)"},
    {"m17", "M17", "Channel access number, callsigns, text"},
    {"aprs", "APRS", "Packet radio at 1200 and 9600 baud: callsign, path, position, message"},
    {"pocsag", "POCSAG", "Pager address, function, message (the DAPNET pager network)"},
    {"fm", "Analogue FM", "Ordinary FM voice, for listening only"},
};
int modeFromId(const std::string& id) { for (int i = 0; i < kModeCount; i++) if (id == kModes[i].id) return i; return -1; }

std::string clockText(const char* f) {
    time_t t = time(nullptr);
    char b[64];
    strftime(b, sizeof b, f, localtime(&t));
    return b;
}

static std::unique_ptr<Decoder> make(int mode, Sink& s) {
    switch (mode) {
        case kDmr: return makeDmr(s);
        case kDstar: return makeDsd(s, DsdMode::DStar);
        case kYsf: return makeDsd(s, DsdMode::Ysf);
        case kNxdn48: return makeNxdn(s, false);
        case kNxdn96: return makeNxdn(s, true);
        case kDpmr: return makeDpmr(s);
        case kP25: return makeP25(s);
        case kM17: return makeM17(s);
        case kAprs: return makeAprs(s);
        case kPocsag: return makePocsag(s);
    }
    return nullptr;
}

// One decoder and its way to the loudspeaker and the log.
struct Engine::Route : Sink {
    Engine& e; int mode; std::unique_ptr<Decoder> dec;
    std::map<uint64_t, CallRow> open;
    Route(Engine& en, int m) : e(en), mode(m), dec(make(m, *this)) {}
    void audio(int ch, const float* p, int n) override {
        // In Auto the first mode heard keeps the loudspeaker until it falls silent.
        if (e.voiceOwner_ != mode && e.time_ - e.voiceAt_ < 0.6) return;
        e.voiceOwner_ = mode; e.voiceAt_ = e.time_;
        if (mode == kDmr && e.slot_ && ch != e.slot_ - 1) return;
        float b[960];
        for (int i = 0; i < n && i < 960; i++) b[i] = p[i] * e.gain_;
        if (mode == kDmr && !e.slot_) {                            // both slots: the first to speak is heard
            if (ch != slotNow && e.time_ - slotAt < 0.6) return;
            slotNow = ch; slotAt = e.time_;
        }
        if (e.gain_ > 0) e.audio.play(b, std::min(n, 960));
    }
    int slotNow = 0; double slotAt = -1e9;
    void row(const CallRow& r) override { e.logRow(r); }
    std::string clock() override { return clockText("%H:%M:%S"); }
    double freqMHz() override { return e.tunedNow_ / 1e6; }
};

Engine::Engine(const std::string& dir) : dir_(dir) {
    for (int m = kDmr; m <= kPocsag; m++) routes_.push_back(std::make_unique<Route>(*this, m));
    ctl_ = std::thread([this] { control(); });
    dsp_ = std::thread([this] { process(); });
}
Engine::~Engine() { quit_ = true; ctl_.join(); dsp_.join(); }

void Engine::set(const Settings& s) { std::lock_guard<std::mutex> l(m_); double t = want_.scan && s.scan ? want_.tuned : s.tuned; want_ = s; want_.tuned = t; }
double Engine::tuned() { std::lock_guard<std::mutex> l(m_); return want_.tuned; }
void Engine::startRadio() { std::lock_guard<std::mutex> l(m_); cmd_ = 1; snap_.starting = true; snap_.error.clear(); }
void Engine::startFile(const std::string& p) { std::lock_guard<std::mutex> l(m_); cmd_ = 2; file_ = p; snap_.starting = true; snap_.error.clear(); }
void Engine::stop() { std::lock_guard<std::mutex> l(m_); cmd_ = 3; }
void Engine::clearLog() { std::lock_guard<std::mutex> l(m_); clear_ = true; }
Snapshot Engine::view() { std::lock_guard<std::mutex> l(m_); return snap_; }
bool Engine::toggleRecording(std::string& msg) { std::lock_guard<std::mutex> l(m_); recWant_ = !recWant_; msg = recMsg_; return recWant_; }

uint64_t Engine::spectrum(uint64_t have, std::vector<std::vector<float>>& rows, double& c, double& r, float& fl) {
    std::lock_guard<std::mutex> l(m_);
    c = center_; r = rate_; fl = floor_;
    rows.clear();
    uint64_t n = std::min<uint64_t>(specCount_ - std::min(have, specCount_), spec_.size());
    for (uint64_t i = spec_.size() - n; i < spec_.size(); i++) rows.push_back(spec_[size_t(i)]);
    return specCount_;
}

// The receiver has a spur in the middle of its span, so the middle is kept away from the tuned channel,
// and outside the 2 m band when the span is wide enough.
double Engine::pickCenter(double f, const RadioSettings& r) {
    double half = r.bandwidthKHz() * 500.0 * 0.96;
    if (half > 2.3e6 && f >= 143.95e6 && f <= 146.05e6) return 146.25e6;
    if (half > 2.3e6 && f >= 430e6 && f < 434.35e6) return 432.013e6 + (std::fabs(f - 432.013e6) < 30e3 ? 0.1e6 : 0);
    if (half > 2.3e6 && f >= 435.45e6 && f <= 440e6) return 437.763e6 + (std::fabs(f - 437.763e6) < 30e3 ? 0.1e6 : 0);
    return std::round((f + half * 0.35) / 1000) * 1000 + 3e3;
}

// Talks to the receiver, so that a slow driver never holds up the screen or the sound.
void Engine::control() {
    RadioSettings used;
    bool file = false;
    while (!quit_) {
        int cmd; Settings s; std::string path;
        { std::lock_guard<std::mutex> l(m_); cmd = cmd_; cmd_ = 0; s = want_; path = file_; }
        std::string err;
        if (cmd) {
            live_ = false;
            player_.stop(); radio_.stop(); ring_.clear();
            epoch_++;
            bool ok = false;
            if (cmd == 1) {
                file = false;
                used = s.radio;
                used.center = pickCenter(s.tuned, used);
                ring_.resize(size_t(used.rate));
                rate_ = used.rate; center_ = used.center; usable_ = used.bandwidthKHz() * 1000.0;
                live_ = ok = radio_.start(used, ring_, err);
            } else if (cmd == 2) {
                file = true;
                center_ = s.tuned;
                ok = player_.start(path, ring_, err);
                rate_ = player_.rate(); usable_ = player_.rate();
                live_ = ok;
            }
            epoch_++;
            std::lock_guard<std::mutex> l(m_);
            snap_.running = ok; snap_.starting = cmd_ == 1 || cmd_ == 2; snap_.error = err; snap_.file = file;
            size_t sl = path.find_last_of("\\/");
            snap_.source = !ok ? "" : file ? "Recording: " + (sl == std::string::npos ? path : path.substr(sl + 1)) : radio_.description();
            if (!ok) { spec_.clear(); snap_.modes.clear(); }
        } else if (live_ && !file) {
            RadioSettings r = s.radio;
            r.center = used.center;
            // Retune only when the channel has left the usable span or sits on the middle.
            double off = std::fabs(s.tuned - used.center);
            if (off > used.bandwidthKHz() * 480.0 || off < 12e3) r.center = pickCenter(s.tuned, r);
            bool moved = r.center != used.center;
            if (r.rate != used.rate) { std::lock_guard<std::mutex> l(m_); if (!cmd_) cmd_ = 1; continue; }
            if (moved) epoch_++;
            if (!radio_.apply(r, err)) { std::lock_guard<std::mutex> l(m_); snap_.error = err; }
            used = r;
            if (moved) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); ring_.clear(); center_ = r.center; epoch_++; }
            radio_.poll();
            if (radio_.lost()) {
                live_ = false; radio_.stop(); epoch_++;
                std::lock_guard<std::mutex> l(m_);
                snap_.running = false; snap_.error = "The RSP1A was disconnected. Check its USB cable and press Start again.";
                spec_.clear(); snap_.modes.clear();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    player_.stop(); radio_.stop();
}

void Engine::logRow(const CallRow& r) {
    auto it = std::find_if(log_.rbegin(), log_.rend(), [&](const CallRow& x) { return x.id == r.id; });
    if (it != log_.rend()) *it = r; else log_.push_back(r);
    if (log_.size() > 1000) log_.pop_front();
    logV_++;
    if (!r.live && saveLog_) saveRow(r);
}
void Engine::saveRow(const CallRow& r) {
    std::string path = dir_ + "logs/calls-" + clockText("%Y%m%d") + ".csv";
    FILE* f = openFile(path, "ab");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fputs("Date,Time,Frequency MHz,Mode,Code,Slot,To,From,Seconds,Details\r\n", f);
    // Quoted, and never starting with a character that a spreadsheet would run as a formula
    auto q = [](const std::string& s) {
        std::string o = "\"";
        if (!s.empty() && strchr("=+-@", s[0])) o += '\'';
        for (char c : s) { if (c == '"') o += '"'; o += c; }
        return o + "\"";
    };
    fprintf(f, "%s,%s,%.5f,%s,%s,%s,%s,%s,%.1f,%s\r\n", clockText("%Y-%m-%d").c_str(), r.clock.c_str(), r.freqMHz, q(r.mode).c_str(), q(r.code).c_str(),
            q(r.slot).c_str(), q(r.to).c_str(), q(r.from).c_str(), r.last - r.start, q(r.info).c_str());
    fclose(f);
}

// Strongest unvisited signal in the visible span, or 0.
double Engine::nextChannel(const std::vector<float>& db, float floor, const Settings& s) {
    double c = center_, r = rate_, use = usable_ * 0.96, bin = r / kFft, best = 0;
    float bestDb = 0;
    const int half = std::max(1, int(5000 / bin));
    double lo = std::max(s.scanLow, c - use / 2), hi = std::min(s.scanHigh, c + use / 2);
    for (double f = std::ceil(lo / 12500) * 12500; f <= hi; f += 12500) {
        if (std::fabs(f - c) < 12e3) continue;
        auto sk = skip_.find(f);
        if (sk != skip_.end() && time_ < sk->second) continue;
        int k = int((f - c) / bin + kFft / 2);
        if (k - half < 0 || k + half >= kFft) continue;
        double p = 0;
        for (int i = k - half; i <= k + half; i++) p += std::pow(10., db[size_t(i)] / 10.);
        float d = float(10 * std::log10(p / (2 * half + 1))) - floor;
        if (d > s.squelch && d > bestDb) { bestDb = d; best = f; }
    }
    return best;
}

void Engine::process() {
    Fft fft(kFft);
    std::vector<float> win(kFft), smooth(kFft, -120.f), row(kFft);
    double wsum = 0;
    for (int i = 0; i < kFft; i++) { win[size_t(i)] = float(0.42 - 0.5 * std::cos(2 * M_PI * i / kFft) + 0.08 * std::cos(4 * M_PI * i / kFft)); wsum += win[size_t(i)]; }
    std::vector<cf32> fb(kFft), iq, base, acc;
    std::vector<short> raw;
    std::vector<float> hz, fmOut;
    Channelizer chan; FmDemod demod; FmAudio fm;
    WavWriter rec;
    int epoch = -1, mode = -1;
    double tuned = 0, sinceSpec = 0, sinceView = 0, signalAt = -1e9, signalFrom = 0, dwellFrom = 0, bw = 0;
    float floor = -120, snr = 0, err = 0;
    bool sig = false, scanning = false, holding = false;
    Settings s;
    std::vector<float> pick;
    auto resetAll = [&] { for (auto& r : routes_) r->dec->reset(); voiceOwner_ = -1; voiceAt_ = -1e9; err = 0; signalFrom = signalAt = -1e9; };

    while (!quit_) {
        bool wantRec;
        {
            std::lock_guard<std::mutex> l(m_);
            s = want_; wantRec = recWant_;
            if (clear_) { clear_ = false; log_.clear(); logV_++; }
        }
        slot_ = s.slot; gain_ = s.mute ? 0.f : s.volume * s.volume * 1.5f; saveLog_ = s.saveLog;
        const double rate = rate_, center = center_;
        size_t want = size_t(rate / 100);
        if (raw.size() < want * 2 + 2) raw.resize(want * 2 + 2);
        size_t n = live_ && want ? ring_.read(raw.data(), want, 30) : 0;
        if (!n) {
            if (!live_) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                if (epoch != epoch_) { resetAll(); epoch = epoch_; mode = -1; }
            }
            std::lock_guard<std::mutex> l(m_);
            snap_.log.assign(log_.begin(), log_.end()); snap_.logVersion = logV_;
            if (!live_) { snap_.signal = false; snap_.heard = -1; snap_.recording = false; if (rec.isOpen()) rec.close(); recWant_ = false; }
            continue;
        }
        time_ += double(n) / rate;
        double wantBw = s.mode == kAprs || s.mode == kPocsag || s.mode == kFm ? 16000 : 12500;
        if (epoch != epoch_ || s.mode != mode || s.tuned != tuned || wantBw != bw) {
            bool samples = epoch != epoch_;
            resetAll();
            epoch = epoch_; mode = s.mode; tuned = s.tuned; bw = wantBw;
            chan.configure(rate, tuned - center, bw);
            demod = FmDemod(); fm = FmAudio();
            dwellFrom = time_;
            if (samples) { acc.clear(); std::fill(smooth.begin(), smooth.end(), -120.f); skip_.clear(); }
            tunedNow_ = tuned;
        }
        iq.resize(n);
        for (size_t i = 0; i < n; i++) iq[i] = {raw[2 * i] / 32768.f, raw[2 * i + 1] / 32768.f};

        // Spectrum, 25 lines a second
        sinceSpec += double(n) / rate;
        const bool slow = rate * 0.04 < kFft;                      // low rates need overlapping blocks to keep that pace
        if (sinceSpec >= 0.04 || slow || !acc.empty()) {
            size_t take = slow ? n : std::min(n, size_t(kFft) - acc.size());
            acc.insert(acc.end(), iq.begin(), iq.begin() + long(take));
            if (acc.size() > size_t(kFft)) acc.erase(acc.begin(), acc.end() - kFft);
            if (acc.size() == size_t(kFft) && sinceSpec >= 0.04) {
                for (int i = 0; i < kFft; i++) fb[size_t(i)] = acc[size_t(i)] * win[size_t(i)];
                if (!slow) acc.clear();
                sinceSpec = 0;
                fft.run(fb.data());
                for (int i = 0; i < kFft; i++) {
                    float p = std::norm(fb[size_t((i + kFft / 2) % kFft)]) / float(wsum * wsum);
                    row[size_t(i)] = 10 * std::log10(p + 1e-15f);
                    smooth[size_t(i)] = smooth[size_t(i)] < -119.9f ? row[size_t(i)] : smooth[size_t(i)] + (row[size_t(i)] - smooth[size_t(i)]) * 0.35f;
                }
                // Noise floor: the quietest third of the usable span
                double use = std::min(1.0, usable_ * 0.9 / rate);
                pick.assign(smooth.begin() + long(kFft * (0.5 - use / 2)), smooth.begin() + long(kFft * (0.5 + use / 2)));
                std::nth_element(pick.begin(), pick.begin() + long(pick.size() * 0.35), pick.end());
                floor = pick[size_t(pick.size() * 0.35)] + 1;
                double bin = rate / kFft;
                int k = int((tuned - center) / bin + kFft / 2), half = std::max(1, int(4000 / bin));
                double p = 0; int cnt = 0;
                for (int i = std::max(0, k - half); i <= std::min(kFft - 1, k + half); i++) { p += std::pow(10., smooth[size_t(i)] / 10.); cnt++; }
                snr = cnt ? float(10 * std::log10(p / cnt)) - floor : 0;
                sig = snr > s.squelch - (sig ? 2 : 0);
                if (floor < -140) { std::fill(smooth.begin(), smooth.end(), -120.f); snr = 0; sig = false; }     // silence between repeats of a recording
                else {
                    std::lock_guard<std::mutex> l(m_);
                    spec_.push_back(row);
                    if (spec_.size() > 60) spec_.pop_front();
                    specCount_++;
                    floor_ = floor;
                }
            }
        }
        if (sig) { if (time_ - signalAt > 0.7) signalFrom = time_; signalAt = time_; }

        chan.process(iq.data(), n, base);
        demod.process(base, hz);
        if (wantRec != rec.isOpen()) {
            std::string msg;
            if (wantRec) {
                std::string name = "recordings/iq-" + clockText("%Y%m%d-%H%M%S") + fmt("-%.4fMHz.wav", tuned / 1e6);
                msg = rec.open(dir_ + name, kChanRate, 2) ? "Recording to " + name : "Could not create the recording. The program's folder may be read-only.";
            } else { rec.close(); msg = "Recording saved in the recordings folder"; }
            std::lock_guard<std::mutex> l(m_);
            snap_.notice = msg;
            if (wantRec && !rec.isOpen()) recWant_ = false;
        }
        if (rec.isOpen()) {
            std::vector<short> w(base.size() * 2);
            for (size_t i = 0; i < base.size(); i++) { w[2 * i] = short(std::clamp(base[i].real(), -1.f, 1.f) * 32767); w[2 * i + 1] = short(std::clamp(base[i].imag(), -1.f, 1.f) * 32767); }
            rec.write(w.data(), w.size());
        }
        if (sig) for (float h : hz) err += (std::clamp(h, -6000.f, 6000.f) - err) * 0.00003f;

        int heard = -1; double heardAt = 0.5;
        if (mode == kFm) {
            fm.process(hz.data(), hz.size(), fmOut);
            if (sig && gain_ > 0) { for (float& x : fmOut) x = std::clamp(x * gain_, -1.f, 1.f); audio.play(fmOut.data(), int(fmOut.size())); }
            if (sig) heard = kFm;
        } else {
            for (auto& r : routes_) {
                if (mode != kAuto && r->mode != mode) continue;
                r->dec->process(hz.data(), int(hz.size()));
                double age = r->dec->now() - r->dec->lastSync;
                if (age < heardAt) { heardAt = age; heard = r->mode; }
            }
        }

        // Scanner: wait on a channel while a wanted signal is there, then move to the next one that has a signal.
        if (s.scan) {
            if (!scanning) { scanning = true; skip_.clear(); }
            bool recent = false;
            for (auto& r : routes_) if ((mode == kAuto || r->mode == mode) && r->dec->now() - r->dec->lastSync < 2.5) recent = true;
            double here = time_ - dwellFrom;
            holding = recent || (sig && mode == kFm);
            if (!holding && here > (time_ - signalAt < 0.3 ? 2.0 : 0.6)) {
                if (time_ - signalAt < 0.3) skip_[std::round(tuned / 12500) * 12500] = time_ + 60;    // a signal, but not one of ours
                double f = nextChannel(smooth, floor, s);
                if (f && f != tuned) { std::lock_guard<std::mutex> l(m_); if (want_.scan) want_.tuned = f; }
            }
        } else scanning = holding = false;

        sinceView += double(n) / rate;
        if (sinceView < 0.05) continue;
        sinceView = 0;
        std::vector<ModeView> v;
        if (mode != kFm)
            for (auto& r : routes_)
                if (mode == kAuto || r->mode == mode)
                    v.push_back({r->mode, r->dec->name, r->dec->summary, r->dec->panels, r->dec->now() - r->dec->lastSync, r->dec->now()});
        std::lock_guard<std::mutex> l(m_);
        if (!snap_.running) continue;
        snap_.modes = std::move(v);
        if (snap_.logVersion != logV_) { snap_.log.assign(log_.begin(), log_.end()); snap_.logVersion = logV_; }
        snap_.center = center; snap_.rate = rate; snap_.usable = usable_; snap_.tuned = tuned;
        snap_.snr = snr; snap_.signal = sig; snap_.freqError = err; snap_.heard = heard; snap_.scanHolding = holding;
        snap_.unknownFor = heard < 0 && time_ - signalAt < 0.3 ? time_ - std::max(signalFrom, dwellFrom) : 0;
        snap_.dropped = ring_.dropped(); snap_.overload = !snap_.file && radio_.overload(); snap_.gainReduction = radio_.gainReduction();
        snap_.recording = rec.isOpen();
    }
    resetAll();                                                  // writes calls in progress to the log
}
