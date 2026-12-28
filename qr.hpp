// qr.hpp - single-header QR, Micro QR, rMQR and Frame style QR library (C++17), with PNG output
#pragma once
// QR encoder written for this library, following the rules of ISO/IEC 18004.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <iostream>
#include <string>
#include <vector>

namespace hiranqrlib {
using namespace std;  // stays inside hiranqrlib

enum Ecc { LOW = 0, MEDIUM = 1, QUARTILE = 2, HIGH = 3 };

namespace detail {

// ---------- Block table from the standard ----------
// one row per version: {ECC bytes per block, number of blocks} for L, M, Q, H
struct Layout { uint8_t ecc, blocks; };
static const Layout LAYOUT[40][4] = {
    {{7,1}, {10,1}, {13,1}, {17,1}},  // 1
    {{10,1}, {16,1}, {22,1}, {28,1}},  // 2
    {{15,1}, {26,1}, {18,2}, {22,2}},  // 3
    {{20,1}, {18,2}, {26,2}, {16,4}},  // 4
    {{26,1}, {24,2}, {18,4}, {22,4}},  // 5
    {{18,2}, {16,4}, {24,4}, {28,4}},  // 6
    {{20,2}, {18,4}, {18,6}, {26,5}},  // 7
    {{24,2}, {22,4}, {22,6}, {26,6}},  // 8
    {{30,2}, {22,5}, {20,8}, {24,8}},  // 9
    {{18,4}, {26,5}, {24,8}, {28,8}},  // 10
    {{20,4}, {30,5}, {28,8}, {24,11}},  // 11
    {{24,4}, {22,8}, {26,10}, {28,11}},  // 12
    {{26,4}, {22,9}, {24,12}, {22,16}},  // 13
    {{30,4}, {24,9}, {20,16}, {24,16}},  // 14
    {{22,6}, {24,10}, {30,12}, {24,18}},  // 15
    {{24,6}, {28,10}, {24,17}, {30,16}},  // 16
    {{28,6}, {28,11}, {28,16}, {28,19}},  // 17
    {{30,6}, {26,13}, {28,18}, {28,21}},  // 18
    {{28,7}, {26,14}, {26,21}, {26,25}},  // 19
    {{28,8}, {26,16}, {30,20}, {28,25}},  // 20
    {{28,8}, {26,17}, {28,23}, {30,25}},  // 21
    {{28,9}, {28,17}, {30,23}, {24,34}},  // 22
    {{30,9}, {28,18}, {30,25}, {30,30}},  // 23
    {{30,10}, {28,20}, {30,27}, {30,32}},  // 24
    {{26,12}, {28,21}, {30,29}, {30,35}},  // 25
    {{28,12}, {28,23}, {28,34}, {30,37}},  // 26
    {{30,12}, {28,25}, {30,34}, {30,40}},  // 27
    {{30,13}, {28,26}, {30,35}, {30,42}},  // 28
    {{30,14}, {28,28}, {30,38}, {30,45}},  // 29
    {{30,15}, {28,29}, {30,40}, {30,48}},  // 30
    {{30,16}, {28,31}, {30,43}, {30,51}},  // 31
    {{30,17}, {28,33}, {30,45}, {30,54}},  // 32
    {{30,18}, {28,35}, {30,48}, {30,57}},  // 33
    {{30,19}, {28,37}, {30,51}, {30,60}},  // 34
    {{30,19}, {28,38}, {30,53}, {30,63}},  // 35
    {{30,20}, {28,40}, {30,56}, {30,66}},  // 36
    {{30,21}, {28,43}, {30,59}, {30,70}},  // 37
    {{30,22}, {28,45}, {30,62}, {30,74}},  // 38
    {{30,24}, {28,47}, {30,65}, {30,77}},  // 39
    {{30,25}, {28,49}, {30,68}, {30,81}},  // 40
};

inline int sideOf(int ver) { return 17 + 4 * ver; }

// centre coordinates of the alignment patterns
inline vector<int> alignCentres(int ver) {
    vector<int> c;
    if (ver < 2) return c;
    int n = ver / 7 + 2, span = 4 * ver + 4, gaps = n - 1;
    int step = ver == 32 ? 26 : 2 * ((span + 2 * gaps - 1) / (2 * gaps));
    c.assign(n, 6);
    for (int i = n - 1, p = sideOf(ver) - 7; i > 0; i--, p -= step) c[i] = p;
    return c;
}

// ---------- Module grid: knows which cells are reserved ----------
struct Grid {
    int n;
    vector<uint8_t> dark, fixed;
    explicit Grid(int side) : n(side), dark(side * side, 0), fixed(side * side, 0) {}
    void reserve(int x, int y, bool v) {
        if (x < 0 || y < 0 || x >= n || y >= n) return;
        dark[y * n + x] = v;
        fixed[y * n + x] = 1;
    }
    // square pattern made of rings; bit r of 'rings' = colour of ring r
    void rings(int cx, int cy, int radius, unsigned ringBits) {
        for (int y = -radius; y <= radius; y++)
            for (int x = -radius; x <= radius; x++)
                reserve(cx + x, cy + y, ringBits >> max(abs(x), abs(y)) & 1);
    }
};

// remainder of value * x^deg divided by the generator, over GF(2)
inline uint32_t bchRemainder(uint32_t value, uint32_t generator, int deg) {
    uint32_t r = value << deg;
    for (int bit = 31; bit >= deg; bit--)
        if (r >> bit & 1) r ^= generator << (bit - deg);
    return r;
}

// 15 format bits, written twice
inline void writeFormat(Grid& g, Ecc ecc, int mask) {
    static const uint32_t level[4] = {1, 0, 3, 2};
    uint32_t v = level[ecc] * 8 + mask;
    uint32_t word = (v << 10 | bchRemainder(v, 0x537, 10)) ^ 0x5412;
    static const int near[8] = {0, 1, 2, 3, 4, 5, 7, 8};  // skips the timing line
    for (int i = 0; i < 15; i++) {
        bool bit = word >> i & 1;
        if (i < 8) {
            g.reserve(8, near[i], bit);
            g.reserve(g.n - 1 - i, 8, bit);
        } else {
            g.reserve(near[14 - i], 8, bit);
            g.reserve(8, g.n - 15 + i, bit);
        }
    }
    g.reserve(8, g.n - 8, true);  // the dark module
}

inline Grid functionPatterns(int ver, Ecc ecc) {
    Grid g(sideOf(ver));
    for (int i = 0; i < g.n; i++) {  // timing lines
        g.reserve(i, 6, !(i & 1));
        g.reserve(6, i, !(i & 1));
    }
    const int far = g.n - 4;
    g.rings(3, 3, 4, 0x0B);  // finders with their light separators
    g.rings(far, 3, 4, 0x0B);
    g.rings(3, far, 4, 0x0B);
    vector<int> c = alignCentres(ver);
    for (size_t i = 0; i < c.size(); i++)
        for (size_t j = 0; j < c.size(); j++) {
            bool onFinder = (i == 0 && (j == 0 || j + 1 == c.size())) || (j == 0 && i + 1 == c.size());
            if (!onFinder) g.rings(c[i], c[j], 2, 0x05);
        }
    writeFormat(g, ecc, 0);  // holds the space until the mask is known
    if (ver >= 7) {
        uint32_t word = (uint32_t)ver << 12 | bchRemainder(ver, 0x1F25, 12);
        for (int i = 0; i < 18; i++) {
            bool bit = word >> i & 1;
            g.reserve(g.n - 11 + i % 3, i / 3, bit);
            g.reserve(i / 3, g.n - 11 + i % 3, bit);
        }
    }
    return g;
}

// free cells = everything not reserved (independent of the ECC level)
inline int rawDataModules(int ver) {
    Grid g = functionPatterns(ver, LOW);
    return (int)count(g.fixed.begin(), g.fixed.end(), 0);
}

inline int dataCodewords(int ver, Ecc ecc) {
    static const array<int, 41> raw = [] {
        array<int, 41> a{};
        for (int v = 1; v <= 40; v++) a[v] = rawDataModules(v) / 8;
        return a;
    }();
    Layout l = LAYOUT[ver - 1][ecc];
    return raw[ver] - l.ecc * l.blocks;
}

// ---------- Reed-Solomon with log / antilog tables ----------
struct Field {
    uint8_t exp[512], log[256];
    Field() : exp(), log() {
        for (int i = 0, x = 1; i < 255; i++) {
            exp[i] = exp[i + 255] = (uint8_t)x;
            log[x] = (uint8_t)i;
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
    }
    uint8_t mul(uint8_t a, uint8_t b) const { return a && b ? exp[log[a] + log[b]] : 0; }
};

inline vector<uint8_t> reedSolomon(const vector<uint8_t>& msg, int count) {
    static const Field f;
    vector<uint8_t> gen(1, 1);  // product of (x + a^i), highest power first
    for (int i = 0; i < count; i++) {
        gen.push_back(0);
        for (size_t j = gen.size() - 1; j > 0; j--) gen[j] ^= f.mul(gen[j - 1], f.exp[i]);
    }
    vector<uint8_t> work(msg);  // polynomial long division
    work.resize(msg.size() + count, 0);
    for (size_t i = 0; i < msg.size(); i++) {
        uint8_t lead = work[i];
        for (size_t j = 0; j < gen.size(); j++) work[i + j] ^= f.mul(gen[j], lead);
    }
    return vector<uint8_t>(work.end() - count, work.end());
}

// split into blocks, add ECC, then read the blocks column by column
inline vector<uint8_t> buildCodewords(const vector<uint8_t>& data, int ver, Ecc ecc) {
    Layout l = LAYOUT[ver - 1][ecc];
    size_t shortLen = data.size() / l.blocks, longBlocks = data.size() % l.blocks;
    vector<vector<uint8_t>> msg, check;
    auto at = data.begin();
    for (size_t b = 0; b < l.blocks; b++) {
        size_t len = shortLen + (b >= l.blocks - longBlocks);
        msg.emplace_back(at, at + len);
        at += len;
        check.push_back(reedSolomon(msg.back(), l.ecc));
    }
    vector<uint8_t> out;
    for (size_t col = 0; col <= shortLen; col++)
        for (const auto& m : msg)
            if (col < m.size()) out.push_back(m[col]);
    for (size_t col = 0; col < l.ecc; col++)
        for (const auto& c : check) out.push_back(c[col]);
    return out;
}

// zig-zag walk over two-module columns, right to left
inline void placeBits(Grid& g, const vector<uint8_t>& words) {
    size_t next = 0;
    bool up = true;
    for (int x = g.n - 1; x > 0; x -= 2, up = !up) {
        if (x == 6) x--;
        for (int k = 0; k < 2 * g.n; k++) {
            int y = up ? g.n - 1 - k / 2 : k / 2;
            int at = y * g.n + x - (k & 1);
            if (g.fixed[at] || next >= words.size() * 8) continue;
            g.dark[at] = words[next / 8] >> (7 - next % 8) & 1;
            next++;
        }
    }
}

inline bool maskHit(int mask, int x, int y) {
    int p = x * y;
    const bool rule[8] = {(x + y) % 2 == 0, y % 2 == 0, x % 3 == 0, (x + y) % 3 == 0,
                          (y / 2 + x / 3) % 2 == 0, p % 2 + p % 3 == 0,
                          (p % 2 + p % 3) % 2 == 0, ((x + y) % 2 + p % 3) % 2 == 0};
    return rule[mask];
}

inline void flipMask(Grid& g, int mask) {  // calling twice undoes it
    for (int y = 0; y < g.n; y++)
        for (int x = 0; x < g.n; x++)
            if (!g.fixed[y * g.n + x]) g.dark[y * g.n + x] ^= maskHit(mask, x, y);
}

// the four penalty rules used to pick a mask
inline int maskScore(const Grid& g) {
    const int n = g.n;
    int score = 0, total = 0;
    for (int dir = 0; dir < 2; dir++)
        for (int a = 0; a < n; a++) {
            int run = 0, last = -1;
            unsigned window = 0;  // last 11 modules, starts in the light quiet zone
            for (int b = 0; b < n + 4; b++) {
                int v = b < n ? g.dark[dir ? b * n + a : a * n + b] : 0;
                if (b < n) {
                    run = v == last ? run + 1 : 1;
                    last = v;
                    if (run == 5) score += 3;
                    else if (run > 5) score += 1;
                }
                window = (window << 1 | v) & 0x7FF;
                // finder look-alike 1011101 with 0000 after it or before it
                if (b >= 6 && window == 0x5D0) score += 40;
                if (b >= 6 && window == 0x05D) score += 40;
            }
        }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            int at = y * n + x, v = g.dark[at];
            total += v;
            if (x + 1 < n && y + 1 < n && g.dark[at + 1] == v && g.dark[at + n] == v && g.dark[at + n + 1] == v)
                score += 3;
        }
    int off = abs(2 * total - n * n);  // distance from 50% dark, in 5% steps
    int step = 0;
    while (off * 10 > (step + 1) * n * n) step++;
    return score + 10 * step;
}

}  // namespace detail

// ---------- Modes and segments ----------
namespace detail {
enum Mode { NUMERIC = 1, ALPHANUMERIC = 2, BYTE = 4 };
struct Segment { Mode mode; string data; };
struct Append { int index = 0, total = 0; uint8_t parity = 0; };  // total 0 = not used
}  // namespace detail
using detail::Append;

namespace detail {

inline int alnumValue(char c) {
    static const string set = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    size_t p = set.find(c);
    return p == string::npos ? -1 : (int)p;
}

inline int countBits(Mode m, int ver) {
    int k = ver <= 9 ? 0 : ver <= 26 ? 1 : 2;
    if (m == NUMERIC) return 10 + 2 * k;
    if (m == ALPHANUMERIC) return 9 + 2 * k;
    return k == 0 ? 8 : 16;
}

// Best mode for every byte (dynamic programming). Costs are in 1/6 bit.
inline vector<Segment> makeSegments(const string& data, int ver) {
    vector<Segment> segs;
    if (data.empty()) return segs;
    const Mode modes[3] = {BYTE, ALPHANUMERIC, NUMERIC};
    const int INF = 1 << 29;
    int head[3], cost[3];
    for (int j = 0; j < 3; j++) cost[j] = head[j] = (4 + countBits(modes[j], ver)) * 6;
    vector<vector<int>> from(data.size(), vector<int>(3, -1));
    for (size_t i = 0; i < data.size(); i++) {
        char c = data[i];
        int next[3] = {cost[0] + 48,
                       alnumValue(c) >= 0 ? cost[1] + 33 : INF,
                       c >= '0' && c <= '9' ? cost[2] + 20 : INF};
        for (int j = 0; j < 3; j++) if (next[j] < INF) from[i][j] = j;
        // or end a segment after this byte and start a new one in mode j
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3; k++) {
                if (from[i][k] != k) continue;
                int sw = (next[k] + 5) / 6 * 6 + head[j];
                if (j != k && sw < next[j]) { next[j] = sw; from[i][j] = k; }
            }
        for (int j = 0; j < 3; j++) cost[j] = next[j];
    }
    int state = 0;
    for (int j = 1; j < 3; j++) if (cost[j] < cost[state]) state = j;
    vector<Mode> chosen(data.size());
    for (size_t i = data.size(); i-- > 0;) {
        state = from[i][state];
        chosen[i] = modes[state];
    }
    for (size_t i = 0; i < data.size(); i++) {
        if (segs.empty() || segs.back().mode != chosen[i]) segs.push_back({chosen[i], ""});
        segs.back().data += data[i];
    }
    return segs;
}

inline void putBits(vector<int>& bits, uint32_t val, int len) {
    for (int i = len - 1; i >= 0; i--) bits.push_back((val >> i) & 1);
}

// true only for valid UTF-8 that has at least one non-ASCII character
inline bool needsUtf8Eci(const string& s) {
    bool wide = false;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        int n = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (int k = 1; k < n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        if (n > 1) {
            unsigned char d = s[i + 1];
            if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return false;
            wide = true;
        }
        i += n;
    }
    return wide;
}

inline vector<int> encodeBits(const string& data, int ver, const Append& sa) {
    vector<int> bits;
    if (sa.total > 1) {  // structured append header
        putBits(bits, 3, 4);
        putBits(bits, sa.index, 4);
        putBits(bits, sa.total - 1, 4);
        putBits(bits, sa.parity, 8);
    }
    if (needsUtf8Eci(data)) {  // ECI 26 = UTF-8
        putBits(bits, 7, 4);
        putBits(bits, 26, 8);
    }
    for (const Segment& s : makeSegments(data, ver)) {
        int cc = countBits(s.mode, ver);
        if (s.data.size() >= (size_t)1 << cc) throw runtime_error("Text too long for a QR code");
        putBits(bits, s.mode, 4);
        putBits(bits, (uint32_t)s.data.size(), cc);
        size_t n = s.data.size();
        if (s.mode == NUMERIC) {
            for (size_t i = 0; i < n; i += 3) {
                string g = s.data.substr(i, 3);
                putBits(bits, stoi(g), (int)g.size() * 3 + 1);
            }
        } else if (s.mode == ALPHANUMERIC) {
            for (size_t i = 0; i + 1 < n; i += 2)
                putBits(bits, alnumValue(s.data[i]) * 45 + alnumValue(s.data[i + 1]), 11);
            if (n % 2) putBits(bits, alnumValue(s.data[n - 1]), 6);
        } else {
            for (unsigned char c : s.data) putBits(bits, c, 8);
        }
    }
    return bits;
}

}  // namespace detail

// ---------- QR symbol ----------
class QrCode {
public:
    int version, size;
    Ecc ecc;
    int mask;

    // text or binary data; boost raises ECC when it fits in the same version
    QrCode(const string& text, Ecc level, bool boost = true, Append sa = Append(), int minVersion = 1)
        : version(0), size(0), ecc(level), mask(0), grid(0) {
        if (text.size() > 7100) throw runtime_error("Text too long for a QR code");
        vector<int> bits = fitVersion(text, sa, minVersion);
        auto fitsAt = [&](Ecc e) { return (int)bits.size() <= detail::dataCodewords(version, e) * 8; };
        if (boost)
            while (ecc < HIGH && fitsAt((Ecc)(ecc + 1))) ecc = (Ecc)(ecc + 1);

        grid = detail::functionPatterns(version, ecc);
        size = grid.n;
        detail::placeBits(grid, detail::buildCodewords(toBytes(bits, detail::dataCodewords(version, ecc)), version, ecc));
        chooseMask();
    }

    QrCode(const vector<uint8_t>& bytes, Ecc e, bool boost = true)
        : QrCode(string(bytes.begin(), bytes.end()), e, boost) {}

    bool get(int x, int y) const {
        return x >= 0 && y >= 0 && x < size && y < size && grid.dark[y * size + x];
    }

private:
    detail::Grid grid;

    // smallest version that holds the bit stream
    vector<int> fitVersion(const string& text, const Append& sa, int minVersion) {
        vector<int> bits;
        bool usable = false;
        for (int v = 1; v <= 40; v++) {
            if (v == 1 || v == 10 || v == 27) {  // count field widths change here
                usable = true;
                try { bits = encodeBits(text, v, sa); }
                catch (const runtime_error&) { usable = false; }
            }
            if (usable && v >= minVersion && (int)bits.size() <= detail::dataCodewords(v, ecc) * 8) {
                version = v;
                return bits;
            }
        }
        throw runtime_error("Text too long for a QR code");
    }

    // terminator, byte alignment, then alternating pad bytes
    static vector<uint8_t> toBytes(const vector<int>& bits, int capacity) {
        vector<uint8_t> out((min(bits.size() + 4, (size_t)capacity * 8) + 7) / 8, 0);
        for (size_t i = 0; i < bits.size(); i++)
            if (bits[i]) out[i / 8] |= 0x80 >> (i % 8);
        for (int k = 0; (int)out.size() < capacity; k++) out.push_back(k % 2 ? 0x11 : 0xEC);
        return out;
    }

    void chooseMask() {
        int best = -1;
        for (int m = 0; m < 8; m++) {
            detail::Grid trial = grid;
            detail::flipMask(trial, m);
            detail::writeFormat(trial, ecc, m);
            int s = detail::maskScore(trial);
            if (best < 0 || s < best) { best = s; mask = m; }
        }
        detail::flipMask(grid, mask);
        detail::writeFormat(grid, ecc, mask);
    }
};

// ---------- Structured append: up to 16 linked symbols ----------
inline vector<QrCode> makeStructured(const string& data, Ecc ecc, int maxVersion = 25, bool boost = true) {
    if (maxVersion < 1 || maxVersion > 40) throw runtime_error("Bad version");
    if (data.size() > 16 * 7100) throw runtime_error("Data needs more than 16 QR codes");
    size_t cap = (size_t)detail::dataCodewords(maxVersion, ecc) * 8;
    auto fits = [&](const string& t, size_t header) {
        if (t.size() > 7100) return false;
        try { return encodeBits(t, maxVersion, Append()).size() + header <= cap; }
        catch (const runtime_error&) { return false; }
    };
    if (fits(data, 0)) return {QrCode(data, ecc, boost)};

    vector<string> parts;
    for (size_t i = 0; i < data.size();) {
        size_t lo = 0, hi = min<size_t>(data.size() - i, 7100);
        while (lo < hi) {  // longest piece that fits
            size_t mid = (lo + hi + 1) / 2;
            if (fits(data.substr(i, mid), 20)) lo = mid; else hi = mid - 1;
        }
        // do not cut a UTF-8 character
        size_t len = lo;
        while (i + len < data.size() && len > 0 && lo - len < 3 && ((unsigned char)data[i + len] & 0xC0) == 0x80) len--;
        if (len == 0) len = lo;
        if (len == 0) throw runtime_error("maxVersion is too small");
        parts.push_back(data.substr(i, len));
        i += len;
        if (parts.size() > 16) throw runtime_error("Data needs more than 16 QR codes");
    }
    uint8_t parity = 0;
    for (unsigned char c : data) parity ^= c;
    vector<QrCode> out;
    for (size_t i = 0; i < parts.size(); i++)
        out.push_back(QrCode(parts[i], ecc, boost, Append{(int)i, (int)parts.size(), parity}));
    return out;
}

// ---------- Output ----------
// invert=true  -> for a DARK console theme (light background drawn with blocks)
inline void printConsole(const QrCode& qr, bool invert) {
    int border = 2;
    auto on = [&](int x, int y) { return qr.get(x, y) != invert; };
    for (int y = -border; y < qr.size + border; y += 2) {
        for (int x = -border; x < qr.size + border; x++) {
            bool top = on(x, y);
            bool bot = (y + 1 < qr.size + border) ? on(x, y + 1) : invert;
            if (top && bot) cout << "\u2588";
            else if (top) cout << "\u2580";
            else if (bot) cout << "\u2584";
            else cout << " ";
        }
        cout << "\n";
    }
}

namespace detail {

// ---- Tiny 5x7 pixel font: A-Z, 0-9, space . - ----
struct Glyph { char c; const char* r[7]; };
static const Glyph FONT[] = {
    {'A', {".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
    {'B', {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."}},
    {'C', {".####", "#....", "#....", "#....", "#....", "#....", ".####"}},
    {'D', {"####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."}},
    {'E', {"#####", "#....", "#....", "####.", "#....", "#....", "#####"}},
    {'F', {"#####", "#....", "#....", "####.", "#....", "#....", "#...."}},
    {'G', {".####", "#....", "#....", "#..##", "#...#", "#...#", ".###."}},
    {'H', {"#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
    {'I', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"}},
    {'J', {"..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."}},
    {'K', {"#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"}},
    {'L', {"#....", "#....", "#....", "#....", "#....", "#....", "#####"}},
    {'M', {"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"}},
    {'N', {"#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"}},
    {'O', {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
    {'P', {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."}},
    {'Q', {".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"}},
    {'R', {"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"}},
    {'S', {".####", "#....", "#....", ".###.", "....#", "....#", "####."}},
    {'T', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."}},
    {'U', {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
    {'V', {"#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."}},
    {'W', {"#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"}},
    {'X', {"#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"}},
    {'Y', {"#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."}},
    {'Z', {"#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"}},
    {'0', {".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."}},
    {'1', {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."}},
    {'2', {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"}},
    {'3', {"####.", "....#", "....#", ".###.", "....#", "....#", "####."}},
    {'4', {"...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."}},
    {'5', {"#####", "#....", "####.", "....#", "....#", "#...#", ".###."}},
    {'6', {".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."}},
    {'7', {"#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."}},
    {'8', {".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."}},
    {'9', {".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."}},
    {'.', {".....", ".....", ".....", ".....", ".....", ".....", "..#.."}},
    {'-', {".....", ".....", ".....", "#####", ".....", ".....", "....."}},
    {'/', {"....#", "....#", "...#.", "..#..", ".#...", "#....", "#...."}},
};

inline const Glyph* findGlyph(char c) {
    c = (char)toupper((unsigned char)c);
    for (const Glyph& g : FONT) if (g.c == c) return &g;
    return nullptr;  // space / unknown
}

inline void requireDrawable(const string& t, const char* what) {
    for (char c : t)
        if (c != ' ' && !findGlyph(c))
            throw runtime_error(string(what) + " can only use A-Z, 0-9, space . - / (for other scripts use a PNG picture)");
}

struct Image {
    int w = 0, h = 0;
    vector<uint8_t> px;  // grayscale, 0 = black, 255 = white
    void fillRect(int x0, int y0, int rw, int rh, uint8_t v) {
        for (int y = max(0, y0); y < min(h, y0 + rh); y++)
            for (int x = max(0, x0); x < min(w, x0 + rw); x++) px[(size_t)y * w + x] = v;
    }
    // e = extra thickness around every font pixel (makes the letter bold)
    void drawGlyph(char c, int x0, int y0, int fs, uint8_t v, int e = 0) {
        const Glyph* g = findGlyph(c);
        if (!g) return;
        for (int r = 0; r < 7; r++)
            for (int k = 0; k < 5; k++)
                if (g->r[r][k] == '#') fillRect(x0 + k * fs - e, y0 + r * fs - e, fs + 2 * e, fs + 2 * e, v);
    }
    void fillCircle(int cx, int cy, int rad, uint8_t v) {
        for (int y = cy - rad; y <= cy + rad; y++)
            for (int x = cx - rad; x <= cx + rad; x++)
                if (x >= 0 && y >= 0 && x < w && y < h &&
                    (x - cx) * (x - cx) + (y - cy) * (y - cy) <= rad * rad)
                    px[(size_t)y * w + x] = v;
    }
};

inline Image renderQr(const QrCode& qr, bool logo, const string& name, const string& extra, int border = 4) {
    int total = qr.size + border * 2;
    int scale = max(4, 720 / total);
    int dim = total * scale;

    // text block under the QR:  "CREATED BY" (small) / NAME (big, bold) / part info (small)
    const string top = "Created by";
    int fsN = 0, fsT = 0, strip = 0;
    if (!name.empty()) {
        int nN = (int)name.size(), nT = (int)top.size();
        requireDrawable(name, "Name");
        if (name.size() > 1000 || dim * 85 / 100 / (nN * 6 - 1) < 2) throw runtime_error("Name is too long to fit under the QR");
        fsN = min(dim * 85 / 100 / (nN * 6 - 1), 12);
        fsT = max(1, min(dim * 85 / 100 / (nT * 6 - 1), max(1, fsN * 55 / 100)));
        strip = fsT * 2 + fsT * 7 + fsT * 2 + fsN * 7 + fsT * 3;
        if (!extra.empty()) strip += fsT * 3 + fsT * 7;
    }
    Image img;
    img.w = dim;
    img.h = dim + strip;
    img.px.assign((size_t)img.w * img.h, 255);

    for (int py = 0; py < dim; py++)
        for (int pxl = 0; pxl < dim; pxl++)
            if (qr.get(pxl / scale - border, py / scale - border)) img.px[(size_t)py * img.w + pxl] = 0;

    if (logo && !name.empty()) {
        // center logo: thick white ring + black disc + bold white letter
        int cx = dim / 2, cy = dim / 2;
        int D = dim * 27 / 100;
        img.fillCircle(cx, cy, D / 2, 255);
        img.fillCircle(cx, cy, D / 2 - max(3, D / 9), 0);
        int lfs = max(2, D * 52 / 100 / 7);
        int e = max(1, lfs / 3);
        img.drawGlyph((char)toupper((unsigned char)name[0]), cx - 5 * lfs / 2, cy - 7 * lfs / 2, lfs, 255, e);
    }
    if (!name.empty()) {
        auto line = [&](const string& t, int fs, int y, int e) {
            int n = (int)t.size();
            int x0 = (dim - (n * 6 * fs - fs)) / 2;
            for (int i = 0; i < n; i++) img.drawGlyph(t[i], x0 + i * 6 * fs, y, fs, 0, e);
        };
        int y = dim + fsT * 2;
        line(top, fsT, y, fsT >= 4 ? 1 : 0);
        y += fsT * 7 + fsT * 2;
        line(name, fsN, y, fsN >= 4 ? max(1, fsN / 6) : 0);
        y += fsN * 7 + fsT * 3;
        if (!extra.empty()) line(extra, fsT, y, fsT >= 4 ? 1 : 0);
    }
    return img;
}

}  // namespace detail

// ---- Colors ----
struct Color { uint8_t r, g, b; };
const Color BLACK{0, 0, 0}, WHITE{255, 255, 255};

// scanners need a dark foreground on a light background
inline bool scannable(Color fg, Color bg) {
    auto lum = [](Color c) { return (299 * c.r + 587 * c.g + 114 * c.b) / 1000; };
    return lum(bg) - lum(fg) >= 125;
}

// ---- WiFi and contact text formats ----
inline string escapeChars(const string& t, const string& special) {
    string r;
    for (char c : t) {
        if (c == '\n') r += "\\n";
        else if (c != '\r') {
            if (special.find(c) != string::npos) r += '\\';
            r += c;
        }
    }
    return r;
}

// empty password = open network
inline string wifiText(const string& ssid, const string& password, bool hidden = false) {
    const string sp = "\\;,:\"";
    string r = "WIFI:T:" + string(password.empty() ? "nopass" : "WPA") + ";S:" + escapeChars(ssid, sp) + ";";
    if (!password.empty()) r += "P:" + escapeChars(password, sp) + ";";
    if (hidden) r += "H:true;";
    return r + ";";
}

inline string contactText(const string& name, const string& phone, const string& email = "") {
    const string sp = "\\;,";
    string r = "BEGIN:VCARD\r\nVERSION:3.0\r\nN:" + escapeChars(name, sp) + ";;;;\r\nFN:" + escapeChars(name, sp) + "\r\n";
    if (!phone.empty()) r += "TEL;TYPE=CELL:" + escapeChars(phone, sp) + "\r\n";
    if (!email.empty()) r += "EMAIL:" + escapeChars(email, sp) + "\r\n";
    return r + "END:VCARD";
}

// ---------- Result: true/false plus the reason ----------
struct Result {
    bool ok;
    string error;
    explicit operator bool() const { return ok; }
};

// ---------- Pictures and options ----------
struct Picture {
    int w = 0, h = 0;
    vector<uint8_t> rgba;
};

struct Options {
    Ecc ecc = MEDIUM;       // forced to HIGH when there is a center logo
    bool boost = true;
    Color fg = BLACK, bg = WHITE;
    string name;            // shown under the QR as "Created by <name>"
    string nameFile;        // PNG picture of a name (any script), shown under the QR instead of name
    bool logo = false;      // center logo with the first letter of name
    string logoFile;        // PNG picture used as the center logo
    Picture logoImage;      // or raw RGBA pixels
};

namespace detail {

// ---------- zlib: compress (fixed Huffman + LZ77) and decompress ----------
static const int LEN_BASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const int LEN_EXTRA[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const int DIST_BASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const int DIST_EXTRA[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

inline vector<uint8_t> zlibCompress(const vector<uint8_t>& in) {
    vector<uint8_t> out = {0x78, 0x01};
    uint32_t acc = 0;
    int used = 0;
    auto put = [&](uint32_t v, int n) {  // least significant bit first
        acc |= v << used;
        used += n;
        while (used >= 8) { out.push_back(acc & 0xFF); acc >>= 8; used -= 8; }
    };
    auto huff = [&](uint32_t code, int n) {  // Huffman codes go most significant bit first
        uint32_t r = 0;
        for (int i = 0; i < n; i++) r |= ((code >> i) & 1) << (n - 1 - i);
        put(r, n);
    };
    auto symbol = [&](int s) {
        if (s < 144) huff(0x30 + s, 8);
        else if (s < 256) huff(0x190 + s - 144, 9);
        else if (s < 280) huff(s - 256, 7);
        else huff(0xC0 + s - 280, 8);
    };
    put(1, 1); put(1, 2);  // one final block, fixed codes
    vector<long> head(1 << 15, -1), prev(in.size(), -1);
    auto insert = [&](size_t i) {
        if (i + 2 >= in.size()) return;
        uint32_t h = ((in[i] << 10) ^ (in[i + 1] << 5) ^ in[i + 2]) & 0x7FFF;
        prev[i] = head[h];
        head[h] = (long)i;
    };
    for (size_t i = 0; i < in.size();) {
        size_t best = 0, dist = 0;
        if (i + 2 < in.size()) {
            uint32_t h = ((in[i] << 10) ^ (in[i + 1] << 5) ^ in[i + 2]) & 0x7FFF;
            long p = head[h];
            for (int tries = 0; p >= 0 && i - p <= 32768 && tries < 64; tries++, p = prev[p]) {
                size_t n = 0;
                while (n < 258 && i + n < in.size() && in[p + n] == in[i + n]) n++;
                if (n > best) { best = n; dist = i - p; }
            }
        }
        if (best >= 3) {
            int l = 28;
            while (LEN_BASE[l] > (int)best) l--;
            symbol(257 + l);
            put((uint32_t)(best - LEN_BASE[l]), LEN_EXTRA[l]);
            int d = 29;
            while (DIST_BASE[d] > (int)dist) d--;
            huff(d, 5);
            put((uint32_t)(dist - DIST_BASE[d]), DIST_EXTRA[d]);
            for (size_t k = 0; k < best; k++) insert(i + k);
            i += best;
        } else {
            symbol(in[i]);
            insert(i);
            i++;
        }
    }
    symbol(256);
    if (used) put(0, 8 - used);
    uint32_t a = 1, b = 0;
    for (uint8_t c : in) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (int s = 24; s >= 0; s -= 8) out.push_back((((b << 16) | a) >> s) & 0xFF);
    return out;
}

// limit = largest output accepted
inline vector<uint8_t> zlibDecompress(const vector<uint8_t>& in, size_t limit) {
    size_t pos = 2;
    uint32_t acc = 0;
    int used = 0;
    auto bad = []() { return runtime_error("PNG data is damaged"); };
    auto get = [&](int n) {
        while (used < n) {
            if (pos >= in.size()) throw bad();
            acc |= (uint32_t)in[pos++] << used;
            used += 8;
        }
        uint32_t v = acc & ((1u << n) - 1);
        acc >>= n;
        used -= n;
        return (int)v;
    };
    struct Tree { int count[16]; vector<int> sym; };
    auto build = [&](const vector<int>& lens) {
        Tree t{};
        for (int l : lens) t.count[l]++;
        t.count[0] = 0;
        for (int l = 1; l < 16; l++)
            for (size_t s = 0; s < lens.size(); s++)
                if (lens[s] == l) t.sym.push_back((int)s);
        return t;
    };
    auto decode = [&](const Tree& t) {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; l++) {
            code |= get(1);
            int c = t.count[l];
            if (code - first < c) return t.sym.at(index + code - first);
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        throw bad();
    };
    vector<uint8_t> out;
    auto push = [&](uint8_t c) {
        if (out.size() >= limit) throw bad();
        out.push_back(c);
    };
    bool last = false;
    while (!last) {
        last = get(1);
        int type = get(2);
        if (type == 0) {
            acc = 0; used = 0;
            int len = get(8);
            len |= get(8) << 8;
            get(8); get(8);
            while (len--) push((uint8_t)get(8));
            continue;
        }
        if (type == 3) throw bad();
        vector<int> lit(288), dis(30, 5);
        if (type == 1) {
            for (int i = 0; i < 288; i++) lit[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        } else {
            int hl = get(5) + 257, hd = get(5) + 1, hc = get(4) + 4;
            static const int order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            vector<int> cl(19, 0), all;
            for (int i = 0; i < hc; i++) cl[order[i]] = get(3);
            Tree ct = build(cl);
            while ((int)all.size() < hl + hd) {
                int s = decode(ct);
                if (s < 16) all.push_back(s);
                else {
                    if (s == 16 && all.empty()) throw bad();
                    int v = s == 16 ? all.back() : 0;
                    int n = s == 16 ? 3 + get(2) : s == 17 ? 3 + get(3) : 11 + get(7);
                    while (n--) all.push_back(v);
                }
            }
            lit.assign(all.begin(), all.begin() + hl);
            dis.assign(all.begin() + hl, all.begin() + hl + hd);
        }
        Tree lt = build(lit), dt = build(dis);
        for (;;) {
            int s = decode(lt);
            if (s < 256) { push((uint8_t)s); continue; }
            if (s == 256) break;
            s -= 257;
            if (s >= 29) throw bad();
            int len = LEN_BASE[s] + get(LEN_EXTRA[s]);
            int d = decode(dt);
            if (d >= 30) throw bad();
            size_t dist = DIST_BASE[d] + get(DIST_EXTRA[d]);
            if (dist > out.size()) throw bad();
            while (len--) push(out[out.size() - dist]);
        }
    }
    return out;
}

}  // namespace detail

// ---------- PNG ----------
namespace detail {

static uint32_t crc32b(const vector<uint8_t>& d, size_t from) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = from; i < d.size(); i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
inline void be32(vector<uint8_t>& v, uint32_t x) {
    for (int i = 3; i >= 0; i--) v.push_back((x >> (i * 8)) & 0xFF);
}
inline void pngChunk(vector<uint8_t>& out, const char* type, const vector<uint8_t>& data) {
    be32(out, (uint32_t)data.size());
    size_t start = out.size();
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)type[i]);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, crc32b(out, start));
}

}  // namespace detail

// Any standard PNG: bit depth 1-16, grayscale/RGB/palette, alpha, interlaced or not
inline Picture loadPng(const string& file) {
    ifstream f(file, ios::binary);
    if (!f) throw runtime_error("Cannot open logo file: " + file);
    vector<uint8_t> d((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    if (d.size() < 33 || !equal(sig, sig + 8, d.begin())) throw runtime_error("Logo must be a PNG file");
    auto damaged = []() { return runtime_error("PNG data is damaged"); };
    auto u32 = [&](size_t p) { return (uint32_t)d[p] << 24 | d[p + 1] << 16 | d[p + 2] << 8 | d[p + 3]; };
    Picture pic;
    int type = -1, depth = 0, lace = 0;
    vector<uint8_t> idat, plte, trns;
    for (size_t p = 8; p + 12 <= d.size();) {
        size_t len = u32(p);
        if (len > d.size() - p - 12) throw damaged();
        string name(d.begin() + p + 4, d.begin() + p + 8);
        auto a = d.begin() + p + 8, b = a + len;
        if (name == "IHDR" && len == 13) {
            pic.w = (int)u32(p + 8);
            pic.h = (int)u32(p + 12);
            depth = a[8]; type = a[9]; lace = a[12];
        } else if (name == "PLTE") plte.assign(a, b);
        else if (name == "tRNS") trns.assign(a, b);
        else if (name == "IDAT") idat.insert(idat.end(), a, b);
        p += len + 12;
    }
    int ch = type == 0 || type == 3 ? 1 : type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 0;
    bool depthOk = depth == 8 || (depth == 16 && type != 3) ||
                   ((depth == 1 || depth == 2 || depth == 4) && (type == 0 || type == 3));
    if (!ch || !depthOk || lace > 1 || pic.w < 1 || pic.h < 1 || pic.w > 4096 || pic.h > 4096)
        throw runtime_error("Unsupported logo PNG (max 4096x4096)");

    // {first x, first y, step x, step y}: 7 Adam7 passes, or one plain pass
    static const int adam7[7][4] = {{0,0,8,8}, {4,0,8,8}, {0,4,4,8}, {2,0,4,4}, {0,2,2,4}, {1,0,2,2}, {0,1,1,2}};
    static const int plain[1][4] = {{0,0,1,1}};
    const int (*pass)[4] = lace ? adam7 : plain;
    int passes = lace ? 7 : 1;
    const size_t bitsPerPixel = (size_t)ch * depth, bpp = max<size_t>(1, bitsPerPixel / 8);
    auto passW = [&](int n) { return (pic.w - pass[n][0] + pass[n][2] - 1) / pass[n][2]; };
    auto passH = [&](int n) { return (pic.h - pass[n][1] + pass[n][3] - 1) / pass[n][3]; };
    size_t expected = 0;
    for (int n = 0; n < passes; n++)
        if (passW(n) > 0 && passH(n) > 0) expected += ((passW(n) * bitsPerPixel + 7) / 8 + 1) * passH(n);
    vector<uint8_t> raw = detail::zlibDecompress(idat, expected);
    if (raw.size() != expected) throw damaged();

    pic.rgba.assign((size_t)pic.w * pic.h * 4, 0);
    size_t at = 0;
    for (int n = 0; n < passes; n++) {
        int pw = passW(n), ph = passH(n);
        if (pw <= 0 || ph <= 0) continue;
        size_t row = (pw * bitsPerPixel + 7) / 8;
        vector<uint8_t> up(row, 0), cur(row, 0);
        for (int y = 0; y < ph; y++) {
            int filter = raw[at++];
            if (filter > 4) throw damaged();
            for (size_t i = 0; i < row; i++) {
                int a = i >= bpp ? cur[i - bpp] : 0, b = up[i], c = i >= bpp ? up[i - bpp] : 0;
                int pred = 0;
                if (filter == 1) pred = a;
                else if (filter == 2) pred = b;
                else if (filter == 3) pred = (a + b) / 2;
                else if (filter == 4) {
                    int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
                    pred = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                }
                cur[i] = (uint8_t)(raw[at++] + pred);
            }
            for (int x = 0; x < pw; x++) {
                auto sample = [&](int k) -> int {  // value at the file's bit depth
                    size_t i = (size_t)x * ch + k;
                    if (depth == 16) return cur[i * 2] << 8 | cur[i * 2 + 1];
                    if (depth == 8) return cur[i];
                    size_t bit = i * depth;
                    return cur[bit / 8] >> (8 - depth - bit % 8) & ((1 << depth) - 1);
                };
                auto to8 = [&](int v) { return (uint8_t)(depth == 16 ? v >> 8 : v * 255 / ((1 << depth) - 1)); };
                auto key = [&](int k) { return trns[k * 2] << 8 | trns[k * 2 + 1]; };  // transparent colour
                uint8_t r, g, b, a = 255;
                if (type == 3) {
                    size_t k = sample(0);
                    if (k * 3 + 2 >= plte.size()) throw damaged();
                    r = plte[k * 3]; g = plte[k * 3 + 1]; b = plte[k * 3 + 2];
                    if (k < trns.size()) a = trns[k];
                } else if (type == 2 || type == 6) {
                    r = to8(sample(0)); g = to8(sample(1)); b = to8(sample(2));
                    if (type == 6) a = to8(sample(3));
                    else if (trns.size() >= 6 && sample(0) == key(0) && sample(1) == key(1) && sample(2) == key(2)) a = 0;
                } else {
                    r = g = b = to8(sample(0));
                    if (type == 4) a = to8(sample(1));
                    else if (trns.size() >= 2 && sample(0) == key(0)) a = 0;
                }
                size_t o = ((size_t)(pass[n][1] + y * pass[n][3]) * pic.w + pass[n][0] + x * pass[n][2]) * 4;
                pic.rgba[o] = r; pic.rgba[o + 1] = g; pic.rgba[o + 2] = b; pic.rgba[o + 3] = a;
            }
            up = cur;
        }
    }
    return pic;
}

// Draws the QR with the given options and returns a PNG file in memory
inline vector<uint8_t> pngBytes(const QrCode& qr, const Options& o, const string& extra = "") {
    if (!scannable(o.fg, o.bg)) throw runtime_error("Colors are too close: use a dark color on a light background");
    Picture pic = o.logoFile.empty() ? o.logoImage : loadPng(o.logoFile);
    bool picture = pic.w > 0 || pic.h > 0;
    if (picture && (pic.w < 1 || pic.h < 1 || pic.rgba.size() != (size_t)pic.w * pic.h * 4))
        throw runtime_error("logoImage size does not match its pixels");
    if ((picture || o.logo) && qr.ecc != HIGH) throw runtime_error("A center logo needs ECC HIGH");
    if (o.logo && !picture && o.name.empty()) throw runtime_error("Letter logo needs a name");
    if (!o.nameFile.empty() && !o.name.empty()) throw runtime_error("Use either name or nameFile, not both");
    detail::Image img = detail::renderQr(qr, o.logo && !picture, o.name, extra);
    Picture label;
    if (!o.nameFile.empty()) label = loadPng(o.nameFile);

    vector<uint8_t> raw;
    const bool color = picture || label.w > 0;
    if (!color) {  // 1 bit per pixel: smallest file
        for (int y = 0; y < img.h; y++) {
            raw.push_back(0);
            for (int x = 0; x < img.w; x += 8) {
                uint8_t v = 0;
                for (int k = 0; k < 8; k++)
                    v = (uint8_t)(v << 1 | (x + k >= img.w || img.px[(size_t)y * img.w + x + k] > 127));
                raw.push_back(v);
            }
        }
    } else {  // full color
        vector<uint8_t> rgb;
        rgb.reserve(img.px.size() * 3);
        for (uint8_t v : img.px) {
            Color c = v > 127 ? o.bg : o.fg;
            rgb.insert(rgb.end(), {c.r, c.g, c.b});
        }
        int dim = img.w;  // the QR area is a square at the top
        int box = dim * 22 / 100, pad = max(3, box / 12);
        int big = max({1, pic.w, pic.h});
        int lw = max(1, box * pic.w / big), lh = max(1, box * pic.h / big);
        int x0 = (dim - lw) / 2, y0 = (dim - lh) / 2;
        if (picture)
        for (int y = y0 - pad; y < y0 + lh + pad; y++)
            for (int x = x0 - pad; x < x0 + lw + pad; x++) {
                uint8_t* t = &rgb[((size_t)y * dim + x) * 3];
                t[0] = o.bg.r; t[1] = o.bg.g; t[2] = o.bg.b;
                if (x < x0 || y < y0 || x >= x0 + lw || y >= y0 + lh) continue;
                const uint8_t* s = &pic.rgba[((size_t)((y - y0) * pic.h / lh) * pic.w + (x - x0) * pic.w / lw) * 4];
                for (int k = 0; k < 3; k++) t[k] = (uint8_t)((s[k] * s[3] + t[k] * (255 - s[3])) / 255);
            }
        if (label.w > 0) {  // strip for the name picture
            double k = min(dim * 0.85 / label.w, dim * 0.15 / label.h);
            int nw = max(1, (int)(label.w * k)), nh = max(1, (int)(label.h * k));
            int top = img.h, left = (dim - nw) / 2;
            img.h += nh + dim / 30;
            rgb.resize((size_t)dim * img.h * 3);
            for (size_t i = (size_t)dim * top * 3; i < rgb.size(); i += 3) {
                rgb[i] = o.bg.r; rgb[i + 1] = o.bg.g; rgb[i + 2] = o.bg.b;
            }
            for (int y = 0; y < nh; y++)
                for (int x = 0; x < nw; x++) {
                    const uint8_t* p = &label.rgba[((size_t)(y * label.h / nh) * label.w + x * label.w / nw) * 4];
                    uint8_t* t = &rgb[((size_t)(top + y) * dim + left + x) * 3];
                    for (int c = 0; c < 3; c++) t[c] = (uint8_t)((p[c] * p[3] + t[c] * (255 - p[3])) / 255);
                }
        }
        for (int y = 0; y < img.h; y++) {
            raw.push_back(0);
            auto a = rgb.begin() + (size_t)y * img.w * 3;
            raw.insert(raw.end(), a, a + (size_t)img.w * 3);
        }
    }

    vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    vector<uint8_t> ihdr;
    detail::be32(ihdr, img.w); detail::be32(ihdr, img.h);
    ihdr.insert(ihdr.end(), {(uint8_t)(color ? 8 : 1), (uint8_t)(color ? 2 : 3), 0, 0, 0});
    detail::pngChunk(out, "IHDR", ihdr);
    if (!color) detail::pngChunk(out, "PLTE", {o.fg.r, o.fg.g, o.fg.b, o.bg.r, o.bg.g, o.bg.b});
    detail::pngChunk(out, "IDAT", detail::zlibCompress(raw));
    detail::pngChunk(out, "IEND", {});
    return out;
}

inline Ecc neededEcc(const Options& o) {
    bool center = o.logo || !o.logoFile.empty() || o.logoImage.w > 0;
    return center ? HIGH : o.ecc;
}

// PNG in memory, for apps. Throws runtime_error with the reason.
inline vector<uint8_t> qrPngBytes(const string& text, const Options& o = Options()) {
    return pngBytes(QrCode(text, neededEcc(o), o.boost), o);
}

inline Result writeFile(const string& file, const vector<uint8_t>& bytes) {
    ofstream f(file, ios::binary);
    if (!f) return {false, "Cannot create file (check folder and permission): " + file};
    f.write((const char*)bytes.data(), bytes.size());
    f.close();
    if (!f) return {false, "Writing failed (storage full?): " + file};
    return {true, ""};
}

inline string hexColor(Color c) {
    const char* h = "0123456789abcdef";
    string r = "#";
    for (int v : {c.r, c.g, c.b}) { r += h[v >> 4]; r += h[v & 15]; }
    return r;
}

inline string svgText(const QrCode& qr, Color fg = BLACK, Color bg = WHITE, int border = 4) {
    if (!scannable(fg, bg)) throw runtime_error("Colors are too close: use a dark color on a light background");
    string dim = to_string(qr.size + border * 2), px = to_string((qr.size + border * 2) * 10);
    string s = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + dim + " " + dim + "\" width=\"" + px +
               "\" height=\"" + px + "\" shape-rendering=\"crispEdges\">\n<rect width=\"100%\" height=\"100%\" fill=\"" +
               hexColor(bg) + "\"/>\n<path fill=\"" + hexColor(fg) + "\" d=\"";
    for (int y = 0; y < qr.size; y++)
        for (int x = 0; x < qr.size; x++)
            if (qr.get(x, y)) s += "M" + to_string(x + border) + "," + to_string(y + border) + "h1v1h-1z";
    return s + "\"/>\n</svg>\n";
}

// One call: .svg if the name ends with ".svg", otherwise PNG
inline Result saveQr(const string& text, const string& file, const Options& o = Options()) {
    try {
        if (file.size() >= 4 && file.compare(file.size() - 4, 4, ".svg") == 0) {
            if (o.logo || !o.name.empty() || !o.nameFile.empty() || !o.logoFile.empty() || o.logoImage.w > 0)
                return {false, "SVG does not support logo or name; use PNG"};
            string s = svgText(QrCode(text, o.ecc, o.boost), o.fg, o.bg);
            return writeFile(file, vector<uint8_t>(s.begin(), s.end()));
        }
        return writeFile(file, qrPngBytes(text, o));
    } catch (const exception& e) {
        return {false, e.what()};
    }
}

inline Result saveQr(const vector<uint8_t>& bytes, const string& file, const Options& o = Options()) {
    return saveQr(string(bytes.begin(), bytes.end()), file, o);
}

// ---------- More content helpers ----------
inline string cleanNumber(const string& n) {
    string r;
    for (char c : n) {
        if (isdigit((unsigned char)c) || (c == '+' && r.empty()) || c == '*' || c == '#') r += c;
        else if (c != ' ' && c != '-' && c != '(' && c != ')') throw runtime_error("Invalid phone number: " + n);
    }
    if (r.empty() || r == "+") throw runtime_error("Phone number is empty");
    return r;
}

inline string urlEncode(const string& t) {
    const char* h = "0123456789ABCDEF";
    string r;
    for (unsigned char c : t) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') r += (char)c;
        else { r += '%'; r += h[c >> 4]; r += h[c & 15]; }
    }
    return r;
}

inline string phoneText(const string& number) {
    string r = "tel:";
    for (char c : cleanNumber(number)) r += c == '#' ? string("%23") : string(1, c);
    return r;
}

inline string smsText(const string& number, const string& message = "") {
    return "SMSTO:" + cleanNumber(number) + ":" + message;
}

inline string emailText(const string& to, const string& subject = "", const string& body = "") {
    auto bad = [&] { return runtime_error("Invalid email address: " + to); };
    size_t at = to.find('@');
    if (at == string::npos || at == 0 || at + 1 == to.size() || to.find('@', at + 1) != string::npos) throw bad();
    for (unsigned char c : to)
        if (c <= ' ' || c == 127 || string("?&,;<>()[]\\\":").find((char)c) != string::npos) throw bad();
    const string domain = to.substr(at + 1);
    if (domain.front() == '.' || domain.back() == '.' || domain.find('.') == string::npos ||
        domain.find("..") != string::npos || domain.find_first_of("#%/") != string::npos) throw bad();
    string r = "mailto:";
    for (char c : to) r += (c == '@' || c == '+') ? string(1, c) : urlEncode(string(1, c));
    char sep = '?';
    if (!subject.empty()) { r += sep + string("subject=") + urlEncode(subject); sep = '&'; }
    if (!body.empty()) r += sep + string("body=") + urlEncode(body);
    return r;
}

inline string locationText(double latitude, double longitude) {
    if (!(latitude >= -90 && latitude <= 90 && longitude >= -180 && longitude <= 180))
        throw runtime_error("Latitude must be -90..90 and longitude -180..180");
    char buf[64];
    snprintf(buf, sizeof buf, "geo:%.6f,%.6f", latitude, longitude);
    return buf;
}

// ========== Micro QR (ISO/IEC 18004), rMQR (ISO/IEC 23941), Frame style QR ==========

// a finished symbol of any shape; quiet = blank margin it needs
struct Symbol {
    int width = 0, height = 0, quiet = 2;
    string version;  // "M1".."M4" or "R7x43".."R17x139"
    vector<uint8_t> dark;
    bool get(int x, int y) const {
        return x >= 0 && y >= 0 && x < width && y < height && dark[y * width + x];
    }
};

// header + data bits using the best modes; false if a mode needed here is not available
// ind = length of the mode indicator, val[] and cc[] are for NUMERIC, ALPHANUMERIC, BYTE (cc 0 = not available)
inline bool compactBits(const string& data, int ind, const int val[3], const int cc[3], vector<int>& bits) {
    const detail::Mode modes[3] = {detail::NUMERIC, detail::ALPHANUMERIC, detail::BYTE};
    const int INF = 1 << 29, n = (int)data.size();
    bits.clear();
    if (n == 0 || n > 400) return false;
    // cost in 1/6 bit; a segment is rounded up to a whole bit when it ends
    vector<array<int, 3>> from(n);
    int cost[3] = {INF, INF, INF};
    for (int i = 0; i < n; i++) {
        char c = data[i];
        const int add[3] = {c >= '0' && c <= '9' ? 20 : INF, detail::alnumValue(c) >= 0 ? 33 : INF, 48};
        int next[3] = {INF, INF, INF};
        for (int j = 0; j < 3; j++) {
            if (!cc[j] || add[j] == INF) continue;
            int head = (ind + cc[j]) * 6;
            if (i == 0) { next[j] = head + add[j]; from[i][j] = j; continue; }
            for (int k = 0; k < 3; k++) {
                if (cost[k] >= INF) continue;
                int v = (j == k ? cost[k] : (cost[k] + 5) / 6 * 6 + head) + add[j];
                if (v < next[j]) { next[j] = v; from[i][j] = k; }
            }
        }
        for (int j = 0; j < 3; j++) cost[j] = next[j];
    }
    int state = 0;
    for (int j = 1; j < 3; j++) if (cost[j] < cost[state]) state = j;
    if (cost[state] >= INF) return false;
    vector<int> chosen(n);
    for (int i = n - 1; i >= 0; i--) { chosen[i] = state; state = from[i][state]; }
    for (int i = 0; i < n;) {
        int m = chosen[i], e = i;
        while (e < n && chosen[e] == m) e++;
        string s = data.substr(i, e - i);
        int len = (int)s.size();
        if (len >= 1 << cc[m]) return false;
        detail::putBits(bits, val[m], ind);
        detail::putBits(bits, len, cc[m]);
        if (modes[m] == detail::NUMERIC)
            for (int k = 0; k < len; k += 3) {
                string g = s.substr(k, 3);
                detail::putBits(bits, stoi(g), (int)g.size() * 3 + 1);
            }
        else if (modes[m] == detail::ALPHANUMERIC) {
            for (int k = 0; k + 1 < len; k += 2) detail::putBits(bits, detail::alnumValue(s[k]) * 45 + detail::alnumValue(s[k + 1]), 11);
            if (len % 2) detail::putBits(bits, detail::alnumValue(s[len - 1]), 6);
        } else
            for (unsigned char ch : s) detail::putBits(bits, ch, 8);
        i = e;
    }
    return true;
}

// terminator + padding up to capacity bits (a final 4-bit codeword stays 0000), packed into bytes
inline vector<uint8_t> padData(vector<int> bits, int capacity, int terminator) {
    for (int i = 0; i < terminator && (int)bits.size() < capacity; i++) bits.push_back(0);
    while (bits.size() % 8 && (int)bits.size() < capacity) bits.push_back(0);
    for (int k = 0; (int)bits.size() + 8 <= capacity; k++) detail::putBits(bits, k % 2 ? 0x11 : 0xEC, 8);
    bits.resize(capacity, 0);
    vector<uint8_t> out((capacity + 7) / 8, 0);
    for (int i = 0; i < capacity; i++)
        if (bits[i]) out[i / 8] |= 0x80 >> (i % 8);
    return out;
}

// ---------- Micro QR ----------
// text -> smallest of M1..M4. M1 is digits only with error detection (pass LOW).
// boost raises ECC when the text still fits. HIGH is not available in Micro QR.
inline Symbol makeMicroQr(const string& text, Ecc level = LOW, bool boost = true) {
    if (level == HIGH) throw runtime_error("Micro QR has no HIGH error correction");
    struct Spec { int ver; Ecc ecc; int dataBits, eccWords; };
    static const Spec spec[8] = {{1, LOW, 20, 2}, {2, LOW, 40, 5}, {2, MEDIUM, 32, 6},
                                 {3, LOW, 84, 6}, {3, MEDIUM, 68, 8},
                                 {4, LOW, 128, 8}, {4, MEDIUM, 112, 10}, {4, QUARTILE, 80, 14}};
    static const int val[3] = {0, 1, 2};
    static const int counts[4][3] = {{3, 0, 0}, {4, 3, 0}, {5, 4, 4}, {6, 5, 5}};
    int pick = -1;
    vector<int> bits, trial;
    for (int i = 0; i < 8 && pick < 0; i++) {
        if (spec[i].ecc < level) continue;
        int v = spec[i].ver;
        if (compactBits(text, v - 1, val, counts[v - 1], trial) && (int)trial.size() <= spec[i].dataBits) {
            pick = i;
            bits = trial;
        }
    }
    if (pick < 0) throw runtime_error("Text does not fit in a Micro QR (max 35 digits, 21 capitals or 15 bytes)");
    if (boost)
        while (pick + 1 < 8 && spec[pick + 1].ver == spec[pick].ver && (int)bits.size() <= spec[pick + 1].dataBits) pick++;
    const Spec s = spec[pick];

    vector<uint8_t> data = padData(bits, s.dataBits, 2 * s.ver + 1);
    vector<uint8_t> check = detail::reedSolomon(data, s.eccWords);
    vector<int> stream;
    for (int i = 0; i < s.dataBits; i++) stream.push_back(data[i / 8] >> (7 - i % 8) & 1);
    for (uint8_t c : check) detail::putBits(stream, c, 8);

    detail::Grid g(9 + 2 * s.ver);
    for (int i = 8; i < g.n; i++) {
        g.reserve(i, 0, !(i & 1));
        g.reserve(0, i, !(i & 1));
    }
    g.rings(3, 3, 4, 0x0B);
    for (int i = 1; i <= 8; i++) { g.reserve(8, i, false); g.reserve(i, 8, false); }

    size_t next = 0;
    bool up = true;
    for (int x = g.n - 1; x > 0; x -= 2, up = !up)
        for (int k = 0; k < 2 * g.n; k++) {
            int y = up ? g.n - 1 - k / 2 : k / 2;
            int at = y * g.n + x - (k & 1);
            if (!g.fixed[at] && next < stream.size()) g.dark[at] = (uint8_t)stream[next++];
        }

    static const int maskId[4] = {1, 4, 6, 7};
    int best = -1, mask = 0;
    for (int m = 0; m < 4; m++) {
        detail::Grid t = g;
        detail::flipMask(t, maskId[m]);
        int right = 0, bottom = 0;
        for (int i = 1; i < t.n; i++) {
            right += t.dark[i * t.n + t.n - 1];
            bottom += t.dark[(t.n - 1) * t.n + i];
        }
        int score = right <= bottom ? right * 16 + bottom : bottom * 16 + right;
        if (score > best) { best = score; mask = m; }
    }
    detail::flipMask(g, maskId[mask]);
    uint32_t v = (uint32_t)pick << 2 | mask;
    uint32_t word = (v << 10 | detail::bchRemainder(v, 0x537, 10)) ^ 0x4445;
    for (int i = 0; i < 8; i++) g.reserve(8, i + 1, word >> i & 1);
    for (int i = 0; i < 8; i++) g.reserve(i + 1, 8, word >> (14 - i) & 1);

    Symbol out;
    out.width = out.height = g.n;
    out.version = "M" + to_string(s.ver);
    out.dark = g.dark;
    return out;
}

// ---------- Rectangular Micro QR (rMQR) ----------
struct RmqrSpec { uint8_t h, w, total, dataM, blocksM, dataH, blocksH, ccNum, ccAlnum, ccByte; };
static const RmqrSpec RMQR[32] = {
    {7,43,13,6,1,3,1,4,3,3}, {7,59,21,12,1,7,1,5,5,4}, {7,77,32,20,1,10,1,6,5,5},
    {7,99,44,28,1,14,1,7,6,5}, {7,139,68,44,1,24,2,7,6,6},
    {9,43,21,12,1,7,1,5,5,4}, {9,59,33,21,1,11,1,6,5,5}, {9,77,49,31,1,17,2,7,6,5},
    {9,99,66,42,1,22,2,7,6,6}, {9,139,99,63,2,33,3,8,7,6},
    {11,27,15,7,1,5,1,4,4,3}, {11,43,31,19,1,11,1,6,5,5}, {11,59,47,31,1,15,2,7,6,5},
    {11,77,67,43,1,23,2,7,6,6}, {11,99,89,57,2,29,2,8,7,6}, {11,139,132,84,2,42,3,8,7,7},
    {13,27,21,12,1,7,1,5,5,4}, {13,43,41,27,1,13,1,6,6,5}, {13,59,60,38,1,20,2,7,6,6},
    {13,77,85,53,2,29,2,7,7,6}, {13,99,113,73,2,35,3,8,7,7}, {13,139,166,106,3,54,4,8,8,7},
    {15,43,51,33,1,15,2,7,6,6}, {15,59,74,48,1,26,2,7,7,6}, {15,77,103,67,2,31,3,8,7,7},
    {15,99,136,88,2,48,4,8,7,7}, {15,139,199,127,3,69,5,9,8,7},
    {17,43,61,39,1,21,2,7,6,6}, {17,59,88,56,2,28,2,8,7,6}, {17,77,122,78,2,38,3,8,7,7},
    {17,99,160,100,3,56,4,8,8,7}, {17,139,232,152,4,76,6,9,8,8},
};

inline vector<int> rmqrAlignColumns(int w) {
    if (w == 43) return {21};
    if (w == 59) return {19, 39};
    if (w == 77) return {25, 51};
    if (w == 99) return {23, 49, 75};
    if (w == 139) return {27, 55, 83, 111};
    return {};
}

// text -> rMQR with the smallest area. level: MEDIUM or HIGH.
// height = 7, 9, 11, 13, 15, 17 fixes the height (0 = any)
inline Symbol makeRmqr(const string& text, Ecc level = MEDIUM, int height = 0, bool boost = true) {
    if (level != MEDIUM && level != HIGH) throw runtime_error("rMQR supports only MEDIUM or HIGH");
    static const int val[3] = {1, 2, 3};
    int pick = -1;
    bool high = level == HIGH;
    vector<int> bits, trial;
    for (int i = 0; i < 32; i++) {
        const RmqrSpec& s = RMQR[i];
        if (height && s.h != height) continue;
        const int cc[3] = {s.ccNum, s.ccAlnum, s.ccByte};
        if (!compactBits(text, 3, val, cc, trial)) continue;
        if (detail::needsUtf8Eci(text)) {  // rMQR ECI indicator 111, then 26
            vector<int> eci;
            detail::putBits(eci, 7, 3);
            detail::putBits(eci, 26, 8);
            trial.insert(trial.begin(), eci.begin(), eci.end());
        }
        if ((int)trial.size() > (high ? s.dataH : s.dataM) * 8) continue;
        if (pick < 0 || s.h * s.w < RMQR[pick].h * RMQR[pick].w) { pick = i; bits = trial; }
    }
    if (pick < 0) throw runtime_error("Text does not fit in rMQR (or the height is not 7/9/11/13/15/17)");
    const RmqrSpec& s = RMQR[pick];
    if (boost && !high && (int)bits.size() <= s.dataH * 8) high = true;
    const int nd = high ? s.dataH : s.dataM, nb = high ? s.blocksH : s.blocksM;
    const int w = s.w, h = s.h, eccLen = (s.total - nd) / nb;

    // split into blocks (longer ones last) and interleave
    vector<uint8_t> data = padData(bits, nd * 8, 3);
    vector<vector<uint8_t>> msg, check;
    size_t at = 0;
    for (int b = 0; b < nb; b++) {
        size_t len = nd / nb + (b >= nb - nd % nb);
        msg.emplace_back(data.begin() + at, data.begin() + at + len);
        at += len;
        check.push_back(detail::reedSolomon(msg.back(), eccLen));
    }
    vector<uint8_t> words;
    for (int col = 0; col <= nd / nb; col++)
        for (const auto& m : msg)
            if (col < (int)m.size()) words.push_back(m[col]);
    for (int col = 0; col < eccLen; col++)
        for (const auto& c : check) words.push_back(c[col]);

    vector<uint8_t> dark(w * h, 0), fixed(w * h, 0);
    auto set = [&](int x, int y, bool v) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        dark[y * w + x] = v;
        fixed[y * w + x] = 1;
    };
    vector<int> cols = rmqrAlignColumns(w);
    for (int x = 0; x < w; x++) { set(x, 0, !(x & 1)); set(x, h - 1, !(x & 1)); }
    vector<int> vertical = cols;
    vertical.push_back(0);
    vertical.push_back(w - 1);
    for (int x : vertical)
        for (int y = 0; y < h; y++) set(x, y, !(y & 1));
    for (int cx : cols)
        for (int cy : {1, h - 2})
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) set(cx + dx, cy + dy, dx || dy);
    // corner marks
    for (int x = 0; x < 3; x++) set(x, h - 1, true);
    if (h >= 11) { set(0, h - 2, true); set(1, h - 2, false); }
    set(w - 1, 0, true); set(w - 2, 0, true); set(w - 1, 1, true); set(w - 2, 1, false);
    // main finder with separator, and the small finder at bottom right
    for (int y = -1; y <= 7; y++)
        for (int x = -1; x <= 7; x++) {
            int d = max(abs(x - 3), abs(y - 3));
            set(x, y, d != 2 && d != 4);
        }
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) set(w - 3 + x, h - 3 + y, max(abs(x), abs(y)) != 1);
    // format information: version + ECC level, BCH(18,6), two copies
    uint32_t v = (uint32_t)pick | (high ? 32u : 0u);
    uint32_t word = v << 12 | detail::bchRemainder(v, 0x1F25, 12);
    uint32_t a = word ^ 0x1FAB2, b = word ^ 0x20A7B;
    for (int i = 0; i < 18; i++) {
        set(8 + i / 5, 1 + i % 5, a >> i & 1);
        if (i < 15) set(w - 8 + i / 5, h - 6 + i % 5, b >> i & 1);
        else set(w - 5 + i - 15, h - 6, b >> i & 1);
    }
    // data: two-module columns from the right, then the single mask
    size_t next = 0;
    bool up = true;
    for (int x = w - 2; x > 0; x -= 2, up = !up)
        for (int k = 0; k < 2 * h; k++) {
            int y = up ? h - 1 - k / 2 : k / 2, cx = x - (k & 1);
            if (fixed[y * w + cx]) continue;
            int bit = next < words.size() * 8 ? words[next / 8] >> (7 - next % 8) & 1 : 0;
            next++;
            dark[y * w + cx] = (uint8_t)(bit ^ detail::maskHit(4, cx, y));
        }

    Symbol out;
    out.width = w;
    out.height = h;
    out.version = "R" + to_string(h) + "x" + to_string(w);
    out.dark = dark;
    return out;
}

// ---------- Output for Symbol ----------
inline vector<uint8_t> symbolPngBytes(const Symbol& s, int scale = 12, Color fg = BLACK, Color bg = WHITE) {
    if (!scannable(fg, bg)) throw runtime_error("Colors are too close: use a dark color on a light background");
    if (scale < 1 || scale > 100) throw runtime_error("Scale must be 1..100");
    const int w = (s.width + 2 * s.quiet) * scale, h = (s.height + 2 * s.quiet) * scale;
    vector<uint8_t> raw;
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        for (int x = 0; x < w; x += 8) {
            uint8_t v = 0;
            for (int k = 0; k < 8; k++)
                v = (uint8_t)(v << 1 | (x + k >= w || !s.get((x + k) / scale - s.quiet, y / scale - s.quiet)));
            raw.push_back(v);
        }
    }
    vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ihdr;
    detail::be32(ihdr, w); detail::be32(ihdr, h);
    ihdr.insert(ihdr.end(), {1, 3, 0, 0, 0});
    detail::pngChunk(out, "IHDR", ihdr);
    detail::pngChunk(out, "PLTE", {fg.r, fg.g, fg.b, bg.r, bg.g, bg.b});
    detail::pngChunk(out, "IDAT", detail::zlibCompress(raw));
    detail::pngChunk(out, "IEND", {});
    return out;
}

inline Result saveSymbol(const Symbol& s, const string& file, int scale = 12, Color fg = BLACK, Color bg = WHITE) {
    try { return writeFile(file, symbolPngBytes(s, scale, fg, bg)); }
    catch (const exception& e) { return {false, e.what()}; }
}

inline void printConsole(const Symbol& s, bool invert) {
    const int q = s.quiet;
    auto on = [&](int x, int y) { return s.get(x, y) != invert; };
    for (int y = -q; y < s.height + q; y += 2) {
        for (int x = -q; x < s.width + q; x++) {
            bool top = on(x, y), bot = y + 1 < s.height + q ? on(x, y + 1) : invert;
            cout << (top && bot ? "\u2588" : top ? "\u2580" : bot ? "\u2584" : " ");
        }
        cout << "\n";
    }
}

// ---------- Frame style QR ----------
// A standard QR (ECC HIGH) with an empty canvas in the middle for a picture.
// This is NOT Denso Wave's proprietary "FrameQR"; ordinary QR scanners read it.
struct FrameOptions {
    int canvasPercent = 30;  // canvas width as % of the QR width, 15..35
    bool circle = false;     // round canvas instead of square
    Color fg = BLACK, bg = WHITE;
    Color frame = BLACK;     // colour of the ring around the canvas
    string pictureFile;      // PNG drawn inside the canvas (optional)
    Picture picture;         // or raw RGBA pixels
    string text;             // short A-Z 0-9 word inside the canvas when there is no picture
};

inline vector<uint8_t> frameQrPngBytes(const string& data, const FrameOptions& o = FrameOptions()) {
    if (!scannable(o.fg, o.bg)) throw runtime_error("Colors are too close: use a dark color on a light background");
    if (o.canvasPercent < 15 || o.canvasPercent > 35) throw runtime_error("canvasPercent must be 15..35");
    QrCode qr(data, HIGH, false, Append(), 5);  // at least version 5, so the hole stays recoverable
    const int quiet = 4, total = qr.size + 2 * quiet;
    const int scale = max(8, 720 / total), dim = total * scale;
    vector<uint8_t> rgb((size_t)dim * dim * 3);
    const int box = qr.size * scale * o.canvasPercent / 100, half = box / 2, mid = dim / 2;
    const int ring = max(2, scale / 2), gap = ring + scale / 2;
    // distance from the centre: square or circle
    auto inside = [&](int x, int y, int r) {
        long long dx = x - mid, dy = y - mid;
        return o.circle ? dx * dx + dy * dy <= (long long)r * r : llabs(dx) <= r && llabs(dy) <= r;
    };
    auto paint = [&](int x, int y, Color c) {
        uint8_t* t = &rgb[((size_t)y * dim + x) * 3];
        t[0] = c.r; t[1] = c.g; t[2] = c.b;
    };
    for (int y = 0; y < dim; y++)
        for (int x = 0; x < dim; x++) {
            Color c = qr.get(x / scale - quiet, y / scale - quiet) ? o.fg : o.bg;
            if (inside(x, y, half)) c = inside(x, y, half - ring) ? o.bg : o.frame;
            paint(x, y, c);
        }
    const int room = o.circle ? (half - gap) * 7 / 10 : half - gap;  // half size for content
    Picture pic = o.pictureFile.empty() ? o.picture : loadPng(o.pictureFile);
    if (pic.w > 0 || pic.h > 0) {
        if (pic.w < 1 || pic.h < 1 || pic.rgba.size() != (size_t)pic.w * pic.h * 4)
            throw runtime_error("picture size does not match its pixels");
        int big = max({1, pic.w, pic.h});
        int pw = max(1, 2 * room * pic.w / big), ph = max(1, 2 * room * pic.h / big);
        for (int y = 0; y < ph; y++)
            for (int x = 0; x < pw; x++) {
                const uint8_t* p = &pic.rgba[((size_t)(y * pic.h / ph) * pic.w + x * pic.w / pw) * 4];
                auto mix = [&](int k, int under) { return (uint8_t)((p[k] * p[3] + under * (255 - p[3])) / 255); };
                paint(mid - pw / 2 + x, mid - ph / 2 + y, {mix(0, o.bg.r), mix(1, o.bg.g), mix(2, o.bg.b)});
            }
    } else if (!o.text.empty()) {
        detail::requireDrawable(o.text, "Canvas text");
        int len = (int)o.text.size(), fs = min(2 * room / (len * 6 - 1), 2 * room / 7);
        if (fs < 1) throw runtime_error("Canvas text is too long");
        detail::Image img;
        img.w = img.h = dim;
        img.px.assign((size_t)dim * dim, 255);
        for (int i = 0; i < len; i++)
            img.drawGlyph(o.text[i], mid - (len * 6 - 1) * fs / 2 + i * 6 * fs, mid - 7 * fs / 2, fs, 0, fs / 6);
        for (int y = 0; y < dim; y++)
            for (int x = 0; x < dim; x++)
                if (!img.px[(size_t)y * dim + x]) paint(x, y, o.frame);
    }
    vector<uint8_t> raw;
    for (int y = 0; y < dim; y++) {
        raw.push_back(0);
        auto a = rgb.begin() + (size_t)y * dim * 3;
        raw.insert(raw.end(), a, a + (size_t)dim * 3);
    }
    vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ihdr;
    detail::be32(ihdr, dim); detail::be32(ihdr, dim);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    detail::pngChunk(out, "IHDR", ihdr);
    detail::pngChunk(out, "IDAT", detail::zlibCompress(raw));
    detail::pngChunk(out, "IEND", {});
    return out;
}

inline Result saveFrameQr(const string& data, const string& file, const FrameOptions& o = FrameOptions()) {
    try { return writeFile(file, frameQrPngBytes(data, o)); }
    catch (const exception& e) { return {false, e.what()}; }
}

}  // namespace hiranqrlib
