// Matched filtering and sync-correlation receiver for 4800 baud (and slower) 4-level FSK.
// Every burst is sliced with the level and frequency offset measured on its own sync word.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

struct SyncPattern { int id; std::vector<float> sym; };

struct SyncHit {
    int id = 0;
    double t = 0;        // sample time of the last sync symbol
    float gain = 1, off = 0, corr = 0;
};

class Fsk4Receiver {
public:
    enum Filter { RRC, Boxcar };
    Fsk4Receiver(double baud, double alpha, Filter f, float nominalHz, float threshold);

    void addPattern(int id, uint64_t bits, int nDibits);
    // Calls onHit for each sync found while adding the samples.
    void push(float hz, const std::function<void(const SyncHit&)>& onHit);
    void reset();

    double sps() const { return sps_; }
    int64_t count() const { return n_; }
    float sample(double t) const;
    // Best correlation with a pattern within +-range samples of the expected time.
    SyncHit probe(int id, double t, double range) const;
    // Symbols in units where the four levels are -3 -1 +1 +3. t = time of the first one.
    void symbols(double t, int n, const SyncHit& h, float* out) const;
    // Re-measures level and offset over n decided symbols.
    void refine(double t, int n, SyncHit& h) const;

private:
    static constexpr int kBuf = 1 << 17;
    float corrAt(const SyncPattern& p, double t, float& gain, float& off) const;
    double sps_;
    float nominal_, threshold_;
    std::vector<float> taps_, in_, out_;
    std::vector<SyncPattern> pats_;
    int64_t n_ = 0;
    SyncHit best_;
    int sinceBest_ = -1, holdOff_ = 0;
};

inline int sliceDibit(float v) { return v > 0 ? (v > 2 ? 1 : 0) : (v < -2 ? 3 : 2); }
void dibitsToBits(const float* sym, int n, uint8_t* bits);
