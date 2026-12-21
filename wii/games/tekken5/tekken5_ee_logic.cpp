// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): parts of the fighters' game logic of every frame, written for the host (ps2/ee_native.hpp).
// The list is tekken5_ee_logic.txt.
//
// Floats as the translation has them in a build with PS2_FAST_FP: each product, sum and quotient one rounding of the
// host's, settled (tekken5_ee.hpp); a multiply-add of the FPU's accumulator a product rounded and then a sum.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float msub(float acc, float a, float b) { return settled(acc - a * b); }
[[gnu::always_inline]] inline float absf(float a) { return from_bits(bits_of(a) & 0x7FFFFFFFu); }
[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }

// --- the ground under a point (0x22E0B0 and what it calls) ------------------------------------------------------
//
// The stage's collision (the word at gp - 0x3688): +0x30 the count of its nodes, +0x34 the first. A node: +0x00 a
// centre (x, y, z) and +0x0C the square of a radius about it in x and z, +0x10 flags (which kinds of query it
// answers), +0x14 what follows it: 1 one polygon, else the count of polygons, +0x18 the bytes to the next node, +0x20
// the polygon(s). A polygon: +0x00 a centre and +0x0C the square of its radius in x and z, +0x10 its plane's normal,
// +0x1C the count of its corners, +0x20 the corners (x, y, z, w; 16 bytes each). What a query finds: the highest and
// the lowest plane under / over the point in x and z, and the flags of the node each came from (a 16-byte record
// whose start is at 0x467978).

struct Probe {
    std::uint32_t hi, lo, hi_flags, lo_flags;  // (float bits, float bits, flags, flags)
};

// 0022DC08  void polygon(const Vector *p (a0), const Polygon *q (a1), u32 flags (a2), Probe *r (a3)): whether p lies in
// q (in x and z: the sum of the areas of the triangles p makes with q's sides against q's own area, within a part of it,
// gp - 31552); if so the height of q's plane at p into r. False: q is not in the memory.
inline bool polygon(Cpu &c, float px, float pz, std::uint32_t q, std::uint32_t flags, Probe &r, std::int32_t &n) {
    const std::uint8_t *const head = span(q, 0x20);
    if (!head) return false;
    const std::int32_t corners = static_cast<std::int32_t>(load<std::uint32_t>(head + 0x1C));
    const std::int32_t count = corners > 0 ? corners : 1;
    const std::uint8_t *const v = span(q + 0x20u, static_cast<std::uint32_t>(count) * 16u);
    if (!v || corners > 0x10000) return false;
    float area = 0.0f, sum = 0.0f;
    n += 15;
    if (corners - 2 > 0) {
        const float lx = ldf(v + (corners - 1) * 16), lz = ldf(v + (corners - 1) * 16 + 8);
        n += 5;
        for (std::int32_t i = 0; i < corners - 2; ++i) {
            const std::uint8_t *const a = v + i * 16, *const b = a + 16;
            const float ax = ldf(a), az = ldf(a + 8);
            const float acc = mul(sub(ldf(b), ax), sub(lz, az));
            area = add(area, absf(msub(acc, sub(ldf(b + 8), az), sub(lx, ax))));
        }
        n += (corners - 2) * 17;
    }
    std::int32_t k = 0;
    n += 3;
    if (corners - 1 > 0) {
        n += 3;
        for (std::int32_t i = 0; i < corners - 1; ++i) {
            const std::uint8_t *const a = v + i * 16, *const b = a + 16;
            const float ax = ldf(a), az = ldf(a + 8);
            const float acc = mul(sub(ldf(b), ax), sub(pz, az));
            sum = add(sum, absf(msub(acc, sub(ldf(b + 8), az), sub(px, ax))));
        }
        n += (corners - 1) * 17 + 2;
        k = corners - 1;
    } else {
        n += 2;
    }
    {
        const std::uint8_t *const a = v + k * 16;
        const float ax = ldf(a), az = ldf(a + 8);
        const float acc = mul(sub(ldf(v), ax), sub(pz, az));
        sum = add(sum, absf(msub(acc, sub(ldf(v + 8), az), sub(px, ax))));
    }
    const float part = absf(mul(area, from_bits(rd32(c.r[28].w[0] - 31552u))));
    n += 27;
    if (!le(absf(sub(area, sum)), part)) return n += 3, true;
    // (the plane's height at p: (normal . corner 0 - nx px - nz pz) / ny)
    const float nx = ldf(head + 0x10), ny = ldf(head + 0x14), nz = ldf(head + 0x18);
    float acc = mul(nx, ldf(v));
    acc = madd(acc, ny, ldf(v + 4));
    const float d = madd(acc, nz, ldf(v + 8));
    const float fx = mul(nx, px), fz = mul(nz, pz);
    const float inverse = quotient(c, 1.0f, ny);
    const float h = mul(sub(sub(d, fx), fz), inverse);
    n += 30;
    if (lt(from_bits(r.hi), h)) r.hi = bits_of(h), r.hi_flags = flags, n += 2;
    if (lt(h, from_bits(r.lo))) r.lo_flags = flags, r.lo = bits_of(h), n += 2;
    return true;
}

// (x and z of p from its centre, squared and summed: within the square of the radius at +0x0C)
[[gnu::always_inline]] inline bool near(float px, float pz, const std::uint8_t *centre) {
    const float dx = sub(px, ldf(centre)), dz = sub(pz, ldf(centre + 8));
    return le(madd(mul(dx, dx), dz, dz), ldf(centre + 12));
}

// 0022DE10  void polygons(const Vector *p (a0), const Polygon *q (a1), u32 flags (a2), Probe *r (a3), int count (t0)):
// the polygons from q on whose circle p lies in, 0x22DC08.
inline bool polygons(Cpu &c, float px, float pz, std::uint32_t q, std::uint32_t flags, Probe &r, std::int32_t count, std::int32_t &n) {
    n += 13 + 8;
    if (count > 0) n += 1;
    for (; count > 0; --count) {
        const std::uint8_t *const head = span(q, 0x20);
        if (!head) return false;
        n += 26;
        if (near(px, pz, head)) {
            n += 1;
            if (!polygon(c, px, pz, q, flags, r, n)) return false;
        }
        q += (load<std::uint32_t>(head + 0x1C) << 4) + 0x20u;
    }
    return true;
}

}

// 0022E0B0  float ground(u32 *kind (a0, or 0), const Vector *p (a1)): 0x22DEE0 (kind, p, 1): with the word at 0x3ADC64
// set, 0 (and in *kind 0x09000000 or 0, by bit 14 of the word at +0x74 of what gp - 0x56E8 points at); else the
// highest of the stage's planes under p in x and z among the nodes with flag 1 (the record at 0x467978 when there is
// none), and in *kind the flags of its node. Reads gp; the record lies in the game's frame.
namespace {

// (the sum of 0x22E0B0 for p's x and z; out the place of *kind or nothing; the height's bits. A negative count: a
// place of the stage is not in the memory, nothing is changed)
inline std::int32_t ground(Cpu &c, float px, float pz, std::uint8_t *out, std::uint32_t &height) {
    const std::uint32_t gp = c.r[28].w[0];
    constexpr std::uint32_t kMask = 1u;
    std::int32_t n = 6 + 23 + 2 + 2 + 3 + 2;
    if (rd32(0x003ADC64u)) {
        n += 1;
        if (out) {
            const std::uint32_t bit = (rd32(rd32(gp - 0x56E8u) + 0x74u) >> 14) & 1u;
            store<std::uint32_t>(out, bit ? 0x09000000u : 0u);
            n += 2 + 5 + 2 + (bit ? 3 : 2);
        }
        height = 0u;
        return n + 6 + 9;
    }
    Probe r;
    {
        const std::uint8_t *const first = span(0x00467978u, 16);
        r = {load<std::uint32_t>(first), load<std::uint32_t>(first + 4), load<std::uint32_t>(first + 8), load<std::uint32_t>(first + 12)};
    }
    const std::uint32_t stage = rd32(gp - 0x3688u);
    std::int32_t nodes = static_cast<std::int32_t>(rd32(stage + 0x30u));
    std::uint32_t node = rd32(stage + 0x34u);
    n += 2 + 3;
    for (; nodes > 0; --nodes) {
        const std::uint8_t *const head = span(node, 0x20);
        if (!head) return -1;
        const std::uint32_t flags = load<std::uint32_t>(head + 0x10);
        n += 4;
        if (!(flags & kMask)) {
            n += 4;
        } else if (!near(px, pz, head)) {
            n += 20;
        } else {
            const std::int32_t what = static_cast<std::int32_t>(load<std::uint32_t>(head + 0x14));
            n += 15 + 3 + (what == 1 ? 8 : 7);
            if (what == 1) {
                if (!polygon(c, px, pz, node + 0x20u, flags, r, n)) return -1;
            } else if (!polygons(c, px, pz, node + 0x20u, flags, r, what, n)) {
                return -1;
            }
        }
        node += load<std::uint32_t>(head + 0x18);
    }
    if (out) store<std::uint32_t>(out, r.hi_flags);
    height = r.hi;
    return n + 19 + (out ? 1 : 0);
}

}

std::int32_t t5_logic_ground(Cpu &c) {
    const std::uint32_t kind = c.r[4].w[0], p = c.r[5].w[0];
    const std::uint8_t *const at = span(p & ~15u, 16);
    if (!at || (p & 15u)) return -1;
    std::uint8_t *const out = kind ? span(kind, 4) : nullptr;
    if (kind && !out) return -1;
    std::uint32_t height;
    const std::int32_t n = ground(c, ldf(at), ldf(at + 8), out, height);
    if (n >= 0) c.f[0] = height;
    return n;
}

// 002072D8  void keep_joints_out(Fighter *f (a0)): six joints of the fighter (the bones at +0x70 of bone n, 0x90 bytes
// each, of model + 0x1C; n from the table at 0x3AB530) kept out of the stage: each in turn given to 0x206E08 (here
// t5_upd_keep_out, with the reach at 0x3AB548 + 4 n), and where that moved it, all six moved by the same in x and z;
// while any moved (at most 100 times) all again. Then the six into f + 0x5D0, and into f + 0x650 how far the first
// moved in x and z (0 when none did; when one did, f + 0x166 = 1 unless f + 0x148 is 0 or f + 0x9E is 1).
// 0x2077A8 first clears f's flags of the joints (+0x222, +0x1E0, +0x2A0, the bytes +0x20A, +0x210 .. +0x215).
// With the word at 0x3A83C0 = 7 (0x1FC470 asked): not taken.
std::int32_t t5_upd_keep_out(Cpu &c);

std::int32_t t5_logic_keep_joints_out(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], sp = c.r[29].w[0];
    constexpr std::uint32_t kFrame = 0x1B0u;
    const std::uint32_t frame = sp - kFrame;
    std::uint8_t *const pf = span(f, 0x660);
    std::uint8_t *const pframe = span(frame, kFrame);
    if (!pf || !pframe || (f & 15u) || (sp & 15u)) return -1;
    if (rd32(0x003A83C0u) == 7u) return -1;
    const std::uint32_t bones = rd32(rd32(f + 0x894u) + 0x1Cu);
    const std::uint8_t *const table = span(0x003AB530u, 48);
    Reg128 p[6], first;
    for (unsigned j = 0; j < 6; ++j) {
        const std::uint8_t *const at = span((bones + load<std::uint32_t>(table + j * 4u) * 0x90u + 0x70u) & ~15u, 16);
        if (!at) return -1;
        get128(p[j], at);
    }
    first = p[0];
    // 0x2077A8
    store<std::uint16_t>(pf + 0x222, 0);
    store<std::uint32_t>(pf + 0x1E0, 0);
    store<std::uint16_t>(pf + 0x2A0, 0);
    std::memset(pf + 0x210, 0, 6);
    pf[0x20A] = 0;
    std::int32_t n = 21 + 48 + 5 + 96 + 5 + 6;
    bool any = false;
    Reg128 step{};
    for (std::uint32_t round = 0;;) {
        bool moved = false;
        n += 2;
        for (std::uint32_t j = 0; j < 6; ++j) {
            const std::uint32_t to = frame + j * 16u, out = frame + 0x60u + j * 16u;
            put128(pframe + j * 16u, p[j]);
            c.r[4].sd[0] = static_cast<std::int32_t>(f);
            c.r[5].sd[0] = static_cast<std::int32_t>(to);
            c.r[6].sd[0] = static_cast<std::int32_t>(out);
            c.r[7].sd[0] = static_cast<std::int32_t>(j);
            c.r[2].sd[0] = static_cast<std::int32_t>(0x003AB548u + j * 4u);
            c.f[12] = load<std::uint32_t>(table + 0x18u + j * 4u);
            c.r[29].sd[0] = static_cast<std::int32_t>(frame);
            const std::int32_t took = t5_upd_keep_out(c);
            c.r[29].sd[0] = static_cast<std::int32_t>(sp);
            n += 107 + (took >= 0 ? took : guest(c, 0x00206E08u, kFrame));
            if (c.r[2].d[0]) moved = any = true, n += 2;
            const std::uint8_t *const o = pframe + 0x60u + j * 16u;
            step.w[0] = bits_of(sub(ldf(o), lane(p[j], 0)));
            step.w[1] = 0u;
            step.w[2] = bits_of(sub(ldf(o + 8), lane(p[j], 2)));
            step.w[3] = 0u;
            const float dx = lane(step, 0), dz = lane(step, 2);
            for (unsigned k = 0; k < 6; ++k) {
                set_lane(p[k], 0, add(lane(p[k], 0), dx));
                set_lane(p[k], 1, add(lane(p[k], 1), 0.0f));
                set_lane(p[k], 2, add(lane(p[k], 2), dz));
                set_lane(p[k], 3, add(lane(p[k], 3), 0.0f));
            }
        }
        n += 2;
        if (!moved) break;
        if (++round >= 100u) {
            n += 4;
            break;
        }
        n += 4;
    }
    Reg128 d{};
    auto &vf = c.vu0.vf;
    n += 2;
    if (any) {
        n += 2 + 4 + 5;
        if (static_cast<std::int16_t>(load<std::uint16_t>(pf + 0x148))) {
            n += 5;
            if (static_cast<std::int16_t>(load<std::uint16_t>(pf + 0x9E)) != 1) store<std::uint16_t>(pf + 0x166, 1);
        }
        for (unsigned k = 0; k < 4; ++k) d.w[k] = bits_of(sub(lane(p[0], k), lane(first, k)));
        vf[16] = d;
        vf[31] = first;
        d.w[1] = 0u;
        d.w[3] = 0u;
    } else {
        vf[16] = p[5];
        vf[31] = step;
    }
    for (unsigned j = 0; j < 6; ++j) put128(pf + 0x5D0u + j * 16u, p[j]);
    put128(pf + 0x650u, d);
    return n + 2 + 48 + 5 + 12;
}

namespace {

// 0025C210  void quat_rows(Matrix *m (a0), const Quat *q (a1)): the three rows of the turn of the quaternion (x, y, z, w)
// (w of each 0), and 1.0 at +0x3C. On the vector unit: what it leaves there is in leave().
struct Turn {
    float x2, y2, z2, xx, yy, zz, xw, yw, zw, xy, yz, zx;
    std::uint32_t w;  // (the quaternion's w)
    float m[3][3];
};

inline void turn_of(const std::uint8_t *q, Turn &t) {
    const float x = ldf(q), y = ldf(q + 4), z = ldf(q + 8), w = ldf(q + 12);
    t.w = bits_of(w);
    t.x2 = add(x, x), t.y2 = add(y, y), t.z2 = add(z, z);
    const float sy = add(0.0f, y), sz = add(0.0f, z), sx = add(0.0f, x);
    t.xx = mul(t.x2, x), t.yy = mul(t.y2, y), t.zz = mul(t.z2, z);
    t.xw = mul(t.x2, w), t.yw = mul(t.y2, w), t.zw = mul(t.z2, w);
    t.xy = mul(t.x2, sy), t.yz = mul(t.y2, sz), t.zx = mul(t.z2, sx);
    t.m[0][0] = msub(sub(1.0f, t.yy), 1.0f, t.zz);
    t.m[0][1] = msub(add(0.0f, t.xy), 1.0f, t.zw);
    t.m[0][2] = add(t.zx, t.yw);
    t.m[1][0] = add(t.xy, t.zw);
    t.m[1][1] = msub(sub(1.0f, t.xx), 1.0f, t.zz);
    t.m[1][2] = msub(add(0.0f, t.yz), 1.0f, t.xw);
    t.m[2][0] = msub(add(0.0f, t.zx), 1.0f, t.yw);
    t.m[2][1] = add(t.yz, t.xw);
    t.m[2][2] = msub(sub(1.0f, t.xx), 1.0f, t.yy);
}

// (the vector unit's registers as 0x25C210 leaves them: VF12 .. VF18 and ACC's x, y, z; the w of VF14, VF17 and ACC
// it does not touch, the w of VF12 a product of 0 and what was there)
inline void leave(Cpu &c, const Turn &t) {
    auto &vf = c.vu0.vf;
    const auto set = [](Reg128 &r, float a, float b, float d) {
        r.w[0] = bits_of(a);
        r.w[1] = bits_of(b);
        r.w[2] = bits_of(d);
    };
    set(vf[12], t.xy, t.yz, t.zx);
    vf[12].w[3] &= 0x80000000u;
    set(vf[13], t.xx, t.yy, t.zz);
    vf[13].w[3] = t.w & 0x80000000u;
    set(vf[14], t.xw, t.yw, t.zw);
    set(vf[15], t.m[2][0], t.m[2][1], t.m[2][2]);
    vf[15].w[3] = 0u;
    set(vf[16], t.m[1][0], t.m[1][1], t.m[1][2]);
    vf[16].w[3] = 0u;
    set(vf[17], 1.0f, 1.0f, 1.0f);
    set(vf[18], t.x2, t.y2, t.z2);
    vf[18].w[3] = 0u;
    set(c.vu0.acc, add(0.0f, t.zx), sub(1.0f, t.xx), sub(1.0f, t.xx));
}

// 0025E718  void quats(Quat out[15] (a0), Fighter *f (a1), int which (a2)): the fighter's 15 turns of the set `which`
// for its animation's place. When the place (the record at f + 0x834 + 20 which: a time, two halfwords) is the one of
// the slot at 0x16E750 + 8 (2 f->index + which) (the times within gp - 29832), the 15 kept at model + 0x44 (+ 0xF0
// which); else worked out (0x25E530 / 0x25CB90, blended into the kept ones by 0x25C440), the game's code. The place
// of the first of the 15: kept ones (their quadwords one after another from there) or nothing (out was written).
inline bool quats_kept(Cpu &c, std::uint32_t f, std::uint32_t which, std::uint32_t &first, std::int32_t &n) {
    const std::uint32_t e = f + which * 20u;
    const std::int32_t index = static_cast<std::int16_t>(rd16(f + 0x12u));
    const std::uint32_t slot = 0x0016E750u + static_cast<std::uint32_t>(index * 2 + static_cast<std::int32_t>(which)) * 8u;
    const std::uint8_t *const kept = span(slot, 8), *const now = span(e + 0x834u, 8);
    if (!kept || !now) return false;
    const float gap = absf(sub(ldf(kept), ldf(now)));
    if (!lt(gap, from_bits(rd32(c.r[28].w[0] - 29832u)))) return false;
    if (load<std::uint16_t>(kept + 6) != load<std::uint16_t>(now + 6) || load<std::uint16_t>(kept + 4) != load<std::uint16_t>(now + 4)) return false;
    first = rd32(rd32(f + 0x894u) + 0x44u) + which * 15u * 16u;
    if (first & 15u) return false;
    n += 228 + ((rd16(e + 0x838u) & 0x4000u) ? 1 : 0);
    return true;
}

}

// 0025E948  void pose_turns(Fighter *f (a0)): the fighter's two sets of 15 turns (0x25E718 with 0 and 1) made into
// matrices (0x25C210): the first set into the rows of bones 51 .. 65 (model + 0x1C, 0x90 bytes each, from +0x1CB0;
// +0x3C of each 1.0), the second into bones 66 .. 80 (from +0x2520) with the turn's y and z mirrored: for bones 0, 3,
// 6 ... the rows (m00, -m01, m02), (-m10, m11, -m12), (m20, -m21, m22), for the others (m00, -m01, -m02),
// (-m10, m11, m12), (-m20, m21, m22) (by the jump table at 0x472670; the negated rows' w -0). 0x25E718 on a slot
// that has not got its place is the game's code. Reads sp, gp.
std::int32_t t5_logic_pose_turns(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], sp = c.r[29].w[0];
    constexpr std::uint32_t kFrame = 0x170u;
    const std::uint32_t frame = sp - kFrame;
    if (!span(f, 0x898) || !span(frame, kFrame) || (sp & 15u)) return -1;
    const std::uint32_t bones = rd32(rd32(f + 0x894u) + 0x1Cu);
    std::uint8_t *const set0 = span(bones + 0x1CB0u, 15u * 0x90u), *const set1 = span(bones + 0x2520u, 15u * 0x90u);
    if (!set0 || !set1 || (bones & 15u)) return -1;
    std::int32_t n = 13 + 9 + 4 + 5 + 10 + 9 + 5;
    const auto quats = [&](std::uint32_t which, const std::uint8_t *&q) {
        std::uint32_t first;
        if (quats_kept(c, f, which, first, n)) {
            q = span(first, 15u * 16u);
            if (q) return;
        }
        c.r[4].sd[0] = static_cast<std::int32_t>(frame);
        c.r[5].sd[0] = static_cast<std::int32_t>(f);
        c.r[6].sd[0] = static_cast<std::int32_t>(which);
        n += guest(c, 0x0025E718u, kFrame);
        q = span(frame, 15u * 16u);
    };
    const std::uint8_t *q;
    quats(0, q);
    Turn t;
    for (unsigned i = 0; i < 15; ++i) {
        turn_of(q + i * 16u, t);
        std::uint8_t *const o = set0 + i * 0x90u;
        for (unsigned r = 0; r < 3; ++r) {
            stf(o + r * 16u, t.m[r][0]);
            stf(o + r * 16u + 4, t.m[r][1]);
            stf(o + r * 16u + 8, t.m[r][2]);
            store<std::uint32_t>(o + r * 16u + 12, 0u);
        }
        store<std::uint32_t>(o + 0x3C, 0x3F800000u);
    }
    n += 42 * 15;
    {
        std::uint32_t first;
        const bool kept = quats_kept(c, f, 1, first, n);
        const std::uint8_t *const k = kept ? span(first, 15u * 16u) : nullptr;
        if (k) {
            q = k;
        } else {
            leave(c, t);
            c.r[4].sd[0] = static_cast<std::int32_t>(frame);
            c.r[5].sd[0] = static_cast<std::int32_t>(f);
            c.r[6].sd[0] = 1;
            n += guest(c, 0x0025E718u, kFrame);
            q = span(frame, 15u * 16u);
        }
    }
    constexpr std::uint32_t kMinusZero = 0x80000000u;
    for (unsigned i = 0; i < 15; ++i) {
        turn_of(q + i * 16u, t);
        std::uint8_t *const o = set1 + i * 0x90u;
        const float(&m)[3][3] = t.m;
        const auto neg = [](float v) { return from_bits(bits_of(v) ^ 0x80000000u); };
        const auto by_minus_one = [](float v) { return mul(v, -1.0f); };
        if (i % 3u == 0u) {
            stf(o, m[0][0]), stf(o + 4, neg(m[0][1])), stf(o + 8, m[0][2]), store<std::uint32_t>(o + 12, 0u);
            stf(o + 16, by_minus_one(m[1][0])), stf(o + 20, by_minus_one(neg(m[1][1]))), stf(o + 24, by_minus_one(m[1][2]));
            store<std::uint32_t>(o + 28, kMinusZero);
            stf(o + 32, m[2][0]), stf(o + 36, neg(m[2][1])), stf(o + 40, m[2][2]), store<std::uint32_t>(o + 44, 0u);
            n += 74;
        } else {
            stf(o, m[0][0]), stf(o + 4, neg(m[0][1])), stf(o + 8, neg(m[0][2])), store<std::uint32_t>(o + 12, 0u);
            stf(o + 16, by_minus_one(m[1][0])), stf(o + 20, by_minus_one(neg(m[1][1]))), stf(o + 24, by_minus_one(neg(m[1][2])));
            store<std::uint32_t>(o + 28, kMinusZero);
            stf(o + 32, by_minus_one(m[2][0])), stf(o + 36, by_minus_one(neg(m[2][1]))), stf(o + 40, by_minus_one(neg(m[2][2])));
            store<std::uint32_t>(o + 44, kMinusZero);
            n += 93;
        }
    }
    // (the last, bone 80's, of the others: VF16 the third row as stored)
    leave(c, t);
    for (unsigned k = 0; k < 4; ++k) c.vu0.vf[16].w[k] = load<std::uint32_t>(set1 + 14u * 0x90u + 32u + k * 4u);
    return n;
}

namespace {

struct Quad {
    float v[4];
};

[[gnu::always_inline]] inline Quad quad_at(const std::uint8_t *p) { return {{ldf(p), ldf(p + 4), ldf(p + 8), ldf(p + 12)}}; }
[[gnu::always_inline]] inline void put(std::uint8_t *p, const Quad &q) {
    for (unsigned k = 0; k < 4; ++k) stf(p + k * 4u, q.v[k]);
}
[[gnu::always_inline]] inline Quad plus(const Quad &a, const Quad &b) {
    return {{add(a.v[0], b.v[0]), add(a.v[1], b.v[1]), add(a.v[2], b.v[2]), add(a.v[3], b.v[3])}};
}
[[gnu::always_inline]] inline Quad less(const Quad &a, const Quad &b) {
    return {{sub(a.v[0], b.v[0]), sub(a.v[1], b.v[1]), sub(a.v[2], b.v[2]), sub(a.v[3], b.v[3])}};
}
[[gnu::always_inline]] inline Quad times(const Quad &a, float k) { return {{mul(a.v[0], k), mul(a.v[1], k), mul(a.v[2], k), mul(a.v[3], k)}}; }

}

// 002BEFC8  bool point_step(Vector *p (a0), const Vector *a (a1), const Vector *b (a2, or 0), int i (a3), int bit (t0),
// int still (t1), int j (t2), float lift (f12)): one point of a strand (the records at 0x177B90 + 0x8C0 j + 0x460 i: +0x70
// bit, 0x70 bytes each; the flags at +0x3B0 / +0x3C0 / +0x3C4 of the set, the ground's kind and heights at +0x3D0 +
// 12 bit). The point moves by its speed (+0x00) from p plus the offset at +0x50; a and b move by it too; unless still,
// the speed grows by gp - 28044 of itself. The ground under a (0x22E0B0, here host code) plus lift, kept at +0x40 .. +0x48
// while the point stays within 10 of where it was looked for, holds it and a up (and makes the speed what it moved,
// times gp - 28040), b over gp - 13568 plus lift likewise (gp - 28036); bit `bit` of +0x3B0 where a / b come within 28
// of it. On ground of the kind 0x09 (the kind's bits 24 .. 27) the ceiling at a, 0x22D9C8 (the game's code), into +0x3C0.
// The point goes to where it moved if that is 1 or more from p (v0 = 1). Reads sp, gp.
std::int32_t t5_logic_point_step(Cpu &c) {
    const std::uint32_t pp = c.r[4].w[0], pa = c.r[5].w[0], pb = c.r[6].w[0], i = c.r[7].w[0], bit = c.r[8].w[0], j = c.r[10].w[0], sp = c.r[29].w[0], gp = c.r[28].w[0];
    constexpr std::uint32_t kFrame = 0xB0u;
    const std::uint32_t frame = sp - kFrame;
    const std::uint32_t set = 0x00177B90u + j * 0x8C0u + i * 0x460u, rec = set + bit * 0x70u, kinda = set + bit * 12u + 0x3D0u;
    std::uint8_t *const p = span(pp, 16), *const r = span(rec, 0x70), *const s = span(set, 0x3C8), *const g = span(kinda, 12),
                        *const fr = span(frame, kFrame);
    const bool with_b = c.r[6].d[0] != 0;
    const std::uint8_t *const a = span(pa & ~15u, 16), *const b = with_b ? span(pb & ~15u, 16) : nullptr;
    if (!p || !r || !s || !g || !fr || !a || (with_b && !b) || ((pp | rec | sp) & 15u)) return -1;
    const float lift = c.f[12].v;
    const std::uint32_t mask = 1u << (bit & 31u);
    std::int32_t n = 49 + 5 + 6 + 5 + 5 + 5 + 2 + 2 + 3 + 7 + 5 + 9 + 7 + 3 + 2 + 5 + 3 + 5 + 3 + 10 + 5 + 14;
    const Quad was = quad_at(p);
    Quad nq = was;
    {
        const Quad off = quad_at(r + 0x50);
        for (unsigned k = 0; k < 3; ++k) nq.v[k] = add(nq.v[k], off.v[k]);
    }
    const Quad o = nq;
    // (v0 went through it as a quadword: its upper half stays, unless the game's code called below changes it)
    c.r[2].w[2] = bits_of(o.v[2]);
    c.r[2].w[3] = bits_of(o.v[3]);
    Quad speed = quad_at(r);
    nq = plus(nq, speed);
    Quad t = plus(quad_at(a), speed), u{};
    if (b) u = plus(quad_at(b), speed), n += 8;
    if (!c.r[9].d[0]) {
        const Quad more = times(speed, from_bits(rd32(gp - 28044u)));
        put(r + 0x10, more);
        speed = plus(speed, more);
        put(r, speed);
        n += 21;
    }
    // (the ground under a)
    std::uint32_t height;
    {
        const std::int32_t took = ground(c, t.v[0], t.v[2], g, height);
        if (took >= 0) {
            n += took;
        } else {
            put(fr + 0x20, t);
            c.r[4].sd[0] = static_cast<std::int32_t>(kinda);
            c.r[5].sd[0] = static_cast<std::int32_t>(frame + 0x20u);
            n += guest(c, 0x0022E0B0u, kFrame);
            height = c.f[0];
        }
    }
    store<std::uint32_t>(g + 4, height);
    float top = add(from_bits(height), lift);
    bool held;
    {
        const float dx = sub(nq.v[0], ldf(r + 0x40)), dz = sub(nq.v[2], ldf(r + 0x48));
        held = lt(madd(mul(dx, dx), dz, dz), 100.0f);
        const float kept = ldf(r + 0x44);
        if (held && lt(10.0f, absf(sub(top, kept)))) {
            top = kept;
            n += 8 + 2;
        } else {
            stf(r + 0x40, nq.v[0]);
            stf(r + 0x48, nq.v[2]);
            stf(r + 0x44, top);
            n += held ? 8 + 6 : 5;
        }
    }
    const auto touch = [&](std::uint32_t off) { store<std::uint32_t>(s + off, load<std::uint32_t>(s + off) | mask); };
    if (lt(t.v[1], add(top, 28.0f))) touch(0x3B0), n += 4;
    if (lt(t.v[1], top)) {
        const float d = sub(top, t.v[1]);
        nq.v[1] = add(nq.v[1], d);
        if (b) u.v[1] = add(u.v[1], d), n += 3;
        t.v[1] = add(t.v[1], d);
        store<std::uint32_t>(r + 0x14, 0u);
        speed = times(less(nq, o), from_bits(rd32(gp - 28040u)));
        put(r, speed);
        n += 4 + 7 + 5 + 4 + 6;
    }
    if (b) {
        top = add(from_bits(rd32(gp - 13568u)), lift);
        n += 2 + 7 + 2;
        if (held) {
            if (lt(10.0f, absf(sub(top, ldf(r + 0x44))))) {
                top = ldf(r + 0x4C);
                n += 7 + 2;
            } else {
                stf(r + 0x4C, top);
                n += 8;
            }
        } else {
            stf(r + 0x4C, top);
            n += 1;
        }
        if (lt(u.v[1], add(top, 28.0f))) touch(0x3B0), n += 4;
        if (lt(u.v[1], top)) {
            const float d = sub(top, u.v[1]);
            store<std::uint32_t>(r + 0x14, 0u);
            t.v[1] = add(t.v[1], d);
            nq.v[1] = add(nq.v[1], d);
            speed = times(less(nq, o), from_bits(rd32(gp - 28036u)));
            put(r, speed);
            n += 12 + 5 + 4 + 6 + 1;
        } else {
            n += 1;
        }
    } else {
        n += 1;
    }
    if ((load<std::uint32_t>(g) & 0x0F000000u) == 0x09000000u) {
        // (the ceiling: the game's code)
        const float py = ldf(p + 4);
        n += -1 + 2;
        bool ask = true;
        if (held) {
            if (lt(10.0f, absf(sub(py, ldf(r + 0x60))))) {
                n += 7 + 2;
            } else {
                store<std::uint32_t>(s + 0x3C0, load<std::uint32_t>(s + 0x3C0) | (load<std::uint32_t>(s + 0x3C4) & mask));
                ask = false;
                n += 8 + 6 + 1;
            }
        } else {
            n += 1;
        }
        if (ask) {
            stf(r + 0x60, py);
            put(fr + 0x10, nq);
            put(fr + 0x20, t);
            c.r[4].sd[0] = static_cast<std::int32_t>(frame + 0x20u);
            c.r[5].sd[0] = 1;
            n += 4 + guest(c, 0x0022D9C8u, kFrame) + 5 + 1;
            const float ceiling = c.f[0].v;
            stf(g + 8, ceiling);
            if (lt(t.v[1], add(ceiling, lift))) touch(0x3C0), n += 6;
        }
    }
    // (whether the point moved 1 or more)
    const Quad gap = less(was, nq);
    float acc = mul(gap.v[0], gap.v[0]);
    acc = madd(acc, gap.v[1], gap.v[1]);
    c.f[0].v = madd(acc, gap.v[2], gap.v[2]);
    if (lt(c.f[0].v, 1.0f)) {
        c.r[2].d[0] = 0;
        return n - 3;
    }
    put(p, nq);
    c.r[2].d[0] = 1;
    return n;
}

std::int32_t t5_upd_consider(Cpu &c);

// 00224590  void things_near(int which (a0), const Thing *q (a1), int always (a2)): the stage's things whose cells of
// the grid of set `which` (the record at 0x3ADC40 + 12 which: +0x00 the grid's placement, a matrix; +0x44 the grid: +0
// columns, +4 rows, +8 the side of a cell, +0x0C the cells, 28 bytes each, +4 of each the first of a ring of links
// back to it, a link +0 the thing, +4 the next) meet q's shape, each given to 0x224518 (t5_upd_consider), which lists
// them at 0x3AD420 (emptied first). Unless always, nothing when the word at 0x3ADC64 is set. The shape's handler from
// the table at 0x467080 by q + 0x70; here only 2 (0x222DE0: the circle of radius q + 0x40 about q + 0x30, seen in the
// grid's frame, against each cell of the square about it: the cell's square widened by the radius, at a corner the
// circle of radius + half a diagonal, 0x2214A0). Other shapes: not taken. Reads sp, gp.
std::int32_t t5_logic_things_near(Cpu &c) {
    const std::uint32_t which = c.r[4].w[0], q = c.r[5].w[0], sp = c.r[29].w[0];
    std::uint8_t *const pq = span(q, 0x74);
    if (!pq || (sp & 15u) || (q & 15u)) return -1;
    const std::uint32_t shape = load<std::uint32_t>(pq + 0x70);
    if (shape != 2u || rd32(0x00467088u) != 0x00222DE0u) return -1;
    const std::uint32_t d = rd32(0x003ADC40u + which * 12u);
    const std::uint8_t *const pd = span(d & ~15u, 0x48);
    if (!pd || (d & 15u)) return -1;
    const std::uint32_t grid = load<std::uint32_t>(pd + 0x44);
    const std::uint8_t *const pg = span(grid, 12);
    if (!pg) return -1;
    constexpr std::uint32_t kOuter = 0x70u, kInner = 0x1D0u;
    const std::uint32_t inner = sp - kOuter - kInner;  // (0x222DE0's sp)
    std::uint8_t *const frame = span(inner, kInner + kOuter);
    if (!frame) return -1;
    std::uint8_t *const list = PS2_RAM + 0x003AD420u;
    store<std::uint32_t>(list + 0x7F8, 0x003AD420u);
    store<std::uint32_t>(list + 0x800, 0u);
    std::int32_t n = 15 + 6;
    if (!c.r[6].d[0]) {
        n += 7;
        if (const std::uint32_t held = rd32(0x003ADC64u)) {
            c.r[2].sd[0] = static_cast<std::int32_t>(held);
            return n + 5;
        }
    }
    n += 17 + 6;
    // 0x222DE0 (grid, the placement and q)
    const std::int32_t cols = static_cast<std::int32_t>(load<std::uint32_t>(pg)), rows = static_cast<std::int32_t>(load<std::uint32_t>(pg + 4));
    const float side = ldf(pg + 8), half = mul(side, 0.5f);
    const float fcols = from_bits(fp::cvt_s_w(static_cast<std::uint32_t>(cols))), frows = from_bits(fp::cvt_s_w(static_cast<std::uint32_t>(rows)));
    const float left = neg(mul(fcols, half)), back = neg(mul(frows, half));
    // (q's centre in the grid's frame: the placement's turn transposed, and minus the turn of its place)
    float m[4][4];
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) m[i][k] = ldf(pd + i * 16u + k * 4u);
    float inv[3];
    for (unsigned k = 0; k < 3; ++k) inv[k] = msub(msub(msub(add(0.0f, 0.0f), m[k][0], m[3][0]), m[k][1], m[3][1]), m[k][2], m[3][2]);
    const Vec cq = vec_at(pq + 0x30);
    const auto local = [&](unsigned k) {
        float acc = mul(m[k][0], cq.x);
        acc = madd(acc, m[k][1], cq.y);
        acc = madd(acc, m[k][2], cq.z);
        return madd(acc, inv[k], cq.w);
    };
    const float lx = local(0), lz = local(2), radius = ldf(pq + 0x40);
    n += 35 + 2 + 39 + 26 + 7 + 8 + 7 + 36;
    // (the cells of the square about it, clamped to the grid)
    const auto cell = [&](float at, float origin, float count, std::int32_t last) -> std::int32_t {
        const float from = sub(at, origin);
        if (lt(from, 0.0f)) return 0;
        n += 4;
        if (le(mul(count, side), from)) return last;
        n += 5;
        return static_cast<std::int32_t>(fp::cvt_w_s(bits_of(quotient(c, from, side))));
    };
    const std::int32_t x0 = cell(sub(lx, radius), left, fcols, cols - 1), z0 = cell(sub(lz, radius), back, frows, rows - 1);
    const std::int32_t x1 = cell(add(lx, radius), left, fcols, cols - 1), z1 = cell(add(lz, radius), back, frows, rows - 1);
    // (v0 as the game's function leaves it: the low word the last test, the upper half from a quadword of the placement
    // it went through: its third row's y and 0, or, once a cell has been met, its first row's z and w; HI and LO the
    // last cell's row times the columns)
    c.r[2].w[2] = load<std::uint32_t>(pd + 0x24);
    c.r[2].w[3] = 0u;
    if (z1 < z0) {
        c.r[2].sd[0] = x0;
        return n + 18;
    }
    n += 2;
    // (the query as the things see it: the placement, q, and two words of 0, in 0x222DE0's frame at +0x40)
    const std::uint32_t asked = inner + 0x40u;
    bool written = false;
    const float first_x = add(left, half), first_z = add(back, half);
    float cz = add(first_z, mul(side, from_bits(fp::cvt_s_w(static_cast<std::uint32_t>(z0)))));
    const float limit = add(half, radius);
    for (std::int32_t z = z0; z <= z1; ++z) {
        n += 9;
        float cx = add(first_x, mul(side, from_bits(fp::cvt_s_w(static_cast<std::uint32_t>(x0)))));
        if (x1 >= x0) n += 3;
        for (std::int32_t x = x0; x <= x1; ++x) {
            // 0x2214A0: the cell's square, widened by the radius, or the circle about its corner
            const float dx = absf(sub(lx, cx)), dz = absf(sub(lz, cz));
            bool meets;
            n += 9 + 16 + 2;
            if (le(dx, half)) {
                meets = le(dz, limit);
                n += 3 + (meets ? 3 : 4);
            } else if (le(dz, half)) {
                meets = le(dx, limit);
                n += 4 + (meets ? 3 : 4);
            } else {
                float acc = mul(half, half);
                const float diagonal = from_bits(fp::ee::sqrt(c.fcr31, bits_of(madd(acc, half, half))));
                const float reach = add(radius, diagonal), r2 = mul(reach, reach);
                acc = mul(dx, dx);
                meets = le(madd(acc, dz, dz), r2);
                n += 3 + 12 + 2;
            }
            if (meets) {
                if (!written) {
                    std::uint8_t *const a = frame + 0x40;
                    std::memcpy(a, pd, 64);
                    store<std::uint32_t>(a + 0x40, q);
                    store<std::uint32_t>(a + 0x44, 0u);
                    store<std::uint32_t>(a + 0x48, 0u);
                    written = true;
                }
                n += 35;
                const std::int32_t xi = x < cols ? x : cols - 1, zi = z < rows ? z : rows - 1;
                {
                    const std::int64_t product = static_cast<std::int64_t>(zi) * cols;
                    c.lo.sd[0] = static_cast<std::int32_t>(static_cast<std::uint32_t>(product));
                    c.hi.sd[0] = static_cast<std::int32_t>(static_cast<std::uint32_t>(static_cast<std::uint64_t>(product) >> 32));
                }
                const std::uint32_t head = grid + 0x0Cu + static_cast<std::uint32_t>(zi * cols + xi) * 28u;
                std::uint32_t link = rd32(head + 4u);
                do {
                    const std::uint8_t *const l = span(link, 8);
                    if (!l) return -1;
                    c.r[4].sd[0] = static_cast<std::int32_t>(load<std::uint32_t>(l));
                    c.r[5].sd[0] = static_cast<std::int32_t>(asked);
                    std::int32_t took = t5_upd_consider(c);
                    if (took < 0) {
                        // (the rest of the frame's words there as the game's function has them: 1, the link, 0, the
                        // square's far z, 1)
                        std::uint8_t *const a = frame + 0x40;
                        store<std::uint32_t>(a + 0x4C, 0x3F800000u);
                        store<std::uint32_t>(a + 0x50, link);
                        store<std::uint32_t>(a + 0x54, 0u);
                        stf(a + 0x58, add(lz, radius));
                        store<std::uint32_t>(a + 0x5C, 0x3F800000u);
                        const std::uint64_t was = c.r[29].d[0];
                        c.r[29].sd[0] = static_cast<std::int32_t>(inner);
                        took = ee::call_guest(c, 0x00224518u);
                        c.r[29].d[0] = was;
                    }
                    n += 13 + took;
                    link = rd32(link + 4u);
                } while (link != head);
            }
            n += 7;
            cx = add(cx, side);
        }
        n += 7 + 2;
        cz = add(cz, side);
    }
    if (written) {
        c.r[2].w[2] = load<std::uint32_t>(pd + 0x08);
        c.r[2].w[3] = load<std::uint32_t>(pd + 0x0C);
    }
    c.r[2].d[0] = 1;
    return n - 2 + 2 + 17;
}

std::int32_t t5_angle(Cpu &c);
std::int32_t t5_matmul(Cpu &c);

namespace {

[[gnu::always_inline]] inline float root(Cpu &c, float a) { return from_bits(fp::ee::sqrt(c.fcr31, bits_of(a))); }
[[gnu::always_inline]] inline float over(Cpu &c, float a, float b) { return from_bits(fp::ee::div(c.fcr31, bits_of(a), bits_of(b))); }

// (a matrix of four rows into the game's memory)
inline void put_rows(std::uint8_t *p, const float (&m)[4][4]) {
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) stf(p + i * 16u + k * 4u, m[i][k]);
}

// 002124E8 (t5_matmul) on places of the game's memory: out = a * b; the count
inline std::int32_t product(Cpu &c, std::uint32_t out, std::uint32_t a, std::uint32_t b, std::uint32_t frame_sp) {
    c.r[4].sd[0] = static_cast<std::int32_t>(out);
    c.r[5].sd[0] = static_cast<std::int32_t>(a);
    c.r[6].sd[0] = static_cast<std::int32_t>(b);
    const std::int32_t took = t5_matmul(c);
    if (took >= 0) return took;
    const std::uint64_t was = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(frame_sp);
    const std::int32_t n = ee::call_guest(c, 0x002124E8u);
    c.r[29].d[0] = was;
    return n;
}

}

// 002BE848  void reach(int i (a0), int k1 (a1), int k2 (a2), const Matrix *m (a3), Matrix *upper (t0), Matrix *lower
// (t1), const Vector *target (t2), int flip (t3), int j (the caller's stack +0)): two bones of lengths L1 = the float
// at set + 0x444 + 4 k1 and L2 = set + 0x444 + 4 k2 (set = 0x177B90 + 0x460 i + 0x8C0 j) made to reach the target
// (seen from m's frame: the target less m's place, by m's rows) by the law of cosines. upper's first rows are first
// turned to the plane of the target (from the angle of lower's (x, -y), 0x2DD030, by the table of sines at 0x182B80,
// 0x2DCFF0: the way to the elbow); then upper turned by the first angle, lower by the second (each a turn about z,
// 0x2124E8). Out of reach (L1 + L2 not over the distance): nothing more; too near (|L1 - L2| not under it): lower's
// first two rows negated. flip: the other of the two elbows. Reads sp, gp.
std::int32_t t5_logic_reach(Cpu &c) {
    const std::uint32_t i = c.r[4].w[0], k1 = c.r[5].w[0], k2 = c.r[6].w[0], pm = c.r[7].w[0], up = c.r[8].w[0], lo = c.r[9].w[0],
                        pt = c.r[10].w[0], sp = c.r[29].w[0], gp = c.r[28].w[0];
    const bool flip = c.r[11].w[0] != 0;
    constexpr std::uint32_t kFrame = 0x1F0u;
    const std::uint32_t frame = sp - kFrame;
    std::uint8_t *const fr = span(frame, kFrame + 4u);
    const std::uint8_t *const m = span(pm & ~15u, 0x40), *const target = span(pt & ~15u, 16);
    std::uint8_t *const u = span(up, 0x40), *const l = span(lo, 0x40);
    if (!fr || !m || !target || !u || !l || ((pm | up | lo | sp) & 15u)) return -1;
    const std::uint32_t j = load<std::uint32_t>(fr + kFrame);
    const std::uint32_t set = 0x00177B90u + j * 0x8C0u + i * 0x460u;
    const std::uint8_t *const p1 = span(set + 0x444u + k1 * 4u, 4), *const p2 = span(set + 0x444u + k2 * 4u, 4);
    if (!p1 || !p2) return -1;
    const float L1 = ldf(p1), L2 = ldf(p2);
    std::int32_t n = 96 + 53 + 23 + 13 + 12 + 9 + 16 + 5 + 13 + 14 + 4 + 1 + 3;
    // (the target from m's place, by m's rows)
    float d[4];
    for (unsigned k = 0; k < 4; ++k) d[k] = sub(ldf(target + k * 4u), ldf(m + 0x30 + k * 4u));
    const auto row = [&](unsigned r) {
        const std::uint8_t *const q = m + r * 16u;
        return add(add(mul(d[0], ldf(q)), mul(d[1], ldf(q + 4))), mul(d[2], ldf(q + 8)));
    };
    const float lp[4] = {row(0), row(1), row(2), 1.0f};
    // 0x2DD030: the angle of lower's (x, -y)
    c.f[12].v = neg(ldf(l + 4));
    c.f[13].v = ldf(l);
    {
        const std::int32_t took = t5_angle(c);
        n += took >= 0 ? took : guest(c, 0x002DD030u, kFrame);
    }
    const float spread = msub(mul(L1, L1), L2, L2);
    // 0x2DCFF0: its sine and cosine from the table (64 steps a row: the row's sine, cosine and their steps)
    const std::uint32_t steps = fp::cvt_w_s(bits_of(mul(c.f[0].v, from_bits(rd32(gp - 28056u)))));
    const std::uint8_t *const t = span(0x00182B80u + ((steps & 0xFFC0u) >> 2), 16);
    if (!t) return -1;
    const float part = from_bits(fp::cvt_s_w(steps & 0x3Fu));
    const float sine = madd(mul(part, ldf(t + 8)), ldf(t), 1.0f), cosine = madd(mul(part, ldf(t + 12)), ldf(t + 4), 1.0f);
    // (the way to the elbow: upper's first row by L2 cos + L1, less its second by L2 sin)
    float a[4][4];
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned k = 0; k < 4; ++k) a[r][k] = ldf(u + r * 16u + k * 4u);
    const float f1 = add(mul(L2, cosine), L1), f2 = mul(L2, sine);
    float e[4], q2[4];
    for (unsigned k = 0; k < 4; ++k) q2[k] = mul(a[1][k], f2);
    for (unsigned k = 0; k < 4; ++k) e[k] = sub(mul(a[0][k], f1), q2[k]);
    float slot = e[1];  // (the frame's word at +0x134, which the game's function reads again further on)
    // (U, V, W: the turn to the target's plane, rows of a matrix whose fourth row is (0, 0, 0, 1))
    float uv[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    if (lt(madd(madd(mul(e[0], e[0]), e[1], e[1]), e[2], e[2]), from_bits(rd32(gp - 28052u)))) {
        for (unsigned k = 0; k < 4; ++k) {
            if (flip) uv[0][k] = a[1][k], uv[1][k] = mul(a[0][k], -1.0f);
            else uv[0][k] = mul(a[1][k], -1.0f), uv[1][k] = a[0][k];
        }
        n += 16 + (flip ? 0 : 1);
    } else {
        const float e2 = madd(madd(mul(e[0], e[0]), e[1], e[1]), e[2], e[2]);
        const float r = from_bits(fp::ee::rsqrt(c.fcr31, 0x3F800000u, bits_of(e2)));
        uv[0][0] = mul(e[0], r), uv[0][1] = mul(e[1], r), uv[0][2] = mul(e[2], r), uv[0][3] = e[3];
        const float(&w)[4] = a[2];
        uv[1][0] = sub(mul(w[1], uv[0][2]), mul(w[2], uv[0][1]));
        uv[1][2] = sub(mul(w[0], uv[0][1]), mul(w[1], uv[0][0]));
        uv[1][1] = sub(mul(w[2], uv[0][0]), mul(w[0], uv[0][2]));
        n += 33;
    }
    for (unsigned k = 0; k < 4; ++k) uv[2][k] = a[2][k];
    // (the target from upper's place)
    float g[4];
    for (unsigned k = 0; k < 4; ++k) g[k] = sub(lp[k], a[3][k]);
    const float far2 = madd(madd(mul(g[0], g[0]), g[1], g[1]), g[2], g[2]);
    const float small = from_bits(rd32(gp - 28048u));
    float far = 0.0f;
    const auto rows3 = [&](std::uint8_t *p) {
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned k = 0; k < 4; ++k) stf(p + r * 16u + k * 4u, uv[r][k]);
    };
    const auto identity3 = [&](std::uint8_t *p) {
        std::memset(p, 0, 48);
        store<std::uint32_t>(p, 0x3F800000u);
        store<std::uint32_t>(p + 0x14, 0x3F800000u);
        store<std::uint32_t>(p + 0x28, 0x3F800000u);
    };
    if (lt(far2, small)) {
        rows3(u);
        rows3(l);
        n += 10;
    } else {
        far = root(c, far2);
        const float by = over(c, 1.0f, far);
        for (unsigned k = 0; k < 4; ++k) g[k] = mul(g[k], by);
        // (the axis: U x G; its w the frame's word left there)
        float x[4];
        x[0] = sub(mul(uv[0][1], g[2]), mul(uv[0][2], g[1]));
        x[2] = sub(mul(uv[0][0], g[1]), mul(uv[0][1], g[0]));
        x[1] = sub(mul(uv[0][2], g[0]), mul(uv[0][0], g[2]));
        x[3] = q2[3];
        slot = x[1];
        const float x2 = madd(madd(mul(x[0], x[0]), x[1], x[1]), x[2], x[2]);
        n += 17 + 33 + 4;
        if (lt(x2, small)) {
            rows3(u);
            identity3(l);
            n += 15 + 2 - 1;
        } else {
            const float s = root(c, x2);
            const float cs = madd(madd(mul(uv[0][0], g[0]), uv[0][1], g[1]), uv[0][2], g[2]);
            const float rest = sub(1.0f, cs), inv = over(c, 1.0f, s);
            slot = cs;
            for (unsigned k = 0; k < 4; ++k) x[k] = mul(x[k], inv);
            float h[4];
            for (unsigned k = 0; k < 4; ++k) h[k] = mul(x[k], rest);
            // (the turn about the axis by the angle between U and G: Rodrigues', rows of 0xE0 in the frame)
            float r3[4][4];
            r3[0][3] = x[3];
            r3[1][3] = 0.0f, r3[2][3] = 0.0f;
            for (unsigned k = 0; k < 4; ++k) r3[3][k] = a[3][k];
            const float xs = mul(x[0], s), zs = mul(x[2], s), ys = mul(x[1], s);
            const float zgx = mul(x[2], h[0]), ygy = mul(x[1], h[1]), xgy = mul(x[0], h[1]), zgz = mul(x[2], h[2]), xgx = mul(x[0], h[0]),
                        ygz = mul(x[1], h[2]);
            r3[1][0] = sub(xgy, zs);
            r3[2][2] = add(zgz, cs);
            r3[2][1] = sub(ygz, xs);
            r3[2][0] = add(zgx, ys);
            r3[0][0] = add(xgx, cs);
            r3[1][1] = add(ygy, cs);
            r3[0][1] = add(xgy, zs);
            r3[0][2] = sub(zgx, ys);
            r3[1][2] = add(ygz, xs);
            put_rows(fr + 0xE0, r3);
            put_rows(fr + 0x20, uv);
            n += 17 + 16 + 10 + 10 + 42 + 2 + 8;
            n += product(c, up, frame + 0xE0u, frame + 0x20u, frame);
            identity3(l);
        }
    }
    n += 1 + 3;
    if (le(add(L1, L2), far)) return n + 19;
    n += 5;
    if (le(far, absf(sub(L1, L2)))) {
        for (unsigned k = 0; k < 8; ++k) stf(l + k * 4u, mul(ldf(l + k * 4u), -1.0f));
        return n - 1 + 6 + 6 + 4 + 6 + 2 + 19;
    }
    // (the first angle: cos = (d^2 + L1^2 - L2^2) / (2 d L1), at most 1 and at least -1)
    const float twice = add(far, far);
    float c1 = over(c, add(far2, spread), mul(twice, L1)), s1;
    n += 10;
    if (lt(1.0f, c1)) {
        c1 = 1.0f, s1 = 0.0f;
        n += 3;
    } else if (lt(c1, -1.0f)) {
        c1 = -1.0f, s1 = 0.0f;
        n += 4 + 3;
    } else {
        s1 = root(c, sub(1.0f, mul(c1, c1)));
        if (flip) s1 = neg(s1);
        n += 5 + 6 + (flip ? 1 : 0);
    }
    {
        float r1[4][4] = {{c1, s1, 0, 0}, {neg(s1), c1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
        put_rows(fr + 0x60, r1);
        n += 18 + product(c, up, up, frame + 0x60u, frame);
    }
    // (the second: cos = (d^2 - L1^2 + L2^2) / (2 d L2); its test for -1 reads the frame's word at +0x134)
    float c2 = over(c, sub(far2, spread), mul(twice, L2)), s2;
    n += 7;
    if (lt(1.0f, c2)) {
        c2 = 1.0f, s2 = 0.0f;
        n += 3;
    } else if (lt(slot, -1.0f)) {
        c2 = -1.0f, s2 = 0.0f;
        n += 1 + 4 + 3;
    } else {
        s2 = root(c, sub(1.0f, mul(c2, c2)));
        n += 1 + 5 + 4;
    }
    n += 2;
    if (flip) s2 = neg(s2), n += 1;
    {
        const float b = add(mul(s1, c2), mul(c1, s2)), cc = sub(mul(c1, c2), mul(s1, s2));
        float r2[4][4] = {{cc, neg(b), 0, 0}, {b, cc, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
        put_rows(fr + 0xA0, r2);
        n += 26 + product(c, lo, lo, frame + 0xA0u, frame);
    }
    return n + 1 + 19;
}

// 00225CE8  bool all_ready(const int *list (a0), int base (a1)): whether every entry of the list (up to 0x99) plus base
// names a slot of the table at 0x1561CC (80 bytes each) whose first word is 3 (0x225888 each).
std::int32_t t5_logic_all_ready(Cpu &c) {
    std::uint32_t list = c.r[4].w[0];
    const std::uint32_t base = c.r[5].w[0];
    std::int32_t n = 10;
    std::uint32_t entry = rd32(list);
    if (entry == 0x99u) {
        c.r[2].d[0] = 1;
        return n + 7;
    }
    n += 2;
    for (;;) {
        const std::uint32_t slot = entry + base, row = slot * 80u;
        const std::uint8_t *const q = span(0x001561CCu + row, 4);
        if (!q) return -1;
        n += 13;
        list += 4;
        if (load<std::uint32_t>(q) != 3u) {
            c.r[2].d[0] = 0;
            return n + 6;
        }
        entry = rd32(list);
        n += 3;
        if (entry == 0x99u) {
            c.r[2].d[0] = 1;
            return n + 7;
        }
    }
}

}
