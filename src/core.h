// Core types shared by the receiver, the decoders and the user interface.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using cf32 = std::complex<float>;
constexpr int kChanRate = 48000;  // every decoder works on 48 kHz FM-demodulated audio, in Hz of deviation

struct Field { std::string key, value; };

// One "card" of live information. DMR has two (one per time slot), the other modes have one.
struct Panel {
    std::string title;
    bool active = false;       // a transmission is in progress
    bool encrypted = false;
    double lastHeard = -1;     // seconds of receive time
    std::vector<Field> fields;
    void set(const std::string& k, const std::string& v) {
        for (auto& f : fields) if (f.key == k) { f.value = v; return; }
        fields.push_back({k, v});
    }
    std::string get(const std::string& k) const {
        for (auto& f : fields) if (f.key == k) return f.value;
        return "";
    }
    void clear() { fields.clear(); encrypted = false; }
};

// One line of the call log.
struct CallRow {
    uint64_t id = 0;
    double start = 0, last = 0;
    std::string clock;                     // wall clock at the start
    double freqMHz = 0;
    std::string mode, code, slot, to, from, info;
    bool live = true;
};

struct Sink {
    virtual ~Sink() = default;
    virtual void audio(int channel, const float* pcm8k, int n) = 0;  // -1..1, 8 kHz. channel 0/1 = slot 1/2
    virtual void row(const CallRow& r) = 0;                           // new or updated line
    virtual std::string clock() = 0;
    virtual double freqMHz() = 0;
};

class Decoder {
public:
    explicit Decoder(Sink& s, std::string n) : sink(s), name(std::move(n)) {}
    virtual ~Decoder() = default;
    virtual void process(const float* hz, int n) = 0;
    virtual void reset() = 0;
    double now() const { return double(samples) / kChanRate; }

    Sink& sink;
    std::string name;
    std::vector<Panel> panels;
    std::string summary;       // mode-wide line, such as the colour code of a repeater
    double lastSync = -1e9;    // receive time of the last frame that passed its checks
    uint64_t samples = 0;

protected:
    void beginRow(CallRow& r, const std::string& mode);
    void touchRow(CallRow& r);
    void endRow(CallRow& r);
};

std::unique_ptr<Decoder> makeDmr(Sink&);
std::unique_ptr<Decoder> makeP25(Sink&);
std::unique_ptr<Decoder> makeM17(Sink&);
std::unique_ptr<Decoder> makeAprs(Sink&);
std::unique_ptr<Decoder> makePocsag(Sink&);
std::unique_ptr<Decoder> makeNxdn(Sink&, bool wide);
std::unique_ptr<Decoder> makeDpmr(Sink&);
enum class DsdMode { DStar, Ysf };
std::unique_ptr<Decoder> makeDsd(Sink&, DsdMode);

// DMR ID to callsign, from an optional dmrids.csv beside the program.
bool loadDmrIds(const std::string& path);
size_t dmrIdCount();
std::string dmrName(uint32_t id);   // "2341234 G0ABC Name" or just the number

std::string fmt(const char* f, ...);
std::string trim(const std::string& s);
std::string cleanText(const std::string& s);
