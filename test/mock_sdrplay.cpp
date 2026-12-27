// A stand-in for sdrplay_api.dll, for testing the program without a receiver. It "transmits" the 48 kHz recordings listed
// in mock.txt (lines of: frequency-in-Hz level-dB cs16|cu8|cu8inv path) and honours tuning, sample rate and gain calls.
// Built against SDRplay's own headers, so that it also proves the binary layout.
#define STATIC_LIB
#include <windows.h>
#include <sdrplay_api.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>
#define EXPORT extern "C" __declspec(dllexport)

struct Tx { double hz, amp; std::vector<std::complex<float>> iq; };
static std::vector<Tx> g_tx;
static sdrplay_api_DevParamsT g_dev; static sdrplay_api_RxChannelParamsT g_a; static sdrplay_api_DeviceParamsT g_par{&g_dev, &g_a, nullptr};
static sdrplay_api_CallbackFnsT g_cb; static void* g_ctx; static std::thread g_t; static std::atomic<bool> g_quit; static std::atomic<double> g_rf, g_fs;
static void note(const char* f, double a = 0, double b = 0) { if (FILE* o = fopen("mock.log", "a")) { fprintf(o, f, a, b); fputc('\n', o); fclose(o); } }

static void run() {
    std::mt19937 g(3); std::normal_distribution<float> nd(0, 12);
    std::vector<short> noise(1 << 18);
    for (auto& x : noise) x = short(nd(g));
    const unsigned N = 1344;
    short xi[N], xq[N];
    double t = 0, block = 0; unsigned reset = 1, num = 0;
    std::vector<std::complex<double>> osc(g_tx.size(), 1.0);
    auto t0 = std::chrono::steady_clock::now();
    while (!g_quit) {
        double fs = g_fs, rf = g_rf;
        float fi[N] = {}, fq[N] = {};
        for (size_t k = 0; k < g_tx.size(); k++) {
            auto& x = g_tx[k];
            double off = x.hz - rf;
            if (std::fabs(off) > fs * 0.48) continue;
            std::complex<float> o(osc[k]), st(std::polar(1.0, 2 * M_PI * off / fs));
            for (unsigned i = 0; i < N; i++) {
                double p = std::fmod((t + i / fs) * 48000, double(x.iq.size() - 1));
                size_t j = size_t(p); float a = float(p - double(j));
                std::complex<float> v = (x.iq[j] * (1 - a) + x.iq[j + 1] * a) * float(x.amp);
                fi[i] += v.real() * o.real() - v.imag() * o.imag(); fq[i] += v.real() * o.imag() + v.imag() * o.real();
                o = {o.real() * st.real() - o.imag() * st.imag(), o.real() * st.imag() + o.imag() * st.real()};
            }
            osc[k] = std::complex<double>(o) / double(std::abs(o));
        }
        size_t r = g() % (noise.size() - 2 * N);
        for (unsigned i = 0; i < N; i++) { xi[i] = short(fi[i] + float(noise[r + i]) + 20); xq[i] = short(fq[i] + float(noise[r + N + i])); }
        sdrplay_api_StreamCbParamsT p{num, 0, 0, 0, N};
        g_cb.StreamACbFn(xi, xq, &p, N, reset, g_ctx);
        reset = 0; num += N; t += N / fs; block += N / fs;
        std::this_thread::sleep_until(t0 + std::chrono::duration<double>(block));
    }
}
EXPORT sdrplay_api_ErrT sdrplay_api_Open() {
    remove("mock.log");
    g_tx.clear();
    if (FILE* f = fopen("mock.txt", "r")) {
        double hz, db; char kind[16], path[900];
        while (fscanf(f, "%lf %lf %15s %899s", &hz, &db, kind, path) == 4) {
            Tx x{hz, 32768 * std::pow(10, db / 20), {}};
            FILE* d = fopen(path, "rb");
            if (!d) { note("missing recording at %.0f", hz); continue; }
            if (kind[1] == 's') { short s[2]; while (fread(s, 4, 1, d)) x.iq.push_back({s[0] / 32768.f, s[1] / 32768.f}); }
            else { unsigned char c[2]; bool inv = strlen(kind) > 3; while (fread(c, 2, 1, d)) x.iq.push_back({(c[inv] - 127.5f) / 128, (c[!inv] - 127.5f) / 128}); }
            fclose(d);
            g_tx.push_back(std::move(x));
        }
        fclose(f);
    }
    return sdrplay_api_Success;
}
EXPORT sdrplay_api_ErrT sdrplay_api_Close() { note("closed"); return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_ApiVersion(float* v) { *v = 3.15f; return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_LockDeviceApi() { return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_UnlockDeviceApi() { return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_GetDevices(sdrplay_api_DeviceT* d, unsigned* n, unsigned) { *n = getenv("MOCK_NONE") ? 0 : 1; strcpy(d[0].SerNo, "MOCK"); d[0].hwVer = SDRPLAY_RSP1A_ID; d[0].tuner = sdrplay_api_Tuner_A; d[0].valid = 1; return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_SelectDevice(sdrplay_api_DeviceT* d) {
    d->dev = &g_dev;
    g_dev = {}; g_a = {};
    g_dev.fsFreq.fsHz = 2e6; g_a.tunerParams.gain.gRdB = 50; g_a.tunerParams.gain.minGr = sdrplay_api_NORMAL_MIN_GR; g_a.tunerParams.loMode = sdrplay_api_LO_Auto; g_a.tunerParams.dcOffsetTuner = {3, 0, 1, 2048};
    return sdrplay_api_Success;
}
EXPORT sdrplay_api_ErrT sdrplay_api_ReleaseDevice(sdrplay_api_DeviceT*) { note("released"); return sdrplay_api_Success; }
EXPORT const char* sdrplay_api_GetErrorString(sdrplay_api_ErrT) { return "mock error"; }
EXPORT sdrplay_api_ErrorInfoT* sdrplay_api_GetLastError(sdrplay_api_DeviceT*) { static sdrplay_api_ErrorInfoT e; return &e; }
EXPORT sdrplay_api_ErrT sdrplay_api_GetDeviceParams(HANDLE, sdrplay_api_DeviceParamsT** p) { *p = &g_par; return sdrplay_api_Success; }
static sdrplay_api_ErrT check() {
    auto& t = g_a.tunerParams;
    note("rf %.0f fs %.0f", t.rfFreq.rfHz, g_dev.fsFreq.fsHz); note("bw %.0f gRdB %.0f", t.bwType, t.gain.gRdB); note("lna %.0f agc %.0f", t.gain.LNAstate, g_a.ctrlParams.agc.enable);
    note("setpoint %.0f notch %.0f", g_a.ctrlParams.agc.setPoint_dBfs, g_dev.rsp1aParams.rfNotchEnable * 10 + g_dev.rsp1aParams.rfDabNotchEnable);
    if (t.gain.gRdB < 20 || t.gain.gRdB > 59 || t.gain.LNAstate > 9 || t.rfFreq.rfHz < 1e3 || t.rfFreq.rfHz > 2e9 || g_dev.fsFreq.fsHz < 2e6 || g_dev.fsFreq.fsHz > 10.66e6) return sdrplay_api_OutOfRange;
    g_rf = t.rfFreq.rfHz; g_fs = g_dev.fsFreq.fsHz;
    return sdrplay_api_Success;
}
EXPORT sdrplay_api_ErrT sdrplay_api_Init(HANDLE, sdrplay_api_CallbackFnsT* c, void* x) {
    note("init"); g_cb = *c; g_ctx = x;
    auto e = check();
    if (e) return e;
    g_quit = false; g_t = std::thread(run);
    sdrplay_api_EventParamsT p{}; p.gainParams.gRdB = 37;
    g_cb.EventCbFn(sdrplay_api_GainChange, sdrplay_api_Tuner_A, &p, g_ctx);
    p.powerOverloadParams.powerOverloadChangeType = sdrplay_api_Overload_Corrected;
    g_cb.EventCbFn(sdrplay_api_PowerOverloadChange, sdrplay_api_Tuner_A, &p, g_ctx);
    return e;
}
EXPORT sdrplay_api_ErrT sdrplay_api_Uninit(HANDLE) { note("uninit"); g_quit = true; if (g_t.joinable()) g_t.join(); return sdrplay_api_Success; }
EXPORT sdrplay_api_ErrT sdrplay_api_Update(HANDLE, sdrplay_api_TunerSelectT t, sdrplay_api_ReasonForUpdateT r, sdrplay_api_ReasonForUpdateExtension1T) { note("update %.0f tuner %.0f", double(unsigned(r)), t); return check(); }
