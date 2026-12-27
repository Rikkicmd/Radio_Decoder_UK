// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

static std::atomic<uint64_t> g_rowId{1};

void Decoder::beginRow(CallRow& r, const std::string& mode) {
    r = CallRow();
    r.id = g_rowId++;
    r.start = r.last = now();
    r.clock = sink.clock();
    r.freqMHz = sink.freqMHz();
    r.mode = mode;
}
void Decoder::touchRow(CallRow& r) { r.last = now(); sink.row(r); }
void Decoder::endRow(CallRow& r) {
    if (!r.id) return;
    r.live = false;
    sink.row(r);
    r = CallRow();
}

static std::unordered_map<uint32_t, std::string> g_ids;

static std::vector<std::string> splitCsv(const std::string& l) {
    std::vector<std::string> f;
    std::string c;
    bool q = false;
    for (char ch : l) {
        if (ch == '"') q = !q;
        else if (ch == ',' && !q) { f.push_back(c); c.clear(); }
        else if (ch != '\r') c += ch;
    }
    f.push_back(c);
    return f;
}

bool loadDmrIds(const std::string& path) {
    std::ifstream in(std::filesystem::u8path(path));
    if (!in) return false;
    std::string l;
    while (std::getline(in, l)) {
        auto f = splitCsv(l);
        if (f.size() < 2) continue;
        uint32_t id = uint32_t(strtoul(f[0].c_str(), nullptr, 10));
        if (id) g_ids[id] = f[1] + (f.size() > 2 && !f[2].empty() ? " " + f[2] : "");
    }
    return !g_ids.empty();
}
size_t dmrIdCount() { return g_ids.size(); }
std::string dmrName(uint32_t id) {
    auto it = g_ids.find(id);
    return it == g_ids.end() ? std::to_string(id) : std::to_string(id) + " " + it->second;
}

std::string fmt(const char* f, ...) {
    char b[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n\0"), b = s.find_last_not_of(" \t\r\n\0");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string cleanText(const std::string& s) {
    std::string o;
    for (unsigned char c : s) if (c) o += (c >= 32 && c < 127) ? char(c) : (c == '\r' || c == '\n' ? ' ' : '.');
    return trim(o);
}
