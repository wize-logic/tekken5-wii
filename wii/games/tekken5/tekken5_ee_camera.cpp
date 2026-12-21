// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the camera's derived matrices, written for the host, and four smaller functions of the same
// frame (at the end: 0x1F50A8, 0x335660, 0x2DF450, 0x330AA0). The list is tekken5_ee_camera.txt.
//
// The camera (0x400480, 0x400 bytes) keeps four matrices it is given (rows of four floats, a point is a row on the
// left): +0x000 the view (A), +0x040 the projection (B), +0x080 the screen (C), +0x0C0 a last one (D, the identity
// with a depth range and an offset); and what is made of them every time one of the four is set again:
//   +0x100 A*B*C*D          +0x140 B*C*D             +0x180 a depth-only product of D, C and B, rows 0..3 as x, y, -z, w
//   +0x1C0 A*B              +0x200 C*D               +0x240 (C*D) with x and y scaled by the clip box (338BB8)
//   +0x280 A inverted       +0x2C0 B inverted (LU)   +0x300 C inverted
//   +0x340 the four side planes of B (columns)        +0x380 those planes in the view's space (A applied)
//   +0x3C0 the near plane, +0x3D0 it in the view's space, +0x3E0 the far plane
//   +0x3F0 B is a perspective (its +0x2C is not zero), +0x3F8 the renderer's state (0x400D68), whose virtual function
//   marks the blocks made of the camera's matrices stale.
// 0x3393E0, 0x339468, 0x339530, 0x3395B8 set A, B, C, D and make what depends on it. Their leaves (0x338938 ...) use
// the vector unit's programs at 0xC80 (VF28..31 times VF24..27, in the program's own floats), 0xD00 (VF28..31 pushed
// to VF12..15, those to VF8..11) and 0xD40 (popped back), and the game's 0x32E128 (inverse of a rotation, scale and
// place), 0x32E668 (a row times VF28..31) and 0x344630 (a vector made a unit). All of that is done here between
// values. What the vector unit is left with: VF28..31 and VF12..15 as they were, VF8..11 = VF12..15 (one push and one
// pop); the rest (VF1..5, VF24..27, ACC, Q, the flags) are killed: nothing reads them after (vulive.py).

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

#include "ps2/vu_fast.hpp"

namespace ps2::native {

namespace {

using vufast::Real;

struct Mat {
    float m[4][4];
};

[[gnu::always_inline]] inline Mat get_mat(const std::uint8_t *p) {
    Mat a;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) a.m[i][k] = ldf(p + i * 16u + k * 4u);
    return a;
}

[[gnu::always_inline]] inline void put_mat(std::uint8_t *p, const Mat &a) {
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) stf(p + i * 16u + k * 4u, a.m[i][k]);
}

// The EE's vector instructions as the translation does them with PS2_FAST_FP (ps2/vu.hpp, the lane-by-lane forms):
// a product, a sum, a multiply-add or -subtract each settled once; the forms that set the flags (the helpers of
// old) settle the product as well.
[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float msub(float acc, float a, float b) { return settled(acc - a * b); }
[[gnu::always_inline]] inline float madd2(float acc, float a, float b) { return settled(acc + settled(a * b)); }
[[gnu::always_inline]] inline float msub2(float acc, float a, float b) { return settled(acc - settled(a * b)); }
[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }

// The program at 0xC80: x times y, each row's sum in the program's own numbers (vu_fast.hpp: floats, or doubles on
// the Wii, rounded where the row is kept).
inline Mat micro_product(const Mat &x, const Mat &y) {
    Mat r;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) {
            Real a = static_cast<Real>(y.m[0][k]) * static_cast<Real>(x.m[i][0]);
            a = a + static_cast<Real>(y.m[1][k]) * static_cast<Real>(x.m[i][1]);
            a = a + static_cast<Real>(y.m[2][k]) * static_cast<Real>(x.m[i][2]);
            r.m[i][k] = vufast::narrow(a + static_cast<Real>(y.m[3][k]) * static_cast<Real>(x.m[i][3]));
        }
    return r;
}

// vopmula.xyz ACC, s, t then vopmsub.xyz d, t, s: s cross t
struct V3 {
    float x, y, z;
};
[[gnu::always_inline]] inline V3 cross(const float *s, const float *t) {
    const float a0 = mul(s[1], t[2]), a1 = mul(s[2], t[0]), a2 = mul(s[0], t[1]);
    return {msub2(a0, t[1], s[2]), msub2(a1, t[2], s[0]), msub2(a2, t[0], s[1])};
}

// 0x32E128: x (a rotation with a scale, and a place in the fourth row) inverted. The determinant from the first
// three rows; when its exponent is zero (the status flag the game reads) it is taken as one.
inline Mat invert(const Mat &x) {
    const V3 v3 = cross(x.m[0], x.m[1]), v4 = cross(x.m[1], x.m[2]), v5 = cross(x.m[2], x.m[0]);
    const float v1x = add(0.0f, x.m[2][1]), v2x = add(0.0f, x.m[2][2]);
    float det = mul(x.m[2][0], v3.x);
    det = madd(det, v1x, v3.y);
    det = madd2(det, v2x, v3.z);
    if (!(bits_of(det) & 0x7F800000u)) det = add(0.0f, 1.0f);
    const float q = from_bits(fp::div(0x3F800000u, bits_of(det)).value);
    Mat r;
    r.m[0][0] = mul(add(0.0f, v4.x), q), r.m[0][1] = mul(add(0.0f, v5.x), q), r.m[0][2] = mul(add(0.0f, v3.x), q);
    r.m[1][0] = mul(add(0.0f, v4.y), q), r.m[1][1] = mul(add(0.0f, v5.y), q), r.m[1][2] = mul(add(0.0f, v3.y), q);
    r.m[2][0] = mul(add(0.0f, v4.z), q), r.m[2][1] = mul(add(0.0f, v5.z), q), r.m[2][2] = mul(add(0.0f, v3.z), q);
    r.m[0][3] = r.m[1][3] = r.m[2][3] = 0.0f;
    static constexpr float kZeroOne[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    for (unsigned k = 0; k < 4; ++k) {
        float acc = add(kZeroOne[k], 0.0f);
        acc = msub(acc, r.m[0][k], x.m[3][0]);
        acc = msub(acc, r.m[1][k], x.m[3][1]);
        r.m[3][k] = msub(acc, r.m[2][k], x.m[3][2]);
    }
    return r;
}

// 0x32E668: the row p times x
[[gnu::always_inline]] inline void row_times(const float *p, const Mat &x, float *out) {
    for (unsigned k = 0; k < 4; ++k) {
        float acc = mul(x.m[0][k], p[0]);
        acc = madd(acc, x.m[1][k], p[1]);
        acc = madd(acc, x.m[2][k], p[2]);
        out[k] = madd(acc, x.m[3][k], p[3]);
    }
}

// 0x344630: v by 1 / its length (x, y and z)
inline void unit4(float *v) {
    const float xx = mul(v[0], v[0]), yy = mul(v[1], v[1]), zz = mul(v[2], v[2]);
    (void)mul(v[3], v[3]);
    float acc = mul(1.0f, xx);
    acc = madd(acc, 1.0f, yy);
    const float length = madd(acc, 1.0f, zz);
    const float q = from_bits(fp::rsqrt(0x3F800000u, bits_of(length)).value);
    for (unsigned k = 0; k < 4; ++k) v[k] = mul(v[k], q);
}

struct Camera {
    Cpu &c;
    std::uint8_t *o;
    std::int32_t n = 0;

    [[gnu::always_inline]] Mat at(std::uint32_t off) const { return get_mat(o + off); }
    [[gnu::always_inline]] void keep(std::uint32_t off, const Mat &a) { put_mat(o + off, a); }

    // 0x338938: +0x100 = A*B*C*D
    void all() {
        keep(0x100u, micro_product(micro_product(micro_product(at(0x000u), at(0x040u)), at(0x080u)), at(0x0C0u)));
        n += 33;
    }
    // 0x3389C0: +0x140 = B*C*D
    void bcd() {
        keep(0x140u, micro_product(micro_product(at(0x040u), at(0x080u)), at(0x0C0u)));
        n += 27;
    }
    // 0x338A30: +0x180, the depth of D carried through C and B (the lanes z and w of the rows 2 and 3 only), the third
    // row turned round
    void depth() {
        Mat x = at(0x0C0u);
        for (std::uint32_t off : {0x080u, 0x040u}) {
            const std::uint8_t *const y = o + off;
            const float y2z = ldf(y + 0x28u), y2w = ldf(y + 0x2Cu), y3z = ldf(y + 0x38u), y3w = ldf(y + 0x3Cu);
            const float z2 = madd(mul(x.m[2][2], y2z), x.m[3][2], y2w), w2 = madd(mul(x.m[2][3], y2z), x.m[3][3], y2w);
            const float z3 = madd(mul(x.m[2][2], y3z), x.m[3][2], y3w), w3 = madd(mul(x.m[2][3], y3z), x.m[3][3], y3w);
            x.m[2][2] = z2, x.m[2][3] = w2, x.m[3][2] = z3, x.m[3][3] = w3;
        }
        for (unsigned k = 0; k < 4; ++k) {
            x.m[0][k] = mul(x.m[0][k], 1.0f);
            x.m[1][k] = mul(x.m[1][k], 1.0f);
            x.m[2][k] = mul(x.m[2][k], -1.0f);
        }
        keep(0x180u, x);
        n += 43;
    }
    // 0x338BB8: +0x240 = A*B (+0x1C0) with x and y by 1 / |the clip box (0x4831B0) through the inverse of C*D|
    void boxed() {
        const Mat inv = invert(at(0x200u));
        const std::uint8_t *const box = PS2_RAM + 0x004831B0u;
        const float p[4] = {ldf(box), ldf(box + 4), ldf(box + 8), ldf(box + 12)};
        float t[4];
        row_times(p, inv, t);
        float ax = t[0], ay = t[1];
        if (lt(ax, 0.0f)) ax = neg(ax);
        const float fx = quotient(c, 1.0f, ax);
        if (lt(ay, 0.0f)) ay = neg(ay);
        const float fy = quotient(c, 1.0f, ay);
        Mat r = at(0x1C0u);
        for (unsigned i = 0; i < 4; ++i) {
            r.m[i][0] = mul(r.m[i][0], fx);
            r.m[i][1] = mul(r.m[i][1], fy);
        }
        keep(0x240u, r);
        n += 14 + 42 + 9 + 9 + 9 + 11 + 22;
    }
    // 0x338AE0: +0x1C0 = A*B, then 0x338BB8
    void ab() {
        keep(0x1C0u, micro_product(at(0x000u), at(0x040u)));
        n += 27;
        boxed();
    }
    // 0x338B50: +0x200 = C*D, then 0x338BB8
    void cd() {
        keep(0x200u, micro_product(at(0x080u), at(0x0C0u)));
        n += 26;
        boxed();
    }
    // 0x338CC0: +0x280 = A inverted
    void view_inverse() {
        keep(0x280u, invert(at(0x000u)));
        n += 22 + 42;
    }
    // 0x338D70: +0x300 = C inverted
    void screen_inverse() {
        keep(0x300u, invert(at(0x080u)));
        n += 22 + 42;
    }
    // 0x339160: +0x380 = the planes at +0x340 in the view's space (A's rows: the first three without their place)
    void planes_seen() {
        const Mat f = at(0x340u), a = at(0x000u);
        Mat r;
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned k = 0; k < 4; ++k) {
                float acc = mul(f.m[0][k], a.m[i][0]);
                acc = madd(acc, f.m[1][k], a.m[i][1]);
                acc = madd(acc, f.m[2][k], a.m[i][2]);
                r.m[i][k] = i == 3 ? madd(acc, f.m[3][k], a.m[i][3]) : acc;
            }
        keep(0x380u, r);
        n += 35;
    }
    // 0x339298: +0x3D0 = A times the plane at +0x3C0 (as a column)
    void near_seen() {
        const Mat a = at(0x000u);
        const std::uint8_t *const v = o + 0x3C0u;
        const float p[4] = {ldf(v), ldf(v + 4), ldf(v + 8), ldf(v + 12)};
        std::uint8_t *const out = o + 0x3D0u;
        for (unsigned k = 0; k < 4; ++k) {
            float acc = mul(a.m[k][0], p[0]);
            acc = madd(acc, a.m[k][1], p[1]);
            acc = madd(acc, a.m[k][2], p[2]);
            stf(out + k * 4u, madd(acc, a.m[k][3], p[3]));
        }
        n += 54;
    }
    // 0x338DC8: the four side planes of B, each a unit, as the columns of +0x340; then 0x339160. A perspective
    // (B's +0x3C is zero) has them through the eye, a parallel projection at the box's sides.
    void planes(bool perspective) {
        const std::uint8_t *const b = o + 0x040u;
        const float b0x = ldf(b), b1y = ldf(b + 0x14u);
        float p[4][4];
        if (perspective) {
            const float b2x = ldf(b + 0x20u), b2y = ldf(b + 0x24u), b2w = ldf(b + 0x2Cu);
            const float m2w = neg(b2w);
            float f21 = settled(b2x - b2w);
            float f20 = settled(b2y - b2w);
            float f0 = settled(b2x - m2w);
            f21 = quotient(c, f21, b0x);
            float f22 = settled(b2y - m2w);
            f0 = quotient(c, f0, b0x);
            f21 = neg(f21);
            f20 = quotient(c, f20, b1y);
            f22 = quotient(c, f22, b1y);
            const float rows[4][4] = {{1.0f, 0.0f, f0, 0.0f}, {-1.0f, 0.0f, f21, 0.0f}, {0.0f, 1.0f, f22, 0.0f}, {0.0f, -1.0f, neg(f20), 0.0f}};
            std::memcpy(p, rows, sizeof p);
            n += 188;
        } else {
            const float b3x = ldf(b + 0x30u), b3y = ldf(b + 0x34u);
            float f0 = settled(-1.0f - b3x);
            float f21 = settled(-1.0f - b3y);
            float f20 = settled(1.0f - b3x);
            f0 = quotient(c, f0, b0x);
            float f23 = settled(1.0f - b3y);
            f21 = quotient(c, f21, b1y);
            f0 = neg(f0);
            f20 = quotient(c, f20, b0x);
            f23 = quotient(c, f23, b1y);
            f21 = neg(f21);
            const float rows[4][4] = {{1.0f, 0.0f, 0.0f, f0}, {-1.0f, 0.0f, 0.0f, f20}, {0.0f, 1.0f, 0.0f, f21}, {0.0f, -1.0f, 0.0f, f23}};
            std::memcpy(p, rows, sizeof p);
            n += 183;
        }
        std::uint8_t *const out = o + 0x340u;
        for (unsigned j = 0; j < 4; ++j) {
            unit4(p[j]);
            for (unsigned k = 0; k < 4; ++k) stf(out + k * 16u + j * 4u, p[j][k]);
        }
        planes_seen();
    }
    // 0x3391F0: the near plane at +0x3C0, then 0x339298
    void near_plane(bool perspective) {
        const std::uint8_t *const b = o + 0x040u;
        const float b2z = ldf(b + 0x28u), b3z = ldf(b + 0x38u);
        const float d = perspective ? quotient(c, neg(b3z), settled(ldf(b + 0x2Cu) + b2z)) : quotient(c, neg(settled(b3z + ldf(b + 0x3Cu))), b2z);
        std::uint8_t *const out = o + 0x3C0u;
        store<std::uint32_t>(out, 0u);
        store<std::uint32_t>(out + 4, 0u);
        stf(out + 8, -1.0f);
        stf(out + 12, d);
        n += perspective ? 38 : 36;
        near_seen();
    }
    // 0x339350: the far plane at +0x3E0
    void far_plane(bool perspective) {
        const std::uint8_t *const b = o + 0x040u;
        const float b2z = ldf(b + 0x28u), b3z = ldf(b + 0x38u);
        const float d = perspective ? quotient(c, neg(b3z), settled(b2z - ldf(b + 0x2Cu))) : quotient(c, settled(ldf(b + 0x3Cu) - b3z), b2z);
        std::uint8_t *const out = o + 0x3E0u;
        store<std::uint32_t>(out, 0u);
        store<std::uint32_t>(out + 4, 0u);
        stf(out + 8, -1.0f);
        stf(out + 12, neg(d));
        n += perspective ? 34 : 31;
    }
    // 0x338D18: +0x2C0 = B inverted by 0x32E3F0 (an LU decomposition with partial pivoting, 0x32E1D0, then each
    // column of the identity solved for); a B it finds singular is kept as it is
    void projection_inverse() {
        float m[4][4], inv[4][4];
        std::memcpy(m, at(0x040u).m, sizeof m);
        n += 12 + 12 + 4;
        if (!decompose(m)) {
            keep(0x2C0u, at(0x040u));
            n += 5 + 10;
            return;
        }
        n += 2 + 16 * 7 + 5;
        for (unsigned j = 0; j < 4; ++j) {
            n += 6;
            for (unsigned i = 0; i < 4; ++i) {
                float f2 = idx[i] == j ? 1.0f : 0.0f;
                n += idx[i] == j ? 7 : 8;
                if (i) {
                    for (unsigned k = 0; k < i; ++k) f2 = settled(f2 - settled(m[idx[i]][k] * inv[k][j]));
                    n += 4 + 8 * i + 1;
                }
                inv[i][j] = f2;
                n += 5;
            }
            n += 6;
            for (int i = 3; i >= 0; --i) {
                float f2 = inv[i][j];
                n += 5;
                if (i == 3) n += 2;
                else {
                    for (unsigned k = static_cast<unsigned>(i) + 1u; k < 4; ++k) f2 = settled(f2 - settled(m[idx[i]][k] * inv[k][j]));
                    n += 9 + 9 * (3 - i) + 2;
                }
                inv[i][j] = quotient(c, f2, m[idx[i]][i]);
                n += 11;
            }
            n += 4;
        }
        Mat r;
        std::memcpy(r.m, inv, sizeof inv);
        keep(0x2C0u, r);
        n += 4 + 5 + 10;
    }
    unsigned idx[4];
    // 0x32E1D0: m decomposed in place (its rows by idx); false: a row of zeros or a pivot of zero
    bool decompose(float (&m)[4][4]) {
        float vv[4];
        n += 6;
        for (unsigned i = 0; i < 4; ++i) {
            idx[i] = i;
            float big = 0.0f;
            n += 8;
            for (unsigned k = 0; k < 4; ++k) {
                float f = m[i][k];
                if (lt(f, 0.0f)) f = neg(f), ++n;
                if (lt(big, f)) big = f;
                n += 10;
            }
            n += 4;
            if (eq(big, 0.0f)) {
                n += 2;
                return false;
            }
            vv[i] = quotient(c, 1.0f, big);
            n += 8;
        }
        float d = 1.0f;
        n += 5;
        for (unsigned j = 0; j < 4; ++j) {
            float big = -1.0f;
            unsigned imax = j;
            n += 8;
            for (unsigned i = j; i < 4; ++i) {
                float f = m[idx[i]][j];
                if (lt(f, 0.0f)) f = neg(f), ++n;
                f = settled(f * vv[idx[i]]);
                n += 17;
                if (lt(big, f)) big = f, imax = i, n += 3;
            }
            n += 4;
            if (imax != j) {
                d = neg(d);
                const unsigned t = idx[imax];
                idx[imax] = idx[j];
                idx[j] = t;
                n += 6;
            }
            const unsigned piv = idx[j];
            const float p = m[piv][j];
            d = settled(d * p);
            n += 8;
            if (eq(p, 0.0f)) {
                n += 1 + 2;
                return !eq(d, 0.0f);
            }
            n += 3 + 3;
            for (unsigned i = j + 1; i < 4; ++i) {
                const unsigned r = idx[i];
                const float factor = quotient(c, m[r][j], p);
                m[r][j] = factor;
                for (unsigned k = j + 1; k < 4; ++k) m[r][k] = settled(m[r][k] - settled(factor * m[piv][k]));
                n += 14 + 8 + 11 * (3 - j) + 1 + 3;
            }
            n += 4;
        }
        n += 1 + 2;
        return !eq(d, 0.0f);
    }
    // A matrix given: kept at off
    void given(std::uint32_t off, const std::uint8_t *from) {
        for (unsigned i = 0; i < 64; i += 4) store<std::uint32_t>(o + off + i, load<std::uint32_t>(from + i));
    }
};

// The renderer's state's functions that the camera's virtual call can reach (0x3221C8 for slot 0x20, the other three
// for 0x28, 0x30, 0x38): the blocks made of the camera's matrices marked stale. 0: some other function (the call is
// not taken).
[[gnu::always_inline]] inline std::uint8_t *stale_marks(std::uint8_t *o, std::uint32_t slot, std::uint32_t &kind) {
    const std::uint32_t owner = load<std::uint32_t>(o + 0x3F8u);
    const std::uint8_t *const object = span(owner, 4);
    if (!object) return nullptr;
    const std::uint8_t *const entry = span(load<std::uint32_t>(object) + slot, 8);
    if (!entry) return nullptr;
    const std::uint32_t self = owner + static_cast<std::uint32_t>(static_cast<std::int32_t>(load<std::int16_t>(entry)));
    const std::uint32_t fn = load<std::uint32_t>(entry + 4);
    if (fn == 0x003221C8u) kind = 0;
    else if (fn == 0x003221F8u || fn == 0x00322228u || fn == 0x00322258u) kind = 1;
    else return nullptr;
    return span(self, 0x50);
}

inline std::int32_t mark_stale(Cpu &c, std::uint8_t *p, std::uint32_t kind) {
    static constexpr std::uint8_t kWords[2][5] = {{0x38, 0x04, 0x0C, 0x1C, 0x28}, {0x40, 0x04, 0x28, 0x30, 0x38}};
    for (const std::uint8_t at : kWords[kind]) store<std::uint32_t>(p + at, 1u);
    store<std::uint32_t>(p + 0x4Cu, load<std::uint32_t>(p + 0x4Cu) | 3u);
    c.r[2].d[0] = 0u;
    return 12;
}

// (the push and pop of the vector unit's programs, once: what they leave)
[[gnu::always_inline]] inline void pushed(Cpu &c) {
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[8 + i] = c.vu0.vf[12 + i];
}

}

// 003393E0  void set_view(Camera *cam, const Matrix *m)   a0, a1: A = m, and what depends on it
std::int32_t t5_camera_view(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0], 0x400);
    const std::uint8_t *const m = span(c.r[5].w[0] & ~15u, 64);
    std::uint32_t kind = 0;
    std::uint8_t *const marks = o && m ? stale_marks(o, 0x20u, kind) : nullptr;
    if (!marks || (c.r[4].w[0] & 15u)) return -1;
    Camera k{c, o};
    k.given(0x000u, m);
    k.all();
    k.ab();
    k.view_inverse();
    k.planes_seen();
    k.near_seen();
    pushed(c);
    return k.n + 33 + mark_stale(c, marks, kind);
}

// 00339468  void set_projection(Camera *cam, const Matrix *m)   a0, a1: B = m, and what depends on it
std::int32_t t5_camera_projection(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0], 0x400);
    const std::uint8_t *const m = span(c.r[5].w[0] & ~15u, 64);
    std::uint32_t kind = 0;
    std::uint8_t *const marks = o && m ? stale_marks(o, 0x28u, kind) : nullptr;
    if (!marks || (c.r[4].w[0] & 15u)) return -1;
    const bool perspective = eq(ldf(m + 0x3Cu), 0.0f);
    Camera k{c, o};
    store<std::uint32_t>(o + 0x3F0u, eq(ldf(m + 0x2Cu), 0.0f) ? 0u : 1u);
    k.given(0x040u, m);
    k.all();
    k.bcd();
    k.depth();
    k.ab();
    k.projection_inverse();
    k.planes(perspective);
    k.near_plane(perspective);
    k.far_plane(perspective);
    pushed(c);
    return k.n + 46 + mark_stale(c, marks, kind);
}

// 00339530  void set_screen(Camera *cam, const Matrix *m)   a0, a1: C = m, and what depends on it
std::int32_t t5_camera_screen(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0], 0x400);
    const std::uint8_t *const m = span(c.r[5].w[0] & ~15u, 64);
    std::uint32_t kind = 0;
    std::uint8_t *const marks = o && m ? stale_marks(o, 0x30u, kind) : nullptr;
    if (!marks || (c.r[4].w[0] & 15u)) return -1;
    Camera k{c, o};
    k.given(0x080u, m);
    k.all();
    k.bcd();
    k.depth();
    k.cd();
    k.screen_inverse();
    pushed(c);
    return k.n + 34 + mark_stale(c, marks, kind);
}

// 003395B8  void set_range(Camera *cam, float x, float y, float near, float far)   a0, f12..f15: D = the identity
// with z by far - near and the place (x, y, near); f15 is left as far - near
std::int32_t t5_camera_range(Cpu &c) {
    std::uint8_t *const o = span(c.r[4].w[0], 0x400);
    std::uint32_t kind = 0;
    std::uint8_t *const marks = o ? stale_marks(o, 0x38u, kind) : nullptr;
    if (!marks || (c.r[4].w[0] & 15u)) return -1;
    const float depth = settled(c.f[15].v - c.f[14].v);
    c.f[15].v = depth;
    const float d[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, depth, 0.0f, c.f[12].v, c.f[13].v, c.f[14].v, 1.0f};
    for (unsigned i = 0; i < 16; ++i) stf(o + 0x0C0u + i * 4u, d[i]);
    Camera k{c, o};
    k.all();
    k.bcd();
    k.depth();
    k.cd();
    pushed(c);
    return k.n + 51 + mark_stale(c, marks, kind);
}

// 001F50A8  void clear_marks(void)   reads gp. Three bytes of every fighter-sized object (0x8D0 bytes; +0x1F4..+0x1F6)
// cleared: the two at *0x3A88D0, then the byte +0x1F6 set again in those whose +0x148 is not zero and in their
// partner (+0x60); then, unless *0x3A8880 is 3, the gp[-0x5170] objects from *0x3A88D8; then the gp[-0x5168] from
// 0x3A88D8[gp[-0x5170]]. v0 as the game's function leaves it.
std::int32_t t5_camera_clear_marks(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    const auto clear = [](std::uint32_t p) {
        st8(p + 0x1F4u, 0);
        st8(p + 0x1F6u, 0);
        st8(p + 0x1F5u, 0);
    };
    std::int32_t n = 6 + 2 * 7 + 3;
    std::uint32_t p = rd32(0x003A88D0u);
    clear(p);
    clear(p + 0x8D0u);
    p = rd32(0x003A88D0u);
    for (unsigned i = 0; i < 2; ++i, p += 0x8D0u) {
        n += 6;
        if (rd16(p + 0x148u) == 0) continue;
        const std::uint32_t partner = rd32(p + 0x60u);
        st8(p + 0x1F6u, 1);
        st8(partner + 0x1F6u, 1);
        n += 3;
    }
    n += 5;
    if (rd32(0x003A8880u) != 3u) {
        const std::int32_t count = static_cast<std::int32_t>(rd32(gp - 0x5170u));
        p = rd32(0x003A88D8u);
        n += 16;
        for (std::int32_t i = 0; i < count; ++i, p += 0x8D0u) clear(p), n += 7;
    }
    const std::int32_t count = static_cast<std::int32_t>(rd32(gp - 0x5168u));
    const std::uint32_t first = rd32(0x003A88D8u + rd32(gp - 0x5170u) * 4u);
    std::uint32_t v0 = first;
    n += 18;
    if (count > 0) {
        p = first;
        n += 1;
        for (std::int32_t i = 0; i < count; ++i, p += 0x8D0u) clear(p), n += 7;
        v0 = 0u;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(v0);
    return n + 4;
}

namespace {

// (the game's memory at a as the console sees it: main memory and the scratchpad in place, and main memory through its
// mirrors, uncached 0x20000000 / 0x30000000 and the kernel's 0x80000000 / 0xA0000000, as memory.cpp's physical()
// takes them; nothing else)
inline std::uint8_t *mirrored(std::uint32_t a, std::uint32_t bytes) {
    if (std::uint8_t *const p = span(a, bytes)) return p;
    std::uint32_t phys = a;
    if (a >= 0x80000000u && a < 0xC0000000u) phys = a & 0x1FFFFFFFu;
    else if ((a >> 28) == 2u || (a >> 28) == 3u) phys = a & 0x0FFFFFFFu;
    if (phys >= 0x10000000u) return nullptr;
    phys &= kRamSize - 1u;
    return phys <= kRamSize - bytes ? PS2_RAM + phys : nullptr;
}

// 0x335780 between values: the packet of nine GS registers (A+D) at p, its values the nine doublewords at data, its registers' numbers the nine bytes at numbers
inline void gs_registers(std::uint8_t *p, const std::uint8_t *data, const std::uint8_t *numbers) {
    store<std::uint64_t>(p, 0x1000000000008009ull);
    store<std::uint64_t>(p + 8, 0xEull);
    for (unsigned i = 0; i < 9; ++i) {
        std::uint8_t *const q = p + 16u + i * 16u;
        store<std::uint32_t>(q + 8, numbers[i]);
        store<std::uint64_t>(q, load<std::uint64_t>(data + i * 8u));
    }
}

}

// 00335660  void gs_setup(void)   reads gp. The two packets of the GS's drawing registers (the context's nine, for the
// two sets the game keeps at 0x440950 and 0x440998, their numbers at 0x4409E0) into the buffers at gp[-0x3920] and
// gp[-0x391C] (uncached addresses: the translation's stores to them each take the long way). v0: the second's end.
std::int32_t t5_camera_gs_setup(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    const std::uint8_t *const at = span(gp - 0x3920u, 8);
    const std::uint8_t *const data = span(0x00440950u, 0x90), *const numbers = span(0x004409E0u, 18);
    if (!at || !data || !numbers) return -1;
    const std::uint32_t first = load<std::uint32_t>(at), second = load<std::uint32_t>(at + 4);
    std::uint8_t *const p = mirrored(first, 0xA0), *const q = mirrored(second, 0xA0);
    if (!p || !q) return -1;
    gs_registers(p, data, numbers);
    gs_registers(q, data + 0x48u, numbers + 9u);
    c.r[2].sd[0] = static_cast<std::int32_t>(second + 0xA0u);
    return 224;
}

// 002DF450  void sort_list(Owner *o, Node *head)   a0, a1; reads sp. The ring of nodes after head (next at +0, the one
// before at +4) put in order of the whole part of their float at +0x44, the largest first, compared as unsigned words
// as the game's 0x24D760 does (an insertion sort of (node, key) pairs kept at o+0x12C, which it calls with order 0;
// here it is folded in); a ring of fewer than two nodes is left. v0 as the game's function leaves it.
std::int32_t t5_camera_sort_list(Cpu &c) {
    const std::uint32_t o = c.r[4].w[0], head = c.r[5].w[0];
    const std::uint32_t pairs = o + 0x12Cu;
    std::int32_t n = 10;
    std::uint32_t count = 0;
    for (std::uint32_t p = rd32(head); p != head; p = rd32(p), ++count) {
        if (!count) n += 2;
        wr32(pairs + 4u + count * 8u, fp::cvt_w_s(rd32(p + 0x44u)));
        wr32(pairs + count * 8u, p);
        n += 11;
    }
    n += 3;
    if (count < 2) {
        c.r[2].d[0] = 1u;
        return n + 5;
    }
    n += 4 + 8;
    for (std::uint32_t k = 0; k + 1 < count; ++k) {
        n += 4;
        std::uint32_t at = pairs + k * 8u;
        for (;;) {
            const std::uint32_t mine = rd32(at + 4u), next = rd32(at + 12u);
            n += 7;
            if (!(mine < next)) {
                n += 3;
                break;
            }
            const std::uint32_t node = rd32(at);
            wr32(at + 4u, next);
            wr32(at, rd32(at + 8u));
            wr32(at + 12u, mine);
            wr32(at + 8u, node);
            n += 11;
            if (at == pairs) {
                n += 1 + 3;
                break;
            }
            at -= 8u;
        }
    }
    n += 3;
    // the ring linked again in that order: forwards, then backwards
    std::uint32_t p = head;
    n += 3 + 1;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t node = rd32(pairs + k * 8u);
        wr32(p, node);
        p = node;
        n += 9;
    }
    wr32(p, head);
    p = head;
    n += 4 + 1;
    std::uint32_t last = 0;
    for (std::uint32_t k = count; k-- > 0;) {
        last = rd32(pairs + k * 8u);
        wr32(p + 4u, last);
        p = last;
        n += 8;
    }
    wr32(p + 4u, head);
    c.r[2].sd[0] = static_cast<std::int32_t>(last);
    return n + 2 + 5;
}

// 00330AA0  Glyph *glyph(Font **font, u16 code)   a0, a1; reads sp. The font's entry for a character (0x330970): its
// entries (32 bytes from +0x450, +0x16 the code's high byte, +0x17 its low one, +0x18/+0x19 how far the entries of
// the same high byte reach before and after) are found by a guess from the table at +0x50 (the first entry of each
// high byte) and two binary searches; 0 for a character the font does not have. v0: the entry.
std::int32_t t5_camera_glyph(Cpu &c) {
    const std::uint32_t code = c.r[5].w[0] & 0xFFFFu;
    const std::uint32_t font = rd32(c.r[4].w[0]);
    const std::uint32_t high = code >> 8, low = code & 0xFFu, table = font + 0x450u;
    const auto entry = [&](std::int32_t i) { return table + (static_cast<std::uint32_t>(i) << 5); };
    std::int32_t n = 6 + 10;
    std::int32_t a2 = static_cast<std::int32_t>(rd32(font + 0x50u + high * 4u));
    std::int32_t t0 = static_cast<std::int32_t>(static_cast<std::uint32_t>(a2) + low);
    const auto done = [&](std::uint32_t v0, std::int32_t spent) {
        c.r[2].sd[0] = static_cast<std::int32_t>(v0);
        return n + spent;
    };
    if (t0 < 0) return done(0u, 1 + 2);
    const std::int32_t count = static_cast<std::int32_t>(rd32(font + 8u));
    if (!(t0 < count)) t0 = static_cast<std::int32_t>(static_cast<std::uint32_t>(count) - 1u);
    n += 9;
    if (rd8(entry(t0) + 0x16u) != high) {
        std::int32_t hi = t0;
        if (a2 < 0) a2 = 0;
        n += 5;
        if (a2 < hi) {
            n += 2;
            do {
                const std::int32_t mid = static_cast<std::int32_t>(static_cast<std::uint32_t>(a2) + static_cast<std::uint32_t>(hi)) / 2;
                n += 9;
                if (rd8(entry(mid) + 0x16u) < high) a2 = mid + 1, n += 1;
                else hi = mid;
                n += 3;
            } while (a2 < hi);
            n += 1;
        }
        t0 = a2;
        n += 5;
        if (rd8(entry(t0) + 0x16u) != high) return done(0u, 2);
    }
    n += 4;
    std::uint32_t at = entry(t0);
    if (rd8(at + 0x17u) != low) {
        std::int32_t hi = static_cast<std::int32_t>(static_cast<std::uint32_t>(t0) + rd8(at + 0x19u));
        std::int32_t lo = static_cast<std::int32_t>(static_cast<std::uint32_t>(t0) - rd8(at + 0x18u));
        n += 4;
        for (;;) {
            n += 3;
            if (!(lo < hi)) break;
            const std::int32_t mid = static_cast<std::int32_t>(static_cast<std::uint32_t>(lo) + static_cast<std::uint32_t>(hi)) / 2;
            n += 10;
            if (rd8(entry(mid) + 0x17u) < low) lo = mid + 1, n += 2;
            else hi = mid;
        }
        at = entry(lo);
        n += 1;
    }
    n += 3;
    return rd8(at + 0x17u) == low ? done(at, 2) : done(0u, 1 + 2);
}

}
