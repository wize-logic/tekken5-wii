// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the fighters' secondary bones (hair, cloth), written for the host (ps2/ee_native.hpp): the
// functions the per-fighter dynamics update (0x3006E8) calls most. The list is tekken5_ee_dyn.txt.
//
// Each function keeps the registers of the game's function it stands for (arguments in a0.., the stack pointer as the
// caller has it), so that it can be called from other host code as well; the comment above each says what it reads and
// what it leaves. The vector unit's and the FPU's registers are left as the game's function leaves them.
//
// The vector unit's macro instructions are worked out lane by lane with the host's floats, as the translation does
// them in a build with PS2_FAST_FP (ps2/vu.hpp): a product, a sum, a multiply-add as one sum of the product (one
// rounding of each, the result settled once).

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

[[gnu::always_inline]] inline float f_of(const Reg128 &r, unsigned k) { return from_bits(r.w[k]); }
[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float msub(float acc, float a, float b) { return settled(acc - a * b); }

// The sine table at 0x182B80: 1024 rows of four floats (the sine and the cosine at a step, and their slopes to the
// next), 64 fractions a step.
constexpr std::uint32_t kSines = 0x00182B80u;

}

// 002DD1E0  void rotation(?, Matrix *out (a1), const float angles[3] (a2))   reads gp (the scale at gp-27392 that
// turns an angle into 1/64 steps of the table). The rotation of the three angles a, b, c (sine s, cosine k of each,
// from the table with its slope):
//   row 0 (k3 k2, k2 s3, -s2, 0), row 1 (s2 k3 s1 - s3 k1, s2 s3 s1 + k3 k1, s1 k2, 0),
//   row 2 (s2 k3 k1 + s3 s1, s2 s3 k1 - k3 s1, k1 k2, 0); of row 3 only its w is written (1).
// out must be 16-aligned. Leaves f0-f2 (the three steps as integers), f3, VF1 (xyz 1), VF2, VF3, VF12-VF17 and ACC as
// the game's function; v0, v1, a0, a3, t0, t1 are its temporaries.
std::int32_t t5_dyn_rotation(Cpu &c) {
    const std::uint32_t out = c.r[5].w[0], gp = c.r[28].w[0];
    const std::uint8_t *const k = span(gp - 27392u, 4), *const a = span(c.r[6].w[0], 12);
    std::uint8_t *const o = span(out, 0x40);
    if (!k || !a || !o || (out & 15u)) return -1;
    Vu0Regs &v = c.vu0;
    FpuReg scale;
    scale = load<std::uint32_t>(k);
    // one angle: its step (f), the fraction (lanes x, y of `frac`) and the row of the table
    const auto step = [&](unsigned i, FpuReg &f, Reg128 &frac, Reg128 &row) -> bool {
        FpuReg angle;
        angle = load<std::uint32_t>(a + i * 4u);
        f = fp::ee::mul(c.fcr31, angle, scale);
        f = fp::cvt_w_s(static_cast<std::uint32_t>(f));
        const std::uint32_t n = static_cast<std::uint32_t>(f);
        const std::uint8_t *const r = span(kSines + ((n & 0xFFC0u) >> 2), 16);
        if (!r) return false;
        get128(row, r);
        const std::uint32_t t = fp::from_fixed(static_cast<std::int32_t>(n & 63u), 0);
        frac.w[0] = t, frac.w[1] = t, frac.w[2] = 0u, frac.w[3] = 0u;
        return true;
    };
    FpuReg f0, f1, f2;
    Reg128 v12, v13, v14, v15, v16, v17;
    if (!step(0, f0, v12, v15) || !step(1, f1, v13, v16) || !step(2, f2, v14, v17)) return -1;
    // (sine and cosine: the fraction times the slope, plus the step's own)
    float accx, accy;
    const auto sine_cosine = [&](Reg128 &r, const Reg128 &row) {
        accx = mul(f_of(r, 0), f_of(row, 2));
        accy = mul(f_of(r, 1), f_of(row, 3));
        set_lane(r, 0, madd(accx, f_of(row, 0), 1.0f));
        set_lane(r, 1, madd(accy, f_of(row, 1), 1.0f));
    };
    sine_cosine(v12, v15);
    sine_cosine(v14, v17);
    sine_cosine(v13, v16);
    const float s1 = f_of(v12, 0), k1 = f_of(v12, 1), s2 = f_of(v13, 0), k2 = f_of(v13, 1), s3 = f_of(v14, 0), k3 = f_of(v14, 1);
    Reg128 &v1 = v.vf[1], &v2 = v.vf[2], &v3 = v.vf[3];
    const float one = add(0.0f, 1.0f);
    set_lane(v1, 0, one), set_lane(v1, 1, one), set_lane(v1, 2, one);
    set_lane(v15, 0, mul(s3, k1));
    set_lane(v16, 0, mul(s3, s1));
    set_lane(v15, 1, mul(k3, k1));
    set_lane(v16, 1, mul(k3, s1));
    set_lane(v2, 1, mul(k3, k2));
    set_lane(v17, 1, mul(k2, s3));
    set_lane(v17, 2, sub(0.0f, s2));
    set_lane(v17, 3, mul(1.0f, 0.0f));
    set_lane(v17, 0, add(0.0f, f_of(v2, 1)));
    accx = mul(s2, f_of(v16, 0));
    set_lane(v2, 0, madd(accx, one, f_of(v15, 1)));
    set_lane(v3, 0, mul(s1, k2));
    put128(o, v17);
    accx = mul(s2, f_of(v16, 1));
    set_lane(v17, 0, msub(accx, one, f_of(v15, 0)));
    set_lane(v17, 1, add(0.0f, f_of(v2, 0)));
    set_lane(v17, 2, add(0.0f, f_of(v3, 0)));
    accx = mul(s2, f_of(v15, 0));
    set_lane(v2, 0, msub(accx, one, f_of(v16, 1)));
    set_lane(v3, 1, mul(k1, k2));
    put128(o + 16, v17);
    accx = mul(s2, f_of(v15, 1));
    set_lane(v17, 0, madd(accx, one, f_of(v16, 0)));
    set_lane(v17, 1, add(0.0f, f_of(v2, 0)));
    set_lane(v17, 2, add(0.0f, f_of(v3, 1)));
    store<std::uint32_t>(o + 0x3C, v1.w[0]);
    put128(o + 32, v17);
    v.vf[12] = v12, v.vf[13] = v13, v.vf[14] = v14, v.vf[15] = v15, v.vf[16] = v16, v.vf[17] = v17;
    set_lane(v.acc, 0, accx);
    set_lane(v.acc, 1, accy);
    c.f[0] = f0, c.f[1] = f1, c.f[2] = f2, c.f[3] = scale;
    return 79;
}

// 0032DF50  void push()   reads gp. The world matrix (VF28 to VF31) onto the game's stack of matrices: its top at
// gp-0x3A10 (the matrix goes there, the top on by 0x40), the room left at gp-0x3A08 (one less). v0: the room, v1: the
// top, as the game's function leaves them.
std::int32_t t5_dyn_world_push(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    std::uint8_t *const top = span(gp - 0x3A10u, 4), *const room = span(gp - 0x3A08u, 4);
    if (!top || !room) return -1;
    const std::uint32_t at = load<std::uint32_t>(top);
    std::uint8_t *const m = span(at & ~15u, 64);
    if (!m) return -1;
    for (unsigned i = 0; i < 4; ++i) put128(m + i * 16u, c.vu0.vf[28 + i]);
    const std::uint32_t next = load<std::uint32_t>(top) + 0x40u, left = load<std::uint32_t>(room) - 1u;
    store<std::uint32_t>(top, next);
    store<std::uint32_t>(room, left);
    c.r[2].sd[0] = static_cast<std::int32_t>(left);
    c.r[3].sd[0] = static_cast<std::int32_t>(next);
    return 12;
}

// 0032DF80  void pop()   reads gp. The world matrix back from the top of that stack. v0: the top, v1: the room.
std::int32_t t5_dyn_world_pop(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    std::uint8_t *const top = span(gp - 0x3A10u, 4), *const room = span(gp - 0x3A08u, 4);
    if (!top || !room) return -1;
    const std::uint32_t left = load<std::uint32_t>(room) + 1u, at = load<std::uint32_t>(top) - 0x40u;
    const std::uint8_t *const m = span(at & ~15u, 64);
    if (!m) return -1;
    store<std::uint32_t>(room, left);
    store<std::uint32_t>(top, at);
    for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[28 + i], m + i * 16u);
    c.r[2].sd[0] = static_cast<std::int32_t>(at);
    c.r[3].sd[0] = static_cast<std::int32_t>(left);
    return 12;
}

namespace {

// (four rows of four floats)
struct M4 {
    float m[4][4];
};

inline M4 m4_at(const std::uint8_t *p) {
    M4 r;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) r.m[i][k] = ldf(p + i * 16u + k * 4u);
    return r;
}

inline void put_m4(std::uint8_t *p, const M4 &a) {
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) stf(p + i * 16u + k * 4u, a.m[i][k]);
}

// The vector unit's product of matrices as the game writes it (VMULAX, VMADDAY, VMADDAZ, VMADDW): row i of the result
// is a's rows weighted by b's row i. `acc`: the accumulator as the last row leaves it.
inline M4 product(const M4 &a, const M4 &b, float acc[4]) {
    M4 r;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) {
            float s = mul(a.m[0][k], b.m[i][0]);
            s = madd(s, a.m[1][k], b.m[i][1]);
            s = madd(s, a.m[2][k], b.m[i][2]);
            acc[k] = s;
            r.m[i][k] = madd(s, a.m[3][k], b.m[i][3]);
        }
    return r;
}

inline void to_vf(Reg128 &r, const float f[4]) {
    for (unsigned k = 0; k < 4; ++k) set_lane(r, k, f[k]);
}

}

// 002D6480  void bone(Bone *b)   a0; reads sp (the game's function keeps two matrices in its frame, which is not
// written here). The bone's matrices: R = parent (the matrix b+0x110 points to) times local (b+0xD0); S = the scale
// (b+0x150, +0x154, +0x158, each at least 0; with b+0x120 == 2 the second halved); b+0x10 = R times S; the inverse
// as it was (b+0x50) kept at b+0x90, and b+0x50 = the inverse of R (its rotation turned over, the place taken back)
// with each row times b+0x00. All of it 16-aligned. Leaves f0 (the third scale), f1, f2 (0), the FPU's condition,
// VF4-VF11, VF16, VF21 and ACC as the game's function; at, v0, v1, a0-a3, t0, t1 are its temporaries.
std::int32_t t5_dyn_bone(Cpu &c) {
    const std::uint32_t bone = c.r[4].w[0];
    std::uint8_t *const b = span(bone, 0x160);
    if (!b || (bone & 15u)) return -1;
    const std::uint32_t parent_at = load<std::uint32_t>(b + 0x110);
    const std::uint8_t *const parent = span(parent_at & ~15u, 64);
    if (!parent) return -1;
    Vu0Regs &v = c.vu0;
    float acc[4];
    const M4 r = product(m4_at(parent), m4_at(b + 0xD0), acc);
    // the inverse as it was; its third and fourth words went through v0 (their upper half stays in v0, then VF21)
    const std::uint32_t was2 = load<std::uint32_t>(b + 0x58), was3 = load<std::uint32_t>(b + 0x5C);
    std::memmove(b + 0x90, b + 0x50, 64);
    // the scale: rows (x, 0, 0, 0), (0, y, 0, 0), (0, 0, z, 0), (0, 0, 0, 1), each lane multiplied as the game does
    M4 s{};
    s.m[0][0] = 1.0f, s.m[1][1] = 1.0f, s.m[2][2] = 1.0f, s.m[3][3] = add(0.0f, 1.0f);
    const auto at_least_0 = [&](float x) {
        const bool below = lt(x, 0.0f);
        fpu_compare(c, below);
        return below ? 0.0f : x;
    };
    std::int32_t n = 143;
    const float x = at_least_0(ldf(b + 0x150));
    n += lt(ldf(b + 0x150), 0.0f) ? 1 : 0;
    s.m[0][0] = mul(s.m[0][0], x);
    float y = ldf(b + 0x154);
    if (load<std::uint32_t>(b + 0x120) == 2u) {
        y = mul(y, 0.5f);
        n += 4;
    }
    n += lt(y, 0.0f) ? 1 : 0;
    y = at_least_0(y);
    s.m[1][1] = mul(s.m[1][1], y);
    const float z0 = ldf(b + 0x158);
    n += lt(z0, 0.0f) ? 1 : 0;
    const float z = at_least_0(z0);
    s.m[2][2] = mul(s.m[2][2], z);
    const M4 rs = product(r, s, acc);
    put_m4(b + 0x10, rs);
    // the inverse: the rotation's rows are R's columns, the place -(R3 by them)
    float inv[4][4];
    for (unsigned k = 0; k < 3; ++k) inv[0][k] = r.m[k][0], inv[1][k] = r.m[k][1], inv[2][k] = r.m[k][2];
    inv[0][3] = inv[1][3] = inv[2][3] = 0.0f;
    float acc3[3];
    for (unsigned k = 0; k < 3; ++k) {
        float t = add(0.0f, 0.0f);
        t = msub(t, inv[0][k], r.m[3][0]);
        t = msub(t, inv[1][k], r.m[3][1]);
        acc3[k] = t;
        inv[3][k] = msub(t, inv[2][k], r.m[3][2]);
    }
    inv[3][3] = r.m[3][3];
    const float sc[3] = {ldf(b), ldf(b + 4), ldf(b + 8)};
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 3; ++k) inv[i][k] = mul(inv[i][k], sc[k]);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) stf(b + 0x50 + i * 16u + k * 4u, inv[i][k]);
    // the registers as the game's function leaves them
    for (unsigned i = 0; i < 4; ++i) {
        to_vf(v.vf[4 + i], inv[i]);
        to_vf(v.vf[8 + i], r.m[i]);
    }
    get128(v.vf[16], b);
    set_lane(v.acc, 0, acc3[0]), set_lane(v.acc, 1, acc3[1]), set_lane(v.acc, 2, acc3[2]), set_lane(v.acc, 3, acc[3]);
    v.vf[21].w[0] = bits_of(z);
    v.vf[21].w[1] = (bits_of(z) & 0x80000000u) ? 0xFFFFFFFFu : 0u;
    v.vf[21].w[2] = was2;
    v.vf[21].w[3] = was3;
    c.f[0].v = z;
    c.f[1] = 0u;
    c.f[2] = 0u;
    return n;
}

}
