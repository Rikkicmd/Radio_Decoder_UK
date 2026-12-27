// SPDX-License-Identifier: GPL-3.0-or-later
#include "source.h"
#include "core.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
static std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(size_t(std::max(n, 1)), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    w.resize(wcslen(w.c_str()));
    return w;
}
FILE* openFile(const std::string& p, const char* mode) { return _wfopen(wide(p).c_str(), wide(mode).c_str()); }
#else
FILE* openFile(const std::string& p, const char* mode) { return fopen(p.c_str(), mode); }
#endif

void SampleRing::resize(size_t pairs) { std::lock_guard<std::mutex> l(m_); b_.assign(pairs * 2, 0); cap_ = pairs; r_ = n_ = 0; dropped_ = 0; }
void SampleRing::clear() { std::lock_guard<std::mutex> l(m_); r_ = n_ = 0; }
void SampleRing::write(const short* i, const short* q, size_t n) {
    {
        std::lock_guard<std::mutex> l(m_);
        if (!cap_) return;
        size_t k = std::min(n, cap_ - n_);
        dropped_ += n - k;
        size_t w = (r_ + n_) % cap_;
        for (size_t j = 0; j < k; j++) { b_[2 * w] = i[j]; b_[2 * w + 1] = q[j]; if (++w == cap_) w = 0; }
        n_ += k;
    }
    cv_.notify_one();
}
size_t SampleRing::read(short* iq, size_t max, int ms) {
    std::unique_lock<std::mutex> l(m_);
    cv_.wait_for(l, std::chrono::milliseconds(ms), [&] { return n_ >= max; });
    size_t k = std::min(n_, max), a = cap_ ? std::min(k, cap_ - r_) : 0;
    if (!k) return 0;
    std::copy(&b_[2 * r_], &b_[2 * r_] + 2 * a, iq);
    std::copy(&b_[0], &b_[0] + 2 * (k - a), iq + 2 * a);
    r_ = (r_ + k) % cap_;
    n_ -= k;
    return k;
}

// ---- SDRplay ----
struct Radio::Api {
    int (*Open)(); int (*Close)(); int (*ApiVersion)(float*); int (*Lock)(); int (*Unlock)();
    int (*GetDevices)(sdrplay::Device*, unsigned int*, unsigned int); int (*Select)(sdrplay::Device*); int (*Release)(sdrplay::Device*);
    const char* (*ErrorString)(int); sdrplay::ErrorInfo* (*LastError)(sdrplay::Device*);
    int (*GetParams)(void*, sdrplay::DeviceParams**); int (*Init)(void*, sdrplay::Callbacks*, void*); int (*Uninit)(void*);
    int (*Update)(void*, int, uint32_t, uint32_t);
};
static const char* kGetApi = "Install the SDRplay API 3.x for Windows from www.sdrplay.com/api and then press Start again.";

#ifdef _WIN32
static HMODULE loadApi() {
    std::vector<std::wstring> dirs;
    for (const wchar_t* key : {L"SOFTWARE\\SDRplay\\Service\\API", L"SOFTWARE\\WOW6432Node\\SDRplay\\Service\\API"}) {
        wchar_t b[512]; DWORD n = sizeof b - 2;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Install_Dir", RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS) dirs.push_back(b);
    }
    for (const wchar_t* var : {L"ProgramW6432", L"ProgramFiles"}) {
        wchar_t b[512];
        DWORD n = GetEnvironmentVariableW(var, b, 500);
        if (n && n < 500) dirs.push_back(std::wstring(b) + L"\\SDRplay\\API");
    }
    for (auto& d : dirs)
        if (HMODULE h = LoadLibraryExW((d + L"\\x64\\sdrplay_api.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) return h;
    return LoadLibraryExW(L"sdrplay_api.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
}
#endif

std::string Radio::errorText(int e, const char* what) {
    std::string s = what;
    s += ": ";
    s += api_ && api_->ErrorString ? api_->ErrorString(e) : fmt("error %d", e);
    if (api_ && api_->LastError && dev_.dev) if (auto* i = api_->LastError(&dev_)) if (i->message[0]) s += " (" + std::string(i->message, strnlen(i->message, 300)) + ")";
    return s;
}

bool Radio::start(const RadioSettings& s, SampleRing& ring, std::string& error) {
    stop();
#ifdef _WIN32
    HMODULE h = loadApi();
    if (!h) { error = std::string("The SDRplay driver was not found on this PC. ") + kGetApi; return false; }
    dll_ = h;
    api_ = new Api();
    bool ok = true;
    auto get = [&](auto& f, const char* n, bool need = true) {
        f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(h, n)));
        if (!f && need) ok = false;
    };
    get(api_->Open, "sdrplay_api_Open"); get(api_->Close, "sdrplay_api_Close"); get(api_->ApiVersion, "sdrplay_api_ApiVersion");
    get(api_->Lock, "sdrplay_api_LockDeviceApi"); get(api_->Unlock, "sdrplay_api_UnlockDeviceApi");
    get(api_->GetDevices, "sdrplay_api_GetDevices"); get(api_->Select, "sdrplay_api_SelectDevice"); get(api_->Release, "sdrplay_api_ReleaseDevice");
    get(api_->ErrorString, "sdrplay_api_GetErrorString", false); get(api_->LastError, "sdrplay_api_GetLastError", false);
    get(api_->GetParams, "sdrplay_api_GetDeviceParams"); get(api_->Init, "sdrplay_api_Init"); get(api_->Uninit, "sdrplay_api_Uninit"); get(api_->Update, "sdrplay_api_Update");
    auto fail = [&](const std::string& e) { error = e; stop(); return false; };
    if (!ok) return fail(std::string("The installed SDRplay driver is not a version 3 API. ") + kGetApi);
    int e = api_->Open();
    if (e) return fail(errorText(e, "The SDRplay service did not answer") + ". Restart the \"SDRplay API Service\" in Windows Services, or restart the PC.");
    open_ = true;
    float ver = 0;
    api_->ApiVersion(&ver);
    if (ver < 3.069f || ver >= 4) return fail(fmt("SDRplay API version %.2f is installed, but 3.07 or later is needed. ", double(ver)) + kGetApi);
    api_->Lock();
    sdrplay::Device devs[16] = {};
    unsigned n = 0;
    e = api_->GetDevices(devs, &n, 16);
    int pick = -1;
    for (unsigned i = 0; i < n && i < 16; i++) {                      // RSP1A first, otherwise any single-tuner RSP
        if (devs[i].hwVer == 255) { pick = int(i); break; }
        if (pick < 0 && devs[i].hwVer != 3) pick = int(i);
    }
    if (e || pick < 0) {
        api_->Unlock();
        return fail(e ? errorText(e, "Could not list the receivers") : "No RSP1A was found. Check its USB cable, and close any other SDR program that is using it.");
    }
    dev_ = devs[pick];
    e = api_->Select(&dev_);
    if (e) { std::string t = errorText(e, "Could not open the RSP1A. Another program may be using it"); dev_ = {}; api_->Unlock(); return fail(t); }
    api_->Unlock();
    e = api_->GetParams(dev_.dev, &par_);
    if (e || !par_ || !par_->a) return fail(errorText(e, "Could not read the receiver settings"));
    if (par_->dev) {
        par_->dev->ppm = s.ppm;
        par_->dev->fsFreq.fsHz = s.rate;
        if (dev_.hwVer == 255 || dev_.hwVer == 6) { par_->dev->rsp1a.rfNotchEnable = s.fmNotch; par_->dev->rsp1a.rfDabNotchEnable = s.dabNotch; }
    }
    auto& t = par_->a->tuner;
    t.bwType = s.bandwidthKHz();
    t.ifType = 0;
    t.rfFreq.rfHz = s.center;
    t.gain.gRdB = s.gRdB;
    t.gain.LNAstate = (unsigned char)s.lna;
    par_->a->ctrl.agc.enable = s.agc ? 2 : 0;
    par_->a->ctrl.agc.setPoint_dBfs = -30;
    ring_ = &ring;
    lost_ = overload_ = ack_ = false;
    gr_ = s.gRdB;
    cur_ = s;
    sdrplay::Callbacks cb{onStream, onStream, onEvent};
    e = api_->Init(dev_.dev, &cb, this);
    if (e) return fail(errorText(e, "Could not start the receiver"));
    running_ = true;
    const char* model = dev_.hwVer == 255 ? "RSP1A" : dev_.hwVer == 6 ? "RSP1B" : dev_.hwVer == 1 ? "RSP1" : "RSP";
    desc_ = fmt("%s, SDRplay API %.2f", model, double(ver));
    return true;
#else
    (void)s; (void)ring; (void)kGetApi;
    error = "The receiver is only supported on Windows.";
    return false;
#endif
}

void Radio::stop() {
#ifdef _WIN32
    if (api_) {
        if (running_) api_->Uninit(dev_.dev);
        if (dev_.dev) { api_->Lock(); api_->Release(&dev_); api_->Unlock(); }
        if (open_) api_->Close();
        delete api_;
    }
    if (dll_) FreeLibrary(HMODULE(dll_));
#endif
    api_ = nullptr; dll_ = nullptr; open_ = running_ = false; dev_ = {}; par_ = nullptr; desc_.clear();
}

bool Radio::apply(const RadioSettings& s, std::string& error) {
    if (!running_) return true;
    uint32_t why = 0;
    auto& t = par_->a->tuner;
    bool own = dev_.hwVer == 255 || dev_.hwVer == 6;
    if (s.center != cur_.center) { t.rfFreq.rfHz = s.center; why |= sdrplay::UpdFreq; }
    if (s.agc != cur_.agc) { par_->a->ctrl.agc.enable = s.agc ? 2 : 0; why |= sdrplay::UpdAgc; }
    if (s.lna != cur_.lna || (!s.agc && (s.gRdB != cur_.gRdB || cur_.agc))) {
        t.gain.LNAstate = (unsigned char)s.lna;
        if (!s.agc) t.gain.gRdB = s.gRdB;
        why |= sdrplay::UpdGain;
    }
    if (par_->dev) {
        if (s.ppm != cur_.ppm) { par_->dev->ppm = s.ppm; why |= sdrplay::UpdPpm; }
        if (own && s.fmNotch != cur_.fmNotch) { par_->dev->rsp1a.rfNotchEnable = s.fmNotch; why |= sdrplay::UpdRfNotch; }
        if (own && s.dabNotch != cur_.dabNotch) { par_->dev->rsp1a.rfDabNotchEnable = s.dabNotch; why |= sdrplay::UpdDabNotch; }
    }
    cur_ = s;
    if (!s.agc) gr_ = s.gRdB;
    bool ok = true;
    for (uint32_t bit = 1; bit && why; bit <<= 1) {             // one reason at a time gives clear errors
        if (!(why & bit)) continue;
        why &= ~bit;
        int e = api_->Update(dev_.dev, dev_.tuner, bit, 0);
        for (int i = 0; i < 20 && (e == 4 || e == 5); i++) {      // the previous gain or frequency change is still in progress
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            e = api_->Update(dev_.dev, dev_.tuner, bit, 0);
        }
        if (e) { error = errorText(e, "The receiver refused a setting"); ok = false; }
    }
    return ok;
}
void Radio::poll() { if (running_ && ack_.exchange(false)) api_->Update(dev_.dev, dev_.tuner, sdrplay::UpdOverloadAck, 0); }

void Radio::onStream(short* i, short* q, sdrplay::StreamParams*, unsigned n, unsigned reset, void* c) {
    auto* r = static_cast<Radio*>(c);
    if (reset) r->ring_->clear();
    r->ring_->write(i, q, n);
}
void Radio::onEvent(int ev, int, sdrplay::EventParams* p, void* c) {
    auto* r = static_cast<Radio*>(c);
    if (ev == sdrplay::EvGain && p) r->gr_ = int(p->gain.gRdB);
    else if (ev == sdrplay::EvOverload && p) { r->overload_ = p->overload == 0; r->ack_ = true; }
    else if (ev == sdrplay::EvRemoved || ev == sdrplay::EvFailure) r->lost_ = true;
}

// ---- Recordings ----
bool FilePlayer::start(const std::string& path, SampleRing& ring, std::string& error) {
    stop();
    FILE* f = openFile(path, "rb");
    if (!f) { error = "Could not open " + path; return false; }
    uint8_t h[12];
    bool ok = fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4), fmtOk = false;
    uint32_t rate = 0, len = 0;
    long at = 0;
    while (ok && !at) {
        uint8_t c[8], b[16];
        if (fread(c, 1, 8, f) != 8) break;
        len = uint32_t(c[4] | c[5] << 8 | c[6] << 16) | uint32_t(c[7]) << 24;
        if (!memcmp(c, "fmt ", 4) && len >= 16 && fread(b, 1, 16, f) == 16) {
            rate = uint32_t(b[4] | b[5] << 8 | b[6] << 16) | uint32_t(b[7]) << 24;
            fmtOk = b[2] == 2 && b[14] == 16 && (b[0] == 1 || b[0] == 0xFE);
            fseek(f, long(len - 16 + (len & 1)), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) at = ftell(f);
        else if (fseek(f, long(len + (len & 1)), SEEK_CUR)) break;
    }
    if (!at || !fmtOk || rate < 48000 || rate > 10000000) {
        fclose(f);
        error = "This is not a usable I/Q recording. It must be a 16-bit stereo WAV file at 48 kHz or more.";
        return false;
    }
    rate_ = rate;
    quit_ = false;
    ring.resize(size_t(rate));
    t_ = std::thread([this, f, at, len, rate, &ring] {
        const size_t block = rate / 50;
        std::vector<short> b(block * 2), i(block), q(block);
        size_t left = len / 4;
        auto next = std::chrono::steady_clock::now();
        while (!quit_) {
            size_t n = fread(b.data(), 4, std::min(block, left), f);
            left -= n;
            if (!n) {                                              // a second of silence, then again
                fseek(f, at, SEEK_SET); left = len / 4;
                std::fill(i.begin(), i.end(), short(0)); std::fill(q.begin(), q.end(), short(0));
                for (int k = 0; k < 50 && !quit_; k++) { ring.write(i.data(), q.data(), block); next += std::chrono::milliseconds(20); std::this_thread::sleep_until(next); }
                continue;
            }
            for (size_t k = 0; k < n; k++) { i[k] = b[2 * k]; q[k] = b[2 * k + 1]; }
            ring.write(i.data(), q.data(), n);
            next += std::chrono::milliseconds(20);
            std::this_thread::sleep_until(next);
        }
        fclose(f);
    });
    return true;
}
void FilePlayer::stop() { quit_ = true; if (t_.joinable()) t_.join(); }

bool WavWriter::open(const std::string& path, int rate, int ch) {
    close();
    f_ = openFile(path, "wb");
    if (!f_) return false;
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, uint8_t(ch), 0};
    auto put = [&](int at, uint32_t v) { for (int i = 0; i < 4; i++) h[at + i] = uint8_t(v >> (8 * i)); };
    put(24, uint32_t(rate)); put(28, uint32_t(rate * ch * 2)); h[32] = uint8_t(ch * 2); h[34] = 16;
    memcpy(h + 36, "data", 4);
    fwrite(h, 1, 44, f_);
    bytes_ = 0;
    return true;
}
void WavWriter::write(const short* s, size_t n) { if (f_ && bytes_ < 4000000000u) { fwrite(s, 2, n, f_); bytes_ += uint32_t(n * 2); } }
void WavWriter::close() {
    if (!f_) return;
    for (auto [at, v] : {std::pair<long, uint32_t>{4, bytes_ + 36}, {40, bytes_}}) { fseek(f_, at, SEEK_SET); uint8_t b[4]; for (int i = 0; i < 4; i++) b[i] = uint8_t(v >> (8 * i)); fwrite(b, 1, 4, f_); }
    fclose(f_);
    f_ = nullptr;
}
