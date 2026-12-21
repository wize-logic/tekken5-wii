// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the animated effects of the fight (the sparks and flashes of the blows, the round's
// banners): a parameter of an effect's node read from its animation track, the track's value at a time (a key with a
// linear, a stepped or a Hermite curve, the last solved for its time by halving), written for the host
// (ps2/ee_native.hpp). The list is tekken5_ee_hits.txt.
//
// Floats as the translation has them in a build with PS2_FAST_FP: each product, sum and quotient one rounding of the
// host's, settled (tekken5_ee.hpp); a multiply-add of the vector unit a product rounded and then a sum.
//
// The data (from the code that reads it):
//   track (16 bytes): +0x00 the key (0: no key, the value is 0), +0x04 the time it starts, +0x08 the time it ends
//     (below 0: the value is the start time's word as it lies).
//   key: +0x04 flags (1 linear, 2 stepped, 4 Hermite), +0x0C the value at the start, +0x10 the value at the end,
//     +0x18..+0x2C the tangents' parts (time and value of each end's handle).
//   node (an effect's element): +0x64 a pointer to its clock (a word, the frame), +0x80 flags (1: a group whose
//     parameters 9.. are the least of its children's, 2/4: its own, 0x10: one of three nodes at +0xB4.. chosen by
//     +0xC0), +0x88 which of its parameters are animated (a bit each, the table at 0x3BCE88), +0x90 + 4 n parameter
//     n: a float, or the track when animated; +0xB4 the count of children, +0xB8.. the children.
//   child: +0x04 its clock, +0x0C which of its values are animated (the table at 0x3BCEC8), +0x18 + 4 n value n,
//     +0x34 / +0x38 tracks of values 7 / 8 (added to +0x10 / +0x14).

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

[[gnu::always_inline]] inline float rdf(std::uint32_t a) { return from_bits(rd32(a)); }
[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }

constexpr std::uint32_t kBasis = 0x003BCE10u;     // the Hermite basis (four rows, VF28..31 while a curve is solved)
constexpr std::uint32_t kAnimated = 0x003BCE88u;  // a node's parameter n: its bit in +0x88
constexpr std::uint32_t kChildAnimated = 0x003BCEC8u;

// What the curves of one call share: the basis, read once, and whether the vector unit's matrix stack was pushed (the
// game's push leaves VF28..31 in the stack's memory; the native writes them there once, at the end, when nothing can
// decline any more).
struct Curves {
    float basis[16];
    bool have_basis = false;
    bool pushed = false;
};

// 002A99F8 (with 0x32DF50, 0x32E668, 0x32DF80, 0x32E760): the value at t of the cubic with the coefficients p, the
// basis times (t^3, t^2, t, 1) dotted with p.
[[gnu::always_inline]] inline float cubic(const float *m, float t, const float *p) {
    const float t2 = mul(t, t);
    const float t3 = mul(t2, t);
    float b[4];
    for (unsigned i = 0; i < 4; ++i) {
        float acc = mul(m[i], t3);
        acc = add(acc, mul(m[4 + i], t2));
        acc = add(acc, mul(m[8 + i], t));
        b[i] = add(acc, m[12 + i]);
    }
    float sum = mul(b[0], p[0]);
    sum = add(sum, mul(b[1], p[1]));
    sum = add(sum, mul(b[2], p[2]));
    return add(sum, mul(b[3], p[3]));
}

// 002A98D8  float value(Track *track (a0), float t (f12)). False: something is not in the memory (nothing changed).
inline bool curve(Cpu &c, Curves &k, std::uint32_t track, float t, float &out, std::int32_t &n) {
    const std::uint8_t *const tr = span(track, 12);
    if (!tr) return false;
    const std::uint32_t key = load<std::uint32_t>(tr);
    if (!key) {
        out = 0.0f;
        n += 10;
        return true;
    }
    const float end = ldf(tr + 8);
    if (lt(end, 0.0f)) {
        out = ldf(tr + 4);
        n += 16;
        return true;
    }
    const std::uint8_t *const p = span(key, 48);
    if (!p) return false;
    if (le(end, t)) {
        out = ldf(p + 16);
        n += 18;
        return true;
    }
    const float start = ldf(tr + 4);
    if (le(t, start)) {
        out = ldf(p + 12);
        n += 20;
        return true;
    }
    const std::uint32_t flags = load<std::uint32_t>(p + 4);
    if (flags & 1u) {
        const float v0 = ldf(p + 12);
        const float span_t = sub(end, start), into = sub(t, start);
        const float rise = sub(ldf(p + 16), v0);
        out = add(mul(quotient(c, rise, span_t), into), v0);
        n += 34;
        return true;
    }
    if (flags & 2u) {
        out = ldf(p + 12);  // (the end's value only from the end on, which is above)
        n += 28;
        return true;
    }
    if (!(flags & 4u)) {
        out = 0.0f;
        n += 26;
        return true;
    }
    if (!k.have_basis) {
        const std::uint8_t *const m = PS2_RAM + kBasis;
        for (unsigned i = 0; i < 16; ++i) k.basis[i] = ldf(m + i * 4u);
        k.have_basis = true;
    }
    const float a24 = ldf(p + 24), a28 = ldf(p + 28);
    float h1 = mul(a28, ldf(p + 40));
    float v15 = mul(a24, ldf(p + 36));
    float v16 = mul(a28, ldf(p + 44));
    float h0 = mul(a24, ldf(p + 32));
    h1 = mul(h1, 3.0f);
    v15 = mul(v15, 3.0f);
    v16 = mul(v16, 3.0f);
    h0 = mul(h0, 3.0f);
    const float xs[4] = {start, end, h0, h1};
    const float ys[4] = {ldf(p + 12), ldf(p + 16), v15, v16};
    // 0x2A9B38: the time of the curve's x at t, by halving [0, 1] (twelve steps at most, or until within the bounds at
    // gp - 28540 and gp - 28536)
    const std::uint32_t gp = c.r[28].w[0];
    const float below = rdf(gp - 28540u), above = rdf(gp - 28536u);
    float lo = 0.0f, hi = 1.0f, mid;
    n += 47 + 35 + 21 + 13 + 89;
    for (std::int32_t s = 0;; ++s) {
        mid = mul(add(lo, hi), 0.5f);
        const float diff = sub(t, cubic(k.basis, mid, xs));
        n += 107;
        if (s >= 11) break;
        n += 6;
        if (le(0.0f, diff)) {
            if (le(diff, above)) break;
            lo = mid;
            n += 2;
        } else {
            if (le(below, diff)) break;
            hi = mid;
            n += 3;
        }
    }
    out = cubic(k.basis, mid, ys);
    k.pushed = true;
    return true;
}

// The game's push of VF28..31 (0x32DF50) as the memory keeps it. False: the stack is not in the memory.
inline bool pushed_ok(Cpu &c, std::uint8_t *&at) {
    at = span(rd32(c.r[28].w[0] - 0x3A10u) & ~15u, 64);
    return at != nullptr;
}

inline void push_store(Cpu &c, std::uint8_t *at) {
    for (unsigned i = 0; i < 4; ++i) put128(at + i * 16u, c.vu0.vf[28 + i]);
}

// A node's clock: the frame as a float.
[[gnu::always_inline]] inline float clock_of(std::uint32_t clock) { return from_bits(fp::cvt_s_w(rd32(clock))); }

// 002AE160 a node's own parameter `which`: its float, or its track's value at the node's time
inline bool own(Cpu &c, Curves &k, std::uint32_t node, std::int32_t which, float &out, std::int32_t &n) {
    const std::uint32_t at = node + 0x90u + static_cast<std::uint32_t>(which) * 4u;
    if (!(rd32(node + 0x88u) & rd32(kAnimated + static_cast<std::uint32_t>(which) * 4u))) {
        out = rdf(at);
        n += 8 + 16;
        return true;
    }
    n += 17;
    return curve(c, k, rd32(at), clock_of(rd32(node + 0x64u)), out, n);
}

// 002AE160's group: value `which` (9..) of the children, the least of them
inline bool least(Cpu &c, Curves &k, std::uint32_t node, std::int32_t which, float &out, std::int32_t &n) {
    std::int32_t count = static_cast<std::int32_t>(rd32(node + 0xB4u));
    n += 4;
    if (count <= 0) {
        out = 0.0f;
        n += 13;
        return true;
    }
    const std::int32_t j = which - 6;
    const std::uint32_t mask = rd32(kChildAnimated + static_cast<std::uint32_t>(j) * 4u);
    float low = 0.0f;
    n += 9 + 4;
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uint32_t child = rd32(node + 0xB8u + static_cast<std::uint32_t>(i) * 4u);
        float v;
        if (rd32(child + 0x0Cu) & mask) {
            if (j == 7 || j == 8) {
                float u;
                if (!curve(c, k, rd32(child + (j == 7 ? 0x34u : 0x38u)), clock_of(rd32(child + 4u)), u, n)) return false;
                v = add(u, rdf(child + (j == 7 ? 0x10u : 0x14u)));
                n += 12;
            } else {
                if (!curve(c, k, rd32(child + 0x18u + static_cast<std::uint32_t>(j) * 4u), clock_of(rd32(child + 4u)), v, n)) return false;
                n += 11;
            }
            count = static_cast<std::int32_t>(rd32(node + 0xB4u));
        } else if (j == 7) {
            v = add(rdf(child + 0x34u), rdf(child + 0x10u));
            n += 6;
        } else if (j == 8) {
            v = add(rdf(child + 0x38u), rdf(child + 0x14u));
            n += 8;
        } else {
            v = rdf(child + 0x18u + static_cast<std::uint32_t>(j) * 4u);
            n += 5;
        }
        if (i == 0) {
            low = v;
            if (count > 1) n += 9;
        } else {
            n += 7 + 6;
            if (lt(v, low)) {
                low = v;
                ++n;
            }
        }
    }
    out = low;
    n += 2 + 13;
    return true;
}

// 002AE160  float parameter(Node *node (a0), long which (a1))
inline bool parameter(Cpu &c, Curves &k, std::uint32_t node, std::int32_t which, float &out, std::int32_t &n) {
    n += 14;
    for (unsigned hops = 0; hops < 64; ++hops) {
        n += 2;
        if (which < 9) return own(c, k, node, which, out, n);
        const std::uint32_t flags = rd32(node + 0x80u);
        n += 2;
        if (flags & 1u) return least(c, k, node, which, out, n);
        n += 3;
        if (flags & 6u) return own(c, k, node, which, out, n);
        n += 2;
        if (!(flags & 0x10u)) {
            out = 0.0f;
            n += 14;
            return true;
        }
        const std::uint32_t pick = rd32(node + 0xC0u);
        n += 3;
        if (pick > 2u) {
            out = 0.0f;
            n += 2 + 3 + 12;
            return true;
        }
        n += pick == 0u ? 2 : pick == 1u ? 4 : 7;
        node = rd32(node + 0xB4u + pick * 4u);
    }
    return false;
}

}

// 002A98D8  float value(Track *track (a0), float t (f12)): the track's value at t (0x2A9AA8, 0x2A9B38, 0x2A99F8 and
// the vector unit's leaves folded in)
std::int32_t t5_hits_curve(Cpu &c) {
    Curves k;
    float v;
    std::int32_t n = 0;
    if (!curve(c, k, c.r[4].w[0], c.f[12].v, v, n)) return -1;
    if (k.pushed) {
        std::uint8_t *at;
        if (!pushed_ok(c, at)) return -1;
        push_store(c, at);
    }
    c.f[0].v = v;
    return n;
}

// 002AE160  float parameter(Node *node (a0), long which (a1)): an effect node's parameter, animated or not
std::int32_t t5_hits_parameter(Cpu &c) {
    Curves k;
    float v;
    std::int32_t n = 0;
    if (!parameter(c, k, c.r[4].w[0], static_cast<std::int32_t>(c.r[5].w[0]), v, n)) return -1;
    if (k.pushed) {
        std::uint8_t *at;
        if (!pushed_ok(c, at)) return -1;
        push_store(c, at);
    }
    c.f[0].v = v;
    return n;
}

}
