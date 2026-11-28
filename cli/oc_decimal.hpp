// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
// Exact decimal <-> binary64/binary32 conversion, independent of the C
// library, so a profile file produces identical bits on Windows and Linux.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <cstdio>

namespace ocdec {

struct Big {
    std::vector<uint32_t> w; // little-endian base 2^32
    void trim() { while (!w.empty() && !w.back()) w.pop_back(); }
    bool zero() const { return w.empty(); }
    void mul_small(uint32_t m, uint32_t add = 0) {
        uint64_t c = add;
        for (auto& x : w) { uint64_t t = (uint64_t)x * m + c; x = (uint32_t)t; c = t >> 32; }
        if (c) w.push_back((uint32_t)c);
        trim();
    }
    void shl(int bits) {
        if (zero() || bits <= 0) return;
        int words = bits / 32, b = bits % 32;
        std::vector<uint32_t> r(words, 0);
        uint32_t carry = 0;
        for (auto x : w) { r.push_back((x << b) | carry); carry = b ? x >> (32 - b) : 0; }
        if (carry) r.push_back(carry);
        w.swap(r);
        trim();
    }
    int bitlen() const {
        if (zero()) return 0;
        return (int)(w.size() - 1) * 32 + (32 - __builtin_clz(w.back()));
    }
    static int cmp(const Big& a, const Big& b) {
        if (a.w.size() != b.w.size()) return a.w.size() < b.w.size() ? -1 : 1;
        for (size_t i = a.w.size(); i-- > 0;)
            if (a.w[i] != b.w[i]) return a.w[i] < b.w[i] ? -1 : 1;
        return 0;
    }
    void sub(const Big& b) { // requires *this >= b
        int64_t br = 0;
        for (size_t i = 0; i < w.size(); i++) {
            int64_t t = (int64_t)w[i] - br - (i < b.w.size() ? b.w[i] : 0);
            br = t < 0;
            w[i] = (uint32_t)(t + (br ? (1LL << 32) : 0));
        }
        trim();
    }
};

// Round digits * 10^e10 to a binary float with p significand bits.
// Returns false on overflow/underflow (outside the normal range).
inline bool decimal_to_bits(const std::string& digits, int e10, bool neg, int p, int bias, int maxexp, uint64_t& out)
{
    Big n, d;
    for (char ch : digits) n.mul_small(10, (uint32_t)(ch - '0'));
    d.w = { 1 };
    if (n.zero()) { out = neg ? (1ULL << (p == 53 ? 63 : 31)) : 0; return true; }
    if (e10 > 400 || e10 < -400) return false;
    for (int i = 0; i < e10; i++) n.mul_small(10);
    for (int i = 0; i < -e10; i++) d.mul_small(10);
    int k = p - (n.bitlen() - d.bitlen());
    if (k >= 0) n.shl(k); else d.shl(-k);
    for (;;) { // want 2^p <= n/d < 2^(p+1)
        Big lo = d; lo.shl(p);
        if (Big::cmp(n, lo) < 0) { n.shl(1); k++; continue; }
        Big hi = d; hi.shl(p + 1);
        if (Big::cmp(n, hi) >= 0) { d.shl(1); k--; continue; }
        break;
    }
    uint64_t q = 0;
    for (int bit = p; bit >= 0; bit--) {
        Big t = d; t.shl(bit);
        if (Big::cmp(n, t) >= 0) { n.sub(t); q |= 1ULL << bit; }
    }
    uint64_t m = q >> 1;
    bool round = q & 1, sticky = !n.zero();
    int k2 = k;
    if (round && (sticky || (m & 1))) { m++; if (m == (1ULL << p)) { m >>= 1; k2--; } }
    int e = p - k2 + bias;            // biased exponent of the leading bit
    if (e <= 0 || e >= maxexp) return false;
    uint64_t frac = m - (1ULL << (p - 1));
    uint64_t sign = neg ? 1ULL : 0;
    out = (p == 53) ? (sign << 63) | ((uint64_t)e << 52) | frac
                    : (sign << 31) | ((uint64_t)e << 23) | frac;
    return true;
}

// Parses decimal ("-1.25e3") or C99 hex-float ("0x1.8p-3") text.
inline bool parse(const char* s, int p, uint64_t& out)
{
    int bias = p == 53 ? 1023 : 127, maxexp = p == 53 ? 2047 : 255;
    while (*s == ' ' || *s == '\t') s++;
    bool neg = false;
    if (*s == '+' || *s == '-') neg = *s++ == '-';
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        uint64_t mant = 0; int shift = 0, nd = 0; bool dot = false, any = false;
        for (;; s++) {
            int v;
            if (*s >= '0' && *s <= '9') v = *s - '0';
            else if (*s >= 'a' && *s <= 'f') v = *s - 'a' + 10;
            else if (*s >= 'A' && *s <= 'F') v = *s - 'A' + 10;
            else if (*s == '.' && !dot) { dot = true; continue; }
            else break;
            any = true;
            if (nd < 15) { mant = mant * 16 + v; nd++; if (dot) shift -= 4; }
            else if (v) return false;        // more precision than we accept
            else if (!dot) shift += 4;
        }
        if (!any) return false;
        int e2 = 0;
        if (*s == 'p' || *s == 'P') { s++; e2 = (int)strtol(s, (char**)&s, 10); }
        while (*s == ' ' || *s == '\t') s++;
        if (*s) return false;
        if (!mant) { out = neg ? (1ULL << (p == 53 ? 63 : 31)) : 0; return true; }
        int lead = 63 - __builtin_clzll(mant);
        if (lead >= p) {                     // must be exact
            if (mant & ((1ULL << (lead - p + 1)) - 1)) return false;
        }
        int e = lead + shift + e2 + bias;
        if (e <= 0 || e >= maxexp) return false;
        uint64_t m = lead >= p - 1 ? mant >> (lead - (p - 1)) : mant << ((p - 1) - lead);
        uint64_t frac = m - (1ULL << (p - 1));
        out = (p == 53) ? ((uint64_t)neg << 63) | ((uint64_t)e << 52) | frac
                        : ((uint64_t)neg << 31) | ((uint64_t)e << 23) | frac;
        return true;
    }
    std::string digits; int e10 = 0; bool dot = false, any = false;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            any = true;
            if (digits.empty() && *s == '0') { if (dot) e10--; continue; }
            if (digits.size() < 40) { digits += *s; if (dot) e10--; }
            else if (!dot) e10++;
        } else if (*s == '.' && !dot) dot = true;
        else break;
    }
    if (!any) return false;
    if (*s == 'e' || *s == 'E') { s++; e10 += (int)strtol(s, (char**)&s, 10); }
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    if (*s) return false;
    return decimal_to_bits(digits, e10, neg, p, bias, maxexp, out);
}

inline bool parse_f64(const std::string& s, uint64_t& out) { return parse(s.c_str(), 53, out); }
inline bool parse_f32(const std::string& s, uint32_t& out) { uint64_t v; if (!parse(s.c_str(), 24, v)) return false; out = (uint32_t)v; return true; }

// Shortest %.Ng text that parses back to exactly the same bits (hex as fallback).
inline std::string format_f64(uint64_t bits)
{
    double d; std::memcpy(&d, &bits, 8);
    char buf[64];
    for (int prec = 1; prec <= 17; prec++) {
        snprintf(buf, sizeof buf, "%.*g", prec, d);
        uint64_t back;
        if (parse(buf, 53, back) && back == bits) return buf;
    }
    snprintf(buf, sizeof buf, "%a", d);
    return buf;
}

inline std::string format_f32(uint32_t bits)
{
    float f; std::memcpy(&f, &bits, 4);
    char buf[64];
    for (int prec = 1; prec <= 9; prec++) {
        snprintf(buf, sizeof buf, "%.*g", prec, (double)f);
        uint64_t back;
        if (parse(buf, 24, back) && (uint32_t)back == bits) return buf;
    }
    snprintf(buf, sizeof buf, "%a", (double)f);
    return buf;
}

} // namespace ocdec
