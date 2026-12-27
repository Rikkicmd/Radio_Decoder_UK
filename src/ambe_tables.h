#pragma once
// AMBE+2 bit positions, from DSD (ISC licence)
static const int rW[36] = {0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,2,0,2,0,2,0,2,0,2,0,2,0,2};
static const int rX[36] = {23,10,22,9,21,8,20,7,19,6,18,5,17,4,16,3,15,2,14,1,13,0,12,10,11,9,10,8,9,7,8,6,7,5,6,4};
static const int rY[36] = {0,2,0,2,0,2,0,2,0,3,0,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3};
static const int rZ[36] = {5,3,4,2,3,1,2,0,1,13,0,12,22,11,21,10,20,9,19,8,18,7,17,6,16,5,15,4,14,3,13,2,12,1,11,0};

// Unpacks one 72-bit frame and synthesises 20 ms of speech. Returns corrected bit errors.
template <class V> int ambeFrame(V& voc, const unsigned char* bits72, float* pcm) {
    char fr[4][24] = {};
    for (int i = 0; i < 36; i++) {
        fr[rW[i]][rX[i]] = char(bits72[2 * i]);
        fr[rY[i]][rZ[i]] = char(bits72[2 * i + 1]);
    }
    return voc.ambe2450(fr, pcm);
}
