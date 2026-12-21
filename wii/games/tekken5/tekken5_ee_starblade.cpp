// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): StarBlade (the loading game, TK5DATA3 entry 6, at 0x488000), what it calls of the boot
// program and its own renderer's hottest functions, written for the host. The list is tekken5_ee_starblade.txt; it
// replaces only StarBlade's calls.
//
// StarBlade's renderer draws flat polygons. Per model (0x4FD678): its points are turned, moved and projected
// (0x4FC868) into two tables, then each four-cornered face is two triangles (0x4FD280), a triangle with a corner too
// near is cut at the near plane (0x4FCBA0, left to the translation), and a triangle is put into the polygon list
// (0x4FCCA8): turned away it is dropped, on the screen it is put in, across the screen's edge it is divided into four
// and each of those looked at again, four times at most. Floats are the translation's with PS2_FAST_FP (ps2/fpu.hpp,
// ps2/vu.hpp): a product, a sum, a multiply-add as one sum of the product, settled as the translation settles them,
// in the game's order.

#include "tekken5_ee.hpp"

#include "ps2/mmi.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

// The boot program's way to put one GS register into a packet as an A+D quadword (0x10B668), which StarBlade calls
// for every register of every primitive it draws, ten thousand times a frame: a0 the packet's place (a word holding
// where the next quadword goes), a1 the register, a2 the value. The value's doubleword and the register's (its low
// word) at the place, the place 16 on; v0 is that, a1 the register as written. The packet is in the scratchpad,
// which the translation reaches by a call for every store.
std::int32_t sb_packet_ad(Cpu &c) {
    const std::uint32_t at = c.r[4].w[0];
    const std::uint64_t reg = c.r[5].d[0] & 0xFFFFFFFFull;
    c.r[5].d[0] = reg;
    // (the packet and its place in main memory or the scratchpad, as they are: written in place; else by the stores)
    std::uint8_t *const place = (at & 3u) == 0 ? fast<std::uint8_t>(at) : nullptr;
    const std::uint32_t p = place ? load<std::uint32_t>(place) : ld32(at);
    std::uint8_t *const packet = (p & 7u) == 0 && (p & 0x3FFFu) <= 0x3FF0u ? fast<std::uint8_t>(p) : nullptr;
    if (packet && place) {
        store(packet, c.r[6].d[0]);
        store(packet + 8, reg);
        store(place, p + 16u);
    } else {
        st64(p, c.r[6].d[0]);
        st64(p + 8u, reg);
        st32(at, p + 16u);
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(p + 16u);
    return 9;
}

namespace {

// The renderer's places in StarBlade's memory.
constexpr std::uint32_t kSbView = 0x0084C748u;    // a point before the projection: x, y, z as integers (16 bytes each)
constexpr std::uint32_t kSbScreen = 0x0086C748u;  // a point on the screen: x, y, its depth word, 1 when it is too near
constexpr std::uint32_t kSbCount = 0x0056CECCu;   // the polygons in the list (it holds 6000)
constexpr std::uint32_t kSbAspect = 0x0056CED0u;  // the projection's scale across (an integer)
constexpr std::uint32_t kSbPlace = 0x0056CED8u;   // where the list's next polygon goes (64 bytes each)
constexpr std::uint32_t kSbCamera = 0x0056CF20u;  // the camera's matrices: this one, and ...
constexpr std::uint32_t kSbWorld = 0x0056CF60u;   // ... this one (16 floats each)
constexpr std::uint32_t kSbModel = 0x008EA348u;   // the model being drawn and ...
constexpr std::uint32_t kSbFace = 0x008EA350u;    // ... the number of its face: some faces' depth is made nearer
constexpr std::uint32_t kSbTurnCases = 0x0072BD20u;  // 0x4FC368's table of its six orders of turns

// [a, a + n) and [b, b + m) share a byte (addresses in 64 bits: nothing wraps).
[[gnu::always_inline]] inline bool overlap(std::uint64_t a, std::uint64_t n, std::uint64_t b, std::uint64_t m) {
    return a < b + m && b < a + n;
}

// ---------------------------------------------------------------------------------------------------------------------
// The polygon list (0x4FCCA8, 0x4FD280)

// A corner as the list holds it (16 bytes): x and y on the screen, the depth word (its low 15 bits the depth), a
// word the renderer keeps. The console's words as numbers.
struct SbCorner {
    std::uint32_t w[4];
};

[[gnu::always_inline]] inline void corner_at(SbCorner &v, const std::uint8_t *p) {
    for (unsigned k = 0; k < 4; ++k) v.w[k] = load<std::uint32_t>(p + k * 4u);
}

// What every polygon put in the list during one call shares.
struct SbList {
    std::uint8_t *ram;
    std::uint32_t place;   // where the next polygon goes
    std::int32_t count;    // the polygons in the list
    std::uint32_t nearer;  // what the model's numbers take off the depth words of the corners' copies
    std::uint32_t word;    // a3: the polygon's word at +0x30
    std::uint32_t half;    // t0: its halfword at +0x3A
    std::int32_t put;      // the instructions of putting it in, to the test of the count
};

// One corner on the screen (0 to 4095 across and down) or off it (1); the instructions of the test in n. `across`:
// the test's instructions when x is off (the first corner's are one more).
[[gnu::always_inline]] inline unsigned off_screen(const SbCorner &v, std::int32_t across, std::int32_t &n) {
    if (v.w[0] >= 0x1000u) {
        n += across;
        return 1;
    }
    const std::int32_t y = static_cast<std::int32_t>(v.w[1]);
    if (y < 0) {
        n += 7;
        return 1;
    }
    if (y < 0x1000) {
        n += 7;
        return 0;
    }
    n += 9;
    return 1;
}

// A corner far off: x or y below minus a million or above 1004096.
[[gnu::always_inline]] inline bool far_off(const SbCorner &v, std::int32_t &n) {
    if (v.w[0] + 1000000u > 2004096u) {
        n += 8;
        return true;
    }
    const std::int32_t y = static_cast<std::int32_t>(v.w[1]);
    if (y < -1000000) {
        n += 14;
        return true;
    }
    if (y > 1004096) {
        n += 20;
        return true;
    }
    n += 18;
    return false;
}

// 0x4FCCA8 up to its choice (0x4FCE88): 4 when the triangle faces away (n is then the whole function's count), else
// how many corners are off the screen, 3 also when one is far off; the instructions to there in n.
[[gnu::always_inline]] inline unsigned triangle_sort(const SbCorner &a, const SbCorner &b, const SbCorner &v, std::int32_t &n) {
    const std::uint32_t x0 = a.w[0], y0 = a.w[1];
    const std::int32_t turn = static_cast<std::int32_t>((b.w[0] - x0) * (v.w[1] - y0) - (b.w[1] - y0) * (v.w[0] - x0));
    if (turn > 0) {
        n = 44;
        return 4;
    }
    std::int32_t k = 33;
    unsigned off = off_screen(a, 4, k);
    off += off_screen(b, 3, k);
    off += off_screen(v, 3, k);
    bool distant = far_off(a, k);
    distant |= far_off(b, k);
    distant |= far_off(v, k);
    n = k + 2;
    return distant ? 3u : off;
}

[[gnu::always_inline]] inline void put_corner(std::uint8_t *q, const SbCorner &v, std::uint32_t nearer) {
    store_at(q, 0u, v.w[0]);
    store_at(q, 4u, v.w[1]);
    store_at(q, 8u, v.w[2] - nearer);
    store_at(q, 12u, v.w[3]);
}

// 0x4FCFE0: the triangle into the list: its corners, the word and the halfword, the mean of the three depths; the
// list one longer while it has room (the last polygon is written again when it has none). Its instructions.
inline std::int32_t triangle_put(SbList &l, const SbCorner &a, const SbCorner &b, const SbCorner &v) {
    std::uint8_t *const q = l.ram + l.place;
    put_corner(q, a, l.nearer);
    put_corner(q + 16, b, l.nearer);
    put_corner(q + 32, v, l.nearer);
    store_at(q, 0x30u, l.word);
    store_at(q, 0x34u, ((a.w[2] & 0x7FFFu) + (b.w[2] & 0x7FFFu) + (v.w[2] & 0x7FFFu)) / 3u);
    store_at(q, 0x3Au, static_cast<std::uint16_t>(l.half));
    if (l.count < 5999) {
        ++l.count;
        l.place += 0x40u;
        return l.put + 35;
    }
    return l.put + 29;
}

[[gnu::always_inline]] inline std::uint32_t halfway(std::uint32_t p, std::uint32_t q) {
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(p + q) >> 1);
}

std::int32_t triangle(SbList &l, const SbCorner &a, const SbCorner &b, const SbCorner &v, std::int64_t depth);

// 0x4FCCA8 from its choice on (`off`, n the instructions to there).
inline std::int32_t triangle_rest(SbList &l, const SbCorner &a, const SbCorner &b, const SbCorner &v, std::int64_t depth,
                                  unsigned off, std::int32_t n) {
    if (off == 3) return n + 11;
    if (off == 0) return n + 3 + triangle_put(l, a, b, v);
    if (depth <= 0) return n + 15;
    // The halves of the sides, each with the other words of the corner it is a copy of (the game's stack), and the four
    // triangles of them one level less deep.
    SbCorner ab = a, bc = b, ca = v;
    ab.w[0] = halfway(a.w[0], b.w[0]);
    ab.w[1] = halfway(a.w[1], b.w[1]);
    bc.w[0] = halfway(b.w[0], v.w[0]);
    bc.w[1] = halfway(b.w[1], v.w[1]);
    ca.w[0] = halfway(v.w[0], a.w[0]);
    ca.w[1] = halfway(v.w[1], a.w[1]);
    const std::int64_t below = static_cast<std::int32_t>(static_cast<std::uint32_t>(depth) - 1u);
    n += 3 + 2 + 88;
    n += triangle(l, a, ab, ca, below);
    n += triangle(l, ab, b, bc, below);
    n += triangle(l, ca, ab, bc, below);
    n += triangle(l, ca, bc, v, below);
    return n;
}

std::int32_t triangle(SbList &l, const SbCorner &a, const SbCorner &b, const SbCorner &v, std::int64_t depth) {
    std::int32_t n;
    const unsigned off = triangle_sort(a, b, v, n);
    if (off == 4) return n;
    return triangle_rest(l, a, b, v, depth, off, n);
}

// 0x4FCCA8 with its corners at pa, pb, pv, the polygon's word and halfword (a3, t0), the depth of division (t1); sp
// the stack's top at the call. -1: not taken (nothing written): a corner outside the memory, or a list that is not
// where nothing the function reads lies (its numbers, the corners, the game's stack).
inline std::int32_t triangle_at(std::uint32_t pa, std::uint32_t pb, std::uint32_t pv, std::uint32_t word, std::uint32_t half,
                                std::int64_t depth, std::uint32_t sp) {
    const std::uint8_t *const qa = span(pa, 16), *const qb = span(pb, 16), *const qv = span(pv, 16);
    if (!qa || !qb || !qv) [[unlikely]] return -1;
    SbCorner a, b, v;
    corner_at(a, qa);
    corner_at(b, qb);
    corner_at(v, qv);
    std::int32_t n;
    const unsigned off = triangle_sort(a, b, v, n);
    if (off == 4) return n;
    if (off == 3) return n + 11;
    if (off != 0 && depth <= 0) return n + 15;

    // Something may be put in the list: where it goes, from the list's place to its last (the count stops at 5999)
    SbList l;
    l.ram = PS2_RAM;
    l.place = load<std::uint32_t>(l.ram + kSbPlace);
    l.count = static_cast<std::int32_t>(load<std::uint32_t>(l.ram + kSbCount));
    const std::uint64_t from = l.place;
    const std::uint64_t to = from + (l.count < 5999 ? static_cast<std::uint64_t>(5999 - static_cast<std::int64_t>(l.count)) : 0u) * 0x40u + 0x40u;
    const std::uint64_t stack = sp >= 0x1000u ? sp - 0x1000u : 0u;
    if (to > kRamSize || overlap(from, to - from, kSbCount, 16) || overlap(from, to - from, kSbModel, 12) || overlap(from, to - from, pa, 16) ||
        overlap(from, to - from, pb, 16) || overlap(from, to - from, pv, 16) || overlap(from, to - from, stack, sp - stack)) [[unlikely]]
        return -1;
    l.word = word;
    l.half = half;
    // The model's numbers (0x4FD068 on): the instructions they take and the depth they take off. They are the same for
    // every polygon of the call (nothing it writes is them).
    const std::uint32_t model = load<std::uint32_t>(l.ram + kSbModel), face = load<std::uint32_t>(l.ram + kSbFace);
    l.put = 37;
    l.nearer = 0;
    if (model == 0x35Bu || model == 0x11BAu) {
        l.put += (model == 0x35Bu ? 0 : 2) + 12;
        if (face - 0x3Fu < 10u) {
            l.put += 23;
            l.nearer = 0x40u;
        } else if (face - 0x61u < 9u) {
            l.put += 26;
            l.nearer = 0x40u;
        } else if (face == 0x75u) {
            l.put += 31;
            l.nearer = 0x40u;
        } else {
            l.put += 14;
        }
    } else {
        l.put += 2;
        std::int32_t k = 0;
        switch (model) {
        case 0x468u: k = 2; break;
        case 0x472u: k = 4; break;
        case 0xB5Du: k = 6; break;
        case 0xB67u: k = 8; break;
        case 0x11DEu: k = 10; break;
        case 0x11E8u: k = 12; break;
        default: break;
        }
        if (!k) {
            l.put += 12;
        } else {
            l.put += k;
            if (face - 3u < 3u) {
                l.put += 25;
                l.nearer = 0x10u;
            } else if (face == 15u) {
                l.put += 28;
                l.nearer = 0x10u;
            } else if (face == 16u) {
                l.put += 30;
                l.nearer = 0x10u;
            } else if (face == 17u) {
                l.put += 33;
                l.nearer = 0x10u;
            } else if (face < 3u) {
                l.put += 33;
                l.nearer = 8u;
            } else {
                l.put += 16;
            }
        }
    }
    const std::int32_t r = triangle_rest(l, a, b, v, depth, off, n);
    // (the count and the place as the last polygon left them: nothing reads them between)
    store<std::uint32_t>(l.ram + kSbCount, static_cast<std::uint32_t>(l.count));
    store<std::uint32_t>(l.ram + kSbPlace, l.place);
    return r;
}

// ---------------------------------------------------------------------------------------------------------------------
// A model's points (0x4FC868)

[[gnu::always_inline]] inline float mul(float a, float b) { return settled(a * b); }
[[gnu::always_inline]] inline float add(float a, float b) { return settled(a + b); }
[[gnu::always_inline]] inline float sub(float a, float b) { return settled(a - b); }
[[gnu::always_inline]] inline float madd(float acc, float a, float b) { return settled(acc + a * b); }
[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }

// 0x4FC368: the turn of an object from six numbers at r (halfwords, 0x8000 for one: its sines and cosines) in one of
// six orders, into the first three numbers of the first three rows of m. The game's products and sums one by one
// (the FPU's registers as names). Its instructions.
inline std::int32_t turn_into(float *m, const std::uint8_t *r, std::uint32_t order) {
    const auto at = [&](unsigned k) { return static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(r + 2u * k))) * 0x1p-15f; };
    if (order >= 6u) return 32;
    float f5 = at(0), f8 = at(1), f10 = at(2), f7 = at(3), f9 = at(4), f6 = at(5);
    float f0, f1, f2, f3, f4;
    switch (order) {
    case 0:
        f0 = mul(f7, f8), f1 = mul(f6, f7), f2 = mul(f9, f7), f3 = mul(f7, f5), f7 = mul(f9, f8);
        m[10] = f0, f8 = mul(f8, f6), m[0] = f1, f6 = mul(f6, f5), m[1] = f2, f9 = mul(f9, f5), m[6] = f3;
        f0 = mul(f7, f10), f1 = mul(f8, f10), f2 = mul(f6, f10), f3 = mul(f9, f10);
        f0 = sub(f0, f6), f1 = add(f9, f1), f2 = sub(f2, f7), f3 = add(f8, f3), f4 = neg(f10);
        m[9] = f0, m[8] = f1, m[4] = f2, m[5] = f3, m[2] = f4;
        return 63;
    case 1:
        f1 = neg(f10), m[1] = f9, f0 = mul(f7, f6), f2 = mul(f6, f8), f4 = neg(f6), f1 = mul(f1, f6), f6 = mul(f7, f8);
        m[0] = f0, f8 = mul(f8, f10), m[5] = f2, f10 = mul(f10, f5), f7 = mul(f7, f5), m[2] = f1;
        f0 = neg(f6), f2 = mul(f8, f9), f1 = neg(f10), f3 = mul(f7, f9), f0 = mul(f0, f9), f2 = add(f2, f7);
        f1 = mul(f1, f9), f4 = mul(f4, f5), f0 = add(f0, f10), f3 = add(f3, f8), m[6] = f2, f1 = add(f1, f6);
        m[9] = f4, m[4] = f0, m[8] = f3, m[10] = f1;
        return 66;
    case 2:
        f1 = neg(f9), m[6] = f5, f0 = mul(f8, f7), f2 = mul(f6, f8), f4 = neg(f8), f1 = mul(f1, f8), f8 = mul(f6, f7);
        m[10] = f0, f7 = mul(f7, f9), m[5] = f2, f9 = mul(f9, f10), f6 = mul(f6, f10), m[4] = f1;
        f0 = mul(f8, f5), f3 = mul(f7, f5), f1 = mul(f9, f5), f2 = mul(f6, f5), f0 = sub(f9, f0), f4 = mul(f4, f10);
        f1 = sub(f8, f1), f2 = add(f7, f2), f3 = add(f6, f3);
        m[9] = f0, m[2] = f4, m[0] = f1, m[1] = f2, m[8] = f3;
        return 64;
    case 3:
        f0 = mul(f5, f6), f1 = mul(f6, f7), f2 = mul(f8, f6), f3 = mul(f6, f10), f6 = mul(f8, f7);
        m[6] = f0, f7 = mul(f7, f5), m[0] = f1, f5 = mul(f5, f10), m[5] = f2, f8 = mul(f8, f10), m[8] = f3;
        f0 = mul(f6, f9), f1 = mul(f7, f9), f2 = mul(f5, f9), f3 = mul(f8, f9);
        f0 = add(f0, f5), f1 = sub(f1, f8), f2 = add(f2, f6), f3 = sub(f3, f7), f4 = neg(f9);
        m[1] = f0, m[2] = f1, m[10] = f2, m[9] = f3, m[4] = f4;
        return 63;
    case 4:
        f0 = mul(f7, f8), f1 = mul(f10, f8), f2 = mul(f8, f6), f3 = mul(f8, f9), f8 = mul(f7, f6);
        m[10] = f0, f6 = mul(f6, f10), m[8] = f1, f10 = mul(f10, f9), m[5] = f2, f7 = mul(f7, f9), m[1] = f3;
        f0 = mul(f8, f5), f1 = mul(f6, f5), f2 = mul(f10, f5), f3 = mul(f7, f5);
        f0 = add(f10, f0), f1 = sub(f1, f7), f2 = add(f8, f2), f3 = sub(f3, f6), f4 = neg(f5);
        m[6] = f0, m[4] = f1, m[0] = f2, m[2] = f3, m[9] = f4;
        return 63;
    default:
        f0 = neg(f7), m[8] = f10, f1 = neg(f5), f2 = mul(f8, f7), f3 = mul(f7, f6), f0 = mul(f0, f9), f1 = mul(f1, f7);
        f7 = mul(f5, f6), m[10] = f2, f5 = mul(f5, f9), m[0] = f3, f9 = mul(f9, f8), m[4] = f0, f8 = mul(f8, f6), m[9] = f1;
        f2 = mul(f7, f10), f1 = neg(f5), f3 = mul(f9, f10), f0 = neg(f8), f2 = add(f2, f9), f1 = mul(f1, f10);
        f3 = add(f3, f7), f0 = mul(f0, f10), m[1] = f2, f1 = add(f1, f8), m[6] = f3, f0 = add(f0, f5), m[5] = f1, m[2] = f0;
        return 67;
    }
}

// 0x4FC710 with the object's matrix as the second (its rows weigh the rows of the camera's matrix at a, game memory):
// m becomes the product.
inline void times_camera(float *m, const std::uint8_t *a) {
    alignas(16) float cam[16];
    for (unsigned k = 0; k < 16; ++k) cam[k] = ldf(a + k * 4u);
#if defined(__wii__)
    t5_mx_mul(m, cam, m);
#else
    alignas(16) float r[16];
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) {
            float s = mul(cam[k], m[i * 4u]);
            s = madd(s, cam[4 + k], m[i * 4u + 1u]);
            s = madd(s, cam[8 + k], m[i * 4u + 2u]);
            r[i * 4u + k] = madd(s, cam[12 + k], m[i * 4u + 3u]);
        }
    std::memcpy(m, r, sizeof r);
#endif
}

[[gnu::always_inline]] inline std::int32_t to_int(float f) { return static_cast<std::int32_t>(fp::cvt_w_s(bits_of(f))); }

}  // namespace

// 0x4FCCA8: a triangle (a0, a1, a2 its corners, 16 bytes each: x, y, the depth word, a word) into the polygon list
// with a3 (the word at +0x30) and t0 (the halfword at +0x3A), divided t1 times at most where it crosses the screen's
// edge. Nothing is returned; the registers it leaves are its temporaries'.
std::int32_t sb_polygon(Cpu &c) {
    return triangle_at(c.r[4].w[0], c.r[5].w[0], c.r[6].w[0], c.r[7].w[0], c.r[8].w[0], static_cast<std::int64_t>(c.r[9].d[0]), c.r[29].w[0]);
}

// 0x4FD280: a triangle of a model's face by the numbers of its corners (a0, a1, a2: halfwords, in the screen's
// table), a3 and t0 as 0x4FCCA8 takes them: none when two corners are one; the halfword at +0x38 of the list's next
// polygon cleared; the triangle into the list four times divided at most. A corner too near (the flag the projection
// left) is cut at the near plane (0x4FCBA0): that way is the translation's (not taken, nothing written).
std::int32_t sb_face(Cpu &c) {
    const std::int32_t ia = static_cast<std::int16_t>(c.r[4].w[0]), ib = static_cast<std::int16_t>(c.r[5].w[0]),
                       ic = static_cast<std::int16_t>(c.r[6].w[0]);
    if (ia == ib) return 32;
    if (ib == ic) return 33;
    if (ia == ic) return 35;
    // (in the table: an index of 16 bits keeps the corners in main memory)
    const std::uint32_t pa = kSbScreen + (static_cast<std::uint32_t>(ia) << 4), pb = kSbScreen + (static_cast<std::uint32_t>(ib) << 4),
                        pv = kSbScreen + (static_cast<std::uint32_t>(ic) << 4);
    std::uint8_t *const ram = PS2_RAM;
    if ((load<std::uint32_t>(ram + pa + 12u) | load<std::uint32_t>(ram + pb + 12u) | load<std::uint32_t>(ram + pv + 12u)) & 1u) return -1;
    // The game clears the halfword first; here it is cleared last, where nothing the triangle reads or writes is it.
    const std::uint32_t mark = load<std::uint32_t>(ram + kSbPlace) + 0x38u;
    if (overlap(mark, 2, pa, 16) || overlap(mark, 2, pb, 16) || overlap(mark, 2, pv, 16) || overlap(mark, 2, kSbCount, 16) ||
        overlap(mark, 2, kSbModel, 12)) [[unlikely]]
        return -1;
    const std::int32_t n = triangle_at(pa, pb, pv, c.r[7].w[0], c.r[8].w[0], 4, c.r[29].w[0] - 0x80u);
    if (n < 0) [[unlikely]] return -1;
    st16(mark, 0);
    return 64 + n;
}

// 0x4FC868: a model's points (a0: their count, a halfword; the depth's bias at +4; from +8 the points, three
// halfwords each 12 bytes apart) by an object (a1: how it is placed at +0, two bits for the depth words at +4, its
// place at +6, its turn at +0xC and the turn's order at +0x18): the object's matrix (its turn and place), times one
// of the camera's; every point through it into the view table (as integers) and projected into the screen table
// (x, y about 2048, the depth word), or marked too near. v0: 1 for a model of 8192 points or more (nothing done), else
// 0. Not taken: a turn's order whose table entry is not the game's, the model or the object outside the memory, or
// a model that lies in the tables.
std::int32_t sb_model_points(Cpu &c) {
    const std::uint32_t pm = c.r[4].w[0], po = c.r[5].w[0];
    const std::uint8_t *const model = span(pm, 8), *const object = span(po, 0x1A);
    if (!model || !object) [[unlikely]] return -1;
    const std::int32_t count = static_cast<std::int16_t>(load<std::uint16_t>(model));
    if (count >= 0x2000) {
        c.r[2].d[0] = 1;
        return 38;
    }
    std::uint8_t *const ram = PS2_RAM;
    const std::uint32_t order = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(load<std::uint16_t>(object + 0x18))));
    static constexpr std::uint32_t kCases[6] = {0x4FC3F8u, 0x4FC468u, 0x4FC4E0u, 0x4FC550u, 0x4FC5C0u, 0x4FC630u};
    if (order < 6u && load<std::uint32_t>(ram + kSbTurnCases + order * 4u) != kCases[order]) [[unlikely]] return -1;
    if (count > 0) {
        const std::uint32_t bytes = 8u + 12u * static_cast<std::uint32_t>(count);
        if (!span(pm, bytes) || overlap(pm, bytes, kSbView, 0x40000u)) [[unlikely]] return -1;
    }
    const std::uint32_t bias = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(load<std::uint16_t>(model + 4))));
    const std::uint32_t marks = (load<std::uint16_t>(object + 4) & 3u) << 16;
    const std::int32_t how = static_cast<std::int16_t>(load<std::uint16_t>(object));

    // The object's matrix: its place in the last row, its turn, the camera's matrix
    alignas(16) float m[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    m[12] = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(object + 6)));
    m[13] = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(object + 8)));
    m[14] = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(object + 10)));
    m[15] = lane(c.vu0.vf[0], 3);
    std::int32_t n = 26 + 22 + 5 + 1 + 12;
    if (how < 2) {
        if (how == 1) n += 3 + 4 + turn_into(m, object + 0xC, order) + 1 + 4 + 29 + 2;
        else n += 3 + 4 + 29 + 2;
        times_camera(m, ram + kSbWorld);
    } else {
        n += 4 + turn_into(m, object + 0xC, order) + 3;
        if (how == 3) {
            n += 4 + 29;
            times_camera(m, ram + kSbCamera);
        }
    }

    if (count > 0) {
        n += 16;
        const float aspect = static_cast<float>(static_cast<std::int32_t>(load<std::uint32_t>(ram + kSbAspect)));
        const std::uint8_t *p = model + 8;
        std::uint8_t *view = ram + kSbView, *screen = ram + kSbScreen;
        for (std::int32_t i = 0; i < count; ++i, p += 12, view += 16, screen += 16) {
            const float x = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(p)));
            const float y = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(p + 4)));
            const float z = static_cast<float>(static_cast<std::int16_t>(load<std::uint16_t>(p + 8)));
            // VMULAX, VMADDAY, VMADDAZ, VMADDW (w is 1: the last row as it is) of the first three lanes
            const float vx = add(madd(madd(mul(m[0], x), m[4], y), m[8], z), m[12]);
            const float vy = add(madd(madd(mul(m[1], x), m[5], y), m[9], z), m[13]);
            const float vz = add(madd(madd(mul(m[2], x), m[6], y), m[10], z), m[14]);
            const std::int32_t deep = to_int(vz);
            store_at(view, 0u, static_cast<std::uint32_t>(to_int(vx)));
            store_at(view, 4u, static_cast<std::uint32_t>(to_int(vy)));
            store_at(view, 8u, static_cast<std::uint32_t>(deep));
            std::int32_t d = static_cast<std::int32_t>(static_cast<std::uint32_t>(deep) + bias);
            if (d < 0) d = 0;
            std::uint32_t depth = (static_cast<std::uint32_t>(d) >> 2) & 0x7FFFu;
            if (depth >= 0x7000u) depth = 0x6FFFu;
            depth |= marks;
            if (deep < 51) {
                // too near: no place on the screen. (The game's quotient 1 / z is made all the same: of a zero, the
                // FPU's flag.)
                if (!(bits_of(vz) & 0x7F800000u)) c.fcr31 |= fp::ee::kFlagDivide;
                store_at(screen, 0u, 0u);
                store_at(screen, 4u, 0u);
                store_at(screen, 8u, 0u);
                store_at(screen, 12u, 1u);
                n += 76;
            } else {
                const float q = mul(1.0f / vz, 772.0f);
                float sy = mul(vy, 0x1p-10f), sx = mul(vx, 0x1p-10f);
                sy = mul(sy, q);
                sx = mul(sx, q);
                sy = mul(sy, 1024.0f);
                sx = mul(sx, aspect);
                store_at(screen, 0u, static_cast<std::uint32_t>(to_int(sx)) + 0x800u);
                store_at(screen, 4u, 0x800u - static_cast<std::uint32_t>(to_int(sy)));
                store_at(screen, 8u, depth);
                store_at(screen, 12u, 0u);
                n += 94;
            }
        }
    }
    c.r[2].d[0] = 0;
    return n;
}

namespace {

// 0x4FD8D0: a corner's Z for the GS from its depth word w and the polygon's halfword at +0x38 (h): h when it is not
// 0; else by the word's top half 0xF000 (0, 1, 2) or 0x8000 (3) less the depth, or 0. Its instructions into n.
[[gnu::always_inline]] inline std::uint64_t corner_z(std::uint32_t w, std::uint32_t h, std::int32_t &n) {
    if (h) {
        n += 7;
        return h;
    }
    const std::uint32_t kind = w >> 16, d = w & 0x7FFFu;
    if (kind <= 2u) {
        n += kind == 1u ? 12 : kind == 0u ? 17 : 22;
        return (0xF000u - d) & 0xFFFFu;
    }
    if (kind != 3u) {
        n += 25;
        return 0;
    }
    n += 28;
    return (0x8000u - d) & 0xFFFFu;
}

[[gnu::always_inline]] inline std::uint64_t sext(std::uint32_t v) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
}

}  // namespace

// 0x4FD948: one polygon of the list (a0, 64 bytes as sb_polygon puts them) into the GS packet: a GIF tag (the 16
// bytes at 0x72BD58, its count of loops made right after: 0x10B580, 0x10B598) and eight A+D quadwords (0x10B668):
// PRIM, FOG (the depth between the two numbers at 0x56CEC0 and 0x56CEC4, or 0xFF), FOGCOL (0x56CEC8), ALPHA_1, RGBAQ
// (the colour from a table by the polygon's light (0x4F99B0) or by its own number (0x4F9950), the alpha the polygon's
// or the table's), XYZ2 for the three corners (0x4FD8D0); the packet's place (the struct at the word at 0x56CEB4)
// moved on, the bytes made added up at 0x56CE9C (0x4FAA18, 0x4FAA28; v0 their new sum). Not taken (nothing written):
// the polygon, the place's struct or the packet outside the memory, a packet not 16-aligned, or one lying on anything
// the game reads after its first store (the polygon, the place's struct, the numbers from 0x56CE9C to 0x56CECF, the
// colour's bytes, the stack).
std::int32_t sb_polygon_packet(Cpu &c) {
    std::uint8_t *const ram = PS2_RAM;
    const std::uint32_t pr = c.r[4].w[0];
    const std::uint8_t *const rec = span(pr, 0x40);
    const std::uint32_t ps = load<std::uint32_t>(ram + 0x0056CEB4u);
    std::uint8_t *const st = span(ps, 16);
    if (!rec || !st) [[unlikely]] return -1;
    const std::uint32_t p0 = load<std::uint32_t>(st);
    std::int32_t n = 18 + 3 + 4;

    // The colour's place in the tables (s2) and the alpha (s3)
    std::uint32_t alpha, s2;
    if (load<std::uint16_t>(rec + 0x3C)) {
        alpha = 0x80u;
        s2 = 0x007F5580u + 2u * load<std::uint16_t>(rec + 0x3A);
        n += 2 + 3 + 4 + 1;
    } else {
        alpha = rec[0x32] ? rec[0x32] : 0x80u;
        std::uint32_t a = load<std::uint32_t>(rec + 0x30) & 0xFFFFu, light = (a >> 8) & 3u;
        if (!(a & 0x8000u)) {
            if (a >= 0x5555u) a = 0x5554u;
            light = (rd8(0x00811380u + a * 6u) & 0x7Fu) >> 1;
            n += 23;
        } else {
            n += 13;
        }
        s2 = 0x007F5380u + ((0x1Fu - light) << 9) + 2u * rec[0x3A];
        n += 5 + 6;
        if (load<std::uint16_t>(ram + 0x0072D738u) == 0) {
            n += 1;
        } else {
            n += 4;
            const std::uint32_t b0 = rd8(s2), b1 = rd8(s2 + 1u);
            if (b1 < 0xF1u) {
                n += 4;
            } else {
                n += 3;
                if (b0 == 0) {
                    n += 5 + 1;
                    if (rd8(s2 + 0x10000u) == 0) alpha = 0x70u;
                }
                n += 3;
                if (b1 == 0xFFu) {
                    n += 3;
                    if (b0 == 0xFFu) alpha = 0x40u;
                    else n += 2;
                }
            }
        }
    }

    // Where the packet goes (the game's first store is its tag): nothing read after it may lie there
    std::uint8_t *const q = (p0 & 15u) == 0 ? span(p0, 0x90) : nullptr;
    const std::uint32_t sp = c.r[29].w[0];
    const std::uint64_t stack = sp >= 0x1000u ? sp - 0x1000u : 0u;
    if (!q || overlap(p0, 0x90, pr, 0x40) || overlap(p0, 0x90, ps, 16) || overlap(p0, 0x90, 0x0056CE9Cu, 0x34) ||
        overlap(p0, 0x90, s2, 2) || overlap(p0, 0x90, s2 + 0x10000u, 1) || overlap(p0, 0x90, stack, sp - stack) ||
        overlap(ps, 16, pr, 0x40) || overlap(ps, 16, 0x0056CE9Cu, 0x34)) [[unlikely]]
        return -1;
    n += 2 + 6 + 4 + 9;  // the tag, PRIM

    // FOG: 0xFF less the depth's place between the two numbers in 255 parts
    const std::uint32_t lo = load<std::uint32_t>(ram + 0x0056CEC0u), hi = load<std::uint32_t>(ram + 0x0056CEC4u);
    const std::uint32_t depth = load<std::uint32_t>(rec + 0x34) & 0x7FFFu;
    std::uint32_t fog = 0xFFu;
    n += 8;
    if (lo == hi) {
        n += 1;
    } else {
        n += 3;
        if (static_cast<std::int32_t>(lo) < static_cast<std::int32_t>(depth)) {
            n += 3;
            if (static_cast<std::int32_t>(depth) < static_cast<std::int32_t>(hi)) {
                n += 8 + 1;
                const std::uint32_t part = depth - lo;
                mmi::div(c, 0, (part << 8) - part, hi - lo);
                fog = 0xFFu - c.lo.w[0];
            } else {
                fog = 0;
            }
        }
    }
    if (static_cast<std::int16_t>(load<std::uint16_t>(rec + 10)) == 1) {
        fog = 0xFFu;
        n += 5;
    } else if (load<std::uint16_t>(rec + 0x3C) == 0) {
        n += 7;
    } else {
        fog = 0xFFu;
        n += 9;
    }
    n += 4 + 9;
    const std::uint32_t colour = load<std::uint32_t>(ram + 0x0056CEC8u);
    const std::uint32_t c8 = static_cast<std::uint32_t>(static_cast<std::int32_t>(colour) >> 8) & 0xFFu;
    const std::uint32_t c16 = static_cast<std::uint32_t>(static_cast<std::int32_t>(colour) >> 16);
    const std::uint64_t fogcol = sext(c16) | (static_cast<std::uint64_t>(c8) << 8) | (static_cast<std::uint64_t>(c16 & 0xFFu) << 16);
    n += 13 + 9 + 6 + 9;
    const std::uint64_t rgbaq = rd8(s2 + 1u) | (static_cast<std::uint64_t>(rd8(s2)) << 8) | (static_cast<std::uint64_t>(rd8(s2 + 0x10000u)) << 16) |
                                (static_cast<std::uint64_t>(alpha) << 24);
    n += 14 + 9;
    const std::uint32_t h38 = load<std::uint16_t>(rec + 0x38);
    std::uint64_t xyz[3];
    for (unsigned k = 0; k < 3; ++k) {
        n += 3;
        const std::uint64_t z = corner_z(load<std::uint32_t>(rec + 16u * k + 8u), h38, n);
        xyz[k] = sext(load<std::uint32_t>(rec + 16u * k) << 4) | (sext(load<std::uint32_t>(rec + 16u * k + 4u) << 4) << 16) | (z << 32);
        n += 12 + 9;
    }

    // The packet: the tag with its loops (0x10B598: the quadwords after it by its registers), the eight quadwords
    std::uint8_t tag[16];
    std::memcpy(tag, ram + 0x0072BD58u, 16);
    std::uint64_t head;
    std::memcpy(&head, tag, 8);
    head = ps2::le(head);
    const std::uint32_t flg = static_cast<std::uint32_t>(head >> 58) & 3u;
    std::uint32_t loops = 16u;  // (0x90 bytes: 18 doublewords, less the tag's two)
    n += 2 + 14 + 8 + 2;
    if (flg != 1u) loops >>= 1;
    if (flg != 2u) {
        const std::uint32_t regs = static_cast<std::uint32_t>(head >> 60) ? static_cast<std::uint32_t>(head >> 60) : 16u;
        mmi::divu(c, 0, loops + regs - 1u, regs);
        loops = c.lo.w[0];
        n += 6 + 4;
    }
    std::memcpy(q, tag, 16);
    store_at(q, 0u, head + loops);
    const std::uint64_t ad[8][2] = {{0x64u, 0x00u},   {static_cast<std::uint64_t>(fog & 0xFFu) << 56, 0x0Au}, {fogcol, 0x3Du}, {0x8000000044ull, 0x42u},
                                    {rgbaq, 0x01u}, {xyz[0], 0x05u}, {xyz[1], 0x05u}, {xyz[2], 0x05u}};
    for (unsigned k = 0; k < 8; ++k) {
        store_at(q, 16u + 16u * k, ad[k][0]);
        store_at(q, 24u + 16u * k, ad[k][1]);
    }
    store_at(st, 0u, p0 + 0x90u);
    store_at(st, 12u, 0u);
    const std::uint32_t made = load<std::uint32_t>(ram + 0x0056CE9Cu) + 0x90u;
    store<std::uint32_t>(ram + 0x0056CE9Cu, made);
    c.r[2].sd[0] = static_cast<std::int32_t>(made);
    return n + 3 + 6 + 10;
}

}  // namespace ps2::native
