// Command line check: runs every decoder over a recording and prints what it finds.
// usage: decode_file FILE cu8|cs16|dis|noise RATE [mode] [out.raw]
#include "../src/dsp.h"
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <map>
#include <random>

struct Print : Sink {
    std::map<uint64_t, CallRow> rows;
    FILE* wav = nullptr; long pcm = 0; double energy = 0;
    void audio(int, const float* p, int n) override {
        pcm += n;
        for (int i = 0; i < n; i++) { energy += p[i] * p[i]; if (wav) { short s = short(p[i] * 32767); fwrite(&s, 2, 1, wav); } }
    }
    void row(const CallRow& r) override { rows[r.id] = r; }
    std::string clock() override { return "--:--:--"; }
    double freqMHz() override { return 0; }
};

int main(int c, char** v) {
    std::cerr.setstate(std::ios::failbit);
    std::string path = v[1], f = v[2], want = c > 4 ? v[4] : "";
    double rate = atof(v[3]);
    std::vector<float> hz;
    if (f == "noise") {
        std::mt19937 g(7); std::normal_distribution<float> d;
        std::vector<cf32> iq(size_t(rate) * size_t(atoi(path.c_str())));
        for (auto& x : iq) x = {d(g), d(g)};
        Channelizer ch; ch.configure(48000, 0, 12500);
        std::vector<cf32> o; ch.process(iq.data(), iq.size(), o);
        FmDemod().process(o, hz);
    } else {
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) return 1;
        std::vector<uint8_t> raw;
        uint8_t b[65536]; size_t n;
        while ((n = fread(b, 1, sizeof b, fp)) > 0) raw.insert(raw.end(), b, b + n);
        fclose(fp);
        if (f == "dis") { auto* s = reinterpret_cast<int16_t*>(raw.data()); for (size_t i = 0; i < raw.size() / 2; i++) hz.push_back(s[i] * 0.2f); }
        else {
            std::vector<cf32> iq;
            if (f == "cu8inv") for (size_t i = 0; i + 1 < raw.size(); i += 2) iq.push_back({(raw[i + 1] - 127.5f) / 128, (raw[i] - 127.5f) / 128});
            else if (f == "cu8") for (size_t i = 0; i + 1 < raw.size(); i += 2) iq.push_back({(raw[i] - 127.5f) / 128, (raw[i + 1] - 127.5f) / 128});
            else { auto* s = reinterpret_cast<int16_t*>(raw.data()); for (size_t i = 0; i + 1 < raw.size() / 2; i += 2) iq.push_back({s[i] / 32768.f, s[i + 1] / 32768.f}); }
            Channelizer ch; ch.configure(rate, 0, want == "wide" ? 20000 : 12500);
            std::vector<cf32> o; ch.process(iq.data(), iq.size(), o);
            FmDemod().process(o, hz);
        }
    }
    hz.insert(hz.end(), 48000, 0.f);
    struct M { const char* n; std::unique_ptr<Decoder> (*mk)(Sink&); };
    std::vector<std::pair<std::string, std::unique_ptr<Decoder>>> all;
    std::vector<std::unique_ptr<Print>> sinks;
    auto add = [&](const char* n, auto mk) { if (!want.empty() && want != "wide" && want != n) return; sinks.push_back(std::make_unique<Print>()); all.emplace_back(n, mk(*sinks.back())); };
    add("dmr", makeDmr); add("p25", makeP25); add("m17", makeM17); add("aprs", makeAprs); add("pocsag", makePocsag);
    add("dstar", [](Sink& s) { return makeDsd(s, DsdMode::DStar); }); add("ysf", [](Sink& s) { return makeDsd(s, DsdMode::Ysf); });
    add("nxdn48", [](Sink& s) { return makeNxdn(s, false); }); add("nxdn96", [](Sink& s) { return makeNxdn(s, true); });
    add("dpmr", makeDpmr);
    printf("%s: %.1f s\n", path.c_str(), hz.size() / 48000.0 - 1);
    for (size_t k = 0; k < all.size(); k++) {
        if (c > 5) sinks[k]->wav = fopen(v[5], "wb");
        clock_t t0 = clock();
        for (size_t i = 0; i < hz.size(); i += 480) all[k].second->process(&hz[i], int(std::min<size_t>(480, hz.size() - i)));
        double cpu = double(clock() - t0) / CLOCKS_PER_SEC;
        auto& s = *sinks[k]; auto& d = *all[k].second;
        if (s.rows.empty() && d.lastSync < 0 && s.pcm == 0 && want.empty()) continue;
        printf(" [%s] %s audio %.1f s rms %.2f cpu %.3f s\n", all[k].first.c_str(), d.summary.c_str(), s.pcm / 8000.0, s.pcm ? std::sqrt(s.energy / s.pcm) : 0, cpu);
        for (auto& p : d.panels) { printf("   <%s>", p.title.c_str()); for (auto& f : p.fields) printf(" %s=%s;", f.key.c_str(), f.value.c_str()); puts(""); }
        int n = 0;
        for (auto& [id, r] : s.rows) if (n++ < 12) printf("   row %.2f+%.2f %s | %s | slot %s | to %s | from %s | %s\n", r.start, r.last - r.start, r.mode.c_str(), r.code.c_str(), r.slot.c_str(), r.to.c_str(), r.from.c_str(), r.info.c_str());
        if (n > 12) printf("   ... %d rows\n", n);
    }
}
