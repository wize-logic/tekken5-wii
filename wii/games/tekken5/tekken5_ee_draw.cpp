// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): what is left of the draw phase beside the models' lists (tekken5_ee.cpp), written for the
// host: the view test of a model no bone moves, the blocks a list refers to that are made anew when the world
// matrix changes (matrices, fog, the lights' colours and rows, the eye), the two rarer makers of a list's light
// tags, a part's texture scroll (its update of every frame and its tag). The list is tekken5_ee_draw.txt.
//
// Every function here keeps the registers of the game's function it stands for (arguments in a0.., result in v0),
// so that it can be called from other host code in place of guest(c, pc, frame): the comment above each says what
// it reads. None of them writes the game's stack.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

#include "ps2/system.hpp"

namespace ps2::native {

// (of tekken5_ee.cpp)
std::int32_t t5_plane_y(Cpu &c);
std::int32_t t5_plane_z(Cpu &c);
std::int32_t t5_lights(Cpu &c);
std::int32_t t5_list_link(Cpu &c);

namespace {

// The renderer's state (see tekken5_ee.cpp): the lights at +0x40, the blocks' marks at +0x68, the clip planes'
// object at +0xB0; the camera's matrices; where the frame's heap stands.
constexpr std::uint32_t kState = 0x00400D00u, kLights = kState + 0x40u, kBlocks = kState + 0x68u, kClip = kState + 0xB0u;
constexpr std::uint32_t kCamera = 0x00400480u, kHeapAt = 0x00400414u;

[[gnu::always_inline]] inline std::uint32_t word(std::uint32_t at) { return load<std::uint32_t>(PS2_RAM + at); }
[[gnu::always_inline]] inline void set_word(std::uint32_t at, std::uint32_t v) { store<std::uint32_t>(PS2_RAM + at, v); }

// `bytes` of the game's memory at a: main memory, the same through its uncached mirror at 0x20000000 (the frame's
// heap is used through it), or the scratchpad; nothing otherwise.
[[gnu::always_inline]] inline std::uint8_t *place(std::uint32_t a, std::uint32_t bytes) {
    if (std::uint8_t *const p = span(a, bytes)) [[likely]] return p;
    if ((a >> 28) == 2u) {
        a &= kRamSize - 1u;
        if (a <= kRamSize - bytes) return PS2_RAM + a;
    }
    return nullptr;
}

// The frame's heap: the block that would be taken next (16 bytes a quadword, `bytes` of them free to the host).
[[gnu::always_inline]] inline std::uint8_t *next_block(std::uint32_t &block, std::uint32_t bytes) {
    block = word(kHeapAt);
    return (block & 15u) ? nullptr : place(block, bytes);
}

// A DMA tag for VIF1 as the renderer writes them (see tekken5_ee.cpp).
[[gnu::always_inline]] inline void put_tag(std::uint8_t *q, std::uint32_t tag, std::uint32_t address, std::uint32_t command) {
    store<std::uint32_t>(q, tag);
    store<std::uint32_t>(q + 4, address);
    store<std::uint32_t>(q + 8, 0u);
    store<std::uint32_t>(q + 12, command);
}
[[gnu::always_inline]] inline std::uint32_t tag_address(std::uint32_t p) { return (p & 0x70000000u) == 0x70000000u ? p | 0xF0000000u : p & 0x0FFFFFFFu; }
// (a reference to `quads` quadwords at `block`, unpacked to where the list's count stands; the count goes on)
[[gnu::always_inline]] inline void put_ref(std::uint8_t *q, std::uint32_t block, std::uint32_t quads, std::uint32_t unpack, std::uint8_t *count, std::uint32_t elements) {
    const std::uint32_t n = load<std::uint32_t>(count);
    put_tag(q, 0x30000000u | quads, tag_address(block), n | unpack);
    store<std::uint32_t>(count, n + elements);
}

// The vector unit's programs the renderer keeps at 0xC80 to 0xD78 (VU0): 0xD00 puts the world matrix (VF28 to VF31)
// by (VF12 to VF15, whose own go to VF8 to VF11), 0xC80 multiplies it from the left by the matrix in VF24 to VF27,
// 0xD40 brings it back. A block that holds a product of the camera's and the world's: its routine's word, the
// product in the four quadwords behind it.
inline std::int32_t matrix_block(Cpu &c, std::uint32_t mark, std::uint32_t routine, std::uint32_t camera) {
    std::uint8_t *const m = span(mark, 8);
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x50);
    if (!m || !b) return -1;
    store<std::uint32_t>(m + 4, block);
    store<std::uint32_t>(b, routine);
    world_push(c);
    for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[24 + i], PS2_RAM + kCamera + camera + i * 16u);
    world_times(c);
    for (unsigned i = 0; i < 4; ++i) put128(b + 0x10u + i * 16u, c.vu0.vf[28 + i]);
    world_pop(c);
    set_word(kHeapAt, block + 0x50u);
    return 31;
}

// 0x32E128: the matrix in VF28 to VF31 (a rotation with a scale, and a place) becomes its inverse; VF1 to VF5, ACC
// and Q are what the game's function leaves. The game asks the vector unit's status for a determinant of zero
// (and divides by one then): what it returns.
inline std::uint32_t invert(Cpu &c) {
    Vu0Regs &v = c.vu0;
    vu::opmula4<0>(v, 28u, 29u);
    vu::opmsub4<0>(v, 3u, 29u, 28u);
    vu::addbc4<0>(v, 8u, 1u, 0u, v.vf[30].w[1]);
    vu::addbc4<0>(v, 8u, 2u, 0u, v.vf[30].w[2]);
    vu::opmula4<0>(v, 29u, 30u);
    vu::opmsub4<0>(v, 4u, 30u, 29u);
    vu::mulabc4<0>(v, 8u, 30u, v.vf[3].w[0]);
    vu::maddabc4<0>(v, 8u, 1u, v.vf[3].w[1]);
    vu::maddbc4<1>(v, 8u, 1u, 2u, v.vf[3].w[2]);
    const std::uint32_t zero = cfc2(c, 16u) & 1u;
    if (zero) vu::addbc4<0>(v, 8u, 1u, 0u, v.vf[0].w[3]);
    vu::opmula4<0>(v, 30u, 28u);
    vu::opmsub4<0>(v, 5u, 28u, 30u);
    vu::div(v, v.vf[0].w[3], v.vf[1].w[0]);
    vu::addbc4<0>(v, 8u, 28u, 0u, v.vf[4].w[0]);
    vu::addbc4<0>(v, 8u, 29u, 0u, v.vf[4].w[1]);
    vu::addbc4<0>(v, 8u, 30u, 0u, v.vf[4].w[2]);
    vu::addbc4<0>(v, 4u, 28u, 0u, v.vf[5].w[0]);
    vu::addbc4<0>(v, 4u, 29u, 0u, v.vf[5].w[1]);
    vu::addbc4<0>(v, 4u, 30u, 0u, v.vf[5].w[2]);
    vu::addbc4<0>(v, 2u, 28u, 0u, v.vf[3].w[0]);
    vu::addbc4<0>(v, 2u, 29u, 0u, v.vf[3].w[1]);
    vu::addbc4<0>(v, 2u, 30u, 0u, v.vf[3].w[2]);
    vu::mr32_4(v, 1u, 28u, 0u);
    vu::mr32_4(v, 1u, 29u, 0u);
    vu::mr32_4(v, 1u, 30u, 0u);
    vu::mulbc4<0>(v, 14u, 28u, 28u, v.q);
    vu::mulbc4<0>(v, 14u, 29u, 29u, v.q);
    vu::mulbc4<0>(v, 14u, 30u, 30u, v.q);
    vu::addabc4<0>(v, 15u, 0u, v.vf[0].w[0]);
    vu::msubabc4<0>(v, 15u, 28u, v.vf[31].w[0]);
    vu::msubabc4<0>(v, 15u, 29u, v.vf[31].w[1]);
    vu::msubbc4<0>(v, 15u, 31u, 30u, v.vf[31].w[2]);
    return zero;
}
constexpr std::int32_t kInvert = 42;

// The model's ball (in VF21) against the clip planes, as 0x345F60 and the groups' tests ask (tekken5_ee.cpp,
// ball_seen): 1 for a ball that reaches into the view. `frame`: the frame of the game's function that asks.
inline std::uint32_t ball_seen(Cpu &c, std::uint32_t frame, std::int32_t &n) {
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - frame);
    c.r[4].sd[0] = static_cast<std::int32_t>(kClip);
    n += 4 + t5_plane_y(c);
    vu::clip(c.vu0, 22u, 21u);
    std::uint32_t seen = 0;
    n += 10;
    if (!(cfc2(c, 18u) & 8u)) {
        n += 4;
        if (word(kClip + 4u) & 8u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(kClip);
            n += 2 + t5_plane_z(c);
        }
        vu::clip(c.vu0, 23u, 21u);
        vu::clip(c.vu0, 22u, 21u);
        seen = (cfc2(c, 18u) & 0xAA8u) ? 0u : 1u;
        n += 10;
    }
    c.r[29].d[0] = sp;
    return seen;
}

}

// 00345F60  int seen(Model *m)   a0: the model's file. v0: 1 where the model's ball (its sixteen bytes at +0x10)
// reaches into the view, or no clip planes are set. Reads sp and gp (a plane that is stale is made by the game's
// own function). Leaves the ball in VF21 and the renderer's radius and depth as the game does.
std::int32_t t5_draw_object_seen(Cpu &c) {
    const std::uint32_t model = c.r[4].w[0];
    const std::uint8_t *const ball = span(model + 0x10u, 16);
    if (!ball) return -1;
    get128(c.vu0.vf[21], ball);
    // (the ball went through v0 as two halves: its upper one stays there)
    c.r[2].d[1] = c.vu0.vf[21].d[1];
    c.f[0] = 0u;
    set_word(kBlocks + 0x50u, 0u);
    set_word(kBlocks + 0x5Cu, 0u);
    set_word(kClip + 4u, word(kClip + 4u) | 0xCu);
    std::int32_t n = 27;
    c.r[2].d[0] = word(kClip) ? ball_seen(c, 0x10, n) : 1u;
    return n;
}

// ---- the blocks a list refers to, made anew on the frame's heap ----------------------------------------------------

// 00322C70  void make(Mark *m)   a0: the mark (0x400DA0). The camera's matrix at +0x240 times the world's
// (routine 0x1F0); the block's address goes to the mark's second word.
std::int32_t t5_draw_block_view(Cpu &c) { return matrix_block(c, c.r[4].w[0], 0x3Eu, 0x240u); }
// 00322B88  the same with the camera's matrix at +0x1C0 (routine 0x2A8; the mark at 0x400D90)
std::int32_t t5_draw_block_clip(Cpu &c) { return matrix_block(c, c.r[4].w[0], 0x55u, 0x1C0u); }
// 00322818  the same with the camera's first matrix (routine 0x250; the mark at 0x400D74)
std::int32_t t5_draw_block_camera(Cpu &c) { return matrix_block(c, c.r[4].w[0], 0x4Au, 0u); }

// 00322C08  void make(Mark *m)   a0: the mark (0x400D98). The camera's matrix at +0x200 as it is (routine 0x2B8).
std::int32_t t5_draw_block_screen(Cpu &c) {
    std::uint8_t *const m = span(c.r[4].w[0], 8);
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x50);
    if (!m || !b) return -1;
    store<std::uint32_t>(m + 4, block);
    store<std::uint32_t>(b, 0x57u);
    for (unsigned i = 0; i < 4; ++i) {
        get128(c.vu0.vf[24 + i], PS2_RAM + kCamera + 0x200u + i * 16u);
        put128(b + 0x10u + i * 16u, c.vu0.vf[24 + i]);
    }
    set_word(kHeapAt, block + 0x50u);
    return 26;
}

// 0033F658  void make(Fog *f)   a0: the fog's object (0x400DC8): its two quadwords (at its second word) behind the
// routine's word (0xD90), the second first; the block's address goes to the object's third word.
std::int32_t t5_draw_block_fog(Cpu &c) {
    std::uint8_t *const f = span(c.r[4].w[0], 12);
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x30);
    if (!f || !b) return -1;
    const std::uint8_t *const from = span(load<std::uint32_t>(f + 4) & ~15u, 32);
    if (!from) return -1;
    store<std::uint32_t>(f + 8, block);
    store<std::uint32_t>(b, 0x1B2u);
    copy16(b + 16, from + 16);
    copy16(b + 32, from);
    set_word(kHeapAt, block + 0x30u);
    return 20;
}

// 003396C8  void word(Camera *cam, float *out)   a0, a1; reads sp (the game's function goes through its frame,
// which is not written here). The last float of the camera's quadword at +0x3C0, which stays in VF24 and f0.
std::int32_t t5_draw_camera_word(Cpu &c) {
    const std::uint8_t *const from = span((c.r[4].w[0] + 960u) & ~15u, 16);
    std::uint8_t *const out = place(c.r[5].w[0], 4);
    if (!from || !out || (c.r[29].w[0] & 15u)) return -1;
    get128(c.vu0.vf[24], from);
    c.f[0] = c.vu0.vf[24].w[3];
    store<std::uint32_t>(out, c.vu0.vf[24].w[3]);
    return 8;
}

// 00339688  void depth(Camera *cam, float *out)   a0, a1; reads sp (as above). The camera's matrix at +0x200 into
// VF24 to VF27, and the difference of two of its floats (the z of its fourth and third rows) to *out and f0.
std::int32_t t5_draw_camera_depth(Cpu &c) {
    const std::uint8_t *const from = span((c.r[4].w[0] + 512u) & ~15u, 64);
    std::uint8_t *const out = place(c.r[5].w[0], 4);
    if (!from || !out || (c.r[29].w[0] & 15u)) return -1;
    for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[24 + i], from + i * 16u);
    c.f[0] = c.vu0.vf[27].w[2];
    c.f[1] = c.vu0.vf[26].w[2];
    c.f[0] = fp::ee::sub(c.fcr31, c.f[0], c.f[1]);
    store<std::uint32_t>(out, static_cast<std::uint32_t>(c.f[0]));
    return 16;
}

namespace {

// 0x322A20: the eye's block (routine 0x2F8): the inverse of camera times world gives where the eye is in the
// model's space (its fourth row) and which way it looks (its third, made a unit); always made anew.
inline bool eye_block(Cpu &c, std::uint32_t slot) {
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x30);
    if (!b) return false;
    Vu0Regs &v = c.vu0;
    set_word(slot, block);
    store<std::uint32_t>(b, 0x5Fu);
    world_push(c);
    for (unsigned i = 0; i < 4; ++i) get128(v.vf[24 + i], PS2_RAM + kCamera + i * 16u);
    world_times(c);
    invert(c);
    vu::mul4<0>(v, 14u, 2u, 30u, 30u);
    vu::move4(v, 14u, 1u, 30u);
    vu::mulabc4<0>(v, 1u, 0u, v.vf[2].w[0]);
    vu::maddabc4<0>(v, 1u, 0u, v.vf[2].w[1]);
    vu::maddbc4<0>(v, 1u, 2u, 0u, v.vf[2].w[2]);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[2].w[3]);
    vu::mulbc4<0>(v, 14u, 1u, 1u, v.q);
    put128(b + 0x20, v.vf[1]);
    put128(b + 0x10, v.vf[31]);
    world_pop(c);
    set_word(kHeapAt, block + 0x30u);
    return true;
}
constexpr std::int32_t kEyeBlock = 47 + kInvert;

// 0x3225D8 between values: the eye's block made and its tag put at q.
inline bool eye_tag(Cpu &c, std::uint8_t *q, std::uint8_t *count) {
    if (!eye_block(c, kBlocks + 0x24u)) return false;
    put_ref(q, word(kBlocks + 0x24u), 3, 0x6C038000u, count, 3);
    return true;
}
constexpr std::int32_t kEyeTag = 41 + kEyeBlock;

}

// 003225D8  Tag *eye(Blocks *b, Tag *p, int *count)   a0: 0x400D68, a1, a2. v0: p + 16. The eye's block (above) is
// made anew and its tag put at p.
std::int32_t t5_draw_eye(Cpu &c) {
    const std::uint32_t p = c.r[5].w[0];
    std::uint8_t *const q = span(p, 16), *const count = span(c.r[6].w[0], 4);
    if (c.r[4].w[0] != kBlocks || !q || !count || !eye_tag(c, q, count)) return -1;
    c.r[2].sd[0] = static_cast<std::int32_t>(p + 0x10u);
    return kEyeTag;
}

// 00322398  Tag *camera(Blocks *b, Tag *p, int *count)   a0: 0x400D68, a1, a2. v0: p + 16. The tag of the block of
// camera times world (routine 0x250), made anew first where its mark says so.
std::int32_t t5_draw_camera_tag(Cpu &c) {
    const std::uint32_t p = c.r[5].w[0];
    std::uint8_t *const q = span(p, 16), *const count = span(c.r[6].w[0], 4);
    if (c.r[4].w[0] != kBlocks || !q || !count) return -1;
    std::int32_t n = 39;
    if (word(kBlocks + 0xCu)) {
        if (matrix_block(c, kBlocks + 0xCu, 0x4Au, 0u) < 0) return -1;
        set_word(kBlocks + 0xCu, 0u);
        n += 34;
    }
    put_ref(q, word(kBlocks + 0x10u), 5, 0x6C058000u, count, 5);
    c.r[2].sd[0] = static_cast<std::int32_t>(p + 0x10u);
    return n;
}

// ---- the lights' blocks ---------------------------------------------------------------------------------------------
// The lights (0x400D40): +0 the lights that shine from a direction (their rows at +0x10, +0x40, colours at +0x70,
// +0x94, +0xD0, +0xF4), +4 the ones that have a place (+0 how many, rows at +0x10, colours at +0x40, +0x70, the
// highlight's words at +0xA0), +8 the ambient light (three words at +0x10), +0xC which of them a model takes
// (0: three directions, 1: four, 2: with a place), +0x10 which blocks are stale, +0x14.. the blocks.

namespace {

struct Lights {
    std::uint8_t *l;                      // the lights
    const std::uint8_t *far, *near;       // the two sets, as far as the kind in force reads them
    std::uint32_t kind;
};

// (the lights at `at` and what the block makers read of them, or false)
inline bool lights_at(std::uint32_t at, Lights &s) {
    s.l = span(at, 0x28);
    if (!s.l) return false;
    s.kind = load<std::uint32_t>(s.l + 0xC);
    s.far = span(load<std::uint32_t>(s.l), 0x124);
    s.near = span(load<std::uint32_t>(s.l + 4), 0xC0);
    return s.far && s.near;
}

// 0x3230D8 and 0x323248: nine words of colours of the first set and twelve more by the kind of the lights
inline std::int32_t colours_block(std::uint32_t at, std::uint32_t slot, std::uint32_t routine, std::uint32_t first, std::uint32_t four, std::uint32_t placed) {
    Lights s;
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x60);
    if (!lights_at(at, s) || !b) return -1;
    store<std::uint32_t>(s.l + slot, block);
    store<std::uint32_t>(b, routine);
    std::int32_t n = 24 + 17;
    if (s.kind <= 2u) std::memcpy(b + 0xC, s.far + first, 36);
    if (s.kind == 1u) {
        std::memcpy(b + 0x30, s.far + four, 48);
        n = 24 + 175;
    } else if (s.kind == 0u) {
        std::memset(b + 0x30, 0, 48);
        n = 24 + 172;
    } else if (s.kind == 2u) {
        std::memcpy(b + 0x30, s.near + placed, 48);
        n = 24 + 176;
    }
    set_word(kHeapAt, block + 0x60u);
    return n;
}

// 0x322E68: the three directions (the first set's rows at +0x10) turned into the model's space by the world
// matrix's rotation, each made a unit and turned about (what the vector unit's routine wants)
inline void rows_three(Cpu &c, const std::uint8_t *rows, std::uint8_t *out) {
    Vu0Regs &v = c.vu0;
    for (unsigned i = 0; i < 3; ++i) get128(v.vf[1 + i], rows + i * 16u);
    for (unsigned i = 0; i < 3; ++i) {
        vu::mulabc4<0>(v, 14u, 1u, v.vf[28 + i].w[0]);
        vu::maddabc4<0>(v, 14u, 2u, v.vf[28 + i].w[1]);
        vu::maddbc4<0>(v, 14u, 4u + i, 3u, v.vf[28 + i].w[2]);
    }
    vu::mula4<0>(v, 14u, 4u, 4u);
    vu::madda4<0>(v, 14u, 5u, 5u);
    vu::madd4<0>(v, 14u, 1u, 6u, 6u);
    for (unsigned i = 4; i < 7; ++i) vu::minibc4(v, 1u, i, 0u, v.vf[0].w[0]);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[0]);
    for (unsigned i = 4; i < 7; ++i) vu::sub4<0>(v, 14u, i, 0u, i);
    vu::addbc4<0>(v, 8u, 2u, 0u, v.q);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[1]);
    for (unsigned i = 4; i < 7; ++i) vu::mul4<0>(v, 8u, i, i, 2u);
    vu::addbc4<0>(v, 4u, 2u, 0u, v.q);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[2]);
    for (unsigned i = 4; i < 7; ++i) vu::mul4<0>(v, 4u, i, i, 2u);
    for (unsigned i = 4; i < 7; ++i) vu::mulbc4<0>(v, 2u, i, i, v.q);
    for (unsigned i = 0; i < 3; ++i) put128(out + i * 16u, v.vf[4 + i]);
}

// 0x322F48: the same for four directions (the first set's rows at +0x40)
inline void rows_four(Cpu &c, const std::uint8_t *rows, std::uint8_t *out) {
    Vu0Regs &v = c.vu0;
    for (unsigned i = 0; i < 3; ++i) get128(v.vf[1 + i], rows + i * 16u);
    for (unsigned i = 0; i < 3; ++i) {
        vu::mulabc4<0>(v, 15u, 1u, v.vf[28 + i].w[0]);
        vu::maddabc4<0>(v, 15u, 2u, v.vf[28 + i].w[1]);
        vu::maddbc4<0>(v, 15u, 4u + i, 3u, v.vf[28 + i].w[2]);
    }
    vu::mula4<0>(v, 15u, 4u, 4u);
    vu::madda4<0>(v, 15u, 5u, 5u);
    vu::madd4<0>(v, 15u, 1u, 6u, 6u);
    vu::minibc4(v, 15u, 3u, 0u, v.vf[0].w[0]);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[0]);
    for (unsigned i = 4; i < 7; ++i) vu::sub4<0>(v, 15u, i, 3u, i);
    vu::addbc4<0>(v, 8u, 2u, 0u, v.q);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[1]);
    for (unsigned i = 4; i < 7; ++i) vu::mul4<0>(v, 8u, i, i, 2u);
    vu::addbc4<0>(v, 4u, 2u, 0u, v.q);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[2]);
    for (unsigned i = 4; i < 7; ++i) vu::mul4<0>(v, 4u, i, i, 2u);
    vu::addbc4<0>(v, 2u, 2u, 0u, v.q);
    vu::rsqrt(v, v.vf[0].w[3], v.vf[1].w[3]);
    for (unsigned i = 4; i < 7; ++i) vu::mul4<0>(v, 2u, i, i, 2u);
    for (unsigned i = 4; i < 7; ++i) vu::mulbc4<0>(v, 1u, i, i, v.q);
    for (unsigned i = 0; i < 3; ++i) put128(out + i * 16u, v.vf[4 + i]);
}

// 0x323040: the places of the second set's lights (its rows at +0x10) in the model's space: the world matrix's
// inverse at them
inline void rows_placed(Cpu &c, const std::uint8_t *rows, std::uint8_t *out) {
    Vu0Regs &v = c.vu0;
    world_push(c);
    invert(c);
    vu::minibc4(v, 15u, 7u, 0u, v.vf[0].w[0]);
    for (unsigned i = 0; i < 3; ++i) get128(v.vf[1 + i], rows + i * 16u);
    for (unsigned k = 0; k < 3; ++k) {
        vu::addabc4<0>(v, 15u, 7u, v.vf[31].w[k]);
        vu::maddabc4<0>(v, 15u, 1u, v.vf[28].w[k]);
        vu::maddabc4<0>(v, 15u, 2u, v.vf[29].w[k]);
        vu::maddbc4<0>(v, 15u, 4u + k, 3u, v.vf[30].w[k]);
    }
    for (unsigned i = 0; i < 3; ++i) put128(out + i * 16u, v.vf[4 + i]);
    world_pop(c);
}

// 0x322D80: the block of the lights' rows
inline std::int32_t rows_block(Cpu &c, std::uint32_t at) {
    Lights s;
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x60);
    if (!lights_at(at, s) || !b) return -1;
    store<std::uint32_t>(s.l + 0x1C, block);
    std::int32_t n = 17 + 17;
    if (s.kind <= 2u) rows_three(c, s.far + 0x10, b);
    if (s.kind == 1u) {
        rows_four(c, s.far + 0x40, b + 0x30);
        n = 17 + 139;
    } else if (s.kind == 0u) {
        std::memset(b + 0x30, 0, 48);
        n = 17 + 80;
    } else if (s.kind == 2u) {
        rows_placed(c, s.near + 0x10, b + 0x30);
        n = 17 + 160;
    }
    set_word(kHeapAt, block + 0x60u);
    return n;
}

// 0x3231F8: the ambient light's block
inline std::int32_t ambient_block(std::uint32_t at) {
    std::uint8_t *const l = span(at, 0x28);
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x10);
    if (!l || !b) return -1;
    const std::uint8_t *const from = span(load<std::uint32_t>(l + 8), 0x1C);
    if (!from) return -1;
    store<std::uint32_t>(l + 0x18, block);
    std::memcpy(b, from + 0x10, 12);
    store<std::uint32_t>(b + 12, 0u);
    set_word(kHeapAt, block + 0x10u);
    return 28;
}

// 0x323368: the highlight's block, if the second set has lights
inline std::int32_t shine_block(std::uint32_t at) {
    Lights s;
    std::uint32_t block;
    std::uint8_t *const b = next_block(block, 0x30);
    if (!lights_at(at, s) || !b) return -1;
    const std::uint32_t lights = load<std::uint32_t>(s.near);
    if (!lights) return 13;
    store<std::uint32_t>(s.l + 0x24, block);
    store<std::uint32_t>(b, 0x99u);
    store<std::uint32_t>(b + 4, lights);
    store<std::uint32_t>(b + 0x28, 0u);
    store<std::uint32_t>(b + 0x2C, 0u);
    std::memcpy(b + 8, s.near + 0xA0, 32);
    set_word(kHeapAt, block + 0x30u);
    return 91;
}

}

// 003230D8  void colours(Lights *l)   a0. The block of the lights' colours (routine 0x328), its address to l+0x14.
std::int32_t t5_draw_light_colours(Cpu &c) { return colours_block(c.r[4].w[0], 0x14, 0x65u, 0x70, 0x94, 0x40); }
// 00323248  void colours2(Lights *l)   a0. The block of their second colours (routine 0x430), its address to l+0x20.
std::int32_t t5_draw_light_colours2(Cpu &c) { return colours_block(c.r[4].w[0], 0x20, 0x86u, 0xD0, 0xF4, 0x70); }
// 003231F8  void ambient(Lights *l)   a0. The ambient light's quadword, its address to l+0x18.
std::int32_t t5_draw_light_ambient(Cpu &c) { return ambient_block(c.r[4].w[0]); }
// 00322D80  void rows(Lights *l)   a0. The lights' directions (or places) in the model's space, by the world matrix
// in VF28 to VF31; the block's address to l+0x1C. VF1 to VF6 (VF7 and the inverse's with lights of kind 2), ACC and
// Q are left as the game leaves them.
std::int32_t t5_draw_light_rows(Cpu &c) { return rows_block(c, c.r[4].w[0]); }
// 00323368  void shine(Lights *l)   a0. The highlight's block (routine 0x4C8), its address to l+0x24; nothing where
// the second set has no light.
std::int32_t t5_draw_light_shine(Cpu &c) { return shine_block(c.r[4].w[0]); }

namespace {

// A stale block of the lights made anew (`bit` of the lights' word) by `make`; `n` goes on by `extra` and what the
// making took. A block the host's function does not take is made by the game's (`pc`, under a frame of `frame`).
template <typename Make>
inline void fresh(Cpu &c, std::uint32_t bit, Make make, std::uint32_t pc, std::uint32_t frame, std::int32_t extra, std::int32_t &n) {
    if (!(word(kLights + 0x10u) & bit)) return;
    std::int32_t took = make();
    if (took < 0) [[unlikely]] {
        c.r[4].sd[0] = static_cast<std::int32_t>(kLights);
        took = guest(c, pc, frame);
    }
    n += extra + took;
    set_word(kLights + 0x10u, word(kLights + 0x10u) & ~bit);
}

// The three tags every maker of light tags begins with (colours, ambient, rows), behind q; 0x30 bytes.
inline void lights_three(Cpu &c, std::uint8_t *q, std::uint8_t *count, std::uint32_t frame, std::int32_t &n) {
    fresh(c, 0x10u, [&] { return colours_block(kLights, 0x14, 0x65u, 0x70, 0x94, 0x40); }, 0x003230D8u, frame, 7, n);
    fresh(c, 8u, [&] { return ambient_block(kLights); }, 0x003231F8u, frame, 7, n);
    fresh(c, 1u, [&] { return rows_block(c, kLights); }, 0x00322D80u, frame, 6, n);
    put_ref(q, word(kLights + 0x14u), 6, 0x68088000u, count, 8);
    put_ref(q + 0x10, word(kLights + 0x18u), 1, 0x68018000u, count, 1);
    put_ref(q + 0x20, word(kLights + 0x1Cu), 6, 0x6C068000u, count, 6);
}

// (the highlight's tag, with lights of kind 2)
inline void lights_shine(Cpu &c, std::uint8_t *q, std::uint8_t *count, std::uint32_t frame, std::int32_t &n) {
    fresh(c, 4u, [&] { return shine_block(kLights); }, 0x00323368u, frame, 6, n);
    put_ref(q, word(kLights + 0x24u), 3, 0x600A8000u, count, 10);
}

// (the tag of the second colours)
inline void lights_colours2(Cpu &c, std::uint8_t *q, std::uint8_t *count, std::uint32_t frame, std::int32_t &n) {
    fresh(c, 0x20u, [&] { return colours_block(kLights, 0x20, 0x86u, 0xD0, 0xF4, 0x70); }, 0x00323248u, frame, 6, n);
    put_ref(q, word(kLights + 0x20u), 6, 0x68088000u, count, 8);
}

// A place a maker of light tags is given (three floats): the ball's centre in VF21 for the tests that follow, as
// the game's functions set it (the fourth lane is the third's sign).
inline void centre(Cpu &c, const std::uint8_t *at) {
    Reg128 &b = c.vu0.vf[21];
    b.w[0] = load<std::uint32_t>(at);
    b.w[1] = load<std::uint32_t>(at + 4);
    b.w[2] = load<std::uint32_t>(at + 8);
    b.w[3] = static_cast<std::uint32_t>(static_cast<std::int32_t>(b.w[2]) >> 31);
    set_word(kBlocks + 0x5Cu, 0u);
    set_word(kClip + 4u, word(kClip + 4u) | 0xCu);
}

// (what the makers of light tags ask before they change anything: the list's place, its count, the heap)
inline bool lights_ready(std::uint32_t p, std::uint32_t count_at, std::uint32_t centre_at, std::uint8_t *&q, std::uint8_t *&count, const std::uint8_t *&at) {
    q = span(p, 0x80);
    count = span(count_at, 4);
    at = centre_at ? span(centre_at, 12) : nullptr;
    std::uint32_t block;
    return q && count && (!centre_at || at) && next_block(block, 0x200);
}

}

// 0033FC48  Tag *lights(Tag *p, int *count, const float *centre)   a0, a1, a2 (0: none); reads sp and gp. v0: the
// list behind the tags. The lights' three tags, the eye's (its block made anew every time), the second colours',
// and with lights of kind 2 the highlight's; stale blocks are made first.
std::int32_t t5_draw_lights_eye(Cpu &c) {
    const std::uint32_t p = c.r[4].w[0];
    std::uint8_t *q, *count;
    const std::uint8_t *at;
    if (!lights_ready(p, c.r[5].w[0], c.r[6].w[0], q, count, at)) return -1;
    std::int32_t n = 130;
    lights_three(c, q, count, 0x30, n);
    if (at) {
        centre(c, at);
        n += 12;
    }
    std::uint32_t tags = 5;
    if (!eye_tag(c, q + 0x30, count)) [[unlikely]] {
        args(c, kBlocks, p + 0x30u, c.r[5].w[0], 0u);
        n += guest(c, 0x003225D8u, 0x30);
    } else {
        n += kEyeTag;
    }
    lights_colours2(c, q + 0x40, count, 0x30, n);
    if (word(kLights + 0xCu) == 2u) {
        lights_shine(c, q + 0x50, count, 0x30, n);
        n += 25;
        tags = 6;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(p + tags * 0x10u);
    return n;
}

// 003400A8  Tag *lights(Tag *p, int *count, const float *centre, Shader *s)   a0, a1, a2 (0: none), a3; reads sp
// and gp. v0: the list behind the tags. The tags the shader's word at +0x64 asks for: 2 camera times world,
// 4 or 8 the lights' three, 8 the highlight's (lights of kind 2), 0x10 the second colours', 0x40 the eye's.
// (1 and 0x20, two blocks no shader of the fight asks for: not taken.)
std::int32_t t5_draw_lights_asked(Cpu &c) {
    const std::uint32_t p = c.r[4].w[0];
    const std::uint8_t *const shader = span(c.r[7].w[0], 0x68);
    std::uint8_t *q, *count;
    const std::uint8_t *at;
    if (!shader || !lights_ready(p, c.r[5].w[0], c.r[6].w[0], q, count, at)) return -1;
    const std::uint32_t asked = load<std::uint32_t>(shader + 0x64);
    if (asked & 0x21u) return -1;
    const std::uint8_t *const start = q;
    std::int32_t n = 16 + 3 + 3 + 3 + 3 + 3 + 3 + 9;
    if (asked & 2u) {
        n += 4 + 39;
        if (word(kBlocks + 0xCu)) {
            if (matrix_block(c, kBlocks + 0xCu, 0x4Au, 0u) < 0) return -1;
            set_word(kBlocks + 0xCu, 0u);
            n += 34;
        }
        put_ref(q, word(kBlocks + 0x10u), 5, 0x6C058000u, count, 5);
        q += 0x10;
    }
    if (asked & 0xCu) {
        n += 4 + 2 + 2 + 8 + 17 + 5 + 17 + 5 + 13;
        lights_three(c, q, count, 0x40, n);
        q += 0x30;
    }
    if (asked & 8u) {
        n += 4 + 1;
        if (word(kLights + 0xCu) == 2u) {
            lights_shine(c, q, count, 0x40, n);
            n += 4 + 8 + 13;
            q += 0x10;
        }
    }
    if (asked & 0x10u) {
        lights_colours2(c, q, count, 0x40, n);
        n += 4 + 8 + 13;
        q += 0x10;
    }
    if (asked & 0x40u) {
        n += 2 + 5;
        if (at) {
            centre(c, at);
            n += 11;
        }
        if (!eye_tag(c, q, count)) [[unlikely]] {
            args(c, kBlocks, p + static_cast<std::uint32_t>(q - start), c.r[5].w[0], 0u);
            n += guest(c, 0x003225D8u, 0x40);
        } else {
            n += kEyeTag;
        }
        q += 0x10;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(p + static_cast<std::uint32_t>(q - start));
    return n;
}

// ---- a part's texture scroll -----------------------------------------------------------------------------------------

namespace {

// 0x3470E0: a part's scroll block (two quadwords: +0x10 +0x14 where the texture stands, +0x18 +0x1C its speed)
// moved on by `frames` of the game's clock (how many of them a second: the clock object's own function, 0x31B4F0
// here). The count of instructions, or -1 with nothing changed (another clock, a block that is not in main memory).
inline std::int32_t scroll(Cpu &c, std::uint32_t block, std::int64_t frames) {
    const std::uint32_t gp = c.r[28].w[0];
    const std::uint8_t *const g = span(gp - 0x3A6Cu, 4), *const rate = span(gp - 27124u, 4);
    if (!g || !rate) return -1;
    const std::uint8_t *const clock = span(load<std::uint32_t>(g) + 0x50u, 4);
    if (!clock) return -1;
    const std::uint8_t *const entry = span(load<std::uint32_t>(clock) + 0x20u, 8);
    std::uint8_t *const b = place(block | 0x20000000u, 0x20);
    if (!entry || load<std::uint32_t>(entry + 4) != 0x0031B4F0u || !b) return -1;
    std::int32_t n = 67;
    FpuReg f0, f1, f2, f3, f4, f5, f6;
    const std::uint32_t low = static_cast<std::uint32_t>(frames);
    if (frames >= 0) {
        f2 = fp::cvt_s_w(low);
    } else {
        f2 = fp::cvt_s_w((low & 1u) | (low >> 1));
        f2 = fp::ee::add(c.fcr31, f2, f2);
        n += 1;
    }
    f0 = load<std::uint32_t>(rate);
    f2 = fp::ee::div(c.fcr31, f2, f0);
    f0 = load<std::uint32_t>(b + 24);
    f1 = load<std::uint32_t>(b + 28);
    f5 = load<std::uint32_t>(b + 16);
    f4 = load<std::uint32_t>(b + 20);
    f6 = 0x3F800000u;
    f0 = fp::ee::mul(c.fcr31, f0, f2);
    f1 = fp::ee::mul(c.fcr31, f1, f2);
    f2 = fp::cvt_s_w(fp::cvt_w_s(static_cast<std::uint32_t>(f0)));
    f3 = fp::cvt_s_w(fp::cvt_w_s(static_cast<std::uint32_t>(f1)));
    f0 = fp::ee::sub(c.fcr31, f0, f2);
    f1 = fp::ee::sub(c.fcr31, f1, f3);
    f0 = fp::ee::add(c.fcr31, f5, f0);
    f4 = fp::ee::add(c.fcr31, f4, f1);
    const auto below = [](const FpuReg &a, const FpuReg &b) { return fp::key(static_cast<std::uint32_t>(a)) < fp::key(static_cast<std::uint32_t>(b)); };
    store<std::uint32_t>(b + 16, static_cast<std::uint32_t>(f0));
    store<std::uint32_t>(b + 20, static_cast<std::uint32_t>(f4));
    if (below(f6, f0)) {
        f0 = fp::ee::sub(c.fcr31, f0, f6);
        store<std::uint32_t>(b + 16, static_cast<std::uint32_t>(f0));
        n += 2;
    }
    f1 = 0xBF800000u;
    if (below(f0, f1)) {
        f0 = fp::ee::add(c.fcr31, f0, f6);
        store<std::uint32_t>(b + 16, static_cast<std::uint32_t>(f0));
        n += 2;
    }
    f0 = f4;
    if (below(f6, f0)) {
        f0 = fp::ee::sub(c.fcr31, f0, f6);
        store<std::uint32_t>(b + 20, static_cast<std::uint32_t>(f0));
        n += 2;
    }
    if (below(f0, f1)) {
        f0 = fp::ee::add(c.fcr31, f0, f6);
        store<std::uint32_t>(b + 20, static_cast<std::uint32_t>(f0));
        n += 2;
    }
    return n;
}

}

// 00341C28  int scroll(Model *m, Part *part, unsigned frames)   a1, a2; reads gp. v0: 0. The update of every frame
// of a part of a model (the game's loop over the parts, 0x341B78, is reached through a pointer and stays the
// game's): a part whose extra block is a texture scroll (+0x1C is 1) has it moved on (0x3470E0).
std::int32_t t5_draw_part_scroll(Cpu &c) {
    const std::uint8_t *const part = span(c.r[5].w[0], 0x20);
    if (!part) return -1;
    std::int32_t n = 11;
    if (part[0x1C] == 1u) {
        const std::int32_t took = scroll(c, load<std::uint32_t>(part + 0x18), c.r[6].sd[0]);
        if (took < 0) return -1;
        n = 13 + took;
    }
    c.r[2].d[0] = 0;
    return n;
}

// 003470E0  void scroll(Part *part, unsigned frames)   a0, a1; reads gp. The same for a part that is known to have
// a scroll block.
std::int32_t t5_draw_scroll(Cpu &c) {
    const std::uint8_t *const part = span(c.r[4].w[0], 0x20);
    if (!part) return -1;
    return scroll(c, load<std::uint32_t>(part + 0x18), c.r[5].sd[0]);
}

// 0034AE10  Tag *extra(Part *part, Tag *p, int *count)   a0, a1, a2. v0: the list behind what was put. The tag of a
// part's extra block (the part's byte at +0x1C: 1 a texture scroll of two quadwords, 0x347070; 2 one quadword and
// two floats of the renderer's table at 0x400DF0, picked by the part's byte at +0x1D, 0x347248 and 0x3406E0;
// 3 three quadwords, 0x347310).
std::int32_t t5_draw_part_extra(Cpu &c) {
    const std::uint32_t p = c.r[5].w[0];
    const std::uint8_t *const part = span(c.r[4].w[0], 0x20);
    std::uint8_t *const q = span(p, 0x30), *const count = span(c.r[6].w[0], 4);
    if (!part || !q || !count) return -1;
    const std::uint32_t kind = part[0x1C], block = load<std::uint32_t>(part + 0x18);
    std::uint32_t end = p;
    std::int32_t n;
    if (kind == 1u) {
        put_ref(q, block, 2, 0x6C028000u, count, 2);
        end += 0x10u;
        n = 43;
    } else if (kind == 2u) {
        put_ref(q, block, 1, 0x6C018000u, count, 1);
        const std::uint32_t at = load<std::uint32_t>(count);
        put_tag(q + 0x10, 0x10000001u, 0u, at | 0x6C018000u);
        const std::uint8_t *const pair = PS2_RAM + kState + 0xF0u + part[0x1D] * 8u;
        c.f[1] = load<std::uint32_t>(pair);
        c.f[0] = load<std::uint32_t>(pair + 4);
        std::memcpy(q + 0x20, pair, 8);
        store<std::uint32_t>(count, at + 1u);
        end += 0x30u;
        n = 71;
    } else if (kind == 3u) {
        put_ref(q, block, 3, 0x68048000u, count, 4);
        end += 0x10u;
        n = 41;
    } else {
        n = kind ? 15 : 16;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(end);
    return n;
}

#if defined(PS2_EE_NATIVE_CHECK)
// ---- for the check only ------------------------------------------------------------------------------------------------
// The makers of light tags are reached only through a shader's pointer (from 0x349FC8 and its two siblings), which
// no line of a list can replace. To have them compared with the game's all the same, this is tekken5_ee.cpp's
// t5_part_emit with the calls of the game's functions for the lights and the extra block replaced by the host's
// functions above, each called the way a replaced call is (ee::native: compared with the translation in a check
// run). It is listed for 0x349FC8 only in the check's own list, with the natives that would call t5_part_emit
// directly left out. It also shows the wiring: where t5_part_emit says guest(c, lights, 0x60) and
// guest(c, 0x0034AE10u, 0x60), the functions above can stand.

namespace {

constexpr std::uint32_t kTemporaries = 0x0300FFFEu;  // at, v0, v1, a0 to a3, t0 to t7, t8, t9
constexpr std::uint32_t bit(unsigned r) { return 1u << r; }

inline std::int32_t compared(Cpu &c, ee::Native fn, std::uint32_t pc, std::uint32_t reads, std::uint32_t f_kills) {
    const ee::NativeCall call{pc, kHandlerReturn, reads | bit(29) | bit(28), bit(2), kTemporaries & ~bit(2), 0u, f_kills, 0u};
    return ee::native(c, fn, call, 1u);
}

inline void tag_at(std::uint32_t at, std::uint32_t tag, std::uint32_t address, std::uint32_t command) {
    wr32(at, tag);
    wr32(at + 4u, address);
    wr32(at + 8u, 0u);
    wr32(at + 12u, command);
}

}

std::int32_t t5_draw_part_emit(Cpu &c) {
    const std::uint32_t part = c.r[4].w[0], buffer = c.r[5].w[0], flags = c.r[8].w[0];
    std::uint32_t p = c.r[6].w[0];
    const std::uint32_t frame = c.r[29].w[0] - 0x60u, count_at = frame, patch_at = frame + 4u;
    const std::uint64_t sp = c.r[29].d[0];
    std::int32_t n = 192;
    wr32(count_at, c.r[7].w[0]);
    const std::uint32_t shader = rd32(part + 0xCu);
    wr32(p + 0x20u, rd16(shader + 2u));
    wr32(p + 0x24u, rd32(shader + 8u));
    wr32(p + 0x28u, rd32(kState + 0xE4u));
    wr32(p + 0x2Cu, rd32(kState + 0xE0u));
    wr32(p + 0x14u, 5u);
    wr32(p + 0x18u, rd8(shader + 1u));
    wr32(p + 0x1Cu, flags & 4u);
    wr32(p + 0x10u, rd16(shader + 4u));
    {
        const std::uint32_t count = rd32(count_at);
        tag_at(p, 0x10000002u, 0u, count | 0x6C028000u);
        wr32(count_at, count + 2u);
    }
    p += 0x30u;
    if (const std::uint32_t lights = rd32(shader + 0xCu)) {
        args(c, p, count_at, 0u, shader);
        c.r[8].sd[0] = static_cast<std::int32_t>(flags);
        c.r[9].d[0] = 5;
        c.r[10].sd[0] = static_cast<std::int32_t>(shader);
        c.r[29].sd[0] = static_cast<std::int32_t>(frame);
        // (every other call the game's own code, so that what it calls with JAL, the block makers above, is
        // compared in its turn)
        static unsigned turn = 0;
        if (++turn & 1u) n += ee::call_guest(c, lights);
        else if (lights == 0x0033F990u) n += t5_lights(c);
        else if (lights == 0x0033FC48u) n += compared(c, t5_draw_lights_eye, lights, bit(4) | bit(5) | bit(6), 0u);
        else if (lights == 0x003400A8u) n += compared(c, t5_draw_lights_asked, lights, bit(4) | bit(5) | bit(6) | bit(7), 0u);
        else n += ee::call_guest(c, lights);
        c.r[29].d[0] = sp;
        p = c.r[2].w[0];
    }
    {
        const std::uint32_t count = rd32(count_at);
        tag_at(p, 0x30000003u, tag_address(rd32(part + 8u)), count | 0x68048000u);
        wr32(count_at, count + 4u);
    }
    p += 0x10u;
    if (rd8(part + 0x1Cu)) {
        args(c, part, p, count_at, c.r[7].w[0]);
        c.r[29].sd[0] = static_cast<std::int32_t>(frame);
        n += 4 + compared(c, t5_draw_part_extra, 0x0034AE10u, bit(4) | bit(5) | bit(6), 3u);
        c.r[29].d[0] = sp;
        p = c.r[2].w[0];
    }
    {
        const std::uint32_t prim = rd32(kState + 0xD4u);
        wr32(kState + 0xD4u, (rd16(part + 0x16u) & 1u) ? prim | 0x40u : prim & ~0x40u);
    }
    std::uint32_t texture;
    if (rd16(part + 0x16u) & 0x8000u) {
        texture = rd32(part);
    } else {
        n += 12 + guest(c, 0x00322190u, 0x60);
        const std::uint32_t table = c.r[2].w[0], entry = rd32(table) + 0x80u;
        args(c, table + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), rd32(part), patch_at, table);
        n += guest(c, rd32(entry + 4u), 0x60);
        texture = rd32(patch_at);
    }
    if (rd16(part + 0x16u) & 4u) {
        args(c, part, p, count_at, texture);
        c.r[8].sd[0] = static_cast<std::int32_t>(patch_at);
        n += 6 + guest(c, 0x0034AE98u, 0x60);
        p = c.r[2].w[0];
    } else {
        const std::uint32_t count = rd32(count_at);
        tag_at(p, 0x30000003u, tag_address(rd32(part + 4u)), count | 0x64098000u);
        const std::uint32_t tail = p + 0x10u;
        tag_at(tail, 0x10000001u, 0u, 0u);
        const std::uint32_t entry = rd32(texture + 0x2Cu) + 0x20u;
        args(c, texture + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), p, count_at, texture);
        n += guest(c, rd32(entry + 4u), 0x60);
        std::uint32_t prim = rd32(kState + 0xD4u);
        if (c.r[2].d[0]) prim &= ~0x10u;
        wr32(tail + 8u, prim);
        if (!rd32(kBlocks + 0x5Cu)) {
            args(c, kBlocks, p, count_at, texture);
            n += 3 + guest(c, 0x00322750u, 0x60);
        }
        const std::uint32_t depth = rd32(kBlocks + 88u);
        c.f[0] = depth;
        wr32(tail + 16u, depth);
        wr32(patch_at, p + 0x28u);
        p += 0x30u;
    }
    tag_at(p, 0x10000000u, 0u, 0x14000025u);
    tag_at(p + 0x10u, 0x30000000u | rd16(part + 0x14u), tag_address(rd32(part + 0x10u)), 0u);
    tag_at(p + 0x20u, 0x60000000u, 0u, 0u);
    args(c, part, texture, rd32(patch_at), p + 0x30u);
    c.r[8].sd[0] = static_cast<std::int32_t>(buffer);
    c.r[9].sd[0] = static_cast<std::int32_t>(flags);
    c.r[29].sd[0] = static_cast<std::int32_t>(frame);
    n += t5_list_link(c);
    c.r[29].d[0] = sp;
    return n;
}
#endif

}
