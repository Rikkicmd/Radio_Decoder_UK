#!/usr/bin/env python3
"""Writes noisy test transmissions for the modes that have no public recordings (cs16 I/Q, 48 kHz).
usage: gen_signals.py OUT_DIR"""
import sys
import numpy as np

FS = 48000
rng = np.random.default_rng(1)


def save(name, hz, snr_db):
    """FM-modulates a deviation track and adds noise; snr is in a 12.5 kHz channel."""
    hz = np.concatenate([np.zeros(FS // 4), hz, np.zeros(FS // 4)])
    iq = np.exp(2j * np.pi * np.cumsum(hz + 250) / FS)          # 250 Hz mistuned
    s = 10 ** (-snr_db / 20) * np.sqrt(FS / 12500 / 2)
    iq = iq + s * (rng.standard_normal(len(iq)) + 1j * rng.standard_normal(len(iq)))
    out = np.empty(2 * len(iq))
    out[::2], out[1::2] = iq.real, iq.imag
    np.clip(out * 5000, -32768, 32767).astype("<i2").tofile(f"{sys.argv[1]}/{name}.cs16")


def nrz(bits, baud, dev):
    n = int(len(bits) * FS / baud)
    x = np.array(bits)[(np.arange(n) * baud / FS).astype(int)] * 2.0 - 1
    k = np.hanning(int(FS / baud * 0.6) + 3)
    return dev * np.convolve(x, k / k.sum(), "same")


# --- AX.25 ---
def call(c, last=False):
    c, _, ssid = c.partition("-")
    return bytes(ord(x) << 1 for x in c.ljust(6)) + bytes([0x60 | int(ssid or 0) << 1 | last])


def ax25(dst, src, via, text):
    path = [dst, src] + via
    f = b"".join(call(c, i == len(path) - 1) for i, c in enumerate(path)) + b"\x03\xf0" + text.encode()
    crc = 0xFFFF
    for b in f:
        for i in range(8):
            crc = crc >> 1 ^ (0x8408 if (crc ^ b >> i) & 1 else 0)
    f += (crc ^ 0xFFFF).to_bytes(2, "little")
    bits, ones = [], 0
    for b in f:
        for i in range(8):
            v = b >> i & 1
            bits.append(v)
            ones = ones + 1 if v else 0
            if ones == 5:
                bits.append(0)
                ones = 0
    flag = [0, 1, 1, 1, 1, 1, 1, 0]
    return flag * 40 + bits + flag * 3


def nrzi(bits):
    out, s = [], 1
    for b in bits:
        s ^= 1 - b
        out.append(s)
    return out


def afsk(bits, pre):
    lv = np.array(nrzi(bits))[(np.arange(int(len(bits) * FS / 1200)) * 1200 / FS).astype(int)]
    f = np.where(lv, 1200, 2200)
    amp = np.where(lv, 1.0, 2200 / 1200 if pre else 1.0)        # transmitters may boost the high tone
    return (1600 if pre else 3000) * amp * np.sin(2 * np.pi * np.cumsum(f) / FS)


def g3ruh(bits):
    out, s = [], 0
    for b in nrzi(bits):
        o = b ^ (s >> 11 & 1) ^ (s >> 16 & 1)
        s = s << 1 | o
        out.append(o)
    return nrz(out, 9600, 3000)


pkt = ax25("APRS", "G0ABC-9", ["WIDE1-1", "WIDE2-1"], "!5130.00N/00007.50W>Test beacon 1")
mice = ax25("U1SP00", "G0ABC-7", [], "`" + chr(28 + 0) + chr(28 + 7) + chr(28 + 50) + "\"4T>/Mic-E test")
save("aprs1200_flat", afsk(pkt, False), 14)
save("aprs1200_pre", afsk(pkt, True), 14)
save("aprs1200_mice", afsk(mice, True), 20)
save("aprs9600", g3ruh(pkt), 20)


# --- POCSAG ---
def word(d21):
    r = d21 << 10
    for i in range(30, 9, -1):
        if r >> i & 1:
            r ^= 0x769 << (i - 10)
    w = (d21 << 10 | r) << 1
    return w | bin(w).count("1") & 1


def pocsag(ric, func, words, baud, invert=False):
    seq = [word((ric >> 3) << 2 | func)] + [word(1 << 20 | w) for w in words]
    slots = [0x7A89C197] * (2 * (ric & 7)) + seq
    slots += [0x7A89C197] * (-len(slots) % 16)
    bits = [1, 0] * 288
    for i in range(0, len(slots), 16):
        for w in [0x7CD215D8] + slots[i:i + 16]:
            bits += [w >> k & 1 for k in range(31, -1, -1)]
    return nrz([b if invert else 1 - b for b in bits], baud, 4500)


def pack(vals, width):
    b = [v >> i & 1 for v in vals for i in range(width)]
    b += [0] * (-len(b) % 20)
    return [int("".join(map(str, b[i:i + 20])), 2) for i in range(0, len(b), 20)]


text = pack([ord(c) for c in "G0ABC: DAPNET test message 12345, hello world"], 7)
for baud in (512, 1200, 2400):
    save(f"pocsag{baud}", pocsag(1234565, 3, text, baud), 14)
save("pocsag1200_inv", pocsag(2007664, 3, text, 1200, True), 14)
save("pocsag1200_num", pocsag(200, 0, pack([int(c) for c in "01483555123"] + [12] * 4, 4), 1200), 14)
