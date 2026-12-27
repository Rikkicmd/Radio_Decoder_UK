// Where the I/Q samples come from: an SDRplay receiver or a recording.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sdrplay_abi.h"
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Interleaved 16-bit I/Q between the receiver's thread and the signal processing thread.
class SampleRing {
public:
    void resize(size_t pairs);
    void write(const short* i, const short* q, size_t n);   // drops what does not fit
    size_t read(short* iq, size_t maxPairs, int timeoutMs);
    void clear();
    uint64_t dropped() const { return dropped_; }
private:
    std::mutex m_; std::condition_variable cv_;
    std::vector<short> b_;
    size_t cap_ = 0, r_ = 0, n_ = 0;
    std::atomic<uint64_t> dropped_{0};
};

struct RadioSettings {
    double rate = 6e6, center = 146.3e6, ppm = 0;
    bool agc = true, fmNotch = true, dabNotch = true;
    int gRdB = 40, lna = 2;
    int bandwidthKHz() const { return rate < 3e6 ? 1536 : rate < 7e6 ? 5000 : 7000; }
};

class Radio {
public:
    ~Radio() { stop(); }
    bool start(const RadioSettings& s, SampleRing& ring, std::string& error);
    void stop();
    bool apply(const RadioSettings& s, std::string& error);   // changes made while running; the sample rate needs a restart
    void poll();                                              // answers overload messages
    bool lost() const { return lost_; }
    bool overload() const { return overload_; }
    int gainReduction() const { return gr_; }
    std::string description() const { return desc_; }
private:
    struct Api;
    Api* api_ = nullptr;
    void* dll_ = nullptr;
    bool open_ = false, running_ = false;
    sdrplay::Device dev_{};
    sdrplay::DeviceParams* par_ = nullptr;
    RadioSettings cur_;
    SampleRing* ring_ = nullptr;
    std::string desc_;
    std::atomic<bool> lost_{false}, overload_{false}, ack_{false};
    std::atomic<int> gr_{0};
    std::string errorText(int e, const char* what);
    static void onStream(short*, short*, sdrplay::StreamParams*, unsigned, unsigned, void*);
    static void onEvent(int, int, sdrplay::EventParams*, void*);
};

// Plays a stereo 16-bit WAV recording at its own speed, over and over.
class FilePlayer {
public:
    ~FilePlayer() { stop(); }
    bool start(const std::string& path, SampleRing& ring, std::string& error);
    void stop();
    double rate() const { return rate_; }
private:
    std::thread t_; std::atomic<bool> quit_{false};
    double rate_ = 0;
};

class WavWriter {
public:
    ~WavWriter() { close(); }
    bool open(const std::string& path, int rate, int channels);
    void write(const short* s, size_t n);
    void close();
    bool isOpen() const { return f_ != nullptr; }
private:
    FILE* f_ = nullptr; uint32_t bytes_ = 0;
};
FILE* openFile(const std::string& utf8Path, const char* mode);
