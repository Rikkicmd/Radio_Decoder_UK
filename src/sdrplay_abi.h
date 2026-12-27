// The parts of the SDRplay API 3.x binary interface this program uses, so the build does not need SDRplay's own
// headers. Only the members in front of the ones used are laid out; test/abi_check.cpp compares this with the originals.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace sdrplay {
struct Device { char serial[64]; unsigned char hwVer; int tuner; int duoMode; unsigned char valid; double duoRate; void* dev; };
struct DevParams {
    double ppm;
    struct { double fsHz; unsigned char syncUpdate, reCal; } fsFreq;
    struct { unsigned int sampleNum, period; } syncUpdate;
    struct { unsigned char gain, rf, fs; } resetFlags;
    int mode;
    unsigned int samplesPerPkt;
    struct { unsigned char rfNotchEnable, rfDabNotchEnable; } rsp1a;
};
struct ChannelParams {
    struct {
        int bwType, ifType, loMode;
        struct { int gRdB; unsigned char LNAstate, syncUpdate; int minGr; float curr, max, min; } gain;
        struct { double rfHz; unsigned char syncUpdate; } rfFreq;
        struct { unsigned char dcCal, speedUp; int trackTime, refreshRateTime; } dcOffset;
    } tuner;
    struct {
        struct { unsigned char dc, iq; } dcOffset;
        struct { unsigned char enable, factor, wideBand; } decimation;
        struct { int enable, setPoint_dBfs; unsigned short attack_ms, decay_ms, decay_delay_ms, decay_threshold_dB; int syncUpdate; } agc;
        int adsbMode;
    } ctrl;
};
struct DeviceParams { DevParams* dev; ChannelParams *a, *b; };
struct StreamParams { unsigned int firstSampleNum; int grChanged, rfChanged, fsChanged; unsigned int numSamples; };
union EventParams { struct { unsigned int gRdB, lnaGRdB; double currGain; } gain; int overload; };
struct ErrorInfo { char file[256], function[256]; int line; char message[1024]; };
using StreamCb = void (*)(short* i, short* q, StreamParams*, unsigned int n, unsigned int reset, void* ctx);
using EventCb = void (*)(int event, int tuner, EventParams*, void* ctx);
struct Callbacks { StreamCb a, b; EventCb event; };

enum { EvGain = 0, EvOverload = 1, EvRemoved = 2, EvFailure = 4 };
enum : uint32_t { UpdFs = 1, UpdPpm = 2, UpdRfNotch = 0x20, UpdDabNotch = 0x40, UpdGain = 0x8000, UpdFreq = 0x20000, UpdBw = 0x40000, UpdAgc = 0x01000000, UpdOverloadAck = 0x04000000 };
}  // namespace sdrplay
