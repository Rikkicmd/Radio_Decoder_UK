// SPDX-License-Identifier: GPL-3.0-or-later
#include "fec.h"
#include <algorithm>
#include <bitset>
#include <cmath>

static int pop(uint64_t v) { return __builtin_popcountll(v); }

ReedSolomon::ReedSolomon(int m, int poly, int nroots) : m_(m), n_((1 << m) - 1), nroots_(nroots), exp_(n_ + 1), log_(n_ + 1) {
    int x = 1;
    for (int i = 0; i < n_; i++) { exp_[i] = x; log_[x] = i; x <<= 1; if (x & (1 << m)) x ^= poly; }
    exp_[n_] = 1;
}

int ReedSolomon::decode(std::vector<int>& w) const {
    const int len = int(w.size());
    std::vector<int> S(nroots_);
    auto syndromes = [&] {
        bool any = false;
        for (int j = 0; j < nroots_; j++) {
            int s = 0;
            for (int v : w) s = mul(s, exp_[(j + 1) % n_]) ^ v;
            S[j] = s;
            any |= s != 0;
        }
        return any;
    };
    if (!syndromes()) return 0;
    std::vector<int> C(nroots_ + 1, 0), B(nroots_ + 1, 0);
    C[0] = B[0] = 1;
    int L = 0, k = 1, b = 1;
    for (int i = 0; i < nroots_; i++) {
        int d = S[i];
        for (int j = 1; j <= L; j++) d ^= mul(C[j], S[i - j]);
        if (!d) { k++; continue; }
        std::vector<int> T = C;
        int c = mul(d, inv(b));
        for (int j = 0; j + k <= nroots_; j++) C[j + k] ^= mul(c, B[j]);
        if (2 * L <= i) { L = i + 1 - L; B = T; b = d; k = 1; } else k++;
    }
    if (L > nroots_ / 2) return -1;
    std::vector<int> omega(nroots_, 0);
    for (int i = 0; i < nroots_; i++)
        for (int j = 0; j <= std::min(i, L); j++) omega[i] ^= mul(C[j], S[i - j]);
    int found = 0;
    for (int pos = 0; pos < n_; pos++) {          // power of x
        int xi = exp_[(n_ - pos) % n_];           // X^-1
        int v = 0, p = 1;
        for (int j = 0; j <= L; j++) { v ^= mul(C[j], p); p = mul(p, xi); }
        if (v) continue;
        if (pos >= len) return -1;                // error in the shortened part
        int num = 0, den = 0;
        p = 1;
        for (int j = 0; j < nroots_; j++) { num ^= mul(omega[j], p); p = mul(p, xi); }
        p = 1;
        for (int j = 1; j <= L; j += 2) { den ^= mul(C[j], p); p = mul(p, mul(xi, xi)); }
        if (!den) return -1;
        w[len - 1 - pos] ^= mul(num, inv(den));   // first root is alpha^1, so no extra factor
        found++;
    }
    if (found != L || syndromes()) return -1;
    return found;
}

template <int N> struct Codebook {
    std::vector<uint32_t> cw;
    Codebook(int k, const std::vector<uint32_t>& parityRows) : cw(1u << k) {
        for (uint32_t d = 0; d < cw.size(); d++) {
            uint32_t p = 0;
            for (int i = 0; i < k; i++) if (d >> (k - 1 - i) & 1) p ^= parityRows[i];
            cw[d] = (d << (N - k)) | p;
        }
    }
    int decode(uint32_t rx, int maxErr, int& data) const {
        int best = 99;
        for (uint32_t d = 0; d < cw.size(); d++) {
            int e = pop(cw[d] ^ rx);
            if (e < best) { best = e; data = int(d); if (e == 0) break; }
        }
        return best <= maxErr ? best : -1;
    }
};

int golay20_8(uint32_t rx, int maxErr, int& data) {
    static const Codebook<20> c(8, {0x3DA, 0xD99, 0x6CD, 0x367, 0xDC6, 0xA97, 0x93E, 0x8EB});
    return c.decode(rx, maxErr, data);
}
int qr16_7(uint32_t rx, int maxErr, int& data) {
    static const Codebook<16> c(7, {0x04F, 0x11E, 0x1B7, 0x1E2, 0x1C9, 0x0E5, 0x073});
    return c.decode(rx, maxErr, data);
}
int golay24_12(uint32_t rx, int maxErr, int& data) {
    static const Codebook<24> c(12, {0xC75, 0x63B, 0xF68, 0x7B4, 0x3DA, 0xD99, 0x6CD, 0x367, 0xDC6, 0xA97, 0x93E, 0x8EB});
    return c.decode(rx, maxErr, data);
}
int hamming7_4(uint32_t rx, int& data) {
    static const Codebook<7> c(4, {5, 7, 6, 3});
    return c.decode(rx, 1, data);
}

template <int N, int K, int P> static int hammingFix(uint8_t* b, const std::array<int, K>& rows) {
    int s = 0;
    for (int i = 0; i < K; i++) if (b[i]) s ^= rows[i];
    for (int i = 0; i < P; i++) if (b[K + i]) s ^= 1 << (P - 1 - i);
    if (!s) return 0;
    for (int i = 0; i < K; i++) if (rows[i] == s) { b[i] ^= 1; return 1; }
    for (int i = 0; i < P; i++) if (s == 1 << i) { b[N - 1 - i] ^= 1; return 1; }
    return -1;
}
bool hamming15_11(uint8_t* b) {
    return hammingFix<15, 11, 4>(b, {9, 13, 15, 14, 7, 10, 5, 11, 12, 6, 3}) >= 0;
}
bool hamming13_9(uint8_t* b) {
    return hammingFix<13, 9, 4>(b, {15, 14, 7, 10, 5, 11, 12, 6, 3}) >= 0;
}
bool hamming16_11(uint8_t* b) {
    return hammingFix<16, 11, 5>(b, {19, 26, 31, 28, 14, 21, 11, 22, 25, 13, 7}) >= 0;
}

int hamming10_6(int rx) {
    static const int bad[16] = {-2, 0, 1, 5, 2, -1, -1, 6, 3, -1, -1, 7, 4, 8, 9, -1};
    int s = (pop(rx & 0x398) & 1) << 3 | (pop(rx & 0x354) & 1) << 2 | (pop(rx & 0x2E2) & 1) << 1 | (pop(rx & 0x1E1) & 1);
    if (s && bad[s] >= 4) rx ^= 1 << bad[s];
    return rx >> 4;
}

static uint32_t bchSyndrome(uint32_t w31) {
    for (int i = 30; i >= 10; i--) if (w31 >> i & 1) w31 ^= 0x769u << (i - 10);
    return w31;
}
int bch31_21(uint32_t& word) {
    uint32_t w = word >> 1, s = bchSyndrome(w);
    if (!s) return 0;
    static const std::array<uint32_t, 31> single = [] {
        std::array<uint32_t, 31> t{};
        for (int i = 0; i < 31; i++) t[i] = bchSyndrome(1u << i);
        return t;
    }();
    for (int i = 0; i < 31; i++) {
        if (single[i] == s) { word = (w ^ 1u << i) << 1 | (word & 1); return 1; }
        for (int j = i + 1; j < 31; j++)
            if ((single[i] ^ single[j]) == s) { word = (w ^ 1u << i ^ 1u << j) << 1 | (word & 1); return 2; }
    }
    return -1;
}

int p25Nid(uint64_t rx, int& nac, int& duid) {
    // Only the seven defined data unit types are considered, so a wrong pick is unlikely.
    static const int duids[7] = {0x0, 0x3, 0x5, 0x7, 0xA, 0xC, 0xF};
    static const std::vector<uint64_t> unit = [] {
        std::vector<uint64_t> u(16);
        const uint64_t g = 06331141367235453ull;   // BCH(63,16) generator polynomial
        for (int i = 0; i < 16; i++) {
            uint64_t cw = 1ull << (47 + i), r = cw;
            for (int b = 62; b >= 47; b--) if (r >> b & 1) r ^= g << (b - 47);
            u[i] = (cw | r);
        }
        return u;
    }();
    static const std::vector<uint64_t> book = [] {
        std::vector<uint64_t> t(65536);
        for (int d = 1; d < 65536; d++) { int l = __builtin_ctz(d); t[d] = t[d & (d - 1)] ^ unit[l]; }
        return t;
    }();
    uint64_t r = rx >> 1;
    int best = 99;
    for (int n = 0; n < 4096; n++)
        for (int d : duids) {
            int e = pop(book[n << 4 | d] ^ r);
            if (e < best) { best = e; nac = n; duid = d; }
        }
    return best <= 11 ? best : -1;
}

uint16_t crcCcitt(const uint8_t* bits, int n, uint16_t crc) {
    for (int i = 0; i < n; i++) {
        bool x = (crc >> 15 & 1) ^ (bits[i] & 1);
        crc = uint16_t(crc << 1);
        if (x) crc ^= 0x1021;
    }
    return crc;
}
uint32_t bitsToInt(const uint8_t* b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = v << 1 | (b[i] & 1);
    return v;
}

std::vector<uint8_t> viterbiK5(const std::vector<float>& soft) {
    const int steps = int(soft.size() / 2);
    std::vector<uint16_t> from(steps, 0);
    float m[16], nm[16];
    std::fill(m, m + 16, -1e9f);
    m[0] = 0;
    for (int t = 0; t < steps; t++) {
        uint16_t dec = 0;
        for (int s = 0; s < 16; s++) {            // new state; its top bit is the input bit
            int in = s >> 3 & 1;
            float best = -1e18f; int pick = 0;
            for (int o = 0; o < 2; o++) {         // o = bit that falls out
                int prev = (s << 1 & 15) | o;
                int reg = in << 4 | prev;         // newest bit first
                float a = (pop(reg & 0x13) & 1) ? 1.f : -1.f;
                float b = (pop(reg & 0x1D) & 1) ? 1.f : -1.f;
                float v = m[prev] + a * soft[2 * t] + b * soft[2 * t + 1];
                if (v > best) { best = v; pick = o; }
            }
            nm[s] = best;
            if (pick) dec |= uint16_t(1 << s);
        }
        std::copy(nm, nm + 16, m);
        from[t] = dec;
    }
    std::vector<uint8_t> out(steps);
    int s = 0;                                    // the encoder is flushed with zeros
    for (int t = steps - 1; t >= 0; t--) {
        out[t] = s >> 3 & 1;
        s = (s << 1 & 15) | (from[t] >> s & 1);
    }
    return out;
}
