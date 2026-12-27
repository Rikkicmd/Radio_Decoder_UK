// RSP Digital Decoder: the Windows user interface.
// SPDX-License-Identifier: GPL-3.0-or-later
#define NOMINMAX
#include <windows.h>
#include "engine.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <algorithm>
#include <cmath>
#include <commdlg.h>
#include <d3d11.h>
#include <iostream>
#include <shellapi.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_dev; static ID3D11DeviceContext* g_ctx; static IDXGISwapChain* g_swap; static ID3D11RenderTargetView* g_rtv;
static UINT g_w, g_h; static float g_dpi = 1;
static std::string g_dir;
static ImFont *g_font;

static std::string utf8(const wchar_t* w) { int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr); std::string s(size_t(std::max(n, 1)), 0); WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr); s.resize(strlen(s.c_str())); return s; }
static std::wstring wide(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0); std::wstring w(size_t(std::max(n, 1)), 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n); w.resize(wcslen(w.c_str())); return w; }
static void openExternal(const std::string& what) { ShellExecuteW(nullptr, L"open", wide(what).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

static LRESULT WINAPI wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return true;
    switch (m) {
        case WM_SIZE: if (w != SIZE_MINIMIZED) { g_w = LOWORD(l); g_h = HIWORD(l); } return 0;
        case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {LONG(960 * g_dpi), LONG(620 * g_dpi)}; return 0;
        case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break;
        case WM_DPICHANGED: { auto* r = reinterpret_cast<RECT*>(l); g_dpi = HIWORD(w) / 96.f; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void makeTarget() { ID3D11Texture2D* b = nullptr; if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&b)))) { g_dev->CreateRenderTargetView(b, nullptr, &g_rtv); b->Release(); } }
static bool makeDevice(HWND h) {
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = h; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    for (auto t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, 0, lv, 2, D3D11_SDK_VERSION, &d, &g_swap, &g_dev, &got, &g_ctx))) { makeTarget(); return true; }
    return false;
}

// ---- Settings and channel list ----
struct Channel { std::string name; double mhz; int mode; };
struct Ui {
    Settings s;
    int step = 1, device = 0, logHeight = 210;
    float dbMin = -120, dbMax = -50; bool autoLevel = true;
    std::vector<Channel> channels;
};
static const double kSteps[] = {6250, 12500, 25000, 1000, 100};
static const char* kStepNames[] = {"6.25 kHz", "12.5 kHz", "25 kHz", "1 kHz", "100 Hz"};
struct Band { const char* name; double lo, hi, start; };
static const Band kBands[] = {{"2 m", 144e6, 146e6, 144.8e6}, {"70 cm", 430e6, 440e6, 438.6125e6}};
static const Band* bandOf(double f) { for (auto& b : kBands) if (f >= b.lo - 1 && f <= b.hi + 1) return &b; return nullptr; }
static const double kRates[] = {2.4e6, 6e6, 8.064e6};

static std::vector<std::string> readLines(const std::string& p) {
    std::vector<std::string> v;
    if (FILE* f = openFile(p, "rb")) { char b[1024]; while (fgets(b, sizeof b, f)) v.push_back(trim(b)); fclose(f); }
    return v;
}
static void loadSettings(Ui& u) {
    for (auto& l : readLines(g_dir + "settings.ini")) {
        size_t e = l.find('=');
        if (e == std::string::npos) continue;
        std::string k = l.substr(0, e), t = l.substr(e + 1);
        double v = atof(t.c_str());
        auto& r = u.s.radio;
        if (k == "frequency" && v >= 1e6 && v < 2e9) u.s.tuned = v;
        else if (k == "mode") { int m = modeFromId(t); if (m >= 0) u.s.mode = m; }
        else if (k == "rate") { for (double x : kRates) if (std::fabs(x - v) < 1) r.rate = x; }
        else if (k == "agc") r.agc = v != 0;
        else if (k == "gain_reduction") r.gRdB = std::clamp(int(v), 20, 59);
        else if (k == "lna") r.lna = std::clamp(int(v), 0, 9);
        else if (k == "fm_notch") r.fmNotch = v != 0;
        else if (k == "dab_notch") r.dabNotch = v != 0;
        else if (k == "ppm") r.ppm = std::clamp(v, -100., 100.);
        else if (k == "volume") u.s.volume = float(std::clamp(v, 0., 1.));
        else if (k == "squelch") u.s.squelch = float(std::clamp(v, 3., 40.));
        else if (k == "slot") u.s.slot = std::clamp(int(v), 0, 2);
        else if (k == "save_log") u.s.saveLog = v != 0;
        else if (k == "step") u.step = std::clamp(int(v), 0, 4);
        else if (k == "audio_device") u.device = int(v);
    }
}
static void saveSettings(const Ui& u) {
    FILE* f = openFile(g_dir + "settings.ini", "wb");
    if (!f) return;
    auto& r = u.s.radio;
    fprintf(f, "frequency=%.0f\r\nmode=%s\r\nrate=%.0f\r\nagc=%d\r\ngain_reduction=%d\r\nlna=%d\r\nfm_notch=%d\r\ndab_notch=%d\r\nppm=%.2f\r\nvolume=%.2f\r\nsquelch=%.1f\r\nslot=%d\r\nsave_log=%d\r\nstep=%d\r\naudio_device=%d\r\n",
            u.s.tuned, kModes[u.s.mode].id, r.rate, r.agc, r.gRdB, r.lna, r.fmNotch, r.dabNotch, r.ppm, double(u.s.volume), double(u.s.squelch), u.s.slot, u.s.saveLog, u.step, u.device);
    fclose(f);
}
static void loadChannels(Ui& u) {
    u.channels.clear();
    for (auto& l : readLines(g_dir + "channels.csv")) {
        size_t a = l.find(','), b = a == std::string::npos ? a : l.find(',', a + 1);
        if (a == std::string::npos || l[0] == '#') continue;
        double f = atof(l.c_str() + a + 1);
        int m = b == std::string::npos ? 0 : modeFromId(trim(l.substr(b + 1)));
        if (f > 1 && f < 2000) u.channels.push_back({trim(l.substr(0, a)), f, std::max(m, 0)});
    }
}
static void addChannel(Ui& u, const std::string& name) {
    std::string n = name;
    std::replace(n.begin(), n.end(), ',', ' ');
    if (FILE* f = openFile(g_dir + "channels.csv", "ab")) { fprintf(f, "%s,%.5f,%s\r\n", n.c_str(), u.s.tuned / 1e6, kModes[u.s.mode].id); fclose(f); }
    loadChannels(u);
}

// ---- Colours ----
static const ImVec4 kAccent(0.25f, 0.72f, 0.95f, 1), kGood(0.36f, 0.83f, 0.48f, 1), kWarn(0.98f, 0.72f, 0.25f, 1), kBad(0.96f, 0.42f, 0.38f, 1), kDim(0.60f, 0.65f, 0.72f, 1);
static void style() {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark();
    st.WindowRounding = 0; st.ChildRounding = 6; st.FrameRounding = 4; st.GrabRounding = 4; st.PopupRounding = 5; st.ScrollbarRounding = 6;
    st.WindowPadding = {10, 10}; st.FramePadding = {9, 5}; st.ItemSpacing = {8, 7}; st.CellPadding = {7, 4}; st.ChildBorderSize = 1; st.WindowBorderSize = 0;
    auto* c = st.Colors;
    c[ImGuiCol_WindowBg] = {0.055f, 0.067f, 0.086f, 1}; c[ImGuiCol_ChildBg] = {0.082f, 0.098f, 0.125f, 1}; c[ImGuiCol_Border] = {0.16f, 0.19f, 0.24f, 1};
    c[ImGuiCol_FrameBg] = {0.13f, 0.155f, 0.195f, 1}; c[ImGuiCol_FrameBgHovered] = {0.17f, 0.20f, 0.25f, 1}; c[ImGuiCol_FrameBgActive] = {0.19f, 0.24f, 0.31f, 1};
    c[ImGuiCol_Button] = {0.15f, 0.18f, 0.225f, 1}; c[ImGuiCol_ButtonHovered] = {0.20f, 0.26f, 0.33f, 1}; c[ImGuiCol_ButtonActive] = {0.18f, 0.42f, 0.56f, 1};
    c[ImGuiCol_Header] = {0.15f, 0.30f, 0.40f, 1}; c[ImGuiCol_HeaderHovered] = {0.16f, 0.25f, 0.33f, 1}; c[ImGuiCol_HeaderActive] = {0.18f, 0.40f, 0.53f, 1};
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = kAccent; c[ImGuiCol_SliderGrabActive] = {0.45f, 0.82f, 1, 1};
    c[ImGuiCol_Text] = {0.90f, 0.92f, 0.95f, 1}; c[ImGuiCol_TextDisabled] = kDim; c[ImGuiCol_PopupBg] = {0.09f, 0.11f, 0.14f, 1};
    c[ImGuiCol_TableHeaderBg] = {0.11f, 0.13f, 0.165f, 1}; c[ImGuiCol_TableRowBgAlt] = {1, 1, 1, 0.02f}; c[ImGuiCol_Tab] = {0.10f, 0.12f, 0.155f, 1}; c[ImGuiCol_TabSelected] = {0.16f, 0.33f, 0.43f, 1}; c[ImGuiCol_TabHovered] = {0.18f, 0.38f, 0.50f, 1};
    c[ImGuiCol_TextSelectedBg] = {0.18f, 0.42f, 0.56f, 1};
    st.ScaleAllSizes(g_dpi);
    st.FontScaleDpi = g_dpi;
}
static bool pick(const char* label, bool on, ImVec2 size = {0, 0}) {
    if (on) { ImGui::PushStyleColor(ImGuiCol_Button, {0.13f, 0.47f, 0.66f, 1}); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.16f, 0.52f, 0.72f, 1}); }
    bool r = ImGui::Button(label, size);
    if (on) ImGui::PopStyleColor(2);
    return r;
}
static void tip(const char* t) { if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) { ImGui::BeginTooltip(); ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24); ImGui::TextUnformatted(t); ImGui::PopTextWrapPos(); ImGui::EndTooltip(); } }

// ---- Spectrum and waterfall ----
class Scope {
public:
    void draw(Engine& e, const Snapshot& v, Ui& u, ImVec2 size) {
        std::vector<std::vector<float>> rows; double c, r; float floor;
        uint64_t n = e.spectrum(seen_, rows, c, r, floor);
        if (c != c_ || r != r_) { c_ = c; r_ = r; lines_.clear(); avg_.clear(); fit(v, u); dirty_ = true; }
        if (!v.running) { lines_.clear(); avg_.clear(); dirty_ = true; }
        seen_ = n;
        for (auto& x : rows) {
            if (avg_.empty()) avg_ = x;
            for (size_t i = 0; i < x.size(); i++) avg_[i] += (x[i] - avg_[i]) * 0.3f;
            lines_.push_back(std::move(x));
            if (lines_.size() > size_t(kH)) lines_.pop_front();
            fresh_++;
        }
        if (u.autoLevel && !avg_.empty()) {
            float lo = floor - 8, hi = std::max(floor + 45, *std::max_element(avg_.begin(), avg_.end()) + 6);
            hi = std::min(hi, floor + 75);
            if (std::fabs(lo - u.dbMin) > 25 || dirty_) { u.dbMin = lo; u.dbMax = hi; } else { u.dbMin += (lo - u.dbMin) * 0.03f; u.dbMax += (hi - u.dbMax) * 0.03f; }
        }
        const float axis = 20 * g_dpi, specH = std::max(90 * g_dpi, size.y * 0.36f), fallH = size.y - specH - axis;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("scope", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        bool hov = ImGui::IsItemHovered();
        ImDrawList* d = ImGui::GetWindowDrawList();
        ImVec2 q(p.x + size.x, p.y + size.y);
        d->PushClipRect(p, q, true);
        d->AddRectFilled(p, q, IM_COL32(10, 13, 18, 255), 5);
        if (!v.running || r <= 0) {
            const char* t = v.starting ? "Starting the receiver..." : "Press Start to receive, or open a recording under Receiver.";
            ImVec2 ts = ImGui::CalcTextSize(t);
            d->AddText({p.x + (size.x - ts.x) / 2, p.y + size.y / 2}, ImGui::GetColorU32(kDim), t);
            d->PopClipRect();
            return;
        }
        const double usable = std::min(r, v.usable > 0 ? v.usable : r);
        ImGuiIO& io = ImGui::GetIO();
        double under = lo_ + (io.MousePos.x - p.x) / size.x * (hi_ - lo_);
        if (hov && io.MouseWheel != 0) {
            double k = std::pow(0.8, double(io.MouseWheel)), w = std::clamp((hi_ - lo_) * k, std::min(30e3, r), r);
            double a = under - (under - lo_) * w / (hi_ - lo_);
            place(a, w);
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 5)) { place(lo_ - io.MouseDelta.x / size.x * (hi_ - lo_), hi_ - lo_); dragged_ = true; }
        if (ImGui::IsItemDeactivated()) {
            if (!dragged_ && hov && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) { double st = kSteps[u.step]; u.s.tuned = v.file ? std::round(under / 100) * 100 : std::round(under / st) * st; }
            dragged_ = false;
        }
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) fit(v, u);

        // Spectrum trace: highest value in each pixel column
        const int w = std::max(16, int(size.x));
        auto X = [&](double f) { return p.x + float((f - lo_) / (hi_ - lo_)) * size.x; };
        auto Y = [&](float db) { return p.y + specH * (1 - std::clamp((db - u.dbMin) / (u.dbMax - u.dbMin), 0.f, 1.f)); };
        for (int db = int(std::ceil(u.dbMin / 20)) * 20; float(db) < u.dbMax; db += 20) {
            d->AddLine({p.x, Y(float(db))}, {q.x, Y(float(db))}, IM_COL32(255, 255, 255, 16));
            if (Y(float(db)) < p.y + specH * 0.8f) d->AddText(nullptr, ImGui::GetFontSize() * 0.8f, {p.x + 4, Y(float(db)) + 1}, IM_COL32(150, 160, 175, 150), fmt("%d dB", db).c_str());
        }
        for (double edge : {c - usable / 2, c + usable / 2}) {        // the receiver's filter ends here
            if (edge <= lo_ || edge >= hi_) continue;
            bool left = edge < c;
            d->AddRectFilled({left ? p.x : X(edge), p.y}, {left ? X(edge) : q.x, p.y + specH}, IM_COL32(255, 255, 255, 8));
        }
        double tuned = e.tuned();
        double half = u.s.mode == kAprs || u.s.mode == kPocsag || u.s.mode == kFm ? 8000 : 6250;
        float x0 = X(tuned - half), x1 = std::max(X(tuned + half), x0 + 2);
        ImU32 mark = v.heard >= 0 ? ImGui::GetColorU32(kGood) : ImGui::GetColorU32(kAccent);
        d->AddRectFilled({x0, p.y}, {x1, p.y + specH}, (mark & 0x00FFFFFF) | 0x38000000);
        if (!avg_.empty()) {
            pts_.clear();
            for (int i = 0; i < w; i++) {
                int a = binOf(lo_ + (hi_ - lo_) * i / w), b = std::max(a + 1, binOf(lo_ + (hi_ - lo_) * (i + 1) / w));
                float m = -200;
                for (int k = std::max(a, 0); k < std::min(b, Engine::kFft); k++) m = std::max(m, avg_[size_t(k)]);
                pts_.push_back({p.x + float(i), Y(m)});
            }
            for (size_t i = 0; i < pts_.size(); i++) d->AddLine(pts_[i], {pts_[i].x, p.y + specH}, IM_COL32(64, 184, 242, 34));
            d->AddPolyline(pts_.data(), int(pts_.size()), IM_COL32(110, 205, 250, 255), 0, 1.3f);
        }
        d->AddLine({(x0 + x1) / 2, p.y}, {(x0 + x1) / 2, p.y + specH}, mark);
        // Frequency scale
        double span = hi_ - lo_, tick = 1e3;
        for (double t : {1e3, 2e3, 5e3, 1e4, 2.5e4, 5e4, 1e5, 2e5, 5e5, 1e6, 2e6}) { tick = t; if (size.x * t / span > 78 * g_dpi) break; }
        for (double f = std::ceil(lo_ / tick) * tick; f < hi_; f += tick) {
            float x = X(f);
            d->AddLine({x, p.y}, {x, p.y + specH}, IM_COL32(255, 255, 255, 14));
            std::string t = fmt(tick < 1e4 ? "%.3f" : tick < 1e5 ? "%.3f" : "%.1f", f / 1e6);
            ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            if (x - ts.x / 2 > p.x && x + ts.x / 2 < q.x) d->AddText(nullptr, ImGui::GetFontSize() * 0.9f, {x - ts.x * 0.45f, p.y + specH + 2}, IM_COL32(170, 180, 195, 255), t.c_str());
        }
        // Waterfall
        float fy = p.y + specH + axis;
        update(u);
        if (tex_ && !lines_.empty() && fallH > 10) {
            float shown = std::min(float(kH), fallH / g_dpi), y = fy, newest = float(head_) / kH;     // head_ is the newest line
            float first = std::min(shown, float(kH - head_));
            ImTextureRef id((ImTextureID)(intptr_t)srv_);
            d->AddImage(id, {p.x, y}, {q.x, y + first * g_dpi}, {0, newest}, {1, newest + first / kH});
            if (shown > first) d->AddImage(id, {p.x, y + first * g_dpi}, {q.x, y + shown * g_dpi}, {0, 0}, {1, (shown - first) / kH});
        }
        if (hov && !ImGui::IsMouseDragging(ImGuiMouseButton_Left, 5)) {
            d->AddLine({io.MousePos.x, p.y}, {io.MousePos.x, q.y}, IM_COL32(255, 255, 255, 60));
            std::string t = fmt("%.4f MHz", under / 1e6);
            for (auto& ch : u.channels) if (std::fabs(ch.mhz * 1e6 - under) < std::max(5e3, span / size.x * 4)) t += "  " + ch.name;
            ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            float tx = std::min(io.MousePos.x + 8, q.x - ts.x - 6);
            d->AddRectFilled({tx - 4, p.y + 4}, {tx + ts.x + 4, p.y + 8 + ts.y}, IM_COL32(10, 13, 18, 220), 3);
            d->AddText({tx, p.y + 6}, IM_COL32_WHITE, t.c_str());
        }
        d->PopClipRect();
    }
    void fit(const Snapshot& v, const Ui& u) {
        double use = v.usable > 0 && v.rate == r_ ? v.usable : r_ > 7e6 ? 7e6 : r_ > 5.5e6 ? 5e6 : r_ > 2e6 ? 1.536e6 : r_;
        double a = c_ - use / 2, b = c_ + use / 2;
        if (const Band* k = bandOf(u.s.tuned)) if (r_ > 1e6) { a = std::max(a, k->lo - 20e3); b = std::min(b, k->hi + 20e3); }
        place(a, std::max(b - a, 1e4));
    }
private:
    static constexpr int kW = 2048, kH = Engine::kRows;
    uint64_t seen_ = 0;
    double c_ = 0, r_ = 0, lo_ = 0, hi_ = 1;
    std::deque<std::vector<float>> lines_; std::vector<float> avg_; std::vector<ImVec2> pts_;
    int fresh_ = 0, head_ = 0; bool dirty_ = true, dragged_ = false;
    float mapLo_ = 0, mapHi_ = 0;
    ID3D11Texture2D* tex_ = nullptr; ID3D11ShaderResourceView* srv_ = nullptr;
    int binOf(double f) const { return int(std::floor((f - c_) / r_ * Engine::kFft + Engine::kFft / 2)); }
    void place(double lo, double w) {
        w = std::min(w, r_);
        lo = std::clamp(lo, c_ - r_ / 2, c_ + r_ / 2 - w);
        if (lo != lo_ || lo + w != hi_) { lo_ = lo; hi_ = lo + w; dirty_ = true; }
    }
    static uint32_t colour(float t) {
        static const std::vector<uint32_t> map = [] {
            const float s[7][3] = {{6, 9, 20}, {16, 33, 80}, {20, 82, 140}, {28, 150, 160}, {120, 205, 110}, {250, 215, 80}, {255, 250, 235}};
            std::vector<uint32_t> m(256);
            for (int i = 0; i < 256; i++) { float x = i / 255.f * 6; int k = std::min(int(x), 5); float a = x - k; uint32_t c = 0xFF000000; for (int j = 0; j < 3; j++) c |= uint32_t(s[k][j] + (s[k + 1][j] - s[k][j]) * a) << (8 * j); m[size_t(i)] = c; }
            return m;
        }();
        return map[size_t(std::clamp(int(t * 255), 0, 255))];
    }
    void line(const std::vector<float>& x, uint32_t* out) const {
        for (int i = 0; i < kW; i++) {
            int a = binOf(lo_ + (hi_ - lo_) * i / kW), b = std::max(a + 1, binOf(lo_ + (hi_ - lo_) * (i + 1) / kW));
            float m = -200;
            for (int k = std::max(a, 0); k < std::min(b, Engine::kFft); k++) m = std::max(m, x[size_t(k)]);
            out[i] = colour((m - mapLo_) / (mapHi_ - mapLo_));
        }
    }
    void update(const Ui& u) {
        if (!tex_) {
            D3D11_TEXTURE2D_DESC t{};
            t.Width = kW; t.Height = kH; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(g_dev->CreateTexture2D(&t, nullptr, &tex_))) return;
            g_dev->CreateShaderResourceView(tex_, nullptr, &srv_);
        }
        float lo = u.dbMin + 5, hi = u.dbMax - 5;
        if (std::fabs(lo - mapLo_) > 3 || std::fabs(hi - mapHi_) > 3) { mapLo_ = lo; mapHi_ = hi; dirty_ = true; }
        if (dirty_) {
            std::vector<uint32_t> all(size_t(kW) * kH, 0xFF140906);
            head_ = 0;
            for (size_t i = 0; i < lines_.size(); i++) line(lines_[lines_.size() - 1 - i], &all[i * kW]);
            g_ctx->UpdateSubresource(tex_, 0, nullptr, all.data(), kW * 4, 0);
        } else {
            std::vector<uint32_t> one(kW);
            for (int i = std::min(fresh_, int(lines_.size())); i > 0; i--) {
                head_ = (head_ + kH - 1) % kH;
                line(lines_[lines_.size() - size_t(i)], one.data());
                D3D11_BOX b{0, UINT(head_), 0, kW, UINT(head_ + 1), 1};
                g_ctx->UpdateSubresource(tex_, 0, &b, one.data(), kW * 4, 0);
            }
        }
        dirty_ = false; fresh_ = 0;
    }
};

// ---- Cards with the live details ----
static void card(const std::string& title, const Panel* p, double age, const std::string& hint, int index) {
    bool on = p && p->active;
    ImGui::PushID(index);
    ImGui::PushStyleColor(ImGuiCol_Border, on ? kGood : ImVec4(0.18f, 0.22f, 0.28f, 1));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, on ? ImVec4(0.075f, 0.135f, 0.115f, 1) : ImVec4(0.095f, 0.115f, 0.145f, 1));
    ImGui::BeginChild("card", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PopStyleColor(2);
    ImGui::PushFont(nullptr, 17);
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopFont();
    std::string st = on ? (p->encrypted ? "ENCRYPTED" : "RECEIVING") : p && p->lastHeard >= 0 && age >= 0 ? (age < 90 ? fmt("%.0f s ago", age) : fmt("%.0f min ago", age / 60)) : "";
    if (!st.empty()) { ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(st.c_str()).x - 14 * g_dpi); ImGui::TextColored(on ? (p->encrypted ? kWarn : kGood) : kDim, "%s", st.c_str()); }
    if (!p || p->fields.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(kDim, "%s", hint.c_str()); ImGui::PopTextWrapPos(); }
    else if (ImGui::BeginTable("f", 2)) {
        ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 148 * g_dpi);
        ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        for (auto& f : p->fields) {
            ImGui::TableNextRow(); ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kDim, "%s", f.key.c_str());
            ImGui::TableNextColumn();
            bool small = f.value.size() > 24;
            ImGui::PushFont(nullptr, small ? 15.f : 19.f);
            ImGui::PushTextWrapPos(0);
            ImGui::PushStyleColor(ImGuiCol_Text, on ? ImVec4(1, 1, 1, 1) : ImVec4(0.80f, 0.83f, 0.88f, 1));
            ImGui::TextUnformatted(f.value.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos(); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::PopID();
}

static void cards(const Snapshot& v, const Ui& u) {
    int id = 0;
    if (u.s.mode == kFm) { card("Analogue FM", nullptr, -1, v.signal ? "Signal received. Analogue FM carries no codes to show." : "Waiting for a signal above the squelch level.", 0); return; }
    if (v.modes.empty()) { card(kModes[u.s.mode].label, nullptr, -1, kModes[u.s.mode].shows, 0); return; }
    std::vector<const ModeView*> order;
    for (auto& m : v.modes) order.push_back(&m);
    if (u.s.mode == kAuto) {                                       // most recently heard first, unheard modes left out
        order.erase(std::remove_if(order.begin(), order.end(), [](const ModeView* m) { for (auto& p : m->panels) if (p.lastHeard >= 0) return false; return m->sinceSync > 1e6; }), order.end());
        std::stable_sort(order.begin(), order.end(), [](auto* a, auto* b) { return a->sinceSync < b->sinceSync; });
        if (order.empty())
            card("Listening", nullptr, -1, v.unknownFor > 1.5 ? "There is a signal here, but it is not one of the digital modes. It is probably analogue. Choose Analogue FM to listen to it."
                                                              : "Waiting for a digital signal. Every mode is being tried at once, and its details will appear here.", 0);
    }
    for (auto* m : order)
        for (auto& p : m->panels) {
            if (u.s.mode == kAuto && m->panels.size() > 1 && p.lastHeard < 0) continue;
            std::string t = m->panels.size() > 1 ? m->name + "  " + p.title : m->name;
            card(t, &p, p.lastHeard >= 0 ? m->now - p.lastHeard : -1, m->panels.size() > 1 ? "Nothing heard in this slot yet." : std::string("Will show: ") + kModes[m->mode].shows, id++);
        }
}

static std::string openDialog(HWND h) {
    wchar_t b[1024] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = h; o.lpstrFilter = L"I/Q recordings (*.wav)\0*.wav\0All files\0*.*\0"; o.lpstrFile = b; o.nMaxFile = 1024;
    std::wstring dir = wide(g_dir + "recordings");
    std::replace(dir.begin(), dir.end(), L'/', L'\\');
    o.lpstrInitialDir = dir.c_str(); o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&o) ? utf8(b) : "";
}

static void frame(Engine& e, Ui& u, Scope& scope, HWND hwnd) {
    static std::string recNote; static double noteAt = -1e9; static char newName[64] = "";
    Snapshot v = e.view();
    if (u.s.scan) u.s.tuned = e.tuned();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos); ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
    const float D = g_dpi;

    // Row 1: start, frequency, bands, signal, sound
    bool busy = v.starting;
    ImGui::BeginDisabled(busy);
    if (v.running) { if (ImGui::Button("Stop", {84 * D, 36 * D})) e.stop(); }
    else { ImGui::PushStyleColor(ImGuiCol_Button, {0.13f, 0.50f, 0.30f, 1}); if (ImGui::Button("Start", {84 * D, 36 * D})) e.startRadio(); ImGui::PopStyleColor(); tip("Start the RSP1A"); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::PushFont(nullptr, 24);
    double mhz = u.s.tuned / 1e6;
    ImGui::SetNextItemWidth(158 * D);
    if (ImGui::InputDouble("##f", &mhz, 0, 0, "%.5f", ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) && mhz >= 1 && mhz <= 2000) { u.s.tuned = std::round(mhz * 1e6); u.s.scan = false; }
    bool edited = ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0 && !ImGui::IsItemActive();
    if (edited) { double st = kSteps[u.step]; u.s.tuned = std::round(u.s.tuned / st) * st + st * (ImGui::GetIO().MouseWheel > 0 ? 1 : -1); u.s.scan = false; }
    ImGui::PopFont();
    tip("Type a frequency and press Enter, or turn the mouse wheel here.");
    ImGui::SameLine(0, 6 * D); ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 9 * D); ImGui::TextColored(kDim, "MHz");
    ImGui::SameLine();
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    int dir = 0;
    if (ImGui::Button("<", {28 * D, 36 * D})) dir = -1;
    ImGui::SameLine(0, 3 * D);
    if (ImGui::Button(">", {28 * D, 36 * D})) dir = 1;
    ImGui::PopItemFlag();
    if (dir) { double st = kSteps[u.step]; u.s.tuned = std::round(u.s.tuned / st + dir) * st; u.s.scan = false; }
    ImGui::SameLine(); ImGui::SetNextItemWidth(116 * D); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8 * D, 10 * D}); ImGui::Combo("##step", &u.step, kStepNames, 5); ImGui::PopStyleVar(); tip("Tuning step");
    const Band* cur = bandOf(u.s.tuned);
    for (auto& b : kBands) { ImGui::SameLine(); if (pick(b.name, cur == &b, {58 * D, 36 * D}) && cur != &b) { u.s.tuned = b.start; u.s.scan = false; } }
    ImGui::SameLine();
    if (pick("Scan", u.s.scan, {58 * D, 36 * D})) { if (!cur && !u.s.scan) { u.s.tuned = kBands[1].start; cur = &kBands[1]; } u.s.scan = !u.s.scan; if (u.s.scan) { u.s.scanLow = cur->lo; u.s.scanHigh = cur->hi; } }
    tip("Moves between signals in the visible part of the band and stops on ones it can decode.");
    ImGui::SameLine(0, 18 * D);
    ImGui::BeginGroup();
    std::string sig = !v.running ? "No receiver" : fmt("Signal %.0f dB above noise", double(std::max(0.f, v.snr)));
    ImGui::PushFont(nullptr, 13); ImGui::TextColored(v.signal ? kGood : kDim, "%s", sig.c_str()); ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, v.signal ? kGood : ImVec4(0.35f, 0.42f, 0.5f, 1));
    ImGui::ProgressBar(v.running ? std::clamp(v.snr / 50, 0.f, 1.f) : 0, {190 * D, 8 * D}, "");
    ImGui::PopStyleColor(); ImGui::EndGroup();
    float right = ImGui::GetWindowWidth() - 262 * D;
    ImGui::SameLine(std::max(right, ImGui::GetCursorPosX()));
    if (pick(u.s.mute ? "Muted" : "Sound", !u.s.mute, {68 * D, 36 * D})) u.s.mute = !u.s.mute;
    ImGui::SameLine();
    float vol = u.s.volume * 100;
    ImGui::BeginGroup(); ImGui::PushFont(nullptr, 13); ImGui::TextColored(kDim, "Volume"); ImGui::PopFont();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4, 1}); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##vol", &vol, 0, 100, "%.0f%%")) u.s.volume = vol / 100; ImGui::PopStyleVar(); ImGui::EndGroup();

    // Row 2: modes
    ImGui::Spacing();
    float full = ImGui::GetContentRegionAvail().x, bw = (full - ImGui::GetStyle().ItemSpacing.x * 0.6f * (kModeCount - 1)) / kModeCount;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {2, 5 * D});
    for (int m = 0; m < kModeCount; m++) {
        if (m) ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x * 0.6f);
        bool heard = v.heard == m && m != u.s.mode;
        if (heard) ImGui::PushStyleColor(ImGuiCol_Button, {0.14f, 0.45f, 0.28f, 1});
        if (pick(kModes[m].label, u.s.mode == m, {bw, 32 * D})) u.s.mode = m;
        if (heard) ImGui::PopStyleColor();
        tip(kModes[m].shows);
    }
    ImGui::PopStyleVar();

    if (!v.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, {0.26f, 0.12f, 0.11f, 1});
        ImGui::BeginChild("err", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PushTextWrapPos(ImGui::GetWindowWidth() - 190 * D); ImGui::TextUnformatted(v.error.c_str()); ImGui::PopTextWrapPos();
        if (v.error.find("sdrplay.com") != std::string::npos) { ImGui::SameLine(ImGui::GetWindowWidth() - 175 * D); if (ImGui::Button("Open sdrplay.com", {160 * D, 0})) openExternal("https://www.sdrplay.com/api/"); }
        ImGui::EndChild(); ImGui::PopStyleColor();
    }

    const float status = ImGui::GetTextLineHeight() + 8 * D, logH = u.logHeight * D;
    float midH = ImGui::GetContentRegionAvail().y - logH - status - ImGui::GetStyle().ItemSpacing.y * 2;

    // Left: channels and receiver
    ImGui::BeginChild("left", {252 * D, midH}, ImGuiChildFlags_Borders);
    if (ImGui::BeginTabBar("tabs")) {
        if (ImGui::BeginTabItem("Channels")) {
            ImGui::BeginChild("list", {0, -ImGui::GetFrameHeightWithSpacing() * 2 + 4 * D});
            for (size_t i = 0; i < u.channels.size(); i++) {
                auto& c = u.channels[i];
                ImGui::PushID(int(i));
                bool sel = std::fabs(c.mhz * 1e6 - u.s.tuned) < 1 && c.mode == u.s.mode;
                ImVec2 at = ImGui::GetCursorPos();
                if (ImGui::Selectable("##c", sel, 0, {0, 36 * D})) { u.s.tuned = std::round(c.mhz * 1e6); u.s.mode = c.mode; u.s.scan = false; }
                ImGui::SetCursorPos({at.x + 4 * D, at.y + 2 * D}); ImGui::TextUnformatted(c.name.c_str());
                ImGui::SetCursorPos({at.x + 4 * D, at.y + 19 * D}); ImGui::PushFont(nullptr, 13); ImGui::TextColored(kDim, "%.4f MHz   %s", c.mhz, kModes[c.mode].label); ImGui::PopFont();
                ImGui::SetCursorPos({at.x, at.y + 40 * D}); ImGui::Dummy({1, 1});
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::SetNextItemWidth(-62 * D); ImGui::InputTextWithHint("##n", "Name for this channel", newName, sizeof newName); ImGui::SameLine();
            ImGui::BeginDisabled(!newName[0]); if (ImGui::Button("Save", {-1, 0})) { addChannel(u, newName); newName[0] = 0; } ImGui::EndDisabled();
            if (ImGui::SmallButton("Edit list")) ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + wide(g_dir + "channels.csv") + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            ImGui::SameLine(); if (ImGui::SmallButton("Reload")) loadChannels(u);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Receiver")) {
            ImGui::BeginChild("rx", {0, 0});
            auto& r = u.s.radio;
            ImGui::SeparatorText("Gain");
            ImGui::Checkbox("Automatic gain", &r.agc);
            ImGui::BeginDisabled(r.agc);
            int g = r.agc && v.running && !v.file ? std::clamp(v.gainReduction, 20, 59) : r.gRdB;
            int shown = 59 - g;
            ImGui::SetNextItemWidth(-1); if (ImGui::SliderInt("##g", &shown, 0, 39, "IF gain %d dB")) r.gRdB = 59 - shown;
            ImGui::EndDisabled();
            int rf = 9 - r.lna;
            ImGui::SetNextItemWidth(-1); if (ImGui::SliderInt("##rf", &rf, 0, 9, "RF gain %d of 9")) r.lna = 9 - rf;
            tip("The receiver's front-end amplifier. Turn it down if Overload shows or false signals appear.");
            ImGui::Checkbox("FM broadcast filter", &r.fmNotch); ImGui::Checkbox("DAB filter", &r.dabNotch);
            ImGui::SeparatorText("Tuning");
            int ri = r.rate < 3e6 ? 0 : r.rate < 7e6 ? 1 : 2;
            static const char* rn[] = {"1.5 MHz (light on the PC)", "5 MHz (all of 2 m)", "7 MHz"};
            ImGui::TextColored(kDim, "Visible span"); ImGui::SetNextItemWidth(-1); if (ImGui::Combo("##rate", &ri, rn, 3)) r.rate = kRates[ri];
            float ppm = float(r.ppm); ImGui::TextColored(kDim, "Frequency correction");
            ImGui::SetNextItemWidth(-1); if (ImGui::InputFloat("##ppm", &ppm, 0.1f, 1, "%.1f ppm")) r.ppm = std::clamp(double(ppm), -100., 100.);
            if (v.signal && v.running) ImGui::TextColored(kDim, "This signal is %+.0f Hz off", double(v.freqError));
            ImGui::SeparatorText("Listening");
            ImGui::TextColored(kDim, "DMR time slot");
            for (int i = 0; i < 3; i++) { if (i) ImGui::SameLine(0, 4 * D); if (pick(i == 0 ? "Both" : i == 1 ? "Slot 1" : "Slot 2", u.s.slot == i, {68 * D, 0})) u.s.slot = i; }
            ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##sq", &u.s.squelch, 3, 40, "Squelch %.0f dB");
            tip("How far above the noise a signal must be for analogue FM and for the scanner. The digital modes always listen.");
            static std::vector<std::string> devs = AudioOut::devices();
            u.device = std::clamp(u.device, 0, int(devs.size()) - 1);
            ImGui::TextColored(kDim, "Sound output"); ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##dev", devs[size_t(u.device)].c_str())) {
                for (size_t i = 0; i < devs.size(); i++) { ImGui::PushID(int(i)); if (ImGui::Selectable(devs[i].c_str(), int(i) == u.device)) { u.device = int(i); e.audio.start(u.device); } ImGui::PopID(); }
                ImGui::EndCombo();
            }
            ImGui::SeparatorText("Recordings");
            ImGui::BeginDisabled(!v.running); if (pick(v.recording ? "Stop recording" : "Record signal", v.recording, {-1, 0})) { std::string m; e.toggleRecording(m); } ImGui::EndDisabled();
            tip("Saves the raw signal of this channel, so that it can be played back or examined later.");
            if (ImGui::Button("Open recording...", {-1, 0})) { std::string f = openDialog(hwnd); if (!f.empty()) { u.s.scan = false; e.startFile(f); } }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    const float cardsW = 340 * D;
    ImGui::BeginChild("mid", {ImGui::GetContentRegionAvail().x - cardsW - ImGui::GetStyle().ItemSpacing.x, midH});
    scope.draw(e, v, u, ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("cards", {cardsW, midH}, ImGuiChildFlags_Borders);
    cards(v, u);
    ImGui::EndChild();

    // Call log
    ImGui::BeginChild("log", {0, logH}, ImGuiChildFlags_Borders);
    ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Call log");
    ImGui::SameLine(0, 16 * D); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {6 * D, 2 * D});
    ImGui::Checkbox("Save to file", &u.s.saveLog); ImGui::SameLine();
    if (ImGui::Button("Open folder")) openExternal(g_dir + "logs"); ImGui::SameLine();
    if (ImGui::Button("Clear")) e.clearLog();
    ImGui::PopStyleVar();
    if (ImGui::BeginTable("t", 9, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        const char* hd[] = {"Time", "MHz", "Mode", "Code", "Slot", "To", "From", "Secs", "Details"};
        const float cw[] = {66, 76, 100, 96, 38, 130, 160, 42};
        for (int i = 0; i < 9; i++) ImGui::TableSetupColumn(hd[i], i < 8 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch, i < 8 ? cw[i] * D : 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip; clip.Begin(int(v.log.size()));
        while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            const CallRow& r = v.log[v.log.size() - 1 - size_t(i)];
            ImGui::TableNextRow();
            ImGui::PushID(int(r.id & 0x7FFFFFFF));
            ImGui::PushStyleColor(ImGuiCol_Text, r.live ? kGood : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            std::string cells[9] = {r.clock, fmt("%.4f", r.freqMHz), r.mode, r.code, r.slot, r.to, r.from, r.last - r.start >= 0.05 ? fmt("%.1f", r.last - r.start) : "", r.info};
            for (int k = 0; k < 9; k++) {
                ImGui::TableNextColumn();
                if (k == 0) { if (ImGui::Selectable(cells[0].c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) { u.s.tuned = std::round(r.freqMHz * 1e6); u.s.scan = false; } }
                else { ImGui::TextUnformatted(cells[k].c_str()); if (k >= 5 && ImGui::CalcTextSize(cells[k].c_str()).x > ImGui::GetColumnWidth()) tip(cells[k].c_str()); }
            }
            ImGui::PopStyleColor(); ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();

    // Status line
    if (v.notice != recNote) { recNote = v.notice; noteAt = ImGui::GetTime(); }
    std::string st = v.starting ? "Starting..." : v.running ? v.source : "Stopped";
    if (v.running && u.s.scan) st += v.scanHolding ? "   |   Scan: holding on this signal" : "   |   Scanning";
    if (v.recording) st += "   |   Recording";
    if (ImGui::GetTime() - noteAt < 8) st += "   |   " + recNote;
    if (size_t n = dmrIdCount()) st += fmt("   |   %zu DMR IDs loaded", n);
    ImGui::TextColored(kDim, "%s", st.c_str());
    if (v.overload) { ImGui::SameLine(); ImGui::TextColored(kBad, "   Overload: turn down RF gain"); }
    static uint64_t lastDrop = 0; static double dropAt = -1e9;
    if (v.dropped > lastDrop) dropAt = ImGui::GetTime();
    lastDrop = v.dropped;
    if (ImGui::GetTime() - dropAt < 3 && v.running) { ImGui::SameLine(); ImGui::TextColored(kWarn, "   The PC is not keeping up: choose a smaller visible span"); }
    ImGui::End();
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    ImGui_ImplWin32_EnableDpiAwareness();
    wchar_t path[2048];
    GetModuleFileNameW(nullptr, path, 2048);
    g_dir = utf8(path);
    g_dir = g_dir.substr(0, g_dir.find_last_of("\\/") + 1);
    CreateDirectoryW(wide(g_dir + "logs").c_str(), nullptr);
    CreateDirectoryW(wide(g_dir + "recordings").c_str(), nullptr);
    std::cerr.setstate(std::ios::failbit);

    WNDCLASSEXW wc{sizeof wc, CS_CLASSDC, wndProc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"RspDigitalDecoder", nullptr};
    RegisterClassExW(&wc);
    g_dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    RECT wa{0, 0, 1920, 1040};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = std::min(int(1360 * g_dpi), int(wa.right - wa.left)), h = std::min(int(860 * g_dpi), int(wa.bottom - wa.top));
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"RSP Digital Decoder", WS_OVERLAPPEDWINDOW, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
    if (!makeDevice(hwnd)) { MessageBoxW(hwnd, L"Could not start DirectX 11, which this program needs to draw its window. Updating the graphics driver may help.", L"RSP Digital Decoder", MB_ICONERROR); return 1; }
    ShowWindow(hwnd, show == SW_HIDE ? SW_SHOWNORMAL : show);
    UpdateWindow(hwnd);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    style();
    wchar_t win[512]; GetWindowsDirectoryW(win, 500);
    std::string seg = utf8(win) + "\\Fonts\\segoeui.ttf";
    if (GetFileAttributesW(wide(seg).c_str()) != INVALID_FILE_ATTRIBUTES) g_font = io.Fonts->AddFontFromFileTTF(seg.c_str(), 16);
    if (!g_font) g_font = io.Fonts->AddFontDefaultVector();
    ImGui::GetStyle().FontSizeBase = 16;
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    Ui u;
    loadSettings(u);
    loadChannels(u);
    loadDmrIds(g_dir + "dmrids.csv");
    {
        Engine e(g_dir);
        Scope scope;
        e.audio.start(u.device);
        e.set(u.s);
        int argc; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; i < argc; i++) {
            std::string a = utf8(argv[i]);
            if (a == "--start") e.startRadio();
            else if (a == "--play" && i + 1 < argc) e.startFile(utf8(argv[++i]));
            else if (a == "--scan") { u.s.scan = true; if (auto* b = bandOf(u.s.tuned)) { u.s.scanLow = b->lo; u.s.scanHigh = b->hi; } }
        }
        LocalFree(argv);
        bool run = true;
        float dpi = g_dpi;
        double saved = 0;
        while (run) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); if (m.message == WM_QUIT) run = false; }
            if (!run) break;
            if (IsIconic(hwnd)) { Sleep(50); continue; }
            if (g_w && g_h) { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } g_swap->ResizeBuffers(0, g_w, g_h, DXGI_FORMAT_UNKNOWN, 0); g_w = g_h = 0; makeTarget(); }
            if (dpi != g_dpi) { dpi = g_dpi; style(); ImGui::GetStyle().FontSizeBase = 16; }
            ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
            frame(e, u, scope, hwnd);
            e.set(u.s);
            ImGui::Render();
            const float bg[4] = {0.055f, 0.067f, 0.086f, 1};
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_rtv, bg);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (g_swap->Present(1, 0) == DXGI_STATUS_OCCLUDED) Sleep(30);
            if (ImGui::GetTime() - saved > 20) { saved = ImGui::GetTime(); saveSettings(u); }
        }
        saveSettings(u);
    }
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    DestroyWindow(hwnd);
    return 0;
}
