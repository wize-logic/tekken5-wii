// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): VU1 programs by hand. See native.hpp.
#include "host/platform_start.hpp"
#include "ps2/phase.hpp"
#include "host/title.hpp"
#include "shader_kind.hpp"
#include "tekken5_direct.hpp"

#include "dmac.hpp"
#include "gs/gs.hpp"
#include "hw.hpp"
#include "vif.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/spans.hpp"
#include "ps2/os.hpp"
#include "ps2/vu_fast.hpp"
#include "ps2/vu_ops.hpp"

extern "C" {
#include "wl/base/base.h"  // (the report's line)
#if defined(__wii__)
#include "wl/platform/mem_census.h"  // (wl_platform_heap_info: what the heap has to spare for the kept parts)
#endif
}
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <unordered_map>

namespace {

using namespace ps2;
using vufast::ld16;
using vufast::ldf;
using vufast::stf;
using vufast::Real;
using vufast::zero;

inline std::uint8_t *quad(std::uint8_t *mem, std::uint32_t at) { return mem + (at & 1023u) * 16u; }

struct Vec3 {
    float x, y, z;
};
inline Vec3 load3(const std::uint8_t *p) { return {ldf(p), ldf(p + 4), ldf(p + 8)}; }

// The four columns of a bone's matrix (three rows each), where the skin's index says.
struct Bone {
    Vec3 c0, c1, c2, c3;
};
inline Bone bone(std::uint8_t *mem, const std::uint8_t *index) {
    const std::uint32_t at = ld16(index) + 936u;
    return {load3(quad(mem, at)), load3(quad(mem, at + 1)), load3(quad(mem, at + 2)), load3(quad(mem, at + 3))};
}

// The skinning routine at 0x1F80 (program A6D41E2C5599B80E), which a model's pre-pass calls before its shader: each
// vertex (five quadwords from VI1: position, normal, three more) is moved by up to four bones, whose weights and matrix
// indices are two quadwords a vertex from VI1 + 203, and its position and normal are written back in place. The count
// is the word before the first vertex. A weight of zero ends a vertex's bones (the program tests the zero flags of the
// position times that weight, and of the weight itself). The sums are taken in the program's order, term by term, so
// the results are the compiled program's to the bit where a multiply and add stay two operations.
// (On the Wii it is scalar code in double precision, like the other programs written here. It was paired singles in
// assembly once: in Dolphin a paired or single multiply-add calls a routine that corrects its rounding, and the scalar
// doubles are 0.9 ms of a fight frame faster.)
// Of the registers only what the program is known to leave for others is set (the vertex and skin pointers, the count
// at zero): its temporaries are not, and nothing reads them (the shaders that follow load what they use).

#if defined(__wii__)
extern "C" void t5_skin_ps(float *position, float *normal, const float *const *bones, const float *weights, unsigned count);

// One vertex through t5_skin_ps (tekken5_vu1_wii.S: Broadway's paired singles, less than half the instructions of the
// scalar sums below). False: not this way (a matrix or the vertex lies across the end of the memory, or a weight is so
// small that the program's own test of it has to be done).
[[gnu::always_inline]] inline bool skin_paired(std::uint8_t *mem, std::uint32_t v, std::uint32_t s) {
    if ((v & 1023u) == 1023u || (s & 1023u) == 1023u) return false;
    const std::uint8_t *const weights = quad(mem, s), *const indices = quad(mem, s + 1);
    const float *bones[4];
    unsigned count = 0;
    for (;;) {
        const std::uint32_t at = (ld16(indices + count * 4u) + 936u) & 1023u;
        if (at > 1020u) return false;
        bones[count] = reinterpret_cast<const float *>(mem + at * 16u);
        if (++count == 4) break;
        // the next bone is used unless its weight is zero (the program tests the zero flags of the position times the
        // weight and of the weight: an ordinary weight never sets the last one; anything smaller is left to the C++)
        const std::uint32_t size = vu_ld32(weights + count * 4u) & 0x7FFFFFFFu;
        if (size == 0) break;
        if (size < 0x00800000u) return false;
    }
    t5_skin_ps(reinterpret_cast<float *>(quad(mem, v)), reinterpret_cast<float *>(quad(mem, v + 1)), bones, reinterpret_cast<const float *>(weights), count);
    return true;
}
#endif

// T5_MEASURE=skin|shade|both: the skinning or the shaders' vertices are not worked out at all (the picture is wrong):
// what a frame costs without them, for measuring.
int measure() {
    static const int what = [] {
        const std::string v = ps2::os::env("T5_MEASURE");
        return v == "skin" ? 1 : v == "shade" ? 2 : v == "both" ? 3 : 0;
    }();
    return what;
}

// Whether a vertex's next bone is used: the program goes on unless the position times the bone's weight and the weight
// itself are all zero or too small to count (its zero flags). An ordinary weight is never that, and it is told from the
// weight's bits; a weight of zero makes the products zero.
[[gnu::always_inline]] inline bool bone_used(const std::uint8_t *weight, Real x, Real y, Real z, Real w) {
    const std::uint32_t size = vu_ld32(weight) & 0x7FFFFFFFu;
    if (size - 0x00800000u < 0x7F000000u) [[likely]] return true;
#if defined(PS2_VU_DOUBLE)
    if (size == 0) return false;
#endif
    return !(zero(x) && zero(y) && zero(z) && zero(w));
}

void skin(Vu0Regs &r, std::uint8_t *mem) {
    if (measure() & 1) {
        ps2::vu::interpret(1, (r.vi[15] * 8u) & 16383u);
        return;
    }
    const std::uint32_t first = r.vi[1];
    std::uint32_t count = ld16(quad(mem, first + 65535u) + 12);
    std::uint32_t v = first, s = first + 203u;
    do {
#if defined(__wii__)
        if (skin_paired(mem, v, s)) {
            v += 5;
            s += 2;
            count = (count - 1u) & 0xFFFFu;
            continue;
        }
#endif
        std::uint8_t *const position = quad(mem, v), *const normal = quad(mem, v + 1);
        const std::uint8_t *const weights = quad(mem, s), *const indices = quad(mem, s + 1);
        const Vec3 p = load3(position), n = load3(normal);
        const Real w0 = ldf(weights), w1 = ldf(weights + 4);
        const Bone b0 = bone(mem, indices);
        const Real ax = p.x * w0, ay = p.y * w0, az = p.z * w0;
        const Real bx = p.x * w1, by = p.y * w1, bz = p.z * w1;
        const Real mx = n.x * w0, my = n.y * w0, mz = n.z * w0;
        Real px = b0.c0.x * ax, py = b0.c0.y * ax, pz = b0.c0.z * ax;
        px = px + b0.c1.x * ay; py = py + b0.c1.y * ay; pz = pz + b0.c1.z * ay;
        px = px + b0.c2.x * az; py = py + b0.c2.y * az; pz = pz + b0.c2.z * az;
        px = px + b0.c3.x * w0; py = py + b0.c3.y * w0; pz = pz + b0.c3.z * w0;
        Real nx = b0.c0.x * mx, ny = b0.c0.y * mx, nz = b0.c0.z * mx;
        nx = nx + b0.c1.x * my; ny = ny + b0.c1.y * my; nz = nz + b0.c1.z * my;
        nx = nx + b0.c2.x * mz; ny = ny + b0.c2.y * mz; nz = nz + b0.c2.z * mz;
        if (bone_used(weights + 4, bx, by, bz, w1)) {
            const Bone b1 = bone(mem, indices + 4);
            const Real w2 = ldf(weights + 8);
            const Real m1x = n.x * w1, m1y = n.y * w1, m1z = n.z * w1;
            px = px + b1.c0.x * bx; py = py + b1.c0.y * bx; pz = pz + b1.c0.z * bx;
            px = px + b1.c1.x * by; py = py + b1.c1.y * by; pz = pz + b1.c1.z * by;
            const Real cx = p.x * w2, cy = p.y * w2, cz = p.z * w2;
            px = px + b1.c2.x * bz; py = py + b1.c2.y * bz; pz = pz + b1.c2.z * bz;
            px = px + b1.c3.x * w1; py = py + b1.c3.y * w1; pz = pz + b1.c3.z * w1;
            nx = nx + b1.c0.x * m1x; ny = ny + b1.c0.y * m1x; nz = nz + b1.c0.z * m1x;
            nx = nx + b1.c1.x * m1y; ny = ny + b1.c1.y * m1y; nz = nz + b1.c1.z * m1y;
            nx = nx + b1.c2.x * m1z; ny = ny + b1.c2.y * m1z; nz = nz + b1.c2.z * m1z;
            if (bone_used(weights + 8, cx, cy, cz, w2)) {
                const Bone b2 = bone(mem, indices + 8);
                const Real w3 = ldf(weights + 12);
                const Real m2x = n.x * w2, m2y = n.y * w2, m2z = n.z * w2;
                px = px + b2.c0.x * cx; py = py + b2.c0.y * cx; pz = pz + b2.c0.z * cx;
                px = px + b2.c1.x * cy; py = py + b2.c1.y * cy; pz = pz + b2.c1.z * cy;
                const Real dx = p.x * w3, dy = p.y * w3, dz = p.z * w3;
                px = px + b2.c2.x * cz; py = py + b2.c2.y * cz; pz = pz + b2.c2.z * cz;
                px = px + b2.c3.x * w2; py = py + b2.c3.y * w2; pz = pz + b2.c3.z * w2;
                nx = nx + b2.c0.x * m2x; ny = ny + b2.c0.y * m2x; nz = nz + b2.c0.z * m2x;
                nx = nx + b2.c1.x * m2y; ny = ny + b2.c1.y * m2y; nz = nz + b2.c1.z * m2y;
                nx = nx + b2.c2.x * m2z; ny = ny + b2.c2.y * m2z; nz = nz + b2.c2.z * m2z;
                if (bone_used(weights + 12, dx, dy, dz, w3)) {
                    const Bone b3 = bone(mem, indices + 12);
                    const Real m3x = n.x * w3, m3y = n.y * w3, m3z = n.z * w3;
                    px = px + b3.c0.x * dx; py = py + b3.c0.y * dx; pz = pz + b3.c0.z * dx;
                    px = px + b3.c1.x * dy; py = py + b3.c1.y * dy; pz = pz + b3.c1.z * dy;
                    px = px + b3.c2.x * dz; py = py + b3.c2.y * dz; pz = pz + b3.c2.z * dz;
                    px = px + b3.c3.x * w3; py = py + b3.c3.y * w3; pz = pz + b3.c3.z * w3;
                    nx = nx + b3.c0.x * m3x; ny = ny + b3.c0.y * m3x; nz = nz + b3.c0.z * m3x;
                    nx = nx + b3.c1.x * m3y; ny = ny + b3.c1.y * m3y; nz = nz + b3.c1.z * m3y;
                    nx = nx + b3.c2.x * m3z; ny = ny + b3.c2.y * m3z; nz = nz + b3.c2.z * m3z;
                }
            }
        }
        vufast::stfa(position, px);
        vufast::stfa(position + 4, py);
        vufast::stfa(position + 8, pz);
        v += 5;
        s += 2;
        count = (count - 1u) & 0xFFFFu;
        // (the normal is stored after the pointers moved on, as the program does it in its branch's delay slot)
        std::uint8_t *const out = quad(mem, v + 65532u);
        vufast::stfa(out, nx);
        vufast::stfa(out + 4, ny);
        vufast::stfa(out + 8, nz);
    } while (count != 0);
    r.vi[3] = 0;
    r.vi[4] = static_cast<std::uint16_t>(v);
    r.vi[5] = static_cast<std::uint16_t>(s);
    r.vi[6] = 15;
    vufast::enter1(r);
    vufast::out1(r, 1, 3, 1.0f);
    ps2::vu::interpret(1, (r.vi[15] * 8u) & 16383u);
}

// ---- shaders ----------------------------------------------------------------------------------------------------------------
// A model's shader (at 0x2800, called by the kernel with VI1 = TOP, VI2 = the output packet, VI15 = where to return)
// walks the vertices at VI1 + 1 (five quadwords each: the position with a flags word, the normal, a colour, the texture
// coordinates), multiplies each by the matrix in VF28-31, divides, tests it against the drawing area, lights or
// colours it, and writes ST, RGBAQ and XYZF2 behind a GIF tag at VI2 + 4, which it kicks. The programs are written
// for the vector unit's pipeline: three vertices are under way at once, every register is used several times over.
// Here a vertex is worked out from start to end, with the program's own operations in its order (the results are its
// results to the bit), and goes to the GS as numbers (gs::strip_send): not through FTOI into quadwords for the GIF to
// read back, and with none of the program's temporaries kept. What is not made: the fog value (the GX backend has no
// fog yet), the packet's vertices in VU1's memory, the registers as the program leaves them (they are its
// temporaries: every shader and the kernel load what they use).

// VU1's registers as a program finds them (vu_ops.hpp: with PS2_VU_DOUBLE the doubles kept between fast programs,
// once vufast::enter1 has made sure they are what counts).
struct Vec4 {
    Real x, y, z, w;
};
inline Real lane(const Vu0Regs &r, unsigned n, unsigned k) { return vufast::in1(r, n, k); }
inline Vec4 reg(const Vu0Regs &r, unsigned n) { return {lane(r, n, 0), lane(r, n, 1), lane(r, n, 2), lane(r, n, 3)}; }
inline Vec4 load4(const std::uint8_t *p) { return {Real(ldf(p)), Real(ldf(p + 4)), Real(ldf(p + 8)), Real(ldf(p + 12))}; }

// ITOF0 of a word of the data memory (a vertex's colour). On the Wii a small integer, which they all are, is read by a
// quantized load straight into a float register (GQR 2 set for 16-bit integers: small_integers()): the way from an
// integer register to a float one is a store of four bytes read back as eight, which Dolphin's host waits out, 9 ns.
#if defined(__wii__)
[[gnu::always_inline]] inline void small_integers() { __asm__ volatile("mtspr 914,%0" : : "r"(0x00050005u)); }
[[gnu::always_inline]] inline Real integer(const std::uint8_t *p) {
    const std::uint32_t w = vu_ld32(p);
    if ((w >> 16) == 0) [[likely]] {
        double f;
        __asm__("psq_l %0,2(%1),1,2" : "=f"(f) : "b"(p));
        return f;
    }
    return Real(static_cast<float>(static_cast<std::int32_t>(w)));
}
#else
inline void small_integers() {}
[[gnu::always_inline]] inline Real integer(const std::uint8_t *p) { return Real(static_cast<float>(static_cast<std::int32_t>(vu_ld32(p)))); }
#endif

// The tag the shaders write at VI2 + 4 (count | EOP in x, y and z from quadword 48): true when what follows it is
// vertices of ST, RGBAQ, XYZF2 in PACKED form (and, where the tag sets PRIM itself, a triangle strip with ST; where it
// does not, the packet's head has set it, and the GS is asked once that is kicked).
inline bool strip_tag(std::uint32_t y, std::uint32_t z) {
    const std::uint32_t pre = (y >> 14) & 1u, prim = (y >> 15) & 0x7FFu, flg = (y >> 26) & 3u, nreg = y >> 28;
    if (flg != 0 || nreg != 3 || (z & 0xFFFu) != 0x412u) return false;
    return !pre || ((prim & 7u) == 4 && ((prim >> 3) & 1u) && !((prim >> 8) & 1u));
}

// The head of the packet at VI2 goes to the GS (the tag the shader writes at VI2 + 4, with no vertices behind it, ends
// it), and the GS says whether a strip can now be drawn from numbers, and how it wants them.
inline bool kick_head(Vu0Regs &r, std::uint8_t *mem, std::uint32_t tag_y, std::uint32_t tag_z, gs::StripSpace &space, bool env = false) {
    std::uint8_t *const tag = quad(mem, r.vi[2] + 4u);
    vu_st32(tag, 0x8000u);
    vu_st32(tag + 4, tag_y);
    vu_st32(tag + 8, tag_z);
    vu::kick(1, r.vi[2]);
    return gs::strip_open(space, env);
}
// The same for a part taken from the stream (part_hook), without the way through the GIF: the head is a tag for three
// registers by their addresses and the three; they are written into the GS as the GIF would write them, and so is
// what the shader's tag sets (PRIM, when the tag has it). False, with nothing done: not such a head, or one that
// starts a transfer or signals (kick_head then).
inline bool head_registers(Vu0Regs &r, std::uint8_t *mem, std::uint32_t tag_y, std::uint32_t tag_z, gs::StripSpace &space, bool env = false) {
    static const bool kicked = ps2::os::env("T5_HEAD") == "kick" || !ps2::os::env("PS2_TRACE_KICK").empty();
    const std::uint32_t at = r.vi[2];
    const std::uint8_t *const head = quad(mem, at);
    if (kicked || (at & 1023u) > 1019u || vu_ld32(head) != 3u || vu_ld32(head + 4) != 0x10000000u || vu_ld32(head + 8) != 0xEu || vu_ld32(head + 12) != 0u) return false;
    std::uint32_t reg[3];
    for (std::uint32_t i = 0; i < 3; ++i) {
        reg[i] = vu_ld32(head + 16u + i * 16u + 8u) & 0xFFu;
        if (reg[i] >= 0x50u) return false;
    }
    std::uint8_t *const tag = quad(mem, at + 4u);
    vu_st32(tag, 0x8000u);
    vu_st32(tag + 4, tag_y);
    vu_st32(tag + 8, tag_z);
    // (a model's parts mostly share their material: the same head as the part before, with nothing written to the
    // GS's set-up registers since, would write what is there already)
    static struct Last {
        std::uint32_t reg[3] = {}, prim = 0, generation = 0;
        std::uint64_t value[3] = {};
        bool valid = false;
    } last;
    std::uint64_t value[3];
    for (std::uint32_t i = 0; i < 3; ++i) {
        const std::uint8_t *const q = head + 16u + i * 16u;
        value[i] = vu_ld32(q) | (static_cast<std::uint64_t>(vu_ld32(q + 4)) << 32);
    }
    const std::uint32_t prim = ((tag_y >> 14) & 1u) ? 0x80000000u | ((tag_y >> 15) & 0x7FFu) : 0u;
    if (!last.valid || last.generation != gs::g_setup_generation || last.prim != prim || last.reg[0] != reg[0] || last.reg[1] != reg[1] || last.reg[2] != reg[2] ||
        last.value[0] != value[0] || last.value[1] != value[1] || last.value[2] != value[2]) {
        for (std::uint32_t i = 0; i < 3; ++i) {
            gs::write(reg[i], value[i]);
            last.reg[i] = reg[i];
            last.value[i] = value[i];
        }
        if (prim) gs::write(0x00, prim & 0x7FFu);
        last.prim = prim;
        last.generation = gs::g_setup_generation;
        last.valid = true;
    }
    gs::g_state.q = 1.0f;
    return gs::strip_open(space, env);
}
// (the tag as the program leaves it, once the vertices are behind it)
inline void finish_tag(Vu0Regs &r, std::uint8_t *mem, std::uint32_t count) { vu_st32(quad(mem, r.vi[2] + 4u), count | 0x8000u); }

// MAX and MINI of two numbers here. In double precision nothing a vertex is made of overflows or stops being a number,
// so the unit's rules for those (vu_fast.hpp, vmax) need no test: a difference and a select.
[[gnu::always_inline]] inline Real larger(Real a, Real b) {
#if defined(PS2_VU_DOUBLE)
    return vufast::select_ge0(a - b, a, b);
#else
    return vufast::vmax(a, b);
#endif
}
[[gnu::always_inline]] inline Real smaller(Real a, Real b) {
#if defined(PS2_VU_DOUBLE)
    return vufast::select_ge0(a - b, b, a);
#else
    return vufast::vmin(a, b);
#endif
}

// A number of 0 to 2^23 with its fraction cut off, as a float (what FTOI and the GIF's fields make of a coordinate,
// without the way through an integer register).
[[gnu::always_inline]] inline Real whole(Real v) {
    // (the number at which a Real has no fraction bits left: adding it rounds to a whole number)
    const Real k = sizeof(Real) == 8 ? 4503599627370496.0 : 8388608.0;
    const Real r = (v + k) - k;
    return vufast::select_ge0(v - r, r, r - 1);  // (rounded up: one less)
}

// VF28-31 and the three sizes the shaders test a vertex against after its division (CLIP against quadword 24's w, 0
// and 4095.94; FCAND 0x010A85): a triangle is not drawn when one of its vertices has X or Y below 0 or above 4095.94,
// or a depth below 0 or above quadword 24's w.
struct Transform {
    Vec4 cx, cy, cz, c;
    float far;
    Real fog_offset, fog_scale, fog_least, fog_most;  // VF27.w, VF26.w, VF24.w, VF25.w
    Transform(const Vu0Regs &r, std::uint8_t *mem)
        : cx(reg(r, 28)), cy(reg(r, 29)), cz(reg(r, 30)), c(reg(r, 31)), far(__builtin_fabsf(ldf(quad(mem, 24) + 12))), fog_offset(lane(r, 27, 3)),
          fog_scale(lane(r, 26, 3)), fog_least(lane(r, 24, 3)), fog_most(lane(r, 25, 3)) {}
    // (a shader that loads VF28-31 itself, from quadwords 0 to 3)
    struct Loaded {};
    Transform(const Vu0Regs &r, std::uint8_t *mem, Loaded)
        : cx(load4(quad(mem, 0))), cy(load4(quad(mem, 1))), cz(load4(quad(mem, 2))), c(load4(quad(mem, 3))), far(__builtin_fabsf(ldf(quad(mem, 24) + 12))),
          fog_offset(lane(r, 27, 3)), fog_scale(lane(r, 26, 3)), fog_least(lane(r, 24, 3)), fog_most(lane(r, 25, 3)) {}
    // (the four columns as they are, for a list drawn whole: whole_draw)
    Transform(const Vec4 &x, const Vec4 &y, const Vec4 &z, const Vec4 &last, float far_) : cx(x), cy(y), cz(z), c(last), far(far_), fog_offset(0), fog_scale(0), fog_least(0), fog_most(0) {}
    // The same for the transform unit (gs.hpp, StripTransform): the rows of X w, Y w, Z w and w.
    void rows(gs::StripTransform &t) const {
        t.x[0] = static_cast<float>(cx.x), t.x[1] = static_cast<float>(cy.x), t.x[2] = static_cast<float>(cz.x), t.x[3] = static_cast<float>(c.x);
        t.y[0] = static_cast<float>(cx.y), t.y[1] = static_cast<float>(cy.y), t.y[2] = static_cast<float>(cz.y), t.y[3] = static_cast<float>(c.y);
        t.z[0] = static_cast<float>(cx.z), t.z[1] = static_cast<float>(cy.z), t.z[2] = static_cast<float>(cz.z), t.z[3] = static_cast<float>(c.z);
        t.w[0] = static_cast<float>(cx.w), t.w[1] = static_cast<float>(cy.w), t.w[2] = static_cast<float>(cz.w), t.w[3] = static_cast<float>(c.w);
        t.indexed = 0;
        t.scaled = 0;
        t.tinted = 0;
        t.scroll[0] = t.scroll[1] = 0.0f;
    }
    // One vertex: X, Y, Z on the screen, Q = 1 / W and the fog value. True: the program would not draw its triangles.
    [[gnu::always_inline]] bool operator()(Real x, Real y, Real z, Real &X, Real &Y, Real &Z, Real &Q, Real &fog) const {
        Real ax = Real(c.x) + 0.0f, ay = Real(c.y) + 0.0f, az = Real(c.z) + 0.0f, aw = Real(c.w) + 0.0f;
        ax = ax + cx.x * x; ay = ay + cx.y * x; az = az + cx.z * x; aw = aw + cx.w * x;
        ax = ax + cy.x * y; ay = ay + cy.y * y; az = az + cy.z * y; aw = aw + cy.w * y;
        ax = ax + cz.x * z; ay = ay + cz.y * z; az = az + cz.z * z; aw = aw + cz.w * z;
        Q = vufast::div(Real(1), aw);
        fog = smaller(larger(Real(fog_offset + 0.0f) + fog_scale * aw, fog_least), fog_most);
        X = ax * Q;
        Y = ay * Q;
        Z = az * Q;
#if defined(PS2_VU_DOUBLE)
        // (one number that is below zero when any of the six tests fails: each select keeps what is already below
        // zero, and its sign is read from its bits; no comparison, no branch)
        Real t = far - Z;
        t = vufast::select_ge0(t, X, t);
        t = vufast::select_ge0(t, Y, t);
        t = vufast::select_ge0(t, Z, t);
        t = vufast::select_ge0(t, Real(4095.9375f) - X, t);
        t = vufast::select_ge0(t, Real(4095.9375f) - Y, t);
        return (vufast::upper_word(t) >> 31) != 0;
#else
        return Z > far || X < -0.0f || Y < -0.0f || Z < -0.0f || X > 4095.9375f || Y > 4095.9375f;
#endif
    }
};

// Whether a model's `count` vertices at `top` + 1 lie one after the other in the memory (they do not when they go
// round its end, which no model's do).
inline bool in_a_row(std::uint32_t top, std::uint32_t count) { return (top & 1023u) + 1u + count * 5u <= 1024u; }

// Which vertices of a model that goes to the transform unit end no triangle: those the model says (its flag), and a
// vertex that is behind the eye or nearer than the nearest depth, with the two after it: the program leaves those
// triangles out whole, and what the transform unit would draw of them (it cuts them at its near plane) the game never
// shows. One product a vertex: w against the w at which the depth is the nearest. (Triangles that only reach out of
// the drawing area sideways, or beyond the far plane, the transform unit cuts to what can be seen of them, which is
// what they should look like.)
struct Cuts {
    Real wx, wy, wz, w0;
    std::uint32_t history = 0;
    explicit Cuts(const Transform &t) : wx(t.cx.w), wy(t.cy.w), wz(t.cz.w) {
        // (the depth is za + zb / w, as the backend takes it from the same rows: gs.hpp, StripTransform)
        const Real ww = wx * wx + wy * wy + wz * wz;
        const Real za = ww > 0 ? (t.cx.z * wx + t.cy.z * wy + t.cz.z * wz) / ww : Real(0);
        const Real zb = t.c.z - za * t.c.w;
        const Real nearest = zb > 0 && t.far > za ? zb / (Real(t.far) - za) : Real(0);
        w0 = t.c.w - nearest;
    }
    [[gnu::always_inline]] bool operator()(const std::uint8_t *q) {
        const Real w = w0 + wx * ldf(q) + wy * ldf(q + 4) + wz * ldf(q + 8);
        history = ((history << 1) & 7u) | (w < 0 ? 1u : 0u);
        return ((ld16(q + 12) & 0x8000u) | history) != 0;
    }
};

// Which of the shaders written here leave their vertices to the transform unit: all of them, or T5_HARDWARE=<bits>
// (1 the lit, 2 the coloured, 4 those with a highlight; 0: none, they work their vertices out on the processor as the
// game's programs do, to compare).
unsigned hardware_which() {
    static const unsigned which = ps2::os::env("T5_HARDWARE").empty() ? 7u : static_cast<unsigned>(std::atoi(ps2::os::env("T5_HARDWARE").c_str()));
    return which;
}
enum : unsigned { kLit = 1, kColoured = 2, kHighlight = 4 };
inline bool hardware(unsigned shader) { return (hardware_which() & shader) != 0; }
// A model that asks for the game's clipping pass (quadword 57's w and z: which sides of the drawing volume its
// triangles are cut at, and which they are left out at) stays with the game's programs: the transform unit cuts
// every triangle at every side, and would show what the game leaves out.
inline bool clipped(std::uint8_t *mem) { return ld16(quad(mem, 57) + 12) != 0 && ld16(quad(mem, 57) + 8) != 0; }
// The lights of a lit strip: light i's row is what the program multiplies the normal by (the i'th numbers of the three
// registers), its colour the register's.
inline void lights(gs::StripTransform &t, const Vec4 &l0, const Vec4 &l1, const Vec4 &l2, const Vec4 &c0, const Vec4 &c1, const Vec4 &c2, const Vec4 &ambient) {
    t.light[0][0] = static_cast<float>(l0.x), t.light[0][1] = static_cast<float>(l1.x), t.light[0][2] = static_cast<float>(l2.x);
    t.light[1][0] = static_cast<float>(l0.y), t.light[1][1] = static_cast<float>(l1.y), t.light[1][2] = static_cast<float>(l2.y);
    t.light[2][0] = static_cast<float>(l0.z), t.light[2][1] = static_cast<float>(l1.z), t.light[2][2] = static_cast<float>(l2.z);
    t.colour[0][0] = static_cast<float>(c0.x), t.colour[0][1] = static_cast<float>(c0.y), t.colour[0][2] = static_cast<float>(c0.z);
    t.colour[1][0] = static_cast<float>(c1.x), t.colour[1][1] = static_cast<float>(c1.y), t.colour[1][2] = static_cast<float>(c1.z);
    t.colour[2][0] = static_cast<float>(c2.x), t.colour[2][1] = static_cast<float>(c2.y), t.colour[2][2] = static_cast<float>(c2.z);
    t.ambient[0] = static_cast<float>(ambient.x), t.ambient[1] = static_cast<float>(ambient.y), t.ambient[2] = static_cast<float>(ambient.z);
}
// (a strip that is not lit: the members that do not count)
inline void unlit(gs::StripTransform &t) {
    std::memset(t.light, 0, sizeof t.light);
    std::memset(t.colour, 0, sizeof t.colour);
    std::memset(t.ambient, 0, sizeof t.ambient);
    t.alpha = 0;
    t.lit = 0;
}

// The words of the vertices on their way to the GS (seven each with a texture, four without), and their no-draw flags.
// (a model's part has at most kMost vertices: VU1's memory holds 204 of five quadwords)
constexpr std::uint32_t kMost = 256;
std::uint32_t g_words[kMost * 7];
std::uint8_t g_cut[kMost];

// A number rounded to a float and stored. On the Wii the two instructions are written together: Dolphin's translator
// stores a float as it is only when it saw it rounded in the same block, and converts it by a routine otherwise; the
// compiler, left to itself, rounds where it likes, which can be a branch earlier.
[[gnu::always_inline]] inline void store_rounded(void *p, Real v) {
#if defined(__wii__) && defined(PS2_VU_DOUBLE)
    __asm__("frsp 0,%1\n\tstfs%U0%X0 0,%0" : "=m"(*static_cast<VuFloat *>(p)) : "d"(v) : "fr0");
#else
    *static_cast<VuFloat *>(p) = static_cast<float>(v);
#endif
}
[[gnu::always_inline]] inline void put(std::uint32_t *at, Real v) { store_rounded(at, v); }

// A vertex's place and texture coordinates as the GS backend takes them (gs.hpp, StripSpace): what XYZF2 and ST would
// hold of them. A vertex the program would not draw is not looked at by anyone (its triangles are cut), whatever it is.
[[gnu::always_inline]] inline std::uint32_t *place(std::uint32_t *w, const gs::StripSpace &space, Real X, Real Y, Real Z, Real Q, Real s, Real t) {
    put(w, whole(X * 16.0f) * (1.0f / 16.0f) - space.ofx);
    put(w + 1, whole(Y * 16.0f) * (1.0f / 16.0f) - space.ofy);
    put(w + 2, vufast::select_ge0(Z - 8388608.0f, Z, whole(Z)) * space.zscale);
    if (!space.textured) return w + 3;
    put(w + 3, (s * Q) * space.su);
    put(w + 4, (t * Q) * space.sv);
    put(w + 5, 1.0f * Q);
    return w + 6;
}

// T5_NATIVE_CHECK=1: a shader written here makes its vertices, then the compiled program runs (and draws) and what it
// wrote into the packet is compared with them: the first differences go on the log.
bool check_on() {
    static const bool on = !ps2::os::env("T5_NATIVE_CHECK").empty();
    return on;
}
// (`left`: the native left its vertices in the packet too (leave()): the words of those the program draws, its XYZF2's
// fourth word (the fog, the no-draw bit, the flag) of all, are compared as well)
void check(Vu0Regs &r, std::uint8_t *mem, vu::ProgramFn compiled, const gs::StripSpace &space, std::uint32_t count, const char *name, bool left = false) {
    static std::uint32_t words[kMost * 7];
    static std::uint8_t cut[kMost];
    static std::uint8_t packet[kMost * 48];
    const std::uint32_t each = space.textured ? 7u : 4u;
    std::memcpy(words, g_words, count * each * 4);
    std::memcpy(cut, g_cut, count);
    const std::uint32_t out = r.vi[2] + 5u;
    if (left)
        for (std::uint32_t i = 0; i < count * 3; ++i) std::memcpy(packet + i * 16, quad(mem, out + i), 16);
    compiled(r, mem);
    static int shown = 0;
    if (left) {
        struct Tally {
            std::uint64_t calls = 0, vertices = 0, differ = 0;
        };
        static struct Tallies {
            std::map<std::string, Tally> by_name;
            ~Tallies() {
                for (const auto &[n, t] : by_name)
                    std::fprintf(stderr, "[native-check] %s: %llu parts, %llu vertices left in packets, %llu differ (at the end)\n", n.c_str(), static_cast<unsigned long long>(t.calls),
                                 static_cast<unsigned long long>(t.vertices), static_cast<unsigned long long>(t.differ));
            }
        } tallies;
        Tally &tally = tallies.by_name[name];
        std::uint64_t &vertices = tally.vertices, &differ = tally.differ;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint8_t *const mine = packet + i * 48;
            bool same = std::memcmp(mine + 44, quad(mem, out + i * 3 + 2) + 12, 4) == 0;
            if (!cut[i])
                for (std::uint32_t k = 0; k < 3 && same; ++k) same = std::memcmp(mine + k * 16, quad(mem, out + i * 3 + k), k == 2 ? 12 : 16) == 0;
            ++vertices;
            if (!same) {
                ++differ;
                if (shown < 12) {
                    ++shown;
                    const std::uint8_t *const theirs = quad(mem, out + i * 3);
                    std::fprintf(stderr, "[native-check] %s packet vertex %u of %u:", name, i, count);
                    for (std::uint32_t k = 0; k < 12; ++k) std::fprintf(stderr, " %08X/%08X", vu_ld32(mine + k * 4), vu_ld32(theirs + (k / 4) * 16 + (k % 4) * 4));
                    std::fprintf(stderr, "\n");
                }
            }
        }
        if ((++tally.calls & 63u) == 0)
            std::fprintf(stderr, "[native-check] %s: %llu parts, %llu vertices left in packets, %llu differ\n", name, static_cast<unsigned long long>(tally.calls),
                         static_cast<unsigned long long>(vertices), static_cast<unsigned long long>(differ));
    }
    for (std::uint32_t i = 0; i < count && shown < 12; ++i) {
        const std::uint8_t *st = quad(mem, out + i * 3), *rgba = quad(mem, out + i * 3 + 1), *xyz = quad(mem, out + i * 3 + 2);
        float mine[3], theirs[3];
        std::memcpy(mine, words + i * each, 12);
        theirs[0] = static_cast<float>(vu_ld32(xyz) & 0xFFFFu) * (1.0f / 16.0f) - space.ofx;
        theirs[1] = static_cast<float>(vu_ld32(xyz + 4) & 0xFFFFu) * (1.0f / 16.0f) - space.ofy;
        theirs[2] = static_cast<float>((vu_ld32(xyz + 8) >> 4) & 0xFFFFFFu) * space.zscale;
        const std::uint32_t adc = (vu_ld32(xyz + 12) >> 15) & 1u;
        const std::uint32_t colour = (vu_ld32(rgba) << 24) | ((vu_ld32(rgba + 4) & 0xFFu) << 16) | ((vu_ld32(rgba + 8) & 0xFFu) << 8) | gs::strip_alpha(vu_ld32(rgba + 12) & 0xFFu);
        const bool same_place = adc || cut[i] || (mine[0] == theirs[0] && mine[1] == theirs[1] && mine[2] == theirs[2]);
        if (adc != cut[i] || !same_place || (!adc && colour != words[i * each + each - 1])) {
            ++shown;
            std::fprintf(stderr, "[native-check] %s vertex %u of %u: cut %u/%u place (%g %g %g)/(%g %g %g) colour %08X/%08X st %g %g %g\n", name, i, count, cut[i], adc,
                         static_cast<double>(mine[0]), static_cast<double>(mine[1]), static_cast<double>(mine[2]), static_cast<double>(theirs[0]), static_cast<double>(theirs[1]),
                         static_cast<double>(theirs[2]), words[i * each + each - 1], colour, static_cast<double>(ldf(st)), static_cast<double>(ldf(st + 4)), static_cast<double>(ldf(st + 8)));
        }
    }
}

// A vertex as the shaders leave it in the packet at VI2 + 5: ST (times Q) and Q, the colour as four integers, and
// XYZF2 (X, Y, Z in sixteenths; the fog value in sixteenths with the no-draw bit and the vertex's own flag). Nothing
// here draws from it (the vertices went to the GS as numbers), but a later program of the game can: an effect's pass
// over the same model takes the places its first pass left there.
[[gnu::always_inline]] inline void leave(std::uint8_t *out, Real s, Real t, Real Q, std::uint32_t red, std::uint32_t green, std::uint32_t blue, std::uint32_t alpha, Real X,
                                         Real Y, Real Z, Real fog, std::uint32_t flags) {
    stf(out, static_cast<float>(s * Q));
    stf(out + 4, static_cast<float>(t * Q));
    stf(out + 8, static_cast<float>(1.0f * Q));
    vu_st32(out + 16, red);
    vu_st32(out + 20, green);
    vu_st32(out + 24, blue);
    vu_st32(out + 28, alpha);
    vufast::sti(out + 32, X, 16.0f);
    vufast::sti(out + 36, Y, 16.0f);
    vufast::sti(out + 40, Z, 16.0f);
    vu_st32(out + 44, flags | (vufast::ftoi_word(fog, 16.0f) & 0xFFFFu));
}

// The lit, fogged body of program ED4F33CA1F6698C8 (the path at 0x29B8, taken when quadword 31's w and quadword 47's z
// are 0: 27 % of the shader work of a fight). Per vertex: d = max(L n, 0) with the rows of L in VF21-23,
// colour = min(VF27 + VF24 d.x + VF25 d.y + VF26 d.z, 255), alpha = quadword 48's w times 128.
void lit_fog(Vu0Regs &r, std::uint8_t *mem) {
    const vu::ProgramFn compiled = vu::native_fallback();
    const std::uint32_t top = r.vi[1];
    const std::uint32_t count = ld16(quad(mem, top) + 12);
    const std::uint8_t *const material = quad(mem, 48);
    const std::uint32_t tag_y = vu_ld32(material + 4), tag_z = vu_ld32(material + 8);
    gs::StripSpace space;
    // (a count of 0 or more than fits, another path of the program: the program itself; so too when the GS, with the
    // packet's head taken, is not drawing a triangle strip, which then gets the head twice)
    if (ld16(quad(mem, 31) + 12) != 0 || ld16(quad(mem, 47) + 8) != 0 || count == 0 || count > kMost || !strip_tag(tag_y, tag_z) ||
        !gs::strip_backend() || !kick_head(r, mem, tag_y, tag_z, space)) {
        compiled(r, mem);
        return;
    }
    if (measure() & 2) {
        vu::interpret(1, (r.vi[15] * 8u) & 16383u);
        return;
    }
    vufast::enter1(r);
    const Vec4 l0 = reg(r, 21), l1 = reg(r, 22), l2 = reg(r, 23);
    const Vec4 c0 = reg(r, 24), c1 = reg(r, 25), c2 = reg(r, 26), ambient = reg(r, 27);
    const Transform transform(r, mem);
    const std::uint32_t alpha = vufast::ftoi_word(ldf(material + 12) * 128.0f, 1.0f);
    const std::uint32_t alpha_gx = gs::strip_alpha(alpha & 0xFFu);
    // The console's way: its transform unit moves and lights the vertices, the processor only hands them over.
    if (hardware(kLit) && space.draw && !check_on() && !clipped(mem) && in_a_row(top, count)) {
        gs::StripTransform t;
        transform.rows(t);
        lights(t, l0, l1, l2, c0, c1, c2, ambient);
        t.alpha = alpha_gx;
        t.lit = 1;
        t.cull = 0;
        gs::StripWriter *list;
        if (gs::strip_transform(t, space) && (list = gs::strip_begin(count)) != nullptr) {
            const std::uint8_t *q = quad(mem, top + 1);
            Cuts cut(transform);
            if (space.textured) {
                const Real su = space.su, sv = space.sv;
                for (std::uint32_t i = 0; i < count; ++i, q += 80) {
                    std::uint32_t *const w = list->where(cut(q));
                    w[0] = vu_ld32(q), w[1] = vu_ld32(q + 4), w[2] = vu_ld32(q + 8);
                    w[3] = vu_ld32(q + 16), w[4] = vu_ld32(q + 20), w[5] = vu_ld32(q + 24);
                    put(w + 6, Real(ldf(q + 48)) * su);
                    put(w + 7, Real(ldf(q + 52)) * sv);
                }
            } else {
                for (std::uint32_t i = 0; i < count; ++i, q += 80) {
                    std::uint32_t *const w = list->where(cut(q));
                    w[0] = vu_ld32(q), w[1] = vu_ld32(q + 4), w[2] = vu_ld32(q + 8);
                    w[3] = vu_ld32(q + 16), w[4] = vu_ld32(q + 20), w[5] = vu_ld32(q + 24);
                }
            }
            finish_tag(r, mem, count);
            gs::strip_end(count);
            vu::interpret(1, (r.vi[15] * 8u) & 16383u);
            return;
        }
    }
    std::uint32_t v = top + 1, out = r.vi[2] + 5u, history = 7;
    const std::uint32_t each = space.textured ? 7u : 4u;
    gs::StripWriter *const writer = space.draw && !check_on() ? gs::strip_begin(count) : nullptr;
    for (std::uint32_t i = 0; i < count; ++i, v += 5, out += 3) {
        const std::uint8_t *const q = quad(mem, v), *const qn = quad(mem, v + 1), *const qt = quad(mem, v + 3);
        Real X, Y, Z, Q, fog;
        const bool outside = transform(ldf(q), ldf(q + 4), ldf(q + 8), X, Y, Z, Q, fog);
        const Real s = ldf(qt), t = ldf(qt + 4);
        const Real nx = ldf(qn), ny = ldf(qn + 4), nz = ldf(qn + 8);
        Real dx = l0.x * nx, dy = l0.y * nx, dz = l0.z * nx;
        dx = dx + l1.x * ny; dy = dy + l1.y * ny; dz = dz + l1.z * ny;
        dx = dx + l2.x * nz; dy = dy + l2.y * nz; dz = dz + l2.z * nz;
        dx = larger(dx, 0.0f); dy = larger(dy, 0.0f); dz = larger(dz, 0.0f);
        Real cr = Real(ambient.x) + 0.0f, cg = Real(ambient.y) + 0.0f, cb = Real(ambient.z) + 0.0f;
        cr = cr + c0.x * dx; cg = cg + c0.y * dx; cb = cb + c0.z * dx;
        cr = cr + c1.x * dy; cg = cg + c1.y * dy; cb = cb + c1.z * dy;
        cr = cr + c2.x * dz; cg = cg + c2.y * dz; cb = cb + c2.z * dz;
        cr = smaller(cr, 255.0f); cg = smaller(cg, 255.0f); cb = smaller(cb, 255.0f);
        const std::uint32_t red = vufast::ftoi_word(cr, 1.0f), green = vufast::ftoi_word(cg, 1.0f), blue = vufast::ftoi_word(cb, 1.0f);
        // a vertex ends no triangle when it or one of the two before it was left out (a strip starts with two that
        // count as left out), or when its own flag says so
        history = ((history << 1) & 7u) | (outside ? 1u : 0u);
        const std::uint32_t flag = ld16(q + 12) & 0x8000u;
        leave(quad(mem, out), s, t, Q, red, green, blue, alpha, X, Y, Z, fog, flag | (history ? 0x8000u : 0u));
        const bool not_drawn = history != 0 || flag != 0;
        std::uint32_t *w = writer ? writer->where(not_drawn) : g_words + i * each;
        w = place(w, space, X, Y, Z, Q, s, t);
        *w = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | alpha_gx;
        g_cut[i] = static_cast<std::uint8_t>(not_drawn);
    }
    finish_tag(r, mem, count);
    if (check_on()) {
        check(r, mem, compiled, space, count, "lit_fog");
        return;
    }
    if (writer) gs::strip_end(count);
    else if (space.draw) gs::strip_send(g_words, g_cut, count);
    vu::interpret(1, (r.vi[15] * 8u) & 16383u);
}

// The body of program 2A051330C71BBD19 for models with their own vertex colours (the path at 0x29B8, taken when
// quadword 47's z is 0: 19 % of the shader work of a fight). The colour is the vertex's third quadword as it is, its
// alpha times quadword 48's w. A triangle that turns clockwise on the screen is not drawn: the sign of the cross
// product of its last two edges, the earlier one turned round for every second vertex (a strip's triangles alternate).
// (coloured_fog is coloured<true, false> below; the same with Cull false is the program C494EA2A78D7C321, and with
// Fixed the path at 0x2848 is taken too, see there)
template <bool Cull, bool Fixed>
void coloured(Vu0Regs &r, std::uint8_t *mem, const char *name, const char *fixed_name = nullptr, bool by_unit = true) {
    const vu::ProgramFn compiled = vu::native_fallback();
    const std::uint32_t top = r.vi[1];
    const std::uint32_t count = ld16(quad(mem, top) + 12);
    const std::uint8_t *const material = quad(mem, 48);
    const std::uint32_t tag_y = vu_ld32(material + 4), tag_z = vu_ld32(material + 8);
    // (quadword 47's z set: the fog word is its w, the same for every vertex, and not worked out from the depth)
    const bool fixed = ld16(quad(mem, 47) + 8) != 0;
    const std::uint32_t fog_word = ld16(quad(mem, 47) + 12);
    gs::StripSpace space;
    if ((!Fixed && fixed) || count == 0 || count > kMost || !strip_tag(tag_y, tag_z) || !gs::strip_backend() ||
        !kick_head(r, mem, tag_y, tag_z, space)) {
        compiled(r, mem);
        return;
    }
    if (measure() & 2) {
        vu::interpret(1, (r.vi[15] * 8u) & 16383u);
        return;
    }
    const Real alpha_scale = ldf(material + 12);
    vufast::enter1(r);
    small_integers();
    const Transform transform(r, mem);
    // The console's way: the transform unit moves the vertices and leaves out the triangles that turn clockwise.
    if (by_unit && hardware(kColoured) && space.draw && !check_on() && !clipped(mem) && in_a_row(top, count)) {
        gs::StripTransform t;
        transform.rows(t);
        unlit(t);
        t.cull = Cull ? 1 : 0;
        gs::StripWriter *list;
        if (gs::strip_transform(t, space) && (list = gs::strip_begin(count)) != nullptr) {
            list->wind = Cull;
            // (the alpha times the material's, in 65536ths: the program's product cut to a whole number)
            const float scale_f = static_cast<float>(alpha_scale);
            const std::uint32_t scale = scale_f >= 0.0f && scale_f <= 255.0f ? static_cast<std::uint32_t>(scale_f * 65536.0f + 0.5f) : 65536u;
            const Real su = space.su, sv = space.sv;
            const bool textured = space.textured;
            const std::uint8_t *q = quad(mem, top + 1);
            Cuts cut(transform);
            for (std::uint32_t i = 0; i < count; ++i, q += 80) {
                std::uint32_t *const w = list->where(cut(q));
                w[0] = vu_ld32(q), w[1] = vu_ld32(q + 4), w[2] = vu_ld32(q + 8);
                const std::uint32_t alpha = ((vu_ld32(q + 44) & 0xFFFFu) * scale) >> 16;
                w[3] = (vu_ld32(q + 32) << 24) | ((vu_ld32(q + 36) & 0xFFu) << 16) | ((vu_ld32(q + 40) & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
                if (textured) {
                    put(w + 4, Real(ldf(q + 48)) * su);
                    put(w + 5, Real(ldf(q + 52)) * sv);
                }
            }
            finish_tag(r, mem, count);
            gs::strip_end(count);
            vu::interpret(1, (r.vi[15] * 8u) & 16383u);
            return;
        }
    }
    // the edge before (already turned), the last vertex's place, and which way the next edge is turned: as the
    // program's registers VF6 and VF7 have them when it starts (what they hold then only reaches the first two
    // vertices, which end no triangle)
    Real ex = lane(r, 6, 0), ey = lane(r, 6, 1), px = lane(r, 7, 0), py = lane(r, 7, 1), turn = 1.0f;
    std::uint32_t v = top + 1, out = r.vi[2] + 5u, history = 7;
    const std::uint32_t each = space.textured ? 7u : 4u;
    gs::StripWriter *const writer = space.draw && !check_on() ? gs::strip_begin(count) : nullptr;
    for (std::uint32_t i = 0; i < count; ++i, v += 5, out += 3) {
        const std::uint8_t *const q = quad(mem, v), *const qc = quad(mem, v + 2), *const qt = quad(mem, v + 3);
        Real X, Y, Z, Q, fog;
        const bool outside = transform(ldf(q), ldf(q + 4), ldf(q + 8), X, Y, Z, Q, fog);
        Real s = ldf(qt), t = ldf(qt + 4);
        // (C494EA2A78D7C321 takes the coordinates as vf3 + 0 for every vertex, the path at 0x2848 for the first: a
        // -0 is +0 there; the path at 0x29B8 loads them as they are)
        if (!Cull || (Fixed && fixed && i == 0)) {
            s = s + 0.0f;
            t = t + 0.0f;
        }
        const std::uint32_t red = vu_ld32(qc), green = vu_ld32(qc + 4), blue = vu_ld32(qc + 8);
        // (ITOF0 of the colour's fourth word, read as the integer it is)
        const std::uint32_t alpha = vufast::ftoi_word(Real(integer(qc + 12) * 1.0f) * alpha_scale, 1.0f);
        bool back = false;
        if (Cull) {
            ex = ex * turn;
            ey = ey * turn;
            const Real nx = X - px, ny = Y - py;
            back = vufast::negative(nx * ey - ex * ny);
            ex = nx;
            ey = ny;
            turn = turn * -1.0f;
            px = 0.0f + X;
            py = 0.0f + Y;
        }
        history = ((history << 1) & 7u) | (outside ? 1u : 0u);
        const std::uint32_t flag = ld16(q + 12) & 0x8000u;
        const bool no_draw = history != 0 || back;
        std::uint8_t *const o = quad(mem, out);
        leave(o, s, t, Q, red, green, blue, alpha, X, Y, Z, fog, flag | (no_draw ? 0x8000u : 0u));
        if (Fixed && fixed) vu_st32(o + 44, flag | fog_word | (no_draw ? 0x8000u : 0u));
        const bool not_drawn = no_draw || flag != 0;
        std::uint32_t *w = writer ? writer->where(not_drawn) : g_words + i * each;
        w = place(w, space, X, Y, Z, Q, s, t);
        *w = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
        g_cut[i] = static_cast<std::uint8_t>(not_drawn);
    }
    finish_tag(r, mem, count);
    if (check_on()) {
        check(r, mem, compiled, space, count, Fixed && fixed ? fixed_name : name, true);
        return;
    }
    if (writer) gs::strip_end(count);
    else if (space.draw) gs::strip_send(g_words, g_cut, count);
    vu::interpret(1, (r.vi[15] * 8u) & 16383u);
}

void coloured_fog(Vu0Regs &r, std::uint8_t *mem) { coloured<true, false>(r, mem, "coloured_fog"); }

// T5_COLOURED: how the two below go. 0: as before them (coloured_cull is coloured_fog: only the path at 0x29B8; the
// other path and coloured_plain's program are the compiled programs). Not set: both written here, coloured_plain on
// the processor (its vertices are the program's to the bit; what the transform unit made of the dust it draws in
// the frames of fight3900 differs by a few levels in some thousand pixels). hw: coloured_plain through the transform
// unit too, and both kept as lists from the stream (part_hook; the path at 0x2848's parts too).
int coloured_mode() {
    static const int mode = [] {
        const std::string v = ps2::os::env("T5_COLOURED");
#if defined(__wii__)
        // (the Wii's default is the transform unit's way: the dust's blended pixels differ in a few places from the
        // program's, which the other hosts keep to compare with; T5_COLOURED=1 has the processor's way there)
        return v == "0" ? 0 : v == "1" ? 1 : 2;
#else
        return v == "0" ? 0 : v == "hw" ? 2 : 1;
#endif
    }();
    return mode;
}
// The whole of program 2A051330C71BBD19 (coloured_fog's): its other path, at 0x2848, taken when quadword 47's z is
// set, is the same vertex for vertex but for the fog word, which is quadword 47's w (16 bits) for every vertex, not
// worked out from the depth, and for the texture's coordinates of the first vertex (vf3 + 0).
void coloured_cull(Vu0Regs &r, std::uint8_t *mem) {
    if (coloured_mode() != 0) coloured<true, true>(r, mem, "coloured_cull", "coloured_cull 47");
    else coloured<true, false>(r, mem, "coloured_fog");
}
// Program C494EA2A78D7C321 (0x2800 to 0x2AF0; the dust about the fighters' feet: five parts a frame of round two's
// fight, one or two of fight3900's; T5_PART_STATS calls it 6C18913D, and F5C9A0FD and others while the code memory
// still holds the shader before it): coloured_fog's shader without the test of which way a triangle turns, and with
// both its paths (quadword 47's z set: the fog word is 47's w; else the depth's fog, clamped, as the lit shaders have
// it). Its inputs: the matrix in VF28-31, the far depth in
// quadword 24's w, the tag's y and z and the alpha's scale in quadword 48, five quadwords a vertex from VI1 + 1 (the
// place with the vertex's no-draw flag in the w's bit 15, -, the colour as four integers, the texture's s and t, -),
// the count in VI1's w. Per vertex: the place times the matrix, divided by its w; ST = (s, t, 1) times Q; RGBA = the
// colour's integers, the alpha FTOI0(ITOF0(a) * quadword 48's w); XYZF2 = FTOI4 of X, Y, Z, the fog word, and the
// no-draw bit when the vertex or one of the two before it lies outside (the six tests of the lit shaders) or its flag
// says so. The packet (ST, RGBAQ, XYZF2 a vertex behind the tag at VI2 + 4) is kicked.
void coloured_plain(Vu0Regs &r, std::uint8_t *mem) {
    if (coloured_mode() != 0) coloured<false, true>(r, mem, "coloured_plain", "coloured_plain 47", coloured_mode() == 2);
    else vu::native_fallback()(r, mem);
}

// The shaders with a highlight (the bodies of the programs seen as 0000_7E3B701B and 0000_F2999556: a fifth of the shader
// work of a fight between them). They load what they use themselves: the matrix from quadwords 0 to 3, the lights'
// directions from 25 to 27 (columns), the ambient colour and the lights' colours from 31 to 34, a direction h from 53.
// Per vertex, with n its normal:
//   d = max(L n, 0)                                       the lights on it, as in lit_fog
//   k = the sum of the three of (h n + h n), R = n k - h  h turned about the normal
//   s = max(L R, 0), squared as often as quadword 40's w says
//   alpha = min(s . (w of quadwords 59 to 61), 255)       the highlight, which the GS adds by the texture's alpha
// The three weights are the largest of the x, y, z of quadwords 39 to 41, times 4 or 1: the program works them out
// first and leaves them in 59 to 61 (and the same of 42 to 45 in 62, 63, 25 and 26), and sets two bits in the packet's
// head. The colour is, with Colours, the ambient plus the lights' sum times the vertex's own colour / 128; without,
// ambient plus the lights' sum, and the highlight is scaled by the vertex colour's w / 32 (Own). The fog word is the
// vertex's, or quadword 47's w when its z is set. Lingers: the program tests what its drawing-area flags held one
// vertex earlier once more (a vertex outside cuts the triangles of the three after it, not two), and what VI1 held
// when it began, the vertices' address, goes into the first of them.
// Taken only on the plain way (quadword 31's w zero); the sums are the program's, term by term.
template <bool Colours, bool Four, bool Own, bool Lingers>
void highlight(Vu0Regs &r, std::uint8_t *mem, const char *name) {
    const vu::ProgramFn compiled = vu::native_fallback();
    const std::uint32_t top = r.vi[1];
    const std::uint32_t count = ld16(quad(mem, top) + 12);
    const std::uint8_t *const material = quad(mem, 48);
    const std::uint32_t tag_y = vu_ld32(material + 4), tag_z = vu_ld32(material + 8);
    gs::StripSpace space;
    if (ld16(quad(mem, 31) + 12) != 0 || count == 0 || count > kMost || !strip_tag(tag_y, tag_z) || !gs::strip_backend()) {
        compiled(r, mem);
        return;
    }
    // what the program does before its first vertex: the weights, and the head's two bits (before the head goes out)
    const Real factor = larger(Real(1.0f), Real(Four ? 4.0f : 1.0f));
    static const std::uint8_t kFrom[7] = {39, 40, 41, 42, 43, 44, 45}, kTo[7] = {59, 60, 61, 62, 63, 25, 26};
    for (int i = 0; i < 7; ++i) {
        const Vec3 v = load3(quad(mem, kFrom[i]));
        vufast::stfa(quad(mem, kTo[i]) + 12, factor * larger(larger(Real(v.x), Real(v.y)), Real(v.z)));
    }
    {
        std::uint8_t *const head = quad(mem, r.vi[2] + 2u) + 4;
        vu_st32(head, (ld16(head) | 24u) & 0xFFFFu);
    }
    if (!kick_head(r, mem, tag_y, tag_z, space)) {
        compiled(r, mem);
        return;
    }
    if (measure() & 2) {
        vu::interpret(1, (r.vi[15] * 8u) & 16383u);
        return;
    }
    vufast::enter1(r);
    // (as Reals: a float the compiler keeps on the stack is stored there as a float, by Dolphin's routine)
    const Vec4 l0 = load4(quad(mem, 25)), l1 = load4(quad(mem, 26)), l2 = load4(quad(mem, 27));
    const Vec4 ambient = load4(quad(mem, 31)), c0 = load4(quad(mem, 32)), c1 = load4(quad(mem, 33)), c2 = load4(quad(mem, 34));
    const Vec4 h = load4(quad(mem, 53));
    const Real s0 = ldf(quad(mem, 59) + 12), s1 = ldf(quad(mem, 60) + 12), s2 = ldf(quad(mem, 61) + 12);
    const std::int32_t squares = static_cast<std::int16_t>(ld16(quad(mem, 40) + 12));
    const bool own_fog = ld16(quad(mem, 47) + 8) == 0;
    const std::uint32_t fixed_fog = ld16(quad(mem, 47) + 12);
    const Transform transform(r, mem, Transform::Loaded{});
    small_integers();
    std::uint32_t v = top + 1, out = r.vi[2] + 5u, history = 7, before = top & 0xFFFFu;
    const std::uint32_t each = space.textured ? 7u : 4u;
    // The console's way: the transform unit moves the vertices; the colour, with the highlight in its alpha, is made
    // here as below (GX's lights have no such highlight).
    bool hw = false;
    if (hardware(kHighlight) && space.draw && !check_on() && !clipped(mem)) {
        gs::StripTransform st;
        transform.rows(st);
        unlit(st);
        st.cull = 0;
        hw = gs::strip_transform(st, space);
    }
    gs::StripWriter *const writer = space.draw && !check_on() ? gs::strip_begin(count) : nullptr;
    if (hw && !writer) {  // (cannot be: a transformed strip always has a writer)
        compiled(r, mem);
        return;
    }
    const Real su = space.su, sv = space.sv;
    Cuts cut(transform);
    for (std::uint32_t i = 0; i < count; ++i, v += 5, out += 3) {
        const std::uint8_t *const q = quad(mem, v), *const qn = quad(mem, v + 1), *const qc = quad(mem, v + 2), *const qt = quad(mem, v + 3);
        Real X = 0, Y = 0, Z = 0, Q = 0, fog = 0;
        const bool outside = hw ? false : transform(ldf(q), ldf(q + 4), ldf(q + 8), X, Y, Z, Q, fog);
        const Real s = ldf(qt), t = ldf(qt + 4);
        const Real nx = ldf(qn), ny = ldf(qn + 4), nz = ldf(qn + 8);
        Real dx = l0.x * nx, dy = l0.y * nx, dz = l0.z * nx;
        dx = dx + l1.x * ny; dy = dy + l1.y * ny; dz = dz + l1.z * ny;
        dx = dx + l2.x * nz; dy = dy + l2.y * nz; dz = dz + l2.z * nz;
        dx = larger(dx, 0.0f); dy = larger(dy, 0.0f); dz = larger(dz, 0.0f);
        // h about the normal
        Real ux = h.x * nx, uy = h.y * ny, uz = h.z * nz;
        ux = ux + h.x * nx; uy = uy + h.y * ny; uz = uz + h.z * nz;
        Real k = Real(1.0f) * ux;
        k = k + Real(1.0f) * uy;
        k = k + Real(1.0f) * uz;
        const Real rx = (Real(0.0f) - h.x) + nx * k, ry = (Real(0.0f) - h.y) + ny * k, rz = (Real(0.0f) - h.z) + nz * k;
        Real sx = l0.x * rx, sy = l0.y * rx, sz = l0.z * rx;
        sx = sx + l1.x * ry; sy = sy + l1.y * ry; sz = sz + l1.z * ry;
        sx = sx + l2.x * rz; sy = sy + l2.y * rz; sz = sz + l2.z * rz;
        sx = larger(sx, 0.0f); sy = larger(sy, 0.0f); sz = larger(sz, 0.0f);
        // (squared `squares` times; not a loop for the usual few: a translator ends a block at every turn of one)
#define T5_SQUARE sx = sx * sx, sy = sy * sy, sz = sz * sz
        if (squares > 0) {
            T5_SQUARE;
            if (squares > 1) {
                T5_SQUARE;
                if (squares > 2) {
                    T5_SQUARE;
                    if (squares > 3) {
                        T5_SQUARE;
                        if (squares > 4) {
                            T5_SQUARE;
                            if (squares > 5) {
                                T5_SQUARE;
                                for (std::int32_t e = squares - 6; e > 0; --e) T5_SQUARE;
                            }
                        }
                    }
                }
            }
        }
#undef T5_SQUARE
        Real cr, cg, cb;
        if constexpr (Colours) {
            Real lr = c0.x * dx, lg = c0.y * dx, lb = c0.z * dx;
            lr = lr + c1.x * dy; lg = lg + c1.y * dy; lb = lb + c1.z * dy;
            lr = lr + c2.x * dz; lg = lg + c2.y * dz; lb = lb + c2.z * dz;
            const Real vr = integer(qc) * 0.0078125f, vg = integer(qc + 4) * 0.0078125f, vb = integer(qc + 8) * 0.0078125f;
            cr = (Real(ambient.x) + 0.0f) + lr * vr;
            cg = (Real(ambient.y) + 0.0f) + lg * vg;
            cb = (Real(ambient.z) + 0.0f) + lb * vb;
        } else {
            cr = Real(ambient.x) + 0.0f; cg = Real(ambient.y) + 0.0f; cb = Real(ambient.z) + 0.0f;
            cr = cr + c0.x * dx; cg = cg + c0.y * dx; cb = cb + c0.z * dx;
            cr = cr + c1.x * dy; cg = cg + c1.y * dy; cb = cb + c1.z * dy;
            cr = cr + c2.x * dz; cg = cg + c2.y * dz; cb = cb + c2.z * dz;
        }
        if constexpr (Own) {
            const Real scale = integer(qc + 12) * 0.03125f;
            sx = sx * scale;
            sy = sy * scale;
            sz = sz * scale;
        }
        Real ca = s0 * sx;
        ca = ca + s1 * sy;
        ca = ca + s2 * sz;
        cr = smaller(cr, 255.0f); cg = smaller(cg, 255.0f); cb = smaller(cb, 255.0f); ca = smaller(ca, 255.0f);
        const std::uint32_t red = vufast::ftoi_word(cr, 1.0f), green = vufast::ftoi_word(cg, 1.0f), blue = vufast::ftoi_word(cb, 1.0f);
        const std::uint32_t alpha = vufast::ftoi_word(ca, 1.0f);
        if (hw) {
            std::uint32_t *const w = writer->where(cut(q));
            w[0] = vu_ld32(q), w[1] = vu_ld32(q + 4), w[2] = vu_ld32(q + 8);
            w[3] = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
            if (space.textured) {
                put(w + 4, s * su);
                put(w + 5, t * sv);
            }
            continue;
        }
        history = (history + history) & 7u;
        if constexpr (Lingers) history |= before;
        before = outside ? 1u : 0u;
        history |= before;
        const std::uint32_t flag = ld16(q + 12) & 0x8000u;
        const std::uint32_t fog_word = own_fog ? vufast::ftoi_word(fog, 16.0f) & 0xFFFFu : fixed_fog;
        {
            std::uint8_t *const o = quad(mem, out);
            store_rounded(o, s * Q);
            store_rounded(o + 4, t * Q);
            store_rounded(o + 8, 1.0f * Q);
            vu_st32(o + 16, red);
            vu_st32(o + 20, green);
            vu_st32(o + 24, blue);
            vu_st32(o + 28, alpha);
            vufast::sti(o + 32, X, 16.0f);
            vufast::sti(o + 36, Y, 16.0f);
            vufast::sti(o + 40, Z, 16.0f);
            vu_st32(o + 44, flag | fog_word | (history ? 0x8000u : 0u));
        }
        const bool not_drawn = history != 0 || flag != 0;
        std::uint32_t *w = writer ? writer->where(not_drawn) : g_words + i * each;
        w = place(w, space, X, Y, Z, Q, s, t);
        *w = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
        g_cut[i] = static_cast<std::uint8_t>(not_drawn);
    }
    finish_tag(r, mem, count);
    if (check_on()) {
        check(r, mem, compiled, space, count, name);
        return;
    }
    if (writer) gs::strip_end(count);
    else if (space.draw) gs::strip_send(g_words, g_cut, count);
    vu::interpret(1, (r.vi[15] * 8u) & 16383u);
}
void highlight_coloured(Vu0Regs &r, std::uint8_t *mem) { highlight<true, true, false, true>(r, mem, "highlight_coloured"); }
void highlight_own(Vu0Regs &r, std::uint8_t *mem) { highlight<false, false, true, false>(r, mem, "highlight_own"); }
// (program 94B0C10FBCFFEC25: ambient and lights, the weights times 4, nothing of the vertex's own colour)
void highlight_plain(Vu0Regs &r, std::uint8_t *mem) { highlight<false, true, false, false>(r, mem, "highlight_plain"); }

// Shaders that are the compiled programs still when they run as programs; their models' parts are taken from VIF1's
// stream below (part_hook), which knows a shader by its function:
//   lit_cull       6860730821E82213: lit_fog, and coloured_fog's test of which way a triangle turns
//   highlight_cull 69F78DB3F894BE32: highlight_plain with that test
//   lit_env        90FEAC8AD7D4A5EE: lit as lit_fog with the colour held to 128; the texture's coordinates are not the
//                  vertex's but made from its normal n: m = q8 n.x + q9 n.y + q10 n.z (quadwords 8 to 10),
//                  u = 0.5 + 0.5 m.x, v = 0.5 - 0.5 m.y
//   lit_env_cull   5EA8A4A853FD9660: lit_env with the test
//   flat_fog       4FE94F3D41077A5D: every vertex 128, 128, 128 and the material's alpha, with the test
// The program that copies a picture as a grid of sprites, once a frame (the frame drawn before, onto the lines of
// the field that is shown): for every tile of 64 pixels by `step y` a sprite and, blended over it, the same sprite of
// the source one line down. Its numbers lie at TOP: where the grid starts on the target and in the source, a tile's
// step on the target and in the source, the columns and the rows. The game cuts the copy into tiles for the GS's
// texture cache; the tiles lie edge to edge and take the source at one scale, so the whole grid is two sprites,
// which is what goes to the GS here: 280 pairs of sprites with a set-up each cost GX 1.9 ms a frame. (A grid whose
// tiles are not 64 wide in both, or T5_COPY=0: the program itself.)
void screen_copy(Vu0Regs &r, std::uint8_t *mem) {
    static const bool usual = ps2::os::env("T5_COPY") == "0" || ps2::os::env("T5_HEAD") == "kick" || !ps2::os::env("PS2_TRACE_KICK").empty();
    const std::uint32_t top = vu::top();
    const float x0 = ldf(quad(mem, top)), y0 = ldf(quad(mem, top) + 4), u0 = ldf(quad(mem, top + 1u)), v0 = ldf(quad(mem, top + 1u) + 4);
    const float sx = ldf(quad(mem, top + 2u)), sy = ldf(quad(mem, top + 2u) + 4), ux = ldf(quad(mem, top + 3u)), uy = ldf(quad(mem, top + 3u) + 4);
    const std::uint32_t columns = ld16(quad(mem, top + 4u)), rows = ld16(quad(mem, top + 4u) + 4);
    const auto inside = [](float v) { return v >= 0.0f && v <= 1000.0f; };
    if (usual || sx != 64.0f || ux != 64.0f || !(sy > 0.0f) || !(uy > 0.0f) || !inside(sy) || !inside(uy) || !inside(x0) || !inside(y0) || !inside(u0) ||
        !inside(v0) || columns < 1 || columns > 15 || rows < 1 || rows > 512 || y0 + sy * static_cast<float>(rows) > 2000.0f ||
        v0 + uy * static_cast<float>(rows) > 1000.0f || u0 + 64.0f * static_cast<float>(columns) > 1023.0f) {
        vu::native_fallback()(r, mem);
        return;
    }
    // (the program turns its two packet buffers once as it starts and once a packet: each column's rows go eight a packet)
    if ((1u + columns * ((rows + 7u) / 8u)) & 1u) {
        const std::uint32_t a = ld16(quad(mem, 55) + 12), b = ld16(quad(mem, 56) + 12);
        vu_st32(quad(mem, 55) + 12, b);
        vu_st32(quad(mem, 56) + 12, a);
    }
    const float across = 64.0f * static_cast<float>(columns - 1u) + 63.5f;
    const auto fixed = [](float v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(v * 16.0f)); };
    const std::uint64_t from = (fixed(x0) & 0xFFFFu) | ((fixed(y0) & 0xFFFFu) << 16);
    const std::uint64_t to = (fixed(x0 + across) & 0xFFFFu) | ((fixed(y0 + sy * static_cast<float>(rows)) & 0xFFFFu) << 16);
    for (int pass = 0; pass < 2; ++pass) {
        const float down = static_cast<float>(pass);
        gs::write(0x00, pass ? 342u : 278u);
        gs::write(0x03, (fixed(u0) & 0x3FFFu) | ((fixed(v0 + down) & 0x3FFFu) << 16));
        gs::write(0x05, from);
        gs::write(0x03, (fixed(u0 + across) & 0x3FFFu) | ((fixed(v0 + uy * static_cast<float>(rows) + down) & 0x3FFFu) << 16));
        gs::write(0x05, to);
    }
}

void lit_cull(Vu0Regs &r, std::uint8_t *mem) { vu::native_fallback()(r, mem); }
void highlight_cull(Vu0Regs &r, std::uint8_t *mem) { vu::native_fallback()(r, mem); }
void lit_env(Vu0Regs &r, std::uint8_t *mem) { vu::native_fallback()(r, mem); }
void lit_env_cull(Vu0Regs &r, std::uint8_t *mem) { vu::native_fallback()(r, mem); }
void flat_fog(Vu0Regs &r, std::uint8_t *mem) { vu::native_fallback()(r, mem); }

// ---- the kernel ---------------------------------------------------------------------------------------------------------------
// What a model's MSCAL 0 runs (0x0000 to 0x0110): it calls up to two routines the packet names (quadword 49's y: the
// skinning; quadword 50's y: the one at 0x13E8), then the shader (quadword 49's x) with VI2 = the output packet
// (quadword 55's w), and swaps the two output packets (55.w and 56.w) before it ends. As a compiled program each call
// is a way out to the dispatcher and each return another program found and entered: six of them for every model part.
// Here it is one function that calls the routines' programs itself. Anything else than the plain way (the routines
// all there as compiled programs) is left to the compiled kernel. Quadword 57's w and z both set ask for a further
// pass at 0x00C0, the game's clipping, which goes on in the game's code.
// The sprite shader, program 148240D140C70B03 (effects, 44 a frame of a fight): one rectangle. Its list brings a
// centre (x, y, z), a colour, a size and a scale, the sine of its turn and the cosine's sign, the texture's corner and
// extent with their scale (integers of 15 fraction bits), and the four corners' places in the rectangle; the program
// makes four vertices of that where the list lay, and then puts them through the matrix as every shader does, but
// for two things: x and y are not divided by w (only the depth is), and a triangle is not drawn when one of the three
// vertices up to the one before the strip's last lies off the drawing area (the last one's own place is not asked).
// T5_SPRITES=0: the program itself.
// (the four vertices, into g_words and g_cut. `in`: the list's twelve quadwords, a lane as a number (f) or as a word (w).
// mx, my, mz, m: the matrix's columns. True: the list asks for the matrix's last column moved by half a step, which
// `m` then is.)
template <class In>
bool sprite_strip(const In &in, const Vec4 &mx, const Vec4 &my, const Vec4 &mz, Vec4 &m, Real far, float material_alpha, const gs::StripSpace &space) {
    // the rectangle's two sides as the turn lays them
    const Real sine = in.f(4, 1);
    const Real cosine = Real(in.f(4, 0)) * vufast::sqrt_abs(Real(1.0f) - sine * sine);
    const Real wide = Real(in.f(3, 0)) * in.f(5, 0), high = Real(in.f(3, 1)) * in.f(5, 1);
    const Real ax = cosine * wide, ay = sine * wide, bx = (Real(0.0f) - sine) * high, by = (Real(0.0f) + cosine) * high;
    const Real cx = in.f(0, 0), cy = in.f(0, 1), cz = in.f(0, 2);
    // the colour, as integers; the alpha an integer again after the material's
    const std::uint32_t red = vufast::ftoi_word(Real(in.f(1, 0)) * 128.0f, 1.0f), green = vufast::ftoi_word(Real(in.f(1, 1)) * 128.0f, 1.0f);
    const std::uint32_t blue = vufast::ftoi_word(Real(in.f(1, 2)) * 128.0f, 1.0f), own = vufast::ftoi_word(Real(in.f(1, 3)) * 128.0f, 1.0f);
    const std::uint32_t alpha = vufast::ftoi_word(Real(static_cast<float>(static_cast<std::int32_t>(own))) * material_alpha, 1.0f);
    const std::uint32_t colour = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
    // the texture's two corners
    const Real us = Real(static_cast<float>(static_cast<std::int32_t>(in.w(6, 0)))) * 3.0517578125e-05f;
    const Real vs = Real(static_cast<float>(static_cast<std::int32_t>(in.w(6, 1)))) * 3.0517578125e-05f;
    const Real u0 = Real(in.f(2, 0)) * us, v0 = Real(in.f(2, 1)) * vs;
    const Real u1 = (Real(in.f(2, 0)) + in.f(3, 0)) * us, v1 = (Real(in.f(2, 1)) + in.f(3, 1)) * vs;
    const Real s[4] = {u0, u1, u0, u1}, t[4] = {v0, v0, v1, v1};
    const bool moved = (in.w(7, 1) & 0xFFFFu) != 0;
    if (moved) {
        m.x = (mx.x * Real(-0.5f) + my.x * Real(-0.5f)) + m.x;
        m.y = (mx.y * Real(-0.5f) + my.y * Real(-0.5f)) + m.y;
        m.z = (mx.z * Real(-0.5f) + my.z * Real(-0.5f)) + m.z;
        m.w = (mx.w * Real(-0.5f) + my.w * Real(-0.5f)) + m.w;
    }
    const std::uint32_t each = space.textured ? 7u : 4u;
    bool off[4];
    for (std::uint32_t i = 0; i < 4; ++i) {
        // (the corners: quadwords 8 to 11 of the list)
        const Real ox = in.f(8 + i, 0), oy = in.f(8 + i, 1);
        const Real x = (ax * ox + bx * oy) + cx, y = (ay * ox + by * oy) + cy;
        const Real X = ((Real(m.x) + mx.x * x) + my.x * y) + mz.x * cz, Y = ((Real(m.y) + mx.y * x) + my.y * y) + mz.y * cz;
        const Real Zw = ((Real(m.z) + mx.z * x) + my.z * y) + mz.z * cz, W = ((Real(m.w) + mx.w * x) + my.w * y) + mz.w * cz;
        const Real Z = smaller(Zw * vufast::div(Real(1.0f), W), far);
        const Real dx = X - 2048.0f, dy = Y - 2048.0f;
        off[i] = dx > 2048.0f || dx < -2048.0f || dy > 2048.0f || dy < -2048.0f;
        // (a strip's first two vertices end no triangle; the third and the fourth by the places of the first three)
        g_cut[i] = static_cast<std::uint8_t>(i < 2 || off[0] || off[1] || off[2]);
        std::uint32_t *w = g_words + i * each;
        w = place(w, space, X, Y, Z, Real(1.0f), s[i], t[i]);
        *w = colour;
    }
    return moved;
}

void sprite(Vu0Regs &r, std::uint8_t *mem) {
    const vu::ProgramFn compiled = vu::native_fallback();
    static const bool usual = ps2::os::env("T5_SPRITES") == "0";
    const std::uint32_t top = r.vi[1];
    const std::uint8_t *const material = quad(mem, 48);
    const std::uint32_t tag_y = vu_ld32(material + 4), tag_z = vu_ld32(material + 8);
    gs::StripSpace space;
    if (usual || measure() || (top & 1023u) > 1011u || !strip_tag(tag_y, tag_z) || !gs::strip_backend() ||
        (!head_registers(r, mem, tag_y, tag_z, space) && !kick_head(r, mem, tag_y, tag_z, space))) {
        compiled(r, mem);
        return;
    }
    vufast::enter1(r);
    struct In {
        const std::uint8_t *at;
        Real f(std::uint32_t n, std::uint32_t lane) const { return ldf(at + n * 16u + lane * 4u); }
        std::uint32_t w(std::uint32_t n, std::uint32_t lane) const { return vu_ld32(at + n * 16u + lane * 4u); }
    };
    Vec4 m = reg(r, 31);
    const bool moved = sprite_strip(In{quad(mem, top)}, reg(r, 28), reg(r, 29), reg(r, 30), m, ldf(quad(mem, 24) + 12), ldf(material + 12), space);
    finish_tag(r, mem, 4);
    if (check_on()) {
        check(r, mem, compiled, space, 4, "sprite");
        return;
    }
    // (the matrix's last column stays moved, as the program leaves it)
    if (moved) {
        vufast::out1(r, 31, 0, m.x);
        vufast::out1(r, 31, 1, m.y);
        vufast::out1(r, 31, 2, m.z);
        vufast::out1(r, 31, 3, m.w);
    }
    if (space.draw) gs::strip_send(g_words, g_cut, 4);
    vu::interpret(1, (r.vi[15] * 8u) & 16383u);
}

void kernel(Vu0Regs &r, std::uint8_t *mem) {
    const vu::ProgramFn compiled = vu::native_fallback();
    const std::uint32_t first = ld16(quad(mem, 49) + 4), second = ld16(quad(mem, 50) + 4), shader = ld16(quad(mem, 49));
    if ((first && !vu::has_program(first * 8u)) || (second && !vu::has_program(0x13E8u)) || !vu::has_program(shader * 8u)) {
        compiled(r, mem);
        return;
    }
    const std::uint16_t top = static_cast<std::uint16_t>(vu::top());
    r.vi[2] = static_cast<std::uint16_t>(first);
    if (first) {
        r.vi[15] = 0x0030u / 8u;
        r.vi[1] = static_cast<std::uint16_t>(top + 1u);
        if (!vu::call_program(first * 8u, 0x0030u)) return;
    }
    r.vi[2] = static_cast<std::uint16_t>(second);
    if (second) {
        r.vi[15] = 0x0060u / 8u;
        r.vi[1] = static_cast<std::uint16_t>(top + 1u);
        if (!vu::call_program(0x13E8u, 0x0060u)) return;
    }
    r.vi[3] = static_cast<std::uint16_t>(shader);
    r.vi[2] = static_cast<std::uint16_t>(ld16(quad(mem, 55) + 12));
    r.vi[15] = 0x0080u / 8u;
    r.vi[1] = top;
    if (!vu::call_program(shader * 8u, 0x0080u)) return;
    r.vi[6] = static_cast<std::uint16_t>(ld16(quad(mem, 57) + 12));
    r.vi[7] = static_cast<std::uint16_t>(ld16(quad(mem, 57) + 8));
    r.vi[3] = static_cast<std::uint16_t>(ld16(quad(mem, 58) + 4));
    r.vi[14] = static_cast<std::uint16_t>(ld16(quad(mem, 56) + 12));
    if (r.vi[6] != 0) {
        r.vi[2] = static_cast<std::uint16_t>(ld16(quad(mem, 55) + 12));
        if (r.vi[7] != 0) {
            // (the further pass, which cuts the triangles that reach out of what the GS can draw from the vertices
            // the shader left in its packet: on from there in the game's code)
            r.vi[1] = top;
            vu::interpret(1, 0x00C0u);
            return;
        }
    }
    // the two output packets change places, and the program ends
    const std::uint32_t one = ld16(quad(mem, 55) + 12), other = ld16(quad(mem, 56) + 12);
    vu_st32(quad(mem, 56) + 12, one);
    vu_st32(quad(mem, 55) + 12, other);
    r.vi[1] = static_cast<std::uint16_t>(one);
    r.vi[2] = static_cast<std::uint16_t>(other);
    r.tpc = 0x0118u;
}

// ---- a model's setup -----------------------------------------------------------------------------------------------------
// Before a model's parts the game starts VU1 at 0x0128 with a list of commands where the VIF unpacked it (TOP): each
// command's first word names a routine (its address / 8), which takes the command's quadwords, moves VI1 on and
// comes back; the last one, 0x0AE0, makes a packet of ten GS registers at the output buffer, kicks it and ends the
// program. As compiled programs that is a dozen ways out to the dispatcher and back for every model, 316 models a
// frame, and a kick through the GIF. Here the list is walked in one function, the routines are the copies and the
// few sums they are, and the registers go to the GS by their addresses. What the routines leave in the registers
// VF1 to VF16 and in VI3 to VI5 for themselves is not made (nothing loads it; the shaders and the kernel load what
// they use). A routine that is not one of these, or one of 0x0AE0's two ways no model of a fight takes, goes on in
// the game's own code from where the list stands. T5_SETUP=0: the compiled program.
// (L[n] below: the command's quadword n; M[n]: quadword n of the memory.)

inline void copy_lanes(std::uint8_t *to, const std::uint8_t *from, unsigned first, unsigned last) {
    for (unsigned k = first; k <= last; ++k) vu_st32(to + k * 4u, vu_ld32(from + k * 4u));
}
// (a register gets a quadword's lanes as the numbers they are)
inline void load_lanes(Vu0Regs &r, unsigned reg, const std::uint8_t *from, unsigned first, unsigned last) {
    for (unsigned k = first; k <= last; ++k) vufast::out1(r, reg, k, ldf(from + k * 4u));
}
inline void store_lanes(Vu0Regs &r, unsigned reg, std::uint8_t *to, unsigned first, unsigned last) {
    for (unsigned k = first; k <= last; ++k) vufast::stfa(to + k * 4u, vufast::in1(r, reg, k));
}
inline std::uint32_t sign16(std::uint32_t v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(v))); }

// T5_BONE_INVERSES=1: a list read from the tags gets the rows of its bones' inverses too (see 0x0E60 below).
const bool g_bone_inverses = ps2::os::env("T5_BONE_INVERSES") == "1";
// `first`: where the list starts (VU1's TOP). `list`: the list's quadwords where they are not in the memory there (a
// list read from the DMA's tags, body_hook below: nothing has unpacked it), as the memory would hold them.
void setup_run(Vu0Regs &r, std::uint8_t *mem, const std::uint32_t first, const std::uint8_t *const list) {
    static const bool kicked = ps2::os::env("T5_SETUP") == "kick" || !ps2::os::env("PS2_TRACE_KICK").empty();
    vufast::enter1(r);
    const auto M = [&](std::uint32_t n) { return quad(mem, n); };
    // (a quadword of the list)
    const auto Q = [&](std::uint32_t n) -> const std::uint8_t * { return list ? list + (n - first) * 16u : quad(mem, n); };
    // 0x0128: the tag a shader's vertices go under, two marks cleared, the output buffer
    vu_st32(M(48) + 12, 0x3F800000u);
    vu_st32(M(57) + 12, 0u);
    vu_st32(M(50) + 4, 0u);
    r.vi[2] = static_cast<std::uint16_t>(ld16(M(55) + 12));
    vu_st32(M(48) + 4, 0x30000000u);
    vu_st32(M(48) + 8, 0x00000412u);
    std::uint32_t at = first;
    for (;;) {
        const std::uint8_t *const l0 = Q(at);
        const auto L = [&](std::uint32_t n) { return Q(at + n); };
        const std::uint32_t routine = ld16(l0) * 8u;
        switch (routine) {
        case 0x0190:  // the matrix to the screen, and the depths' ends
            for (unsigned i = 0; i < 4; ++i) {
                load_lanes(r, 28 + i, L(1 + i), 0, 3);
                copy_lanes(M(i), L(1 + i), 0, 3);
            }
            copy_lanes(M(24), l0, 1, 3);
            at += 5;
            break;
        case 0x01F0:  // a second matrix
            for (unsigned i = 0; i < 4; ++i) {
                load_lanes(r, 17 + i, L(1 + i), 0, 3);
                copy_lanes(M(12 + i), L(1 + i), 0, 3);
            }
            at += 5;
            break;
        case 0x0240: case 0x0250: case 0x02A8: case 0x02B8: {  // four quadwords to a place (0x02B8 marks the model as one to clip)
            const std::uint32_t to = routine == 0x0240 ? 4u : routine == 0x0250 ? 8u : routine == 0x02A8 ? 16u : 20u;
            if (routine == 0x02B8) {
                vu_st32(M(57) + 12, at & 0xFFFFu);
                vu_st32(M(57) + 8, at & 0xFFFFu);
            }
            for (unsigned i = 0; i < 4; ++i) copy_lanes(M(to + i), L(1 + i), 0, 3);
            at += 5;
            break;
        }
        case 0x02D8:  // the eye's place (54)
            copy_lanes(M(54), L(1), 0, 2);
            at += 2;
            break;
        case 0x1090: {
            // quadwords 4 to 7 and the eye's place (54) turned by the list's three rows: each c = a.x r1 + a.y r2 +
            // a.z r3 + (0, 0, 0, a.w) (the angular reflection map's matrix and eye, t5::ShaderSt::Angular4)
            const Vec4 r1 = load4(L(1)), r2 = load4(L(2)), r3 = load4(L(3));
            static const std::uint8_t kTurned[5] = {7, 6, 5, 4, 54};
            for (const std::uint8_t q : kTurned) {
                const Vec4 a = load4(M(q));
                vufast::stfa(M(q), (r1.x * a.x + r2.x * a.y) + r3.x * a.z);
                vufast::stfa(M(q) + 4, (r1.y * a.x + r2.y * a.y) + r3.y * a.z);
                vufast::stfa(M(q) + 8, (r1.z * a.x + r2.z * a.y) + r3.z * a.z);
                vufast::stfa(M(q) + 12, ((r1.w * a.x + r2.w * a.y) + r3.w * a.z) + a.w);
            }
            at += 4;
            break;
        }
        case 0x02F8:
            copy_lanes(M(52), L(1), 0, 2);
            copy_lanes(M(53), L(2), 0, 2);
            at += 3;
            break;
        case 0x0328:  // the lights: three colours, four more, the ambient, three rows, three more
            for (unsigned i = 0; i < 3; ++i) load_lanes(r, 24 + i, L(1 + i), 0, 2);
            for (unsigned i = 0; i < 7; ++i) copy_lanes(M(32 + i), L(1 + i), 0, 2);
            load_lanes(r, 27, L(8), 0, 2);
            copy_lanes(M(31), L(8), 0, 2);
            for (unsigned i = 0; i < 3; ++i) load_lanes(r, 21 + i, L(9 + i), 0, 3);
            for (unsigned i = 0; i < 6; ++i) copy_lanes(M(25 + i), L(9 + i), 0, 3);
            vu_st32(M(31) + 12, 0u);
            at += 15;
            break;
        case 0x0430:  // the highlight's colours
            vu_st32(M(40) + 12, 4u);
            for (unsigned i = 0; i < 7; ++i) copy_lanes(M(39 + i), L(1 + i), 0, 2);
            at += 8;
            break;
        case 0x0570: {  // the material: the lights' colours times its own, where they stand
            const Real own = Real(ldf(M(48) + 12)) * ldf(l0 + 8);
            for (unsigned k = 0; k < 3; ++k) vufast::out1(r, 27, k, vufast::in1(r, 27, k) * ldf(L(1) + k * 4u));
            store_lanes(r, 27, M(31), 0, 2);
            vufast::stfa(M(48) + 12, own);
            for (unsigned i = 0; i < 3; ++i) {
                for (unsigned k = 0; k < 3; ++k) vufast::out1(r, 24 + i, k, vufast::in1(r, 24 + i, k) * ldf(L(2) + k * 4u));
                store_lanes(r, 24 + i, M(32 + i), 0, 2);
            }
            for (unsigned i = 0; i < 4; ++i)
                for (unsigned k = 0; k < 3; ++k) vufast::stfa(M(35 + i) + k * 4u, Real(ldf(M(35 + i) + k * 4u)) * ldf(L(2) + k * 4u));
            const std::uint32_t squares = ld16(l0 + 4);
            for (unsigned i = 0; i < 7; ++i)
                for (unsigned k = 0; k < 3; ++k) vufast::stfa(M(39 + i) + k * 4u, Real(ldf(M(39 + i) + k * 4u)) * ldf(L(3) + k * 4u));
            vu_st32(M(40) + 12, squares);
            at += 4;
            break;
        }
        case 0x06A8:
            for (unsigned i = 0; i < 4; ++i) copy_lanes(M(32 + i), L(1 + i), 0, 3);
            copy_lanes(M(48), l0, 3, 3);
            load_lanes(r, 21, L(5), 0, 3);
            vufast::out1(r, 22, 0, Real(0.0f) + ldf(L(5) + 4));
            vufast::out1(r, 23, 0, Real(0.0f) + ldf(L(5) + 8));
            for (unsigned i = 0; i < 3; ++i) store_lanes(r, 21 + i, M(25 + i), 0, 3);
            at += 6;
            break;
        case 0x0728:
            copy_lanes(M(48), l0, 3, 3);
            at += 1;
            break;
        case 0x13C0:  // two numbers in 1/32768ths (ITOF15) to quadword 27's x and y (the story stage's models)
            for (unsigned k = 0; k < 2; ++k) vufast::stfa(M(27) + 4 * k, static_cast<float>(static_cast<std::int32_t>(vu_ld32(L(1) + 4 * k))) * (1.0f / 32768.0f));
            at += 2;
            break;
        case 0x0760:  // the model's programs and flags
            copy_lanes(M(49), L(1), 0, 3);
            copy_lanes(M(58), l0, 1, 3);
            at += 2;
            break;
        case 0x0D90:  // the fog's numbers
            vufast::out1(r, 24, 3, Real(0.0f) + ldf(L(1)));
            vufast::out1(r, 25, 3, Real(0.0f) + ldf(L(1) + 4));
            vufast::out1(r, 26, 3, Real(0.0f) + ldf(L(1) + 8));
            vufast::out1(r, 27, 3, Real(0.0f) + ldf(L(1) + 12));
            copy_lanes(M(46), L(1), 0, 3);
            copy_lanes(M(47), L(2), 0, 3);
            at += 3;
            break;
        case 0x0E60: {  // the bones: each one's four columns, and the rows of its inverse (cross products by the determinant)
            const std::uint32_t bones = ld16(l0 + 4);
            ++at;
            for (std::uint32_t i = 0; i < bones; ++i, at += 4) {
                const std::uint8_t *const a = Q(at), *const b = Q(at + 1), *const c = Q(at + 2);
                const std::uint32_t slot = 936u + 7u * i;
                const Real ax = ldf(a), ay = ldf(a + 4), az = ldf(a + 8), bx = ldf(b), by = ldf(b + 4), bz = ldf(b + 8), cx = ldf(c), cy = ldf(c + 4), cz = ldf(c + 8);
                // (the columns are read before they are written: a list that lies where the bones go is not expected,
                // and the program reads a matrix's columns first too)
                for (unsigned k = 0; k < 4; ++k) copy_lanes(M(slot + k), Q(at + k), 0, 3);
                // (the inverse's rows are the skinning program's, for the normals: a list read from the tags is
                // skinned by part_hook, which turns the normals by the bone's own columns)
                if (list && !g_bone_inverses) continue;
                const Real abx = ay * bz - by * az, aby = az * bx - bz * ax, abz = ax * by - bx * ay;
                const Real bcx = by * cz - cy * bz, bcy = bz * cx - cz * bx, bcz = bx * cy - cx * by;
                const Real cax = cy * az - ay * cz, cay = cz * ax - az * cx, caz = cx * ay - ax * cy;
                const Real det = (ax * bcx + bx * cax) + cx * abx;
                const Real q = vufast::div(Real(1.0f), det);
                vufast::stfa(M(slot + 4), bcx * q), vufast::stfa(M(slot + 4) + 4, bcy * q), vufast::stfa(M(slot + 4) + 8, bcz * q);
                vufast::stfa(M(slot + 5), cax * q), vufast::stfa(M(slot + 5) + 4, cay * q), vufast::stfa(M(slot + 5) + 8, caz * q);
                vufast::stfa(M(slot + 6), abx * q), vufast::stfa(M(slot + 6) + 4, aby * q), vufast::stfa(M(slot + 6) + 8, abz * q);
            }
            break;
        }
        case 0x1170:  // the texture's scroll
            copy_lanes(M(50), l0, 1, 3);
            copy_lanes(M(51), L(1), 0, 1);
            at += 2;
            break;
        case 0x0AE0: {
            // (its two ways that no model of a fight takes: the frame's mask from quadword 49, TEST made anew)
            if (vu_ld32(M(49) + 8) != 0 || ld16(M(55) + 8) != 0) goto games_own;
            // the depth's bias
            const Real n = Real(0.0f) - ldf(L(5));
            const Real nearest = smaller(Real(ldf(L(7))), Real(ldf(M(24) + 8)) + n);
            const Real k = n * vufast::div(Real(1.0f), nearest - 1.0f) + 1.0f;
            vufast::out1(r, 31, 2, k * vufast::in1(r, 31, 2));
            const Real z23 = k * ldf(M(23) + 8);
            vu_st32(M(48), vu_ld32(L(6)));
            store_lanes(r, 31, M(3), 0, 3);
            vufast::stfa(M(23) + 8, z23);
            // the packet: a tag for three registers, PRIM, TEX0_1 and TEX2_1; a tag for seven, CLAMP_1, TEX1_1,
            // ALPHA_1, TEST_1, FOGCOL, FRAME_1 and ZBUF_1
            const std::uint32_t buffer = r.vi[2];
            const auto P = [&](std::uint32_t n) { return quad(mem, buffer + n); };
            const auto words = [&](std::uint32_t n, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
                vu_st32(P(n), x);
                vu_st32(P(n) + 4, y);
                vu_st32(P(n) + 8, z);
            };
            const std::uint32_t mask = ld16(L(1) + 4), tex0_high = sign16((ld16(L(8) + 4) & mask) | (mask & 24u));
            const std::uint32_t alpha_low = vu_ld32(L(2)), fog = (alpha_low & 0xFFFFu) == 0x44u || (alpha_low & 0xFFFFu) == 1u ? vu_ld32(M(47)) : 0u;
            const std::uint32_t depth_mask = sign16(ld16(M(49) + 12) | ld16(M(55) + 8) | ld16(l0 + 4));
            words(0, 3u, 0x10000000u, 0xEu);
            vu_st32(P(0) + 12, 0u);
            words(1, vu_ld32(L(6)), 0u, 0u);
            words(2, vu_ld32(L(8)), tex0_high, 0x4B000006u);
            words(3, vu_ld32(L(8)), vu_ld32(L(8) + 4), 0x4B000016u);
            words(4, 0x8007u, 0x10000000u, 0xEu);
            vu_st32(P(4) + 12, 0u);
            words(5, vu_ld32(L(3)), vu_ld32(L(3) + 4), 0x4B000008u);
            words(6, vu_ld32(L(4)), vu_ld32(L(4) + 4), 0x4B000014u);
            words(7, alpha_low, vu_ld32(L(2) + 4), 0x4B000042u);
            words(8, vu_ld32(L(1)), 0u, 0x4B000047u);
            vu_st32(P(9), fog);
            vu_st32(P(9) + 8, 0x0000003Du);
            words(10, vu_ld32(M(55)), vu_ld32(L(5) + 4), 0x4B00004Cu);
            words(11, vu_ld32(M(55) + 4), depth_mask, 0x4B00004Eu);
            if (kicked || (buffer & 1023u) > 1012u) {
                vu::kick(1, buffer);
            } else {
                // (as the GIF takes them: each register's data from its quadword's first two words, its address from
                // the third's low byte)
                gs::g_state.q = 1.0f;
                for (std::uint32_t i = 1; i < 12; ++i) {
                    if (i == 4) continue;
                    gs::write(vu_ld32(P(i) + 8) & 0xFFu, vu_ld32(P(i)) | (static_cast<std::uint64_t>(vu_ld32(P(i) + 4)) << 32));
                }
            }
            // the two output buffers change places, and the other one gets the head the parts send before their vertices
            const std::uint32_t one = ld16(M(55) + 12), other = ld16(M(56) + 12);
            vu_st32(M(56) + 12, one);
            vu_st32(M(55) + 12, other);
            copy_lanes(quad(mem, other), P(0), 0, 2);
            copy_lanes(quad(mem, other + 2u), P(2), 0, 2);
            copy_lanes(quad(mem, other + 3u), P(3), 0, 2);
            copy_lanes(quad(mem, other + 1u), P(1), 0, 2);
            r.vi[1] = static_cast<std::uint16_t>(at);
            r.vi[3] = static_cast<std::uint16_t>(other);
            r.vi[4] = static_cast<std::uint16_t>(one);
            r.vi[5] = 68;
            r.vi[15] = 0x30;
            r.tpc = 0x0D88u;
            return;
        }
        default:
        games_own:
            // (the game's own code from here: the routine as the loop at 0x0170 would call it, the rest of the list after it)
            // (a list that is not in the memory is one body_hook looked through first: it has none of these. Should
            // one come all the same, the game's code finds the rest of the list where an UNPACK would have put it.)
            // (as much of it as a list read from tags or from a record can be: 128 quadwords, Body::list)
            if (list)
                for (std::uint32_t n = at; n < at + 64u && n - first < 128u; ++n) std::memcpy(quad(mem, n), Q(n), 16);
            r.vi[1] = static_cast<std::uint16_t>(at);
            r.vi[3] = static_cast<std::uint16_t>(routine / 8u);
            r.vi[15] = 0x30;
            vu::interpret(1, routine & 16383u);
            return;
        }
    }
}

void setup(Vu0Regs &r, std::uint8_t *mem) {
    const vu::ProgramFn compiled = vu::native_fallback();
    static const bool off = ps2::os::env("T5_SETUP") == "0";
    if (off || check_on()) {
        compiled(r, mem);
        return;
    }
    setup_run(r, mem, vu::top() & 0xFFFFu, nullptr);
}

// ---- a model's part straight from VIF1's stream ---------------------------------------------------------------------------
// Every part of a model comes down VIF1 as one run of commands, the same every frame, out of the model's data:
//   STCYCL 5/1, the header word to TOPS + 0, STMASK 0x80 (a position's w from the COL register),
//   the positions (three floats each) to TOPS + 1, [the normals to + 2], [the colours, four bytes each, to + 3],
//   the texture coordinates (two floats) to + 4, every fifth quadword;
//   [STCYCL 2/1, four bone weights and four bone indices a vertex to TOPS + 204 and + 205;]
//   STCYCL 0/5, STMASK 0xFFFFFF7F and fills that put the ROW register's w, the no-draw flag, into the positions of the
//   vertices a strip starts with; STCYCL 1/1, STMASK 0, MSCAL 0 (the kernel above).
// Taken whole here (vif.hpp, Hook), nothing of it is unpacked into VU1's memory for a program to read back: the
// vertices go from the stream to the transform unit, and a part that no bone moves is kept as the list of GX's
// commands it became (gs.hpp, StripKept) and only called again, under the frame's matrix and lights, while its stream
// is the same. What is taken is what the shaders above would hand to the transform unit themselves; any other part
// goes the usual way, unpacked.

[[gnu::always_inline]] inline std::uint32_t le32(const std::uint32_t *p) {
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(*p);
#else
    return *p;
#endif
}
inline float le_float(const std::uint32_t *p) {
    const std::uint32_t bits = le32(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

struct Part {
    std::uint32_t words = 0, count = 0, header = 0;
    const std::uint32_t *positions = nullptr, *normals = nullptr, *colours = nullptr, *st = nullptr, *weights = nullptr, *bones = nullptr;
    std::uint32_t st_q = 3;  // the vertex's quadword the texture's coordinates are unpacked to (3, or 4 for some shaders)
    std::uint8_t flag[256];  // not 0: the vertex ends no triangle
};

// The part that starts at w[0], when it is all there and nothing but the commands above.
// `st_q`: the vertex's quadword the part's shader reads the texture's coordinates from (Kind::st_q): 3, or 4, which some
// streams unpack after quadword 3's, the shaders that read 4 not reading 3.
bool parse(const std::uint32_t *w, std::size_t n, Part &part, std::uint32_t st_q = 3) {
    std::size_t p = 0;
    // (NOPs fill the stream up to where data wants to lie)
    const auto command = [&]() -> std::uint32_t {
        while (p < n && (le32(w + p) >> 24) == 0) ++p;
        return p < n ? le32(w + p) : 0u;
    };
    const auto data = [&](std::uint32_t code, std::uint32_t mask, std::uint32_t each, const std::uint32_t *&at) -> bool {
        const std::uint32_t cmd = command();
        if ((cmd & mask) != code) return false;
        std::uint32_t num = (cmd >> 16) & 0xFFu;
        if (!num) num = 256;
        if (num != part.count || p + 1 + num * each > n) return false;
        at = w + p + 1;
        p += 1 + num * each;
        return true;
    };
    if (command() != 0x01000105u) return false;
    ++p;
    if (command() != 0x60018000u || p + 2 > n) return false;
    part.header = le32(w + p + 1);
    p += 2;
    if (command() != 0x20000000u || p + 2 > n || le32(w + p + 1) != 0x00000080u) return false;
    p += 2;
    {
        const std::uint32_t cmd = command();
        if ((cmd & 0xFF00FFFFu) != 0x78008001u) return false;
        part.count = (cmd >> 16) & 0xFFu;
        if (!part.count) part.count = 256;
        if ((part.header & 0xFFFFu) != part.count) return false;
    }
    if (!data(0x78008001u, 0xFF00FFFFu, 3, part.positions)) return false;
    part.normals = part.colours = part.weights = part.bones = nullptr;
    if ((command() & 0xFF00FFFFu) == 0x68008002u && !data(0x68008002u, 0xFF00FFFFu, 3, part.normals)) return false;
    if ((command() & 0xFF00FFFFu) == 0x6E00C003u && !data(0x6E00C003u, 0xFF00FFFFu, 1, part.colours)) return false;
    // (to the vertex's quadword 3, TOPS + 4; and to 4 behind it, or instead of it)
    const std::uint32_t *st3 = nullptr, *st4 = nullptr;
    if ((command() & 0xFF00FFFFu) == 0x64008004u && !data(0x64008004u, 0xFF00FFFFu, 2, st3)) return false;
    if ((command() & 0xFF00FFFFu) == 0x64008005u && !data(0x64008005u, 0xFF00FFFFu, 2, st4)) return false;
    part.st = st_q == 0u ? nullptr : st_q == 4u ? st4 : st3;
    part.st_q = st_q;
    if (!part.st && st_q != 0u) return false;
    if (command() == 0x01000102u) {
        ++p;
        if (!data(0x6C0080CCu, 0xFF00FFFFu, 4, part.weights) || !data(0x6E00C0CDu, 0xFF00FFFFu, 1, part.bones)) return false;
    }
    if (command() != 0x01000500u) return false;
    ++p;
    if (command() != 0x20000000u || p + 2 > n || le32(w + p + 1) != 0xFFFFFF7Fu) return false;
    p += 2;
    std::memset(part.flag, 0, part.count);
    for (;;) {
        const std::uint32_t cmd = command();
        if ((cmd & 0xFF008000u) != 0x70008000u) break;
        // (a fill of k quadwords from TOPS + a: the ROW register's w into every fifth of them, the first at a)
        const std::uint32_t at = cmd & 0x3FFu;
        std::uint32_t num = (cmd >> 16) & 0xFFu;
        if (!num) num = 256;
        if (at < 1 || (at - 1) % 5u != 0) return false;
        for (std::uint32_t v = (at - 1) / 5u, left = (num + 4u) / 5u; left; --left, ++v)
            if (v < part.count) part.flag[v] = 1;
        ++p;
    }
    if (command() != 0x01000101u) return false;
    ++p;
    if (command() != 0x20000000u || p + 2 > n || le32(w + p + 1) != 0u) return false;
    p += 2;
    if (command() != 0x14000000u) return false;
    part.words = static_cast<std::uint32_t>(p + 1);
    return true;
}

// The vertices of a part that bones move, as the skinning takes them: this head, then a record of 16 bytes a vertex,
// 32 for one that more than one bone moves or one bone by less than all of it (the routine at 0x1F80 stops at a
// weight of zero). A record, in the processor's order:
//   0  position x, y      int16, times 2^-(the part's position scale)
//   4  position z         int16; bone 0: its matrix's place in VU1's memory, bytes, uint16
//   8  normal x, y        int16, times 2^-(the part's normal scale)
//  12  normal z           int16; how many bones count, uint16: 0 for one of weight 1 (no more to the record)
//  16  weights 0 to 3     uint16 each, times 2^-15
//  24  bones 1 to 3, 0    uint16 each, as bone 0
// Each scale the most bits the part's largest number leaves (15 bits of it): a fight's 20000 vertices a frame were
// 52 bytes each, floats, and on the console the skinning waits for their lines more than it works: 16% of the frame.
// The head's scales are the console's GQRs as the loads take them (tekken5_vu1_wii.S, t5_skin_part).
struct SkinSource {
    std::uint32_t gqr_position, gqr_normal;  // (load type 7, int16; the scale in bits 24-29)
    std::uint16_t count;                     // (the records)
    std::uint16_t gx;                        // (not 0: a SkinGx at the end, below)
    std::uint32_t bytes;                     // (the bytes with this head, and the SkinGx)
};
static_assert(sizeof(SkinSource) == 16, "tekken5_vu1_wii.S's records follow it");
constexpr std::uint32_t kSkinGqrWeight = 0x0F050000u;  // (uint16 loads, scale 15)
inline const std::uint8_t *skin_records(const SkinSource *s) { return reinterpret_cast<const std::uint8_t *>(s + 1); }

// skingx: a part whose vertices that one bone moves by all of it (half of a fight's skinned vertices) go to GX's
// transform unit as the records hold them, each moved by its bone's matrix of the matrix palette (gs.hpp,
// strip_palette: GX's ten position matrices and their normal matrices, a byte each vertex brings choosing one), and
// only the others are skinned here every frame: their records are not read, nor their places and normals written, by
// the processor (on the console the skinning waits for those lines more than it works). The part's triangles go into
// two lists: those whose three vertices one bone each moves, of nine bones at most in the part (the palette's ten less
// the strip's own matrix), read their vertices from the records themselves, which GX reads as int16 arrays (a record
// of 16 bytes: the place's x, y and z, the bone, the normal's x, y and z; gs.hpp, strip_part_still); every other
// triangle reads the vertices skinned here into the frame's room, as before, through matrix 0. The records: the first
// list's vertices alone, then those of both lists (skinned here too, for the second: a seam's vertex is the same place
// either way but for the last bits of the sums), then the second list's alone; what follows them says where (SkinGx).
// T5_SKIN_GX=1 turns it on; off by default, every skinned part's vertices skinned here as before: on the console its
// first form was 0.4 ms a fight's frame slower (25.62 against 25.19 ms; 14556 vertices skinned here and 5417 by the
// palette a frame, against 20123), each part's palette, second list and arrays costing more than the half of its
// vertices it took from the processor. The keyed palette and the arrays' strides in part_again since are not measured.
constexpr std::uint32_t kPalette = 10;  // (GX's position matrices: WL_GX_DIRECT_MATRICES)
struct SkinGx {
    // the second list, when the part has both (the first is the Kept's list, whose shape it has)
    void *moved_at = nullptr;
    std::uint16_t moved_bytes = 0, moved_count = 0;
    std::uint16_t still = 0;              // the records the first list reads, from the first
    std::uint16_t first = 0, skinned = 0; // the records skinned here: from this one, so many
    std::uint16_t mask = 0;               // the matrices the first list's vertices use (bit k: matrix k, 1 to 9)
    // (the records' scales: a place's or a normal's integers times 2^-shift)
    std::int8_t position_shift = 0, normal_shift = 0;
    std::uint8_t bone[kPalette] = {};     // matrix k's bone as the stream names it (its matrix at quadword 936 + it)
    gs::StripKept moved(const gs::StripKept &first_list) const { return {moved_at, moved_bytes, moved_count, first_list.shape}; }
};
static_assert(sizeof(void *) != 4 || sizeof(SkinGx) == 28, "a part's SkinGx, as small as it can be");
inline SkinGx &skin_gx_of(const SkinSource *s) {
    return *reinterpret_cast<SkinGx *>(const_cast<std::uint8_t *>(reinterpret_cast<const std::uint8_t *>(s)) + s->bytes - sizeof(SkinGx));
}
bool skin_gx() {
    static const bool on = ps2::os::env("T5_SKIN_GX") == "1";
    return on;
}

#if defined(__wii__)
extern "C" const std::uint8_t *t5_skin_part(const std::uint8_t *records, float *out, const std::uint8_t *mem, unsigned count);
#endif

// The skinning of a whole part: every vertex's place and normal, six floats, to `out` (what skin() above does in
// VU1's memory for the shader to read back; here for the transform unit, which reads them as an array).
std::uint32_t g_skinned_vertices = 0, g_skinned_parts = 0;  // (the census: how much skinning a frame does)
std::uint32_t g_bone_lists = 0, g_bones_copied = 0, g_bone_lists_again = 0;  // (the census: the bones' copies to VU1's memory)
const std::uint8_t *g_bones_last = nullptr;
// (`skip`: the bytes of records before the first skinned, SkinGx's)
void skin_part(const SkinSource *source, float *out, const std::uint8_t *mem, std::uint32_t count, std::uint32_t skip = 0) {
    g_skinned_vertices += count;
    ++g_skinned_parts;
    const std::uint8_t *records = skin_records(source) + skip;
#if defined(__wii__)
    // (GQR1, 4 and 5 are this routine's alone: nothing else sets them, and none keeps them for it)
    __asm__ volatile("mtspr 913,%0\n\tmtspr 916,%1\n\tmtspr 917,%2" : : "r"(source->gqr_position), "r"(source->gqr_normal), "r"(kSkinGqrWeight));
    // (64 vertices at a time, the whole lines of their 1.5 KB of results made in the cache first, dcbz, so that the
    // stores do not read from memory the lines they write over: the console's misses are most of a fight's frame. A
    // line the results share with what lies before them, or with the next 64, is left as it is.)
    for (std::uint32_t done = 0; done < count;) {
        const std::uint32_t n = std::min<std::uint32_t>(64u, count - done);
        float *const to = out + done * 6u;
        const std::uintptr_t first = (reinterpret_cast<std::uintptr_t>(to) + 31u) & ~std::uintptr_t{31}, end = (reinterpret_cast<std::uintptr_t>(to + n * 6u)) & ~std::uintptr_t{31};
        for (std::uintptr_t line = first; line < end; line += 32u) __asm__ volatile("dcbz 0,%0" : : "r"(line) : "memory");
        // (Each line written back to memory as its last vertex is stored, a dcbf in the loop, was tried so that the
        // bus's writes would pass while the next vertices are worked out: the console's skinning grew by what the
        // part's own write-back lost, 10.4 to 11.4% against 5.2 to 4.2%. The bus is what both wait for.)
        records = t5_skin_part(records, to, mem, n);
        done += n;
    }
#else
    const auto scale = [](std::uint32_t gqr) {
        const int shift = static_cast<int>((gqr >> 24) & 63u);
        return std::ldexp(1.0f, -(shift >= 32 ? shift - 64 : shift));
    };
    const float ps = scale(source->gqr_position), ns = scale(source->gqr_normal);
    for (std::uint32_t i = 0; i < count; ++i, out += 6) {
        const std::int16_t *const h = reinterpret_cast<const std::int16_t *>(records);
        const std::uint16_t *const u = reinterpret_cast<const std::uint16_t *>(records);
        const float position[3] = {h[0] * ps, h[1] * ps, h[2] * ps}, normal[3] = {h[4] * ns, h[5] * ns, h[6] * ns};
        const std::uint32_t bones = u[7];
        float p[3] = {0, 0, 0}, n[3] = {0, 0, 0};
        for (std::uint32_t b = 0; b < (bones ? bones : 1u); ++b) {
            const std::uint8_t *const m = mem + (b == 0 ? u[3] : u[11 + b]);
            const float w = bones ? u[8 + b] * (1.0f / 32768.0f) : 1.0f;
            for (int k = 0; k < 3; ++k) {
                p[k] += ldf(m + k * 4) * (position[0] * w) + ldf(m + 16 + k * 4) * (position[1] * w) + ldf(m + 32 + k * 4) * (position[2] * w) + ldf(m + 48 + k * 4) * w;
                n[k] += ldf(m + k * 4) * (normal[0] * w) + ldf(m + 16 + k * 4) * (normal[1] * w) + ldf(m + 32 + k * 4) * (normal[2] * w);
            }
        }
        out[0] = p[0], out[1] = p[1], out[2] = p[2];
        out[3] = n[0], out[4] = n[1], out[5] = n[2];
        records += bones ? 32u : 16u;
    }
#endif
}

// The colours of a whole part under a highlight shader (highlight<> above: the same sums, without the vertex's way
// to the screen): from each vertex's normal, six floats on from `moved`, and its own colour, four floats of `tint`,
// to a word 0xRRGGBBAA, the highlight in its alpha.
#if defined(__wii__)
extern "C" void t5_highlight_ps(const float *moved, const float *tint, std::uint32_t *out, unsigned count, const float *constants);
#endif
template <bool Colours, bool Own>
void highlight_colours(std::uint8_t *mem, const float *moved, const float *tint, std::uint32_t *out, std::uint32_t count) {
#if defined(__wii__)
    // (in paired singles, tekken5_vu1_wii.S: half the instructions, and the bytes made by quantized stores)
    static const bool scalar = !ps2::os::env("T5_HIGHLIGHT_SCALAR").empty();
    if (!scalar) {
        union {
            float f[40];
            std::uint32_t w[40];
        } k;
        const auto pair = [&](int at, std::uint32_t q, std::uint32_t lane) { k.f[at] = ldf(quad(mem, q) + lane * 4u), k.f[at + 1] = ldf(quad(mem, q) + lane * 4u + 4u); };
        pair(0, 25, 0), pair(2, 26, 0), pair(4, 27, 0);       // the lights' rows: x y
        pair(6, 25, 2), pair(8, 26, 2), pair(10, 27, 2);      // z
        pair(12, 53, 0), pair(14, 53, 2);                     // h
        pair(16, 31, 0), pair(18, 31, 2);                     // ambient
        pair(20, 32, 0), pair(22, 32, 2), pair(24, 33, 0), pair(26, 33, 2), pair(28, 34, 0), pair(30, 34, 2);
        k.f[32] = ldf(quad(mem, 59) + 12), k.f[33] = ldf(quad(mem, 60) + 12), k.f[34] = ldf(quad(mem, 61) + 12), k.f[35] = 0.0f;
        k.f[36] = 0.0078125f, k.f[37] = 0.03125f;
        const std::int32_t squares = static_cast<std::int16_t>(ld16(quad(mem, 40) + 12));
        k.w[38] = squares > 0 ? static_cast<std::uint32_t>(squares) : 0u;
        k.w[39] = (Colours ? 1u : 0u) | (Own ? 2u : 0u);
        t5_highlight_ps(moved, tint, out, count, k.f);
        return;
    }
#endif
    const Vec4 l0 = load4(quad(mem, 25)), l1 = load4(quad(mem, 26)), l2 = load4(quad(mem, 27));
    const Vec4 ambient = load4(quad(mem, 31)), c0 = load4(quad(mem, 32)), c1 = load4(quad(mem, 33)), c2 = load4(quad(mem, 34));
    const Vec4 h = load4(quad(mem, 53));
    const Real s0 = ldf(quad(mem, 59) + 12), s1 = ldf(quad(mem, 60) + 12), s2 = ldf(quad(mem, 61) + 12);
    const std::int32_t squares = static_cast<std::int16_t>(ld16(quad(mem, 40) + 12));
    for (std::uint32_t i = 0; i < count; ++i, moved += 6, tint += 4) {
        const Real nx = moved[3], ny = moved[4], nz = moved[5];
        Real dx = l0.x * nx, dy = l0.y * nx, dz = l0.z * nx;
        dx = dx + l1.x * ny; dy = dy + l1.y * ny; dz = dz + l1.z * ny;
        dx = dx + l2.x * nz; dy = dy + l2.y * nz; dz = dz + l2.z * nz;
        dx = larger(dx, 0.0f); dy = larger(dy, 0.0f); dz = larger(dz, 0.0f);
        Real ux = h.x * nx, uy = h.y * ny, uz = h.z * nz;
        ux = ux + h.x * nx; uy = uy + h.y * ny; uz = uz + h.z * nz;
        const Real k = (ux + uy) + uz;
        const Real rx = nx * k - h.x, ry = ny * k - h.y, rz = nz * k - h.z;
        Real sx = l0.x * rx, sy = l0.y * rx, sz = l0.z * rx;
        sx = sx + l1.x * ry; sy = sy + l1.y * ry; sz = sz + l1.z * ry;
        sx = sx + l2.x * rz; sy = sy + l2.y * rz; sz = sz + l2.z * rz;
        sx = larger(sx, 0.0f); sy = larger(sy, 0.0f); sz = larger(sz, 0.0f);
        for (std::int32_t e = squares; e > 0; --e) sx = sx * sx, sy = sy * sy, sz = sz * sz;
        Real cr, cg, cb;
        if constexpr (Colours) {
            Real lr = c0.x * dx, lg = c0.y * dx, lb = c0.z * dx;
            lr = lr + c1.x * dy; lg = lg + c1.y * dy; lb = lb + c1.z * dy;
            lr = lr + c2.x * dz; lg = lg + c2.y * dz; lb = lb + c2.z * dz;
            cr = ambient.x + lr * (Real(tint[0]) * 0.0078125f);
            cg = ambient.y + lg * (Real(tint[1]) * 0.0078125f);
            cb = ambient.z + lb * (Real(tint[2]) * 0.0078125f);
        } else {
            cr = ambient.x + c0.x * dx; cg = ambient.y + c0.y * dx; cb = ambient.z + c0.z * dx;
            cr = cr + c1.x * dy; cg = cg + c1.y * dy; cb = cb + c1.z * dy;
            cr = cr + c2.x * dz; cg = cg + c2.y * dz; cb = cb + c2.z * dz;
        }
        if constexpr (Own) {
            const Real scale = Real(tint[3]) * 0.03125f;
            sx = sx * scale;
            sy = sy * scale;
            sz = sz * scale;
        }
        Real ca = s0 * sx;
        ca = ca + s1 * sy;
        ca = ca + s2 * sz;
        cr = smaller(cr, 255.0f); cg = smaller(cg, 255.0f); cb = smaller(cb, 255.0f); ca = smaller(ca, 255.0f);
        const std::uint32_t red = vufast::ftoi_word(cr, 1.0f), green = vufast::ftoi_word(cg, 1.0f), blue = vufast::ftoi_word(cb, 1.0f);
        const std::uint32_t alpha = vufast::ftoi_word(ca, 1.0f);
        out[i] = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | gs::strip_alpha(alpha & 0xFFu);
    }
}

// A part that was made into a list of its own, by where its stream lies and what it was made for.
// The skinning's vertices in a pool of MEM1 taken as the title starts (768 KB, a fight's two fighters' ~600 KB),
// malloc's heap after it is full: the heap's MEM1 is gone by the time a fight makes its parts, and the console reads a
// line of MEM1 in a third of MEM2's time (49 against 153 cycles); the skinning, which reads every one of its vertices'
// 52 bytes every frame, was 16% of a fight's frame waiting for them. 64-byte units in a bitmap, taken next-fit; a block's
// first 32 bytes hold its units.
struct SkinPool {
    static constexpr std::uint32_t kUnit = 64, kHead = 32;
    std::uint8_t *base = nullptr;
    std::uint32_t units = 0, cursor = 0, used = 0;
    std::uint32_t failed = ~0u;  // (the fewest units a take found no room for since the last give: as many or more fail at once)
    std::vector<std::uint32_t> bits;
    void init(std::size_t bytes) { init_at(std::aligned_alloc(64, bytes), bytes); }
    // (memory of its own, 64-byte aligned)
    void init_at(void *at, std::size_t bytes) {
        base = static_cast<std::uint8_t *>(at);
        if (!base) return;
        units = static_cast<std::uint32_t>(bytes / kUnit);
        bits.assign((units + 31u) / 32u, 0u);
    }
    bool is_set(std::uint32_t i) const { return (bits[i >> 5] >> (i & 31u)) & 1u; }
    void mark(std::uint32_t at, std::uint32_t n, bool on) {
        for (std::uint32_t i = at; i < at + n; ++i) {
            if (on) bits[i >> 5] |= 1u << (i & 31u);
            else bits[i >> 5] &= ~(1u << (i & 31u));
        }
    }
    // (`most`: the units looked at before giving up; all of them when not said. A nearly full pool was searched from
    // end to end, a bit at a time, for every list a frame made anew: a hundred thousand instructions a frame.)
    void *take(std::size_t bytes, std::uint32_t most = ~0u) {
        if (!base) return nullptr;
        const std::uint32_t n = static_cast<std::uint32_t>((bytes + kHead + kUnit - 1) / kUnit);
        if (n > units - used || n >= failed) return nullptr;
        std::uint32_t i = cursor < units ? cursor : 0, run = 0, start = i, looked = 0;
        const bool whole = most >= units + n;
        const std::uint32_t end = whole ? units + n : most;
        while (looked < end) {
            if (i == units) {
                i = 0;
                run = 0;
                start = 0;
            }
            // (a word all taken passed over at once)
            if ((i & 31u) == 0 && bits[i >> 5] == ~0u && i + 32 <= units) {
                i += 32, looked += 32, run = 0, start = i;
                continue;
            }
            if (is_set(i)) run = 0, start = i + 1;
            else if (++run == n) {
                mark(start, n, true);
                used += n;
                cursor = start + n;
                std::uint8_t *const p = base + static_cast<std::size_t>(start) * kUnit;
                std::memcpy(p, &n, 4);
                return p + kHead;
            }
            ++i, ++looked;
        }
        if (whole) failed = n;
        else cursor = i < units ? i : 0;  // (the next short look goes on from here)
        return nullptr;
    }
    bool owns(const void *q) const {
        const auto *const b = static_cast<const std::uint8_t *>(q);
        return base && q && b >= base + kHead && b < base + static_cast<std::size_t>(units) * kUnit;
    }
    // (false: not the pool's. Told by the pointer itself, which a block of the pool has kHead past a unit's start: a
    // block of malloc's right behind the pool, its pointer 32 bytes back inside the pool's last unit, was taken for the
    // pool's, its "units" read from malloc's own words, and the bits cleared past the bitmap's end: the console's
    // crash at a fight's end with the pool)
    bool give(void *q) {
        auto *const b = static_cast<std::uint8_t *>(q);
        if (!base || !q || b < base + kHead || b >= base + static_cast<std::size_t>(units) * kUnit) return false;
        const std::size_t off = static_cast<std::size_t>(b - base) - kHead;
        if (off % kUnit != 0) return false;
        const std::uint32_t start = static_cast<std::uint32_t>(off / kUnit);
        std::uint32_t n;
        std::memcpy(&n, base + off, 4);
        if (n == 0 || n > units - start || n > used) {
            std::fprintf(stderr, "[t5] the skinning's pool: a block of %u units at %u is not one it gave\n", n, start);
            return true;  // (its memory is the pool's: not malloc's to free)
        }
        mark(start, n, false);
        used -= n;
        failed = ~0u;
        return true;
    }
} g_skin_pool, g_skin_pool_late;
std::uint32_t g_skin_fallbacks = 0;  // (vertices that went to malloc's heap: the pools full)
// (the pool taken at the start, then the MEM1 that malloc stranded when its heap went on in MEM2, once it has:
// ps2wii::take_stranded_mem1, most of a megabyte in a fight)
// (a block of the pools, nullptr when they are full)
void *pool_take(std::size_t bytes, std::uint32_t most = ~0u) {
    if (void *const p = g_skin_pool.take(bytes, most)) return p;
    if (!g_skin_pool_late.base) {
        unsigned long stranded = 0;
        if (void *const at = ps2wii::take_stranded_mem1(stranded)) {
            g_skin_pool_late.init_at(at, stranded);
            std::fprintf(stderr, "[t5] the skinning's pool: %lu KB more, of MEM1 that malloc stranded, at %p\n", stranded >> 10, at);
        }
    }
    return g_skin_pool_late.take(bytes, most);
}
void *skin_alloc(std::size_t bytes) {
    if (void *const p = pool_take(bytes)) return p;
    ++g_skin_fallbacks;
    return std::malloc(bytes);
}
void skin_free(void *p) {
    if (p && !g_skin_pool.give(p) && !g_skin_pool_late.give(p)) std::free(p);
}
bool pooled(const void *p) { return g_skin_pool.owns(p) || g_skin_pool_late.owns(p); }
// The kept parts' lists in the pools too (gs::set_kept_room): the GPU reads them, nothing else, and a fight's 840 parts'
// lists are a megabyte that the heap, a few hundred kilobytes free in pieces, cannot hold beside the copies and the
// images (the console ended a fight in std::bad_alloc, its parts made again at forty a frame at the budget's floor)
// (a list is read by the graphics processor alone: the pools' room is a favour to the heap, taken where it is near)
void *kept_list_alloc(std::size_t bytes) { return pool_take(bytes, 1024u); }
bool kept_list_release(void *block) { return g_skin_pool.give(block) || g_skin_pool_late.give(block); }

struct Kept {
    const std::uint32_t *start = nullptr;
    std::uint32_t words = 0, count = 0, sum = 0, uses = 0, alpha = 0;
    std::uint32_t sample[2] = {};      // two words of the stream: its first position's x, and one from its middle
    vu::ProgramFn shader = nullptr;
    float su = 0, sv = 0;
    bool textured = false;
    float centre[3] = {}, radius = 0;  // a ball round its vertices (a part no bone moves)
    SkinSource *skin = nullptr;        // its vertices for the skinning (a part bones move)
    float *tint = nullptr;             // its vertices' own colours, four floats each (a highlight shader's part)
    // (a part whose list is made every frame:) the list's vertices as the part's, in the list's order (a strip writer
    // made it once from the vertices that end no triangle), and how many
    std::uint16_t *order = nullptr;
    std::uint32_t listed = 0;
    gs::StripKept list;
    std::uint64_t frame = 0;           // of its last use
    std::uint64_t born = 0;            // the frame it was made in (an angular map's part is made again: kAngularFrames)
    std::uint32_t projected = 0;       // (Kind::projected) the matrix's three columns its coordinates were made with: Projected::key
};
// An angular reflection map's part (Kind::angular) is kept with its texture's coordinates as the view had them when
// it was made, and made again this many frames on: the water's reflection follows the view at 15 a second, and its
// lists are drawn whole between (a fight's view turns slowly)
constexpr std::uint64_t kAngularFrames = 4;
constexpr std::uint32_t kKept = 2048, kProbe = 16;
Kept g_kept[kKept];
// What the kept parts hold of the heap, which on the Wii is nearly all taken: no more than this, the parts not used
// for longest let go first. A fight's two fighters and its stage are 1.6 MB, and more over a few seconds as the view
// turns: with 1.5 MB for all, the second round's first seconds made a dozen parts anew every frame and sent thirty
// lists the usual way for it (2 ms). T5_KEPT_KB sets it; else it is 2.5 MB on the Wii as long as that leaves the
// heap a megabyte (looked at twice a second), 1.5 MB at least, and 2.5 MB elsewhere.
// (The switch is asked when first needed: as the program starts it is not there yet, on any host.)
std::uint32_t g_kept_bytes = 0, g_kept_most = 0;
std::uint32_t kept_bytes() {
    static const std::uint32_t asked = ps2::os::env("T5_KEPT_KB").empty() ? 0u : static_cast<std::uint32_t>(std::atoi(ps2::os::env("T5_KEPT_KB").c_str())) << 10;
    if (asked) return asked;
    // (at least 1 MB: a fight's two fighters alone are about that; where the heap is shorter than that, as a fight
    // reached from the start of the game has it, the parts not kept go the usual way, slower but drawn)
    constexpr std::uint32_t kLeast = 1024u << 10, kMost = 2560u << 10;
#if defined(__wii__)
    static std::uint64_t looked = ~0ull;
    static std::uint32_t now = kLeast;
    const std::uint64_t frame = ps2::frame_count();
    if (looked == ~0ull || frame - looked >= 10) {
        looked = frame;
        WlPlatformHeapInfo heap;
        wl_platform_heap_info(&heap);
        // (what is free above the heap's top counts whole, what lies free between blocks by half: it is in pieces)
        // (1 MB kept free for the others; what a scene that starts takes beyond it at once, its buffers' copies and its
        // textures, the kept parts not drawn this frame give back when asked: give_back)
        const std::size_t spare = heap.top + heap.free_inside / 2, reserve = 1024u << 10;
        const std::size_t room = spare > reserve ? spare - reserve : 0;
        const std::size_t most = static_cast<std::size_t>(g_kept_bytes) + room;
        now = static_cast<std::uint32_t>(most < kLeast ? kLeast : most > kMost ? kMost : most);
    }
    return now;
#else
    return kMost;
#endif
}

// (what of the heap a kept part holds: its vertices for the skinning only when they are malloc's, not the pools' of
// MEM1, which are not the heap; counting them had the console's kept parts stop at 1.2 MB of the budget, 250 parts a
// frame going the usual way. Each part's are where they are for its life, so what is added and taken away agrees.)
inline std::uint32_t held(const Kept &k) {
    const SkinGx *const gx = k.skin && k.skin->gx ? &skin_gx_of(k.skin) : nullptr;
    return (k.list.at && !pooled(k.list.at) ? k.list.bytes : 0u) + (k.skin && !pooled(k.skin) ? k.skin->bytes : 0u) +
           (gx && gx->moved_at && !pooled(gx->moved_at) ? gx->moved_bytes : 0u) + (k.tint ? k.count * 16u : 0u) + (k.order ? k.listed * 2u : 0u);
}

// (a skingx part's records are GX's arrays too: let go, as its lists are, once GX cannot be reading them any more)
void skin_release(SkinSource *s) {
    if (s && s->gx) {
        gs::StripKept moved = skin_gx_of(s).moved(gs::StripKept{});
        gs::strip_free(moved);
        gs::strip_free_later(s);
        return;
    }
    skin_free(s);
}

void let_go(Kept &k) {
    g_kept_bytes -= held(k);
    gs::strip_free(k.list);
    skin_release(k.skin);
    std::free(k.tint);
    std::free(k.order);
    k.skin = nullptr;
    k.tint = nullptr;
    k.order = nullptr;
    k.start = nullptr;
}

// Room for `bytes` more: parts are let go until there is, the one not used for longest first (of two used as long
// ago, the first in the table). False: there is none (everything left is this frame's). The parts in that order are
// sorted once a frame and taken from in turn (a part used again this frame, or let go, is passed over): a look at
// all 2048 for every part let go was 2.3 ms of a fight's frame where the heap kept the room at its least, as a
// fight reached from the game's start has it.
// The next part to let go: of those this frame has not used, the one not used for longest (nullptr: none). The order
// is sorted once a frame (make_room's and give_back's alike) and taken from in turn.
Kept *next_to_let_go() {
    static Kept *order[kKept];
    static std::uint32_t count = 0, next = 0;
    static std::uint64_t sorted = ~0ull;
    const std::uint64_t now = ps2::frame_count();
    if (sorted != now) {
        sorted = now;
        count = next = 0;
        for (Kept &k : g_kept)
            if (k.start && k.frame != now) order[count++] = &k;
        std::stable_sort(order, order + count, [](const Kept *a, const Kept *b) { return a->frame < b->frame; });
    }
    while (next < count && (!order[next]->start || order[next]->frame == now)) ++next;
    return next < count ? order[next++] : nullptr;
}

bool make_room(std::uint32_t bytes) {
    while (g_kept_bytes + bytes > kept_bytes()) {
        Kept *const k = next_to_let_go();
        if (!k) return false;
        let_go(*k);
    }
    return true;
}

inline std::uint32_t stream_sum(const std::uint32_t *w, std::uint32_t words) {
    std::uint32_t sum = 0;
    for (std::uint32_t i = 0; i < words; ++i) sum = ((sum << 5) | (sum >> 27)) ^ w[i];
    return sum;
}

std::uint32_t most_kb();
// (T5_PART_STATS=1: what became of the parts, as the run ends)
struct PartStats {
    std::uint32_t taken = 0, made = 0, again = 0, near = 0, not_parsed = 0, other = 0, whole = 0;
    ~PartStats() {
        if (!ps2::os::env("T5_PART_STATS").empty())
            std::fprintf(stderr, "[t5] parts: %u taken from the stream (%u made into lists, %u drawn from kept ones, %u of those in lists drawn whole, %u near the eye), %u of another form, %u another shader's; %u KB kept at most\n",
                         taken, made, again, whole, near, not_parsed, other, most_kb());
    }
} g_part_stats;

// T5_PART_STATS: the parts that went the usual way, by why and by the shader's code (as the run ends).
struct Refused {
    struct Row {
        std::uint32_t count = 0, words = 0;
    };
    std::map<std::string, Row> rows;
    // (asked when first needed, not as the program starts: the Wii's runner sets its switches after that)
    static bool on() {
        static const bool is = !ps2::os::env("T5_PART_STATS").empty();
        return is;
    }
    void note(const char *why, std::uint8_t *mem, std::uint32_t words) {
        if (!on()) return;
        const std::uint32_t shader_at = ld16(quad(mem, 49)), first = ld16(quad(mem, 49) + 4), second = ld16(quad(mem, 50) + 4);
        std::uint32_t sum = 0x811C9DC5u;
        for (std::uint32_t k = 0; k < 0x180u; ++k) sum = (sum ^ g_vu1_code[(shader_at * 8u + k) & 16383u]) * 0x01000193u;
        char key[128];
        std::snprintf(key, sizeof key, "%s: shader %04X code %08X, first %04X, second %04X, clip %d", why, shader_at * 8u, sum, first * 8u, second * 8u, clipped(mem) ? 1 : 0);
        Row &row = rows[key];
        ++row.count;
        row.words += words;
    }
    void say() {
        for (const auto &[key, row] : rows) std::fprintf(stderr, "[t5] not taken: %u parts, %u words: %s\n", row.count, row.words, key.c_str());
        rows.clear();
    }
    ~Refused() { say(); }
} g_refused;

std::uint32_t most_kb() { return g_kept_most >> 10; }

void kernel(Vu0Regs &r, std::uint8_t *mem);

// T5_PARTS=0: every part the usual way; else bits: 1 the parts no bone moves, 2 those bones move, 4 those too near
// the eye to be kept as they are, 8 those marked for the game's clipping pass, 16 those whose texture moves.
unsigned parts_which() {
    static const unsigned which = ps2::os::env("T5_PARTS").empty() ? 31u : static_cast<unsigned>(std::atoi(ps2::os::env("T5_PARTS").c_str()));
    return which;
}

// The vertices of a part bones move, from its stream (nullptr: not one the routine in paired singles takes: a bone's
// matrix across the end of the memory, a weight too small to be a number). `order`: the records of these `listed`
// vertices alone, in this order, and a SkinGx after them (skingx), not every vertex's in the stream's.
SkinSource *skin_source(const Part &part, const std::uint16_t *order = nullptr, std::uint32_t listed = 0) {
    // (first the bones each vertex counts, and the numbers' largest: the records' size and the scales)
    std::uint32_t bytes = sizeof(SkinSource);
    std::uint8_t record[256];
    float largest_position = 0.0f, largest_normal = 0.0f;
    for (std::uint32_t i = 0; i < part.count; ++i) {
        const std::uint8_t *const index = reinterpret_cast<const std::uint8_t *>(part.bones + i);
        for (int k = 0; k < 3; ++k) {
            largest_position = std::max(largest_position, __builtin_fabsf(le_float(part.positions + i * 3 + k)));
            largest_normal = std::max(largest_normal, __builtin_fabsf(le_float(part.normals + i * 3 + k)));
        }
        std::uint32_t bones = 0;
        for (int k = 0; k < 4 && static_cast<std::uint32_t>(k) == bones; ++k) {
            const std::uint32_t size = le32(part.weights + i * 4 + k) & 0x7FFFFFFFu;
            if (k != 0 && size == 0) break;  // (the routine stops here)
            const float weight = le_float(part.weights + i * 4 + k);
            const std::uint32_t at = (index[k] + 936u) & 1023u;
            // (a weight too small to be a number, or one the records cannot hold, 0 to 2; a matrix across the end)
            if ((k != 0 && size < 0x00800000u) || !(weight >= 0.0f && weight < 1.99f) || at > 1020u) return nullptr;
            bones = static_cast<std::uint32_t>(k) + 1u;
        }
        record[i] = bones == 1u && le_float(part.weights + i * 4) == 1.0f ? 16u : 32u;
        if (!order) bytes += record[i];
    }
    const std::uint32_t n = order ? listed : part.count;
    if (order) {
        for (std::uint32_t j = 0; j < listed; ++j) bytes += record[order[j]];
        bytes += sizeof(SkinGx);
    }
    if (!(largest_position < 1.0e9f && largest_normal < 1.0e9f)) return nullptr;
    // (the scale: the most bits that keep the largest number under 32767; the GQR's six bits, -32 to 31)
    const auto shift = [](float largest) {
        int s = 31;
        while (s > -32 && std::ldexp(largest, s) > 32767.0f) --s;
        return s;
    };
    const int ps = shift(largest_position), ns = shift(largest_normal);
    // (the vertices first: room in the budget for them only when they are malloc's, held())
    SkinSource *const source = static_cast<SkinSource *>(skin_alloc(bytes));
    if (!source) return nullptr;
    if (!make_room((pooled(source) ? 0u : bytes) + part.count * 16u)) {
        skin_free(source);
        return nullptr;
    }
    source->gqr_position = (static_cast<std::uint32_t>(ps) & 63u) << 24 | 7u << 16;
    source->gqr_normal = (static_cast<std::uint32_t>(ns) & 63u) << 24 | 7u << 16;
    source->count = static_cast<std::uint16_t>(n);
    source->gx = order ? 1u : 0u;
    source->bytes = bytes;
    if (order) {
        SkinGx &gx = *new (&skin_gx_of(source)) SkinGx{};
        gx.position_shift = static_cast<std::int8_t>(ps);
        gx.normal_shift = static_cast<std::int8_t>(ns);
    }
    const auto whole = [](float v, int s) { return static_cast<std::int16_t>(std::lround(std::ldexp(v, s))); };
    std::uint8_t *at = reinterpret_cast<std::uint8_t *>(source + 1);
    for (std::uint32_t j = 0; j < n; ++j) {
        const std::uint32_t i = order ? order[j] : j;
        std::int16_t *const h = reinterpret_cast<std::int16_t *>(at);
        std::uint16_t *const u = reinterpret_cast<std::uint16_t *>(at);
        const std::uint8_t *const index = reinterpret_cast<const std::uint8_t *>(part.bones + i);
        for (int k = 0; k < 3; ++k) {
            h[k] = whole(le_float(part.positions + i * 3 + k), ps);
            h[4 + k] = whole(le_float(part.normals + i * 3 + k), ns);
        }
        std::uint32_t bones = 0;
        std::uint16_t place[4] = {0, 0, 0, 0}, weight[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4 && static_cast<std::uint32_t>(k) == bones; ++k) {
            if (k != 0 && (le32(part.weights + i * 4 + k) & 0x7FFFFFFFu) == 0) break;
            place[k] = static_cast<std::uint16_t>(((index[k] + 936u) & 1023u) * 16u);
            weight[k] = static_cast<std::uint16_t>(std::lround(le_float(part.weights + i * 4 + k) * 32768.0f));
            bones = static_cast<std::uint32_t>(k) + 1u;
        }
        u[3] = place[0];
        // (one bone of weight 1: said by a count of 0, see t5_skin_part)
        if (bones == 1u && le_float(part.weights + i * 4) == 1.0f) {
            u[7] = 0;
            at += 16;
            continue;
        }
        u[7] = static_cast<std::uint16_t>(bones);
        for (int k = 0; k < 4; ++k) u[8 + k] = weight[k];
        u[12] = place[1], u[13] = place[2], u[14] = place[3], u[15] = 0;
        at += 32;
    }
    return source;
}

// skingx (SkinGx): how a part's vertices and triangles were split, from skin_source_gx until its lists are made
// (skin_gx_lists, part_hook): for each vertex, the triangle that ends at it (0 none is drawn, 1 the first list's, 2 the
// second's), the lists it is in (bit 0 the first, bit 1 the second), its record among the first list's arrays and among
// the vertices skinned for the second, and its matrix in the first.
struct SkinSplit {
    std::uint8_t which[256], in[256], matrix[256];
    std::uint16_t still[256], moved[256];
} g_split;

// A skingx part's records and its SkinGx (nullptr: as skin_source). A triangle goes to the first list when one bone
// moves each of its vertices and the part's palette has (or still has room for) their bones; the first nine bones met
// so are the palette's, each at the matrix its place in VU1's memory names (936 + 7 i: a model's parts share their
// bones at the same matrices, which GX then holds already) unless another of the part's has it.
SkinSource *skin_source_gx(const Part &part) {
    SkinSplit &s = g_split;
    const std::uint32_t count = part.count;
    std::uint16_t one[256];  // a vertex one bone moves by all of it: the stream's number of the bone; else 0xFFFF
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *const index = reinterpret_cast<const std::uint8_t *>(part.bones + i);
        const bool single = le_float(part.weights + i * 4) == 1.0f && (le32(part.weights + i * 4 + 1) & 0x7FFFFFFFu) == 0;
        one[i] = single ? index[0] : 0xFFFFu;
    }
    std::uint16_t bone[kPalette] = {};
    std::uint32_t mask = 0;
    const auto matrix_of = [&](std::uint16_t place) -> std::uint32_t {
        for (std::uint32_t k = 1; k < kPalette; ++k)
            if ((mask & (1u << k)) && bone[k] == place) return k;
        return 0;
    };
    for (std::uint32_t i = 0; i < count; ++i) s.in[i] = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        s.which[i] = 0;
        if (i < 2 || part.flag[i]) continue;  // (a strip's first two vertices end no triangle: StripWriter)
        bool first = one[i - 2] != 0xFFFFu && one[i - 1] != 0xFFFFu && one[i] != 0xFFFFu;
        std::uint16_t want[3];
        std::uint32_t wanted = 0;
        for (std::uint32_t v = i - 2; first && v <= i; ++v) {
            if (matrix_of(one[v])) continue;
            bool already = false;
            for (std::uint32_t k = 0; k < wanted; ++k) already = already || want[k] == one[v];
            if (!already) want[wanted++] = one[v];
        }
        if (first && wanted) {
            const std::uint32_t free = kPalette - 1u - static_cast<std::uint32_t>(__builtin_popcount(mask));
            if (wanted > free) {
                first = false;
            } else {
                for (std::uint32_t k = 0; k < wanted; ++k) {
                    std::uint32_t at = 1u + ((want[k] + 936u) & 1023u) % (kPalette - 1u);
                    while (mask & (1u << at)) at = at + 1u < kPalette ? at + 1u : 1u;
                    mask |= 1u << at;
                    bone[at] = want[k];
                }
            }
        }
        s.which[i] = first ? 1u : 2u;
        for (std::uint32_t v = i - 2; v <= i; ++v) s.in[v] |= first ? 1u : 2u;
    }
    // the records: the first list's alone, both lists', the second's alone (a vertex of no drawn triangle has none)
    std::uint16_t order[256];
    std::uint32_t n = 0;
    for (std::uint32_t v = 0; v < count; ++v)
        if (s.in[v] == 1u) s.still[v] = static_cast<std::uint16_t>(n), order[n++] = static_cast<std::uint16_t>(v);
    const std::uint32_t first = n;
    for (std::uint32_t v = 0; v < count; ++v)
        if (s.in[v] == 3u) s.still[v] = static_cast<std::uint16_t>(n), s.moved[v] = static_cast<std::uint16_t>(n - first), order[n++] = static_cast<std::uint16_t>(v);
    const std::uint32_t still = n;
    for (std::uint32_t v = 0; v < count; ++v)
        if (s.in[v] == 2u) s.moved[v] = static_cast<std::uint16_t>(n - first), order[n++] = static_cast<std::uint16_t>(v);
    for (std::uint32_t v = 0; v < count; ++v) s.matrix[v] = (s.in[v] & 1u) ? static_cast<std::uint8_t>(matrix_of(one[v])) : 0u;
    SkinSource *const source = skin_source(part, order, n);
    if (!source) return nullptr;
    SkinGx &gx = skin_gx_of(source);
    gx.still = static_cast<std::uint16_t>(still);
    gx.first = static_cast<std::uint16_t>(first);
    gx.skinned = static_cast<std::uint16_t>(n - first);
    gx.mask = static_cast<std::uint16_t>(mask);
    for (std::uint32_t k = 0; k < kPalette; ++k) gx.bone[k] = static_cast<std::uint8_t>(bone[k]);
    // (the first list's arrays are the records: GX reads them from memory, written back once)
    if (still) gs::strip_commit(skin_records(source), still * 16u);
    return source;
}

// A skingx part's two lists (not drawn), from g_split as skin_source_gx left it for this part: `list` the first (or,
// without one, the second), gx.moved the second when there are both. A vertex of the first brings its matrix (3 k for
// matrix k) and its record; of the second matrix 0 and its place among those skinned. False: no memory, none made.
bool skin_gx_lists(const Part &part, SkinGx &gx, const gs::StripSpace &space, bool cull, gs::StripKept &list) {
    const SkinSplit &s = g_split;
    static std::uint32_t words[(256u * 2u + 8u) * 3u];
    gs::StripKept made[2];
    for (std::uint32_t which = 0; which < 2; ++which) {
        gs::StripWriter writer;
        writer.each = space.textured ? 3u : 1u;
        writer.out = words;
        writer.wind = cull;
        for (std::uint32_t i = 0; i < part.count; ++i) {
            std::uint32_t *const o = writer.where(s.which[i] != which + 1u);
            // (a vertex of neither list's triangles never goes into the list: StripWriter keeps it aside)
            o[0] = which == 0 ? ((s.in[i] & 1u) ? (3u * s.matrix[i]) << 16 | s.still[i] : 0u) : ((s.in[i] & 2u) ? s.moved[i] : 0u);
            if (space.textured) {
                *reinterpret_cast<VuFloat *>(o + 1) = le_float(part.st + i * 2) * space.su;
                *reinterpret_cast<VuFloat *>(o + 2) = le_float(part.st + i * 2 + 1) * space.sv;
            }
        }
        if (!writer.any) continue;
        if (!gs::strip_keep_palette(words, writer.each, writer.put, which == 0, made[which])) {
            gs::strip_free(made[0]);
            return false;
        }
    }
    list = made[0].at ? made[0] : made[1];
    const gs::StripKept moved = made[0].at ? made[1] : gs::StripKept{};
    gx.moved_at = moved.at;
    gx.moved_bytes = static_cast<std::uint16_t>(moved.bytes);
    gx.moved_count = static_cast<std::uint16_t>(moved.count);
    return list.at != nullptr;
}

// A skingx part drawn (SkinGx): the vertices of the second list skinned into the frame's room, the palette's matrices
// for the first list's (each bone's columns, scaled for the records' integers, times the strip's rows: strip_palette),
// and the lists. False: not all of it was drawn (no room).
std::uint32_t g_gx_vertices = 0, g_gx_parts = 0, g_gx_split = 0, g_gx_loads = 0;  // (the census: vertices GX moved by the palette)
// A number that changes whenever VU1's bones may have: a program of VU1 started (the setup program copies them), or
// whole_draw copied them. What the palette's matrices were made of is known by it.
std::uint32_t g_bone_generation = 0, g_bone_runs = 0;
inline std::uint32_t bone_generation() {
    const std::uint32_t runs = vu::runs1();
    if (runs != g_bone_runs) g_bone_runs = runs, ++g_bone_generation;
    return g_bone_generation;
}
// 2^e (e -50 to 50), made from its bits
inline float power_of_two(int e) {
    const std::uint32_t bits = static_cast<std::uint32_t>(127 + e) << 23;
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
bool skin_gx_draw(const SkinSource *source, const gs::StripKept &list, const std::uint8_t *mem) {
    const SkinGx &gx = skin_gx_of(source);
    float *out = nullptr;
    if (gx.skinned) {
        if (!(out = static_cast<float *>(gs::strip_room(gx.skinned * 24u)))) return false;
        skin_part(source, out, mem, gx.skinned, gx.first * 16u);
    }
    if (gx.still) {
        float bones[kPalette][3][4], normals[kPalette][3][3];
        std::uint64_t keys[kPalette];
        // (a matrix GX holds already, the same bone of the same bones' copy at the same scales under the same rows, is
        // not made again: a model's parts share their bones at the same matrices)
        const std::uint64_t generation = static_cast<std::uint64_t>(bone_generation()) << 32 | 1u << 24 |
                                         static_cast<std::uint32_t>(static_cast<std::uint8_t>(gx.normal_shift)) << 16 |
                                         static_cast<std::uint32_t>(static_cast<std::uint8_t>(gx.position_shift)) << 8;
        std::uint32_t load = 0;
        for (std::uint32_t k = 1; k < kPalette; ++k) {
            if (!(gx.mask & (1u << k))) continue;
            keys[k] = generation | gx.bone[k];
            if (!gs::strip_palette_holds(k, keys[k])) load |= 1u << k;
        }
        // (a bone's columns times these: the records' place is its integers times 2^-shift, which the matrix takes
        // over; GX reads a normal as integer / 2^14, which its matrix times 2^(14 - shift) makes the normal as skinned)
        const float ps = power_of_two(-gx.position_shift), ns = power_of_two(14 - gx.normal_shift);
        for (std::uint32_t k = 1; k < kPalette && load; ++k) {
            if (!(load & (1u << k))) continue;
            const std::uint8_t *const b = mem + ((gx.bone[k] + 936u) & 1023u) * 16u;
            for (std::uint32_t r = 0; r < 3; ++r) {
                for (std::uint32_t c = 0; c < 3; ++c) {
                    const float v = ldf(b + c * 16u + r * 4u);
                    bones[k][r][c] = v * ps;
                    normals[k][r][c] = v * ns;
                }
                bones[k][r][3] = ldf(b + 48u + r * 4u);
            }
        }
        if (load) gs::strip_palette(bones, normals, load, keys), g_gx_loads += static_cast<std::uint32_t>(__builtin_popcount(load));
        if (!gs::strip_part_still(skin_records(source), list)) return false;
        g_gx_vertices += gx.still;
        ++g_gx_parts;
        if (gx.skinned) ++g_gx_split;
    }
    return !gx.skinned || gs::strip_part_again(out, 24, gx.skinned, gx.still ? gx.moved(list) : list);
}

// What a shader makes of a part, for part_hook.
enum class Look {
    Lit,       // the transform unit's lights (lit_fog)
    Coloured,  // the vertices' own colours (coloured_fog)
    Flat,      // one colour (flat_fog)
    Shiny,     // a highlight shader's colours, worked out here
    Env,       // lit, the colour held to 128, the texture's coordinates from the normal (lit_env)
};
struct Kind {
    vu::ProgramFn shader;
    Look look;
    bool cull;        // triangles that turn clockwise on the screen are left out
    bool tint, own;   // (Shiny) the lights times the vertex's colour; the highlight times the vertex colour's w
    float factor;     // (Shiny) the weights' factor
    bool plain31;     // taken only while quadword 31's w is 0
    bool plain47;     // and quadword 47's z
    unsigned hardware;
    int when = 0;     // 1: only with T5_COLOURED=hw (coloured_mode), -1: only without
    // a part of it that comes nearer than the nearest depth goes the usual way, every vertex looked at, as T5_NEAR=cut
    // has it for all: the dust's squares stand about the eye, and what the transform unit leaves of one it cuts at
    // its near plane is a sliver up the screen, where the program leaves the triangle out
    bool near_cut = false;
    // (a kind from the shaders' table, t5::ShaderKind:) the shader clears TEX0.TCC in the packet's head: the texture's
    // alpha is not used
    bool tcc_off = false;
    // the vertex's quadword its shader reads the texture's coordinates from (and the texture's step, the routine at
    // 0x13E8, adds to): 3, or 4 for a kind from the table
    std::uint32_t st_q = 3;
    // (a kind from the table) the texture's coordinates are an angular reflection map, t5::ShaderSt::Angular4: worked
    // out here for every vertex of every frame (angular_st), the part never kept; st_q is then 0
    bool angular = false;
    // (a lit kind from the table, t5::ShaderVcol::Mod with ShaderAlpha::VertexMaterial) the lights' sum is multiplied
    // by the vertex's own colour over 128, and the alpha is the vertex's times the material's: the transform unit's
    // lit channel with the vertex its material (gs.hpp, StripTransform's tinted). The program adds the ambient
    // colour unmultiplied, the transform unit multiplies it too: a painted vertex is a little darker in the shade.
    bool vcol = false;
    // (a kind from the table, t5::ShaderLook::Projected with ShaderSt::Projected32: a flat part whose texture's
    // coordinates are its vertices' places through a matrix the list brings where the lights' colours stand,
    // quadwords 32 to 35: the fighters' shadows on the ground. The game's matrix has no fourth row to divide by and
    // only its last column moves from frame to frame, so a kept list holds each vertex's coordinates by the three
    // columns that stand (Kept::projected says which) and the last column is the coordinate's own step, as a
    // moving texture's is: projected_of. T5_PROJECTED=0: the game's way.)
    bool projected = false;
};
// (Projected::key: which matrix a kept list's coordinates were made with. The game works its matrix out anew every
// frame and for each fighter, and its numbers come out a bit of the last place apart: matrices whose three standing
// columns agree to a 2000th are one, and the list made with one of them serves the others, its coordinates off by
// less than a twentieth of a texel)
struct Projected {
    float s[4], t[4];  // s = s[0] x + s[1] y + s[2] z + s[3], t likewise
    std::uint32_t key = 0;
    bool ok = false;
};
// The matrix at `columns` (four quadwords: the columns of x, y, z and the constant, each s, t, q), if it is of that
// kind: nothing in q but the constant 1.
inline Projected projected_of(const std::uint8_t *columns) {
    Projected p;
    for (unsigned i = 0; i < 4; ++i) {
        p.s[i] = ldf(columns + i * 16u);
        p.t[i] = ldf(columns + i * 16u + 4);
    }
    p.ok = ldf(columns + 8) == 0.0f && ldf(columns + 16 + 8) == 0.0f && ldf(columns + 32 + 8) == 0.0f && ldf(columns + 48 + 8) == 1.0f;
    // the matrices met lately: this one's among them, or in the place of the one met longest ago (a number of its own
    // each time a place is given anew, so a list made with what stood there before is not taken for this one's)
    static struct Met {
        float v[6];
        std::uint32_t key = 0, stamp = 0;
    } met[8];
    static std::uint32_t clock = 0, keys = 0;
    const float now[6] = {p.s[0], p.s[1], p.s[2], p.t[0], p.t[1], p.t[2]};
    Met *use = &met[0];
    for (Met &m : met) {
        bool same = m.key != 0;
        for (unsigned i = 0; i < 6 && same; ++i) same = __builtin_fabsf(m.v[i] - now[i]) <= __builtin_fabsf(m.v[i]) * (1.0f / 2048.0f);
        if (same) {
            m.stamp = ++clock;
            p.key = m.key;
            return p;
        }
        if (m.stamp < use->stamp) use = &m;
    }
    for (unsigned i = 0; i < 6; ++i) use->v[i] = now[i];
    use->key = ++keys;
    use->stamp = ++clock;
    p.key = use->key;
    return p;
}
const Kind kKinds[] = {
    {&lit_fog, Look::Lit, false, false, false, 0, true, true, kLit},
    {&lit_cull, Look::Lit, true, false, false, 0, true, true, kLit},
    {&coloured_fog, Look::Coloured, true, false, false, 0, false, true, kColoured},
    // (coloured_fog's program as coloured_cull, kept as coloured_fog's is; with T5_COLOURED=hw also while quadword 47's
    // z is set: the fog word, what the path at 0x2848 does otherwise, is not drawn from the lists. coloured_plain's
    // only with T5_COLOURED=hw.)
    {&coloured_cull, Look::Coloured, true, false, false, 0, false, true, kColoured, -1},
    {&coloured_cull, Look::Coloured, true, false, false, 0, false, false, kColoured, 1},
    {&coloured_plain, Look::Coloured, false, false, false, 0, false, false, kColoured, 1, true},
    {&flat_fog, Look::Flat, true, false, false, 0, false, true, kColoured},
    {&highlight_coloured, Look::Shiny, false, true, false, 4.0f, true, false, kHighlight},
    {&highlight_own, Look::Shiny, false, false, true, 1.0f, true, false, kHighlight},
    {&highlight_plain, Look::Shiny, false, false, false, 4.0f, true, false, kHighlight},
    {&highlight_cull, Look::Shiny, true, false, false, 4.0f, true, false, kHighlight},
    {&lit_env, Look::Env, false, false, false, 0, false, true, kLit},
    {&lit_env_cull, Look::Env, true, false, false, 0, false, true, kLit},
};

// The kinds of the shaders no body above stands for, from the table tools/shader_kinds.py makes of the disc's shaders
// (shader_kind.hpp, tekken5_shader_kinds.inc in the translation's folder): every model shader of the engine comes from
// one generator, and what the transform unit needs is its parameters. Only the parameters the bodies above have are
// taken (a lit, coloured, flat, highlight or environment-mapped shader, with or without its cull, with or without
// the texture's alpha); the others stay the game's way. T5_KIND_TABLE=0: none of them.
#if __has_include("tekken5_shader_kinds.inc")
const t5::ShaderKind kShaderKinds[] = {
#include "tekken5_shader_kinds.inc"
};
#else
const t5::ShaderKind kShaderKinds[] = {{}};
#endif
const Kind *table_kind(std::uint64_t key, vu::ProgramFn shader) {
    static const bool off = ps2::os::env("T5_KIND_TABLE") == "0";
    if (off || !key || !shader) return nullptr;
    static std::unordered_map<std::uint64_t, Kind> made;
    if (const auto it = made.find(key); it != made.end()) return it->second.shader == shader ? &it->second : nullptr;
    const t5::ShaderKind *row = nullptr;
    for (const t5::ShaderKind &k : kShaderKinds)
        if (k.key == key) row = &k;
    // (the texture's coordinates as the bodies have them; no more lights, no specular term; the highlight's head edit
    // where the highlight is, and only there)
    const bool env_row = row && row->look == t5::ShaderLook::Lit && row->clamp128;
    // (T5_ANGULAR=0: the angular reflection map's shaders the game's way)
    static const bool angular_off = ps2::os::env("T5_ANGULAR") == "0";
    const bool flat_row = row && !angular_off && (row->look == t5::ShaderLook::Flat || row->look == t5::ShaderLook::Coloured);
    static const bool projected_off = ps2::os::env("T5_PROJECTED") == "0";
    const bool projected_row = row && !projected_off && row->look == t5::ShaderLook::Projected && row->st == t5::ShaderSt::Projected32;
    const bool st_ok = row && (env_row ? row->st == t5::ShaderSt::Env8
                                       : row->st == t5::ShaderSt::Q3 || row->st == t5::ShaderSt::Q4 || (flat_row && row->st == t5::ShaderSt::Angular4) || projected_row);
    const bool head_ok = row && (row->head == t5::ShaderHead::Highlight2) == row->highlight_alpha;
    if (!row || !st_ok || !head_ok || row->dir4 || row->highlight_rgb) {
        made.emplace(key, Kind{});
        return nullptr;
    }
    Kind k{};
    k.shader = shader;
    k.cull = row->cull;
    k.tcc_off = row->head == t5::ShaderHead::TccOff;
    k.angular = row->st == t5::ShaderSt::Angular4;
    k.projected = projected_row;
    k.st_q = k.angular || k.projected ? 0u : row->st == t5::ShaderSt::Q4 ? 4u : 3u;
    bool ok = false;
    switch (row->look) {
    case t5::ShaderLook::Lit:
        if (row->highlight_alpha) {
            // (highlight_*: the eye a direction, as the bodies have it; the lights times the vertex colour is `tint`)
            ok = row->alpha == t5::ShaderAlpha::Highlight && (row->vcol == t5::ShaderVcol::None || row->vcol == t5::ShaderVcol::Mod) && !row->clamp128;
            k.look = Look::Shiny, k.tint = row->vcol == t5::ShaderVcol::Mod, k.own = row->highlight_own, k.factor = row->highlight_factor;
            k.plain31 = true, k.hardware = kHighlight;
        } else if (row->clamp128) {
            ok = row->vcol == t5::ShaderVcol::None && row->alpha == t5::ShaderAlpha::Material;  // (lit_env)
            k.look = Look::Env, k.plain47 = true, k.hardware = kLit;
        } else {
            // (T5_VCOL=0: the lit shaders that multiply by the vertex's colour the game's way)
            static const bool vcol_off = ps2::os::env("T5_VCOL") == "0";
            k.vcol = !vcol_off && row->vcol == t5::ShaderVcol::Mod && row->alpha == t5::ShaderAlpha::VertexMaterial;
            ok = k.vcol || (row->vcol == t5::ShaderVcol::None && row->alpha == t5::ShaderAlpha::Material);  // (lit_fog, lit_cull)
            k.look = Look::Lit, k.plain31 = k.plain47 = true, k.hardware = kLit;
        }
        break;
    case t5::ShaderLook::Coloured:
        // (coloured_fog / coloured_plain: one without its cull is taken as coloured_plain is, only on the transform
        // unit's way and with its parts near the eye going the usual way)
        ok = row->alpha == t5::ShaderAlpha::VertexMaterial;
        k.look = Look::Coloured, k.plain47 = true, k.hardware = kColoured, k.when = row->cull ? 0 : 1, k.near_cut = !row->cull;
        break;
    case t5::ShaderLook::Flat:
        ok = row->alpha == t5::ShaderAlpha::Material;  // (flat_fog)
        k.look = Look::Flat, k.plain47 = true, k.hardware = kColoured;
        break;
    case t5::ShaderLook::Projected:
        // (a flat part, its texture's coordinates from its places)
        ok = projected_row && row->alpha == t5::ShaderAlpha::Material && row->vcol == t5::ShaderVcol::None;
        k.look = Look::Flat, k.plain47 = true, k.hardware = kColoured;
        break;
    default:
        break;
    }
    if (!ok || (k.when > 0 && coloured_mode() != 2)) {
        made.emplace(key, Kind{});
        return nullptr;
    }
    return &made.emplace(key, k).first->second;
}

// The colours and the texture's coordinates of a whole part under lit_env: from each vertex's normal, six floats on
// from `moved`, a word 0xRRGGBBAA and u and v (times the texture's scale).
void env_colours(Vu0Regs &r, std::uint8_t *mem, const float *moved, std::uint32_t alpha, float su, float sv, std::uint32_t *colours, float *uv, std::uint32_t count) {
    const Vec4 l0 = reg(r, 21), l1 = reg(r, 22), l2 = reg(r, 23);
    const Vec4 c0 = reg(r, 24), c1 = reg(r, 25), c2 = reg(r, 26), ambient = reg(r, 27);
    const Vec4 q8 = load4(quad(mem, 8)), q9 = load4(quad(mem, 9)), q10 = load4(quad(mem, 10));
    const Real hu = Real(0.5f) * su, hv = Real(0.5f) * sv;
    for (std::uint32_t i = 0; i < count; ++i, moved += 6, uv += 2) {
        const Real nx = moved[3], ny = moved[4], nz = moved[5];
        Real dx = l0.x * nx, dy = l0.y * nx, dz = l0.z * nx;
        dx = dx + l1.x * ny; dy = dy + l1.y * ny; dz = dz + l1.z * ny;
        dx = dx + l2.x * nz; dy = dy + l2.y * nz; dz = dz + l2.z * nz;
        dx = larger(dx, 0.0f); dy = larger(dy, 0.0f); dz = larger(dz, 0.0f);
        Real cr = ambient.x + c0.x * dx, cg = ambient.y + c0.y * dx, cb = ambient.z + c0.z * dx;
        cr = cr + c1.x * dy; cg = cg + c1.y * dy; cb = cb + c1.z * dy;
        cr = cr + c2.x * dz; cg = cg + c2.y * dz; cb = cb + c2.z * dz;
        cr = smaller(cr, 128.0f); cg = smaller(cg, 128.0f); cb = smaller(cb, 128.0f);
        const std::uint32_t red = vufast::ftoi_word(cr, 1.0f), green = vufast::ftoi_word(cg, 1.0f), blue = vufast::ftoi_word(cb, 1.0f);
        colours[i] = ((red & 0xFFu) << 24) | ((green & 0xFFu) << 16) | ((blue & 0xFFu) << 8) | alpha;
        const Real mx = (q8.x * nx + q9.x * ny) + q10.x * nz, my = (q8.y * nx + q9.y * ny) + q10.y * nz;
        uv[0] = static_cast<float>(hu + mx * hu);
        uv[1] = static_cast<float>(hv - my * hv);
    }
}

// The shaders the lists bring (an MPG in front of a list whose shader is not the one before it: a hundred a frame),
// kept back: a part taken from the stream (part_hook) never runs its shader, it only has to know which it is, and
// that is known from where the shader's code lies in the game's memory. A row is what VU1's memory holds at an
// address, or is to hold once something runs a program there (`tag`: the list's tag that brings it, not sent yet);
// VIF1 says when it is about to run or load a program (vif.hpp, set_program_watch), and the rows not sent go first.
// The rows' sum (`key`) is what part_hook keeps its findings about the code by. With more addresses than rows, or
// T5_PROGRAMS=0, every MPG is sent where it stands.
struct Programs {
    struct Row {
        std::uint32_t address = 0, source = 0, count = 0, tag = 0;
        bool waits = false;
    };
    Row rows[16];
    std::uint32_t used = 0, key = 0, unknown = 0x80000000u;
    bool off = false, sending = false;
    void sum() {
        std::uint32_t k = 0x811C9DC5u;
        for (std::uint32_t i = 0; i < used; ++i) k = ((k ^ rows[i].address) * 0x01000193u ^ rows[i].source) * 0x01000193u ^ rows[i].count;
        key = k;
    }
    Row *row(std::uint32_t address) {
        for (std::uint32_t i = 0; i < used; ++i)
            if (rows[i].address == address) return &rows[i];
        if (used == 16) return nullptr;
        rows[used].address = address;
        return &rows[used++];
    }
} g_programs;

// The programs a model's list runs, as one number: the rows that hold the kernel (0), the setup program (0x128), the
// list's shader and its skinning routine. (All the rows' key went into a whole list's: a fight's effects and its
// sprites load their shaders at 0x2800 in turn, and with each of them every model's list was another list, not yet
// written down: two to four dozen lists a frame went the usual way for it, more as the fight went on.)
std::uint32_t list_code(std::uint32_t shader_at, std::uint32_t first) {
    static struct Memo {
        std::uint32_t key = 0, shader_at = ~0u, first = ~0u, code = 0;
    } memo[8];
    const Programs &p = g_programs;
    Memo &m = memo[(shader_at ^ first * 5u ^ p.key) & 7u];
    if (m.key == p.key && m.shader_at == shader_at && m.first == first) return m.code;
    std::uint32_t k = 0x811C9DC5u;
    for (std::uint32_t i = 0; i < p.used; ++i) {
        const std::uint32_t a = p.rows[i].address, n = p.rows[i].count;
        const auto holds = [&](std::uint32_t at) { return at >= a && at - a < n; };
        if (holds(0u) || holds(0x128u / 8u) || holds(shader_at) || (first && holds(first))) k = ((k ^ a) * 0x01000193u ^ p.rows[i].source) * 0x01000193u ^ n;
    }
    m.key = p.key;
    m.shader_at = shader_at;
    m.first = first;
    m.code = k;
    return k;
}

// The rows that wait go into VU1's memory.
void send_programs() {
    Programs &p = g_programs;
    if (p.sending) return;
    p.sending = true;
    for (std::uint32_t i = 0; i < p.used; ++i) {
        Programs::Row &row = p.rows[i];
        if (!row.waits) continue;
        row.waits = false;
        vif::load_program1(row.address, reinterpret_cast<const std::uint32_t *>(g_ram + row.source), row.count);
    }
    p.sending = false;
}
// (VIF1 loads a program: what its address holds from now on)
void program_loading(std::uint32_t address, const std::uint32_t *data, std::uint32_t count) {
    Programs &p = g_programs;
    Programs::Row *const row = p.row(address);
    if (!row) {
        p.off = true;
        return;
    }
    const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(data), ram = reinterpret_cast<std::uintptr_t>(g_ram);
    // (data that does not lie in the game's memory is nothing to know a program by: a number of its own)
    row->source = at >= ram && at - ram < kRamSize ? static_cast<std::uint32_t>(at - ram) : ++p.unknown;
    row->count = count;
    row->waits = false;
    p.sum();
}

// A part no bone moves that reaches nearer than the nearest depth: the game's programs leave out every triangle with
// a vertex there, the transform unit cuts such a triangle at its near plane and draws what is left of it, which is
// what is seen of it. So a part is not asked how near it comes: it is a kept list like any other, and its list is
// drawn whole. T5_NEAR=cut: asked, and such a part's list is made anew every frame with the game's triangles left out.
const bool g_near_cut = ps2::os::env("T5_NEAR") == "cut";
// T5_ALPHA=baked: a coloured part's list holds its alpha times the material's, and is made anew when that changes.
const bool g_alpha_scaled = ps2::os::env("T5_ALPHA") != "baked";

// The first part's findings for the parts after it of the same list (part_hook).
struct ListState {
    bool valid = false, skinned = false, alpha_kept = false, clip = false, draw = false;
    bool palette = false;  // (skingx: the strip's matrix palette, SkinGx)
    std::uint32_t runs = 0, code = 0, alpha = 0;
    vu::ProgramFn shader = nullptr;
    const Kind *kind = nullptr;
    gs::StripSpace space;
    Real wx = 0, wy = 0, wz = 0, w0 = 0;  // (Cuts: the depth of a place, for the ball round a part no bone moves)
} g_list;

// ---- a list whose parts are all kept ---------------------------------------------------------------------------------------
// A model's list is the same run of parts every frame, and once each of them is a list of GX's commands (Kept) the
// frame's work on it is the same too: the matrix, the lights and the GS's registers out of the list's blocks, the
// bones, and each part's list called. What a list was found to be is kept by where its vertices lie (Whole): which
// kept part stands at which word of the stream, under which shader. body_hook draws such a list from that (whole_draw)
// without VIF1 and without VU1: nothing is unpacked, the setup program's walk does not run, no part comes by the hook.
// What a list is, is written down while it goes the usual way (Record: every part of the stream taken from a kept
// list, nothing else in the stream). T5_WHOLE=0: every list the usual way.
constexpr std::uint32_t kWholeParts = 48, kWholes = 2048, kWholePool = 8192;
struct Whole {
    const std::uint32_t *stream = nullptr;
    std::uint32_t words = 0, code = 0;
    std::uint16_t first = 0, shader_at = 0;
    const Kind *kind = nullptr;
    vu::ProgramFn shader = nullptr;
    bool scroll = false, clip = false;
    std::uint8_t count = 0, room = 0;  // its parts, and how many it has room for
    std::uint16_t parts = 0;           // where they stand in g_whole_parts
    std::uint32_t used = 0;            // the frame it was last drawn or written down in
};
// (a part of a list: the kept part's number, and how many words of NOPs stand before it in the stream)
struct WholePart {
    std::uint16_t part, gap;
};
Whole g_wholes[kWholes];
WholePart g_whole_parts[kWholePool];
std::uint32_t g_whole_parts_used = 0;
// The list with these vertices under this shader (the same vertices come under more than one: a surface and the
// environment map over it), or where it would be written down (of four places the first that is free, or the first).
inline Whole &whole_of(const std::uint32_t *stream, std::uint32_t code, std::uint32_t first, std::uint32_t shader_at) {
    const std::uint32_t slot = ((static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stream) >> 4) ^ (code * 0x9E3779B1u) ^ (shader_at << 7) ^ first) * 2654435761u) >> 21;
    // (not there: a free place of its sixteen, else the list not drawn for longest. The first of its four was given
    // up whatever it held: as the table filled with the lists of scenes gone by, the lists of the frame took each
    // other's places in turn, twenty to thirty of them a frame going the usual way for it.)
    Whole *free = nullptr, *oldest = nullptr;
    for (std::uint32_t i = 0; i < 16; ++i) {
        Whole &w = g_wholes[(slot + i) & (kWholes - 1u)];
        if (w.stream == stream && w.code == code && w.first == first && w.shader_at == shader_at) return w;
        if (!w.stream && !free) free = &w;
        if (!oldest || w.used < oldest->used) oldest = &w;
    }
    return free ? *free : *oldest;
}
struct Record {
    bool on = false, plain = true;
    std::uint32_t calls = 0, count = 0, words = 0;
    const std::uint32_t *base = nullptr;
    std::uint16_t part[kWholeParts];
    std::uint32_t at[kWholeParts];
} g_record;
// (a part the hook took: from this kept list, at this place of the stream; no kept list, or anything else: not such a list)
inline void record_part(const Kept *kept, const std::uint32_t *w) {
    Record &rec = g_record;
    if (!rec.on) return;
    if (!kept || rec.count == kWholeParts || w < rec.base || w >= rec.base + rec.words) {
        rec.plain = false;
        return;
    }
    rec.part[rec.count] = static_cast<std::uint16_t>(kept - g_kept);
    rec.at[rec.count] = static_cast<std::uint32_t>(w - rec.base);
    ++rec.count;
}

// The angular reflection map's texture coordinates (t5::ShaderSt::Angular4, docs/tekken5-shaders.md): n = M4-6 N,
// e = M54 - M4-7 P, R = 2 (n.e) n - e, r = (2/pi) atan(|R.xz| / |R.y|), s = 0.5 + 0.5 r R.x / |R.xz|,
// t = 0.5 + 0.5 r R.z / |R.xz| (times the texture's size). The quadwords 4-7 and 54 are the list's (0x0240, 0x02D8,
// 0x1090 in setup_run). (The console's arctangent is its own polynomial: the host's here.)
struct Angular {
    float m[4][3], eye[3], su, sv;
    Angular(std::uint8_t *mem, float su_, float sv_) : su(su_), sv(sv_) {
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 3; ++k) m[c][k] = ldf(quad(mem, 4 + c) + k * 4);
        for (int k = 0; k < 3; ++k) eye[k] = ldf(quad(mem, 54) + k * 4);
    }
    void st(const std::uint32_t *position, const std::uint32_t *normal, VuFloat *out) const {
        const float px = le_float(position), py = le_float(position + 1), pz = le_float(position + 2);
        const float nx0 = le_float(normal), ny0 = le_float(normal + 1), nz0 = le_float(normal + 2);
        float n[3], e[3];
        for (int k = 0; k < 3; ++k) {
            n[k] = m[0][k] * nx0 + m[1][k] * ny0 + m[2][k] * nz0;
            e[k] = eye[k] - (m[0][k] * px + m[1][k] * py + m[2][k] * pz + m[3][k]);
        }
        const float d2 = 2.0f * (n[0] * e[0] + n[1] * e[1] + n[2] * e[2]);
        const float rx = d2 * n[0] - e[0], ry = d2 * n[1] - e[1], rz = d2 * n[2] - e[2];
        const float h2 = rx * rx + rz * rz;
        float s = 0.5f, t = 0.5f;
        if (h2 > 0.0f) {
            // (atan2(h, |R.y|) in [0, pi/2] by a polynomial of the smaller over the larger, 1e-5 off at most; 1 / h by
            // the processor's estimate: the C library's arctangent and square root were a quarter of a millisecond)
            const float inv_h = vufast::rsqrt_positive(h2), h = h2 * inv_h, ay = std::fabs(ry);
            const bool steep = h > ay;
            const float a = steep ? ay / h : h / ay, a2 = a * a;
            const float atan_a = a * (0.9998660f + a2 * (-0.3302995f + a2 * (0.1801410f + a2 * (-0.0851330f + a2 * 0.0208351f))));
            const float angle = steep ? 1.5707963f - atan_a : atan_a;
            const float k = 0.5f * 0.63662f * angle * inv_h;
            s += rx * k, t += rz * k;
        }
        out[0] = s * su, out[1] = t * sv;
    }
};

bool part_hook(const vif::Ahead &ahead, vif::Taken &taken) {
    if (g_record.on) ++g_record.calls;
    if (ahead.mode != 0 || (ahead.col[0] & 0x8000u) || !(ahead.row[3] & 0x8000u) || ahead.count < 16) {
        if (g_refused.on() && ahead.count >= 4) {
            char why[96];
            std::snprintf(why, sizeof why, "not the stream's form (mode %u, col %08X, row3 %08X, %s)", ahead.mode, ahead.col[0], ahead.row[3], ahead.count < 16 ? "short" : "long");
            g_refused.note(why, g_vu1_mem, ahead.count);
        }
        return false;
    }
    // (the program of the part before runs first, as it would before this part's MSCAL: it leaves the packets' places)
    vif::flush(1);
    const spans::Span span(spans::kPartHook);
    spans::Laps lap;
    std::uint8_t *const mem = g_vu1_mem;
    Vu0Regs &r = vu::regs1();
    // What the kernel and the shader leave behind them: the packet's tag, the kernel's registers, the two packets'
    // places changed over.
    const auto leave = [&](std::uint32_t count, std::uint32_t words) {
        finish_tag(r, mem, count);
        r.vi[6] = static_cast<std::uint16_t>(ld16(quad(mem, 57) + 12));
        r.vi[7] = static_cast<std::uint16_t>(ld16(quad(mem, 57) + 8));
        r.vi[3] = static_cast<std::uint16_t>(ld16(quad(mem, 58) + 4));
        r.vi[14] = static_cast<std::uint16_t>(ld16(quad(mem, 56) + 12));
        r.vi[15] = 0x0080u / 8u;
        const std::uint32_t one = ld16(quad(mem, 55) + 12), other = ld16(quad(mem, 56) + 12);
        vu_st32(quad(mem, 56) + 12, one);
        vu_st32(quad(mem, 55) + 12, other);
        r.vi[1] = static_cast<std::uint16_t>(one);
        r.vi[2] = static_cast<std::uint16_t>(other);
        r.tpc = 0x0118u;
        taken.words = words;
        taken.cycle = 0x0101u;
        taken.mask = 0;
        taken.code = 0x14000000u;
    };
    // A list's parts come one after the other under one setup: the shader, the material, the GS's registers, the matrix
    // and the lights of the first are the others' too, and no program of VU1 runs between them (g_list is the first
    // part's findings, for as long as none has). A part after the first that is kept is then its vertices moved by
    // their bones, if bones move it, and its list called: nothing is looked up, written to the GS or sent to the
    // transform unit again. Whatever is not that plain (not kept, another texture's size, too near the eye, a list
    // that cannot be called) goes the whole way below.
    static const bool short_way = ps2::os::env("T5_LIST_PARTS") != "0";  // (T5_LIST_PARTS=0: every part the whole way)
    if (short_way && g_list.valid && g_list.runs == vu::runs1() && g_list.code == vu::code_generation1()) {
        const std::uint32_t *const w = ahead.words;
        const std::uint32_t slot = static_cast<std::uint32_t>((reinterpret_cast<std::uintptr_t>(w) >> 2) * 2654435761u) >> 21;
        Kept *kept = nullptr;
        for (std::uint32_t i = 0; i < kProbe; ++i) {
            Kept &k = g_kept[(slot + i) & (kKept - 1)];
            if (k.start == w && k.shader == g_list.shader && (!g_list.alpha_kept || k.alpha == g_list.alpha) && (k.skin != nullptr) == g_list.skinned) {
                kept = &k;
                break;
            }
        }
        bool plain = kept && kept->list.at && kept->words <= ahead.count && w[6] == kept->sample[0] && w[kept->words / 2u] == kept->sample[1] &&
                     ((++kept->uses & 31u) != 0 || stream_sum(w, kept->words) == kept->sum) && kept->textured == g_list.space.textured &&
                     kept->su == g_list.space.su && kept->sv == g_list.space.sv;
        if (plain && g_list.kind && g_list.kind->angular && ps2::frame_count() - kept->born >= kAngularFrames) plain = false;
        // (a projected part: its matrix is looked at the long way)
        if (plain && g_list.kind && g_list.kind->projected) plain = false;
        if (plain && !g_list.skinned && !g_list.clip && (g_near_cut || (g_list.kind && g_list.kind->near_cut))) {
            const Real depth = g_list.w0 + g_list.wx * kept->centre[0] + g_list.wy * kept->centre[1] + g_list.wz * kept->centre[2];
            const Real reach = Real(kept->radius) * kept->radius * (g_list.wx * g_list.wx + g_list.wy * g_list.wy + g_list.wz * g_list.wz);
            plain = depth > 0 && depth * depth > reach;
        }
        if (plain) {
            // (this frame's before anything else: a texture bound on the way may run short of heap, and give_back lets
            // go of no part this frame has used)
            kept->frame = ps2::frame_count();
            const std::uint32_t count = kept->count;
            r.vi[2] = static_cast<std::uint16_t>(ld16(quad(mem, 55) + 12));
            if (g_list.draw && g_list.skinned && (kept->skin->gx != 0) != g_list.palette) {
                plain = false;  // (made for the other way: made again below)
            } else if (g_list.draw && g_list.palette) {
                plain = skin_gx_draw(kept->skin, kept->list, mem);
            } else if (g_list.draw) {
                if (g_list.skinned) {
                    float *const out = static_cast<float *>(gs::strip_room(count * 24u));
                    if (out) {
                        skin_part(kept->skin, out, mem, count);
                        gs::strip_arrays(out, 24, nullptr, count);
                    } else {
                        plain = false;
                    }
                }
                plain = plain && gs::strip_again(kept->list);
            }
            if (plain) {
                kept->frame = ps2::frame_count();
                ++g_part_stats.again;
                ++g_part_stats.taken;
                record_part(kept, w);
                leave(count, kept->words);
                return true;
            }
        }
    }
    const std::uint32_t first = ld16(quad(mem, 49) + 4), second = ld16(quad(mem, 50) + 4), shader_at = ld16(quad(mem, 49));
    PartStats &stats = g_part_stats;
    // (a model marked for the game's clipping pass: that pass cuts the triangles its shader leaves out to the window
    // and the nearest depth, which is what the transform unit does with every triangle; 8 in T5_PARTS)
    const bool clip = clipped(mem);
    // (a part whose texture moves: the routine at 0x13E8 adds a step to every vertex's coordinates, which is a matrix
    // of the coordinate's own for the transform unit; 16 in T5_PARTS. Its number says where a vertex's coordinates
    // lie: 3, as the stream's form has them.)
    if ((second && ((second != 3u && second != 4u) || !(parts_which() & 16u))) || (clip && !(parts_which() & 8u)) || check_on() || measure()) {
        g_refused.note("second routine", mem, ahead.count);
        ++stats.other;
        return false;
    }
    const bool skinned = first != 0;
    // The kernel, the skinning routine and the shader as VU1's code has them: looked up once for a state of the code
    // and the three places a part names them at (the code changes when the game sends another shader).
    // (the code is known by the programs' rows, g_programs, where those are kept: a shader that waits there is sent
    // when it is first met, and what is found of it stays for every time the rows are the same again)
    struct Found {
        std::uint32_t code = 0, first = ~0u, shader_at = ~0u;
        bool ok = false, scroll = false;
        vu::ProgramFn shader = nullptr;
        const Kind *kind = nullptr;
    };
    static Found founds[64];
    const bool by_rows = !g_programs.off;
    // (by the rows this part's programs lie in, not by all of them: a shader that comes and goes at another address
    // is no reason to send the programs and look this one up again)
    const std::uint32_t code_now = by_rows ? list_code(shader_at, first) : vu::code_generation1();
    Found &found = founds[by_rows ? ((code_now ^ (first * 0x9E3779B1u) ^ (shader_at * 0x85EBCA6Bu)) >> 7) & 63u : 0u];
    if (found.code != code_now || found.first != first || found.shader_at != shader_at) {
        send_programs();
        found.code = by_rows ? code_now : vu::code_generation1();
        found.first = first;
        found.shader_at = shader_at;
        found.ok = vu::program_at(0) == &kernel && (!skinned || ((parts_which() & 2u) && vu::program_at(first * 8u) == &skin));
        static const std::uint32_t kScroll[2][2] = {{0x13E8u, 0x88u}, {0u, 0u}};
        found.scroll = vu::body_hash(g_vu1_code, kScroll) == 0x8F49B0DCu;
        found.shader = found.ok ? vu::program_at(shader_at * 8u) : nullptr;
        found.kind = nullptr;
        for (const Kind &k : kKinds)
            if (k.shader == found.shader && (k.when == 0 || (k.when > 0) == (coloured_mode() == 2))) found.kind = &k;
        // (a shader no body stands for: by what it computes, from the table)
        if (!found.kind && found.shader) found.kind = table_kind(vu::key_at(shader_at * 8u), found.shader);
        // (a look-up can find a program anew and so count the code as changed: what is kept is for the code as it is now)
        if (!by_rows) found.code = vu::code_generation1();
    }
    if (!found.ok || (second && !found.scroll)) {
        g_refused.note("kernel or skin", mem, ahead.count);
        ++stats.other;
        return false;
    }
    const vu::ProgramFn shader = found.shader;
    const Kind *const kind = found.kind;
    // (colours that are worked out here every frame: only for a part bones move, whose vertices are anyway;
    // vertices that bring their colours: only for one they do not)
    if (!kind || !hardware(kind->hardware) || (second && kind->look == Look::Env) || (second && second != kind->st_q) || (kind->plain31 && ld16(quad(mem, 31) + 12) != 0) ||
        (kind->plain47 && ld16(quad(mem, 47) + 8) != 0) ||
        ((kind->look == Look::Shiny || kind->look == Look::Env) && !skinned) || ((kind->look == Look::Coloured || kind->look == Look::Flat) && skinned)) {
        if (g_refused.on()) {
            // (which program it is, by its key, and what stood in the way)
            char why[160];
            std::snprintf(why, sizeof why, "%s (key %016llX, %s, mode %d, second %u, skinned %d, q31 %04X, q47 %04X)", !kind ? "no kind" : "kind's conditions",
                          static_cast<unsigned long long>(vu::key_at(shader_at * 8u)), shader ? "compiled" : "no program", coloured_mode(), second, skinned ? 1 : 0,
                          ld16(quad(mem, 31) + 12), ld16(quad(mem, 47) + 8));
            g_refused.note(why, mem, ahead.count);
        }
        if (static const bool dump = !ps2::os::env("T5_OTHER_DUMP").empty(); dump) {
            static int said = 0;
            if (said++ < 12) {
                std::fprintf(stderr, "[t5] other shader %016llX: %u vertices, skinned %d, quadwords 32-35:", static_cast<unsigned long long>(vu::key_at(shader_at * 8u)), ahead.count, skinned ? 1 : 0);
                for (unsigned q = 32; q < 36; ++q) std::fprintf(stderr, " [%g %g %g %g]", ldf(quad(mem, q)), ldf(quad(mem, q) + 4), ldf(quad(mem, q) + 8), ldf(quad(mem, q) + 12));
                std::fprintf(stderr, " 48: [%g %g %g %g]\n", ldf(quad(mem, 48)), ldf(quad(mem, 48) + 4), ldf(quad(mem, 48) + 8), ldf(quad(mem, 48) + 12));
            }
        }
        ++stats.other;
        return false;
    }
    const Look look = kind->look;
    // A highlight shader's part (`shine`): its colours are the lit ones and a highlight added by the texture's function
    // from the vertex's alpha. Worked out here for every vertex of every frame they are a seventh of what the parts
    // cost; the transform unit lights the part instead, as it does the lit ones, from the same rows and colours, and
    // the highlight is left out (the Wii is not asked to be the console: T5_HIGHLIGHTS=1 works them out as before).
    static const bool highlights = ps2::os::env("T5_HIGHLIGHTS") == "1";
    const bool shine = look == Look::Shiny, shiny = shine && highlights;
    // An environment map's part (lit_env): the transform unit lights it and makes the texture's coordinates from the
    // normals, as it does for the lit parts (gs.hpp, StripTransform's env). T5_ENV=cpu: its colours and coordinates
    // are worked out here for every vertex of every frame, as they were.
    static const bool env_cpu = ps2::os::env("T5_ENV") == "cpu";
    const bool env_hw = look == Look::Env && !env_cpu, env = look == Look::Env && env_cpu;
    const bool lit = look == Look::Lit || (shine && !shiny) || env_hw;
    // (skingx: a lit part bones move, its colours and coordinates the transform unit's alone: SkinGx)
    const bool palette = skin_gx() && skinned && (look == Look::Lit || (shine && !shiny));
    const std::uint8_t *const material = quad(mem, 48);
    const std::uint32_t tag_y = vu_ld32(material + 4), tag_z = vu_ld32(material + 8);
    if (!strip_tag(tag_y, tag_z) || !gs::strip_backend()) {
        g_refused.note("tag", mem, ahead.count);
        ++stats.other;
        return false;
    }
    // The material's alpha: for the lit, the flat and the env parts every vertex's (times 128); for the coloured ones
    // the scale of the vertices' own, in 65536ths. A list that holds colours is kept for one alpha.
    // (A coloured part's scale that is no more than one is the transform unit's to multiply by, alpha_by of 255: its
    // list holds the vertices' own alpha and is one list for every scale. The moonlit field's eighty parts fade a
    // little every frame, and each was made anew for it: a third of that stage's frame on the console.)
    const float alpha_scale = ldf(material + 12);
    const bool scaled = look == Look::Coloured && g_alpha_scaled && alpha_scale >= 0.0f && alpha_scale <= 1.0f;
    const std::uint32_t alpha_by = scaled ? static_cast<std::uint32_t>(alpha_scale * 255.0f + 0.5f) : 0u;
    const std::uint32_t alpha = scaled ? 65536u
                                : look == Look::Coloured ? (alpha_scale >= 0.0f && alpha_scale <= 255.0f ? static_cast<std::uint32_t>(alpha_scale * 65536.0f + 0.5f) : 65536u)
                                : shine ? 0u
                                        : gs::strip_alpha(vufast::ftoi_word(Real(alpha_scale) * 128.0f, 1.0f) & 0xFFu);
    const bool alpha_kept = look == Look::Coloured || look == Look::Flat;

    // the part: one that was kept, or the stream read
    const std::uint32_t *const w = ahead.words;
    const std::uint32_t slot = static_cast<std::uint32_t>((reinterpret_cast<std::uintptr_t>(w) >> 2) * 2654435761u) >> 21;
    Kept *kept = nullptr;
    for (std::uint32_t i = 0; i < kProbe; ++i) {
        Kept &k = g_kept[(slot + i) & (kKept - 1)];
        if (k.start == w && k.shader == shader && (!alpha_kept || k.alpha == alpha) && (k.skin != nullptr) == skinned) {
            kept = &k;
            break;
        }
    }
    // (a projected part's matrix, where the lights' colours stand: one with a fourth row to divide by is the game's)
    const Projected projected = kind->projected ? projected_of(quad(mem, 32)) : Projected{};
    if (static const bool dump = !ps2::os::env("T5_OTHER_DUMP").empty(); dump && kind->projected) {
        static int said = 0;
        if (said++ < 10)
            std::fprintf(stderr, "[t5] projected: frame %u key %08X kept %08X columns %08X %08X | %08X %08X | %08X %08X\n", static_cast<unsigned>(ps2::frame_count()), projected.key,
                         kept ? kept->projected : 0u, vu_ld32(quad(mem, 32)), vu_ld32(quad(mem, 32) + 4), vu_ld32(quad(mem, 33)), vu_ld32(quad(mem, 33) + 4), vu_ld32(quad(mem, 34)),
                         vu_ld32(quad(mem, 34) + 4));
    }
    if (kind->projected && !projected.ok) {
        g_refused.note("projected with a divisor", mem, ahead.count);
        ++stats.other;
        return false;
    }
    // (still the stream it was made of: two of its words every time, all of it now and then)
    if (kept && (kept->words > ahead.count || w[6] != kept->sample[0] || w[kept->words / 2u] != kept->sample[1] || (skinned && (kept->skin->gx != 0) != palette) ||
                 ((++kept->uses & 31u) == 0 && stream_sum(w, kept->words) != kept->sum) || kept->projected != projected.key ||
                 (kind && kind->angular && ps2::frame_count() - kept->born >= kAngularFrames))) {
        let_go(*kept);
        kept = nullptr;
    }
    // (a part found is this frame's at once: the GS's registers written below may bind a texture that runs short of heap,
    // and give_back, asked for room then, lets go of no part this frame has used. Let go under the hook's feet, its
    // vertices' arrays were gone: the console's crash in a fight, where the heap is short and Dolphin's is not)
    if (kept) kept->frame = ps2::frame_count();
    lap(0xA001u);
    Part part;
    SkinSource *source = nullptr;  // (made here, and not kept yet; so the next two)
    float *tint = nullptr;
    std::uint16_t *order = nullptr;
    std::uint32_t listed = 0;
    const auto drop = [&] {
        skin_release(source);
        std::free(tint);
        std::free(order);
        source = nullptr;
        tint = nullptr;
        order = nullptr;
    };
    // The stream read, for a part that is not kept (any more). False: not one of these.
    const auto read = [&]() -> bool {
        if (!parse(w, ahead.count, part, kind->st_q) || (part.weights != nullptr) != skinned) return false;
        if (look == Look::Coloured ? !part.colours : look != Look::Flat && !part.normals) return false;
        if (kind->angular && !part.normals) return false;
        if (kind->vcol && !part.colours) return false;
        if (!skinned) return make_room(part.count * 40u);
        if (!(source = palette ? skin_source_gx(part) : skin_source(part))) return false;
        if (shiny && (kind->tint || kind->own)) {
            // (a part without colours of its own: what the unpacking leaves where they would lie is not known here)
            if (!part.colours || !(tint = static_cast<float *>(std::malloc(part.count * 16u)))) return false;
            for (std::uint32_t i = 0; i < part.count * 4u; ++i) tint[i] = static_cast<float>(reinterpret_cast<const std::uint8_t *>(part.colours)[i]);
        }
        if (env) {
            // the order of the list's vertices, from a strip writer that is given each vertex's number
            static std::uint32_t numbers[kMost * 2 + 8];
            gs::StripWriter writer;
            writer.each = 1;
            writer.out = numbers;
            writer.wind = kind->cull;
            for (std::uint32_t i = 0; i < part.count; ++i) *writer.where(part.flag[i] != 0) = i;
            listed = writer.put;
            if (!(order = static_cast<std::uint16_t *>(std::malloc(listed * 2u + 2u)))) return false;
            for (std::uint32_t i = 0; i < listed; ++i) order[i] = static_cast<std::uint16_t>(numbers[i]);
        }
        return true;
    };
    if (!kept && !read()) {
        drop();
        g_refused.note("form", mem, ahead.count);
        ++stats.not_parsed;
        return false;
    }

    lap(0xA002u);
    vufast::enter1(r);
    if (shine) {
        // what a highlight shader does before its first vertex (highlight<> above): the weights, and two bits in the
        // packet's head before that goes out
        const Real factor = kind->factor;
        static const std::uint8_t kFrom[7] = {39, 40, 41, 42, 43, 44, 45}, kTo[7] = {59, 60, 61, 62, 63, 25, 26};
        for (int i = 0; i < 7; ++i) {
            const Vec3 v = load3(quad(mem, kFrom[i]));
            vufast::stfa(quad(mem, kTo[i]) + 12, factor * larger(larger(Real(v.x), Real(v.y)), Real(v.z)));
        }
        std::uint8_t *const head = quad(mem, ld16(quad(mem, 55) + 12) + 2u) + 4;
        vu_st32(head, (ld16(head) | 24u) & 0xFFFFu);
    }
    if (kind->tcc_off) {
        // (what the shader does before its first vertex: the texture's alpha off in the head's TEX0)
        std::uint8_t *const head = quad(mem, ld16(quad(mem, 55) + 12) + 2u) + 4;
        vu_st32(head, ld16(head) & 0xFFFBu);
    }
    // (a highlight shader loads the matrix itself, from quadwords 0 to 3)
    const Transform transform = shine ? Transform(r, mem, Transform::Loaded{}) : Transform(r, mem);
    // A part no bone moves: the ball round its vertices is all further than the nearest depth, or the part goes the
    // usual way, where every vertex is looked at (Cuts). (A part bones move is a fighter's: what of it comes that near
    // the transform unit cuts at its near plane, where the game's programs would leave whole triangles out.)
    float centre[3] = {0, 0, 0}, radius = 0;
    bool near = false;
    if (!skinned && !clip && (g_near_cut || kind->near_cut)) {
        if (kept) {
            centre[0] = kept->centre[0], centre[1] = kept->centre[1], centre[2] = kept->centre[2];
            radius = kept->radius;
        } else {
            float low[3], high[3];
            for (int k = 0; k < 3; ++k) low[k] = high[k] = le_float(part.positions + k);
            for (std::uint32_t i = 1; i < part.count; ++i)
                for (int k = 0; k < 3; ++k) {
                    const float v = le_float(part.positions + i * 3 + k);
                    low[k] = v < low[k] ? v : low[k];
                    high[k] = v > high[k] ? v : high[k];
                }
            float far2 = 0;
            for (int k = 0; k < 3; ++k) centre[k] = (low[k] + high[k]) * 0.5f;
            for (std::uint32_t i = 0; i < part.count; ++i) {
                float d2 = 0;
                for (int k = 0; k < 3; ++k) {
                    const float d = le_float(part.positions + i * 3 + k) - centre[k];
                    d2 += d * d;
                }
                far2 = d2 > far2 ? d2 : far2;
            }
            radius = __builtin_sqrtf(far2) * 1.0001f;
        }
        const Cuts cuts(transform);
        const Real depth = cuts.w0 + cuts.wx * centre[0] + cuts.wy * centre[1] + cuts.wz * centre[2];
        const Real reach = Real(radius) * radius * (cuts.wx * cuts.wx + cuts.wy * cuts.wy + cuts.wz * cuts.wz);
        if (!(depth > 0 && depth * depth > reach)) {
            // (some of it is too near, or behind the eye: its list is made for this frame, every vertex looked at)
            if (!(parts_which() & 4u)) {
                ++stats.near;
                return false;
            }
            near = true;
        }
    }

    // from here on the part is taken (or, where something says no after all, goes the usual way with its packet's
    // head sent twice, which sets the GS's registers to the same again)
    lap(0xA003u);
    const std::uint32_t count = kept ? kept->count : part.count;
    r.vi[2] = static_cast<std::uint16_t>(ld16(quad(mem, 55) + 12));
    gs::StripSpace space;
    const auto no = [&](const char *why) -> bool {
        g_refused.note(why, mem, ahead.count);
        drop();
        ++stats.other;
        return false;
    };
    if (!head_registers(r, mem, tag_y, tag_z, space, env_hw) && !kick_head(r, mem, tag_y, tag_z, space, env_hw)) return no("head");
    lap(0xA004u);
    Kept *used = kept;  // (the kept list the part was drawn from, or became)
    if (space.draw) {
        // The matrix and the lights for the transform unit: made of VU1's registers (a highlight shader's matrix of
        // quadwords 0 to 3), which only a program of VU1 writes, so they are what they were for the part before
        // while none has run since.
        static gs::StripTransform t;
        static std::uint32_t made_at = ~0u;
        static bool made_lit = false, made_loaded = false;
        if (made_at != vu::runs1() || made_lit != lit || made_loaded != shine) {
            made_at = vu::runs1();
            made_lit = lit;
            made_loaded = shine;
            transform.rows(t);
            if (lit) lights(t, reg(r, 21), reg(r, 22), reg(r, 23), reg(r, 24), reg(r, 25), reg(r, 26), reg(r, 27));
            else unlit(t);
        }
        t.alpha = lit ? alpha : alpha_by;
        t.scaled = scaled ? 1 : 0;
        t.tinted = kind->vcol ? 1 : 0;
        // (the texture's step: quadword 51's x and y times quadword 50's z and w, as the routine at 0x13E8 makes it)
        t.scroll[0] = second ? ldf(quad(mem, 51)) * ldf(quad(mem, 50) + 8) * space.su : 0.0f;
        t.scroll[1] = second ? ldf(quad(mem, 51) + 4) * ldf(quad(mem, 50) + 12) * space.sv : 0.0f;
        // (a projected part: the matrix's last column is the coordinates' step)
        if (kind->projected) t.scroll[0] = projected.s[3] * space.su, t.scroll[1] = projected.t[3] * space.sv;
        t.lit = lit ? 1 : 0;
        t.cull = kind->cull ? 1 : 0;
        t.indexed = skinned && !env ? 1 : 0;
        t.palette = palette ? 1 : 0;
        t.env = env_hw ? 1 : 0;
        if (env_hw) {
            // (lit_env's coordinates: a half and half the normal's x and y as quadwords 8 to 10 turn it, v downwards)
            const Vec4 q8 = load4(quad(mem, 8)), q9 = load4(quad(mem, 9)), q10 = load4(quad(mem, 10));
            const float hu = 0.5f * space.su, hv = 0.5f * space.sv;
            t.env_rows[0][0] = static_cast<float>(q8.x) * hu, t.env_rows[0][1] = static_cast<float>(q9.x) * hu, t.env_rows[0][2] = static_cast<float>(q10.x) * hu, t.env_rows[0][3] = hu;
            t.env_rows[1][0] = -static_cast<float>(q8.y) * hv, t.env_rows[1][1] = -static_cast<float>(q9.y) * hv, t.env_rows[1][2] = -static_cast<float>(q10.y) * hv, t.env_rows[1][3] = hv;
        }
        if (!gs::strip_transform(t, space)) return no("transform");
        lap(0xA005u);
        // A list of the part's vertices as the stream has them (a part bones move: of their numbers). `cuts`: a
        // vertex too near the eye, and the two after it, end no triangle (Cuts above, of the stream's numbers).
        const auto write_list = [&](bool cuts) -> bool {
            gs::StripWriter *const list = gs::strip_begin(part.count);
            if (!list) return false;
            list->wind = kind->cull;
            const Cuts edge(transform);
            const Angular angular(mem, space.su, space.sv);
            std::uint32_t history = 0;
            for (std::uint32_t i = 0; i < part.count; ++i) {
                bool cut = part.flag[i] != 0;
                if (cuts) {
                    const std::uint32_t *const position = part.positions + i * 3;
                    const Real depth = edge.w0 + edge.wx * le_float(position) + edge.wy * le_float(position + 1) + edge.wz * le_float(position + 2);
                    history = ((history << 1) & 7u) | (depth < 0 ? 1u : 0u);
                    cut = cut || history != 0;
                }
                std::uint32_t *o = list->where(cut);
                // (a lit part's own colour, the lights' material: 128 is one, and so is all above it; the alpha as it is)
                const auto own_colour = [&]() -> std::uint32_t {
                    const std::uint8_t *const c = reinterpret_cast<const std::uint8_t *>(part.colours + i);
                    const auto twice = [](std::uint32_t v) { return v >= 0x80u ? 255u : v * 2u; };
                    return (twice(c[0]) << 24) | (twice(c[1]) << 16) | (twice(c[2]) << 8) | gs::strip_alpha(c[3]);
                };
                if (skinned) {
                    *o++ = (i << 16) | i;
                    if (kind->vcol) *o++ = own_colour();
                } else {
                    const std::uint32_t *const position = part.positions + i * 3;
                    o[0] = le32(position), o[1] = le32(position + 1), o[2] = le32(position + 2);
                    if (lit) {
                        const std::uint32_t *const normal = part.normals + i * 3;
                        o[3] = le32(normal), o[4] = le32(normal + 1), o[5] = le32(normal + 2);
                        o += 6;
                        if (kind->vcol) *o++ = own_colour();
                    } else if (look == Look::Flat) {
                        o[3] = 0x80808000u | alpha;
                        o += 4;
                    } else {
                        // (four bytes as they lie: red, green, blue, alpha)
                        const std::uint8_t *const c = reinterpret_cast<const std::uint8_t *>(part.colours + i);
                        o[3] = (static_cast<std::uint32_t>(c[0]) << 24) | (static_cast<std::uint32_t>(c[1]) << 16) | (static_cast<std::uint32_t>(c[2]) << 8) |
                               gs::strip_alpha(((c[3] * alpha) >> 16) & 0xFFu);
                        o += 4;
                    }
                }
                if (space.textured && kind->angular) {
                    angular.st(part.positions + i * 3, part.normals + i * 3, reinterpret_cast<VuFloat *>(o));
                } else if (space.textured && kind->projected) {
                    // (the place through the matrix's three columns that stand; the fourth is the strip's step)
                    const float x = le_float(part.positions + i * 3), y = le_float(part.positions + i * 3 + 1), z = le_float(part.positions + i * 3 + 2);
                    *reinterpret_cast<VuFloat *>(o) = (projected.s[0] * x + projected.s[1] * y + projected.s[2] * z) * space.su;
                    *reinterpret_cast<VuFloat *>(o + 1) = (projected.t[0] * x + projected.t[1] * y + projected.t[2] * z) * space.sv;
                } else if (space.textured && !env_hw) {
                    *reinterpret_cast<VuFloat *>(o) = le_float(part.st + i * 2) * space.su;
                    *reinterpret_cast<VuFloat *>(o + 1) = le_float(part.st + i * 2 + 1) * space.sv;
                }
            }
            return true;
        };
        const float *moved = nullptr;
        if (skinned && !palette) {
            // the skinning, into an array the transform unit reads the places and the normals from
            float *const out = static_cast<float *>(gs::strip_room(count * 24u));
            if (!out) return no("room (skin)");
            skin_part(kept ? kept->skin : source, out, mem, count);
            moved = out;
            lap(0xA006u);
        }
        if (env) {
            // The colours and the texture's coordinates change with the normals: a list of whole vertices, every
            // frame's own.
            std::uint32_t *const colours = static_cast<std::uint32_t *>(gs::strip_room(count * 12u));
            const std::uint32_t vertices = kept ? kept->listed : listed;
            // (the writer's room is for twice the strip's vertices and eight: the list has no more)
            gs::StripWriter *const list = colours && vertices ? gs::strip_begin(count) : nullptr;
            if (!list && vertices) return no("room (env)");
            float *const uv = reinterpret_cast<float *>(colours + count);
            env_colours(r, mem, moved, alpha, space.su, space.sv, colours, uv, count);
            if (vertices) {
                typedef std::uint32_t __attribute__((__may_alias__)) Word;
                const Word *const places = reinterpret_cast<const Word *>(moved), *const coordinates = reinterpret_cast<const Word *>(uv);
                const std::uint16_t *const from = kept ? kept->order : order;
                std::uint32_t *o = list->whole(vertices);
                if (space.textured) {
                    for (std::uint32_t i = 0; i < vertices; ++i, o += 6) {
                        const std::uint32_t v = from[i];
                        const Word *const place = places + v * 6u;
                        o[0] = place[0], o[1] = place[1], o[2] = place[2];
                        o[3] = colours[v];
                        o[4] = coordinates[v * 2u], o[5] = coordinates[v * 2u + 1u];
                    }
                } else {
                    for (std::uint32_t i = 0; i < vertices; ++i, o += 4) {
                        const std::uint32_t v = from[i];
                        const Word *const place = places + v * 6u;
                        o[0] = place[0], o[1] = place[1], o[2] = place[2];
                        o[3] = colours[v];
                    }
                }
                gs::strip_end(count);
            }
            if (kept) ++stats.again;
            lap(0xA007u);
        } else if (near) {
            if (kept && !parse(w, ahead.count, part, kind->st_q)) return no("form (near)");
            if (!write_list(true)) return no("room (near)");
            gs::strip_end(part.count);
            ++stats.near;
            lap(0xA008u);
        } else {
            if (skinned && !palette) {
                std::uint32_t *colours = nullptr;
                if (shiny) {
                    if (!(colours = static_cast<std::uint32_t *>(gs::strip_room(count * 4u)))) return no("room (shine)");
                    const float *const own = kept ? kept->tint : tint;
                    if (kind->tint) highlight_colours<true, false>(mem, moved, own, colours, count);
                    else if (kind->own) highlight_colours<false, true>(mem, moved, own, colours, count);
                    else highlight_colours<false, false>(mem, moved, own, colours, count);
                }
                gs::strip_arrays(moved, 24, colours, count);
                lap(0xA009u);
            }
            if (kept && (kept->textured != space.textured || kept->su != space.su || kept->sv != space.sv ||
                         !(palette ? skin_gx_draw(kept->skin, kept->list, mem) : gs::strip_again(kept->list)))) {
                // (made for another texture's size, or not a list that can be called now: made anew)
                let_go(*kept);
                kept = nullptr;
                if (!read()) return no("form (anew)");
            } else if (kept) {
                ++stats.again;
            }
            lap(0xA00Au);
        }
        used = kept;
        if (kept) {
            kept->frame = ps2::frame_count();
        } else if (!near) {
            gs::StripKept made;  // (skingx: its lists, made before it is kept and drawn after)
            if (palette ? !skin_gx_lists(part, skin_gx_of(source), space, kind->cull, made) : !env && !write_list(false)) return no("room (list)");
            // kept where nothing is, or in place of what was not used for longest
            Kept *into = nullptr;
            for (std::uint32_t i = 0; i < kProbe; ++i) {
                Kept &k = g_kept[(slot + i) & (kKept - 1)];
                if (!k.start) {
                    into = &k;
                    break;
                }
                if (!into || k.frame < into->frame) into = &k;
            }
            if (into->start) let_go(*into);
            if (palette) into->list = made;
            else if (!env) gs::strip_keep(into->list);
            ++stats.made;
            if (env || into->list.at) {
                into->start = w;
                into->words = part.words;
                into->count = part.count;
                into->sample[0] = w[6];
                into->sample[1] = w[part.words / 2u];
                into->sum = stream_sum(w, part.words);
                into->uses = 0;
                into->alpha = alpha;
                into->shader = shader;
                into->projected = projected.key;
                into->su = space.su, into->sv = space.sv;
                into->textured = space.textured;
                into->centre[0] = centre[0], into->centre[1] = centre[1], into->centre[2] = centre[2];
                into->radius = radius;
                into->skin = source;
                into->tint = tint;
                into->order = order;
                into->listed = listed;
                source = nullptr;
                tint = nullptr;
                order = nullptr;
                into->frame = ps2::frame_count();
                into->born = into->frame;
                g_kept_bytes += held(*into);
                if (g_kept_bytes > g_kept_most) g_kept_most = g_kept_bytes;
                used = into;
                if (palette) (void)skin_gx_draw(into->skin, into->list, mem);
            }
        }
    }
    lap(0xA00Bu);
    drop();
    ++stats.taken;
    // (what the parts after this one of the same list take over: see the top)
    g_list.valid = !env && !shiny && !near;
    if (g_list.valid) {
        const Cuts cuts(transform);
        g_list.runs = vu::runs1();
        g_list.code = vu::code_generation1();
        g_list.shader = shader;
        g_list.kind = kind;
        g_list.skinned = skinned;
        g_list.palette = palette;
        g_list.alpha_kept = alpha_kept;
        g_list.alpha = alpha;
        g_list.clip = clip;
        g_list.draw = space.draw;
        g_list.space = space;
        g_list.wx = cuts.wx, g_list.wy = cuts.wy, g_list.wz = cuts.wz, g_list.w0 = cuts.w0;
    }
    if (g_list.valid) record_part(used, w);
    else g_record.plain = false;
    leave(count, kept ? kept->words : part.words);
    lap(0xA00Cu);
    return true;
}

const ps2::vu::Program kPrograms[] = {
    {0xA6D41E2C5599B80Eull, &skin, 1},
};

// (wii/tools/vu_body.py <image> <ranges> makes the hash)
const ps2::vu::NativeBody kBodies[] = {
    {0x0000u, 0x8A2CDEE8u, {{0x0000u, 0x128u}}, &kernel},
    {0x0128u, 0x72856FF5u, {{0x0128u, 0x12B8u}}, &setup},
    {0x2800u, 0x0A8AE773u, {{0x2800u, 0x48u}, {0x29B8u, 0x1A0u}}, &lit_fog},
    {0x2800u, 0x887ECFF8u, {{0x2800u, 0x338u}}, &coloured_cull},  // (before coloured_fog's: the first that fits is taken)
    {0x2800u, 0xAECD8554u, {{0x2800u, 0x48u}, {0x29B8u, 0x180u}}, &coloured_fog},
    {0x2800u, 0x18F84627u, {{0x2800u, 0x2F8u}}, &coloured_plain},
    {0x2800u, 0x201F08CBu, {{0x2800u, 0x390u}}, &highlight_coloured},
    {0x2800u, 0xA35E84F0u, {{0x2800u, 0x398u}}, &highlight_own},
    {0x2800u, 0xE59566F3u, {{0x2800u, 0x380u}}, &highlight_plain},
    {0x2800u, 0x40893B09u, {{0x2800u, 0x48u}, {0x29E8u, 0x1D0u}}, &lit_cull},
    {0x2800u, 0xC3B9D3DAu, {{0x2800u, 0x3A0u}}, &highlight_cull},
    {0x2800u, 0xF95BD60Eu, {{0x2800u, 0x48u}, {0x2A18u, 0x200u}}, &lit_env},
    {0x2800u, 0x5C640807u, {{0x2800u, 0x48u}, {0x2A38u, 0x218u}}, &lit_env_cull},
    {0x2800u, 0x14E375ABu, {{0x2800u, 0x50u}, {0x29C0u, 0x170u}}, &flat_fog},
    {0x2800u, 0xEB90EF67u, {{0x2800u, 0x1E0u}}, &screen_copy},
    {0x2800u, 0xC086D062u, {{0x2800u, 0x360u}}, &sprite},
};

// ---- a model's list straight from the DMA's tags --------------------------------------------------------------------------
// The game sends every model's part as a list of its own, called from the frame's chain: the commands of the setup
// program above (matrices, bones, lights, the material, the GS's registers), each an UNPACK in a DMA tag that puts it
// behind the one before at TOPS, then MSCAL 0x128, the part's vertices (a reference to the model's file) and the
// return:
//   [ref: MPG, one or two]  ref/cnt: UNPACK V4-32, V3-32 or V2-32 to TOPS + the sum so far, ...
//   (the last, V2-32 of nine elements, has six in its tag's data; the tag after it, a cnt of one quadword, is the
//   other three: its own two words and its quadword)  cnt 0: MSCAL 0x128  ref: the vertices  ret
// As tags that is a dozen rounds of the DMA and the VIF for every list, a command that waits for the rest of its data
// across a tag, and the setup program reading back what was just unpacked: a quarter of what a model costs. Here the
// list is read where the tags point: the commands are gathered as the memory would hold them, the setup program's
// walk runs on that, and only the vertices go to VIF1 (and with them to part_hook above). Nothing is unpacked to
// TOPS: no program reads a setup's list again once it has run, but for the clipping pass's matrices (0x02A8, 0x02B8),
// and a list with those, or with anything else this does not know, is left to the tags. T5_BODIES=0: every list is.
constexpr std::uint32_t kListMost = 128;
struct Shape;
struct Body {
    std::uint32_t programs[2];  // the places of the tags
    std::uint32_t program_count = 0;
    std::uint32_t stream = 0;   // the tag of the vertices; the ret is the one after it
    std::uint32_t quads = 0;
    std::int32_t flags = -1;    // the list's quadword of the model's flags (0x0760's second), if it has one
    // where the blocks whole_draw reads start in the list (quadwords; -1: the list has none)
    // (kAlpha: the quadword of 0x0728, whose w is the material's alpha before the material's own; kProjected: the
    // six of 0x06A8, a projected shader's matrix in its second to fifth and the same alpha in its first's w)
    enum { kMatrix, kLights, kMaterial, kFog, kBones, kScroll, kRegisters, kEnv, kAlpha, kProjected, kBlocks };
    std::int16_t where[kBlocks];
    // The UNPACKs as the tags have them: where the data lies (little-endian, `lanes` words an element), which
    // quadwords of the list it is, and whether it has been copied into `list` yet. What whole_draw reads is copied
    // when the list is read; the rest (the bones, the blocks only VU1's programs read) when the list goes the usual way.
    struct Piece {
        const std::uint8_t *from, *tail;  // (tail: the registers' last three elements, where the next tag has them)
        std::uint16_t to, num;
        std::uint8_t lanes, copied;
    };
    Piece piece[32];
    std::uint32_t pieces = 0;
    std::uint32_t starts = 0, reads = 0;  // (read_rest: the pieces a routine starts with, and those it copied)
    const std::uint8_t *bones = nullptr;  // the bones' block where its tag has it
    // (a sprite's list: no vertices, but the sprite shader's twelve quadwords in three tags and a return that starts
    // the program; `stream` is then the return's tag) where the three tags' data lies: two quadwords of four words,
    // six of two, four of two
    bool sprite = false;
    const std::uint8_t *sprite_in[3] = {};
    // (a model marked for the game's clipping pass: it brings that pass's two matrices, 0x02A8 and 0x02B8, which only
    // the pass's own programs read, where the UNPACKs put them: such a list is drawn whole or left to its tags)
    bool clip = false;
    // (0x1090 turns quadwords 4-7 and the eye's place, 54, by what they hold: a list that has not set them itself
    // before (0x0240, 0x02D8) has its setup always run, or the eye would not be turned for the lists after it)
    bool turns = false;
    Shape *shape = nullptr;  // (read_list: the Shape the list was found to be, else nullptr; and where its first tag after
    std::uint32_t at = 0;    // the MPG tags is)
    // (a part's record, tekken5_direct.hpp, where a list's tags would stand: its place, else 0; the vertices are then
    // not a tag's but these, and `stream` is 0)
    std::uint32_t direct = 0, direct_data = 0, direct_quads = 0;
    // (a record's bones by their numbers: where the model's bones lie in main memory, else 0; `bones` is then the
    // record's quadword with the count, the numbers in the quadword behind it; and which piece stands for the block)
    std::uint32_t bone_base = 0, bone_piece = 0;
    alignas(16) std::uint8_t list[kListMost * 16];
};
inline void piece_copy(Body &b, Body::Piece &p) {
    if (p.copied) return;
    p.copied = 1;
    typedef std::uint32_t __attribute__((__may_alias__)) Word;
    Word *to = reinterpret_cast<Word *>(b.list + p.to * 16u);
    const std::uint8_t *from = p.from;
    const std::uint32_t most = p.tail ? p.num - 3u : p.num;
    // (a loop for each width: the words of an element are then loads and stores one after the other)
    const auto word = [](const std::uint8_t *q) { return vu_raw(load<std::uint32_t>(q)); };
    switch (p.lanes) {
    case 4:
        for (std::uint32_t i = 0; i < most; ++i, to += 4, from += 16) to[0] = word(from), to[1] = word(from + 4), to[2] = word(from + 8), to[3] = word(from + 12);
        break;
    case 3:
        for (std::uint32_t i = 0; i < most; ++i, to += 4, from += 12) to[0] = word(from), to[1] = word(from + 4), to[2] = word(from + 8);
        break;
    default:
        for (std::uint32_t i = 0; i < most; ++i, to += 4, from += 8) to[0] = word(from), to[1] = word(from + 4);
        break;
    }
    if (p.tail)
        for (std::uint32_t i = 0; i < 3; ++i, to += 4) to[0] = word(p.tail + i * 8u), to[1] = word(p.tail + i * 8u + 4u);
}
// (the whole list in `list`, for the setup program's walk)
inline void body_fill(Body &b) {
    for (std::uint32_t i = 0; i < b.pieces; ++i) piece_copy(b, b.piece[i]);
}

struct Tag {
    std::uint32_t w[4];
    std::uint32_t id() const { return w[0] >> 28; }
    std::uint32_t qwc() const { return w[0] & 0xFFFFu; }
    // (nothing but the kind and the count: no interrupt bit)
    bool plain(std::uint32_t kind) const { return (w[0] >> 16) == (kind << 12); }
};
inline bool tag_at(std::uint32_t at, Tag &t) {
    if (at > kRamSize - 16u) return false;
    for (unsigned k = 0; k < 4; ++k) t.w[k] = load<std::uint32_t>(g_ram + at + k * 4u);
    return true;
}
// Where a tag's data lies in main memory, if it lies there whole.
inline bool data_of(const Tag &t, std::uint32_t at, std::uint32_t &data) {
    if (t.id() == 1) {
        data = at + 16u;
    } else {
        if ((t.w[1] & 0x80000000u) || (t.w[1] & 0x7FFF0000u) == 0x11000000u) return false;
        data = t.w[1] & (kRamSize - 16u);
    }
    return t.qwc() * 16u <= kRamSize - data;
}

// (the steps of a list's way through body_hook and whole_draw, timed in a PS2_SPANS build)
spans::Laps g_lap;

// The list at `at` as far as its return, if it is of the form above: its commands gathered. Nothing is changed.
// (read_programs: the MPG tags in front, `at` moved past them and `t` the tag there; read_rest: the rest)
bool read_programs(std::uint32_t &at, Body &b, Tag &t) {
    std::uint32_t data;
    for (;;) {
        if (!tag_at(at, t)) return false;
        if (!t.plain(3) || t.w[2] != 0 || (t.w[3] >> 24) != 0x4Au) break;
        if (b.program_count == 2 || !data_of(t, at, data)) return false;
        b.programs[b.program_count++] = at;
        at += 16;
    }
    return true;
}
// One of the setup program's routines at quadword `i` of a list, by the first word of the block `first` it starts
// with: how many quadwords it takes (`n`), whether whole_draw reads it, whether it is the registers' (the last).
// What it is is written into the Body. False: not one setup_run and whole_draw know.
inline bool routine_at(Body &b, const Body::Piece &first, std::uint32_t i, std::uint32_t &n, bool &read, bool &ended, std::uint32_t &turned_sets) {
    const std::int16_t here = static_cast<std::int16_t>(i);
    read = true;
    switch ((load<std::uint32_t>(first.from) & 0xFFFFu) * 8u) {
    case 0x0190: n = 5; b.where[Body::kMatrix] = here; break;
    case 0x01F0: n = 5; read = false; break;
    case 0x0250: n = 5; b.where[Body::kEnv] = here; break;
    case 0x0240: n = 5; read = false; turned_sets |= 1u; break;
    case 0x13C0: n = 2; read = false; break;
    case 0x1090: n = 4; read = false; b.turns = b.turns || turned_sets != 3u; break;
    case 0x02D8: n = 2; read = false; turned_sets |= 2u; break;
    case 0x02F8: n = 3; read = false; break;
    case 0x02A8: n = 5; read = false; break;
    case 0x02B8: n = 5; read = false; b.clip = true; break;
    case 0x0D90: n = 3; b.where[Body::kFog] = here; break;
    case 0x0328: n = 15; b.where[Body::kLights] = here; break;
    case 0x0430: n = 8; read = false; break;
    case 0x0570: n = 4; b.where[Body::kMaterial] = here; break;
    case 0x06A8: n = 6; b.where[Body::kProjected] = here; break;
    case 0x0728: n = 1; b.where[Body::kAlpha] = here; break;
    case 0x0760: n = 2; b.flags = static_cast<std::int32_t>(i + 1u); break;
    case 0x1170: n = 2; b.where[Body::kScroll] = here; break;
    case 0x0E60:
        // (the bones are read where they lie)
        if (first.lanes != 4) return false;
        n = 1u + 4u * (load<std::uint32_t>(first.from + 4) & 0xFFFFu);
        if (first.num != n) return false;
        b.where[Body::kBones] = here;
        b.bones = first.from;
        read = false;
        break;
    case 0x0AE0: n = 9; ended = true; b.where[Body::kRegisters] = here; break;
    default: return false;
    }
    return true;
}
bool read_rest(std::uint32_t at, Tag t, Body &b) {
    std::uint32_t data;
    std::uint32_t quads = 0;
    b.pieces = 0;
    std::uint32_t starts = 0, reads = 0;
    b.bones = nullptr;
    b.clip = false;
    b.turns = false;
    for (;;) {
        const std::uint32_t id = t.id(), qwc = t.qwc(), command = t.w[3];
        if ((id != 1 && id != 3) || !t.plain(id) || t.w[2] != 0) return false;
        if (command == 0x14000025u) {
            if (id != 1 || qwc != 0) return false;
            break;
        }
        const std::uint32_t num = (command >> 16) & 0xFFu, words = qwc * 4u;
        // (with the flag, signed, not masked, to TOPS + what the commands before it took)
        if ((command & 0xFFFFu) != (0x8000u | quads) || !num || quads + num > kListMost || b.pieces == 32 || !data_of(t, at, data)) return false;
        const std::uint8_t *from = g_ram + data;
        std::uint32_t next = id == 1 ? at + 16u + qwc * 16u : at + 16u;
        std::uint32_t lanes;
        switch (command >> 24) {
        case 0x6C: lanes = 4; break;
        case 0x68: lanes = 3; break;
        case 0x64: lanes = 2; break;
        default: return false;
        }
        Body::Piece &piece = b.piece[b.pieces++];
        piece.from = from;
        piece.tail = nullptr;
        piece.to = static_cast<std::uint16_t>(quads);
        piece.num = static_cast<std::uint16_t>(num);
        piece.lanes = static_cast<std::uint8_t>(lanes);
        piece.copied = 0;
        const std::uint32_t need = num * lanes;
        if (need <= words) {
            // (what is left of the last quadword has to be NOPs: the VIF would run it as commands)
            if (words - need >= 4u) return false;
            for (std::uint32_t k = need; k < words; ++k)
                if (load<std::uint32_t>(from + k * 4u) >> 24) return false;
        } else {
            // (the registers' command: its last three elements are the next tag's words and its quadword)
            Tag tail;
            if (lanes != 2 || need - words != 6u || !tag_at(next, tail) || !tail.plain(1) || tail.qwc() != 1 || next > kRamSize - 32u) return false;
            piece.tail = g_ram + next + 8u;
            next += 32u;
        }
        quads += num;
        at = next;
        if (!tag_at(at, t)) return false;
    }
    b.quads = quads;
    g_lap(0xB101u);
    // the MSCAL's tag is at `at`; behind it a sprite's quadwords and a return that starts the program ...
    b.sprite = false;
    {
        Tag first;
        if (tag_at(at + 16u, first) && first.plain(1) && first.qwc() == 2 && first.w[2] == 0 && first.w[3] == 0x6C028000u) {
            const std::uint32_t second_at = at + 64u, third_at = second_at + 64u, ret_at = third_at + 16u;
            Tag second, third, back;
            if (!tag_at(second_at, second) || !second.plain(1) || second.qwc() != 3 || second.w[2] != 0 || second.w[3] != 0x64068002u) return false;
            if (!tag_at(third_at, third) || !third.plain(3) || third.qwc() != 2 || third.w[2] != 0 || third.w[3] != 0x64048008u || !data_of(third, third_at, data)) return false;
            if (!tag_at(ret_at, back) || !back.plain(6) || back.qwc() != 0 || back.w[2] != 0 || back.w[3] != 0x14000000u) return false;
            b.sprite = true;
            b.sprite_in[0] = g_ram + at + 32u;
            b.sprite_in[1] = g_ram + second_at + 16u;
            b.sprite_in[2] = g_ram + data;
            b.stream = ret_at;
        }
    }
    // ... or the vertices and the return
    Tag stream, ret;
    if (!b.sprite) {
    if (!tag_at(at + 16u, stream) || !stream.plain(3) || !stream.qwc() || stream.w[2] != 0 || stream.w[3] != 0 || !data_of(stream, at + 16u, data)) return false;
    if (!tag_at(at + 32u, ret) || !ret.plain(6) || ret.qwc() != 0 || ret.w[2] != 0 || ret.w[3] != 0) return false;
    b.stream = at + 16u;
    }
    // the commands: the routines setup_run knows, the registers' as the last; each starts an UNPACK and is whole ones
    g_lap(0xB102u);
    std::uint32_t i = 0, pi = 0;
    bool ended = false;
    std::uint32_t turned_sets = 0;  // (0x0240 and 0x02D8 seen: a 0x1090 after them turns what this list set)
    while (pi < b.pieces && !ended) {
        const Body::Piece &first = b.piece[pi];
        if (first.to != i) return false;
        starts |= 1u << pi;
        std::uint32_t n;
        bool read;  // (one whole_draw reads)
        if (!routine_at(b, first, i, n, read, ended, turned_sets)) return false;
        i += n;
        for (; pi < b.pieces && b.piece[pi].to < i; ++pi) {
            if (b.piece[pi].to + b.piece[pi].num > i) return false;
            if (read) piece_copy(b, b.piece[pi]), reads |= 1u << pi;
        }
    }
    b.starts = starts;
    b.reads = reads;
    return ended && i == quads && pi == b.pieces;
}
// ---- a part's record in a list's place (tekken5_direct.hpp) ----------------------------------------------------------------
// The game's renderer (tekken5_ee.cpp, part_list) writes it for the parts whose lists are the usual blocks and nothing
// else: here those blocks are taken from where the record says they lie, in the order and at the places a list's tags
// would have unpacked them to, so that whole_draw and the setup program's walk find them as they find a list's.
std::uint32_t g_direct_read[4];  // (records read, with an address outside main memory, that nothing could take, asked about again)
inline bool direct_tag(const Tag &t) { return t.w[0] == 0x60000000u && t.w[2] == t5::kDirectMagic; }
// The blocks the record before named, where their copies stand in Body::list still: a model's parts come one after
// the other with one matrix, one fog and one set of lights, each block made once in the frame's memory (the makers
// take a new place for every block they make, so the same place in the same frame is the same block), and a part
// took them out of the game's memory again, a hundred words of the hundred and fifty it reads. The lights' copy
// stands at a place of its own behind any list (kLightsAt), since where a list has them depends on its bones.
// T5_SAME_BLOCKS=0: every record's are copied.
constexpr std::uint32_t kLightsAt = 112;
struct DirectSame {
    std::uint64_t frame = ~0ull;
    std::uint32_t matrix = 0, fog = 0, colours = 0, ambient = 0, rows = 0;
} g_direct_same;
std::uint32_t g_direct_same_counts[2];  // (blocks found standing, blocks copied)
// (a pointer of the game's as a place in main memory, the way a tag's address is taken: the uncached mirror's bits
// off; the scratchpad and anything past main memory's end are not such a place)
inline bool direct_address(std::uint32_t &a, std::uint32_t bytes) {
    if ((a & 0x70000000u) == 0x70000000u) return false;
    a &= 0x0FFFFFFFu;
    return a < kRamSize && bytes <= kRamSize - a;
}
void lean_forget();  // (read_direct_lean's blocks do not stand in Body::list any more)
bool read_direct(std::uint32_t at, Body &b) {
    if (at > kRamSize - 0xC00u) return false;
    lean_forget();
    const std::uint8_t *const r = g_ram + at;
    const auto word = [&](std::uint32_t k) { return load<std::uint32_t>(r + k); };
    const std::uint32_t quads_word = word(t5::kDirectQuads), matrices = (quads_word >> 16) & 0xFFu, bones_at = (quads_word >> 24) * 16u;
    const std::uint32_t bits = word(t5::kDirectBits), more_lights = (bits >> 16) & 0xFFu, more_extra = bits >> 24;
    b.pieces = 0;
    b.bones = nullptr;
    b.clip = false;
    b.turns = false;
    b.sprite = false;
    b.stream = 0;
    std::uint32_t quads = 0;
    bool whole = true;
    // (a block of `num` elements of `lanes` words at `address`, unpacked to where the list stands; `read`: one
    // whole_draw reads, copied now)
    const auto piece = [&](std::uint32_t address, std::uint32_t num, std::uint32_t lanes, bool read, const std::uint8_t *tail = nullptr) {
        if (!direct_address(address, num * 16u)) whole = false, address = 0;
        Body::Piece &p = b.piece[b.pieces++];
        p.from = g_ram + address;
        p.tail = tail;
        p.to = static_cast<std::uint16_t>(quads);
        p.num = static_cast<std::uint16_t>(num);
        p.lanes = static_cast<std::uint8_t>(lanes);
        p.copied = 0;
        if (read && whole) piece_copy(b, p);
        quads += num;
    };
    // (the blocks more, `count` of them from the record's `k`-th: taken as a list's tags after them would be, routine
    // by routine)
    std::uint32_t turned_sets = 0;
    const auto more = [&](std::uint32_t k, std::uint32_t count) {
        const std::uint32_t first_piece = b.pieces;
        for (std::uint32_t e = k; e < k + count; ++e) {
            std::uint32_t address = word(t5::kDirectMore + e * 8u);
            const std::uint32_t form = word(t5::kDirectMore + e * 8u + 4u), num = form & 0xFFu, lanes = (form >> 8) & 7u;
            if (!num || lanes < 2u || lanes > 4u || quads + num > kListMost || b.pieces >= 24u) return void(whole = false);
            if (address & 0x80000000u) address = at + (address & 0xFFFFu);
            piece(address, num, lanes, false);
        }
        if (!whole) return;
        std::uint32_t pi = first_piece, i = pi < b.pieces ? b.piece[pi].to : quads;
        while (pi < b.pieces) {
            const Body::Piece &first = b.piece[pi];
            std::uint32_t n;
            bool read, ended = false;
            if (first.to != i || !routine_at(b, first, i, n, read, ended, turned_sets) || ended) return void(whole = false);
            i += n;
            for (; pi < b.pieces && b.piece[pi].to < i; ++pi) {
                if (b.piece[pi].to + b.piece[pi].num > i) return void(whole = false);
                if (read) piece_copy(b, b.piece[pi]);
            }
        }
        if (i != quads) whole = false;
    };
    static const bool same_on = ps2::os::env("T5_SAME_BLOCKS") != "0";
    DirectSame &same = g_direct_same;
    if (same.frame != ps2::frame_count() || !same_on) {
        same = DirectSame{};
        same.frame = ps2::frame_count();
    }
    // (a block that stands from the record before: its piece is there, marked as copied)
    const auto shared = [&](std::uint32_t address, std::uint32_t &stands, std::uint32_t num) {
        if (address && address == stands) {
            piece(address, num, 4, false);
            b.piece[b.pieces - 1u].copied = 1;
            ++g_direct_same_counts[0];
        } else {
            piece(address, num, 4, true);
            stands = whole ? address : 0u;
            ++g_direct_same_counts[1];
        }
    };
    piece(word(t5::kDirectView), 5, 4, false);
    b.where[Body::kMatrix] = static_cast<std::int16_t>(quads);
    shared(word(t5::kDirectMatrix), same.matrix, 5);
    b.where[Body::kFog] = static_cast<std::int16_t>(quads);
    shared(word(t5::kDirectFog), same.fog, 3);
    if (const std::uint32_t clip = word(t5::kDirectClip)) {
        piece(clip, 5, 4, false);
        piece(word(t5::kDirectClip + 4u), 5, 4, false);
        b.clip = true;
    }
    b.bone_base = 0;
    if (matrices) {
        if (matrices > 10u) return false;
        b.where[Body::kBones] = static_cast<std::int16_t>(quads);
        b.bones = r + bones_at;
        b.bone_piece = b.pieces;
        if (std::uint32_t base = word(bones_at + 8u)) {
            // (by their numbers: the block is made of the model's bones when something asks for it, live_bones)
            if (!direct_address(base, 256u * 64u)) whole = false, base = 0;
            b.bone_base = base;
            piece(at + bones_at, 1u + 4u * matrices, 4, false);
        } else {
            piece(at + bones_at, 1u + 4u * matrices, 4, false);
        }
    }
    {
        // the shader's words (0x0760), as the list's two quadwords have them
        typedef std::uint32_t __attribute__((__may_alias__)) Word;
        Word *const to = reinterpret_cast<Word *>(b.list + quads * 16u);
        const std::uint32_t shader = word(t5::kDirectShader);
        to[0] = vu_raw(shader & 0xFFFFu);
        to[1] = vu_raw(5u);
        to[2] = vu_raw(bits & 0xFFu);
        to[3] = vu_raw((bits >> 8) & 0xFFu);
        to[4] = vu_raw(shader >> 16);
        to[5] = vu_raw(word(t5::kDirectFirst));
        to[6] = vu_raw(word(t5::kDirectMask));
        to[7] = vu_raw(word(t5::kDirectDepthBits));
        b.flags = static_cast<std::int32_t>(quads + 1u);
        quads += 2u;
    }
    std::uint32_t lights_from = ~0u;
    if (const std::uint32_t colours = word(t5::kDirectColours)) {
        // (the lights' three: where the list has them only for the usual way, body_fill; for whole_draw at kLightsAt)
        lights_from = b.pieces;
        b.where[Body::kLights] = static_cast<std::int16_t>(quads);
        piece(colours, 8, 3, false);
        piece(word(t5::kDirectAmbient), 1, 3, false);
        piece(word(t5::kDirectRows), 6, 4, false);
    }
    if (more_lights + more_extra > t5::kDirectMost) return false;
    if (more_lights) more(0, more_lights);
    b.where[Body::kMaterial] = static_cast<std::int16_t>(quads);
    piece(word(t5::kDirectMaterial), 4, 3, true);
    if (more_extra) more(more_lights, more_extra);
    b.where[Body::kRegisters] = static_cast<std::int16_t>(quads);
    piece(word(t5::kDirectRegisters), 9, 2, true, r + t5::kDirectTail);
    if (lights_from != ~0u && whole) {
        const std::uint32_t colours = word(t5::kDirectColours), ambient = word(t5::kDirectAmbient), rows = word(t5::kDirectRows);
        if (quads > kLightsAt) {
            // (a list as long as that: the lights where it has them)
            for (std::uint32_t k = 0; k < 3; ++k) piece_copy(b, b.piece[lights_from + k]);
            same.colours = 0;
        } else {
            if (colours != same.colours || ambient != same.ambient || rows != same.rows) {
                for (std::uint32_t k = 0; k < 3; ++k) {
                    Body::Piece p = b.piece[lights_from + k];
                    p.to = static_cast<std::uint16_t>(kLightsAt + (p.to - b.piece[lights_from].to));
                    piece_copy(b, p);
                }
                same.colours = colours;
                same.ambient = ambient;
                same.rows = rows;
                ++g_direct_same_counts[1];
            } else {
                ++g_direct_same_counts[0];
            }
            b.where[Body::kLights] = static_cast<std::int16_t>(kLightsAt);
        }
    }
    if (!whole) same = DirectSame{};
    b.quads = quads;
    b.direct = at;
    b.direct_data = word(t5::kDirectStream);
    b.direct_quads = quads_word & 0xFFFFu;
    ++g_direct_read[0];
    if (!b.direct_quads || !direct_address(b.direct_data, b.direct_quads * 16u)) whole = false;
    if (!whole) ++g_direct_read[1];
    return whole && quads <= kListMost;
}

// A record read for whole_draw alone, which draws all but a dozen of a fight's three hundred: the blocks it reads,
// each at a place of its own in Body::list and copied there only when it is another block than the record before
// named (the matrix, the fog, the lights and the material: a model's parts share them), the part's registers and its
// shader's words every time. Nothing of what only the usual way needs: no pieces, not the view's block, the bones not
// as a block. read_direct made all of that for every record, 1,400 of the console's cycles each (3% of a fight's
// frame, "lists read"). False: a record that brings more (blocks more, the clipping pass's matrices) or that
// read_direct would refuse; body_hook then reads it with read_direct, as it does one whole_draw does not draw.
// T5_LEAN=0: every record by read_direct.
struct LeanSame {
    std::uint64_t frame = ~0ull;
    std::uint32_t matrix = 0, fog = 0, colours = 0, ambient = 0, rows = 0, material = 0;
} g_lean_same;
void lean_forget() { g_lean_same.frame = ~0ull; }
std::uint32_t g_lean_counts[3];  // (records read so, records left to read_direct, blocks copied)
enum : std::uint32_t { kLeanMatrix = 0, kLeanFog = 5, kLeanShader = 8, kLeanMaterial = 10, kLeanRegisters = 14, kLeanScroll = 23, kLeanEnv = 25, kLeanProjected = 30, kLeanAlpha = 36 };
// (`num` elements of `lanes` words from main memory, little-endian, to the quadwords from `to` on)
[[gnu::always_inline]] inline bool lean_copy(Body &b, std::uint32_t to, std::uint32_t address, std::uint32_t num, std::uint32_t lanes) {
    if (!direct_address(address, num * 16u)) return false;
    typedef std::uint32_t __attribute__((__may_alias__)) Word;
    Word *out = reinterpret_cast<Word *>(b.list + to * 16u);
    const std::uint8_t *from = g_ram + address;
    for (std::uint32_t i = 0; i < num; ++i, out += 4, from += lanes * 4u)
        for (std::uint32_t k = 0; k < lanes; ++k) out[k] = vu_raw(load<std::uint32_t>(from + k * 4u));
    return true;
}
bool read_direct_lean(std::uint32_t at, Body &b) {
    const ps2::phase::Scope phase_scope(ps2::phase::kRead);
    if (at > kRamSize - 0xC00u) return false;
    const std::uint8_t *const r = g_ram + at;
    const auto word = [&](std::uint32_t k) { return load<std::uint32_t>(r + k); };
    const std::uint32_t quads_word = word(t5::kDirectQuads), matrices = (quads_word >> 16) & 0xFFu, bones_at = (quads_word >> 24) * 16u;
    const std::uint32_t bits = word(t5::kDirectBits);
    const std::uint32_t more_lights = (bits >> 16) & 0xFFu, more = more_lights + (bits >> 24);
    if (matrices > 10u || more > t5::kDirectMost) return void(++g_lean_counts[1]), false;
    LeanSame &same = g_lean_same;
    if (same.frame != ps2::frame_count()) {
        same = LeanSame{};
        same.frame = ps2::frame_count();
    }
    g_direct_same.frame = ~0ull;  // (read_direct's blocks do not stand in Body::list any more)
    const auto failed = [&] {
        same.frame = ~0ull;
        ++g_lean_counts[1];
        return false;
    };
    // (a block that is the record before's stands where it was copied to)
    const auto shared = [&](std::uint32_t to, std::uint32_t address, std::uint32_t &stands, std::uint32_t num, std::uint32_t lanes) {
        if (address && address == stands) return true;
        ++g_lean_counts[2];
        stands = address;
        return lean_copy(b, to, address, num, lanes);
    };
    if (!shared(kLeanMatrix, word(t5::kDirectMatrix), same.matrix, 5, 4) || !shared(kLeanFog, word(t5::kDirectFog), same.fog, 3, 4)) return failed();
    b.where[Body::kMatrix] = static_cast<std::int16_t>(kLeanMatrix);
    b.where[Body::kFog] = static_cast<std::int16_t>(kLeanFog);
    b.bones = nullptr;
    b.bone_base = 0;
    b.bone_piece = 0;
    if (matrices) {
        b.bones = r + bones_at;
        if (std::uint32_t base = word(bones_at + 8u)) {
            if (!direct_address(base, 256u * 64u)) return failed();
            b.bone_base = base;
        }
    }
    {
        // the shader's words (0x0760), as the list's two quadwords have them
        typedef std::uint32_t __attribute__((__may_alias__)) Word;
        Word *const to = reinterpret_cast<Word *>(b.list + kLeanShader * 16u);
        const std::uint32_t shader = word(t5::kDirectShader);
        to[0] = vu_raw(shader & 0xFFFFu);
        to[1] = vu_raw(5u);
        to[2] = vu_raw(bits & 0xFFu);
        to[3] = vu_raw((bits >> 8) & 0xFFu);
        to[4] = vu_raw(shader >> 16);
        to[5] = vu_raw(word(t5::kDirectFirst));
        to[6] = vu_raw(word(t5::kDirectMask));
        to[7] = vu_raw(word(t5::kDirectDepthBits));
        b.flags = static_cast<std::int32_t>(kLeanShader + 1u);
    }
    if (const std::uint32_t colours = word(t5::kDirectColours)) {
        // (the lights' three, at kLightsAt as read_direct has them for whole_draw)
        const std::uint32_t ambient = word(t5::kDirectAmbient), rows = word(t5::kDirectRows);
        if (colours != same.colours || ambient != same.ambient || rows != same.rows) {
            ++g_lean_counts[2];
            same.colours = colours;
            same.ambient = ambient;
            same.rows = rows;
            if (!lean_copy(b, kLightsAt, colours, 8, 3) || !lean_copy(b, kLightsAt + 8u, ambient, 1, 3) || !lean_copy(b, kLightsAt + 9u, rows, 6, 4)) return failed();
        }
        b.where[Body::kLights] = static_cast<std::int16_t>(kLightsAt);
    }
    // The blocks more, routine by routine as a list's tags after them would be taken (routine_at): those whole_draw
    // reads to their places, those only VU1's programs read passed over; a routine that changes what the setup
    // program does for the lists after it (0x1090 and what it turns) is read_direct's.
    for (std::uint32_t e = 0; e < more;) {
        const auto entry = [&](std::uint32_t k, std::uint32_t &address, std::uint32_t &num, std::uint32_t &lanes) {
            address = word(t5::kDirectMore + k * 8u);
            const std::uint32_t form = word(t5::kDirectMore + k * 8u + 4u);
            num = form & 0xFFu;
            lanes = (form >> 8) & 7u;
            if (address & 0x80000000u) address = at + (address & 0xFFFFu);
            return num && lanes >= 2u && lanes <= 4u && direct_address(address, num * 16u);
        };
        std::uint32_t address, num, lanes;
        if (!entry(e, address, num, lanes)) return failed();
        std::uint32_t n, to = ~0u;
        int which = -1;
        switch ((load<std::uint32_t>(g_ram + address) & 0xFFFFu) * 8u) {
        case 0x0250: n = 5; to = kLeanEnv; which = Body::kEnv; break;
        case 0x02F8: n = 3; break;
        case 0x0430: n = 8; break;
        case 0x06A8: n = 6; to = kLeanProjected; which = Body::kProjected; break;
        case 0x0728: n = 1; to = kLeanAlpha; which = Body::kAlpha; break;
        case 0x1170: n = 2; to = kLeanScroll; which = Body::kScroll; break;
        case 0x0328: {
            // (the lights' three blocks, as the record's own three words name them otherwise)
            std::uint32_t a1, n1, l1, a2, n2, l2;
            if (num != 8u || lanes != 3u || e + 2u >= more || !entry(e + 1u, a1, n1, l1) || n1 != 1u || l1 != 3u || !entry(e + 2u, a2, n2, l2) || n2 != 6u || l2 != 4u) return failed();
            if (address != same.colours || a1 != same.ambient || a2 != same.rows) {
                ++g_lean_counts[2];
                same.colours = address;
                same.ambient = a1;
                same.rows = a2;
                if (!lean_copy(b, kLightsAt, address, 8, 3) || !lean_copy(b, kLightsAt + 8u, a1, 1, 3) || !lean_copy(b, kLightsAt + 9u, a2, 6, 4)) return failed();
            }
            b.where[Body::kLights] = static_cast<std::int16_t>(kLightsAt);
            e += 3u;
            continue;
        }
        default: return failed();
        }
        // (the routine's quadwords: this block and those after it, to the last)
        for (std::uint32_t done = 0;;) {
            if (done + num > n) return failed();
            if (to != ~0u && !lean_copy(b, to + done, address, num, lanes)) return failed();
            done += num;
            ++e;
            if (done == n) break;
            if (e >= more || !entry(e, address, num, lanes)) return failed();
        }
        if (which >= 0) b.where[which] = static_cast<std::int16_t>(to);
    }
    if (!shared(kLeanMaterial, word(t5::kDirectMaterial), same.material, 4, 3)) return failed();
    b.where[Body::kMaterial] = static_cast<std::int16_t>(kLeanMaterial);
    {
        // the registers: six where the record says, three in the record (its tail)
        if (!lean_copy(b, kLeanRegisters, word(t5::kDirectRegisters), 6, 2)) return failed();
        typedef std::uint32_t __attribute__((__may_alias__)) Word;
        Word *out = reinterpret_cast<Word *>(b.list + (kLeanRegisters + 6u) * 16u);
        for (std::uint32_t i = 0; i < 3; ++i, out += 4) out[0] = vu_raw(word(t5::kDirectTail + i * 8u)), out[1] = vu_raw(word(t5::kDirectTail + i * 8u + 4u));
        b.where[Body::kRegisters] = static_cast<std::int16_t>(kLeanRegisters);
    }
    b.pieces = 0;
    b.clip = word(t5::kDirectClip) != 0;  // (the pass's two matrices: only its own programs read them)
    b.turns = false;
    b.sprite = false;
    b.stream = 0;
    b.shape = nullptr;
    b.at = at;
    b.quads = kLeanRegisters + 9u;
    b.direct = at;
    b.direct_data = word(t5::kDirectStream);
    b.direct_quads = quads_word & 0xFFFFu;
    if (!b.direct_quads || !direct_address(b.direct_data, b.direct_quads * 16u)) return failed();
    ++g_direct_read[0];
    ++g_lean_counts[0];
    return true;
}

// ---- a list's shape, kept by its part -------------------------------------------------------------------------------------
// A part's list has the same tags every frame: where it lies changes, and some blocks' addresses (the matrix is made
// anew in the frame's memory every frame), and what the blocks hold, but not the tags' kinds, counts and commands, nor
// the routines its blocks start. read_rest's walk and its pass over the routines find the same pieces each time: with
// its copies of the blocks whole_draw reads, 0.9 ms of the second round's frame in Dolphin (~300 lists, ~2,300
// instructions each). A Shape is what they found, kept by the vertices' tag (its words 0 and 1: the part's vertices and how
// many) and where that tag stands. A list is taken as a Shape's when every tag of it holds what read_rest asks of it
// as it did (a ref's address that changed checked as data_of checks it), each routine starts with the same word, the
// bones are as many and the words left after an UNPACK are NOPs: read_rest would find the same pieces. Then only
// what whole_draw, list_registers and sprite_whole read of the blocks is copied (lanes_read below), and the pieces
// themselves are filled in only for a list that goes the usual way (body_pieces). Which Shape to try: the one that
// came after the last list's (the frame's lists come in the same order), else the one of the vertices' tag, found by
// a quick step over the tags.
// T5_TEMPLATES=1: on; check: both, what they find compared (the mismatches counted, with T5_PART_STATS); poison: the
// blocks' words not copied made 0xFFFFFFFF first, to show in the frames whether anything reads one.
// OFF unless asked for: Dolphin, which counts instructions, has it 0.28 ms a vblank faster, but the console, which
// pays for the lines of memory the shapes' tables add to a frame, 0.42 ms SLOWER in the story's fight (24.78 against
// 24.36 ms a frame, the same program with and without), and the tables are 330 KB of a heap that has 2 MB left.
int templates_mode() {
    static const int mode = [] {
        const std::string v = ps2::os::env("T5_TEMPLATES");
        return v == "1" ? 1 : v == "check" ? 2 : v == "poison" ? 3 : 0;
    }();
    return mode;
}
[[gnu::always_inline]] inline std::uint32_t raw32(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
// The lanes of a block's quadword `q` that whole_draw, list_registers, sprite_whole and body_hook read (bit k: word
// k), by the routine that starts the block. (Every read below: the matrix's z and w of 0, rows 1 to 4; the lights'
// colours 1-3 and ambient 8, xyz, rows 9-11; the material's z of 0, xyz of 1 and 2; the fog's x and z of 2; the
// flags' quadword; the scroll's yzw of 0, xy of 1; the registers' as list_registers takes them, x of 5 and 7 for the
// depths' bias; the environment's xy of 1-3.)
std::uint32_t lanes_read(std::uint32_t routine, std::uint32_t q) {
    switch (routine) {
    case 0x0190: return q == 0 ? 0xCu : q <= 4 ? 0xFu : 0u;
    case 0x0328: return (q >= 1 && q <= 3) || q == 8 ? 0x7u : q >= 9 && q <= 11 ? 0xFu : 0u;
    case 0x0570: return q == 0 ? 0x4u : q <= 2 ? 0x7u : 0u;
    case 0x0D90: return q == 2 ? 0x5u : 0u;
    case 0x0760: return q == 1 ? 0xFu : 0u;
    case 0x1170: return q == 0 ? 0xEu : q == 1 ? 0x3u : 0u;
    case 0x0AE0: return q == 0 ? 0x2u : q <= 5 || q == 8 ? 0x3u : q <= 7 ? 0x1u : 0u;
    case 0x0250: return q >= 1 && q <= 3 ? 0x3u : 0u;
    default: return 0xFu;
    }
}
// (a tag: its words as the memory holds them (w1 a ref's address as read), what it is, the piece whose data it
// brings (0xFF: the MSCAL's, the vertices', the return's; kSpriteIn + k: a sprite's quadwords, Body::sprite_in[k])
// and how far on the next tag is)
struct ShapeRow {
    std::uint32_t w0, w3, w1;
    std::uint8_t kind, piece;
    std::uint16_t step;
};
enum : std::uint8_t { kRowCnt, kRowRef, kRowTail };
constexpr std::uint8_t kSpriteIn = 0xF0u;
// (`slot`: where in Body::piece the pointer to a piece's data is, its `from` or its `tail` (where the next tag has the
// last three elements). What is asked of the data: the word at byte `src`, as the memory holds it, under `mask` is
// `value` (a routine's word or the bones' count in its low half; a NOP's top byte 0). What of it is copied: `elems`
// elements `stride` bytes apart from byte `src` on, `words` words of each, to byte `dst` of Body::list and the
// quadwords after it, in the host's order.)
struct ShapeCheck {
    std::uint16_t slot, src;
    std::uint32_t mask, value;
};
struct ShapeCopy {
    std::uint16_t slot, src, dst;
    std::uint8_t words, elems, stride, unused;
};
inline std::uint16_t piece_slot(std::uint32_t piece, bool tail) {
    return static_cast<std::uint16_t>(piece * sizeof(Body::Piece) + (tail ? offsetof(Body::Piece, tail) : offsetof(Body::Piece, from)));
}
inline const std::uint8_t *slot_data(const Body::Piece *piece, std::uint32_t slot) {
    return *reinterpret_cast<const std::uint8_t *const *>(reinterpret_cast<const std::uint8_t *>(piece) + slot);
}
constexpr std::uint32_t kShapes = 1024, kShapeWays = 8, kShapeRowPool = 8192, kShapeCheckPool = 6144, kShapeCopyPool = 6144, kShapeRowsMost = 48, kShapeOpsMost = 96;
struct Shape {
    // the vertices' tag's words 0 and 1 as the memory holds them, and where that tag stands, in bytes from the list's
    // first tag (a sprite's list: its first tag behind the MSCAL; its return 128 bytes on); the list's bytes
    std::uint32_t key0 = 0, key1 = 0;
    std::uint16_t stream = 0, bytes = 0;
    bool sprite = false;
    std::uint16_t rows_at = 0, checks_at = 0, copies_at = 0;
    std::uint8_t rows = 0, checks = 0, copies = 0, room_rows = 0, room_checks = 0, room_copies = 0, pieces = 0, quads = 0;
    std::int8_t flags = -1, bones = -1;
    bool clip = false, turns = false;
    std::int16_t where[Body::kBlocks];
    Shape *next = nullptr;  // the Shape of the list that came after this one's, the last time
    // (whole_draw: the Whole its list was found under the last time, with the programs' key, the list's code, shader
    // and first routine then: list_code and whole_of are not asked again while they stand)
    Whole *whole = nullptr;
    std::uint32_t whole_programs = 0, whole_code = 0;
    std::uint16_t whole_shader_at = 0, whole_first = 0;
    std::uint32_t used = 0;
};
// (from the heap as first needed: 330 KB on the Wii. A fight's ~280 lists take half the room, a story scene's ~490
// three quarters; when it runs out every Shape is forgotten and found again)
Shape *g_shapes = nullptr;
ShapeRow *g_shape_rows = nullptr;
ShapeCheck *g_shape_checks = nullptr;
ShapeCopy *g_shape_copies = nullptr;
bool shapes_ready() {
    static const bool ready = [] {
        g_shapes = new (std::nothrow) Shape[kShapes];
        g_shape_rows = static_cast<ShapeRow *>(std::malloc(kShapeRowPool * sizeof(ShapeRow)));
        g_shape_checks = static_cast<ShapeCheck *>(std::malloc(kShapeCheckPool * sizeof(ShapeCheck)));
        g_shape_copies = static_cast<ShapeCopy *>(std::malloc(kShapeCopyPool * sizeof(ShapeCopy)));
        return g_shapes && g_shape_rows && g_shape_checks && g_shape_copies;
    }();
    return ready;
}
std::uint32_t g_shape_rows_used = 0, g_shape_checks_used = 0, g_shape_copies_used = 0;
Shape *g_shape_last = nullptr;
// (T5_PART_STATS: the lists asked about; taken by the chain, by the vertices' tag; not: no vertices' tag found, no
// Shape for it, a tag not as kept, a routine's word, the bones or the NOPs not as kept; written down new, over
// another or again; not written down (too many tags); every Shape forgotten for want of room; check: lists whose
// Shape and read_rest disagreed (and whole lists whose kept Whole and whole_of did), lists read_rest refused; lists
// of a Shape that went the usual way, their pieces filled in)
std::uint32_t g_shape_counts[15];
const char *const kShapeCountNames[15] = {"asked", "by the chain", "by the vertices' tag", "no vertices' tag", "no shape", "tags differ", "routines differ", "learnt new",
                                          "learnt over another", "learnt again", "not learnt", "all forgotten", "check mismatches", "not read", "pieces filled in"};
struct ShapeTotals {
    ~ShapeTotals();
} g_shape_totals;

inline std::uint32_t shape_set(std::uint32_t key0, std::uint32_t key1, std::uint32_t stream) {
    return (((key1 * 0x9E3779B1u) ^ (key0 * 0x85EBCA6Bu) ^ (stream * 0xC2B2AE35u)) >> 16) & (kShapes - kShapeWays);
}
Shape *shape_find(std::uint32_t key0, std::uint32_t key1, std::uint32_t stream) {
    Shape *const set = g_shapes + shape_set(key0, key1, stream);
    for (std::uint32_t i = 0; i < kShapeWays; ++i)
        if (set[i].rows && set[i].key0 == key0 && set[i].key1 == key1 && set[i].stream == stream) return &set[i];
    return nullptr;
}
// Where the vertices' tag of the list at `at` (past its MPG tags) would be, by a step over its tags as read_rest
// steps (the tag after the first MSCAL 0x128); ~0u: none. Only a guess at which Shape to try.
std::uint32_t find_stream(std::uint32_t at) {
    for (std::uint32_t n = 0; n < kShapeRowsMost; ++n) {
        if (at > kRamSize - 32u) return ~0u;
        const std::uint32_t w0 = load<std::uint32_t>(g_ram + at), w3 = load<std::uint32_t>(g_ram + at + 12u);
        if (w3 == 0x14000025u) return at + 16u;
        const std::uint32_t qwc = w0 & 0xFFFFu;
        std::uint32_t next = (w0 >> 28) == 1u ? at + 16u + qwc * 16u : at + 16u;
        if ((w3 >> 24) == 0x64u && ((w3 >> 16) & 0xFFu) * 2u > qwc * 4u) next += 32u;
        at = next;
    }
    return ~0u;
}
// The list at `at` (past its MPG tags) as `s` has it, into b. 0: it is (what read_rest finds filled in but the
// pieces' places and counts, Body::pieces 0; the words of the blocks that are read copied); else why not (1 a tag, 2
// a routine, the bones or the NOPs), and nothing of b but its pieces' data and Body::list changed.
int shape_fill(const Shape &s, std::uint32_t at, Body &b) {
    if (at > kRamSize - s.bytes) return 1;
    const std::uint8_t *q = g_ram + at;
    Body::Piece *const piece = b.piece;
    const ShapeRow *row = g_shape_rows + s.rows_at;
    for (const ShapeRow *const end = row + s.rows; row != end; ++row) {
        const std::uint32_t w0 = raw32(q);
        if (row->kind == kRowTail) {
            if (w0 != row->w0) return 1;
            piece[row->piece].tail = q + 8;
        } else {
            if (w0 != row->w0 || raw32(q + 12) != row->w3 || raw32(q + 8) != 0u) return 1;
            if (row->kind == kRowCnt) {
                if (row->piece < kSpriteIn) piece[row->piece].from = q + 16, piece[row->piece].tail = nullptr;
                else if (row->piece != 0xFFu) b.sprite_in[row->piece - kSpriteIn] = q + 16;
            } else {
                const std::uint32_t data = load<std::uint32_t>(q + 4);
                // (the vertices' tag is the key; another's address as data_of has it)
                if (data != row->w1 && (row->piece == 0xFFu || (data & 0x80000000u) || (data & 0x7FFF0000u) == 0x11000000u ||
                                        (load<std::uint32_t>(q) & 0xFFFFu) * 16u > kRamSize - (data & (kRamSize - 16u))))
                    return 1;
                const std::uint8_t *const from = g_ram + (data & (kRamSize - 16u));
                if (row->piece < kSpriteIn) piece[row->piece].from = from, piece[row->piece].tail = nullptr;
                else if (row->piece != 0xFFu) b.sprite_in[row->piece - kSpriteIn] = from;
            }
        }
        q += row->step;
    }
    for (const ShapeCheck *c = g_shape_checks + s.checks_at, *const end = c + s.checks; c != end; ++c) {
        if ((raw32(slot_data(piece, c->slot) + c->src) & c->mask) != c->value) return 2;
    }
    if (templates_mode() == 3) std::memset(b.list, 0xFF, s.quads * 16u);
    typedef std::uint32_t __attribute__((__may_alias__)) Word;
    const auto word = [](const std::uint8_t *w) { return vu_raw(load<std::uint32_t>(w)); };
    for (const ShapeCopy *c = g_shape_copies + s.copies_at, *const end = c + s.copies; c != end; ++c) {
        const std::uint8_t *from = slot_data(piece, c->slot) + c->src;
        Word *to = reinterpret_cast<Word *>(b.list + c->dst);
        const std::uint32_t stride = c->stride;
        std::uint32_t n = c->elems;
        switch (c->words) {
        case 4:
            do to[0] = word(from), to[1] = word(from + 4), to[2] = word(from + 8), to[3] = word(from + 12), from += stride, to += 4;
            while (--n);
            break;
        case 3:
            do to[0] = word(from), to[1] = word(from + 4), to[2] = word(from + 8), from += stride, to += 4;
            while (--n);
            break;
        case 2:
            do to[0] = word(from), to[1] = word(from + 4), from += stride, to += 4;
            while (--n);
            break;
        default:
            do to[0] = word(from), from += stride, to += 4;
            while (--n);
            break;
        }
    }
    b.pieces = 0;
    b.quads = s.quads;
    std::memcpy(b.where, s.where, sizeof b.where);
    b.flags = s.flags;
    b.clip = s.clip;
    b.turns = s.turns;
    b.bones = s.bones >= 0 ? piece[s.bones].from : nullptr;
    b.sprite = s.sprite;
    b.stream = at + s.stream + (s.sprite ? 128u : 0u);
    return 0;
}
// What read_rest found of the list at `at` (past its MPG tags) written down as its Shape; nullptr: it cannot be.
Shape *shape_learn(std::uint32_t at, const Body &b) {
    if (b.pieces > 32u) return ++g_shape_counts[10], nullptr;
    ShapeRow rows[kShapeRowsMost];
    std::uint32_t n = 0, pos = at, qwc[32];
    for (std::uint32_t i = 0; i < b.pieces; ++i) {
        if (n + 5u > kShapeRowsMost) return ++g_shape_counts[10], nullptr;
        const std::uint8_t *const q = g_ram + pos;
        const std::uint32_t w0 = load<std::uint32_t>(q);
        qwc[i] = w0 & 0xFFFFu;
        std::uint32_t next = (w0 >> 28) == 1u ? pos + 16u + qwc[i] * 16u : pos + 16u;
        rows[n++] = {raw32(q), raw32(q + 12), load<std::uint32_t>(q + 4), (w0 >> 28) == 1u ? kRowCnt : kRowRef, static_cast<std::uint8_t>(i), static_cast<std::uint16_t>(next - pos)};
        if (b.piece[i].tail) {
            rows[n++] = {raw32(g_ram + next), 0u, 0u, kRowTail, static_cast<std::uint8_t>(i), 32u};
            next += 32u;
        }
        pos = next;
    }
    // (the MSCAL's tag, the vertices', the return; a sprite's: the MSCAL's, its three tags of quadwords, the return)
    const std::uint32_t bytes = pos + (b.sprite ? 160u : 48u) - at, stream = pos + 16u - at;
    if (n + 5u > kShapeRowsMost || b.stream != (b.sprite ? pos + 144u : pos + 16u) || bytes > 0xFFFFu) return ++g_shape_counts[10], nullptr;
    if (b.sprite) {
        static const std::uint8_t kKind[5] = {kRowCnt, kRowCnt, kRowCnt, kRowRef, kRowCnt}, kPiece[5] = {0xFFu, kSpriteIn, kSpriteIn + 1, kSpriteIn + 2, 0xFFu};
        static const std::uint16_t kStep[5] = {16u, 48u, 64u, 16u, 16u};
        for (std::uint32_t k = 0, off = 0; k < 5; off += kStep[k], ++k) {
            const std::uint8_t *const q = g_ram + pos + off;
            rows[n++] = {raw32(q), raw32(q + 12), load<std::uint32_t>(q + 4), kKind[k], kPiece[k], kStep[k]};
        }
    } else {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint8_t *const q = g_ram + pos + k * 16u;
            rows[n++] = {raw32(q), raw32(q + 12), load<std::uint32_t>(q + 4), k == 1 ? kRowRef : kRowCnt, 0xFFu, 16u};
        }
    }
    // what is asked of the pieces' data, and the runs of what is copied
    ShapeCheck checks[kShapeOpsMost];
    ShapeCopy copies[kShapeOpsMost];
    std::uint32_t nc = 0, ny = 0;
    std::int8_t bones = -1;
    for (std::uint32_t i = 0; i < b.pieces; ++i) {
        const Body::Piece &p = b.piece[i];
        if (nc + 5u > kShapeOpsMost) return ++g_shape_counts[10], nullptr;
        if ((b.starts >> i) & 1u) {
            const std::uint32_t word = load<std::uint32_t>(p.from) & 0xFFFFu;
            checks[nc++] = {piece_slot(i, false), 0, le(0xFFFFu), le(word)};
            if (word * 8u == 0x0E60u) {
                checks[nc++] = {piece_slot(i, false), 4, le(0xFFFFu), le((p.num - 1u) / 4u)};
                if (p.from == b.bones) bones = static_cast<std::int8_t>(i);
            }
        }
        // (the words the tag brings beyond the elements: NOPs, read_rest made sure; three at most)
        const std::uint32_t need = p.num * p.lanes;
        if (!p.tail)
            for (std::uint32_t k = need; k < qwc[i] * 4u; ++k) checks[nc++] = {piece_slot(i, false), static_cast<std::uint16_t>(k * 4u), le(0xFF000000u), 0u};
    }
    for (std::uint32_t i = 0, routine = 0, first = 0; i < b.pieces; ++i) {
        const Body::Piece &p = b.piece[i];
        if ((b.starts >> i) & 1u) routine = (load<std::uint32_t>(p.from) & 0xFFFFu) * 8u, first = p.to;
        if (!((b.reads >> i) & 1u)) continue;
        for (std::uint32_t e = 0; e < p.num; ++e) {
            const bool tail = p.tail && e + 3u >= p.num;
            const std::uint32_t lanes = lanes_read(routine, p.to + e - first) & ((1u << (tail ? 2u : p.lanes)) - 1u);
            if (!lanes) continue;
            const std::uint32_t low = static_cast<std::uint32_t>(__builtin_ctz(lanes)), words = 32u - static_cast<std::uint32_t>(__builtin_clz(lanes)) - low;
            const std::uint32_t stride = tail ? 8u : p.lanes * 4u, src = (tail ? (e + 3u - p.num) * 8u : e * p.lanes * 4u) + low * 4u, dst = (p.to + e) * 16u + low * 4u;
            // (the element after the last of the run before, as wide: one more of that run)
            if (ny) {
                ShapeCopy &last = copies[ny - 1];
                if (last.slot == piece_slot(i, tail) && last.words == words && last.stride == stride && last.src + last.elems * stride == src && last.dst + last.elems * 16u == dst && last.elems < 255u) {
                    ++last.elems;
                    continue;
                }
            }
            if (ny == kShapeOpsMost) return ++g_shape_counts[10], nullptr;
            copies[ny++] = {piece_slot(i, tail), static_cast<std::uint16_t>(src), static_cast<std::uint16_t>(dst), static_cast<std::uint8_t>(words), 1, static_cast<std::uint8_t>(stride), 0};
        }
    }
    if (b.bones && bones < 0) return ++g_shape_counts[10], nullptr;
    const std::uint32_t key0 = raw32(g_ram + pos + 16u), key1 = raw32(g_ram + pos + 20u);
    // its place: its own, a free one of its set, else the one not used for longest
    Shape *s = shape_find(key0, key1, stream);
    if (s) ++g_shape_counts[9];
    else {
        Shape *const set = g_shapes + shape_set(key0, key1, stream);
        for (std::uint32_t i = 0; i < kShapeWays && !s; ++i)
            if (!set[i].rows) s = &set[i];
        if (s) ++g_shape_counts[7];
        else {
            ++g_shape_counts[8];
            s = set;
            for (std::uint32_t i = 1; i < kShapeWays; ++i)
                if (set[i].used < s->used) s = &set[i];
        }
    }
    if (s->room_rows < n || s->room_checks < nc || s->room_copies < ny) {
        if (g_shape_rows_used + n > kShapeRowPool || g_shape_checks_used + nc > kShapeCheckPool || g_shape_copies_used + ny > kShapeCopyPool) {
            // (no room left: every Shape forgotten, and found again)
            ++g_shape_counts[11];
            for (std::uint32_t i = 0; i < kShapes; ++i) g_shapes[i] = Shape{};
            g_shape_rows_used = g_shape_checks_used = g_shape_copies_used = 0;
            g_shape_last = nullptr;
        }
        s->rows_at = static_cast<std::uint16_t>(g_shape_rows_used);
        s->checks_at = static_cast<std::uint16_t>(g_shape_checks_used);
        s->copies_at = static_cast<std::uint16_t>(g_shape_copies_used);
        s->room_rows = static_cast<std::uint8_t>(n);
        s->room_checks = static_cast<std::uint8_t>(nc);
        s->room_copies = static_cast<std::uint8_t>(ny);
        g_shape_rows_used += n;
        g_shape_checks_used += nc;
        g_shape_copies_used += ny;
    }
    s->key0 = key0;
    s->key1 = key1;
    s->stream = static_cast<std::uint16_t>(stream);
    s->bytes = static_cast<std::uint16_t>(bytes);
    s->sprite = b.sprite;
    s->rows = static_cast<std::uint8_t>(n);
    s->checks = static_cast<std::uint8_t>(nc);
    s->copies = static_cast<std::uint8_t>(ny);
    s->pieces = static_cast<std::uint8_t>(b.pieces);
    s->quads = static_cast<std::uint8_t>(b.quads);
    s->flags = static_cast<std::int8_t>(b.flags);
    s->clip = b.clip;
    s->turns = b.turns;
    s->bones = bones;
    s->whole = nullptr;
    std::memcpy(s->where, b.where, sizeof s->where);
    s->used = static_cast<std::uint32_t>(ps2::frame_count());
    for (std::uint32_t k = 0; k < n; ++k) g_shape_rows[s->rows_at + k] = rows[k];
    for (std::uint32_t k = 0; k < nc; ++k) g_shape_checks[s->checks_at + k] = checks[k];
    for (std::uint32_t k = 0; k < ny; ++k) g_shape_copies[s->copies_at + k] = copies[k];
    return s;
}
// (T5_PART_STATS: the counts of the whole run as it ends)
ShapeTotals::~ShapeTotals() {
    if (!Refused::on()) return;
    std::fprintf(stderr, "[t5] list shapes in all (T5_TEMPLATES %d):", templates_mode());
    for (int i = 0; i < 15; ++i) std::fprintf(stderr, "%s %u %s", i ? "," : "", g_shape_counts[i], kShapeCountNames[i]);
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; g_shapes && i < kShapes; ++i) kept += g_shapes[i].rows ? 1u : 0u;
    std::fprintf(stderr, "; %u shapes kept, %u rows, %u checks, %u copies of room taken\n", kept, g_shape_rows_used, g_shape_checks_used, g_shape_copies_used);
}
// (check: what Shape `s` filled into `a` is what read_rest found, `b`: the pieces' data, the copied words)
bool same_body(const Shape &s, const Body &a, const Body &b) {
    if (s.pieces != b.pieces || a.quads != b.quads || a.flags != b.flags || a.clip != b.clip || a.turns != b.turns || a.bones != b.bones || a.sprite != b.sprite || a.stream != b.stream)
        return false;
    for (std::uint32_t k = 0; k < Body::kBlocks; ++k)
        if (a.where[k] != b.where[k]) return false;
    if (a.sprite && (a.sprite_in[0] != b.sprite_in[0] || a.sprite_in[1] != b.sprite_in[1] || a.sprite_in[2] != b.sprite_in[2])) return false;
    for (std::uint32_t i = 0; i < b.pieces; ++i)
        if (a.piece[i].from != b.piece[i].from || a.piece[i].tail != b.piece[i].tail || !b.piece[i].copied != !((b.reads >> i) & 1u)) return false;
    for (const ShapeCopy *c = g_shape_copies + s.copies_at, *end = c + s.copies; c != end; ++c)
        for (std::uint32_t e = 0; e < c->elems; ++e)
            if (std::memcmp(a.list + c->dst + e * 16u, b.list + c->dst + e * 16u, c->words * 4u) != 0) return false;
    return true;
}

// The list at `list` as far as its return, if it is of the form above (read_programs, read_rest): by its Shape where
// it has one. (Not inlined: in body_hook, as read_body was, it cost the console's fight 0.09 ms a frame with the
// switch off, the rest of body_hook's code made worse by it.)
[[gnu::noinline]] bool read_list(std::uint32_t list, Body &b) {
    const ps2::phase::Scope phase_scope(ps2::phase::kRead);
    Tag t;
    std::uint32_t at = list;
    if (!read_programs(at, b, t)) return false;
    b.shape = nullptr;
    b.at = at;
    b.direct = 0;
    if (direct_tag(t)) return read_direct(at, b);
    g_direct_same.frame = ~0ull;  // (a list's own pieces go into Body::list: no record's block stands in it)
    lean_forget();
    const int mode = templates_mode();
    if (!mode || !shapes_ready()) {
        const bool read = read_rest(at, t, b);
        // (T5_UNREAD: the tags of the lists that are not of the form, the first few)
        if (static const bool say = !ps2::os::env("T5_UNREAD").empty(); say && !read) {
            static int said = 0;
            if (said++ < 12) {
                std::fprintf(stderr, "[t5] unread list at %08X (frame %u):", at, static_cast<unsigned>(ps2::frame_count()));
                std::uint32_t a = at;
                for (int k = 0; k < 20; ++k) {
                    Tag x;
                    if (!tag_at(a, x)) break;
                    std::fprintf(stderr, " [%08X %08X %08X]", x.w[0], x.w[1], x.w[3]);
                    if (x.id() == 6 || x.id() == 0 || x.id() == 7) break;
                    a = x.id() == 1 ? a + 16u + x.qwc() * 16u : a + 16u;
                    if (x.id() == 1 && x.qwc()) std::fprintf(stderr, "{%08X %08X}", load<std::uint32_t>(g_ram + a - x.qwc() * 16u), load<std::uint32_t>(g_ram + a - x.qwc() * 16u + 4));
                    if (x.id() == 3) {
                        std::uint32_t d;
                        if (data_of(x, a - 16u, d)) std::fprintf(stderr, "{%08X %08X}", load<std::uint32_t>(g_ram + d), load<std::uint32_t>(g_ram + d + 4));
                    }
                }
                std::fprintf(stderr, "\n");
            }
        }
        return read;
    }
    ++g_shape_counts[0];
    // which Shape: the one after the last list's, its vertices' tag where it stands; else by a step over the tags
    Shape *s = g_shape_last ? g_shape_last->next : nullptr;
    std::uint32_t how = 1, why = 0;
    if (!s || at > kRamSize - s->bytes || raw32(g_ram + at + s->stream) != s->key0 || raw32(g_ram + at + s->stream + 4u) != s->key1) {
        how = 2;
        const std::uint32_t stream = find_stream(at);
        s = stream == ~0u ? nullptr : shape_find(raw32(g_ram + stream), raw32(g_ram + stream + 4u), stream - at);
        if (!s) why = stream == ~0u ? 3u : 4u;
    }
    const auto taken = [&](Shape *t) {
        ++g_shape_counts[how];
        t->used = static_cast<std::uint32_t>(ps2::frame_count());
        if (g_shape_last) g_shape_last->next = t;
        g_shape_last = t;
        b.shape = t;
    };
    const auto learnt = [&] {
        if (Shape *const t = shape_learn(at, b)) {
            if (g_shape_last) g_shape_last->next = t;
            g_shape_last = t;
        }
    };
    if (s && mode != 2) {
        const int r = shape_fill(*s, at, b);
        if (r == 0) {
            taken(s);
            return true;
        }
        why = 4u + static_cast<std::uint32_t>(r);
    } else if (s) {
        static Body c;
        const int r = shape_fill(*s, at, c);
        const bool ok = read_rest(at, t, b);
        if (!ok) ++g_shape_counts[13];
        if (r == 0 && ok && same_body(*s, c, b)) {
            taken(s);
            return true;
        }
        ++g_shape_counts[r == 0 ? 12u : 4u + static_cast<std::uint32_t>(r)];
        if (ok) learnt();
        return ok;
    }
    ++g_shape_counts[why];
    if (!read_rest(at, t, b)) {
        ++g_shape_counts[13];
        return false;
    }
    learnt();
    return true;
}
// A list a Shape filled (Body::pieces 0) with its pieces, for its way through VIF1: read_rest's.
bool body_pieces(Body &b) {
    if (b.pieces || !b.shape) return true;
    ++g_shape_counts[14];
    Tag t;
    return tag_at(b.at, t) && read_rest(b.at, t, b);
}

// The GS's registers as the setup program's last routine and a part's head leave them (setup_run, 0x0AE0;
// head_registers), from a list's blocks: PRIM, TEX0_1 (with what TEX2_1 then puts into it), CLAMP_1, TEX1_1, ALPHA_1,
// TEST_1, FOGCOL, FRAME_1 and ZBUF_1. Those that hold the value already, with nothing written to the set-up since,
// are left. `registers`, `flags`: the list's blocks; `fog_word`: quadword 47's x as the list leaves it.
void list_registers(const std::uint8_t *registers, const std::uint8_t *flags, std::uint32_t fog_word, std::uint8_t *mem, bool shine, bool tcc_off = false) {
    const auto L = [&](std::uint32_t n) { return registers + n * 16u; };
    const std::uint32_t mask = ld16(L(1) + 4), tex0_high = sign16((ld16(L(8) + 4) & mask) | (mask & 24u));
    const std::uint32_t alpha_low = vu_ld32(L(2)), fog_colour = (alpha_low & 0xFFFFu) == 0x44u || (alpha_low & 0xFFFFu) == 1u ? fog_word : 0u;
    const std::uint32_t depth_mask = sign16(ld16(flags + 12) | ld16(quad(mem, 55) + 8) | ld16(registers + 4));
    const auto pair = [](std::uint32_t low, std::uint32_t high) { return low | (static_cast<std::uint64_t>(high) << 32); };
    static const std::uint8_t kRegister[9] = {0x00, 0x06, 0x08, 0x14, 0x42, 0x47, 0x3D, 0x4C, 0x4E};
    const std::uint64_t now[9] = {
        pair(vu_ld32(L(6)), 0u),
        // (a highlight shader sets two bits of the head's TEX0 before it goes out: its texture function)
        pair(vu_ld32(L(8)), (((tex0_high | (shine ? 24u : 0u)) & (tcc_off ? ~4u : ~0u)) & 0x1Fu) | (vu_ld32(L(8) + 4) & ~0x1Fu)),
        pair(vu_ld32(L(3)), vu_ld32(L(3) + 4)),
        pair(vu_ld32(L(4)), vu_ld32(L(4) + 4)),
        pair(alpha_low, vu_ld32(L(2) + 4)),
        pair(vu_ld32(L(1)), 0u),
        pair(fog_colour, 0u),
        pair(vu_ld32(quad(mem, 55)), vu_ld32(L(5) + 4)),
        pair(vu_ld32(quad(mem, 55) + 4), depth_mask),
    };
    static struct Last {
        std::uint64_t value[9] = {};
        std::uint32_t generation = 0;
        bool valid = false;
    } last;
    const bool all = !last.valid || last.generation != gs::g_setup_generation;
    for (std::uint32_t i = 0; i < 9; ++i)
        if (all || last.value[i] != now[i]) {
            gs::write(kRegister[i], now[i]);
            last.value[i] = now[i];
        }
    last.generation = gs::g_setup_generation;
    last.valid = true;
}

// A sprite's list (Body::sprite) drawn from its blocks, as whole_draw draws a model's: the registers, the matrix, the
// rectangle's four vertices worked out here. False, with nothing drawn: not the sprite shader's list.
bool sprite_whole(const Body &b) {
    const ps2::phase::Scope phase_scope(ps2::phase::kSprite);
    if (g_programs.off || b.flags < 0 || !gs::strip_backend()) return false;
    const std::uint8_t *const flags = b.list + static_cast<std::uint32_t>(b.flags) * 16u;
    const std::uint32_t shader_at = ld16(flags);
    if (ld16(flags + 4) != 0) return false;
    // (the shader as VU1's code has it, by the rows of the programs the list runs, list_code: found out once for
    // each set of them, by loading the rows that wait. By all the rows' key it was found out again for every sprite
    // behind a model whose list had named another shader, and the programs loaded for it, compared word by word with
    // what VU1's memory held: 119,000 instructions a frame of a fight.)
    static struct Known {
        std::uint32_t code = ~0u, shader_at = ~0u;
        bool sprite = false;
    } memo[4];
    const std::uint32_t code = list_code(shader_at, 0u);
    Known &known = memo[(code ^ shader_at) & 3u];
    if (known.code != code || known.shader_at != shader_at) {
        send_programs();
        known.sprite = vu::program_at(0) == &kernel && vu::program_at(shader_at * 8u) == &sprite;
        known.code = code;
        known.shader_at = shader_at;
    }
    if (!known.sprite) return false;
    const auto block = [&](int which) -> const std::uint8_t * { return b.where[which] < 0 ? nullptr : b.list + static_cast<std::uint32_t>(b.where[which]) * 16u; };
    const std::uint8_t *const matrix = block(Body::kMatrix), *const registers = block(Body::kRegisters), *const material = block(Body::kMaterial);
    const std::uint8_t *const fog = block(Body::kFog);
    if (!matrix || !registers || b.where[Body::kScroll] >= 0) return false;
    std::uint8_t *const mem = g_vu1_mem;
    list_registers(registers, flags, fog ? vu_ld32(fog + 2 * 16) : vu_ld32(quad(mem, 47)), mem, false);
    gs::g_state.q = 1.0f;
    gs::StripSpace space;
    if (!gs::strip_open(space)) return false;
    const Vec4 mx = load4(matrix + 16), my = load4(matrix + 32), mz = load4(matrix + 48);
    Vec4 m = load4(matrix + 64);
    {
        const Real n = Real(0.0f) - ldf(registers + 5 * 16);
        const Real nearest = smaller(Real(ldf(registers + 7 * 16)), Real(ldf(matrix + 8)) + n);
        const Real k = n * vufast::div(Real(1.0f), nearest - 1.0f) + 1.0f;
        m.z = static_cast<float>(k * m.z);
    }
    struct In {
        const std::uint8_t *const *at;
        // (quadwords 0 and 1: four words each; 2 to 7 and 8 to 11: two words each)
        const std::uint8_t *lane(std::uint32_t n, std::uint32_t k) const { return n < 2 ? at[0] + n * 16u + k * 4u : n < 8 ? at[1] + (n - 2u) * 8u + k * 4u : at[2] + (n - 8u) * 8u + k * 4u; }
        Real f(std::uint32_t n, std::uint32_t k) const { return loadf(lane(n, k)); }
        std::uint32_t w(std::uint32_t n, std::uint32_t k) const { return load<std::uint32_t>(lane(n, k)); }
    };
    const float material_alpha = material ? static_cast<float>(Real(1.0f) * ldf(material + 8)) : 1.0f;
    sprite_strip(In{b.sprite_in}, mx, my, mz, m, ldf(matrix + 12), material_alpha, space);
    g_list.valid = false;
    if (space.draw) gs::strip_send(g_words, g_cut, 4);
    return true;
}

// A record's bones by their numbers (Body::bone_base): the i-th bone's matrix where the model has it.
inline const std::uint8_t *live_bone(const Body &b, std::uint32_t i) { return g_ram + ((b.bone_base + (static_cast<std::uint32_t>(b.bones[16u + i]) << 6)) & ~15u); }
// (T5_BONES=check: the record has the matrices as the game's renderer gathered them, behind the numbers: the same
// as the model's now?)
std::uint32_t g_live_bones[2];  // (bones compared, bones that differed)
void live_bones_check(const Body &b, std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i) {
        ++g_live_bones[0];
        if (std::memcmp(live_bone(b, i), b.bones + 32u + i * 64u, 64) != 0 && g_live_bones[1]++ < 8)
            std::fprintf(stderr, "[t5] bones: the %u-th bone of the record at %08X is not as it was gathered (frame %u)\n", i, b.direct, static_cast<unsigned>(ps2::frame_count()));
    }
}
// The block of such bones as a list has it (0x0E60: the routine's word and the count, then the matrices), into the
// Body's list where its piece stands: for the usual way through the setup program.
void live_bones_fill(Body &b) {
    Body::Piece &p = b.piece[b.bone_piece];
    if (p.copied) return;
    p.copied = 1;
    typedef std::uint32_t __attribute__((__may_alias__)) Word;
    Word *to = reinterpret_cast<Word *>(b.list + p.to * 16u);
    const std::uint32_t count = load<std::uint32_t>(b.bones + 4) & 0xFFFFu;
    to[0] = vu_raw(0x1CCu);
    to[1] = vu_raw(count);
    to[2] = to[3] = vu_raw(0u);
    to += 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *const bone = live_bone(b, i);
        for (std::uint32_t k = 0; k < 64u; k += 4u) *to++ = vu_raw(load<std::uint32_t>(bone + k));
    }
}

extern std::uint32_t g_whole_why[14];
// (whole_keep's: a list written down again in its own entry, over another list's, in a free one; room taken for its
// parts; every list forgotten for want of room. And why a list was not written down: 5 not plain, 6 no part or not
// every part a kept one, 7 something between its parts)
std::uint32_t g_whole_notes[8];

// A list all of whose parts are kept, drawn from its blocks (Whole, above part_hook). `stream`, `words`: its vertices.
// False, with nothing drawn: not such a list now (the usual way finds out what it is, and writes that down again).
bool whole_draw(const Body &b, const std::uint32_t *stream, std::uint32_t words) {
    const ps2::phase::Scope phase_scope(ps2::phase::kWhole);
    const auto no = [](int why) {
        ++g_whole_why[why];
        return false;
    };
    if (g_programs.off || b.flags < 0 || b.turns || !gs::strip_backend()) return no(0);
    const std::uint8_t *const flags = b.list + static_cast<std::uint32_t>(b.flags) * 16u;
    const std::uint32_t shader_at = ld16(flags), first = ld16(flags + 4);
    // (the Whole the list's Shape found the last time, while it is still this list's: whole_of would find no other,
    // a list is written down where whole_of finds it)
    Shape *const shape = b.shape;
    Whole *found = nullptr;
    std::uint32_t code = 0;
    if (shape && shape->whole && shape->whole_programs == g_programs.key && shape->whole_shader_at == shader_at && shape->whole_first == first) {
        code = shape->whole_code;
        const Whole &w = *shape->whole;
        if (w.stream == stream && w.code == code && w.first == first && w.shader_at == shader_at) found = shape->whole;
        // (T5_TEMPLATES=check: what list_code and whole_of say, compared)
        if (found && templates_mode() == 2 && (list_code(shader_at, first) != code || &whole_of(stream, code, first, shader_at) != found)) ++g_shape_counts[12];
    }
    if (!found) {
        code = list_code(shader_at, first);
        found = &whole_of(stream, code, first, shader_at);
        if (shape) {
            shape->whole = found;
            shape->whole_programs = g_programs.key;
            shape->whole_code = code;
            shape->whole_shader_at = static_cast<std::uint16_t>(shader_at);
            shape->whole_first = static_cast<std::uint16_t>(first);
        }
    }
    Whole &whole = *found;
    if (whole.stream != stream || whole.words != words || whole.code != code || whole.first != first || whole.shader_at != shader_at) return no(1);
    const auto block = [&](int which) -> const std::uint8_t * { return b.where[which] < 0 ? nullptr : b.list + static_cast<std::uint32_t>(b.where[which]) * 16u; };
    const std::uint8_t *const matrix = block(Body::kMatrix), *const lights_at = block(Body::kLights), *const material = block(Body::kMaterial);
    const std::uint8_t *const fog = block(Body::kFog), *const bones = b.bones, *const scroll = block(Body::kScroll), *const registers = block(Body::kRegisters);
    const Kind *const kind = whole.kind;
    const Look look = kind->look;
    const bool skinned = first != 0, shine = look == Look::Shiny, env = look == Look::Env, lit = look == Look::Lit || shine || env;
    // (skingx, as part_hook made its parts: SkinGx. A list is written down only for the highlight's parts that the
    // transform unit lights, not T5_HIGHLIGHTS's)
    const bool palette = skin_gx() && skinned && (look == Look::Lit || shine);
    const std::uint8_t *const env_at = block(Body::kEnv);
    if (env && !env_at) return no(2);
    // what part_hook asks of the memory, asked of the blocks that would have written it
    if (!matrix || !registers || !fog || (lit && !lights_at) || (kind->plain31 && !lights_at) || (kind->plain47 && ld16(fog + 2 * 16 + 8) != 0)) return no(3);
    if ((scroll != nullptr) != whole.scroll || (scroll && ld16(scroll + 4) != kind->st_q) || (skinned && !bones) || whole.clip != b.clip) return no(4);
    // (a projected part's matrix: the block of 0x06A8, which puts it where part_hook reads it, quadwords 32 to 35)
    const std::uint8_t *const projected_at = block(Body::kProjected), *const alpha_at = block(Body::kAlpha) ? block(Body::kAlpha) : projected_at;
    const Projected projected = kind->projected && projected_at ? projected_of(projected_at + 16) : Projected{};
    if (kind->projected && !projected.ok) return no(3);
    // (0x06A8 without a projected shader: its light's rows are for a program this does not stand for)
    if (projected_at && !kind->projected) return no(3);
    std::uint8_t *const mem = g_vu1_mem;

    // the material's alpha (part_hook): 1, or the w of 0x0728's or 0x06A8's quadword, times the material's own
    const Real alpha_first = alpha_at ? Real(ldf(alpha_at + 12)) : Real(1.0f);
    const float alpha_scale = material ? static_cast<float>(alpha_first * ldf(material + 8)) : static_cast<float>(alpha_first);
    const bool scaled = look == Look::Coloured && g_alpha_scaled && alpha_scale >= 0.0f && alpha_scale <= 1.0f;
    const std::uint32_t alpha_by = scaled ? static_cast<std::uint32_t>(alpha_scale * 255.0f + 0.5f) : 0u;
    const std::uint32_t alpha = scaled ? 65536u
                                : look == Look::Coloured ? (alpha_scale >= 0.0f && alpha_scale <= 255.0f ? static_cast<std::uint32_t>(alpha_scale * 65536.0f + 0.5f) : 65536u)
                                : shine ? 0u
                                        : gs::strip_alpha(vufast::ftoi_word(Real(alpha_scale) * 128.0f, 1.0f) & 0xFFu);
    const bool alpha_kept = look == Look::Coloured || look == Look::Flat;

    g_lap(0xB003u);
    list_registers(registers, flags, vu_ld32(fog + 2 * 16), mem, shine, kind->tcc_off);
    g_lap(0xB004u);
    gs::g_state.q = 1.0f;
    gs::StripSpace space;
    if (!gs::strip_open(space, env)) return no(5);
    g_lap(0xB005u);

    // the matrix to the screen, its depths' bias (0x0AE0), and with it how near the eye a part may come
    const Vec4 cx = load4(matrix + 16), cy = load4(matrix + 32), cz = load4(matrix + 48);
    Vec4 c = load4(matrix + 64);
    {
        const Real n = Real(0.0f) - ldf(registers + 5 * 16);
        const Real nearest = smaller(Real(ldf(registers + 7 * 16)), Real(ldf(matrix + 8)) + n);
        const Real k = n * vufast::div(Real(1.0f), nearest - 1.0f) + 1.0f;
        c.z = static_cast<float>(k * c.z);
    }
    const Transform transform(cx, cy, cz, c, __builtin_fabsf(ldf(matrix + 12)));
    const Cuts cuts(transform);

    // every part still the kept list it was
    const std::uint32_t frame_now = static_cast<std::uint32_t>(ps2::frame_count());
    const WholePart *const parts = g_whole_parts + whole.parts;
    const std::uint32_t *w = stream;
    for (std::uint32_t i = 0; i < whole.count; ++i) {
        Kept &k = g_kept[parts[i].part];
        w += parts[i].gap;
        if (k.start != w) return no(6);
        if (kind->angular && ps2::frame_count() - k.born >= kAngularFrames) return no(13);
        if (k.shader != whole.shader || !k.list.at || (k.skin != nullptr) != skinned || (skinned && (k.skin->gx != 0) != palette)) return no(7);
        if (alpha_kept && k.alpha != alpha) return no(8);
        if (k.projected != projected.key) return no(8);
        // (the two words of the game's model a part was kept from: looked at every fourth frame, a quarter of the parts
        // each frame. Each is a miss in the game's memory, and the 1600 a frame were 2.3% of the console's fight; a model
        // put where another was, of its size and its tags, shows at most three frames late)
        if (((frame_now + i) & 3u) == 0 && (w[6] != k.sample[0] || w[k.words / 2u] != k.sample[1])) return no(9);
        if ((++k.uses & 255u) == 0 && stream_sum(w, k.words) != k.sum) return no(10);
        if (k.textured != space.textured || k.su != space.su || k.sv != space.sv) return no(11);
        // (a part no bone moves, of a model that is not clipped: all of it further than the nearest depth)
        if (!skinned && !b.clip && (g_near_cut || kind->near_cut)) {
            const Real depth = cuts.w0 + cuts.wx * k.centre[0] + cuts.wy * k.centre[1] + cuts.wz * k.centre[2];
            const Real reach = Real(k.radius) * k.radius * (cuts.wx * cuts.wx + cuts.wy * cuts.wy + cuts.wz * cuts.wz);
            if (!(depth > 0 && depth * depth > reach)) return no(12);
        }
        w += k.words;
    }
    g_lap(0xB006u);
    // (every part this frame's before any is drawn: the drawing may run short of heap, and give_back lets go of no part
    // this frame has used)
    for (std::uint32_t i = 0; i < whole.count; ++i) g_kept[parts[i].part].frame = ps2::frame_count();
    g_list.valid = false;
    g_part_stats.taken += whole.count;
    g_part_stats.again += whole.count;
    g_part_stats.whole += whole.count;
    whole.used = static_cast<std::uint32_t>(ps2::frame_count());
    if (!space.draw) return true;

    static gs::StripTransform t;
    transform.rows(t);
    if (lit) {
        // (the lights' colours times the material's, 0x0570)
        const auto times = [&](const std::uint8_t *colour, const std::uint8_t *by) -> Vec4 {
            if (!by) return {Real(ldf(colour)), Real(ldf(colour + 4)), Real(ldf(colour + 8)), Real(0)};
            return {Real(ldf(colour)) * ldf(by), Real(ldf(colour + 4)) * ldf(by + 4), Real(ldf(colour + 8)) * ldf(by + 8), Real(0)};
        };
        const std::uint8_t *const by = material ? material + 32 : nullptr;
        lights(t, load4(lights_at + 9 * 16), load4(lights_at + 10 * 16), load4(lights_at + 11 * 16), times(lights_at + 16, by), times(lights_at + 32, by),
               times(lights_at + 48, by), times(lights_at + 8 * 16, material ? material + 16 : nullptr));
    } else {
        unlit(t);
    }
    t.alpha = lit ? alpha : alpha_by;
    t.scaled = scaled ? 1 : 0;
    t.tinted = kind->vcol ? 1 : 0;
    t.scroll[0] = scroll ? ldf(scroll + 16) * ldf(scroll + 8) * space.su : 0.0f;
    t.scroll[1] = scroll ? ldf(scroll + 20) * ldf(scroll + 12) * space.sv : 0.0f;
    if (kind->projected) t.scroll[0] = projected.s[3] * space.su, t.scroll[1] = projected.t[3] * space.sv;
    t.lit = lit ? 1 : 0;
    t.cull = kind->cull ? 1 : 0;
    t.indexed = skinned ? 1 : 0;
    t.palette = palette ? 1 : 0;
    t.env = env ? 1 : 0;
    if (env) {
        const float hu = 0.5f * space.su, hv = 0.5f * space.sv;
        for (int k = 0; k < 3; ++k) {
            t.env_rows[0][k] = ldf(env_at + 16u + static_cast<std::uint32_t>(k) * 16u) * hu;
            t.env_rows[1][k] = -ldf(env_at + 16u + static_cast<std::uint32_t>(k) * 16u + 4u) * hv;
        }
        t.env_rows[0][3] = hu;
        t.env_rows[1][3] = hv;
    }
    // (from here on a part that cannot be drawn is left out of this frame, and the list goes the usual way the next)
    g_lap(0xB007u);
    if (!gs::strip_transform(t, space)) {
        whole.stream = nullptr;
        return true;
    }
    g_lap(0xB008u);
    if (skinned) {
        // the bones' columns, from the list's tag to where the skinning reads them (0x0E60)
        const std::uint32_t count = load<std::uint32_t>(bones + 4) & 0xFFFFu;
        const std::uint8_t *from = bones + 16;
        ++g_bone_lists;
        ++g_bone_generation;  // (skingx: the palette's matrices made of the bones before are not these)
        g_bones_copied += count;
        if (bones == g_bones_last) ++g_bone_lists_again;
        g_bones_last = bones;
        if (b.bone_base) {
            // (a record's bones by their numbers: each from the model's own; and whether they are what the record
            // was written of, tekken5_direct.hpp: bones_word)
            std::uint32_t held = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint8_t *const bone = live_bone(b, i);
                std::uint8_t *const to = quad(mem, 936u + 7u * i);
                for (std::uint32_t k = 0; k < 64u; k += 4u) vu_st32(to + k, load<std::uint32_t>(bone + k));
                held = t5::bones_word(held, load<std::uint32_t>(bone), load<std::uint32_t>(bone + 20u), load<std::uint32_t>(bone + 48u), load<std::uint32_t>(bone + 52u), load<std::uint32_t>(bone + 56u));
            }
            if (held != load<std::uint32_t>(bones + 12u)) t5::bones_moved_note(b.bone_base);
            if (t5::direct_bones() == 2) live_bones_check(b, count);
        } else
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint8_t *const to = quad(mem, 936u + 7u * i);
            for (std::uint32_t k = 0; k < 64u; k += 4u, from += 4) vu_st32(to + k, load<std::uint32_t>(from));
        }
    }
    const std::uint64_t frame = ps2::frame_count();
    g_lap(0xB009u);
    const ps2::phase::Scope phase_kept(ps2::phase::kKeptLoop);
    for (std::uint32_t i = 0; i < whole.count; ++i) {
        Kept &k = g_kept[parts[i].part];
        k.frame = frame;
        if (palette) {
            if (!skin_gx_draw(k.skin, k.list, mem)) whole.stream = nullptr;
        } else if (skinned) {
            float *const out = static_cast<float *>(gs::strip_room(k.count * 24u));
            if (!out) {
                whole.stream = nullptr;
                continue;
            }
            {
                const ps2::phase::Scope phase_scope(ps2::phase::kSkin);
                skin_part(k.skin, out, mem, k.count);
            }
            g_lap(0xB00Au);
            if (!gs::strip_part_again(out, 24, k.count, k.list)) whole.stream = nullptr;
        } else if (!gs::strip_part_again(nullptr, 0, 0, k.list)) {
            whole.stream = nullptr;
        }
        g_lap(0xB00Cu);
    }
    return true;
}

// (the list that went the usual way: what it was found to be, for whole_draw. `code`: the programs' rows as they
// stood for it.)
void whole_keep(const std::uint32_t *stream, std::uint32_t words, std::uint32_t code, std::uint32_t first, std::uint32_t shader_at, bool scroll, bool clip) {
    const Record &rec = g_record;
    if (static const bool say = !ps2::os::env("T5_WHOLE_NEW").empty(); say && (!rec.plain || !rec.count || rec.calls != rec.count))
        std::fprintf(stderr, "[t5] whole not kept: frame %u stream %08X words %u shader_at %04X first %04X plain %d parts %u calls %u valid %d look %d\n",
                     static_cast<unsigned>(ps2::frame_count()), static_cast<unsigned>(reinterpret_cast<const std::uint8_t *>(stream) - g_ram), words, shader_at, first, rec.plain ? 1 : 0,
                     rec.count, rec.calls, g_list.valid ? 1 : 0, g_list.kind ? static_cast<int>(g_list.kind->look) : -1);
    if (!rec.plain) ++g_whole_notes[5];
    else if (!rec.count || rec.calls != rec.count || g_programs.off || !g_list.kind) ++g_whole_notes[6];
    if (!rec.plain || !rec.count || rec.calls != rec.count || g_programs.off || !g_list.kind) return;
    // (nothing in the stream but the parts: what lies between them and behind the last is NOPs, whatever their low bits)
    std::uint16_t gaps[kWholeParts];
    std::uint32_t at = 0;
    for (std::uint32_t i = 0; i <= rec.count; ++i) {
        const std::uint32_t to = i < rec.count ? rec.at[i] : words;
        if (to < at || to - at > 0xFFFFu) return void(++g_whole_notes[7]);
        if (i < rec.count) gaps[i] = static_cast<std::uint16_t>(to - at);
        for (; at < to; ++at)
            if (le32(stream + at) >> 24) return void(++g_whole_notes[7]);
        if (i < rec.count) at += g_kept[rec.part[i]].words;
    }
    Whole &whole = whole_of(stream, code, first, shader_at);
    ++g_whole_notes[whole.stream == stream && whole.code == code ? 0 : whole.stream ? 1 : 2];
    if (static const bool say = !ps2::os::env("T5_WHOLE_NEW").empty(); say && !(whole.stream == stream && whole.code == code))
        std::fprintf(stderr, "[t5] whole new: frame %u stream %08X words %u shader_at %04X first %04X parts %u look %d\n", static_cast<unsigned>(ps2::frame_count()),
                     static_cast<unsigned>(reinterpret_cast<const std::uint8_t *>(stream) - g_ram), words, shader_at, first, rec.count, g_list.kind ? static_cast<int>(g_list.kind->look) : -1);
    if (whole.room < rec.count) {
        ++g_whole_notes[3];
        // (room for its parts: when there is none left, every list is forgotten and found again)
        if (g_whole_parts_used + rec.count > kWholePool) {
            ++g_whole_notes[4];
            for (Whole &w : g_wholes) w = Whole{};
            g_whole_parts_used = 0;
        }
        whole.parts = static_cast<std::uint16_t>(g_whole_parts_used);
        whole.room = static_cast<std::uint8_t>(rec.count);
        g_whole_parts_used += rec.count;
    }
    whole.stream = stream;
    whole.used = static_cast<std::uint32_t>(ps2::frame_count());
    whole.words = words;
    whole.code = code;
    whole.shader_at = static_cast<std::uint16_t>(shader_at);
    whole.first = static_cast<std::uint16_t>(first);
    whole.kind = g_list.kind;
    whole.shader = g_list.shader;
    whole.scroll = scroll;
    whole.clip = clip;
    whole.count = static_cast<std::uint8_t>(rec.count);
    for (std::uint32_t i = 0; i < rec.count; ++i) g_whole_parts[whole.parts + i] = {rec.part[i], gaps[i]};
}

// A list left to its tags whose parts are written down all the same (a clipped model's, see Body::clip): what it is
// said to be when the next list comes.
struct Left {
    bool waits = false, scroll = false;
    const std::uint32_t *stream = nullptr;
    std::uint32_t words = 0, code = 0, first = 0, shader_at = 0;
} g_left;

// (what became of the lists body_hook was asked about: all, read, drawn whole, sprites drawn, sprites left, left for
// their clipping, gone the usual way; and why whole_draw did not draw one: 0 off or no flags, 1 not written down,
// 2 no environment block, 3 a block missing, 4 scroll, bones or clipping not as written down, 5 no room in the
// frame, 6 a part's stream moved, 7 its shader or list, 8 its alpha, 9 its samples, 10 its sum, 11 its texture's size,
// 12 too near, 13 an angular map's part due to be made again)
std::uint32_t g_list_counts[7];
std::uint32_t g_whole_why[14];

void body_hook(std::uint32_t list, dmac::ListTaken &taken) {
    const ps2::phase::Scope phase_scope(ps2::phase::kHook);
    g_lap = spans::Laps{};
    ++g_list_counts[0];
    static const bool off = ps2::os::env("T5_BODIES") == "0" || !ps2::os::env("T5_SETUP").empty() || !ps2::os::env("PS2_TRACE_KICK").empty();
    if (off || check_on()) return;
    if (g_left.waits) {
        g_left.waits = false;
        g_record.on = false;
        whole_keep(g_left.stream, g_left.words, g_left.code, g_left.first, g_left.shader_at, g_left.scroll, true);
    }
    static Body b;
    b.program_count = 0;
    b.flags = -1;
    std::memset(b.where, 0xFF, sizeof b.where);
    // (a record: read for whole_draw alone first, read_direct_lean)
    static const bool lean_on = ps2::os::env("T5_LEAN") != "0";
    bool lean = false;
    if (lean_on && list <= kRamSize - 16u && load<std::uint32_t>(g_ram + list) == 0x60000000u && load<std::uint32_t>(g_ram + list + 8u) == t5::kDirectMagic) {
        lean = read_direct_lean(list, b);
        if (!lean) {
            b.flags = -1;
            std::memset(b.where, 0xFF, sizeof b.where);
        }
    }
    if (!lean && !read_list(list, b)) return;
    ++g_list_counts[1];
    g_lap(0xB001u);
    std::uint32_t tops;
    // (a record's part has no tags to be left to for a cycle of 4/4, which the frame starts with; its vertices would
    // have left 1/1)
    if (b.direct) vif::list_cycle_plain();
    if (!vif::list_begin(tops)) {
        // (a list is left to its tags. A record has none: where the unit is stalled, by a command with the interrupt
        // bit that the game's handler answers, the chain waits and the record is asked about again; in a frame that
        // is not drawn nothing is lost with it; anything else is counted)
        if (b.direct) {
            const std::uint32_t why = vif::list_begin_why();
            if ((why & 16u) && !(why & 0x306u)) {
                ++g_direct_read[3];
                taken.again = true;
            } else if (!(why & 256u)) {
                ++g_direct_read[2];
            }
        }
        return;
    }
    Tag t;
    std::uint32_t data;
    // the programs: kept back (g_programs), or as the tags they are
    for (std::uint32_t k = 0; k < b.program_count; ++k) {
        const std::uint32_t at = b.programs[k];
        tag_at(at, t);
        data_of(t, at, data);
        if (!g_programs.off) {
            const std::uint32_t count = (t.w[3] >> 16) & 0xFFu;
            if (Programs::Row *const row = g_programs.row(t.w[3] & 0xFFFFu)) {
                if (row->source != data || row->count != (count ? count : 256u) || row->waits) {
                    row->source = data;
                    row->count = count ? count : 256u;
                    row->tag = at;
                    row->waits = true;
                    g_programs.sum();
                }
                taken.last = at;
                taken.next = at + 16u;
                continue;
            }
            send_programs();
            g_programs.off = true;
        }
        const bool stalled = vif::transfer_tagged(1, reinterpret_cast<const std::uint32_t *>(g_ram + at + 8u), g_ram + data, t.qwc());
        taken.last = at;
        taken.next = at + 16u;
        if (stalled) {
            taken.stalled = true;
            return;
        }
    }
    // (the setup program as VU1's code has it now, and the registers' command on the way it goes here)
    std::uint8_t *const mem = g_vu1_mem;
    static std::uint32_t code = 0;
    static bool ours = false;
    if (code != vu::code_generation1() || !code) {
        ours = vu::program_at(0x128u) == &setup;
        code = vu::code_generation1();
    }
    const std::uint32_t mask_word = b.flags >= 0 ? vu_ld32(b.list + static_cast<std::uint32_t>(b.flags) * 16u + 8) : vu_ld32(quad(mem, 49) + 8);
    std::uint32_t unused;
    // (the registers' routine's two other ways, setup_run: a list is left to its tags for them. A record has no tags:
    // it goes the usual way here, and setup_run hands the routine to the game's own code)
    const bool own_way = mask_word != 0 || ld16(quad(mem, 55) + 8) != 0;
    if (!ours || (own_way && !b.direct) || !vif::list_begin(unused)) {
        // (a record nothing here can take: its part is not drawn)
        if (b.direct) ++g_direct_read[2];
        return;
    }
    // the vertices: a tag's, or a record's
    std::uint32_t stream_quads;
    if (b.direct) {
        data = b.direct_data;
        stream_quads = b.direct_quads;
    } else {
        tag_at(b.stream, t);
        data_of(t, b.stream, data);
        stream_quads = t.qwc();
    }
    static const bool whole_on = ps2::os::env("T5_WHOLE") != "0" && parts_which() == 31u;
    if (b.sprite) {
        // (a sprite's list: drawn here, or left to its tags)
        static const bool sprites_on = whole_on && ps2::os::env("T5_SPRITES") != "0" && ps2::os::env("T5_SPRITES") != "shader";
        if (sprites_on && sprite_whole(b)) {
            ++g_list_counts[3];
            taken.last = b.stream;
            taken.next = b.stream + 16u;
            taken.returned = true;
        } else {
            ++g_list_counts[4];
        }
        return;
    }
    const std::uint32_t *const stream = reinterpret_cast<const std::uint32_t *>(g_ram + data);
    g_lap(0xB002u);
    if (whole_on && !own_way && whole_draw(b, stream, stream_quads * 4u)) {
        ++g_list_counts[2];
        // (the return: the tag behind the vertices', or the record's own)
        taken.last = b.direct ? b.direct : b.stream + 16u;
        taken.next = taken.last + 16u;
        taken.returned = true;
        return;
    }
    if (lean) {
        // (not drawn whole: the usual way, for which the record is read as read_direct reads it)
        b.program_count = 0;
        b.flags = -1;
        std::memset(b.where, 0xFF, sizeof b.where);
        if (!read_list(list, b) || !b.direct) return void(++g_direct_read[2]);
    }
    const std::uint8_t *const flags_at = b.flags >= 0 ? b.list + static_cast<std::uint32_t>(b.flags) * 16u : nullptr;
    if (b.clip && !b.direct) {
        ++g_list_counts[5];
        // (left to its tags; its parts are written down as they come by the hook)
        if (whole_on && flags_at && !g_programs.off) {
            g_left.waits = true;
            g_left.stream = stream;
            g_left.words = stream_quads * 4u;
            g_left.first = ld16(flags_at + 4);
            g_left.shader_at = ld16(flags_at);
            g_left.code = list_code(g_left.shader_at, g_left.first);
            g_left.scroll = b.where[Body::kScroll] >= 0;
            g_list.kind = nullptr;
            g_record.on = true;
            g_record.plain = true;
            g_record.calls = g_record.count = 0;
            g_record.base = stream;
            g_record.words = g_left.words;
        }
        return;
    }
    ++g_list_counts[6];
    const ps2::phase::Scope phase_usual(ps2::phase::kUsual);
    if (!body_pieces(b)) return;
    vif::list_turn(0x14000025u);
    vu::ran1();
    if (b.direct && b.bone_base) live_bones_fill(b);
    body_fill(b);
    // (a record's part that the clipping pass may cut: that pass's programs read its two matrices where a list's
    // UNPACKs would have put them, setup_run's 0x02B8, so the list goes into the memory there as well)
    if (b.clip)
        for (std::uint32_t n = 0; n < b.quads; ++n) std::memcpy(quad(mem, (tops & 0xFFFFu) + n), b.list + n * 16u, 16);
    setup_run(vu::regs1(), mem, tops & 0xFFFFu, b.list);
    static const std::uint32_t kNops[2] = {0, 0};
    // (a record has no tag for its vertices: the chain is at its return already)
    taken.last = b.direct ? b.direct : b.stream;
    taken.next = taken.last + 16u;
    taken.returned = b.direct != 0;
    g_list.kind = nullptr;
    g_record.on = whole_on;
    g_record.plain = true;
    g_record.calls = g_record.count = 0;
    g_record.base = stream;
    g_record.words = stream_quads * 4u;
    const bool stalled = vif::transfer_tagged(1, kNops, g_ram + data, stream_quads);
    g_record.on = false;
    if (stalled) {
        taken.stalled = true;
        return;
    }
    if (whole_on && flags_at) whole_keep(stream, stream_quads * 4u, list_code(ld16(flags_at), ld16(flags_at + 4)), ld16(flags_at + 4), ld16(flags_at), b.where[Body::kScroll] >= 0, b.clip);
    if (!b.direct) {
        taken.last = b.stream + 16u;
        taken.next = b.stream + 32u;
    }
    taken.returned = true;
    taken.stalled = vif::transfer_tagged(1, kNops, g_ram + taken.next, 0);
}

}

// Whether the game's renderer writes records for its parts (tekken5_direct.hpp): only where body_hook reads them and
// draws lists whole. (Asked when the first part comes, after the runner's --env.)
namespace t5 {
// The models whose bones were found moved between a record's writing and its drawing (tekken5_direct.hpp), by where
// their bones lie: a few of a stage at most. (Never forgotten: a model taken for one of them wrongly has its bones
// gathered as every model's were before, nothing worse. T5_BONES_MOVED=0: none is noted.)
std::uint32_t g_bones_moved[16], g_bones_moved_count = 0, g_bones_moved_notes = 0;
bool bones_moved(std::uint32_t base) {
    base &= 0x0FFFFFFFu;  // (the reader's address has the mirror's bits off, part_list's may have them)
    for (std::uint32_t i = 0; i < g_bones_moved_count; ++i)
        if (g_bones_moved[i] == base) return true;
    return false;
}
void bones_moved_note(std::uint32_t base) {
    static const bool on = ps2::os::env("T5_BONES_MOVED") != "0";
    ++g_bones_moved_notes;
    if (!on || bones_moved(base)) return;
    g_bones_moved[g_bones_moved_count < 16u ? g_bones_moved_count++ : (g_bones_moved_notes & 15u)] = base & 0x0FFFFFFFu;
}
int direct_bones() {
    static const int how = ps2::os::env("T5_BONES") == "copy" ? 0 : ps2::os::env("T5_BONES") == "check" ? 2 : 1;
    return how;
}
std::uint32_t g_direct_counts[8];
bool direct_on() {
    static const bool on = ps2::os::env("T5_DIRECT") != "0" && ps2::os::env("T5_BODIES") != "0" && ps2::os::env("T5_SETUP").empty() && ps2::os::env("PS2_TRACE_KICK").empty() &&
                           ps2::os::env("T5_WHOLE") != "0" && parts_which() == 31u && !check_on() && ps2::os::env("PS2_EE_NATIVE_CHECK").empty() &&
                           ps2::os::env("PS2_EE_NATIVE_POISON").empty() && ps2::os::env("PS2_EE_NATIVES") != "0" && gs::strip_backend();
    return on;
}
}

// The runner's side of the title (host/title.hpp).
namespace ps2wii::title {

const char *name() { return "tekken5"; }
const char *display_name() { return "Tekken 5"; }

// What became of the parts in the vblanks since the last call: taken, made into lists, drawn from kept ones, of those
// in whole lists, near the eye, of another form, another shader's.
void report(std::uint32_t vblanks) {
    static std::uint32_t before[7];
    const std::uint32_t now[7] = {g_part_stats.taken, g_part_stats.made, g_part_stats.again, g_part_stats.whole, g_part_stats.near, g_part_stats.not_parsed, g_part_stats.other};
    if (!vblanks) vblanks = 1;
    WL_LOG_I("tekken5", "parts a vblank: %u taken (%u made, %u from kept ones, %u of those in whole lists, %u near), %u of another form, %u another shader's",
             static_cast<unsigned>((now[0] - before[0]) / vblanks), static_cast<unsigned>((now[1] - before[1]) / vblanks), static_cast<unsigned>((now[2] - before[2]) / vblanks),
             static_cast<unsigned>((now[3] - before[3]) / vblanks), static_cast<unsigned>((now[4] - before[4]) / vblanks), static_cast<unsigned>((now[5] - before[5]) / vblanks),
             static_cast<unsigned>((now[6] - before[6]) / vblanks));
    for (int i = 0; i < 7; ++i) before[i] = now[i];
    if (!Refused::on()) {
        // (the lists since the last call, and why whole_draw left some to the usual way: g_whole_why's numbers)
        static std::uint32_t lists_before[7], why_before[14], lean_before[3];
        char why[160];
        int at = 0;
        why[0] = 0;
        for (int i = 0; i < 14; ++i) {
            if (g_whole_why[i] != why_before[i] && at < 140) at += std::snprintf(why + at, sizeof why - static_cast<std::size_t>(at), " %d: %u", i, static_cast<unsigned>(g_whole_why[i] - why_before[i]));
            why_before[i] = g_whole_why[i];
        }
        static std::uint32_t moved_before = 0;
        if (t5::g_bones_moved_notes != moved_before)
            WL_LOG_I("tekken5", "bones: %u records' bones were moved before they were drawn; %u models' bones are gathered for it", static_cast<unsigned>(t5::g_bones_moved_notes - moved_before),
                     static_cast<unsigned>(t5::g_bones_moved_count));
        moved_before = t5::g_bones_moved_notes;
        WL_LOG_I("tekken5", "lists since the last line: %u asked, %u drawn whole, %u the usual way, %u sprites; records read lean %u, not %u (%u blocks copied); not whole for%s",
                 static_cast<unsigned>(g_list_counts[0] - lists_before[0]), static_cast<unsigned>(g_list_counts[2] - lists_before[2]), static_cast<unsigned>(g_list_counts[6] - lists_before[6]),
                 static_cast<unsigned>(g_list_counts[3] - lists_before[3]), static_cast<unsigned>(g_lean_counts[0] - lean_before[0]), static_cast<unsigned>(g_lean_counts[1] - lean_before[1]),
                 static_cast<unsigned>(g_lean_counts[2] - lean_before[2]), at ? why : " nothing");
        for (int i = 0; i < 7; ++i) lists_before[i] = g_list_counts[i];
        for (int i = 0; i < 3; ++i) lean_before[i] = g_lean_counts[i];
    }
    {
        static std::uint32_t vertices_before = 0, parts_before = 0;
        static std::uint32_t lists_before = 0, copied_before = 0, again_before = 0;
        WL_LOG_I("tekken5", "skinned a vblank: %u vertices in %u parts; bones copied %u in %u lists, %u of those the same bones as the list before",
                 static_cast<unsigned>((g_skinned_vertices - vertices_before) / vblanks), static_cast<unsigned>((g_skinned_parts - parts_before) / vblanks),
                 static_cast<unsigned>((g_bones_copied - copied_before) / vblanks), static_cast<unsigned>((g_bone_lists - lists_before) / vblanks),
                 static_cast<unsigned>((g_bone_lists_again - again_before) / vblanks));
        vertices_before = g_skinned_vertices;
        parts_before = g_skinned_parts;
        lists_before = g_bone_lists;
        copied_before = g_bones_copied;
        again_before = g_bone_lists_again;
        // (skingx: the vertices GX's matrix palette moved, not skinned here: SkinGx)
        static std::uint32_t gx_before = 0, gx_parts_before = 0, gx_split_before = 0, gx_loads_before = 0;
        WL_LOG_I("tekken5", "skingx a vblank: %u vertices moved by the palette in %u parts, %u of those parts skinned here in part; %u matrices loaded",
                 static_cast<unsigned>((g_gx_vertices - gx_before) / vblanks), static_cast<unsigned>((g_gx_parts - gx_parts_before) / vblanks),
                 static_cast<unsigned>((g_gx_split - gx_split_before) / vblanks), static_cast<unsigned>((g_gx_loads - gx_loads_before) / vblanks));
        gx_before = g_gx_vertices;
        gx_parts_before = g_gx_parts;
        gx_split_before = g_gx_split;
        gx_loads_before = g_gx_loads;
        // (and what the kept skinned parts hold, pooled or not: their records and their lists)
        std::uint32_t records = 0, lists = 0, skinned = 0, listed = 0;
        for (const Kept &k : g_kept) {
            if (!k.start || !k.skin) continue;
            ++skinned;
            records += k.skin->bytes;
            lists += k.list.bytes + (k.skin->gx ? skin_gx_of(k.skin).moved_bytes : 0u);
            listed += k.list.count + (k.skin->gx ? skin_gx_of(k.skin).moved_count : 0u);
        }
        WL_LOG_I("tekken5", "kept skinned parts: %u, their records %u KB, their lists %u KB (%u vertices)", static_cast<unsigned>(skinned), static_cast<unsigned>(records >> 10),
                 static_cast<unsigned>(lists >> 10), static_cast<unsigned>(listed));
    }
    WL_LOG_I("tekken5", "kept parts: %u KB (at most %u KB); the skinning's pools %u of %u KB used, %u to malloc's heap", static_cast<unsigned>(g_kept_bytes >> 10),
             static_cast<unsigned>(kept_bytes() >> 10), static_cast<unsigned>((g_skin_pool.used + g_skin_pool_late.used) * SkinPool::kUnit >> 10),
             static_cast<unsigned>((g_skin_pool.units + g_skin_pool_late.units) * SkinPool::kUnit >> 10), static_cast<unsigned>(g_skin_fallbacks));
    // (T5_PART_STATS: and why the parts not taken were not, and what became of the lists, since the last call)
    if (Refused::on()) {
        g_refused.say();
        std::fprintf(stderr, "[t5] lists: %u asked, %u read, %u whole, %u sprites drawn, %u sprites left, %u left for clipping, %u the usual way\n", g_list_counts[0], g_list_counts[1],
                     g_list_counts[2], g_list_counts[3], g_list_counts[4], g_list_counts[5], g_list_counts[6]);
        std::fprintf(stderr, "[t5] whole lists refused:");
        for (int i = 0; i < 14; ++i) std::fprintf(stderr, " %d: %u", i, g_whole_why[i]);
        std::fprintf(stderr, "\n");
        std::fprintf(stderr, "[t5] whole lists written down: %u again, %u over another, %u new; %u took room, %u times all forgotten; not: %u not plain, %u parts, %u gaps\n", g_whole_notes[0], g_whole_notes[1],
                     g_whole_notes[2], g_whole_notes[3], g_whole_notes[4], g_whole_notes[5], g_whole_notes[6], g_whole_notes[7]);
        std::fprintf(stderr, "[t5] direct: %u records written; lists instead: %u clipped, %u other registers, %u an extra block's form, %u a light block's form, %u masked, %u fading; %u changed by a texture's function; %u read, %u with a block outside main memory, %u nothing could take, %u waited for VIF1\n",
                     t5::g_direct_counts[0], t5::g_direct_counts[1], t5::g_direct_counts[2], t5::g_direct_counts[3], t5::g_direct_counts[4], t5::g_direct_counts[5], t5::g_direct_counts[6],
                     t5::g_direct_counts[7], g_direct_read[0], g_direct_read[1], g_direct_read[2], g_direct_read[3]);
        std::fprintf(stderr, "[t5] direct: %u blocks stood from the record before, %u copied\n", g_direct_same_counts[0], g_direct_same_counts[1]);
        std::fprintf(stderr, "[t5] lean: %u records read for whole_draw alone, %u left to read_direct, %u blocks copied\n", g_lean_counts[0], g_lean_counts[1], g_lean_counts[2]);
        for (std::uint32_t &n : g_lean_counts) n = 0;
        if (t5::direct_bones() == 2) std::fprintf(stderr, "[t5] bones: %u compared with the gathered ones, %u differed\n", g_live_bones[0], g_live_bones[1]);
        g_direct_same_counts[0] = g_direct_same_counts[1] = 0;
        for (std::uint32_t &n : t5::g_direct_counts) n = 0;
        for (std::uint32_t &n : g_direct_read) n = 0;
        static std::uint32_t shapes_before[15];
        std::fprintf(stderr, "[t5] list shapes (T5_TEMPLATES %d):", templates_mode());
        for (int i = 0; i < 15; ++i) std::fprintf(stderr, "%s %u %s", i ? "," : "", g_shape_counts[i] - shapes_before[i], kShapeCountNames[i]);
        std::fprintf(stderr, "; %u rows, %u checks, %u copies of room taken\n", g_shape_rows_used, g_shape_checks_used, g_shape_copies_used);
        for (int i = 0; i < 15; ++i) shapes_before[i] = g_shape_counts[i];
        for (std::uint32_t &n : g_list_counts) n = 0;
        for (std::uint32_t &n : g_whole_why) n = 0;
        for (std::uint32_t &n : g_whole_notes) n = 0;
    }
}

// (host/platform_start.hpp: the kept parts this frame has not drawn go back to the heap, the ones not drawn for longest
// first, until `bytes` have; their lists wait for GX before they are freed, gs::strip_free. On the console a fight's
// heap runs short every frame, and one part a call, found by a look at all 2048, was 5.6% of its time.)
unsigned long give_back(unsigned long bytes) {
    unsigned long freed = 0;
    while (freed < bytes) {
        Kept *const k = next_to_let_go();
        if (!k) break;
        freed += held(*k);
        let_go(*k);
    }
    return freed ? freed | 1u : 0u;
}

void fight_start();  // (tekken5_fight.cpp: T5_FIGHT)

// The programs written by hand take the compiled ones' places, and the lists' readers their hooks.
void start() {
    fight_start();
    ps2wii::add_reclaimer(&give_back);
    // The game's sound driver has a thread look at its queue every 200 microseconds, eighty times a frame, which is
    // most of what the IOP runs: it sleeps 8 ms instead, as the runner's --iop-delay-floor 8000 has it (the sound
    // chip's output is then the same to 0.2 of 9400 RMS, wii/README.md), unless the option says another number.
    // T5_IOP_FLOOR=0: as the game asks.
    if (!ps2::g_options.iop_delay_floor && ps2::os::env("T5_IOP_FLOOR") != "0") ps2::g_options.iop_delay_floor = 8000;
    // (the skinning's pool first, while MEM1 has room: SkinPool; the kept parts' lists from it too)
    g_skin_pool.init(768u << 10);
    gs::set_kept_room(&kept_list_alloc, &kept_list_release);
    // The glow of three stages (5, 7 and 9: the moonlit field, the garden, the laboratory) is made over the finished
    // picture through the buffers at pages 0x15F to 0x16B, a dozen of them a few pixels each, forty changes of
    // buffer a frame: the GX backend keeps six buffers, so the shown one was let go before it was shown (the
    // console's picture a jumble, the PC's black), and each change copies the frame buffer out and in. The stages
    // are drawn without their glow: nothing is drawn into 0x160 to 0x16B (the half-size picture at 0x16B is the
    // pass's first draw), nor into 0x15F for the rest of such a frame (other stages keep the fighters' shadows
    // there). T5_GLOW=1: with it, as it was.
    if (ps2::os::env("T5_GLOW") != "1") gs::set_unseen_buffers(0x160u, 0x16Bu, 0x15Fu);
    std::fprintf(stderr, "[t5] the skinning's pool: %u KB at %p\n", g_skin_pool.units * SkinPool::kUnit >> 10, static_cast<void *>(g_skin_pool.base));
    if (!ps2::os::env("PS2_NO_NATIVE").empty()) return;
    ps2::vu::register_programs(kPrograms, sizeof kPrograms / sizeof kPrograms[0]);
    // PS2_NO_NATIVE_SHADERS=1: only the skinning routine
    if (ps2::os::env("PS2_NO_NATIVE_SHADERS").empty()) {
        ps2::vu::register_native_bodies(kBodies, sizeof kBodies / sizeof kBodies[0]);
        if (parts_which()) ps2::vif::set_hook(0x01000105u, &part_hook);
        ps2::dmac::set_list_hook(&body_hook);
        g_programs.off = ps2::os::env("T5_PROGRAMS") == "0" || !parts_which();
        ps2::vif::set_program_watch(&send_programs, &program_loading);
    }
}

}
