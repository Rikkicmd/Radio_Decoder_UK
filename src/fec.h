// Error correction helpers.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>

// Reed-Solomon over GF(2^m), roots alpha^1..alpha^(2t). word[0] is the highest power.
class ReedSolomon {
public:
    ReedSolomon(int m, int poly, int nroots);
    // Corrects in place. Returns the number of corrected symbols, or -1.
    int decode(std::vector<int>& word) const;
private:
    int m_, n_, nroots_;
    std::vector<int> exp_, log_;
    int mul(int a, int b) const { return (a && b) ? exp_[(log_[a] + log_[b]) % n_] : 0; }
    int inv(int a) const { return exp_[(n_ - log_[a]) % n_]; }
};

// Nearest-codeword decoding of short systematic block codes. Returns errors, or -1 when above maxErr.
int golay20_8(uint32_t rx, int maxErr, int& data);
int qr16_7(uint32_t rx, int maxErr, int& data);
int golay24_12(uint32_t rx, int maxErr, int& data);
int hamming7_4(uint32_t rx, int& data);         // corrects one error
bool hamming15_11(uint8_t* bits);               // corrects one error in place
bool hamming13_9(uint8_t* bits);
bool hamming16_11(uint8_t* bits);               // corrects one, detects two
int hamming10_6(int rx10);                      // returns the 6 data bits
int bch31_21(uint32_t& word);                   // POCSAG: corrects up to two errors in the upper 31 bits, returns how many or -1
int p25Nid(uint64_t rx, int& nac, int& duid);   // returns errors, or -1

uint16_t crcCcitt(const uint8_t* bits, int nbits, uint16_t init);          // poly 0x1021, one bit per byte
uint32_t bitsToInt(const uint8_t* bits, int n);

// Rate 1/2, K=5 soft Viterbi (G1=0x19, G2=0x17). soft: +1 = bit 1, -1 = bit 0, 0 = erased.
std::vector<uint8_t> viterbiK5(const std::vector<float>& soft);
