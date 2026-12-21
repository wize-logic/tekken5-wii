// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the fighters' update of every frame (their poses and the volumes they hit with) written for
// the host. The list is tekken5_ee_upd.txt.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

// The bits of a part of a motion, from its first byte on: the game keeps the bytes it has taken in a word and counts
// the bits of it that are still to be read.
struct Bits {
    const std::uint8_t *p;
    std::uint32_t word;
    std::int32_t have;
    // (the next n bits; `bytes` goes up by the bytes fetched for them)
    [[gnu::always_inline]] inline std::uint32_t take(std::int32_t n, std::int32_t &bytes) {
        while (have < n) {
            word = word << 8 | *p++;
            have += 8;
            ++bytes;
        }
        have -= n;
        const std::uint32_t v = word >> have;
        word &= ~(~0u << have);
        return v;
    }
};

// What a code of four bits says of the number that follows it: how many bits it has and what is added to it.
// (14: the last code again, as many times as the next four bits say; 15: the part's end.)
constexpr std::int32_t kBitsOf[16] = {0, 2, 2, 4, 4, 6, 6, 8, 8, 10, 10, 12, 12, 16, 0, 0x63};
constexpr std::int32_t kPlus[16] = {0, 1, -4, 5, -0x14, 0x15, -0x54, 0x55, -0x154, 0x155, -0x554, 0x555, -0x1554, 0, 0, 0};
constexpr std::uint32_t kEnd = 0xF0000000u;

// Joints 0, 1 and 6 of a pose are places (three floats as they are), the others three angles of 16 bits.
[[gnu::always_inline]] inline bool is_angle(std::uint32_t joint) { return ((1u << joint) & ~0x43u) != 0; }

}

// 0025A310  void pose(const Motion *m, Vector *out, int frame, int joints): the pose of a frame of a packed motion.
// The motion: +0 the frames (u16), +2 +3 two shifts, +6 +10 +14 the steps of the three places, +0x12 the first
// frame (six bytes an angle joint, twelve a place), +0xAE a table of where the frames after each sixteenth begin.
// A frame after the first: for every number of every joint a run of bytes (its first six bits: how many bytes), in
// it coded differences of the differences from frame to frame. The game reads the bits through six words it keeps
// by the global pointer, which are left as it leaves them.
std::int32_t t5_upd_pose(Cpu &c) {
    const std::uint32_t motion = c.r[4].w[0], out = c.r[5].w[0], gp = c.r[28].w[0];
    const std::int32_t joints = c.r[7].sw[0];
    if (c.r[6].sd[0] != c.r[6].sw[0] || joints > 23 || (c.r[29].w[0] & 15u)) return -1;
    const std::uint8_t *const m = span(motion, 0xB4);
    if (!m) return -1;
    std::uint8_t *const o = joints > 0 ? span(out, static_cast<std::uint32_t>(joints) * 16u) : nullptr;
    std::uint8_t *const g = span(gp - 0x55DCu, 12), *const g2 = span(gp - 0x35F8u, 12);
    if ((joints > 0 && !o) || !g || !g2) return -1;
    const std::int32_t frames = load<std::uint16_t>(m);
    const std::uint32_t shift = m[2] & 31u, place_shift = m[3] & 31u;
    std::int32_t frame = c.r[6].sw[0] < 0 ? 0 : c.r[6].sw[0];
    if (!(static_cast<std::int32_t>(static_cast<std::uint32_t>(frame) + 1u) < frames)) frame = frames - 1;
    std::int32_t n = 43 + 85 + 3 + 2 + 12;
    std::uint32_t value[23][3];  // (what goes out: a float's bits)
    std::int16_t number[23][3];
    if (joints > 0) {
        n += 4;
        const float by = from_bits(rd32(gp - 29980u));
        const std::uint8_t *p = span(motion + 0x12u, static_cast<std::uint32_t>(joints) * 12u);
        if (!p) return -1;
        for (std::int32_t j = 0; j < joints; ++j) {
            if (is_angle(static_cast<std::uint32_t>(j))) {
                for (unsigned k = 0; k < 3; ++k) {
                    const std::int32_t v = static_cast<std::int16_t>(load<std::uint16_t>(p + k * 2u));
                    value[j][k] = bits_of(settled(from_bits(fp::cvt_s_w(static_cast<std::uint32_t>(v))) * by));
                    number[j][k] = static_cast<std::int16_t>(v >> shift);
                }
                p += 6;
                n += 47;
            } else {
                for (unsigned k = 0; k < 3; ++k) {
                    value[j][k] = load<std::uint32_t>(p + k * 4u);
                    number[j][k] = 0;
                }
                p += 12;
                n += 17;
            }
        }
    }
    if (frame != 0) {
        n += 13;
        const std::int32_t back = static_cast<std::int32_t>(static_cast<std::uint32_t>(frame) - 1u), more = back & 15;
        const std::uint8_t *const entry = span(motion + 0xAEu + static_cast<std::uint32_t>(back >> 4) * 4u, 4);
        if (!entry) return -1;
        std::uint32_t at = motion + 0xAEu + load<std::uint32_t>(entry);
        if (joints > 0) {
            n += 2;
            const float angle_by = from_bits(rd32(gp - 29976u));
            Bits bits{nullptr, 0u, 0};
            std::int32_t width = static_cast<std::int32_t>(load<std::uint32_t>(g2)), plus = static_cast<std::int32_t>(load<std::uint32_t>(g2 + 4));
            std::uint32_t repeat = 0;
            // (the number the width and the sum in force give)
            const auto number_of = [&](bool &ok) -> std::uint32_t {
                if (width == 0) {
                    n += 2;
                    return 0u;
                }
                if (width == 0x63) {
                    n += 4;
                    return kEnd;
                }
                if (width < 1 || width > 16) {
                    ok = false;
                    return 0u;
                }
                std::int32_t bytes = 0;
                const std::uint32_t v = bits.take(width, bytes);
                n += 8 + (bytes ? 2 + 13 * bytes : 0) + 12;
                return static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(v)) + plus);
            };
            // (a code; `first`: a part's first, which stands a little differently in the game's code)
            const auto code = [&](bool first) {
                std::int32_t bytes = 0;
                const std::uint32_t code = bits.take(4, bytes);
                n += first ? 16 + 13 * bytes + 18 : 3 + (bytes ? 3 + 13 * bytes : 0) + 18;
                if (code == 14u) {
                    bytes = 0;
                    repeat = (bits.take(4, bytes) - 1u) & 0xFFFFu;
                    n += 4 + (bytes ? 3 + 13 * bytes : 0) + 13;
                } else {
                    width = kBitsOf[code];
                    plus = kPlus[code];
                    n += 3;
                }
            };
            for (std::int32_t j = 0; j < joints; ++j) {
                const bool angle = is_angle(static_cast<std::uint32_t>(j));
                const float place_by = angle ? 0.0f : ldf(m + (j == 0 ? 6u : j == 1 ? 10u : 14u));
                n += 2 + 4;
                for (unsigned k = 0; k < 3; ++k) {
                    const std::uint8_t *const run = span(at, 0x100);
                    if (!run) return -1;
                    bits = {run + 1, run[0] & 3u, 2};
                    const std::uint32_t length = run[0] >> 2;
                    repeat = 0;
                    n += 6 + 14 + 8;
                    bool ok = true;
                    code(true);
                    std::uint32_t sum = number[j][k] + number_of(ok);
                    if (!ok) return -1;
                    if (more) {
                        n += 1;
                        std::uint32_t speed = 0;
                        for (std::int32_t i = 0; i < more; ++i) {
                            if (repeat) {
                                repeat = (repeat - 1u) & 0xFFFFu;
                                n += 3 + 5;
                            } else {
                                code(false);
                            }
                            const std::uint32_t step = number_of(ok);
                            if (!ok) return -1;
                            n += 4;
                            if (step == kEnd) break;
                            speed += step;
                            sum += speed;
                            n += 10;
                        }
                    }
                    const std::int32_t whole = static_cast<std::int16_t>(sum);
                    n += 7 + 4;
                    if (angle) {
                        const std::uint32_t turned = static_cast<std::uint32_t>(whole) << shift;
                        value[j][k] = bits_of(settled(from_bits(fp::cvt_s_w(turned)) * angle_by));
                        n += 13;
                    } else {
                        const std::uint32_t moved = static_cast<std::uint32_t>(whole) << place_shift;
                        const float step = settled(from_bits(fp::cvt_s_w(moved)) * place_by);
                        value[j][k] = bits_of(settled(from_bits(value[j][k]) + step));
                        n += 15;
                    }
                    at += length;
                    // (the game's six words, as the last part leaves them)
                    if (j == joints - 1 && k == 2) {
                        store<std::uint32_t>(g, at - length + static_cast<std::uint32_t>(bits.p - run));
                        store<std::uint32_t>(g + 4, static_cast<std::uint32_t>(bits.have));
                        store<std::uint16_t>(g + 8, static_cast<std::uint16_t>(repeat));
                        store<std::uint32_t>(g2, static_cast<std::uint32_t>(width));
                        store<std::uint32_t>(g2 + 4, static_cast<std::uint32_t>(plus));
                        store<std::uint32_t>(g2 + 8, bits.word);
                    }
                }
            }
        }
    }
    for (std::int32_t j = 0; j < joints; ++j)
        for (unsigned k = 0; k < 3; ++k) store<std::uint32_t>(o + j * 16 + k * 4u, value[j][k]);
    return n;
}

// ---- the matrices of the fighters' joints -------------------------------------------------------------------------------

namespace {

[[gnu::always_inline]] inline void set_vf(Reg128 &r, float x, float y, float z, float w) {
    r.w[0] = bits_of(x);
    r.w[1] = bits_of(y);
    r.w[2] = bits_of(z);
    r.w[3] = bits_of(w);
}

}

// 0025C210  void from_quaternion(Matrix *out, const Quaternion *q): the turn of a unit quaternion (x, y, z, w) as three
// rows (+0, +0x10, +0x20, w of each 0) and 1 in the last row's w (+0x3C). The last row's x, y, z are not written. The
// vector unit's registers are left as the game's code leaves them (vf12 to vf18, ACC, and VF17 in v0).
std::int32_t t5_upd_quat(Cpu &c) {
    const std::uint32_t out = c.r[4].w[0];
    std::uint8_t *const o = span(out, 0x40);
    const std::uint8_t *const pq = span(c.r[5].w[0] & ~15u, 16);
    if (!o || !pq || (out & 15u)) return -1;
    auto &vf = c.vu0.vf;
    const float x = ldf(pq), y = ldf(pq + 4), z = ldf(pq + 8), w = ldf(pq + 12);
    const float x2 = settled(x + x), y2 = settled(y + y), z2 = settled(z + z);
    // vf13: the squares twice, vf14: the products with w twice, vf12: the mixed products twice
    const float xx = settled(x2 * x), yy = settled(y2 * y), zz = settled(z2 * z), w13 = settled(0.0f * w);
    const float xw = settled(x2 * w), yw = settled(y2 * w), zw = settled(z2 * w);
    const float py = settled(0.0f + y), pz = settled(0.0f + z), px = settled(0.0f + x);
    const float xy = settled(x2 * py), yz = settled(y2 * pz), zx = settled(z2 * px), w12 = settled(0.0f * lane(vf[12], 3));
    const float r00 = settled(settled(1.0f - yy) - 1.0f * zz);
    const float r01 = settled(settled(0.0f + xy) - 1.0f * zw);
    const float r02 = settled(zx + yw);
    const float r10 = settled(xy + zw);
    const float r11 = settled(settled(1.0f - xx) - 1.0f * zz);
    const float r12 = settled(settled(0.0f + yz) - 1.0f * xw);
    const float acc_x = settled(0.0f + zx);
    const float r20 = settled(acc_x - 1.0f * yw);
    const float r21 = settled(yz + xw);
    const float acc_z = settled(1.0f - xx);
    const float r22 = settled(acc_z - 1.0f * yy);
    store<std::uint32_t>(o + 0x3C, 0x3F800000u);
    stf(o, r00), stf(o + 4, r01), stf(o + 8, r02), stf(o + 12, 0.0f);
    stf(o + 16, r10), stf(o + 20, r11), stf(o + 24, r12), stf(o + 28, 0.0f);
    stf(o + 32, r20), stf(o + 36, r21), stf(o + 40, r22), stf(o + 44, 0.0f);
    set_vf(vf[12], xy, yz, zx, w12);
    set_vf(vf[13], xx, yy, zz, w13);
    vf[14].w[0] = bits_of(xw), vf[14].w[1] = bits_of(yw), vf[14].w[2] = bits_of(zw);
    set_vf(vf[15], r20, r21, r22, 0.0f);
    set_vf(vf[16], r10, r11, r12, 0.0f);
    vf[17].w[0] = vf[17].w[1] = vf[17].w[2] = 0x3F800000u;
    set_vf(vf[18], x2, y2, z2, 0.0f);
    c.vu0.acc.w[0] = bits_of(acc_x), c.vu0.acc.w[1] = bits_of(acc_z), c.vu0.acc.w[2] = bits_of(acc_z);
    for (unsigned k = 0; k < 4; ++k) c.r[2].w[k] = vf[17].w[k];
    return 34;
}

// 002DD1E0  void from_angles(Table *, Matrix *out, const float angles[3]): the turn of three angles (x, then y, then z,
// in the game's units) as three rows (+0, +0x10, +0x20) and 1 in the last row's w (+0x3C). Each angle's sine and
// cosine come from the table of 1024 at 0x182B80 (sine, cosine and the steps of both), between two of its rows by the
// angle's low six bits. The last row's x, y, z are not written. Registers as the game's code leaves them.
std::int32_t t5_upd_euler(Cpu &c) {
    const std::uint32_t out = c.r[5].w[0];
    std::uint8_t *const o = span(out, 0x40);
    const std::uint8_t *const pa = span(c.r[6].w[0], 12);
    if (!o || !pa || (out & 15u)) return -1;
    const float scale = from_bits(rd32(c.r[28].w[0] - 27392u));
    std::uint32_t n[3], at[3];
    float s[3], k[3], t[3];
    for (unsigned i = 0; i < 3; ++i) {
        n[i] = fp::cvt_w_s(bits_of(settled(ldf(pa + i * 4u) * scale)));
        at[i] = 0x00182B80u + ((n[i] & 0xFFC0u) >> 2);
        const std::uint8_t *const row = PS2_RAM + at[i];
        t[i] = from_bits(fp::cvt_s_w(n[i] & 0x3Fu));
        s[i] = settled(settled(t[i] * ldf(row + 8)) + ldf(row) * 1.0f);
        k[i] = settled(settled(t[i] * ldf(row + 12)) + ldf(row + 4) * 1.0f);
    }
    const float s0 = s[0], c0 = k[0], s1 = s[1], c1 = k[1], s2 = s[2], c2 = k[2];
    const float s2c0 = settled(s2 * c0), s2s0 = settled(s2 * s0), c2c0 = settled(c2 * c0), c2s0 = settled(c2 * s0);
    const float c2c1 = settled(c2 * c1), c1s2 = settled(c1 * s2), ms1 = settled(0.0f - s1);
    const float row0x = settled(0.0f + c2c1);
    float acc = settled(s1 * s2s0);
    const float a = settled(acc + 1.0f * c2c0);
    const float s0c1 = settled(s0 * c1);
    acc = settled(s1 * c2s0);
    const float row1x = settled(acc - 1.0f * s2c0), row1y = settled(0.0f + a), row1z = settled(0.0f + s0c1);
    acc = settled(s1 * s2c0);
    const float b = settled(acc - 1.0f * c2s0);
    const float c0c1 = settled(c0 * c1);
    acc = settled(s1 * c2c0);
    const float row2x = settled(acc + 1.0f * s2s0), row2y = settled(0.0f + b), row2z = settled(0.0f + c0c1);
    stf(o, row0x), stf(o + 4, c1s2), stf(o + 8, ms1), stf(o + 12, 0.0f);
    stf(o + 16, row1x), stf(o + 20, row1y), stf(o + 24, row1z), stf(o + 28, 0.0f);
    store<std::uint32_t>(o + 0x3C, 0x3F800000u);
    stf(o + 32, row2x), stf(o + 36, row2y), stf(o + 40, row2z), stf(o + 44, 0.0f);
    // (what is left in the registers)
    auto &vf = c.vu0.vf;
    vf[1].w[0] = vf[1].w[1] = vf[1].w[2] = 0x3F800000u;
    vf[2].w[0] = bits_of(b), vf[2].w[1] = bits_of(c2c1);
    vf[3].w[0] = bits_of(s0c1), vf[3].w[1] = bits_of(c0c1);
    set_vf(vf[12], s0, c0, 0.0f, 0.0f);
    set_vf(vf[13], s1, c1, 0.0f, 0.0f);
    set_vf(vf[14], s2, c2, 0.0f, 0.0f);
    get128(vf[15], PS2_RAM + at[0]);
    vf[15].w[0] = bits_of(s2c0), vf[15].w[1] = bits_of(c2c0);
    get128(vf[16], PS2_RAM + at[1]);
    vf[16].w[0] = bits_of(s2s0), vf[16].w[1] = bits_of(c2s0);
    set_vf(vf[17], row2x, row2y, row2z, 0.0f);
    c.vu0.acc.w[0] = bits_of(acc), c.vu0.acc.w[1] = bits_of(settled(t[1] * ldf(PS2_RAM + at[1] + 12)));
    c.r[7].sd[0] = static_cast<std::int32_t>(at[0]);
    c.r[4].sd[0] = static_cast<std::int32_t>(at[1]);
    c.r[3].sd[0] = static_cast<std::int32_t>(at[2]);
    c.r[2].sd[0] = 0x00182B80;
    for (unsigned i = 0; i < 4; ++i) c.r[9].w[i] = vf[1].w[i];
    const std::uint32_t t0 = n[1] & 0x3Fu;
    c.r[8].w[0] = t0, c.r[8].w[1] = t0, c.r[8].w[2] = 0, c.r[8].w[3] = 0;
    c.f[0] = n[0], c.f[1] = n[1], c.f[2] = n[2];
    c.f[3].v = scale;
    return 79;
}

std::int32_t t5_find(Cpu &c);

// ---- the stage's things near a place --------------------------------------------------------------------------------------

// 00224518  void consider(Thing *t, const Query *q): a thing (+0x40 its kind, +0x44 what it is made of) is passed to
// the handler of its kind (the table at 0x3AD3E0). A thing whose byte at +0x5C has bit 0 set goes into the list at
// 0x3AD420 (8 bytes a thing: the thing, and for kind 6 the query's word at +0x48; the end at +0x7F8, the count at
// +0x800, at most 255; the thing's +0x54 points at its place) unless it is in it already: the handlers 0x222938
// (kinds 2, 3 and 9, through 0x2246E8) and 0x2244D8 (kind 6, through 0x224758). The others (kinds 4 and 5, which look
// further) are not taken.
std::int32_t t5_upd_consider(Cpu &c) {
    const std::uint32_t thing = c.r[4].w[0];
    std::uint8_t *const t = span(thing, 0x60);
    if (!t) return -1;
    if (!load<std::uint32_t>(t + 0x44)) return 9;
    const std::uint32_t handler = rd32(0x003AD3E0u + (load<std::uint32_t>(t + 0x40) << 2));
    if (!handler) return 16;
    const bool second = handler == 0x002244D8u;
    if (handler != 0x00222938u && !second) return -1;
    const std::uint8_t *const q = second ? span(c.r[5].w[0] + 0x48u, 4) : nullptr;
    if (second && !q) return -1;
    if (!(t[0x5C] & 1u)) return second ? 41 : 40;
    constexpr std::uint32_t list = 0x003AD420u;
    std::uint8_t *const l = PS2_RAM + list;
    const std::uint64_t key = c.r[4].d[0];
    c.r[4].sd[0] = static_cast<std::int32_t>(list);
    c.r[5].d[0] = key;
    const std::int32_t looked = t5_find(c);
    if (looked < 0) return -1;
    if (c.r[2].d[0]) return (second ? 63 : 56) + looked;
    const std::uint32_t count = load<std::uint32_t>(l + 0x800);
    if (static_cast<std::int32_t>(count) >= 0xFF) return (second ? 66 : 60) + looked;
    const std::uint32_t end = load<std::uint32_t>(l + 0x7F8);
    std::uint8_t *const e = span(end, 8);
    if (!e) return -1;
    store<std::uint32_t>(e, thing);
    store<std::uint32_t>(t + 0x54, end);
    if (second) store<std::uint32_t>(e + 4, load<std::uint32_t>(q));
    store<std::uint32_t>(l + 0x800, count + 1u);
    store<std::uint32_t>(l + 0x7F8, list + (count + 1u) * 8u);
    return (second ? 82 : 73) + looked;
}

// ---- a joint pushed out of the stage's walls ------------------------------------------------------------------------------

namespace {

[[gnu::always_inline]] inline float neg(float v) { return from_bits(bits_of(v) ^ 0x80000000u); }

// (0x211DD0 between values: four floats)
[[gnu::always_inline]] inline Vec plus(const Vec &a, const Vec &b) {
    return {settled(a.x + b.x), settled(a.y + b.y), settled(a.z + b.z), settled(a.w + b.w)};
}

// 0x2058E8 (void onto(Vector *out, const Vector *n, const Vector *p, const Vector *q); 0x2059B0 is the same with n and
// p the other way round): q moved along n onto the plane through p that n is the normal of; w = 1. 0x2058E8 runs 84
// instructions with the three products it calls, 0x2059B0 93.
inline Vec onto_plane(Cpu &c, const Vec &n, const Vec &p, const Vec &q) {
    const float at_p = neg(dot(n, p)), at_q = neg(dot(n, q));
    const float by = quotient(c, settled(at_q - at_p), dot(n, n));
    const Vec o = {settled(n.x * by), settled(n.y * by), settled(n.z * by), 1.0f};
    // (0x211DF0: x, y and z of q added)
    return {settled(o.x + q.x), settled(o.y + q.y), settled(o.z + q.z), 1.0f};
}

// 0x205B98 (void meet(Vector *out, Vector *n, const Vector *p, const Vector *a, const Vector *b)): where the line from
// b through a meets the plane through p that n is the normal of; n is made a unit again where it lies (the caller's
// copy changes). A line along the plane: a moved onto it (0x2058E8). The instructions it runs go to `count`.
inline Vec through_plane(Cpu &c, Vec &n, const Vec &p, const Vec &a, const Vec &b, std::int32_t &count) {
    const Vec d = minus(a, b);
    n = unit(c, n);
    const Vec dir = unit(c, d);
    const float at_p = neg(dot(n, p)), at_a = dot(n, a), step = dot(n, dir);
    if (eq(step, 0.0f)) {
        count += 112 + 2 + 84 + 2 + 9;
        return onto_plane(c, n, p, a);
    }
    count += 112 + 24 + 9;
    const float t = quotient(c, neg(settled(at_a + at_p)), step);
    return {settled(settled(t * dir.x) + a.x), settled(settled(t * dir.y) + a.y), settled(settled(t * dir.z) + a.z), 1.0f};
}

// What 0x2059D8 (int along(const Matrix *corners, const Vector *n, const Vector *place)) works out of four corners and
// a normal alone: the turn about y (0x2132C0, by the normal's angle from 0x2DD030 less gp - 31968, kept between gp -
// 31956 and gp - 31964) that lays the wall along x, the corners' least and most x so turned (0x2124E8: the turn's rows
// are (0 + cos, 0, 0 - sin, 0), (0, 1, 0, 0), (0 + sin, 0, 0 + cos, 0), (0, 0, 0, 1)), and whether their y spans
// 50 or more. `count`: the instructions up to the test of the place, with the functions it calls (as their natives
// count them).
struct Upright {
    float cosine, sine, least, most;
    bool tall;
    std::int32_t count;
};

[[gnu::always_inline]] inline float turned_x(const Upright &u, const Vec &p) {
    float x = settled(u.cosine * p.x);
    x = settled(x + 0.0f * p.y);
    x = settled(x + u.sine * p.z);
    return settled(x + 0.0f * p.w);
}

inline bool upright(Cpu &c, const Vec *corners, const Vec &normal, Upright &u) {
    const std::uint32_t gp = c.r[28].w[0];
    float angle;
    if (!angle_of(c, normal.z, normal.x, angle)) return false;
    std::int32_t n = 10 + 33 + 6;
    float turn = settled(angle - from_bits(rd32(gp - 31968u)));
    if (lt(from_bits(rd32(gp - 31964u)), turn)) {
        turn = settled(turn - from_bits(rd32(gp - 31960u)));
        n += 3;
    } else {
        n += 4;
        if (lt(turn, from_bits(rd32(gp - 31956u)))) {
            turn = settled(turn + from_bits(rd32(gp - 31952u)));
            n += 2;
        }
    }
    float sine, cosine;
    sine_cosine(c, turn, sine, cosine);
    // (0x2132C0 with 0x211CE8, 0x2124E8, 0x212478, and the loop over the four rows)
    n += 2 + 21 + (lt(turn, 0.0f) ? 32 : 30) + 5 + 29 + 4 + 11 + 7 + 16 * 4 + 6;
    u.cosine = settled(0.0f + cosine);
    u.sine = settled(0.0f + sine);
    std::uint32_t least_x = rd32(0x00152104u), most_x = rd32(0x00152108u), least_y = least_x, most_y = most_x;
    for (unsigned i = 0; i < 4; ++i) {
        const Vec &p = corners[i];
        const std::uint32_t x = bits_of(turned_x(u, p));
        float y = settled(0.0f * p.x);
        y = settled(y + 1.0f * p.y);
        y = settled(y + 0.0f * p.z);
        y = settled(y + 0.0f * p.w);
        least_x = fp::min(x, least_x);
        most_x = fp::max(x, most_x);
        least_y = fp::min(bits_of(y), least_y);
        most_y = fp::max(bits_of(y), most_y);
    }
    u.least = from_bits(least_x);
    u.most = from_bits(most_x);
    u.tall = le(50.0f, settled(from_bits(most_y) - from_bits(least_y)));
    u.count = n;
    return true;
}

// 0x2059D8's answer for a place (0x212478 turns it): whether the wall is tall and the place, turned, between its ends.
inline bool holds(const Upright &u, const Vec &place, std::int32_t &count) {
    const float x = turned_x(u, place);
    if (!u.tall) {
        count += u.count + 5;
        return false;
    }
    if (!le(u.least, x)) {
        count += u.count + 8;
        return false;
    }
    if (le(x, u.most)) {
        count += u.count + 11;
        return true;
    }
    count += u.count + 12;
    return false;
}

}

// 00206180  int push(Fighter *f, const Wall *w, Vector *place, int joint): whether the joint, from where it was
// (f + 0x5D0 + 16 joint) to the place, comes through the wall (corners +0, +0x10, +0x20, +0x30, normal +0x40) by more
// than its reach (the table at 0x3AB548); both at the height of the fighter's first joint (+0x5D4). If not (both on
// the far side of the wall moved out by the reach, or the place in front of it): 0. If so, where the way (or the place
// itself, where the way runs along the wall) meets the moved wall (0x205B98 / 0x2059B0); if that lies on the wall
// widened by the reach at its ends and the wall is tall (0x2059D8), the place goes there (moved by one more along the
// normal, and onto the wall again first where the fighter's +0x172 / +0x187 say), the wall's direction against the
// fighter's goes to the list at +0x222 / +0x224 and maybe +0x1E0 / +0x220, bits of where the wall faces to the joint's
// byte at +0x210, the place less the reach to the ring of six at +0x240 (+0x2A0 counts), and 1. The upper half of v0
// is that of the place where the joint was, or of the new place where it returns 1. All of it is taken; a place of the
// fighter's lists outside the memory, a wall not on 16 bytes, or a table of angles outside the memory give the call
// back (before anything is written).
std::int32_t t5_upd_push(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], wall = c.r[5].w[0], joint = c.r[7].w[0];
    const std::uint8_t *const pf = span(f, 0x5E0), *const pw = span(wall & ~15u, 0x50);
    std::uint8_t *const pp = span(c.r[6].w[0] & ~15u, 16);
    if (!pf || !pw || !pp || joint > 64u || (f & 15u)) return -1;
    const std::uint8_t *const pq = span(f + 0x5D0u + joint * 16u, 16);
    if (!pq) return -1;
    const std::uint32_t fcr = c.fcr31;
    const auto back = [&]() -> std::int32_t {
        c.fcr31 = fcr;
        return -1;
    };
    const float height = ldf(pf + 0x5D4);
    Vec place = vec_at(pp), was = vec_at(pq);
    place.y = height;
    was.y = height;
    Vec normal = vec_at(pw + 0x40);
    normal.x = neg(normal.x);
    normal.z = neg(normal.z);
    normal.y = 0.0f;
    normal.w = 1.0f;
    normal = unit(c, normal);
    const float far = from_bits(rd32(0x003AB548u + joint * 4u)), reach = neg(far);
    const Vec out = {settled(normal.x * reach), settled(normal.y * reach), settled(normal.z * reach), 0.0f};
    const Vec corner = vec_at(pw);
    const Vec moved = plus(corner, out);
    Vec d = minus(moved, place);
    d.y = 0.0f;
    const float side = dot(normal, d);
    d = minus(moved, was);
    d.y = 0.0f;
    const float other = dot(normal, d);
    if (!le(settled(side * other), 0.0f) || !le(side, 0.0f)) {
        // (v0 = 0; its upper half is the one the place where the joint was went through)
        c.r[2].d[0] = 0;
        c.r[2].w[2] = load<std::uint32_t>(pq + 8);
        c.r[2].w[3] = load<std::uint32_t>(pq + 12);
        return le(settled(side * other), 0.0f) ? 189 : 187;
    }
    // ---- the joint comes through the wall (0x206328 on) ----
    std::uint8_t *const fw = span(f, 0x760);
    if (!fw || (wall & 15u)) return back();
    const std::uint32_t gp = c.r[28].w[0];
    const auto at_gp = [gp](std::uint32_t below) { return from_bits(rd32(gp - below)); };
    std::int32_t n = 247;
    // the wall's corners moved out by the reach (sp + 0x40)
    const Vec corners[4] = {moved, plus(vec_at(pw + 0x10), out), plus(vec_at(pw + 0x20), out), plus(vec_at(pw + 0x30), out)};
    // where the way from the place to where the joint was meets the moved wall (sp + 0x30)
    const Vec dir = unit(c, minus(was, place));
    Vec meet;
    if (eq(dot(normal, dir), 0.0f)) {
        meet = onto_plane(c, normal, corners[0], place);
        n += 6 + 93 + 2;
    } else {
        meet = through_plane(c, normal, corners[0], was, place, n);
        n += 6 + 1;
    }
    // the wall's middle seen from above
    float least_x = from_bits(rd32(0x0015210Cu)), most_x = from_bits(rd32(0x00152110u)), least_z = least_x, most_z = most_x;
    n += 9 + 16;
    for (unsigned i = 0; i < 4; ++i) {
        const float x = ldf(pw + i * 16u), z = ldf(pw + i * 16u + 8u);
        n += 19;
        if (lt(most_x, x)) {
            most_x = x;
            n += 1;
        }
        if (lt(x, least_x)) least_x = x;
        if (lt(most_z, z)) most_z = z;
        if (lt(z, least_z)) least_z = z;
    }
    const float mid_x = settled(settled(most_x + least_x) * 0.5f), mid_z = settled(settled(most_z + least_z) * 0.5f);
    // the moved corners pushed out by the reach once more, away from the middle (sp + 0x80)
    Vec wide[4];
    for (unsigned i = 0; i < 4; ++i) {
        const Vec r = unit(c, {settled(ldf(pw + i * 16u) - mid_x), 0.0f, settled(ldf(pw + i * 16u + 8u) - mid_z), 1.0f});
        wide[i] = plus(corners[i], {settled(r.x * far), settled(r.y * far), settled(r.z * far), r.w});
    }
    n += 55 * 4 + 6;
    Upright u;
    if (!upright(c, wide, normal, u)) return back();
    const bool on = holds(u, meet, n);
    n += 2;
    if (!on) {
        c.r[2].d[0] = 0;
        c.r[2].w[2] = load<std::uint32_t>(pq + 8);
        c.r[2].w[3] = load<std::uint32_t>(pq + 12);
        return n + 1 + 1 + 15;
    }
    // ---- it lies on the wall: everything up to the first write is worked out first ----
    n += 6;
    const std::int32_t h172 = static_cast<std::int16_t>(load<std::uint16_t>(fw + 0x172));
    bool again = h172 != 0;
    if (h172 == -1) {
        again = fw[0x187] == 0;
        n += 2;
    }
    n += 2;
    if (again) {
        meet = onto_plane(c, normal, corners[0], place);
        n += 5 + 93;
    }
    normal.x = neg(normal.x);
    normal.y = neg(normal.y);
    normal.z = neg(normal.z);
    meet = plus(meet, normal);
    n += 14 + 5;
    // the fighter's facing (+0x20) as an angle of 16 bits, negated
    const float facing = ldf(fw + 0x20);
    float a = facing;
    n += 5;
    if (lt(at_gp(31948), facing)) {
        a = settled(facing - at_gp(31944));
        n += 3;
    } else {
        n += 4;
        if (lt(facing, at_gp(31940))) {
            a = settled(facing + at_gp(31936));
            n += 2;
        }
    }
    n += 5;
    if (lt(a, 0.0f)) {
        a = settled(a + at_gp(31932));
        n += 2;
    }
    const float k20 = at_gp(31924);
    const std::uint32_t mine = 0u - static_cast<std::uint32_t>(static_cast<std::int32_t>(
                                        static_cast<std::int16_t>(fp::cvt_w_s(bits_of(quotient(c, settled(a * at_gp(31928)), k20))))));
    n += 15 + 33;
    // the wall's angle (of the normal turned outwards) against it, and its eighth of a turn
    float angle;
    if (!angle_of(c, normal.z, normal.x, angle)) return back();
    float b = angle;
    n += 5;
    if (lt(at_gp(31920), angle)) {
        b = settled(angle - k20);
        n += 2;
    } else {
        n += 4;
        if (lt(angle, at_gp(31916))) b = settled(angle + k20);
    }
    n += 5;
    if (lt(b, 0.0f)) {
        b = settled(b + at_gp(31912));
        n += 2;
    }
    const float k20b = at_gp(31904);
    const std::uint32_t theirs = static_cast<std::uint32_t>(static_cast<std::int32_t>(
        static_cast<std::int16_t>(fp::cvt_w_s(bits_of(quotient(c, settled(b * at_gp(31908)), k20b))))));
    std::int64_t s1 = static_cast<std::int32_t>(mine - theirs - 0x2000u);
    std::int64_t t = s1;
    n += 14;
    if (s1 < 0) {
        t = s1 + 0xFFFF;
        n += 2;
    }
    t = static_cast<std::int64_t>(static_cast<std::uint64_t>(t >> 16) << 16);
    s1 -= t;
    n += 5;
    if (s1 < 0) {
        s1 += 0xFFFF;
        n += 2;
    }
    // the wall's direction along it (the normal's z negated against its x), as an angle of 16 bits
    if (!angle_of(c, neg(normal.z), normal.x, angle)) return back();
    float g = angle;
    n += 4 + 33 + 5;
    if (lt(at_gp(31900), angle)) {
        g = settled(angle - k20b);
        n += 2;
    } else {
        n += 4;
        if (lt(angle, at_gp(31896))) g = settled(angle + k20b);
    }
    n += 5;
    if (lt(g, 0.0f)) {
        g = settled(g + at_gp(31892));
        n += 2;
    }
    const float k3 = at_gp(31884);
    const std::uint32_t along_w = fp::cvt_w_s(bits_of(quotient(c, settled(g * at_gp(31888)), k3)));
    const std::int32_t along = static_cast<std::int32_t>((along_w << 16) + 0x40000000u) >> 16;
    n += 14;
    // the fighter's own direction of 16 bits: +0x2AA, or from +0x20 where +0x14E is set and +0x148, +0x184 allow
    std::uint32_t mine16 = load<std::uint16_t>(fw + 0x2AA);
    bool turned = false;
    if (load<std::uint16_t>(fw + 0x14E) == 0) {
        n += 1;
    } else {
        n += 3;
        if (load<std::uint16_t>(fw + 0x148) == 0) {
            n += 4;
            turned = fw[0x184] != 12u;
        }
    }
    if (turned) {
        float h = facing;
        n += 5;
        if (lt(at_gp(31880), facing)) {
            h = settled(facing - k3);
            n += 2;
        } else {
            n += 4;
            if (lt(facing, at_gp(31876))) h = settled(facing + k3);
        }
        n += 5;
        if (lt(h, 0.0f)) {
            h = settled(h + at_gp(31872));
            n += 2;
        }
        mine16 = static_cast<std::uint32_t>(static_cast<std::int32_t>(
            static_cast<std::int16_t>(fp::cvt_w_s(bits_of(quotient(c, settled(h * at_gp(31868)), at_gp(31864)))))));
        n += 11;
    }
    std::int32_t apart = static_cast<std::int16_t>(mine16 - static_cast<std::uint32_t>(along) - 0x8000u);
    if (apart < 0) apart = ~apart;
    std::uint32_t off = static_cast<std::uint32_t>(apart) & 0xFFFFu;
    n += 6;
    // the place the fighter stands on (+0x750) moved as the joint is, tested against the wall too
    Vec stand = plus(vec_at(fw + 0x750), minus(meet, place));
    stand.w = 1.0f;
    normal.x = neg(normal.x);
    normal.z = neg(normal.z);
    n += 7 + 5 + 4 + 5 + 14;
    // (0x2059D8 again: the same corners, and the normal's x and z as they were; only the place is new)
    if (!holds(u, stand, n)) off = 0xFFFFu;
    n += 6;
    // the walls' directions the fighter has met (+0x222 how many, +0x224 on)
    const std::uint32_t had = load<std::uint16_t>(fw + 0x222);
    const std::int32_t many = static_cast<std::int16_t>(had);
    bool fresh = true;
    if (many > 0) {
        const std::uint8_t *const list = span(f + 0x224u, static_cast<std::uint32_t>(many) * 2u);
        if (!list) return back();
        for (std::int32_t i = 0; i < many; ++i)
            if (static_cast<std::int16_t>(load<std::uint16_t>(list + i * 2)) == along) fresh = false;
        n += 2 + 10 * many;
    }
    std::uint8_t *const slot = fresh ? span(f + 0x224u + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(had)) * 2), 2) : nullptr;
    if (fresh && !slot) return back();
    // ---- the writes, in the game's order ----
    n += 3;
    if (fresh) {
        store<std::uint16_t>(fw + 0x222, static_cast<std::uint16_t>(had + 1u));
        store<std::uint16_t>(slot, static_cast<std::uint16_t>(along));
        n += 9;
        if (static_cast<std::int16_t>(load<std::uint16_t>(fw + 0x222)) >= 2) {
            store<std::uint16_t>(fw + 0x222, 1u);
            n += 2 + 1;
        }
    } else {
        n += 1;
    }
    const bool near = off < 0x2390u;
    n += 2;
    if (near) {
        const float by = quotient(c, from_bits(fp::cvt_s_w(off)), at_gp(31860));
        const std::uint32_t most = fp::min(0x3F800000u, bits_of(settled(at_gp(31856) - by)));
        const std::uint32_t now = fp::max(load<std::uint32_t>(fw + 0x1E0), most);
        store<std::uint32_t>(fw + 0x1E0, now);
        n += 16 + 1;
        if (eq(from_bits(now), from_bits(most))) {
            store<std::uint16_t>(fw + 0x220, static_cast<std::uint16_t>(along));
            n += 1;
        }
    }
    // which ways the wall faces, against the fighter (bits 0 to 3), and 0x20 where it is near
    const std::uint64_t q = static_cast<std::uint64_t>(s1);
    std::uint32_t faces = 0;
    if (0xB8DFull < q - 0x4390u) faces = 1;
    if (q - 0x3C71u < 0x471Full) faces |= 2;
    if (q - 0x7C71u < 0x471Full) faces |= 4;
    if (0xB8E0ull < q - 0x390u) faces |= 8;
    n += 23;
    if (faces) {
        if (near) faces |= 0x20;
        n += 2;
    }
    fw[0x210 + joint] = static_cast<std::uint8_t>(fw[0x210 + joint] | faces);
    const std::uint32_t ring = load<std::uint16_t>(fw + 0x2A0);
    store<std::uint16_t>(fw + 0x2A0, static_cast<std::uint16_t>(ring + 1u));
    std::uint8_t *const kept = fw + 0x240 + (static_cast<std::int16_t>(ring) % 6) * 16;
    const Vec back_out = minus(meet, out);
    stf(kept, back_out.x), stf(kept + 4, back_out.y), stf(kept + 8, back_out.z), stf(kept + 12, back_out.w);
    stf(pp, meet.x), stf(pp + 4, meet.y), stf(pp + 8, meet.z), stf(pp + 12, meet.w);
    n += 21 + 5 + 9 + 1 + 15;
    // (v0 = 1; its upper half the new place's z and w, through which it went)
    c.r[2].d[0] = 1;
    c.r[2].w[2] = bits_of(meet.z);
    c.r[2].w[3] = bits_of(meet.w);
    return n;
}

// 00206E08  int keep_out(Fighter *f, const Vector *to, Vector *out, int joint, float reach): the joint's new place (to,
// copied to out) kept out of the stage's walls. The things within reach of the way from where the joint was (f +
// 0x5D0 + 16 joint) to it are listed by 0x224590 (the game's code); every wall of them is given to 0x206180, which
// moves out where the joint comes through one; while one does (at most 100 times) all are tried again. When any did, a
// second look (0x206A68 for each wall, the game's code) tells a wall of a thing that breaks (0x205DA8, 0x206128). Then
// f + 0x220 (a halfword) is set from +0x222, +0x224, +0x226. Returns whether any wall moved it. Here the walk through
// the list is host code and 0x206180 is t5_upd_push; what that does not take, and the rest, is the game's code.
std::int32_t t5_upd_keep_out(Cpu &c) {
    const std::uint32_t f = c.r[4].w[0], to = c.r[5].w[0], out = c.r[6].w[0], joint = c.r[7].w[0];
    const std::uint32_t sp = c.r[29].w[0], frame_at = sp - 0x150u;
    std::uint8_t *const pf = span(f, 0x760);
    const std::uint8_t *const pt = span(to & ~15u, 16), *const pa = span(to, 12);
    std::uint8_t *const po = span(out & ~15u, 16), *const frame = span(frame_at, 0x150);
    if (!pf || !pt || !pa || !po || !frame || (f & 15u) || (sp & 15u) || joint > 64u) return -1;
    const std::uint8_t *const was = pf + 0x5D0u + joint * 16u;
    if (0x5D0u + joint * 16u + 16u > 0x760u) return -1;
    // (the list's kinds as the switches at 0x206F88 and 0x207110 have them)
    for (std::uint32_t kind = 0; kind < 11u; ++kind) {
        if (rd32(0x00464280u + kind * 4u) != (kind == 3u ? 0x00206F90u : kind == 9u ? 0x00207008u : 0x00207074u)) return -1;
        if (rd32(0x004642B0u + kind * 4u) != (kind == 3u ? 0x00207118u : kind == 9u ? 0x00207190u : 0x00207200u)) return -1;
    }
    const std::uint32_t args[4] = {f, to, out, joint};
    std::int32_t n = 19 + 9 + 11 + 5 + 45;
    copy16(po, pt);
    // How far to look: half the reach more than the way is long (seen from above), around the way's middle.
    const float rx = settled(ldf(was) - ldf(pt)), rz = settled(ldf(was + 8) - ldf(pt + 8));
    FpuReg length;
    length.v = settled(settled(rx * rx) + rz * rz);
    length = fp::ee::sqrt(c.fcr31, length);
    const float reach = c.f[12].v, half = settled(reach * 0.5f);
    const float cx = settled(settled(ldf(was) + ldf(pa)) * 0.5f), cz = settled(settled(ldf(was + 8) + ldf(pa + 8)) * 0.5f);
    const float far = from_bits(fp::max(bits_of(reach), bits_of(settled(length.v + half))));
    std::memset(frame, 0, 0x30);
    store<std::uint32_t>(frame, 0x3F800000u);
    store<std::uint32_t>(frame + 0x14, 0x3F800000u);
    store<std::uint32_t>(frame + 0x28, 0x3F800000u);
    stf(frame + 0x30, cx);
    store<std::uint32_t>(frame + 0x34, 0u);
    stf(frame + 0x38, cz);
    store<std::uint32_t>(frame + 0x3C, 0x3F800000u);
    stf(frame + 0x40, far);
    store<std::uint32_t>(frame + 0x70, 2u);
    // (v0 went through the middle's quadword: its upper half, unless what is called changes it)
    c.r[2].w[2] = bits_of(cz);
    c.r[2].w[3] = 0x3F800000u;
    c.r[4].d[0] = 0, c.r[5].sd[0] = static_cast<std::int32_t>(frame_at), c.r[6].d[0] = 0;
    {
        // (0x224590, the things near a place: host code where tekken5_ee_logic.cpp is linked in)
        std::int32_t took = -1;
        if (t5_logic_things_near) {
            const std::uint64_t sp = c.r[29].d[0];
            c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x150u);
            took = t5_logic_things_near(c);
            c.r[29].d[0] = sp;
        }
        n += took >= 0 ? took : guest(c, 0x00224590u, 0x150u);
    }
    constexpr std::uint32_t list = 0x003AD420u;
    // A wall given to 0x206180 / 0x206A68: what it returns
    const auto call = [&](std::uint32_t pc, std::uint32_t wall, std::uint32_t place) -> std::uint32_t {
        c.r[4].sd[0] = static_cast<std::int32_t>(args[0]);
        c.r[5].sd[0] = static_cast<std::int32_t>(wall);
        c.r[6].sd[0] = static_cast<std::int32_t>(place);
        c.r[7].sd[0] = static_cast<std::int32_t>(args[3]);
        const std::int32_t took = pc == 0x00206180u ? t5_upd_push(c) : -1;
        n += took >= 0 ? took : guest(c, pc, 0x150u);
        return c.r[2].w[0];
    };
    // A thing's walls: where they are and how many (kinds 3 and 9; nothing for the others)
    const auto walls_of = [&](std::uint32_t thing, std::uint32_t &first) -> std::int32_t {
        const std::uint32_t kind = rd32(thing + 0x40u);
        if (kind == 3u) {
            const std::uint32_t m = rd32(thing + 0x44u);
            first = m + 0x20u;
            n += 12 + 5 + 1 + 2;
            return static_cast<std::int32_t>(rd32(m + 0x10u));
        }
        if (kind == 9u) {
            const std::uint32_t m = rd32(thing + 0x44u);
            first = m + 0x10u;
            n += 12 + 5 + 1;
            return static_cast<std::int32_t>(rd32(m));
        }
        n += kind < 11u ? 12 : 6;
        return 0;
    };
    std::uint32_t moved = 0;
    for (std::uint32_t round = 0;;) {
        bool any = false;
        n += 10;
        for (std::uint32_t entry = list; entry != rd32(list + 0x7F8u); entry += 8u) {
            std::uint32_t first = 0;
            const std::int32_t count = walls_of(rd32(entry), first);
            for (std::int32_t i = 0; i < count; ++i) {
                const std::uint32_t v = call(0x00206180u, first + static_cast<std::uint32_t>(i) * 0x50u, out);
                n += v ? 15 : 17;
                any = any || v;
            }
            n += 9;
        }
        n += 2;
        if (!any) break;
        moved = 1;
        n += 5;
        if (++round >= 100u) break;
    }
    n += 2;
    if (moved) {
        n += 8;
        for (std::uint32_t entry = list; entry != rd32(list + 0x7F8u); entry += 8u) {
            const std::uint32_t thing = rd32(entry), owner = rd32(thing + 0x58u);
            std::uint32_t first = 0, hit_wall = 0;
            bool hit = false;
            const std::int32_t count = walls_of(thing, first);
            for (std::int32_t i = 0; i < count; ++i) {
                const std::uint32_t wall = first + static_cast<std::uint32_t>(i) * 0x50u;
                const std::uint32_t v = call(0x00206A68u, wall, to);
                n += 17;
                if (v) hit = true, hit_wall = wall;
            }
            n += 10;
            if (hit && owner && rd32(owner + 0x6Cu)) {
                c.r[4].sd[0] = static_cast<std::int32_t>(f);
                c.r[5].sd[0] = static_cast<std::int32_t>(owner);
                c.r[6].sd[0] = static_cast<std::int32_t>(hit_wall);
                c.r[7].sd[0] = static_cast<std::int32_t>(joint);
                n += 8 + guest(c, 0x00205DA8u, 0x150u);
                c.r[4].sd[0] = static_cast<std::int32_t>(f);
                n += guest(c, 0x00206128u, 0x150u);
            }
        }
    }
    // f + 0x220: +0x224 while +0x222 is under 2, else between +0x224 and +0x226 (as angles of 16 bits)
    const std::int32_t many = static_cast<std::int16_t>(load<std::uint16_t>(pf + 0x222));
    std::uint32_t value;
    if (many < 2) {
        value = load<std::uint16_t>(pf + 0x224);
        n += 19;
    } else {
        const std::uint32_t a = load<std::uint16_t>(pf + 0x224), b = load<std::uint16_t>(pf + 0x226);
        const std::uint32_t ab = (a - b) & 0xFFFFu, ba = (b - a) & 0xFFFFu;
        value = ab < ba ? a - (ab >> 1) : b - (ba >> 1);
        n += 30;
    }
    store<std::uint16_t>(pf + 0x220, static_cast<std::uint16_t>(value));
    c.r[2].sd[0] = static_cast<std::int32_t>(moved);
    return n;
}

// ---- the floor under a place ----------------------------------------------------------------------------------------------

namespace {

// 0x22DC08 (void floor_test(const Vector *place, const Polygon *p, int id, Floor *result)) between values: whether
// the place (seen from above) lies in the polygon (its count at +0x1C, its corners from +0x20, 16 bytes each; the
// plane's normal at +0x10): the areas of the fan from its last corner against those of the fan from the place, as near
// as the factor at gp - 31552 says. If so, the polygon's height there goes to the highest (+0, its id at +8) and the
// lowest (+4, its id at +0xC) of the result. The instructions it runs. (0x22DC08 itself has no host function: its
// other caller, 0x22DEE0, is not reached in the fight's frames.)
inline std::int32_t floor_at(Cpu &c, const std::uint8_t *place, const std::uint8_t *poly, std::uint32_t corners, std::uint8_t *result,
                             std::uint32_t id) {
    const std::int32_t count = static_cast<std::int32_t>(corners);
    const std::uint8_t *const v = poly + 0x20;
    const float px = ldf(place), pz = ldf(place + 8);
    // (one term of a fan: |(b.x - a.x)(o.z - a.z) - (b.z - a.z)(o.x - a.x)|)
    const auto term = [](const std::uint8_t *a, const std::uint8_t *b, float ox, float oz) {
        const float az = ldf(a + 8), ax = ldf(a);
        const float dz = settled(oz - az), dx = settled(ldf(b) - ax);
        const float acc = settled(dx * dz);
        const float ex = settled(ox - ax), ez = settled(ldf(b + 8) - az);
        return from_bits(bits_of(settled(acc - ez * ex)) & 0x7FFFFFFFu);
    };
    std::int32_t n = 15 + 3 + 24 + 3 + 2;
    float whole = 0.0f, parts = 0.0f;
    if (count - 2 > 0) {
        const std::uint8_t *const last = v + static_cast<std::uint32_t>(count) * 16u - 16u;
        const float lx = ldf(last), lz = ldf(last + 8);
        for (std::int32_t i = 0; i < count - 2; ++i) whole = settled(whole + term(v + i * 16, v + i * 16 + 16, lx, lz));
        n += 5 + 18 * (count - 2);
    }
    std::int32_t i = 0;
    if (count - 1 > 0) {
        for (; i < count - 1; ++i) parts = settled(parts + term(v + i * 16, v + i * 16 + 16, px, pz));
        n += 5 + 18 * (count - 1);
    } else {
        n += 2;
    }
    parts = settled(parts + term(v + i * 16, v, px, pz));
    const float near = from_bits(bits_of(settled(whole * from_bits(rd32(c.r[28].w[0] - 31552u)))) & 0x7FFFFFFFu);
    const float off = from_bits(bits_of(settled(whole - parts)) & 0x7FFFFFFFu);
    if (!le(off, near)) return n + 1;
    // the height of the polygon's plane over the place
    const std::uint8_t *const normal = poly + 0x10;
    const float nx = ldf(normal), ny = ldf(normal + 4), nz = ldf(normal + 8);
    float d = settled(nx * ldf(v));
    d = settled(d + ny * ldf(v + 4));
    d = settled(d + nz * ldf(v + 8));
    const float ax = settled(nx * px), az = settled(nz * pz);
    const float by = quotient(c, 1.0f, ny);
    const float y = settled(settled(settled(d - ax) - az) * by);
    n += 24 + 3;
    if (lt(ldf(result), y)) {
        stf(result, y);
        store<std::uint32_t>(result + 8, id);
        n += 4;
    } else {
        n += 1;
    }
    if (lt(y, ldf(result + 4))) {
        store<std::uint32_t>(result + 12, id);
        stf(result + 4, y);
        n += 2;
    }
    return n;
}

}

// 0022DE10  void floors(const Vector *place, const Polygon *first, int id, Floor *result, int count): the polygons one
// after the other (each 0x20 bytes and 16 a corner); those whose circle (seen from above: the centre at +0, the
// square of the radius at +0xC) holds the place are tested by 0x22DC08. VF16 and VF31 are left as the game's code
// leaves them (the place less the last polygon's centre, and that centre).
std::int32_t t5_upd_floors(Cpu &c) {
    const std::uint32_t at = c.r[4].w[0], result_at = c.r[7].w[0], id = c.r[6].w[0];
    const std::int32_t count = c.r[8].sw[0];
    const std::uint8_t *const place = span(at, 16);
    std::uint8_t *const result = span(result_at, 16);
    if (!place || !result || (at & 15u) || c.r[8].sd[0] != count) return -1;
    if (count <= 0) return 21;
    // (where the polygons are, before anything is changed)
    std::uint32_t poly = c.r[5].w[0];
    for (std::int32_t k = 0; k < count; ++k) {
        const std::uint8_t *const p = span(poly, 0x20);
        if (!p || (poly & 15u)) return -1;
        const std::uint32_t corners = load<std::uint32_t>(p + 0x1C);
        if (corners > 0x1000u || !span(poly + 0x20u, corners * 16u + 16u)) return -1;
        poly += corners * 16u + 0x20u;
    }
    poly = c.r[5].w[0];
    std::int32_t n = 16 + 8;
    const Vec where = vec_at(place);
    Vec d{}, centre{};
    for (std::int32_t k = 0; k < count; ++k) {
        const std::uint8_t *const p = PS2_RAM + poly;
        centre = vec_at(p);
        d = minus(where, centre);
        float acc = settled(d.x * d.x);
        acc = settled(acc + d.z * d.z);
        const std::uint32_t corners = load<std::uint32_t>(p + 0x1C);
        if (le(acc, ldf(p + 12))) n += 27 + floor_at(c, place, p, corners, result, id);
        else n += 26;
        poly += corners * 16u + 0x20u;
    }
    set_vf(c.vu0.vf[16], d.x, d.y, d.z, d.w);
    set_vf(c.vu0.vf[31], centre.x, centre.y, centre.z, centre.w);
    return n;
}

}
