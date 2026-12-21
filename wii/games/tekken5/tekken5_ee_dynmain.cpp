// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the per-fighter dynamics update (0x3006E8), the fighters' secondary bones (hair, cloth),
// written for the host (ps2/ee_native.hpp). The list is tekken5_ee_dynmain.txt.
//
// The game's function walks the chains of a fighter's dynamics object: each element is a bone hanging from another
// (a damped pendulum: its tip, the place of the bone's end a long way out, moves on from where it was, falls by a
// little, is pushed by the fighter's wind and the impulse the element was given, and is drawn back to where the parent
// would have it), its two angles taken from where the tip went and limited, the bone rebuilt from them; then pushed out
// of the spheres it lists (colliders), kept above the floor; then the springs between elements, the impulses passed up
// the chains and cut to a length. Its work area is the scratchpad (W below, 0x150 bytes, kept here in a local copy and
// written back at the end). See $S/agents/dyn/NOTES.md for the layouts.
//
// The vector unit's macro instructions are worked out lane by lane with the host's floats, as the translation does
// them in a build with PS2_FAST_FP (ps2/vu.hpp): a product, a sum, a multiply-add as one sum of the product (one
// rounding of each, the result settled once), in the game's order.
//
// What is not taken (the translation runs, nothing has been changed): a reset of the chains (the object's flag, or
// the fighter's request), a collider of kind 2, 3, 4 or above 5,
// an element whose tip has gone too far since the last frame (the game's "teleport" way), and anything outside main
// memory. None of these happen in the fight the check runs. Of what is taken, two ways of the sphere (kind 1) never
// came up there and are not checked: a long way whose nearest point is outside the sphere, and a long way that goes
// into it (the tip put where it enters); the teleport's own code below is only reached if the test before it is
// wrong about memory that changes on the way.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

#ifdef T5_DYNMAIN_STATS
#include <cstdio>
#endif

namespace ps2::native {

namespace {

// (-DT5_DYNMAIN_STATS: a count of the ways taken, printed at the end of the run)
#ifdef T5_DYNMAIN_STATS
enum Path {
    kCalls, kElements, kSkipped, kPendulum, kTeleport, kLimX, kLimXLow, kLimXHigh, kLimY, kLimYLow, kLimYHigh, kStretch,
    kStretchUp, kColliders, kKind1, kKind5, kNear, kNearOut, kNearPush, kFar, kFarOut, kFarSide, kFarPush, kMoved,
    kFloorBelow, kFloorNot, kFloorOff, kSpring, kSpringPull, kSpringCap, kChainAdd, kCap, kPaths
};
const char *const kPathNames[kPaths] = {"calls", "elements", "skipped", "pendulum", "teleport", "limit x", "x low", "x high",
                                        "limit y", "y low", "y high", "stretch", "stretch up", "collider lists", "kind 1",
                                        "kind 5", "near", "near out", "near push", "far", "far out", "far same side",
                                        "far push", "moved", "floor below", "floor above", "floor off", "spring",
                                        "spring pull", "spring cap", "chain add", "cap 500"};
struct Tally {
    long n[kPaths]{};
    ~Tally() {
        for (int i = 0; i < kPaths; ++i) std::fprintf(stderr, "[dynmain] %-16s %ld\n", kPathNames[i], n[i]);
    }
};
Tally g_tally;
#define T5_PATH(p) (++g_tally.n[p])
#else
#define T5_PATH(p) ((void)0)
#endif

[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float msub(float acc, float a, float b) { return settled(acc - a * b); }
[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }

// (a quadword of four floats, x first; a matrix of four rows)
struct Q {
    float l[4];
};
struct Mx {
    Q r[4];
};

[[gnu::always_inline]] inline Q q_at(const std::uint8_t *p) {
    Q q;
    for (unsigned k = 0; k < 4; ++k) q.l[k] = ldf(p + k * 4u);
    return q;
}
[[gnu::always_inline]] inline void put_q(std::uint8_t *p, const Q &q) {
    for (unsigned k = 0; k < 4; ++k) stf(p + k * 4u, q.l[k]);
}
inline Mx mx_at(const std::uint8_t *p) {
    Mx m;
    for (unsigned i = 0; i < 4; ++i) m.r[i] = q_at(p + i * 16u);
    return m;
}
inline void put_mx(std::uint8_t *p, const Mx &m) {
    for (unsigned i = 0; i < 4; ++i) put_q(p + i * 16u, m.r[i]);
}

// The game's product of matrices on the vector unit (VMULAX, VMADDAY, VMADDAZ, VMADDW with a's rows in VF8-VF11 and
// b's in VF4-VF7): row i of the result is a's rows weighted by b's row i.
inline Mx matmul(const Mx &a, const Mx &b) {
    Mx r;
#if defined(__wii__)
    t5_mx_mul(r.r[0].l, a.r[0].l, b.r[0].l);
    return r;
#endif
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) {
            float s = mul(a.r[0].l[k], b.r[i].l[0]);
            s = madd(s, a.r[1].l[k], b.r[i].l[1]);
            s = madd(s, a.r[2].l[k], b.r[i].l[2]);
            r.r[i].l[k] = madd(s, a.r[3].l[k], b.r[i].l[3]);
        }
    return r;
}

// The same for one vector (VF16 through VF4-VF7)
inline Q xform(const Mx &m, const Q &v) {
    Q r;
    for (unsigned k = 0; k < 4; ++k) {
        float s = mul(m.r[0].l[k], v.l[0]);
        s = madd(s, m.r[1].l[k], v.l[1]);
        s = madd(s, m.r[2].l[k], v.l[2]);
        r.l[k] = madd(s, m.r[3].l[k], v.l[3]);
    }
    return r;
}

// VADDAX.xyz ACC, p, VF0x; VMADDX.xyz r, d, s: p + d * s, w as p's
[[gnu::always_inline]] inline Q along(const Q &p, const Q &d, float s) {
    Q r = p;
    for (unsigned k = 0; k < 3; ++k) r.l[k] = madd(add(p.l[k], 0.0f), d.l[k], s);
    return r;
}

[[gnu::always_inline]] inline Q minus4(const Q &a, const Q &b) {
    Q r;
    for (unsigned k = 0; k < 4; ++k) r.l[k] = sub(a.l[k], b.l[k]);
    return r;
}

// VMUL.xyz t, a, b; VADDY.x; VADDZ.x: the three products settled each, then their sum
[[gnu::always_inline]] inline float vdot(const Q &a, const Q &b) {
    const float x = mul(a.l[0], b.l[0]), y = mul(a.l[1], b.l[1]), z = mul(a.l[2], b.l[2]);
    return add(add(x, y), z);
}

// ... VRSQRT Q, VF0w, t.x; VMULQ.xyz v, v
inline void normalize(Q &v) {
    const float q = from_bits(fp::rsqrt(0x3F800000u, bits_of(vdot(v, v))).value);
    for (unsigned k = 0; k < 3; ++k) v.l[k] = mul(v.l[k], q);
}

// VMULAX.xyzw ACC, a, f; VMADDX.xyzw r, b, g
[[gnu::always_inline]] inline Q blend(const Q &a, const Q &b, float f, float g) {
    Q r;
    for (unsigned k = 0; k < 4; ++k) r.l[k] = madd(mul(a.l[k], f), b.l[k], g);
    return r;
}

// The FPU's MULA.S, MADD.S: a sum of two squares
[[gnu::always_inline]] inline float squares2(float x, float y) { return madd(mul(x, x), y, y); }

inline float fsqrt(Cpu &c, float x) { return from_bits(fp::ee::sqrt(c.fcr31, bits_of(x))); }

// The work area (the scratchpad at 0x70000000, 0x150 bytes)
struct Work {
    Mx a;       // +0x00 the bone the element hangs from, its place taken out (row 3 = 0, 0, 0, 1)
    Mx inv;     // +0x40 the rotation below, turned over
    Mx rot;     // +0x80 the parent times a's rotation; then the element's own rotation
    Q dir;      // +0xC0 the tip's way from the root, in a's space, made a unit
    Q ang;      // +0xD0 the angles (0, a, b, 0)
    Q root;     // +0xE0 a's place
    Q tip;      // +0xF0 the tip
    Q end;      // +0x100 the bone's end
    Q root_w;   // +0x110 a's place in the parent's space
    Q spare;    // +0x120 (not written)
    Q force;    // +0x130 the fighter's wind (x, y, z) ...
    Q strength; // +0x140 ... and its strength
};
static_assert(sizeof(Work) == 0x150);

inline void work_at(Work &w, const std::uint8_t *p) {
    float *f = reinterpret_cast<float *>(&w);
    for (unsigned k = 0; k < 0x150 / 4; ++k) f[k] = ldf(p + k * 4u);
}
inline void put_work(std::uint8_t *p, const Work &w) {
    const float *f = reinterpret_cast<const float *>(&w);
    for (unsigned k = 0; k < 0x150 / 4; ++k) stf(p + k * 4u, f[k]);
}

// 0x2DD030's sum (angle_of in tekken5_ee.hpp, written again here so that a row of the table outside the memory is
// read as the game reads it)
inline float angle(Cpu &c, float y, float x) {
    const std::uint32_t gp = c.r[28].w[0];
    float base, ratio;
    if (le(0.0f, y)) {
        if (le(0.0f, x)) {
            const float sum = add(x, y);
            base = 0.0f;
            ratio = eq(sum, 0.0f) ? sum : quotient(c, y, sum);
        } else {
            base = from_bits(rd32(gp - 27408u));
            ratio = quotient(c, x, sub(x, y));
        }
    } else if (lt(x, 0.0f)) {
        base = from_bits(rd32(gp - 27404u));
        ratio = quotient(c, y, add(x, y));
    } else {
        base = from_bits(rd32(gp - 27400u));
        ratio = quotient(c, x, sub(x, y));
    }
    const float scaled = mul(ratio, 1024.0f);
    const std::uint32_t index = fp::cvt_w_s(bits_of(scaled));
    const float whole = from_bits(fp::cvt_s_w(index));
    const std::uint32_t at = 0x00186B80u + index * 8u;
    float first, slope;
    if (const std::uint8_t *const row = span(at, 8)) [[likely]] {
        first = ldf(row);
        slope = ldf(row + 4);
    } else {
        first = from_bits(ld32(at));
        slope = from_bits(ld32(at + 4u));
    }
    const float part = mul(sub(scaled, whole), slope);
    return add(add(base, first), part);
}
constexpr std::int32_t kAngle = 33;

// 0x2DD1E0 (t5_dyn_rotation in tekken5_ee_dyn.cpp, between values): the rotation of the angles (0, a, b) into rows 0
// to 2 of m, and the w of its row 3 (1).
inline void rotation(Cpu &c, float a1, float a2, Mx &m) {
    const float scale = from_bits(rd32(c.r[28].w[0] - 27392u));
    float s[3], k[3];
    const float angles[3] = {0.0f, a1, a2};
    for (unsigned i = 0; i < 3; ++i) {
        const float f = mul(angles[i], scale);
        const std::uint32_t n = fp::cvt_w_s(bits_of(f));
        const std::uint8_t *const r = PS2_RAM + 0x00182B80u + ((n & 0xFFC0u) >> 2);
        const float t = from_bits(fp::from_fixed(static_cast<std::int32_t>(n & 63u), 0));
        s[i] = madd(mul(t, ldf(r + 8)), ldf(r), 1.0f);
        k[i] = madd(mul(t, ldf(r + 12)), ldf(r + 4), 1.0f);
    }
    const float s1 = s[0], k1 = k[0], s2 = s[1], k2 = k[1], s3 = s[2], k3 = k[2];
    const float one = add(0.0f, 1.0f);
    const float a15x = mul(s3, k1), a16x = mul(s3, s1), a15y = mul(k3, k1), a16y = mul(k3, s1);
    const float k32 = mul(k3, k2);
    m.r[0].l[0] = add(0.0f, k32);
    m.r[0].l[1] = mul(k2, s3);
    m.r[0].l[2] = sub(0.0f, s2);
    m.r[0].l[3] = mul(1.0f, 0.0f);
    const float b2x = madd(mul(s2, a16x), one, a15y);
    const float b3x = mul(s1, k2);
    m.r[1].l[0] = msub(mul(s2, a16y), one, a15x);
    m.r[1].l[1] = add(0.0f, b2x);
    m.r[1].l[2] = add(0.0f, b3x);
    m.r[1].l[3] = m.r[0].l[3];
    const float c2x = msub(mul(s2, a15x), one, a16y);
    const float c3y = mul(k1, k2);
    m.r[2].l[0] = madd(mul(s2, a15y), one, a16x);
    m.r[2].l[1] = add(0.0f, c2x);
    m.r[2].l[2] = add(0.0f, c3y);
    m.r[2].l[3] = m.r[0].l[3];
    m.r[3].l[3] = one;
}
constexpr std::int32_t kRotation = 79;

// The sine and the cosine of an angle by the polynomial at 0x3AB6E0 (as 0x211CE8 does it, sine_cosine in
// tekken5_ee.hpp, but with the quarter turn the caller gives)
inline void sine_cosine_by(float angle, float quarter, float &sine, float &cosine, std::int32_t &n) {
    const bool negative = lt(angle, 0.0f);
    n += negative ? 3 : 2;
    const float t = negative ? add(angle, quarter) : sub(quarter, angle);
    const std::uint8_t *const k = PS2_RAM + 0x003AB6E0u;
    const float tt = mul(t, t);
    float px = mul(mul(ldf(k), t), tt), py = mul(mul(ldf(k + 4), t), tt), pz = mul(mul(ldf(k + 8), t), tt);
    const float pw = mul(mul(ldf(k + 12), t), tt);
    px = mul(px, tt), py = mul(py, tt), pz = mul(pz, tt);
    float sum = add(add(0.0f, t), pw);
    px = mul(px, tt), py = mul(py, tt);
    sum = add(sum, pz);
    px = mul(px, tt);
    sum = add(sum, py);
    sum = add(sum, px);
    const float rest = msub(add(0.0f, 1.0f), sum, sum);
    n += 21;
    const float root = from_bits(fp::sqrt(bits_of(rest)));
    sine = negative ? sub(0.0f, root) : add(0.0f, root);
    n += negative ? 3 : 2;
    cosine = sum;
}

// The inverse of a bone's matrix as 0x2D6480 and the game's function have it: the rotation's rows are r's columns
// (w 0), the place -(r3 by them), its w r3's.
inline Mx inverse(const Mx &r) {
    Mx v;
    for (unsigned k = 0; k < 3; ++k) {
        v.r[0].l[k] = r.r[k].l[0];
        v.r[1].l[k] = r.r[k].l[1];
        v.r[2].l[k] = r.r[k].l[2];
    }
    v.r[0].l[3] = v.r[1].l[3] = v.r[2].l[3] = 0.0f;
    for (unsigned k = 0; k < 3; ++k) {
        float t = add(0.0f, 0.0f);
        t = msub(t, v.r[0].l[k], r.r[3].l[0]);
        t = msub(t, v.r[1].l[k], r.r[3].l[1]);
        v.r[3].l[k] = msub(t, v.r[2].l[k], r.r[3].l[2]);
    }
    v.r[3].l[3] = r.r[3].l[3];
    return v;
}

// (VMUL.xyz of each row by s)
inline void scale_rows(Mx &m, const Q &s) {
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 3; ++k) m.r[i].l[k] = mul(m.r[i].l[k], s.l[k]);
}

[[gnu::always_inline]] inline bool in_ram(std::uint32_t a, std::uint32_t bytes) { return a <= kRamSize - bytes; }

// Main memory at a, 16-aligned (nullptr: not)
[[gnu::always_inline]] inline std::uint8_t *ram16(std::uint32_t a, std::uint32_t bytes) {
    if ((a & 15u) || a > kRamSize - bytes) return nullptr;
    return PS2_RAM + a;
}

constexpr std::uint32_t kElement = 0x90u;

struct Frame {
    Cpu &c;
    Work w;
    std::int32_t n = 0;
    float limit = 0.0f;
};

// The angles of the direction (W+0xC0), limited by the element's flags (0x20: a between +0x54 and +0x50, 0x40: b
// between +0x5C and +0x58) when `limited`; into W+0xD0.
inline void angles(Frame &f, const std::uint8_t *e, bool limited) {
    Work &w = f.w;
    const float r = fsqrt(f.c, squares2(w.dir.l[0], w.dir.l[1]));
    float a = angle(f.c, neg(w.dir.l[2]), r);
    float b = angle(f.c, w.dir.l[1], w.dir.l[0]);
    f.n += 2 * kAngle;
    if (limited && (load<std::uint32_t>(e + 0x6C) & 1u)) {
        // (flag 1, the elliptic limit, 0x300B48 and 0x301030: the angles' offsets from the centre (+0x54, +0x5C)
        // times the scales (+0x50, +0x58); outside the unit circle they are drawn back to it, the 0x20 and 0x40
        // limits not looked at)
        const float ca = ldf(e + 0x54), cb = ldf(e + 0x5C);
        const float da = sub(a, ca), db = sub(b, cb);
        const float u = mul(da, ldf(e + 0x50)), v = mul(db, ldf(e + 0x58));
        const float s = squares2(u, v);
        if (lt(1.0f, s)) {
            const float g = from_bits(fp::ee::rsqrt(f.c.fcr31, bits_of(1.0f), bits_of(s)));
            a = add(mul(da, g), ca);
            b = add(mul(db, g), cb);
            f.n += 31;
        } else {
            f.n += 20;
        }
    } else if (limited) {
        const std::uint32_t flags = load<std::uint32_t>(e + 0x6C);
        if (flags & 0x20u) {
            T5_PATH(kLimX);
            const float lo = ldf(e + 0x54), hi = ldf(e + 0x50);
            if (lt(a, lo)) {
                T5_PATH(kLimXLow);
                a = lo, f.n += 7;
            } else if (lt(hi, a)) {
                T5_PATH(kLimXHigh);
                a = hi, f.n += 12;
            } else {
                f.n += 12;
            }
        } else {
            f.n += 3;
        }
        if (flags & 0x40u) {
            T5_PATH(kLimY);
            const float lo = ldf(e + 0x5C), hi = ldf(e + 0x58);
            if (lt(b, lo)) {
                T5_PATH(kLimYLow);
                b = lo, f.n += 8;
            } else if (lt(hi, b)) {
                T5_PATH(kLimYHigh);
                b = hi, f.n += 14;
            } else {
                f.n += 14;
            }
        } else {
            f.n += 4;
        }
    }
    w.ang.l[0] = 0.0f;
    w.ang.l[1] = a;
    w.ang.l[2] = b;
    w.ang.l[3] = 0.0f;
}

// The element's bone from the angles: W+0x80 = W+0x00 times the rotation (its row 3 a's place), B = C times that.
inline void rebuild(Frame &f, std::uint8_t *bm, const std::uint8_t *cm) {
    Work &w = f.w;
    rotation(f.c, w.ang.l[1], w.ang.l[2], w.rot);
    f.n += kRotation;
    w.rot = matmul(w.a, w.rot);
    w.rot.r[3] = w.root;
    put_mx(bm, matmul(mx_at(cm), w.rot));
}

// One collider (K, kind 1 or 5) of the element: its matrices rebuilt; for kind 1 the tip pushed out of its sphere.
// True: the tip was moved.
inline bool collide(Frame &f, std::uint8_t *k, std::int32_t kind) {
    Work &w = f.w;
    Cpu &c = f.c;
    const std::uint32_t gp = c.r[28].w[0];
    const std::uint8_t *const parent = PS2_RAM + (load<std::uint32_t>(k + 0x110) & ~15u);
    // 0x2D6480 (kinds other than 5): of what it leaves only its inverse stays (in K+0x90, below); it is the inverse of
    // parent times the local matrix as it was, its rows times K+0x00 as it was.
    Mx was;
    if (kind != 5) {
        const Mx r = matmul(mx_at(parent), mx_at(k + 0xD0));
        was = inverse(r);
        scale_rows(was, q_at(k));
        f.n += 4 + 143 + lt(ldf(k + 0x150), 0.0f) + lt(ldf(k + 0x154), 0.0f) + lt(ldf(k + 0x158), 0.0f);
    } else {
        was = mx_at(k + 0x50);
    }
    f.n += 6 + 18;
    // the local matrix: the rotations about x, y and z of K+0x130.. applied to the identity, the place K+0x100
    Mx l;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j) l.r[i].l[j] = 0.0f;
    l.r[0].l[0] = l.r[1].l[1] = l.r[2].l[2] = l.r[3].l[3] = 1.0f;
    float s, co;
    sine_cosine_by(ldf(k + 0x130), from_bits(rd32(gp - 27296u)), s, co, f.n);
    {
        const float yy = co, zy = add(0.0f, s), y2 = sub(0.0f, s), z2 = add(0.0f, co);
        for (unsigned i = 0; i < 4; ++i) {
            Q &r = l.r[i];
            const float ay = mul(yy, r.l[1]), az = mul(zy, r.l[1]);
            const float ry = madd(ay, y2, r.l[2]), rz = madd(az, z2, r.l[2]);
            r.l[1] = ry, r.l[2] = rz;
        }
    }
    sine_cosine_by(ldf(k + 0x134), from_bits(rd32(gp - 27292u)), s, co, f.n);
    {
        const float x8 = s, z8 = add(0.0f, co), x9 = add(0.0f, co), z9 = sub(0.0f, s);
        for (unsigned i = 0; i < 4; ++i) {
            Q &r = l.r[i];
            const float ax = mul(x8, r.l[2]), az = mul(z8, r.l[2]);
            const float rx = madd(ax, x9, r.l[0]), rz = madd(az, z9, r.l[0]);
            r.l[0] = rx, r.l[2] = rz;
        }
    }
    sine_cosine_by(ldf(k + 0x138), from_bits(rd32(gp - 27288u)), s, co, f.n);
    {
        const float y9 = add(0.0f, s), x9 = add(0.0f, co), x8 = sub(0.0f, s), y8 = co;
        for (unsigned i = 0; i < 4; ++i) {
            Q &r = l.r[i];
            const float ax = mul(x9, r.l[0]), ay = mul(y9, r.l[0]);
            const float rx = madd(ax, x8, r.l[1]), ry = madd(ay, y8, r.l[1]);
            r.l[0] = rx, r.l[1] = ry;
        }
    }
    f.n += 25 + 25 + 51;
    const Q place = q_at(k + 0x100);
    for (unsigned j = 0; j < 3; ++j) l.r[3].l[j] = add(l.r[3].l[j], place.l[j]);
    put_mx(k + 0xD0, l);
    const Q size = q_at(k + 0x150);
    Q by = q_at(k);
    by.l[0] = from_bits(fp::ee::div(c.fcr31, 0x3F800000u, bits_of(size.l[0])));
    by.l[1] = from_bits(fp::ee::div(c.fcr31, 0x3F800000u, bits_of(size.l[1])));
    by.l[2] = from_bits(fp::ee::div(c.fcr31, 0x3F800000u, bits_of(size.l[2])));
    stf(k, by.l[0]);
    stf(k + 4, by.l[1]);
    stf(k + 8, by.l[2]);
    // the world matrix, the inverse as it was, the inverse now
    const Mx r = matmul(mx_at(parent), l);
    put_mx(k + 0x10, r);
    put_mx(k + 0x90, was);
    const Mx inv = inverse(r);
    put_mx(k + 0x50, inv);
    f.n += 73 + 38;
    if (kind == 5) {
        T5_PATH(kKind5);
        f.n += 9 + 4;
        return false;
    }
    T5_PATH(kKind1);
    // VF4-VF7: the inverse, VF8-VF11: the one as it was, each row times 1 / size; VF12-VF15: r with its rows times
    // the size
    Mx to = inv, to_was = was, back = r;
    scale_rows(to, by);
    scale_rows(to_was, by);
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j) back.r[i].l[j] = mul(back.r[i].l[j], size.l[i]);
    f.n += 8 + 12 + 27;
    // the tip (W+0xF0) and the end (W+0x100) in the sphere's space, where it is the unit sphere
    const float push = from_bits(rd32(gp - 27280u)), keep = from_bits(rd32(gp - 27284u));
    const Q v16 = xform(to, w.tip), v17 = xform(to_was, w.end);
    Q v20{};
    for (unsigned j = 0; j < 3; ++j) v20.l[j] = sub(v17.l[j], v16.l[j]);
    const float span_of = from_bits(fp::sqrt(bits_of(vdot(v20, v20))));
    Q v19{};
    if (lt(span_of, 3.0f)) {
        // (a short way: the tip pushed out along its own direction)
        T5_PATH(kNear);
        f.n += 8;
        const float r2 = vdot(v16, v16);
        if (le(1.0f, r2)) {
            T5_PATH(kNearOut);
            f.n += 9;
            return false;
        }
        const float q = from_bits(fp::rsqrt(0x3F800000u, bits_of(r2)).value);
        Q v23{}, v22{};
        for (unsigned j = 0; j < 3; ++j) v19.l[j] = mul(v16.l[j], q);
        for (unsigned j = 0; j < 3; ++j) v23.l[j] = add(0.0f, v19.l[j]);
        for (unsigned j = 0; j < 3; ++j) v22.l[j] = sub(v16.l[j], v19.l[j]);
        const float d = vdot(v22, v23);
        const float y1 = mul(sub(0.0f, push), d);
        for (unsigned j = 0; j < 3; ++j) v19.l[j] = madd(add(0.0f, v19.l[j]), v23.l[j], y1);
        T5_PATH(kNearPush);
        f.n += 23;
    } else {
        // the point of the way nearest the centre, and where the way goes into the sphere
        T5_PATH(kFar);
        f.n += 25;
        const float to_len = from_bits(fp::div(0x3F800000u, bits_of(add(0.0f, span_of))).value);
        const float by_len = add(0.0f, to_len);
        const float t = sub(0.0f, mul(vdot(v16, v20), by_len));
        for (unsigned j = 0; j < 3; ++j) v20.l[j] = mul(v20.l[j], by_len);
        Q v21{};
        for (unsigned j = 0; j < 3; ++j) v21.l[j] = madd(mul(v20.l[j], t), v16.l[j], 1.0f);
        const float c2 = vdot(v21, v21);
        const float near_len = from_bits(fp::sqrt(bits_of(c2)));
        if (le(1.0f, near_len)) {
            T5_PATH(kFarOut);
            f.n += 9;
            return false;
        }
        f.n += 21;
        const float tip_len = from_bits(fp::sqrt(bits_of(vdot(v16, v16))));
        Q a{}, b{};
        for (unsigned j = 0; j < 3; ++j) a.l[j] = sub(v17.l[j], v21.l[j]);
        for (unsigned j = 0; j < 3; ++j) b.l[j] = sub(v16.l[j], v21.l[j]);
        const float dd = vdot(a, b);
        if (le(1.0f, tip_len)) {
            f.n += 3;
            if (lt(0.0f, dd)) {
                T5_PATH(kFarSide);
                f.n += 9;
                return false;
            }
        }
        const float root = fsqrt(c, sub(1.0f, c2));
        for (unsigned j = 0; j < 3; ++j) v19.l[j] = madd(mul(v20.l[j], root), v21.l[j], 1.0f);
        Q v23{}, v22{};
        for (unsigned j = 0; j < 3; ++j) v23.l[j] = add(0.0f, v19.l[j]);
        const float rest = sub(1.0f, keep);
        for (unsigned j = 0; j < 3; ++j) v22.l[j] = sub(v16.l[j], v19.l[j]);
        const float d = vdot(v22, v23);
        const float y1 = mul(sub(0.0f, push), d);
        for (unsigned j = 0; j < 3; ++j) v19.l[j] = madd(add(0.0f, v19.l[j]), v23.l[j], y1);
        for (unsigned j = 0; j < 3; ++j) v22.l[j] = msub(add(0.0f, v22.l[j]), v23.l[j], d);
        for (unsigned j = 0; j < 3; ++j) v22.l[j] = mul(v22.l[j], rest);
        for (unsigned j = 0; j < 3; ++j) v19.l[j] = add(v19.l[j], v22.l[j]);
        T5_PATH(kFarPush);
        f.n += 36;
    }
    v19.l[3] = 1.0f;
    w.tip = xform(back, v19);
    f.n += 9;
    return true;
}

// 0x300590: the spring of a kind-5 collider K between the element's bone (b, the point len along its row 0) and the
// point K+0x11C (a float: how far along row 0) of the matrix K+0x118; what it pulls goes into v (an impulse).
inline std::int32_t spring(Cpu &c, std::uint8_t *v, const std::uint8_t *b, const std::uint8_t *k, float len) {
    const std::uint32_t at = load<std::uint32_t>(k + 0x118);
    if (!at) return 12;
    T5_PATH(kSpring);
    const Q from = xform(mx_at(b), Q{{len, 0.0f, 0.0f, 1.0f}});
    const float along_k = ldf(PS2_RAM + load<std::uint32_t>(k + 0x11C));
    const Q to = xform(mx_at(PS2_RAM + (at & ~15u)), Q{{along_k, 0.0f, 0.0f, 1.0f}});
    const float dx = sub(to.l[0], from.l[0]), dy = sub(to.l[1], from.l[1]), dz = sub(to.l[2], from.l[2]);
    const float d = fsqrt(c, madd(squares2(dx, dy), dz, dz));
    float over = sub(d, ldf(k + 0x150));
    if (le(over, 0.0f)) return 65;
    T5_PATH(kSpringPull);
    over = mul(over, mul(ldf(k + 0x154), from_bits(rd32(c.r[28].w[0] - 27304u))));
    std::int32_t n = 10 + 53 + 22;
    if (lt(1.0f, over)) {
        T5_PATH(kSpringCap);
        over = 1.0f;
    }
    over = mul(over, over);
    const float x = ldf(v), y = ldf(v + 4), z = ldf(v + 8);
    const float pz = mul(dz, over), px = mul(dx, over), py = mul(dy, over);
    stf(v + 8, add(z, pz));
    stf(v, add(x, px));
    stf(v + 4, add(y, py));
    return n;
}

// The number of the entries of a collider list before its first zero
inline std::uint32_t entries(const std::uint8_t *list) {
    std::uint32_t n = 0;
    while (load<std::uint32_t>(list + n * 4u)) ++n;
    return n;
}

}  // namespace

// 003006E8  void dynamics(Dynamics *d)   a0; reads gp, sp (the game's function keeps a frame of 0x120 bytes, which is
// not written here). See the top of the file. Leaves the vector unit's VF28-VF31 as they were (the game's function
// keeps them on its stack of matrices, which is written: the push of 0x32DF50 and the pop of 0x32DF80); its other
// registers, the FPU's f0-f19 and the temporaries are left alone (nothing reads what the game's function leaves there).
std::int32_t t5_dynmain_update(Cpu &c) {
    const std::uint32_t d = c.r[4].w[0], gp = c.r[28].w[0];
    std::uint8_t *const dp = span(d, 0x14);
    std::uint8_t *const head = span(0x003AFB00u, 16);
    const std::uint8_t *const global = span(0x003A88ACu, 4);
    if (!dp || !head || !global) return -1;
    // ---- what decides whether the call is taken: nothing has been changed before the end of this part ----
    const bool on = load<std::uint32_t>(global) != 0;
    std::uint8_t *stack = nullptr, *req = nullptr;
    const std::uint8_t *fighter = nullptr;
    std::uint8_t *elements = nullptr;
    std::int32_t count = 0;
    if (on) {
        const std::uint8_t *const top = span(gp - 0x3A10u, 4);
        if (!top) return -1;
        const std::uint32_t stack_at = load<std::uint32_t>(top) & ~15u, fighter_at = load<std::uint32_t>(dp + 0x10);
        if (!in_ram(stack_at, 64) || !in_ram(fighter_at, 0x674)) return -1;
        stack = PS2_RAM + stack_at;
        fighter = PS2_RAM + fighter_at;
        req = span(gp - 0x3B00u + (load<std::uint16_t>(fighter + 0x12) & 1u) * 4u, 4);
        if (!req || load<std::uint32_t>(req) || (load<std::uint32_t>(dp + 0xC) & 1u)) return -1;
        count = static_cast<std::int32_t>(load<std::uint32_t>(dp));
        if (count > 0) {
            elements = ram16(load<std::uint32_t>(dp + 4), static_cast<std::uint32_t>(count) * kElement);
            if (!elements || count > 0x1000) return -1;
        }
        const float limit = from_bits(rd32(gp - 27300u));
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uint8_t *const e = elements + i * kElement;
            if (!load<std::uint32_t>(e + 8)) continue;
            const std::uint8_t *const bm = ram16(load<std::uint32_t>(e + 4), 64);
            if (!ram16(load<std::uint32_t>(e), 64) || !bm || !ram16(load<std::uint32_t>(e + 8), 64)) return -1;
            // (the teleport: the tip as the bone has it against the tip of the last frame)
            const Q row0 = q_at(bm), row3 = q_at(bm + 0x30);
            const Q gap = minus4(along(row3, row0, 1000.0f), q_at(e + 0x20));
            if (lt(limit, from_bits(fp::ee::sqrt(c.fcr31, bits_of(madd(squares2(gap.l[0], gap.l[1]), gap.l[2], gap.l[2])))))) return -1;
            const std::uint32_t list_at = load<std::uint32_t>(e + 0x80);
            if (!list_at) continue;
            if (!in_ram(list_at, 4)) return -1;
            const std::uint32_t array_at = load<std::uint32_t>(PS2_RAM + list_at);
            if (!array_at) continue;
            for (std::uint32_t at = array_at;; at += 4u) {
                if (!in_ram(at, 4)) return -1;
                const std::uint32_t k_at = load<std::uint32_t>(PS2_RAM + at);
                if (!k_at) break;
                const std::uint8_t *const k = ram16(k_at, 0x160);
                if (!k) return -1;
                const std::int32_t kind = static_cast<std::int32_t>(load<std::uint32_t>(k + 0x120));
                if (kind <= 0) continue;
                if (kind != 1 && kind != 5) return -1;
                if (!ram16(load<std::uint32_t>(k + 0x110) & ~15u, 64)) return -1;
                if (kind == 5) {
                    const std::uint32_t m = load<std::uint32_t>(k + 0x118);
                    if (m && (!ram16(m & ~15u, 64) || !in_ram(load<std::uint32_t>(k + 0x11C), 4))) return -1;
                    const std::uint32_t other = load<std::uint32_t>(dp + 4) + load<std::uint32_t>(k + 0x124) * kElement;
                    if (other && !in_ram(other + 0x30u, 12)) return -1;
                }
            }
        }
    }
    // ---- 0x24D8A8(1, 0x150): the scratchpad taken for 0x150 bytes ----
    store<std::uint32_t>(head, 0x70000150u);
    store<std::uint32_t>(head + 4, 0u);
    store<std::uint32_t>(head + 8, 0u);
    store<std::uint16_t>(head + 0xC, 0x3EB0u);
    head[0xE] = 1u;
    std::int32_t polls = 0;
    while (ld32(0x1000D000u) & 0x100u) ++polls;
    if (!on) return 84 + polls * 7;
    T5_PATH(kCalls);
    // 0x32DF50: VF28-VF31 onto the stack of matrices (and off it again at the end: the top and the room are as they
    // were)
    for (unsigned i = 0; i < 4; ++i) put128(stack + i * 16u, c.vu0.vf[28 + i]);
    Frame f{c, {}, 72 + 12 + 20 + 4 * 7 + polls * 7, from_bits(rd32(gp - 27300u))};
    Work &w = f.w;
    std::uint8_t *const scratch = PS2_SPR;
    work_at(w, scratch);
    for (unsigned j = 0; j < 4; ++j) w.force.l[j] = ldf(fighter + 0x660 + j * 4u);
    w.strength.l[0] = ldf(fighter + 0x670);
    if (count > 0) f.n += 18;
    // ---- the elements ----
    for (std::int32_t i = 0; i < count; ++i) {
        std::uint8_t *const e = elements + i * kElement;
        f.n += 9 + 6;
        T5_PATH(kElements);
        if (!load<std::uint32_t>(e + 8)) {
            T5_PATH(kSkipped);
            continue;
        }
        const std::uint8_t *am = PS2_RAM + load<std::uint32_t>(e);
        const std::uint8_t *cm = PS2_RAM + load<std::uint32_t>(e + 8);
        std::uint8_t *bm = PS2_RAM + load<std::uint32_t>(e + 4);
        // W+0x00: a without its place; W+0x80: c times that; W+0x40: its rotation turned over
        w.root = q_at(am + 0x30);
        w.a = mx_at(am);
        w.a.r[3] = Q{{0.0f, 0.0f, 0.0f, 1.0f}};
        w.rot = matmul(mx_at(cm), w.a);
        for (unsigned r = 0; r < 4; ++r)
            for (unsigned k = 0; k < 4; ++k) w.inv.r[r].l[k] = w.rot.r[k].l[r];
        f.n += 69 + 46;
        const float len = ldf(e + 0x4C);
        {
            const Mx b = mx_at(bm);
            w.end = along(b.r[3], b.r[0], len);
            w.tip = along(b.r[3], b.r[0], 1000.0f);
        }
        w.dir = minus4(w.tip, q_at(e + 0x20));
        const float gap = fsqrt(c, madd(squares2(w.dir.l[0], w.dir.l[1]), w.dir.l[2], w.dir.l[2]));
        if (lt(f.limit, gap)) {
            // the teleport (not reached: declined above): the tip from the parent, the last tip forgotten
            T5_PATH(kTeleport);
            f.n += 110;
            const Mx a = mx_at(am), cmx = mx_at(cm);
            w.end = xform(cmx, along(a.r[3], a.r[0], len));
            w.root_w = xform(cmx, w.root);
            w.tip = w.root_w;
            w.tip.l[1] = sub(w.tip.l[1], ldf(e + 0x40));
            w.dir = xform(cmx, along(a.r[3], a.r[0], 1000.0f));
            const float k = ldf(e + 0x48);
            w.tip = blend(w.dir, w.tip, k, sub(1.0f, k));
            w.dir = xform(w.inv, minus4(w.tip, w.root_w));
            normalize(w.dir);
            const Mx b = mx_at(bm);
            put_q(e + 0x20, along(b.r[3], b.r[0], len));
        } else {
            // the pendulum: on from where it was, damped; down by +0x40; the fighter's wind times +0x68; the impulse
            T5_PATH(kPendulum);
            f.n += 122;
            put_q(e + 0x20, w.tip);
            w.tip = along(w.tip, w.dir, ldf(e + 0x44));
            w.tip.l[1] = sub(w.tip.l[1], ldf(e + 0x40));
            const float by = mul(mul(w.strength.l[0], ldf(e + 0x68)), 100.0f);
            w.tip.l[0] = add(w.tip.l[0], mul(w.force.l[0], by));
            const float fy = mul(w.force.l[1], by), fz = mul(w.force.l[2], by);
            w.tip.l[1] = add(w.tip.l[1], fy);
            w.tip.l[2] = add(w.tip.l[2], fz);
            w.tip.l[0] = add(w.tip.l[0], ldf(e + 0x30));
            w.tip.l[1] = add(w.tip.l[1], ldf(e + 0x34));
            w.tip.l[2] = add(w.tip.l[2], ldf(e + 0x38));
            stf(e + 0x38, 0.0f);
            stf(e + 0x34, 0.0f);
            stf(e + 0x30, 0.0f);
            // drawn back to where the parent has it (+0x48 of it)
            const Mx a = mx_at(am), cmx = mx_at(cm);
            w.dir = xform(cmx, along(a.r[3], a.r[0], 1000.0f));
            const float k = ldf(e + 0x48);
            w.tip = blend(w.dir, w.tip, k, sub(1.0f, k));
            w.root_w = xform(cmx, w.root);
            w.dir = xform(w.inv, minus4(w.tip, w.root_w));
            normalize(w.dir);
        }
        // the angles, limited; the bone
        f.n += 18;
        angles(f, e, true);
        f.n += 75;
        rebuild(f, bm, cm);
        const std::uint32_t flags = load<std::uint32_t>(e + 0x6C);
        if (flags & 0x80u) {
            // stretched along row 0 by how far row 0 points up or down
            T5_PATH(kStretch);
            const float up = ldf(bm + 4);
            float by;
            if (lt(0.0f, up)) {
                T5_PATH(kStretchUp);
                by = sub(1.0f, mul(up, ldf(e + 0x60)));
                f.n += 46;
            } else {
                by = add(mul(up, ldf(e + 0x64)), 1.0f);
                f.n += 44;
            }
            for (unsigned k = 0; k < 3; ++k) w.rot.r[0].l[k] = mul(w.rot.r[0].l[k], by);
            put_mx(bm, matmul(mx_at(cm), w.rot));
        }
        {
            const Q row0 = q_at(bm), row3 = q_at(bm + 0x30);
            w.tip = along(row3, row0, len);
        }
        f.n += 11;
        // the colliders
        const std::uint32_t list_at = load<std::uint32_t>(e + 0x80);
        const std::uint8_t *array = nullptr;
        std::uint32_t colliders = 0;
        if (list_at) {
            f.n += 3;
            const std::uint32_t array_at = load<std::uint32_t>(PS2_RAM + list_at);
            if (array_at) {
                T5_PATH(kColliders);
                array = PS2_RAM + array_at;
                colliders = entries(array);
                f.n += 4 + 7 * colliders + 4;
            }
        }
        f.n += list_at ? 4 : 3;
        bool moved = false;
        for (std::uint32_t j = 0; j < colliders; ++j) {
            std::uint8_t *const k = PS2_RAM + load<std::uint32_t>(array + j * 4u);
            const std::int32_t kind = static_cast<std::int32_t>(load<std::uint32_t>(k + 0x120));
            f.n += j ? 10 : 8;
            if (kind <= 0) {
                f.n += 3 - 2;
                continue;
            }
            if (collide(f, k, kind)) moved = true;
            f.n += kind == 5 ? 0 : 5;
        }
        if (colliders) f.n += 3;
        if (moved) {
            // the angles again (not limited) and the bone; its end the tip of the last frame
            T5_PATH(kMoved);
            f.n += 127;
            w.dir = xform(w.inv, minus4(w.tip, w.root_w));
            normalize(w.dir);
            angles(f, e, false);
            rebuild(f, bm, cm);
            const Q row0 = q_at(bm), row3 = q_at(bm + 0x30);
            const Q tip = along(row3, row0, len);
            put_q(e + 0x20, tip);
            w.tip = tip;
        }
        // the floor
        if (flags & 8u) {
            T5_PATH(kFloorOff);
            f.n += 2;
            continue;
        }
        f.n += 4;
        if (!lt(w.tip.l[1], 0.0f)) {
            T5_PATH(kFloorNot);
            f.n += 1;
            continue;
        }
        T5_PATH(kFloorBelow);
        f.n += 142;
        w.dir = minus4(w.tip, w.root_w);
        w.dir.l[1] = 0.0f;
        normalize(w.dir);
        const float below = sub(0.0f, w.root_w.l[1]);
        const float across = fsqrt(c, msub(mul(len, len), below, below));
        for (unsigned k = 0; k < 3; ++k) w.dir.l[k] = mul(w.dir.l[k], across);
        w.dir.l[1] = below;
        w.dir = xform(w.inv, w.dir);
        angles(f, e, false);
        rebuild(f, bm, cm);
        const Q row0 = q_at(bm), row3 = q_at(bm + 0x30);
        const Q tip = along(row3, row0, len);
        put_q(e + 0x20, tip);
        w.tip = tip;
    }
    // ---- the springs (kind 5): what one element pulls is taken from the element it names ----
    if (count > 0) f.n += 3;
    for (std::int32_t i = 0; i < count; ++i) {
        std::uint8_t *const e = elements + i * kElement;
        f.n += 11;
        const std::uint32_t list_at = load<std::uint32_t>(e + 0x80);
        if (!list_at) {
            f.n += 5;
            continue;
        }
        const std::uint32_t array_at = load<std::uint32_t>(PS2_RAM + list_at);
        const std::uint8_t *const array = array_at ? PS2_RAM + array_at : nullptr;
        const std::uint32_t colliders = array ? entries(array) : 0u;
        f.n += 5 + 7 * colliders;
        if (!colliders) {
            f.n += 4;
            continue;
        }
        f.n += 9 + 7 * colliders + 5 + 7;
        for (std::uint32_t j = 0; j < colliders; ++j) {
            const std::uint8_t *const k = PS2_RAM + load<std::uint32_t>(array + j * 4u);
            f.n += j ? 2 : 0;
            if (static_cast<std::int32_t>(load<std::uint32_t>(k + 0x120)) != 5) {
                f.n += 7;
                continue;
            }
            const std::uint32_t other_at = load<std::uint32_t>(dp + 4) + load<std::uint32_t>(k + 0x124) * kElement;
            f.n += 5;
            if (!other_at) {
                f.n += 3;
                continue;
            }
            std::uint8_t *const other = PS2_RAM + other_at;
            f.n += 13 + 13 + 3;
            f.n += spring(c, e + 0x30, PS2_RAM + (load<std::uint32_t>(e + 4) & ~15u), k, ldf(e + 0x4C));
            for (unsigned l = 0; l < 3; ++l) stf(other + 0x30 + l * 4u, sub(ldf(other + 0x30 + l * 4u), ldf(e + 0x30 + l * 4u)));
        }
    }
    // ---- the impulses up the chains: an element's to the one it hangs from ----
    if (count >= 3) {
        const float part = from_bits(rd32(gp - 27256u));
        f.n += 5 + 2 + 2;
        for (std::int32_t i = count - 2; i >= 0; --i) {
            std::uint8_t *const e = elements + i * kElement;
            const std::uint8_t *const next = e + kElement;
            f.n += 19 + 3;
            if (load<std::uint32_t>(e + 4) != load<std::uint32_t>(next + 8)) continue;
            T5_PATH(kChainAdd);
            f.n += 15;
            for (unsigned l = 0; l < 3; ++l) stf(e + 0x30 + l * 4u, add(ldf(e + 0x30 + l * 4u), mul(ldf(next + 0x30 + l * 4u), part)));
        }
        f.n -= 1;
    } else {
        f.n += 3;
    }
    // ---- and each cut to 500 ----
    if (count > 0) f.n += 5;
    for (std::int32_t i = 0; i < count; ++i) {
        std::uint8_t *const e = elements + i * kElement;
        f.n += 18 + 3;
        const float x = ldf(e + 0x30), y = ldf(e + 0x34), z = ldf(e + 0x38);
        const float length = fsqrt(c, madd(squares2(x, y), z, z));
        if (!lt(500.0f, length)) continue;
        T5_PATH(kCap);
        f.n += 14;
        const float by = from_bits(fp::ee::div(c.fcr31, bits_of(500.0f), bits_of(length)));
        stf(e + 0x38, mul(z, by));
        stf(e + 0x30, mul(x, by));
        stf(e + 0x34, mul(y, by));
    }
    // ---- 0x32DF80 and the end ----
    store<std::uint32_t>(dp + 0xC, load<std::uint32_t>(dp + 0xC) & ~1u);
    put_work(scratch, w);
    f.n += 23 + 12;
    return f.n;
}

}
