// Runs the receiver, the spectrum, the scanner and the decoders on their own threads.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "audio.h"
#include "dsp.h"
#include "source.h"
#include <deque>
#include <functional>
#include <map>

enum ModeId { kAuto, kDmr, kDstar, kYsf, kNxdn48, kNxdn96, kDpmr, kP25, kM17, kAprs, kPocsag, kFm, kModeCount };
struct ModeInfo { const char *id, *label, *shows; };
extern const ModeInfo kModes[kModeCount];
int modeFromId(const std::string& id);      // -1 when unknown

struct Settings {
    RadioSettings radio;
    double tuned = 144.8e6;
    int mode = kAuto;
    int slot = 0;                           // DMR audio: 0 both, 1, 2
    float volume = 0.8f; bool mute = false;
    float squelch = 8;                      // dB above the noise
    bool scan = false; double scanLow = 0, scanHigh = 0;
    bool saveLog = true;
};

struct ModeView { int mode; std::string name, summary; std::vector<Panel> panels; double sinceSync; double now; };

struct Snapshot {
    bool running = false, starting = false, file = false, overload = false, recording = false, scanHolding = false;
    std::string source, error, notice;
    double center = 0, rate = 0, usable = 0, tuned = 0;
    float snr = 0, freqError = 0; bool signal = false;
    uint64_t dropped = 0; int gainReduction = 0;
    int heard = -1;                          // mode being received now
    double unknownFor = 0;                   // seconds of signal that no decoder recognises
    std::vector<ModeView> modes;             // the chosen mode, or all of them in Auto
    std::vector<CallRow> log;                // newest last
    uint64_t logVersion = 0;
};

class Engine {
public:
    static constexpr int kFft = 16384, kRows = 400;
    explicit Engine(const std::string& dataDir);
    ~Engine();
    void set(const Settings& s);             // cheap: call on every change
    void startRadio();
    void startFile(const std::string& path);
    void stop();
    bool toggleRecording(std::string& message);
    void clearLog();
    Snapshot view();
    // Newest spectrum rows, in dBFS per bin, lowest frequency first. Returns the total number of rows so far.
    uint64_t spectrum(uint64_t have, std::vector<std::vector<float>>& rows, double& center, double& rate, float& floor);
    double tuned();                          // may move while scanning
    static double pickCenter(double tuned, const RadioSettings& r);
    AudioOut audio;

private:
    struct Route;
    std::string dir_;
    std::mutex m_;                           // guards the members in this block
    Settings want_;
    Snapshot snap_;
    std::string file_, recMsg_;
    int cmd_ = 0;                            // 1 radio, 2 file, 3 stop
    bool recWant_ = false, clear_ = false;
    std::deque<std::vector<float>> spec_; uint64_t specCount_ = 0; float floor_ = -120;

    std::atomic<bool> quit_{false}, live_{false};
    std::atomic<double> center_{0}, rate_{0}, usable_{0};
    std::atomic<int> epoch_{0};              // changes when the samples before and after do not belong together
    SampleRing ring_;
    Radio radio_; FilePlayer player_;
    std::thread ctl_, dsp_;

    // Owned by the signal processing thread
    std::vector<std::unique_ptr<Route>> routes_;
    int voiceOwner_ = -1; double voiceAt_ = -1e9, time_ = 0;
    int slot_ = 0; float gain_ = 1; double tunedNow_ = 0;
    std::deque<CallRow> log_; uint64_t logV_ = 0; bool saveLog_ = true;
    std::map<double, double> skip_;          // frequency to time until which the scanner passes it by
    void control();
    void process();
    void logRow(const CallRow& r);
    void saveRow(const CallRow& r);
    double nextChannel(const std::vector<float>& db, float floor, const Settings& s);
};
std::string clockText(const char* f);
