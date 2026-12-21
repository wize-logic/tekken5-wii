// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): what the host's functions of the game's fight module share (tekken5_ee.cpp and the files
// beside it): the game's memory in place, floats as the console keeps them, and the sums of the game's own small
// arithmetic functions between values.
#pragma once
#include <cstdio>
#include <map>
#include <string>

#include "ps2/cpu.hpp"
#include "ps2/ee_native.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/vu.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

// Natives of the files beside this one that others call where they are linked in (tekken5_ee_logic.cpp): weak, so a
// build that leaves a file out calls the game's code instead.
[[gnu::weak]] std::int32_t t5_logic_pose_turns(Cpu &c);
[[gnu::weak]] std::int32_t t5_logic_keep_joints_out(Cpu &c);
[[gnu::weak]] std::int32_t t5_logic_things_near(Cpu &c);

namespace {

// `bytes` of the game's memory at a: main memory or the scratchpad, or nothing (a function that gets nothing does not
// take the call; the game's own code runs, which knows the mirrors and the hardware).
#if defined(T5_SPAN_FAILS)
// (a build for looking: which spans fail, by the line that asked)
[[gnu::noinline]] inline void span_failed(std::uint32_t a, std::uint32_t bytes, const char *file, unsigned line) {
    static std::map<std::pair<std::string, unsigned>, std::pair<unsigned, std::uint32_t>> seen;
    auto &row = seen[{file, line}];
    if (row.first++ == 0) {
        row.second = a;
        std::fprintf(stderr, "[t5] span fails: %s:%u address %08X bytes %u\n", file, line, a, bytes);
    }
}
[[gnu::always_inline]] inline std::uint8_t *span(std::uint32_t a, std::uint32_t bytes, const char *file = __builtin_FILE(), unsigned line = __builtin_LINE()) {
    if (a <= kRamSize - bytes) [[likely]] return PS2_RAM + a;
    if (a - kScratchpadBase <= kScratchpadSize - bytes) return PS2_SPR + (a - kScratchpadBase);
    span_failed(a, bytes, file, line);
    return nullptr;
}
#else
[[gnu::always_inline]] inline std::uint8_t *span(std::uint32_t a, std::uint32_t bytes) {
    if (a <= kRamSize - bytes) [[likely]] return PS2_RAM + a;
    if (a - kScratchpadBase <= kScratchpadSize - bytes) return PS2_SPR + (a - kScratchpadBase);
    return nullptr;
}
#endif

[[gnu::always_inline]] inline float ldf(const std::uint8_t *p) {
    const std::uint32_t bits = load<std::uint32_t>(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

[[gnu::always_inline]] inline std::uint32_t bits_of(float f) {
    std::uint32_t bits;
    std::memcpy(&bits, &f, 4);
    return bits;
}

// A result as the console keeps it: no infinity and no NaN (ps2/fpu.hpp). The test is three instructions after every
// sum and product, most of what a matrix product is: the Wii leaves it out (PS2_NATIVE_LOOSE) and has the processor's
// own floats, as the vector unit's programs there have. Quotients and roots, where an infinity would be made, go
// through the runtime's functions (quotient(), unit()), which keep theirs.
[[gnu::always_inline]] inline float settled(float v) {
#if !defined(PS2_NATIVE_LOOSE)
    if (v - v != 0.0f) [[unlikely]] v = fp::fast::not_a_number(v);
#endif
    return v;
}

[[gnu::always_inline]] inline void stf(std::uint8_t *p, float f) { store<std::uint32_t>(p, bits_of(f)); }

// (a quadword from one place of the game's memory to another, as it lies)
[[gnu::always_inline]] inline void copy16(std::uint8_t *to, const std::uint8_t *from) {
    std::uint32_t w[4];
    std::memcpy(w, from, 16);
    std::memcpy(to, w, 16);
}

[[gnu::always_inline]] inline void put128(std::uint8_t *p, const Reg128 &r) {
    for (unsigned k = 0; k < 4; ++k) store<std::uint32_t>(p + k * 4u, r.w[k]);
}

[[gnu::always_inline]] inline void get128(Reg128 &r, const std::uint8_t *p) {
    for (unsigned k = 0; k < 4; ++k) r.w[k] = load<std::uint32_t>(p + k * 4u);
}

[[gnu::always_inline]] inline float lane(const Reg128 &r, unsigned k) {
    float f;
    const std::uint32_t bits = r.w[k];
    std::memcpy(&f, &bits, 4);
    return f;
}

[[gnu::always_inline]] inline void set_lane(Reg128 &r, unsigned k, float f) { r.w[k] = bits_of(f); }

// One of the game's functions called from here, with the stack pointer where the caller's frame would end.
inline std::int32_t guest(Cpu &c, std::uint32_t pc, std::uint32_t frame) {
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - frame);
    const std::int32_t n = ee::call_guest(c, pc);
    c.r[29].d[0] = sp;
    return n;
}

// The game's memory by address, main memory and the scratchpad in place (the lists are built in the scratchpad: the
// translation's loads and stores call out for it, a quadword at a time; word by word that would be four calls).
// (PS2_RAM_UNCHECKED: the window's start and the address, nothing tested: main memory, its mirrors and the
// scratchpad are mapped there and anything else is served from its fault, ps2/unit_memory.hpp's near forms. span()
// keeps its tests: its pointers are compared and subtracted, and a mirror's address must give memory's own.)
#if defined(PS2_RAM_UNCHECKED)
[[gnu::always_inline]] inline std::uint32_t rd32(std::uint32_t a) { return load<std::uint32_t>(PS2_RAM + a); }
[[gnu::always_inline]] inline std::uint32_t rd16(std::uint32_t a) { return load<std::uint16_t>(PS2_RAM + a); }
[[gnu::always_inline]] inline std::uint32_t rd8(std::uint32_t a) { return PS2_RAM[a]; }
[[gnu::always_inline]] inline void wr32(std::uint32_t a, std::uint32_t v) { store<std::uint32_t>(PS2_RAM + a, v); }
#else
[[gnu::always_inline]] inline std::uint32_t rd32(std::uint32_t a) {
    if (const std::uint8_t *const q = span(a, 4)) [[likely]] return load<std::uint32_t>(q);
    return ld32(a);
}

[[gnu::always_inline]] inline std::uint32_t rd16(std::uint32_t a) {
    if (const std::uint8_t *const q = span(a, 2)) [[likely]] return load<std::uint16_t>(q);
    return ld16(a);
}

[[gnu::always_inline]] inline std::uint32_t rd8(std::uint32_t a) {
    if (const std::uint8_t *const q = span(a, 1)) [[likely]] return *q;
    return ld8(a);
}

[[gnu::always_inline]] inline void wr32(std::uint32_t a, std::uint32_t v) {
    if (std::uint8_t *const q = span(a, 4)) [[likely]] store<std::uint32_t>(q, v);
    else st32(a, v);
}
#endif

inline void args(Cpu &c, std::uint32_t a0, std::uint32_t a1, std::uint32_t a2, std::uint32_t a3) {
    c.r[4].sd[0] = static_cast<std::int32_t>(a0);
    c.r[5].sd[0] = static_cast<std::int32_t>(a1);
    c.r[6].sd[0] = static_cast<std::int32_t>(a2);
    c.r[7].sd[0] = static_cast<std::int32_t>(a3);
}

[[gnu::always_inline]] inline float float_of(std::uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

#if defined(__wii__)
// The game's product of two matrices in paired singles (tekken5_ee_wii.S): the host's floats, and the game's memory.
extern "C" void t5_mx_mul(float *out, const float *a, const float *b);
extern "C" void t5_mx_mul_le(std::uint8_t *out, const std::uint8_t *a, const std::uint8_t *b);
extern "C" void t5_mx_mul_acc(float *out, const float *a, const float *b, float *acc);
// (a vector unit's four registers as the sixteen floats they are)
[[gnu::always_inline]] inline float *floats_of(Reg128 *r) { return reinterpret_cast<float *>(static_cast<void *>(r)); }
#endif

// The vector unit's three programs the renderer keeps for its matrices (VU0, 0xC80 to 0xD78): 0xD00 puts the world
// matrix (VF28 to VF31) by (into VF12 to VF15, whose own go to VF8 to VF11), 0xD40 brings it back, 0xC80 makes it
// the rows of VF24 to VF27 weighted by each of its own rows (the accumulator is left with the last row's first three
// terms). On the Wii between the registers where they lie, the product in paired singles (single precision where
// the program's sums are doubles rounded once: the last bit); elsewhere the programs.
#if defined(__wii__)
[[gnu::always_inline]] inline void world_push(Cpu &c) {
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[8 + i] = c.vu0.vf[12 + i];
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[12 + i] = c.vu0.vf[28 + i];
}
[[gnu::always_inline]] inline void world_pop(Cpu &c) {
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[28 + i] = c.vu0.vf[12 + i];
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[12 + i] = c.vu0.vf[8 + i];
}
inline void world_times(Cpu &c) {
    Reg128 product[4];
    t5_mx_mul_acc(floats_of(product), floats_of(&c.vu0.vf[24]), floats_of(&c.vu0.vf[28]), floats_of(&c.vu0.acc));
    for (unsigned i = 0; i < 4; ++i) c.vu0.vf[28 + i] = product[i];
}
#else
inline void world_push(Cpu &c) { vcallms(c, 0xD00u); }
inline void world_pop(Cpu &c) { vcallms(c, 0xD40u); }
inline void world_times(Cpu &c) { vcallms(c, 0xC80u); }
#endif

struct Vec {
    float x, y, z, w;
};

[[gnu::always_inline]] inline Vec vec_at(const std::uint8_t *p) { return {ldf(p), ldf(p + 4), ldf(p + 8), ldf(p + 12)}; }

[[gnu::always_inline]] inline bool le(float a, float b) { return fp::key(bits_of(a)) <= fp::key(bits_of(b)); }

[[gnu::always_inline]] inline bool lt(float a, float b) { return fp::key(bits_of(a)) < fp::key(bits_of(b)); }

[[gnu::always_inline]] inline bool eq(float a, float b) { return fp::key(bits_of(a)) == fp::key(bits_of(b)); }

[[gnu::always_inline]] inline float from_bits(std::uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// (0x212050, 0x211E10, 0x211F68 above, between values)
[[gnu::always_inline]] inline float dot(const Vec &a, const Vec &b) {
    float acc = settled(a.x * b.x);
    acc = settled(acc + a.y * b.y);
    return settled(acc + a.z * b.z);
}

[[gnu::always_inline]] inline Vec minus(const Vec &a, const Vec &b) { return {settled(a.x - b.x), settled(a.y - b.y), settled(a.z - b.z), settled(a.w - b.w)}; }

inline Vec unit(Cpu &c, const Vec &v) {
    float acc = settled(v.x * v.x);
    acc = settled(acc + v.y * v.y);
    FpuReg one, length, inverse;
    one = 0x3F800000u;
    length.v = settled(acc + v.z * v.z);
    inverse = fp::ee::rsqrt(c.fcr31, one, length);
    const float by = inverse.v;
    return {settled(v.x * by), settled(v.y * by), settled(v.z * by), 0.0f};
}

[[gnu::always_inline]] inline float quotient(Cpu &c, float a, float b) {
    FpuReg x, y, q;
    x.v = a;
    y.v = b;
    q = fp::ee::div(c.fcr31, x, y);
    return q.v;
}

// 0x2DD030's sum: the angle of (x, y) from a table of 1025 pairs (the arc tangent of n / 1024 and its step) at
// 0x186B80, by octant. False: the table's place is not in the memory (nothing is changed).
inline bool angle_of(Cpu &c, float y, float x, float &out) {
    const std::uint32_t gp = c.r[28].w[0];
    float base, ratio;
    if (le(0.0f, y)) {
        if (le(0.0f, x)) {
            const float sum = settled(x + y);
            base = 0.0f;
            ratio = eq(sum, 0.0f) ? sum : quotient(c, y, sum);
        } else {
            base = from_bits(rd32(gp - 27408u));
            ratio = quotient(c, x, settled(x - y));
        }
    } else if (lt(x, 0.0f)) {
        base = from_bits(rd32(gp - 27404u));
        ratio = quotient(c, y, settled(x + y));
    } else {
        base = from_bits(rd32(gp - 27400u));
        ratio = quotient(c, x, settled(x - y));
    }
    const float scaled = settled(ratio * 1024.0f);
    const std::uint32_t index = fp::cvt_w_s(bits_of(scaled));
    const float whole = from_bits(fp::cvt_s_w(index));
    const std::uint8_t *const row = span(0x00186B80u + index * 8u, 8);
    if (!row) return false;
    const float part = settled(settled(scaled - whole) * ldf(row + 4));
    out = settled(settled(base + ldf(row)) + part);
    return true;
}

// 0x211CE8's two numbers: the sine and the cosine of an angle between minus pi and pi, the cosine a polynomial of
// (pi / 2 - |angle|) with the coefficients at 0x3AB6E0, the sine the root of what is left of 1.
inline void sine_cosine(Cpu &c, float angle, float &sine, float &cosine) {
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
    const float rest = settled(settled(0.0f + 1.0f) - sum * sum);
    const float root = from_bits(fp::sqrt(bits_of(rest)));
    sine = negative ? settled(0.0f - root) : settled(0.0f + root);
    cosine = sum;
}

}

}
