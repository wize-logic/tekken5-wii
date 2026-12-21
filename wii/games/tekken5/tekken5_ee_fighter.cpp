// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): what is left of the fighters' update of every frame and a few leaves of the draw phase,
// written for the host (ps2/ee_native.hpp). The list is tekken5_ee_fighter.txt.
//
// Floats as the translation has them in a build with PS2_FAST_FP: each product, sum and quotient one rounding of the
// host's, settled (tekken5_ee.hpp); a multiply-add of the FPU's accumulator a product rounded and then a sum.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

std::int32_t t5_upd_quat(Cpu &c);
std::int32_t t5_dyn_rotation(Cpu &c);
std::int32_t t5_fighter_apply_channels(Cpu &c);
std::int32_t t5_math_rot_xyz(Cpu &c);
std::int32_t t5_dyn_world_push(Cpu &c);
std::int32_t t5_dyn_world_pop(Cpu &c);
std::int32_t t5_normalize(Cpu &c);
std::int32_t t5_dot3(Cpu &c);
std::int32_t t5_vsub(Cpu &c);
std::int32_t t5_math_vadd(Cpu &c);
std::int32_t t5_fighter_scale3(Cpu &c);
std::int32_t t5_fighter_scale4(Cpu &c);
std::int32_t t5_fighter_cross(Cpu &c);
std::int32_t t5_fighter_pose_bones(Cpu &c);
std::int32_t t5_fighter_pack_turns(Cpu &c);
std::int32_t t5_math_identity(Cpu &c);

namespace {

[[gnu::always_inline]] inline float rdf(std::uint32_t a) { return from_bits(rd32(a)); }
[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }
[[gnu::always_inline]] inline float root(Cpu &c, float a) { return from_bits(fp::ee::sqrt(c.fcr31, bits_of(a))); }
[[gnu::always_inline]] inline float over(Cpu &c, float a, float b) { return from_bits(fp::ee::div(c.fcr31, bits_of(a), bits_of(b))); }
// rsqrt.s: a / sqrt(b)
[[gnu::always_inline]] inline float over_root(Cpu &c, float a, float b) { return from_bits(fp::ee::rsqrt(c.fcr31, bits_of(a), bits_of(b))); }

// --- the models' fade (0x2FBF48 and the leaves it calls) ---------------------------------------------------------
//
// A model set: +0x0E the parts (u16), +0x10 the parts (0x40 bytes each), +0x1C / +0x20 a count (u16) and a list of
// pointers that 0x2FC9F0 walks, +0x24 a second thing (0x2FDD90 is called with it).
// A part: +0x08 its materials (count), +0x0C the materials (24 bytes each: +0x0C a byte that is 0xFF where the fade is
// taken, +0x10 where the fade goes), +0x20 its model (+0x30 or +0x40 its place, +0x50 / +0x54 flags, +0x6C .. +0x78
// near and far distances, +0x7C .. +0x84 the fade by angle, +0x9C a distance), +0x24 a node (+0x08 its matrix),
// +0x28 64 bits of flags, +0x30 the part's own fade.
constexpr std::uint32_t kEye = 0x001AECB0u;   // the camera's place (a quadword)
constexpr std::uint32_t kLook = 0x001AECD0u;  // its direction

// 002FB128  void fade(Part *p (a0), float f (f12)): f between 0 and 1 (gp-27360) into the materials of p that take it.
inline std::int32_t part_fade(Cpu &c, std::uint32_t p, float f) {
    std::int32_t n = 4 + 4 + 2;
    if (lt(f, 0.0f)) f = 0.0f, n += 1;
    if (lt(rdf(c.r[28].w[0] - 27360u), f)) f = 1.0f, n += 2;
    std::int32_t count = static_cast<std::int32_t>(rd32(p + 0x08u));
    if (count <= 0) return n + 2;
    n += 3;
    for (std::int32_t i = 0; i < count;) {
        const std::uint32_t m = rd32(p + 0x0Cu) + static_cast<std::uint32_t>(i) * 24u;
        ++i;
        n += 8 + 3;
        if (rd8(rd32(m + 0x0Cu)) == 0xFFu) {
            wr32(rd32(m + 0x10u), bits_of(f));
            count = static_cast<std::int32_t>(rd32(p + 0x08u));
            n += 3;
        }
    }
    return n + 2;
}

// 002FAD00  float fade_by_angle(Part *p): how far the part's place (its node's +0x20, or the model's +0x30) is seen
// from the camera's direction, turned into a fade by the model's +0x7C, +0x80, +0x84.
inline float angle_fade(Cpu &c, std::uint32_t p, std::int32_t &n) {
    const std::uint32_t node = rd32(p + 0x24u), m = rd32(p + 0x20u);
    std::uint32_t at;
    if (node) at = rd32(node + 0x08u) + 0x20u, n += 6;
    else at = m + 0x30u, n += 4;
    const float f5 = rdf(at), f3 = rdf(at + 8u);
    const float f2 = rdf(kLook), f0 = rdf(kLook + 8u);
    float acc = mul(f0, f0);
    float f1 = madd(acc, f2, f2);
    acc = mul(f3, f3);
    float f4 = madd(acc, f5, f5);
    f4 = mul(f4, f1);
    acc = mul(f0, f3);
    f1 = madd(acc, f2, f5);
    const float cosine = over_root(c, f1, f4);
    float top = rdf(m + 0x84u);
    const float f180 = 180.0f, one = 1.0f;
    f1 = over(c, top, f180);
    float g2 = sub(one, cosine);
    const float bottom = rdf(m + 0x80u);
    top = sub(top, bottom);
    g2 = mul(g2, 0.5f);
    top = over(c, top, f180);
    f1 = sub(one, f1);
    g2 = sub(g2, f1);
    const float least = rdf(m + 0x7Cu);
    n += 38 + 2;
    if (lt(g2, 0.0f)) return n += 2, least;
    n += 6;
    float r = sub(one, least);
    r = mul(r, g2);
    r = over(c, r, top);
    return add(r, least);
}

// The parts' list of 0x2FC9F0 before anything is done: whether any of it would call 0x2FD540 or 0x2FD5A8 (never seen in
// the fight; then the game's code runs), and the instructions 0x2FC9F0 runs.
inline bool list_plain(std::uint32_t set, std::int32_t &n) {
    const std::uint32_t count = rd16(set + 0x1Cu), list = rd32(set + 0x20u);
    n += 11;
    if (!count) return n += 8, true;
    n += 3;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t p = rd32(list + i * 4u), m = rd32(p + 0x20u);
        n += 6;
        if (!m) {
            n += 3;
        } else {
            const std::uint32_t flags = rd32(m + 0x50u);
            if ((flags & 0x500u) && rd32(p + 0x24u)) return false;
            // (a branch-likely and its slot are two instructions whether it is taken or not, as the translation counts)
            n += 3 + ((flags & 0x100u) ? 1 + 3 + 1 : 1) + 2 + ((flags & 0x400u) ? 1 + 2 + 1 : 1) + 2;
        }
    }
    return n += 8, true;
}

// --- the bones' matrices (0x2FE650) ---------------------------------------------------------------------------------

// 16 floats of a matrix from the game's memory (a quadword aligned, as LQC2 has it)
inline void matrix_in(float m[16], std::uint32_t a) {
    a &= ~15u;
    if (const std::uint8_t *const p = span(a, 64)) [[likely]] {
        for (unsigned i = 0; i < 16; ++i) m[i] = ldf(p + i * 4u);
    } else {
        for (unsigned i = 0; i < 16; ++i) m[i] = from_bits(rd32(a + i * 4u));
    }
}

inline void matrix_out(std::uint32_t a, const float m[16]) {
    a &= ~15u;
    if (std::uint8_t *const p = span(a, 64)) [[likely]] {
        for (unsigned i = 0; i < 16; ++i) stf(p + i * 4u, m[i]);
    } else {
        for (unsigned i = 0; i < 16; ++i) wr32(a + i * 4u, bits_of(m[i]));
    }
}

// (four LQ and SQ: the bits as they are)
inline void matrix_copy(std::uint32_t to, std::uint32_t from) {
    to &= ~15u, from &= ~15u;
    std::uint32_t w[16];
    for (unsigned i = 0; i < 16; ++i) w[i] = rd32(from + i * 4u);
    for (unsigned i = 0; i < 16; ++i) wr32(to + i * 4u, w[i]);
}

// out = b * a as VMULAX / VMADDAY / VMADDAZ / VMADDW make it, a's rows in VF8..VF11, b's in VF4..VF7: row j of out is the
// rows of a weighted by the four numbers of row j of b
inline void matrix_product(std::uint32_t out, std::uint32_t a_at, std::uint32_t b_at) {
#if defined(__wii__)
    {
        std::uint8_t *const o = span(out & ~15u, 64);
        const std::uint8_t *const pa = span(a_at & ~15u, 64), *const pb = span(b_at & ~15u, 64);
        if (o && pa && pb) [[likely]] {
            t5_mx_mul_le(o, pa, pb);
            return;
        }
    }
#endif
    float a[16], b[16], r[16];
    matrix_in(a, a_at);
    matrix_in(b, b_at);
    for (unsigned j = 0; j < 4; ++j) {
        const float bx = b[j * 4], by = b[j * 4 + 1], bz = b[j * 4 + 2], bw = b[j * 4 + 3];
        for (unsigned i = 0; i < 4; ++i) {
            float acc = settled(a[i] * bx);
            acc = settled(acc + a[4 + i] * by);
            acc = settled(acc + a[8 + i] * bz);
            r[j * 4 + i] = settled(acc + a[12 + i] * bw);
        }
    }
    matrix_out(out, r);
}

// --- the tables of 0x2421A8 -----------------------------------------------------------------------------------------

// 002416B8  Entry *entry(int kind, int i): the i-th entry (128 bytes) of the kind's table (0..3), or null
inline std::uint32_t kind_entry(std::uint32_t kind, std::uint32_t i, std::int32_t &n) {
    static constexpr std::uint32_t kAt[4] = {0x00163B30u, 0x00164A30u, 0x00164E30u, 0x00165230u};
    static constexpr std::int32_t kRun[4] = {13, 9, 13, 16};
    if (kind < 4u) return n += kRun[kind], kAt[kind] + (i << 7);
    n += static_cast<std::int32_t>(kind) < 0 ? 10 : 13;
    return 0;
}

// 00241760  Record *record(int kind, int i, int j, int k = 0): the records (32 bytes each) of slot j of entry i: from
// the kind's block (gp-0x3658 .. gp-0x364C), the entry's +0x08 on, kind 0: 241 a slot, 1: 95, 2 and 3: 63. Null when
// there is no entry.
inline std::uint32_t kind_record(std::uint32_t gp, std::uint32_t kind, std::uint32_t i, std::uint32_t j, std::int32_t &n) {
    n += 9;
    const std::uint32_t e = kind_entry(kind, i, n);
    n += 3;
    if (!e) return n += 6, 0u;
    const std::uint32_t first = rd32(e + 0x08u);
    static constexpr std::uint32_t kStep[4] = {241u, 95u, 63u, 63u};
    static constexpr std::uint32_t kBlock[4] = {0x3658u, 0x3654u, 0x3650u, 0x364Cu};
    static constexpr std::int32_t kRun[4] = {4 + 2 + 2 + 5 + 4, 4 + 5 + 1 + 4, 4 + 3 + 2 + 2 + 1 + 4, 4 + 3 + 2 + 3 + 2 + 1 + 4};
    n += kRun[kind] + 6;
    return rd32(gp - kBlock[kind]) + ((kStep[kind] * j + first) << 5);
}

// --- a rotation as a quaternion, packed (0x25C6D8, 0x262C78) ----------------------------------------------------------

struct Quat {
    float x, y, z, w;
};

// 0025C6D8  void quat_of(Quat *out, const Matrix *m): the rotation of m as a quaternion: the roots of the four squares
// from the diagonal, signs from the sums of the other terms by which of x, y, z is largest. (F0..F15 as it leaves them
// are not kept.)
inline Quat quat_of(Cpu &c, const float m[16], std::int32_t &n) {
    const float one = 1.0f, quarter = 0.25f;
    float f2 = sub(one, m[0]);
    float f0 = add(m[0], one);
    float f1 = sub(f2, m[5]);
    f0 = sub(f0, m[5]);
    f2 = add(f2, m[5]);
    f1 = add(f1, m[10]);
    f0 = sub(f0, m[10]);
    f2 = sub(f2, m[10]);
    const float zz = mul(f1, quarter), xx = mul(f0, quarter), yy = mul(f2, quarter);
    Quat q;
    q.x = root(c, xx);
    q.y = root(c, yy);
    q.z = root(c, zz);
    float left = sub(one, xx);
    left = sub(left, yy);
    left = sub(left, zz);
    q.w = root(c, left);
    const float d15 = sub(m[4], m[1]), s2 = add(m[1], m[4]), d14 = sub(m[9], m[6]), d13 = sub(m[2], m[8]);
    const float s4 = add(m[6], m[9]), s1 = add(m[8], m[2]);
    n += 47;
    float sign_w;
    const auto flip = [](float &v) { v = neg(v); };
    if (lt(yy, xx) && lt(zz, xx)) {
        if (lt(s2, 0.0f)) flip(q.y);
        if (lt(s1, 0.0f)) flip(q.z);
        sign_w = d14;
        n += 3 + 4 + 3 + 3;
    } else if (!lt(yy, xx) && lt(zz, yy)) {
        if (lt(s4, 0.0f)) flip(q.z);
        if (lt(s2, 0.0f)) flip(q.x);
        sign_w = d13;
        n += 3 + 4 + 3 + 3;
    } else {
        if (lt(s1, 0.0f)) flip(q.x);
        if (lt(s4, 0.0f)) flip(q.y);
        sign_w = d15;
        n += 3 + 4 + 3 + 1;
    }
    if (lt(sign_w, 0.0f)) flip(q.w);
    n += 2 + 5;
    return q;
}

// 00262A68  void half(u16 *out, float f): f in 16 bits: its sign, five bits of exponent (from 2^-15; below that zero,
// above it the largest) and the ten upper bits of its mantissa
inline std::uint16_t half_of(float f, std::int32_t &n) {
    const std::uint32_t v = bits_of(f);
    std::int32_t e = static_cast<std::int32_t>((v >> 23) & 0xFFu) - 0x70;
    std::uint32_t mantissa = (v >> 13) & 0x3FFu;
    const std::uint32_t sign = (v >> 31) << 15;
    n += 13;
    if (e < 0) e = 0, mantissa = 0, n += 3 + 6;
    else if (e >= 32) e = 31, mantissa = 0x3FFu, n += 2 + 2 + 6;
    else n += 2 + 5;
    return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(e) << 10 | mantissa);
}

}

// 002FBF48  void set_fade(ModelSet *s)   a0; reads sp, gp. For each part of s with a model that is not hidden (bit 36
// of +0x28): the part's fade (+0x30), or (bit 32 clear) it times the model's fade by distance: by angle (0x2FAD00,
// flag 8 of +0x54), by 0x2FB278 (flag 0x10) or 0x2FAF68 (flag 0x40; these two are the game's code, never seen) while
// the distance at +0x9C is beyond gp-27352, then by how far the camera is between the model's near and far distances
// (flags 1, 2: fading in, out); given to 0x2FB128. Before: 0x2FC9F0 (its walk is checked here and costs nothing in
// the fight) and 0x2FDD90 with +0x24 (the game's code).
std::int32_t t5_fighter_set_fade(Cpu &c) {
    const std::uint32_t s = c.r[4].w[0], gp = c.r[28].w[0];
    // (a branch-likely and its slot are two instructions whether it is taken or not, as the translation counts)
    std::int32_t n = 13;
    if (!span(s, 0x28)) return -1;
    std::uint32_t parts = rd32(s + 0x10u);
    if (!parts) return n + 9;
    n += 2;
    if (!list_plain(s, n)) return -1;
    n += 3;
    if (const std::uint32_t other = rd32(s + 0x24u)) {
        c.r[4].sd[0] = static_cast<std::int32_t>(other);
        n += 2 + guest(c, 0x002FDD90u, 0x40u) + 1;
    }
    const std::uint32_t count = rd16(s + 0x0Eu);
    n += 3;
    parts = rd32(s + 0x10u);
    if (!count) return n + 10;
    n += 4;
    const float limit = rdf(gp - 27352u);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t p = parts + i * 0x40u;
        const std::uint32_t m = rd32(p + 0x20u);
        n += 5;
        if (!m) {
            n += 3;
            continue;
        }
        const std::uint32_t high = rd32(p + 0x2Cu);
        n += 6;
        if (high & 0x10u) {
            n += 3;
            continue;
        }
        n += 4;
        if (high & 1u) {
            n += 3 + 2 + 3;
            n += part_fade(c, p, rdf(p + 0x30u));
            continue;
        }
        float f0 = rdf(m + 0x9Cu);
        n += 3;
        if (lt(limit, f0)) {
            n += 4;
            if (rd32(m + 0x54u) & 8u) {
                n += 2 + 1;
                f0 = angle_fade(c, p, n);
            }
        }
        n += 2;
        if (lt(limit, f0)) {
            n += 5;
            if (rd32(rd32(p + 0x20u) + 0x54u) & 0x10u) {
                c.r[4].sd[0] = static_cast<std::int32_t>(p);
                n += 2 + guest(c, 0x002FB278u, 0x40u);
                f0 = c.f[0].v;
            }
        }
        n += 3;
        float f = f0;
        if (!lt(limit, f0)) {
        } else {
            n += 5;
            if (rd32(rd32(p + 0x20u) + 0x54u) & 0x40u) {
                c.r[4].sd[0] = static_cast<std::int32_t>(p);
                n += 2 + guest(c, 0x002FAF68u, 0x40u) + 1;
                f0 = c.f[0].v;
                f = f0;
            }
            n += 2;
            if (!lt(limit, f0)) {
            } else {
                const std::uint32_t mm = rd32(p + 0x20u), how = rd32(mm + 0x54u) & 3u;
                n += 5;
                if (how == 1u || how == 2u) {
                    n += how == 1u ? 2 : 5;
                    const std::uint32_t node = rd32(p + 0x24u);
                    std::uint32_t at;
                    if (node) at = rd32(node + 0x08u) + 0x30u, n += 5;
                    else at = mm + 0x40u, n += 3;
                    at &= ~15u;
                    const float dx = sub(rdf(at), rdf(kEye)), dy = sub(rdf(at + 4u), rdf(kEye + 4u)), dz = sub(rdf(at + 8u), rdf(kEye + 8u));
                    float d = mul(dx, dx);
                    d = add(d, mul(dy, dy));
                    d = add(d, mul(dz, dz));
                    const float dist = root(c, d);
                    const bool far = (rd32(mm + 0x54u) & 4u) != 0;
                    float a, b;  // f0, f1
                    if (how == 1u) {
                        n += 13;
                        if (!far) {
                            a = rdf(mm + 0x6Cu), b = rdf(mm + 0x70u), n += 2;
                        } else {
                            a = rdf(mm + 0x70u);
                            n += 4;
                            if (!le(a, dist)) a = rdf(mm + 0x6Cu), b = rdf(mm + 0x70u), n += 2;
                            else a = rdf(mm + 0x78u), b = rdf(mm + 0x74u), n += 3;
                        }
                    } else {
                        n += 13;
                        a = rdf(mm + 0x70u);
                        if (!far) {
                            b = rdf(mm + 0x6Cu), n += 1;
                        } else {
                            n += 3;
                            if (!le(a, dist)) b = rdf(mm + 0x6Cu);
                            else a = rdf(mm + 0x74u), b = rdf(mm + 0x78u), n += 3;
                        }
                    }
                    b = sub(b, a);
                    a = sub(dist, a);
                    n += 4;
                    if (lt(b, 0.0f)) b = neg(b), a = neg(a), n += 2;
                    n += 5;
                    if (!le(a, b)) f = 1.0f;
                    else f = over(c, a, b), n += 4;
                    n += 1;
                } else {
                    // (0: nothing more; 3: nothing either)
                    n += how == 0u ? 1 : 2 + 3 + 2;
                    f = f0;
                }
            }
        }
        n += 3 + 1 + 3;
        n += part_fade(c, p, mul(f, rdf(p + 0x30u)));
    }
    return n + 10;
}

// 002FE650  void bones(Model *m, const Matrix *root)   a0, a1. Each bone's matrix in the world: its parent's times its
// own, the first one's root times its own (or its own when root is null). The bones: m + 0x34 (0x30 bytes each),
// m + 0x30 of them; a bone with bit 0 of +0x04 is left as it is. With m + 0x64 negative the matrices are offsets
// (+0x10 its own, +0x14 the world's) from the word at 0x3AFB00, else pointers (+0x08, +0x0C; a bone whose parent,
// +0x20, is m itself is left as well).
std::int32_t t5_fighter_bones(Cpu &c) {
    const std::uint32_t m = c.r[4].w[0], root = c.r[5].w[0];
    if (!span(m, 0x68)) return -1;
    const std::uint32_t base = rd32(0x003AFB00u);
    std::int32_t n = 6;
    std::uint32_t bone = rd32(m + 0x34u);
    if (static_cast<std::int32_t>(rd32(m + 0x64u)) < 0) {
        n += 2;
        if (root) matrix_product(rd32(bone + 0x14u) + base, root, rd32(bone + 0x10u) + base), n += 34;
        else matrix_copy(rd32(bone + 0x14u) + base, rd32(bone + 0x10u) + base), n += 12 + 1;
    } else {
        n += 2;
        if (root) matrix_product(rd32(bone + 0x0Cu), root, rd32(bone + 0x08u)), n += 32;
        else matrix_copy(rd32(bone + 0x0Cu), rd32(bone + 0x08u)), n += 9 + 1;
    }
    n += 2;
    bone += 0x30u;
    const bool offsets = static_cast<std::int32_t>(rd32(m + 0x64u)) < 0;
    std::int32_t left = static_cast<std::int32_t>(rd32(m + 0x30u)) - 1;
    n += 4;
    if (left <= 0) return n + 2;
    for (; left > 0; --left, bone += 0x30u) {
        if (offsets) {
            n += 4;
            if (rd32(bone + 0x04u) & 1u) {
                n += 2;
                continue;
            }
            const std::uint32_t parent = rd32(bone + 0x20u);
            matrix_product(rd32(bone + 0x14u) + base, rd32(parent + 0x14u) + base, rd32(bone + 0x10u) + base);
            n += 36 + 2;
        } else {
            n += 6;
            if (rd32(bone + 0x04u) & 1u) {
                n += 2;
                continue;
            }
            const std::uint32_t parent = rd32(bone + 0x20u);
            n += 3;
            if (parent == m) {
                n += 2;
                continue;
            }
            matrix_product(rd32(bone + 0x0Cu), rd32(parent + 0x0Cu), rd32(bone + 0x08u));
            n += 32 + 2;
        }
    }
    return n + 2;
}

// 002FEA78  void skin(Model *m)   a0. With m + 0x64 not negative (0x2FEAB0): m + 0x30 matrices (64 bytes each) at
// m + 0x48 made the products of those at m + 0x44 and m + 0x40 (out = b * a as 0x2FE650 has it, a from +0x40). With
// it negative the game's code runs (0x2FF0D8, not seen in the fight).
std::int32_t t5_fighter_skin(Cpu &c) {
    const std::uint32_t m = c.r[4].w[0];
    if (!span(m, 0x68) || static_cast<std::int32_t>(rd32(m + 0x64u)) < 0) return -1;
    const std::int32_t count = static_cast<std::int32_t>(rd32(m + 0x30u));
    std::uint32_t a = rd32(m + 0x40u), b = rd32(m + 0x44u), out = rd32(m + 0x48u);
    std::int32_t n = 5 + 2 + 6;
    for (std::int32_t i = 0; i < count; ++i, a += 0x40u, b += 0x40u, out += 0x40u) {
        matrix_product(out, a, b);
        n += 34;
    }
    return n + 2 + 3;
}

// 002421A8  void drop_unflagged(Thing *t)   a0; reads gp. For each entry of the table of t's kind (+0x50; 0x470710 + 16
// kind: +0 the entries, +8 the slots of each) and each slot whose halfword (entry + 0x10, an array) is not negative:
// unless one of the slot's records (entry + 0x04 of them, 0x241760) has bit 1 of its first word, the halfword is set
// to -1.
std::int32_t t5_fighter_drop_unflagged(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    const std::uint32_t kind = rd32(c.r[4].w[0] + 0x50u);
    const std::uint32_t table = 0x00470710u + (kind << 4);
    std::int32_t n = 16;
    if (static_cast<std::int32_t>(rd32(table)) <= 0) return n + 9;
    n += 2;
    for (std::uint32_t i = 0;;) {
        n += 2;
        const std::uint32_t e = kind_entry(kind, i, n);
        n += 4;
        std::int32_t slots = static_cast<std::int32_t>(rd32(table + 8u));
        if (slots > 0) {
            n += 2;
            for (std::int32_t j = 0;;) {
                const std::uint32_t marks = rd32(e + 0x10u);
                std::int32_t mark;
                if (!marks) mark = -1, n += 3;
                else mark = static_cast<std::int16_t>(rd16(marks + static_cast<std::uint32_t>(j) * 2u)), n += 5;
                n += 2;
                if (mark >= 0) {
                    n += 4;
                    std::uint32_t r = kind_record(gp, kind, i, static_cast<std::uint32_t>(j), n);
                    n += 3;
                    if (!r) {
                    } else {
                        const std::int32_t count = static_cast<std::int32_t>(rd32(e + 0x04u));
                        bool flagged = false;
                        n += 4;
                        if (count > 0) {
                            n += 2;
                            for (std::int32_t k = 0;;) {
                                n += 5;
                                if (rd32(r) & 2u) {
                                    flagged = true;
                                    n += 1;
                                    break;
                                }
                                n += 3;
                                if (++k >= count) break;
                                r += 0x20u;
                                n += 1;
                            }
                        }
                        n += 2;
                        if (flagged) {
                        } else {
                            n += 3;
                            if (const std::uint32_t at = rd32(e + 0x10u)) {
                                const std::uint32_t a = at + static_cast<std::uint32_t>(j) * 2u;
                                if (std::uint8_t *const q = span(a, 2)) store<std::uint16_t>(q, 0xFFFFu);
                                else st16(a, 0xFFFFu);
                                n += 2;
                            }
                            n += 1;
                        }
                    }
                    slots = static_cast<std::int32_t>(rd32(table + 8u));
                }
                n += 4;
                if (++j >= slots) break;
            }
        }
        n += 5;
        if (static_cast<std::int32_t>(++i) >= static_cast<std::int32_t>(rd32(table))) break;
    }
    return n + 9;
}

// 0025C6D8  void quat_of(Quat *out (a0), const Matrix *m (a1))
std::int32_t t5_fighter_quat_of(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0], 16);
    const std::uint8_t *const pm = span(c.r[5].w[0], 44);
    if (!o || !pm) return -1;
    float m[16];
    for (unsigned i = 0; i < 11; ++i) m[i] = ldf(pm + i * 4u);
    std::int32_t n = 0;
    const Quat q = quat_of(c, m, n);
    stf(o + 12, q.w);
    stf(o, q.x);
    stf(o + 4, q.y);
    stf(o + 8, q.z);
    return n;
}

// 00262C78  void pack_turns(Packed *out (a0), Fighter *f (a1)): the rotations of the fighter's 22 bones (the matrices
// from f + 0x894 -> +0x1C on, 0x90 bytes apart) as quaternions of four halfwords each (0x262B18, 0x262A68) into
// out + 4 + 176 * (f + 0x12, a halfword) on, eight bytes a bone.
std::int32_t t5_fighter_pack_turns(Cpu &c) {
    const std::uint32_t out = c.r[4].w[0], f = c.r[5].w[0];
    if (!span(f, 0x898)) return -1;
    std::uint32_t at = rd32(rd32(f + 0x894u) + 0x1Cu);
    if (!span(at, 21u * 0x90u + 44u)) return -1;
    std::int32_t n = 12;
    for (std::uint32_t i = 0; i < 22u; ++i, at += 0x90u) {
        const std::uint8_t *const pm = span(at, 44);
        float m[16];
        for (unsigned k = 0; k < 11; ++k) m[k] = ldf(pm + k * 4u);
        n += 2;
        const Quat q = quat_of(c, m, n);
        const std::int32_t slot = static_cast<std::int16_t>(rd16(f + 0x12u));
        const std::uint32_t to = out + static_cast<std::uint32_t>(slot) * 176u + 4u + i * 8u;
        n += 14;
        const float v[4] = {q.x, q.y, q.z, q.w};
        n += 10;
        for (unsigned k = 0; k < 4; ++k) {
            const std::uint16_t h = half_of(v[k], n);
            const std::uint32_t a = to + k * 2u;
            if (std::uint8_t *const p = span(a, 2)) store<std::uint16_t>(p, h);
            else st16(a, h);
            n += 6 + 3;
        }
        n += 6 + 3;
    }
    // (the last quaternion's w was the last float given on, in F12)
    return n + 7;
}

// 0025FAC8  void apply_channels(int n (a0), const u16 *kinds (a1), Bone *bones (a2), const int *ids (a3),
// const Vector *values (t0), float scale (f12))   reads sp, gp. For each of the n channels with a bone (ids[i], 0x90
// bytes a bone from `bones`): by kinds[i] - 1 (the table at 0x4726B0): 0..2 one of the bone matrix's first three rows
// times that number of the value times gp-29720 + 4 kind, 3 all three (by gp-29708, -29704, -29700), 4..7 the matrix
// of the value as a quaternion (0x25C210), 8..11 and 16..19 the last row the value times the scale with w = 1, 12..15
// nothing.
std::int32_t t5_fighter_apply_channels(Cpu &c) {
    const std::int32_t count = static_cast<std::int32_t>(c.r[4].w[0]);
    const std::uint32_t kinds = c.r[5].w[0], bones = c.r[6].w[0], ids = c.r[7].w[0], gp = c.r[28].w[0];
    std::uint32_t value = c.r[8].w[0];
    const float scale = c.f[12].v;
    if (rd32(0x004726B0u) != 0x0025FB68u || rd32(0x004726B0u + 16u) != 0x0025FC70u || rd32(0x004726B0u + 32u) != 0x0025FC88u ||
        rd32(0x004726B0u + 48u) != 0x0025FCB0u || rd32(0x004726B0u + 64u) != 0x0025FC88u)
        return -1;
    std::int32_t n = 17;
    if (count <= 0) return n + 10;
    n += 1;
    // (VF16 times VF1.x: a row of the bone's matrix by a number)
    const auto scale_row = [](std::uint32_t at, float by) {
        at &= ~15u;
        std::uint8_t *const p = span(at, 16);
        float v[4];
        for (unsigned k = 0; k < 4; ++k) v[k] = p ? ldf(p + k * 4u) : from_bits(rd32(at + k * 4u));
        for (unsigned k = 0; k < 4; ++k) v[k] = mul(v[k], by);
        for (unsigned k = 0; k < 4; ++k) {
            if (p) stf(p + k * 4u, v[k]);
            else wr32(at + k * 4u, bits_of(v[k]));
        }
    };
    for (std::int32_t i = 0; i < count; ++i, value += 16u) {
        const std::uint32_t id = rd32(ids + static_cast<std::uint32_t>(i) * 4u);
        n += 5;
        if (!id) {
            n += 1 + 3;
            continue;
        }
        const std::uint32_t bone = bones + id * 0x90u;
        const std::uint32_t kind = rd16(kinds + static_cast<std::uint32_t>(i) * 2u) - 1u;
        n += 10;
        if (kind >= 20u) {
            n += 3;
            continue;
        }
        n += 6;
        if (kind < 3u) {
            scale_row(bone + kind * 16u, mul(rdf(value + kind * 4u), rdf(gp - 29720u + kind * 4u)));
            n += 11 + 3;
        } else if (kind == 3u) {
            scale_row(bone, mul(rdf(value), rdf(gp - 29708u)));
            scale_row(bone + 16u, mul(rdf(value + 4u), rdf(gp - 29704u)));
            scale_row(bone + 32u, mul(rdf(value + 8u), rdf(gp - 29700u)));
            n += 29 + 3;
        } else if (kind < 8u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(bone);
            c.r[5].sd[0] = static_cast<std::int32_t>(value);
            const std::int32_t took = t5_upd_quat(c);
            n += 3 + (took >= 0 ? took : guest(c, 0x0025C210u, 0x40u)) + 2 + 3;
        } else if (kind >= 12u && kind < 16u) {
            n += 1 + 3;
        } else {
            const std::uint32_t at = value & ~15u, to = bone + 0x30u;
            float v[4];
            for (unsigned k = 0; k < 4; ++k) v[k] = mul(rdf(at + k * 4u), scale);
            for (unsigned k = 0; k < 4; ++k) wr32((to & ~15u) + k * 4u, bits_of(v[k]));
            wr32(bone + 0x3Cu, 0x3F800000u);
            n += 10 + 1 + 3;
        }
    }
    return n + 10;
}

// --- the vector library's small leaves the fighters' update calls most ------------------------------------------------

// 00211EB0  void scale3(Vector *out, const Vector *v, float f): x, y, z of v times f, w as it is
std::int32_t t5_fighter_scale3(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *const v = span(c.r[5].w[0] & ~15u, 16);
    if (!o || !v) return -1;
    const float f = c.f[12].v;
    const float x = mul(ldf(v), f), y = mul(ldf(v + 4), f), z = mul(ldf(v + 8), f);
    const std::uint32_t w = load<std::uint32_t>(v + 12);
    stf(o, x), stf(o + 4, y), stf(o + 8, z);
    store<std::uint32_t>(o + 12, w);
    // (v0 the number's bits, VF1 all of v0, VF16 the result)
    c.r[2].sd[0] = static_cast<std::int32_t>(bits_of(f));
    c.vu0.vf[1] = c.r[2];
    c.vu0.vf[16].w[0] = bits_of(x), c.vu0.vf[16].w[1] = bits_of(y), c.vu0.vf[16].w[2] = bits_of(z), c.vu0.vf[16].w[3] = w;
    return 6;
}

// 00211E90  void scale4(Vector *out, const Vector *v, float f): the four of v times f
std::int32_t t5_fighter_scale4(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *const v = span(c.r[5].w[0] & ~15u, 16);
    if (!o || !v) return -1;
    const float f = c.f[12].v;
    const float x = mul(ldf(v), f), y = mul(ldf(v + 4), f), z = mul(ldf(v + 8), f), w = mul(ldf(v + 12), f);
    stf(o, x), stf(o + 4, y), stf(o + 8, z), stf(o + 12, w);
    c.r[2].sd[0] = static_cast<std::int32_t>(bits_of(f));
    c.vu0.vf[1] = c.r[2];
    c.vu0.vf[16].w[0] = bits_of(x), c.vu0.vf[16].w[1] = bits_of(y), c.vu0.vf[16].w[2] = bits_of(z), c.vu0.vf[16].w[3] = bits_of(w);
    return 6;
}

// 00212030  void cross(Vector *out, const Vector *a, const Vector *b): a x b (VOPMULA, VOPMSUB), w a's
std::int32_t t5_fighter_cross(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *const pa = span(c.r[5].w[0] & ~15u, 16), *const pb = span(c.r[6].w[0] & ~15u, 16);
    if (!o || !pa || !pb) return -1;
    const Vec a = vec_at(pa), b = vec_at(pb);
    const std::uint32_t w = load<std::uint32_t>(pa + 12);
    const float ax = mul(a.y, b.z), ay = mul(a.z, b.x), az = mul(a.x, b.y);
    const float x = sub(ax, mul(b.y, a.z));
    const float y = sub(ay, mul(b.z, a.x));
    const float z = sub(az, mul(b.x, a.y));
    // (VF16 the result, VF17 b, ACC's x, y, z the first products)
    get128(c.vu0.vf[17], pb);
    c.vu0.acc.w[0] = bits_of(ax), c.vu0.acc.w[1] = bits_of(ay), c.vu0.acc.w[2] = bits_of(az);
    stf(o, x), stf(o + 4, y), stf(o + 8, z);
    store<std::uint32_t>(o + 12, w);
    c.vu0.vf[16].w[0] = bits_of(x), c.vu0.vf[16].w[1] = bits_of(y), c.vu0.vf[16].w[2] = bits_of(z), c.vu0.vf[16].w[3] = w;
    return 6;
}

// 002126B8  void copy_matrix(Matrix *out, const Matrix *m): four quadwords, one after the other
std::int32_t t5_fighter_copy_matrix(Cpu &c) {
    const std::uint32_t to = c.r[4].w[0] & ~15u, from = c.r[5].w[0] & ~15u;
    std::uint8_t *const o = span(to, 64);
    const std::uint8_t *const m = span(from, 64);
    if (!o || !m) return -1;
    for (unsigned i = 0; i < 4; ++i) copy16(o + i * 16u, m + i * 16u);
    return 9;
}

// 0025E1A0  void pose_bones(Fighter *f)   a0; reads sp, gp. Bones 0x51..0x6A of the fighter's model (f + 0x894: +0x1C
// the bones, 0x90 bytes each; +0x30 their angles and +0x34 their places, 12 bytes each): the rotation of the angles
// (0x2DD1E0) and the place in the last row. Then, when the motion (f + 0x818, or +0x81C with bit 14 of the halfword at
// f + 0x824) is one of 0x26 channels: their values (38 quadwords in the frame) from the model's +0x40 when the motion,
// its frame and its time are those kept for the fighter at 0x16E740 + 8 (f + 0x12), else from the motion (0x25DF50
// for the first nine frames of a motion of kind 0, else 0x25CB90, which may say to stop); blended towards the model's
// +0x40 (0x25F990), the motion's state kept, and the channels given to the bones (0x25FAC8 with the table at 0x4725D0).
// With f + 0x42 0x4D or 0x4E bones 0x56, 0x57 again from their angles. The game's code for 0x25DF50, 0x25CB90, 0x25F990.
std::int32_t t5_fighter_pose_bones(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], gp = c.r[28].w[0], sp = c.r[29].w[0];
    constexpr std::uint32_t kFrame = 0x2B0u;
    const std::uint32_t buffer = sp - kFrame;
    if (!span(f, 0x898) || !span(buffer, kFrame)) return -1;
    const std::uint32_t state = f + 0x820u;
    const std::uint32_t model = rd32(f + 0x894u);
    std::int32_t n = 19;
    std::uint32_t motion;
    if (rd16(state + 4u) & 0x4000u) motion = rd32(f + 0x81Cu), n += 2;
    else motion = rd32(f + 0x818u), n += 1;
    n += 5;
    // The rotations of a run of bones from their angles, and their places
    const auto bones_from_angles = [&](std::uint32_t base, std::uint32_t first, std::uint32_t last) {
        const std::uint32_t angles = rd32(model + 0x30u), places = rd32(model + 0x34u);
        std::uint32_t bone = base + first * 0x90u;
        for (std::uint32_t i = first; i <= last; ++i, bone += 0x90u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(gp - 0x3E90u);
            c.r[5].sd[0] = static_cast<std::int32_t>(bone);
            c.r[6].sd[0] = static_cast<std::int32_t>(angles + i * 12u);
            const std::int32_t took = t5_dyn_rotation(c);
            n += 18 + (took >= 0 ? took : guest(c, 0x002DD1E0u, kFrame));
            const std::uint32_t place = places + i * 12u;
            const std::uint32_t x = rd32(place), y = rd32(place + 4u), z = rd32(place + 8u);
            wr32(bone + 0x30u, x), wr32(bone + 0x34u, y), wr32(bone + 0x38u, z);
        }
    };
    bones_from_angles(rd32(model + 0x1Cu), 0x51u, 0x6Au);
    const std::uint32_t bones = rd32(model + 0x1Cu);
    n += 2;
    if (!motion) return n + 12;
    n += 4;
    if (rd16(motion + 4u) != 0x26u) return n + 11;
    const std::int32_t who = static_cast<std::int16_t>(rd16(f + 0x12u));
    const std::uint32_t kept = 0x0016E740u + static_cast<std::uint32_t>(who) * 8u;
    const std::uint32_t values = motion + rd16(motion + 2u) * 4u + 8u;
    const float near = rdf(gp - 29844u);
    const float apart = from_bits(bits_of(sub(rdf(kept), rdf(state))) & 0x7FFFFFFFu);
    n += 19;
    bool same = false;
    if (lt(apart, near)) {
        n += 4;
        if (rd16(kept + 6u) == rd16(state + 6u)) {
            n += 3;
            if (rd16(kept + 4u) == rd16(state + 4u)) same = true;
        }
    } else {
        n += 1;
    }
    if (same) {
        n += 2;
        const std::uint32_t from = rd32(model + 0x40u);
        for (std::int32_t i = 0x25; i >= 0; --i) {
            const std::uint32_t k = static_cast<std::uint32_t>(i) * 16u;
            std::uint32_t q[4];
            for (unsigned j = 0; j < 4; ++j) q[j] = rd32(((from + k) & ~15u) + j * 4u);
            for (unsigned j = 0; j < 4; ++j) wr32(((buffer + k) & ~15u) + j * 4u, q[j]);
            n += 8;
        }
        n += 2;
    } else {
        const std::uint32_t frame_kind = rd16(state + 4u);
        const float time = rdf(state);
        c.f[12].v = time;
        n += 2;
        bool done = false;
        if (!frame_kind) {
            n += 5;
            if (static_cast<std::int32_t>(fp::cvt_w_s(bits_of(time))) < 9) {
                c.r[4].sd[0] = static_cast<std::int32_t>(buffer);
                c.r[5].sd[0] = static_cast<std::int32_t>(rd32(rd32(f + 0x894u) + 0x4Cu));
                c.r[6].sd[0] = static_cast<std::int32_t>(values);
                n += 5 + guest(c, 0x0025DF50u, kFrame) + 2;
                done = true;
            }
        } else {
            n += 1;
        }
        if (!done) {
            c.r[4].sd[0] = static_cast<std::int32_t>(buffer);
            c.r[5].sd[0] = static_cast<std::int32_t>(motion);
            c.r[6].sd[0] = static_cast<std::int32_t>(frame_kind & 0x3FFFu);
            c.f[12].v = time;
            n += 3 + guest(c, 0x0025CB90u, kFrame) + 2;
            if (c.r[2].d[0] != 0) return n + 11;
            n += 1;
        }
    }
    c.r[4].sd[0] = static_cast<std::int32_t>(buffer);
    c.r[5].sd[0] = static_cast<std::int32_t>(rd32(model + 0x40u));
    c.r[6].sd[0] = 0x26;
    c.r[7].sd[0] = static_cast<std::int32_t>(values);
    c.f[12] = fp::cvt_s_w(rd16(state + 6u));
    n += 7 + guest(c, 0x0025F990u, kFrame);
    for (unsigned j = 0; j < 8; ++j) {
        const std::uint32_t a = state + j, b = kept + j;
        const std::uint8_t v = static_cast<std::uint8_t>(rd8(a));
        if (std::uint8_t *const q = span(b, 1)) *q = v;
        else st8(b, v);
    }
    c.r[4].sd[0] = 0x26;
    c.r[5].sd[0] = static_cast<std::int32_t>(values);
    c.r[6].sd[0] = static_cast<std::int32_t>(bones);
    c.r[7].sd[0] = 0x004725D0;
    c.r[8].sd[0] = static_cast<std::int32_t>(buffer);
    c.f[12] = rd32(gp - 29840u);
    {
        // (the channels with the stack pointer where the game's function has it)
        const std::uint64_t was = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(buffer);
        const std::int32_t took = t5_fighter_apply_channels(c);
        c.r[29].d[0] = was;
        n += 11 + (took >= 0 ? took : guest(c, 0x0025FAC8u, kFrame));
    }
    n += 5;
    if (rd16(f + 0x42u) - 0x4Du >= 2u) return n + 11;
    n += 4;
    bones_from_angles(bones, 0x56u, 0x57u);
    return n + 12;
}

// 0023B2E0  void place_effect(Effect *e (a0), ?, Thing *t (a2))   reads sp, gp. The effect's own matrix (e + 0x20):
// the turn of three angles (0x2131A8) from the key of its definition (e + 0 -> +0x184, 36 bytes a key, the key
// e + 0x88 as a float; its +0x0C..+0x14 times gp-30940 / 32768, with the definition's byte +0x10 2 also e + 0x7C..0x84
// times the time e + 0x14, unsigned), each angle brought into its range (gp-30936.., three ranges), and the key's place
// (+0, +4, +8) times e + 0x60..0x68 in its last row. The thing's matrix (t + 0x20): e + 0x6C as a scale, the same
// place, and turns by the three angles from the sine table at 0x3F0340 (16384 a quarter); t + 0x24 -> +0x30 the key's
// +0x18 times gp-30900. The world matrix (VF28..VF31) is pushed and popped around (0x32DF50, 0x32DF80) as the game does.
std::int32_t t5_fighter_place_effect(Cpu &c) {
    const std::uint32_t e = c.r[4].w[0], t = c.r[6].w[0], gp = c.r[28].w[0], sp = c.r[29].w[0];
    constexpr std::uint32_t kFrame = 0x60u;
    const std::uint32_t frame = sp - kFrame;
    std::uint8_t *const pe = span(e, 0x90), *const pf = span(frame, 16);
    if (!pe || !pf || (e & 15u)) return -1;
    const std::uint32_t m = e + 0x20u;
    std::uint8_t *const pm = pe + 0x20;
    // (the matrix cleared, VF0 in its last row, ones on the diagonal)
    std::memset(pm, 0, 0x30);
    store<std::uint32_t>(pm + 0x30, 0u), store<std::uint32_t>(pm + 0x34, 0u), store<std::uint32_t>(pm + 0x38, 0u);
    store<std::uint32_t>(pm + 0x3C, 0x3F800000u);
    const float k = rdf(gp - 30940u);
    store<std::uint32_t>(pm + 0x28, 0x3F800000u), store<std::uint32_t>(pm, 0x3F800000u), store<std::uint32_t>(pm + 0x14, 0x3F800000u);
    const float tiny = from_bits(0x38000000u);
    const std::uint32_t def = rd32(e);
    const std::int32_t key = static_cast<std::int32_t>(fp::cvt_w_s(rd32(e + 0x88u)));
    const std::uint32_t at = def + 0x184u + static_cast<std::uint32_t>(key) * 36u;
    float a[3];
    for (unsigned i = 0; i < 3; ++i) a[i] = mul(mul(rdf(at + 0x0Cu + i * 4u), k), tiny);
    std::int32_t n = 50;
    if (rd8(def + 0x10u) == 2u) {
        const std::uint32_t time = rd32(e + 0x14u);
        n += 3;
        float f;
        const bool big = static_cast<std::int32_t>(time) < 0;
        if (!big) {
            f = from_bits(fp::cvt_s_w(time));
        } else {
            const float half = from_bits(fp::cvt_s_w((time & 1u) | (time >> 1)));
            f = add(half, half);
        }
        for (unsigned i = 0; i < 3; ++i) {
            a[i] = add(a[i], mul(f, rdf(e + 0x7Cu + i * 4u)));
            n += (big ? (i == 0 ? 6 : 7) : 4) + 5;
        }
    }
    // (each angle less whole turns, then into its range)
    for (unsigned i = 0; i < 3; ++i) {
        const std::uint32_t g = gp - 30936u + i * 12u;
        const float turn = rdf(g), high = rdf(g + 4u);
        const float q = over(c, a[i], turn);
        const float whole = from_bits(fp::cvt_s_w(fp::cvt_w_s(bits_of(q))));
        float r = sub(a[i], mul(whole, turn));
        n += i == 0 ? 14 : i == 1 ? 16 : 15;
        if (lt(high, r)) {
            r = sub(r, turn);
            n += 2;
        } else {
            if (lt(r, rdf(g + 8u))) r = add(r, turn);
            n += 4;
        }
        a[i] = r;
        // (v0 as the game's code leaves it: the whole turns as an integer, its upper half as the caller had it)
        if (i == 2) c.r[2].sd[0] = static_cast<std::int32_t>(fp::cvt_w_s(bits_of(q)));
    }
    for (unsigned i = 0; i < 3; ++i) stf(pf + i * 4u, a[i]);
    {
        c.r[4].sd[0] = static_cast<std::int32_t>(m);
        c.r[5].sd[0] = static_cast<std::int32_t>(frame);
        const std::uint64_t was = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(frame);
        const std::int32_t took = t5_math_rot_xyz(c);
        c.r[29].d[0] = was;
        n += 4 + (took >= 0 ? took : guest(c, 0x002131A8u, kFrame));
    }
    const float px = mul(rdf(at), rdf(e + 0x60u)), py = mul(rdf(at + 4u), rdf(e + 0x64u)), pz = mul(rdf(at + 8u), rdf(e + 0x68u));
    const float lift = mul(rdf(at + 0x18u), rdf(gp - 30900u));
    stf(pm + 0x30, px), stf(pm + 0x34, py), stf(pm + 0x38, pz);
    {
        const std::int32_t took = t5_dyn_world_push(c);
        n += 16 + (took >= 0 ? took : guest(c, 0x0032DF50u, kFrame));
    }
    // The thing's matrix: rows r[0..3], the scale, the place, three turns
    const float scale = rdf(e + 0x6Cu);
    float r[4][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 4; ++j) r[i][j] = mul(r[i][j], scale);
    for (unsigned j = 0; j < 4; ++j) {
        float acc = mul(r[0][j], px);
        acc = madd(acc, r[1][j], py);
        acc = madd(acc, r[2][j], pz);
        r[3][j] = madd(acc, r[3][j], 1.0f);
    }
    n += 140;
    // (a turn by angle a: its sine and cosine from the table, by quarters)
    const auto sine_cosine_of = [&](float angle, float by, float &sine, float &cosine) {
        const std::uint32_t i = fp::cvt_w_s(bits_of(mul(angle, by)));
        const std::uint32_t up = i + 0x4000u;
        std::uint32_t ci = i & 0x3FFFu;
        if (up & 0x4000u) ci = 0x4000u - ci;
        else n -= 2;
        std::uint32_t si = i & 0x3FFFu;
        if (i & 0x4000u) si = 0x4000u - si;
        else n -= 2;
        cosine = from_bits(rd32(0x003F0340u + ci * 4u) | ((up & 0x8000u) << 16));
        sine = from_bits(rd32(0x003F0340u + si * 4u) | ((i & 0x8000u) << 16));
    };
    // rows p, q turned: p' = q s + p k ... as VMULAX / VMADDX / VMSUBX make them
    const auto turn = [&](unsigned p, unsigned q, float sine, float cosine) {
        float np[4], nq[4];
        for (unsigned j = 0; j < 4; ++j) np[j] = madd(mul(r[q][j], sine), r[p][j], cosine);
        for (unsigned j = 0; j < 4; ++j) nq[j] = settled(mul(r[q][j], cosine) - r[p][j] * sine);
        for (unsigned j = 0; j < 4; ++j) r[p][j] = np[j], r[q][j] = nq[j];
    };
    float sn, cs;
    sine_cosine_of(a[2], rdf(gp - 30896u), sn, cs);
    turn(0, 1, sn, cs);
    sine_cosine_of(a[1], rdf(gp - 30892u), sn, cs);
    turn(2, 0, sn, cs);
    sine_cosine_of(a[0], rdf(gp - 30888u), sn, cs);
    turn(1, 2, sn, cs);
    const std::uint32_t out = rd32(t + 0x20u) & ~15u;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j) wr32(out + i * 16u + j * 4u, bits_of(r[i][j]));
    {
        const std::int32_t took = t5_dyn_world_pop(c);
        n += took >= 0 ? took : guest(c, 0x0032DF80u, kFrame);
    }
    wr32(rd32(t + 0x24u) + 0x30u, bits_of(lift));
    return n + 13;
}

// 002BD528  void update_bones(Fighter *f)   a0; reads sp, gp. The fighter's bones for the frame, in this order: 0x2BC8C8
// (f, 0x1779F0, the bones), 0x25E1A0 (here t5_fighter_pose_bones), 0x25E948; with f + 0x7C8 set, bones 1..21 made
// to face along the three vectors of model + 0x3C (4 a bone, the second, third and fourth of each scaled by f + 0x7F0
// and added to the bone's rows, then the rows made upright and at right angles: the vector library's natives); unless
// 0x1F88C8, the 22 matrices at model + 0x38 copied from the bones; with f + 0x7C8 = 3 f + 0x7F4 = f + 0x7F0; unless
// the word at 0x3A83C0 is 9, 0x27F788; 0x2CAA50; the first three rows of 27 bones copied to the model's second set
// (+0x20); 0x2C0160 (f, 1, the second set) and (f, 0, the bones); unless 0x1F88C8, 0x2072D8; when 0x3B23B4 points at
// 0x3B2408, 0x2620E8 (that is 0x262C78, t5_fighter_pack_turns); with f + 0x40 0x16, 0x2BD1B0; 0x2BD388. The game's code
// for what is not named as a native here.
std::int32_t t5_fighter_update_bones(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], sp = c.r[29].w[0];
    constexpr std::uint32_t kFrame = 0xC0u;
    const std::uint32_t frame = sp - kFrame;
    if (!span(f, 0x898) || !span(frame, kFrame)) return -1;
    std::int32_t n = 21;
    const auto arg1 = [&](std::uint32_t a0) { c.r[4].sd[0] = static_cast<std::int32_t>(a0); };
    // (a native of this file or the base called as the game's call would, else the game's code)
    const auto call = [&](std::int32_t (*fn)(Cpu &), std::uint32_t pc) {
        const std::uint64_t was = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(frame);
        const std::int32_t took = fn ? fn(c) : -1;
        c.r[29].d[0] = was;
        return took >= 0 ? took : guest(c, pc, kFrame);
    };
    const std::uint32_t model0 = rd32(f + 0x894u), bones = rd32(model0 + 0x1Cu);
    // (the frame's two words, as the game's function keeps them)
    wr32(frame + 0x50u, model0);
    wr32(frame + 0x54u, bones);
    arg1(f);
    c.r[5].sd[0] = 0x001779F0;
    c.r[6].sd[0] = static_cast<std::int32_t>(bones);
    n += call(nullptr, 0x002BC8C8u);
    arg1(f);
    n += 2 + call(t5_fighter_pose_bones, 0x0025E1A0u);
    arg1(f);
    n += 2 + call(t5_logic_pose_turns, 0x0025E948u);
    n += 3;
    if (rd32(f + 0x7C8u)) {
        n += 6;
        const float reach = rdf(f + 0x7F0u);
        std::uint32_t row = bones + 0x90u;
        const std::uint32_t at = frame, side = frame + 0x10u, other = frame + 0x40u;
        for (std::uint32_t b = 1; b < 22u; ++b, row += 0x90u) {
            n += 2;
            for (std::uint32_t k = 0; k < 3u; ++k) {
                const std::uint32_t v = (((b * 4u) + k) << 4) + rd32(rd32(f + 0x894u) + 0x3Cu);
                const std::uint32_t to = at + k * 16u;
                c.r[4].sd[0] = static_cast<std::int32_t>(to);
                c.r[5].sd[0] = static_cast<std::int32_t>(v);
                c.f[12].v = reach;
                n += 11 + call(t5_fighter_scale3, 0x00211EB0u);
                c.r[4].sd[0] = static_cast<std::int32_t>(to);
                c.r[5].sd[0] = static_cast<std::int32_t>(to);
                c.r[6].sd[0] = static_cast<std::int32_t>(row + k * 16u);
                n += 4 + call(t5_math_vadd, 0x00211DD0u);
                wr32(to + 0x0Cu, 0u);
                n += 4;
            }
            c.r[4].sd[0] = static_cast<std::int32_t>(row);
            c.r[5].sd[0] = static_cast<std::int32_t>(at);
            n += 3 + call(t5_normalize, 0x00211F68u);
            c.r[4].sd[0] = static_cast<std::int32_t>(side);
            c.r[5].sd[0] = static_cast<std::int32_t>(row);
            n += 4 + call(t5_dot3, 0x00212050u);
            c.r[4].sd[0] = static_cast<std::int32_t>(other);
            c.r[5].sd[0] = static_cast<std::int32_t>(row);
            c.f[12] = c.f[0];
            n += 4 + call(t5_fighter_scale4, 0x00211E90u);
            c.r[4].sd[0] = static_cast<std::int32_t>(other);
            c.r[5].sd[0] = static_cast<std::int32_t>(side);
            c.r[6].sd[0] = static_cast<std::int32_t>(other);
            {
                // (t5_vsub leaves VF16 and VF31 alone: here they are as the game's function leaves them)
                Reg128 b;
                for (unsigned j = 0; j < 4; ++j) b.w[j] = rd32(other + j * 4u);
                n += 4 + call(t5_vsub, 0x00211E10u);
                c.vu0.vf[31] = b;
                for (unsigned j = 0; j < 4; ++j) c.vu0.vf[16].w[j] = rd32(other + j * 4u);
            }
            c.r[4].sd[0] = static_cast<std::int32_t>(row + 0x10u);
            c.r[5].sd[0] = static_cast<std::int32_t>(other);
            n += 4 + call(t5_normalize, 0x00211F68u);
            c.r[4].sd[0] = static_cast<std::int32_t>(row + 0x20u);
            c.r[5].sd[0] = static_cast<std::int32_t>(row);
            c.r[6].sd[0] = static_cast<std::int32_t>(row + 0x10u);
            n += 5 + call(t5_fighter_cross, 0x00212030u);
            n += 3;
        }
    }
    // 001F88C8: whether the word at 0x1555BC or 0x1555B0 is set
    const auto paused = [&]() {
        if (rd32(0x001555BCu)) return n += 8, true;
        if (rd32(0x001555B0u)) return n += 11, true;
        n += 10;
        return false;
    };
    n += 2;
    const bool held = paused();
    n += 2;
    if (!held) {
        std::uint32_t to = rd32(rd32(f + 0x894u) + 0x38u), from = bones;
        n += 6;
        for (std::uint32_t i = 0; i < 22u; ++i, to += 0x40u, from += 0x90u) {
            const std::uint32_t a = to & ~15u, b = from & ~15u;
            for (unsigned q = 0; q < 4; ++q) {
                std::uint32_t w[4];
                for (unsigned j = 0; j < 4; ++j) w[j] = rd32(b + q * 16u + j * 4u);
                for (unsigned j = 0; j < 4; ++j) wr32(a + q * 16u + j * 4u, w[j]);
                // (0x2126B8 leaves the third quadword in v0, the fourth in v1)
                if (q >= 2) for (unsigned j = 0; j < 4; ++j) c.r[q == 2 ? 2 : 3].w[j] = w[j];
            }
            n += 5 + 9 + 2;
        }
        n += 1;
    }
    n += 3;
    if (rd32(f + 0x7C8u) == 3u) wr32(f + 0x7F4u, rd32(f + 0x7F0u)), n += 2;
    n += 4;
    if (rd32(0x003A83C0u) != 9u) {
        arg1(f);
        n += 2 + call(nullptr, 0x0027F788u);
    }
    arg1(f);
    n += 2 + call(nullptr, 0x002CAA50u);
    {
        const std::uint32_t model = rd32(f + 0x894u);
        std::uint32_t from = rd32(model + 0x1Cu), to = rd32(model + 0x20u);
        n += 5;
        for (std::uint32_t i = 0; i < 27u; ++i, from += 0x90u, to += 0x90u) {
            for (unsigned q = 0; q < 3; ++q) {
                std::uint32_t w[4];
                for (unsigned j = 0; j < 4; ++j) w[j] = rd32((from & ~15u) + q * 16u + j * 4u);
                for (unsigned j = 0; j < 4; ++j) wr32((to & ~15u) + q * 16u + j * 4u, w[j]);
                // (through v0, v1, v0)
                for (unsigned j = 0; j < 4; ++j) c.r[q == 1 ? 3 : 2].w[j] = w[j];
            }
            n += 10;
        }
    }
    arg1(f);
    c.r[5].sd[0] = 1;
    c.r[6].sd[0] = static_cast<std::int32_t>(rd32(model0 + 0x20u));
    n += 5 + call(nullptr, 0x002C0160u);
    arg1(f);
    c.r[5].sd[0] = 0;
    c.r[6].sd[0] = static_cast<std::int32_t>(bones);
    n += 4 + call(nullptr, 0x002C0160u);
    n += 2;
    const bool held2 = paused();
    n += 2;
    if (!held2) {
        arg1(f);
        n += 2 + call(t5_logic_keep_joints_out, 0x002072D8u) + 1;
    }
    n += 5;
    if (rd32(0x003B23B4u) == 0x003B2408u) {
        c.r[4].sd[0] = 0x0016EC30;
        c.r[5].sd[0] = static_cast<std::int32_t>(f);
        // (0x2620E8 passes on to 0x262C78 with its own frame of 16 bytes)
        const std::uint64_t was = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(frame - 0x10u);
        const std::int32_t took = t5_fighter_pack_turns(c);
        c.r[29].d[0] = was;
        if (took >= 0) {
            n += 2 + 9 + took + 1;
        } else {
            arg1(f);
            n += 2 + guest(c, 0x002620E8u, kFrame) + 1;
        }
    }
    n += 3;
    if (static_cast<std::int16_t>(rd16(f + 0x40u)) == 0x16) {
        arg1(f);
        n += 2 + call(nullptr, 0x002BD1B0u);
    }
    arg1(f);
    n += 2 + call(nullptr, 0x002BD388u);
    return n + 13;
}

}
