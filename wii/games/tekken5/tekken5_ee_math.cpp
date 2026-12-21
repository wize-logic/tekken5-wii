// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the fight's probe for walls around a fighter, and the game's small library of matrices and
// angles that it and many others lean on, written for the host (ps2/ee_native.hpp). The list that names them for
// eerecomp is tekken5_ee_math.txt. What a function leaves in registers nothing reads again is in the list, not here.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

// What 0x211CE8 leaves of an angle in VF28: the sine in x and the cosine in y (sine_cosine in tekken5_ee.hpp).
struct Turn {
    float sine, cosine;
};

// 0x211CE8 as the game's code leaves the machine. F12 becomes t = pi/2 - |angle| (by the angle's sign), F0 = 0, F1 =
// pi/2; v0 = 0x3AB6E0 (the coefficients), v1 = whether the angle is negative. In the vector unit: VF31 = (t², the
// upper word of t's register as MFC1 leaves it, the third and fourth words of v0, t), VF29 = (the polynomial's last
// terms in x, z and w, 1 - cosine² in y), VF28's x and y the sine and the cosine, ACC.y = 1, Q the root.
inline Turn turn_full(Cpu &c, float angle) {
    const float quarter = from_bits(rd32(c.r[28].w[0] - 31632u));
    const bool negative = lt(angle, 0.0f);
    const float t = negative ? settled(angle + quarter) : settled(quarter - angle);
    const std::uint8_t *const k = PS2_RAM + 0x003AB6E0u;
    const float tt = settled(t * t);
    float px = settled(settled(ldf(k) * t) * tt), py = settled(settled(ldf(k + 4) * t) * tt), pz = settled(settled(ldf(k + 8) * t) * tt);
    const float pw = settled(settled(ldf(k + 12) * t) * tt);
    px = settled(px * tt), py = settled(py * tt), pz = settled(pz * tt);
    float sum = settled(settled(0.0f + t) + pw);
    px = settled(px * tt), py = settled(py * tt);
    sum = settled(sum + pz);
    px = settled(px * tt);
    sum = settled(sum + py);
    sum = settled(sum + px);
    const float rest = settled(1.0f - sum * sum);
    const std::uint32_t root = fp::sqrt(bits_of(rest));
    const float sine = negative ? settled(0.0f - from_bits(root)) : settled(0.0f + from_bits(root));
    auto &vf = c.vu0.vf;
    const std::uint32_t tb = bits_of(t);
    vf[31].w[0] = bits_of(tt);
    vf[31].w[1] = (tb & 0x80000000u) ? 0xFFFFFFFFu : 0u;
    vf[31].w[2] = c.r[2].w[2];
    vf[31].w[3] = tb;
    vf[29].w[0] = bits_of(px), vf[29].w[1] = bits_of(rest), vf[29].w[2] = bits_of(pz), vf[29].w[3] = bits_of(pw);
    vf[31].w[2] = c.r[2].w[2];
    vf[28].w[0] = bits_of(sine), vf[28].w[1] = bits_of(sum);
    c.vu0.acc.w[1] = 0x3F800000u;
    c.vu0.q = root;
    c.f[0] = 0u;
    c.f[1].v = quarter;
    c.f[12].v = t;
    c.r[2].sd[0] = 0x003AB6E0;
    c.r[3].d[0] = negative ? 1u : 0u;
    return {sine, sum};
}

// (the sine and the cosine alone, for what keeps nothing of the machine's state)
[[gnu::always_inline]] inline Turn turn_of(Cpu &c, float angle) {
    Turn t;
    sine_cosine(c, angle, t.sine, t.cosine);
    return t;
}

// The instructions 0x211CE8 runs for an angle.
[[gnu::always_inline]] inline std::int32_t turn_count(float angle) { return lt(angle, 0.0f) ? 32 : 30; }

[[gnu::always_inline]] inline void put_row(std::uint8_t *p, float x, float y, float z, float w) {
    stf(p, x);
    stf(p + 4, y);
    stf(p + 8, z);
    stf(p + 12, w);
}

[[gnu::always_inline]] inline void put_row(std::uint8_t *p, const Vec &v) { put_row(p, v.x, v.y, v.z, v.w); }

[[gnu::always_inline]] inline void set_vf(Reg128 &r, const Vec &v) {
    r.w[0] = bits_of(v.x);
    r.w[1] = bits_of(v.y);
    r.w[2] = bits_of(v.z);
    r.w[3] = bits_of(v.w);
}

// The rows of the matrix 0x213268 makes: a turn about x.
[[gnu::always_inline]] inline void rows_about_x(Vec *r, const Turn &t) {
    r[0] = {1.0f, 0.0f, 0.0f, 0.0f};
    r[1] = {0.0f, settled(0.0f + t.cosine), settled(0.0f + t.sine), 0.0f};
    r[2] = {0.0f, settled(0.0f - t.sine), settled(0.0f + t.cosine), 0.0f};
}

// The rows of the matrix 0x2132C0 makes: a turn about y.
[[gnu::always_inline]] inline void rows_about_y(Vec *r, const Turn &t) {
    const float cosine = settled(0.0f + t.cosine);
    r[0] = {cosine, 0.0f, settled(0.0f - t.sine), 0.0f};
    r[1] = {0.0f, 1.0f, 0.0f, 0.0f};
    r[2] = {settled(0.0f + t.sine), 0.0f, cosine, 0.0f};
}

// 0x212988's sums on rows: their x and z turned about y (ACC's x and z are the last row's products, VF28.z and VF29
// x and z what the game's code puts there)
inline void turn_rows_y(Cpu *c, Vec *r, unsigned rows, const Turn &t) {
    const float cosine = settled(0.0f + t.cosine), minus_sine = settled(0.0f - t.sine);
    float ax = 0.0f, az = 0.0f;
    for (unsigned i = 0; i < rows; ++i) {
        const float x = r[i].x, z = r[i].z;
        ax = settled(t.sine * z);
        az = settled(cosine * z);
        r[i].x = settled(ax + cosine * x);
        r[i].z = settled(az + minus_sine * x);
    }
    if (c) {
        auto &vf = c->vu0.vf;
        vf[28].w[2] = bits_of(cosine);
        vf[29].w[0] = bits_of(cosine);
        vf[29].w[2] = bits_of(minus_sine);
        c->vu0.acc.w[0] = bits_of(ax);
        c->vu0.acc.w[2] = bits_of(az);
    }
}

// 0x2129F8's sums on rows (in 0x2131A8): x and y turned about z
inline void turn_rows_z(Cpu &c, Vec *r, unsigned rows, const Turn &t) {
    const float cosine = settled(0.0f + t.cosine), sine = settled(0.0f + t.sine), minus_sine = settled(0.0f - t.sine);
    float ax = 0.0f, ay = 0.0f;
    for (unsigned i = 0; i < rows; ++i) {
        const float x = r[i].x, y = r[i].y;
        ax = settled(cosine * x);
        ay = settled(sine * x);
        r[i].x = settled(ax + minus_sine * y);
        r[i].y = settled(ay + t.cosine * y);
    }
    auto &vf = c.vu0.vf;
    vf[29].w[0] = bits_of(cosine);
    vf[29].w[1] = bits_of(sine);
    vf[28].w[0] = bits_of(minus_sine);
    c.vu0.acc.w[0] = bits_of(ax);
    c.vu0.acc.w[1] = bits_of(ay);
}

// A matrix of three made rows and VF0 as the fourth, where the game's functions store it (the fourth first); the rows
// are left in VF4 to VF6.
[[gnu::always_inline]] inline void put_turn(Cpu &c, std::uint8_t *m, const Vec *r) {
    put128(m + 48, c.vu0.vf[0]);
    put_row(m, r[0]);
    put_row(m + 16, r[1]);
    put_row(m + 32, r[2]);
    for (unsigned i = 0; i < 3; ++i) set_vf(c.vu0.vf[4 + i], r[i]);
}

}

// 00211CE8  void sine_cosine(float angle): the sine into VF28's x, the cosine into its y; the angle between minus pi
// and pi. See turn_full for what else it leaves.
std::int32_t t5_math_sincos(Cpu &c) {
    const float angle = c.f[12].v;
    turn_full(c, angle);
    return turn_count(angle);
}

// 002132C0  void about_y(Matrix *out, float angle): the matrix of a turn about y
std::int32_t t5_math_rot_y(Cpu &c) {
    std::uint8_t *const m = span(c.r[4].w[0] & ~15u, 64);
    if (!m) return -1;
    const float angle = c.f[12].v;
    Vec r[3];
    rows_about_y(r, turn_full(c, angle));
    put_turn(c, m, r);
    return 21 + turn_count(angle);
}

// 00213268  void about_x(Matrix *out, float angle): the matrix of a turn about x
std::int32_t t5_math_rot_x(Cpu &c) {
    std::uint8_t *const m = span(c.r[4].w[0] & ~15u, 64);
    if (!m) return -1;
    const float angle = c.f[12].v;
    Vec r[3];
    rows_about_x(r, turn_full(c, angle));
    put_turn(c, m, r);
    return 21 + turn_count(angle);
}

// 002131A8  void turns(Matrix *out, const float angles[3]): the matrix of a turn about x, then y, then z
std::int32_t t5_math_rot_xyz(Cpu &c) {
    std::uint8_t *const m = span(c.r[4].w[0] & ~15u, 64);
    const std::uint8_t *const a = span(c.r[5].w[0], 12);
    if (!m || !a) return -1;
    const float ax = ldf(a), ay = ldf(a + 4), az = ldf(a + 8);
    Vec r[3];
    rows_about_x(r, turn_full(c, ax));
    turn_rows_y(&c, r, 3, turn_full(c, ay));
    turn_rows_z(c, r, 3, turn_full(c, az));
    put_turn(c, m, r);
    return 47 + turn_count(ax) + turn_count(ay) + turn_count(az);
}

// 00212988  void turn_y(Matrix *out, const Matrix *in, float angle): the matrix turned about y; only the x and the z
// of its rows change (the rows are left in VF4 to VF7)
std::int32_t t5_math_turn_y(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 64);
    const std::uint8_t *const m = span(c.r[5].w[0] & ~15u, 64);
    if (!o || !m) return -1;
    const float angle = c.f[12].v;
    Vec r[4];
    for (unsigned i = 0; i < 4; ++i) r[i] = vec_at(m + i * 16u);
    turn_rows_y(&c, r, 4, turn_full(c, angle));
    for (unsigned i = 0; i < 4; ++i) {
        put_row(o + i * 16u, r[i]);
        set_vf(c.vu0.vf[4 + i], r[i]);
    }
    return 28 + turn_count(angle);
}

// 00212478  void transform(Vector *out, const Matrix *m, const Vector *v): out = m * v, four floats (the matrix left in
// VF4 to VF7, the vector's product in VF16, the sum of the first three columns' in ACC)
std::int32_t t5_math_transform(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *const m = span(c.r[5].w[0] & ~15u, 64), *const pv = span(c.r[6].w[0] & ~15u, 16);
    if (!o || !m || !pv) return -1;
    const Vec v = vec_at(pv);
    auto &vf = c.vu0.vf;
    for (unsigned i = 0; i < 4; ++i) get128(vf[4 + i], m + i * 16u);
    float r[4];
    for (unsigned i = 0; i < 4; ++i) {
        float acc = settled(ldf(m + i * 4u) * v.x);
        acc = settled(acc + ldf(m + 16 + i * 4u) * v.y);
        acc = settled(acc + ldf(m + 32 + i * 4u) * v.z);
        c.vu0.acc.w[i] = bits_of(acc);
        r[i] = settled(acc + ldf(m + 48 + i * 4u) * v.w);
    }
    put_row(o, r[0], r[1], r[2], r[3]);
    for (unsigned i = 0; i < 4; ++i) vf[16].w[i] = bits_of(r[i]);
    return 11;
}

// 00211DD0  void add(Vector *out, const Vector *a, const Vector *b): four floats (the sum left in VF16, b in VF31)
std::int32_t t5_math_vadd(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *const a = span(c.r[5].w[0] & ~15u, 16), *const b = span(c.r[6].w[0] & ~15u, 16);
    if (!o || !a || !b) return -1;
    auto &vf = c.vu0.vf;
    get128(vf[31], b);
    const float x = settled(ldf(a) + lane(vf[31], 0)), y = settled(ldf(a + 4) + lane(vf[31], 1)), z = settled(ldf(a + 8) + lane(vf[31], 2)),
                w = settled(ldf(a + 12) + lane(vf[31], 3));
    put_row(o, x, y, z, w);
    set_vf(vf[16], {x, y, z, w});
    return 5;
}

// 00212700  void identity(Matrix *out) (v0 = 1.0's bits)
std::int32_t t5_math_identity(Cpu &c) {
    const std::uint32_t at = c.r[4].w[0];
    std::uint8_t *const m = span(at, 64);
    // (the game's function stores quadwords at the aligned address and words at the address itself)
    if (!m || (at & 15u)) return -1;
    std::memset(m, 0, 48);
    put128(m + 48, c.vu0.vf[0]);
    store<std::uint32_t>(m + 0x28, 0x3F800000u);
    store<std::uint32_t>(m, 0x3F800000u);
    store<std::uint32_t>(m + 0x14, 0x3F800000u);
    c.r[2].sd[0] = 0x3F800000;
    return 9;
}

// ---- the probe for walls -------------------------------------------------------------------------------------------------------

namespace {

// The stage's things near a place, as 0x224590 lists them: a pointer in every 8 bytes from here, the end of the list
// in the word at +0x7F8. A thing: +0x40 its kind, +0x44 its walls (kind 3: the count at +0x10 and the walls from
// +0x20; kind 9: the count at +0 and the walls from +0x10), +0x58 what it belongs to (whose word at +0x6C says that
// it breaks). A wall is 0x50 bytes: four corners and its normal.
constexpr std::uint32_t kNear = 0x003AD420u;
// (the switch on a thing's kind at 0x207DD0: its table, of eleven)
constexpr std::uint32_t kKinds = 0x004642E0u;
constexpr std::uint32_t kProbeFrame = 0x1A0u;
constexpr std::uint32_t kThings = 64, kWalls = 48;

struct Thing {
    std::uint32_t walls, owner;
    std::int32_t count;
    std::uint32_t first;    // its first wall's place among the kept ones
    std::int32_t steps;     // the instructions of the game's loop on its kind (besides its walls)
    const std::uint8_t *at; // the walls in the host's memory, or nothing (the game's function is asked then)
};

// What 0x207A50 works out of a wall alone, or of a wall and the place the probes start from: the same for all sixteen.
struct Wall {
    std::uint8_t made;      // 0 nothing; 1 the side of the start; 2 its turn as well; 3 the game's function is asked
    bool tall;
    float side;             // of the start
    Vec corner, normal, again;
    float offset, sine, cosine, least, most;
};

struct Way {
    Vec from, to;           // seen from above: y = 100
    Vec along;
    bool made;
};

[[gnu::always_inline]] inline void thing_at(std::uint32_t entry, Thing &t) {
    const std::uint32_t thing = rd32(entry), kind = rd32(thing + 0x40u);
    t.owner = rd32(thing + 0x58u);
    t.count = 0;
    t.walls = 0;
    t.at = nullptr;
    t.steps = kind < 11u ? 30 : 24;
    if (kind == 3u) {
        const std::uint32_t walls = rd32(thing + 0x44u);
        t.count = static_cast<std::int32_t>(rd32(walls + 0x10u));
        t.walls = walls + 0x20u;
    } else if (kind == 9u) {
        const std::uint32_t walls = rd32(thing + 0x44u);
        t.count = static_cast<std::int32_t>(rd32(walls));
        t.walls = walls + 0x10u;
    }
    if (kind == 3u || kind == 9u) t.steps += t.count > 0 ? (kind == 3u ? 14 : 12) : 5;
    if (t.count > 0 && t.count <= 0x1000 && !(t.walls & 15u)) t.at = span(t.walls, static_cast<std::uint32_t>(t.count) * 0x50u);
}

// 0x207A50's sum between values (t5_wall_crossed in tekken5_ee.cpp, with what does not depend on the way's end kept
// in k). 1: the way goes through the wall; 0: not; -1: the game's function has to say.
inline int crossed(Cpu &c, const std::uint8_t *wall, Wall &k, Way &w, std::int32_t &count) {
    if (k.made == 3) return -1;
    if (k.made == 0) {
        k.corner = vec_at(wall);
        Vec normal = vec_at(wall + 0x40);
        normal.x = -normal.x;
        normal.z = -normal.z;
        normal.y = 0.0f;
        normal.w = 1.0f;
        k.normal = unit(c, normal);
        Vec v = minus(k.corner, w.from);
        v.y = 0.0f;
        k.side = dot(k.normal, v);
        k.made = 1;
    }
    Vec v = minus(k.corner, w.to);
    v.y = 0.0f;
    // (both ends on one side of it)
    if (!le(settled(k.side * dot(k.normal, v)), 0.0f)) {
        count += 128;
        return 0;
    }
    if (!w.made) {
        w.along = unit(c, minus(w.to, w.from));
        w.made = true;
    }
    if (eq(dot(k.normal, w.along), 0.0f)) {
        count += 170;
        return 0;
    }
    if (k.made == 1) {
        // 0x205B98 and 0x2059D8: the wall's plane, and the wall turned so that it lies along x
        k.again = unit(c, k.normal);
        k.offset = -dot(k.again, k.corner);
        const std::uint32_t gp = c.r[28].w[0];
        float angle;
        if (!angle_of(c, k.again.z, k.again.x, angle)) {
            k.made = 3;
            return -1;
        }
        float turn = settled(angle - from_bits(rd32(gp - 31968u)));
        if (lt(from_bits(rd32(gp - 31964u)), turn)) turn = settled(turn - from_bits(rd32(gp - 31960u)));
        else if (lt(turn, from_bits(rd32(gp - 31956u)))) turn = settled(turn + from_bits(rd32(gp - 31952u)));
        sine_cosine(c, turn, k.sine, k.cosine);
        std::uint32_t least_x = rd32(0x00152104u), most_x = rd32(0x00152108u), least_y = least_x, most_y = most_x;
        for (std::uint32_t i = 0; i < 4; ++i) {
            const Vec p = vec_at(wall + i * 16u);
            float x = settled(k.cosine * p.x);
            x = settled(x + 0.0f * p.y);
            x = settled(x + k.sine * p.z);
            x = settled(x + 0.0f * p.w);
            float y = settled(0.0f * p.x);
            y = settled(y + 1.0f * p.y);
            y = settled(y + 0.0f * p.z);
            y = settled(y + 0.0f * p.w);
            least_x = fp::min(bits_of(x), least_x);
            most_x = fp::max(bits_of(x), most_x);
            least_y = fp::min(bits_of(y), least_y);
            most_y = fp::max(bits_of(y), most_y);
        }
        k.least = from_bits(least_x);
        k.most = from_bits(most_x);
        k.tall = le(50.0f, settled(from_bits(most_y) - from_bits(least_y)));
        k.made = 2;
    }
    // (where the way meets the wall's plane, and that place between the wall's ends)
    const float step = dot(k.again, w.along);
    if (eq(step, 0.0f)) return -1;
    const float t = quotient(c, -settled(dot(k.again, w.to) + k.offset), step);
    const Vec meet = {settled(settled(t * w.along.x) + w.to.x), settled(settled(t * w.along.y) + w.to.y), settled(settled(t * w.along.z) + w.to.z), 1.0f};
    float x = settled(k.cosine * meet.x);
    x = settled(x + 0.0f * meet.y);
    x = settled(x + k.sine * meet.z);
    x = settled(x + 0.0f * meet.w);
    count += 563;
    return k.tall && le(k.least, x) && le(x, k.most) ? 1 : 0;
}

}

// 00207BF8  void probe(Fighter *f, State *s): eight ways out from the fighter's place (+0x750), an eighth of a turn
// apart from where it faces (+0x20), first short and then 4000 long: for each, whether it goes through a wall of the
// stage (s + 0x3D4, sixteen words), and for the first whether that wall belongs to something that breaks (s + 0x41C).
// The game's function at 0x224590 lists the things near the fighter; the rest is here, the walls' own sums once
// instead of sixteen times.
std::int32_t t5_math_wall_probe(Cpu &c) {
    const std::uint32_t fighter = c.r[4].w[0], state = c.r[5].w[0], sp = c.r[29].w[0], gp = c.r[28].w[0];
    const std::uint32_t frame_at = sp - kProbeFrame;
    const std::uint8_t *const f = span(fighter, 0x760);
    std::uint8_t *const s = span(state, 0x420), *const frame = span(frame_at, kProbeFrame);
    if (!f || !s || !frame || (sp & 15u) || (fighter & 15u)) return -1;
    // (the words written here are not the ones read here)
    const auto written = [&](std::uint32_t at, std::uint32_t bytes) { return state + 0x420u > at && state + 0x3D4u < at + bytes; };
    if (written(fighter + 0x20u, 4u) || written(fighter + 0x750u, 16u) || written(kNear, 0x800u)) return -1;
    for (std::uint32_t kind = 0; kind < 11u; ++kind)
        if (rd32(kKinds + kind * 4u) != (kind == 3u ? 0x00207DE8u : kind == 9u ? 0x00207E48u : 0x00207EA0u)) return -1;

    for (std::uint32_t i = 0; i < 16u; ++i) store<std::uint32_t>(s + 0x3D4u + i * 4u, 0u);
    store<std::uint32_t>(s + 0x41Cu, 0u);
    // What 0x224590 is asked: the things within 4000 of the fighter's place (a matrix with the place in its last
    // row, the reach, and 2), in the frame where the game's function has it.
    std::memset(frame, 0, 0x30);
    store<std::uint32_t>(frame, 0x3F800000u);
    store<std::uint32_t>(frame + 0x14, 0x3F800000u);
    store<std::uint32_t>(frame + 0x28, 0x3F800000u);
    std::memcpy(frame + 0x30, f + 0x750, 4);
    store<std::uint32_t>(frame + 0x34, 0u);
    std::memcpy(frame + 0x38, f + 0x758, 4);
    store<std::uint32_t>(frame + 0x3C, 0x3F800000u);
    store<std::uint32_t>(frame + 0x40, 0x457A0000u);
    store<std::uint32_t>(frame + 0x70, 2u);
    args(c, 0u, frame_at, 0u, 0u);
    std::int32_t count = 187;
    {
        // (0x224590, the things near a place: host code where tekken5_ee_logic.cpp is linked in)
        std::int32_t took = -1;
        if (t5_logic_things_near) {
            const std::uint64_t sp = c.r[29].d[0];
            c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - kProbeFrame);
            took = t5_logic_things_near(c);
            c.r[29].d[0] = sp;
        }
        count += took >= 0 ? took : guest(c, 0x00224590u, kProbeFrame);
    }

    // The list as it is now, for the sixteen walks through it (a list longer than is kept here is read as it lies).
    Thing things[kThings];
    Wall walls[kWalls];
    const std::uint32_t end = rd32(kNear + 0x7F8u);
    std::uint32_t kept = 0, kept_walls = 0;
    if (!((end - kNear) & 7u) && end - kNear <= 0x7F8u) {
        for (std::uint32_t entry = kNear; entry != end && kept < kThings; entry += 8u, ++kept) {
            Thing &t = things[kept];
            thing_at(entry, t);
            t.first = kept_walls;
            if (t.at) kept_walls += static_cast<std::uint32_t>(t.count);
        }
    }
    for (std::uint32_t i = 0; i < kWalls && i < kept_walls; ++i) walls[i].made = 0;

    Way way;
    way.from = vec_at(f + 0x750);
    const Vec place = way.from;
    way.from.y = 100.0f;
    const Turn step = turn_of(c, from_bits(rd32(gp - 31832u)));
    const std::int32_t step_count = turn_count(from_bits(rd32(gp - 31832u)));

    // One of the game's own looks at a wall: the way's end where its function reads it, in the frame.
    const auto ask = [&](std::uint32_t wall, const Vec &to) {
        put_row(frame + 0xE0, to);
        args(c, fighter + 0x750u, frame_at + 0xE0u, wall, 0u);
        count += guest(c, 0x00207A50u, kProbeFrame);
        return c.r[2].w[0];
    };

    for (std::uint32_t far = 0; far < 2u; ++far) {
        const float reach = far ? 4000.0f : from_bits(rd32(gp - 31836u));
        const float facing = ldf(f + 0x20);
        Vec m[4];
        rows_about_y(m, turn_of(c, facing));
        m[3] = {lane(c.vu0.vf[0], 0), lane(c.vu0.vf[0], 1), lane(c.vu0.vf[0], 2), lane(c.vu0.vf[0], 3)};
        count += 70 + 2 * static_cast<std::int32_t>(far) + turn_count(facing);
        for (std::uint32_t dir = 0; dir < 8u; ++dir) {
            // (0, 0, reach, 1) through the matrix, from the fighter's place
            const auto through = [&](float a, float b, float d, float e) {
                float acc = settled(a * 0.0f);
                acc = settled(acc + b * 0.0f);
                acc = settled(acc + d * reach);
                return settled(acc + e * 1.0f);
            };
            Vec to = {settled(through(m[0].x, m[1].x, m[2].x, m[3].x) + place.x), settled(through(m[0].y, m[1].y, m[2].y, m[3].y) + place.y),
                      settled(through(m[0].z, m[1].z, m[2].z, m[3].z) + place.z), 1.0f};
            way.to = to;
            way.to.y = 100.0f;
            way.made = false;
            const std::uint32_t slot = 0x3D4u + (far * 8u + dir) * 4u;
            count += 75 + step_count;
            std::uint32_t index = 0;
            for (std::uint32_t entry = kNear; entry != rd32(kNear + 0x7F8u); entry += 8u, ++index) {
                Thing other;
                if (index >= kept) thing_at(entry, other);
                const Thing &t = index < kept ? things[index] : other;
                std::uint32_t hit = 0;
                count += t.steps - (!far && !dir ? 2 : 0);
                for (std::int32_t i = 0; i < t.count; ++i) {
                    int through_it = -1;
                    if (t.at) {
                        Wall once;
                        once.made = 0;
                        const std::uint32_t place_of = t.first + static_cast<std::uint32_t>(i);
                        through_it = crossed(c, t.at + static_cast<std::uint32_t>(i) * 0x50u, index < kept && place_of < kWalls ? walls[place_of] : once, way, count);
                    }
                    hit = through_it < 0 ? ask(t.walls + static_cast<std::uint32_t>(i) * 0x50u, to) : static_cast<std::uint32_t>(through_it);
                    count += 10;
                    if (hit) {
                        store<std::uint32_t>(s + slot, hit);
                        break;
                    }
                }
                if (!hit) continue;
                // (the first way of all: a wall of something that breaks is told apart)
                if (!far && !dir && t.owner && rd32(t.owner + 0x6Cu)) store<std::uint32_t>(s + 0x41Cu, 1u);
                break;
            }
            turn_rows_y(nullptr, m, 4, step);
        }
    }
    return count;
}

}
