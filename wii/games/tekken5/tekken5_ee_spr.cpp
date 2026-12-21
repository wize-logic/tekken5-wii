// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the sprites of the draw phase (the fight's bars, numbers and effects) written for the host.
// A sprite is a list of its own, built in a buffer of the scratchpad like a model's part (tekken5_ee.cpp): a matrix,
// the shader's words, the GS's registers, the rectangle with its colours, four corners; then it is copied to the
// frame's memory and linked in among the parts drawn back to front. The list that names these for eerecomp is
// tekken5_ee_spr.txt.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

constexpr std::uint32_t kState = 0x00400D00u, kDepth = kState + 0x68u, kHeapAt = 0x00400414u, kSlots = 0x004003C0u;
constexpr std::uint32_t kTextures = 0x0043D6C0u, kTexturesClass = 0x00461B08u, kShaders = 0x00400F40u, kLists = 0x00401180u;
// The class of the sprites' object at 0x43F140 (its word at 0x24): its functions are the ones folded in below
// (0x3267B8 the depth, 0x3267D0 the matrix, 0x3267F0 the shader, 0x3268E0 the corners).
constexpr std::uint32_t kSprite = 0x00461ED8u, kCorners = 0x003F0220u, kSines = 0x003F0340u;

inline std::uint64_t rd64(std::uint32_t a) { return rd32(a) | (static_cast<std::uint64_t>(rd32(a + 4u)) << 32); }

inline void wr64(std::uint32_t a, std::uint64_t v) {
    wr32(a, static_cast<std::uint32_t>(v));
    wr32(a + 4u, static_cast<std::uint32_t>(v >> 32));
}

inline void wr8(std::uint32_t a, std::uint8_t v) {
    if (std::uint8_t *const q = span(a, 1)) [[likely]] *q = v;
    else st8(a, v);
}

// (words from one place of the game's memory to another, as they lie)
inline void copy_words(std::uint32_t to, std::uint32_t from, std::uint32_t words) {
    std::uint8_t *const t = span(to, words * 4u);
    const std::uint8_t *const f = span(from, words * 4u);
    if (t && f) [[likely]] {
        std::memmove(t, f, words * 4u);
        return;
    }
    for (std::uint32_t k = 0; k < words; ++k) st32(to + k * 4u, ld32(from + k * 4u));
}

// A DMA tag for VIF1 as the renderer writes them (as in tekken5_ee.cpp): the tag's word, the address it names (the
// scratchpad's as the DMA wants it), and the VIF command in its last word.
inline void put_tag(std::uint32_t at, std::uint32_t tag, std::uint32_t address, std::uint32_t command) {
    if (std::uint8_t *const q = span(at, 16)) [[likely]] {
        store<std::uint32_t>(q, tag);
        store<std::uint32_t>(q + 4, address);
        store<std::uint32_t>(q + 8, 0u);
        store<std::uint32_t>(q + 12, command);
        return;
    }
    st32(at, tag);
    st32(at + 4u, address);
    st32(at + 8u, 0u);
    st32(at + 12u, command);
}
inline std::uint32_t tag_address(std::uint32_t p) { return (p & 0x70000000u) == 0x70000000u ? p | 0xF0000000u : p & 0x0FFFFFFFu; }

// 0x338860's work without its wait (as in tekken5_ee.cpp): the scratchpad buffer a list was last built in is free
// again. The instructions the game's function runs.
inline std::int32_t free_buffer() {
    const std::uint32_t buffer = rd32(kSlots + 4u);
    wr32(kSlots + 8u, 0u);
    if (!buffer) return 12;
    std::int32_t n = 16;
    for (std::uint32_t i = 0, at = 0x70000000u; i < 4; ++i, at += 0xC00u) {
        if (rd32(kSlots + 0xCu + i * 4u) && at == buffer) {
            wr32(kSlots + 0xCu + i * 4u, 0u);
            n += 5;
            break;
        }
        n += 9;
    }
    wr32(kSlots + 4u, 0u);
    return n;
}

// VF28 to VF31 against the matrix kept at 0x400D00 (as in tekken5_ee.cpp): where they differ, they are kept there
// and the renderer's blocks marked for making anew (0x322288 on 0x400D68, and bit 0 of the lights' word).
inline bool world_changed(Cpu &c) {
    std::uint8_t *const kept = PS2_RAM + kState;
    bool same = true;
    for (unsigned i = 0; i < 4 && same; ++i)
        for (unsigned k = 0; k < 4; ++k)
            if (load<std::uint32_t>(kept + i * 16u + k * 4u) != c.vu0.vf[28 + i].w[k]) same = false;
    if (same) return false;
    for (unsigned i = 0; i < 4; ++i) put128(kept + i * 16u, c.vu0.vf[28 + i]);
    std::uint8_t *const marks = PS2_RAM + kDepth;
    for (const std::uint32_t at : {0x38u, 0x04u, 0x0Cu, 0x14u, 0x28u}) store<std::uint32_t>(marks + at, 1u);
    store<std::uint32_t>(marks + 0x4Cu, load<std::uint32_t>(marks + 0x4Cu) | 3u);
    std::uint8_t *const lights = PS2_RAM + kState + 0x50u;
    store<std::uint32_t>(lights, load<std::uint32_t>(lights) | 1u);
    return true;
}

// 0x32C890: what a table keeps for a key (101 chains of ordered nodes; the table's own node, with the key written
// into it, ends every chain), or 0.
inline std::uint32_t find(std::uint32_t table, std::uint32_t key, std::int32_t &n) {
    wr32(table + 0x18u, key);
    std::uint32_t node = rd32(table + 0x40u + (key % 0x65u) * 4u);
    n += 21;
    for (std::uint32_t k = rd32(node + 8u); k != key; k = rd32(node + 8u)) {
        node = rd32(k < key ? node : node + 4u);
        n += 8;
    }
    return node == table + 0x10u ? 0u : rd32(node + 0xCu);
}

// 0x321E68 (the texture manager's, with 0x33C3B0): the texture of a number, or the manager's blank one.
inline std::uint32_t texture_of(std::uint32_t id, std::int32_t &n) {
    std::uint32_t t;
    n += 34;
    if (id >= 0xFFFFFFF0u) t = rd32(kTextures + 0xC40u) + (id & 0xFu) * 0x60u;
    else t = find(kTextures + 0xA40u, id, n);
    return t ? t : kTextures + 0x1500u;
}

// 0x33EBE0 under 0x320670 / 0x320788: a list among those drawn back to front (a key with its depth, a node with
// its texture, where the list lies and where its TEX0 is to be written, the vector unit's programs).
inline std::int32_t sorted(std::uint32_t list, std::uint32_t texture, std::uint32_t body, std::uint32_t patch, std::uint32_t depth, std::uint64_t programs) {
    const std::uint32_t count = rd32(list + 0x14000u);
    if (count >= 0x800u) return 17;
    if (rd32(list + 0x14004u)) depth = rd32(list + 0x14008u);
    const std::uint32_t node = list + count * 0x20u, key = list + 0x10000u + count * 8u;
    wr32(key, depth);
    wr32(key + 4u, node);
    wr32(node, texture);
    wr32(node + 4u, rd32(texture + 0x30u));
    wr32(node + 8u, patch);
    wr32(node + 0xCu, body);
    wr64(node + 0x10u, programs);
    wr8(node + 0x18u, 1u);
    wr8(node + 0x19u, 0u);
    wr32(list + 0x14000u, count + 1u);
    return 80;
}

// 0x3262B8: the GS's CLAMP for a rectangle (x, y, width, height as floats) of a texture, by the vector unit: the
// rectangle cut to the texture. (The register the result came through keeps its halves in its upper half.)
inline std::uint64_t clamp_of(Cpu &c, std::uint32_t texture, std::uint32_t rect) {
    const std::uint64_t tex0 = rd64(texture + 0x38u);
    const std::uint32_t wide = fp::from_fixed(static_cast<std::int32_t>(1u << ((tex0 >> 26) & 15u)), 0);
    const std::uint32_t high = fp::from_fixed(static_cast<std::int32_t>(1u << ((tex0 >> 30) & 15u)), 0);
    const std::uint32_t at = rect & ~15u;
    std::uint32_t x = rd32(at), y = rd32(at + 4u), z = rd32(at + 8u), w = rd32(at + 12u);
    const Reg128 &zero = c.vu0.vf[0];
    z = fp::add(z, x);
    w = fp::add(w, y);
    z = fp::vu_min(z, wide);
    w = fp::vu_min(w, high);
    x = fp::vu_max(x, zero.w[0]);
    y = fp::vu_max(y, zero.w[1]);
    z = fp::sub(z, zero.w[3]);
    w = fp::sub(w, zero.w[3]);
    const std::uint64_t xi = fp::to_fixed(x, 0) & 0xFFFFu, yi = fp::to_fixed(y, 0) & 0xFFFFu, zi = fp::to_fixed(z, 0) & 0xFFFFu, wi = fp::to_fixed(w, 0) & 0xFFFFu;
    c.r[2].d[1] = xi | (yi << 16) | (zi << 32) | (wi << 48);
    return ((xi & 0x3FFu) << 4) | ((zi & 0x3FFu) << 14) | ((yi & 0x3FFu) << 24) | ((wi & 0x3FFu) << 34);
}

// 0x343040: the block of GS registers a sprite's list refers to, made in the frame's memory of the sprite's flags
// (the routine's word and a flag, TEST and a word of the flags, ALPHA, CLAMP with the filter's bits, FBA-like bits
// and a mask of the colour's bytes).
inline void registers(std::uint32_t obj, std::uint32_t flags, std::uint64_t mode, std::int32_t &n) {
    const std::uint32_t block = rd32(kHeapAt);
    wr32(obj + 0x10u, block);
    wr32(block + 4u, (flags >> 9) & 1u);
    wr32(block, 0x15Cu);
    std::uint32_t test = 0, how = 1, ref = 0;
    if (flags & 0x80u) test = 1, how = 7;
    if (flags & 0x100u) test = 1, how = 5, ref = 0x80u;
    wr32(block + 8u, test | ((flags & 0x400u) ? 0x20000u : 0x40000u) | (ref << 4) | 0x10000u | (how << 1));
    wr32(block + 0xCu, ((flags >> 17) & 0x78u) | 7u);
    static constexpr std::uint8_t kAlpha[9] = {0x44, 0x48, 0x42, 0x89, 0x81, 0x54, 0x58, 0x52, 0x98};
    const std::uint32_t blend = (flags & 0xFu) - 1u;
    wr64(block + 0x18u, mode);
    wr64(block + 0x10u, blend < 9u ? kAlpha[blend] : 0x44u);
    wr64(block + 0x20u, (flags & 0x40u) ? 0x60u : 0u);
    wr32(block + 0x28u, 0u);
    std::uint32_t mask = (flags & 0x10000u) ? 0xFFu : 0u;
    if (flags & 0x20000u) mask |= 0xFF00u;
    if (flags & 0x40000u) mask |= 0xFF0000u;
    if (flags & 0x80000u) mask |= 0xFF000000u;
    wr32(block + 0x2Cu, mask);
    wr32(kHeapAt, block + 0x30u);
    n += 113;
}

// 0x326180: the first half of a sprite's list at p, of the sprite's descriptor: the matrix, the shader's words, the
// GS's registers (made anew when the flags or the rectangle are not the last ones) with the list's own three, the
// call of the vector unit's program. `below`: how far under the stack pointer the game's function has its own.
// Where the list goes on.
std::uint32_t head(Cpu &c, std::uint32_t obj, std::uint32_t p, std::uint32_t desc, std::uint32_t below, std::int32_t &n) {
    std::uint32_t count = 0;
    n += 152;
    if (world_changed(c)) n += 21;
    // the matrix (0x3267D0, 0x322690): made by the game's function when the renderer's state says it is stale
    if (rd32(kState + 0xA8u)) {
        c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0xA8u);
        n += 3 + guest(c, 0x003234E0u, below + 0x20u);
        wr32(kState + 0xA8u, 0u);
    }
    put_tag(p, 0x30000005u, tag_address(rd32(kState + 0xACu)), count | 0x6C058000u);
    count += 5u;
    p += 0x10u;
    n += 47;
    // the shader's words (0x3267F0): its routine, 5, a byte, 0; two of its words and two of the renderer's
    const std::uint32_t shader = find(kShaders, 0x81000002u, n);
    wr32(obj + 0xCu, shader);
    wr32(p + 0x20u, rd16(shader + 2u));
    wr32(p + 0x24u, rd32(shader + 8u));
    wr32(p + 0x28u, rd32(kState + 0xE4u));
    wr32(p + 0x2Cu, rd32(kState + 0xE0u));
    wr32(p + 0x14u, 5u);
    wr32(p + 0x18u, rd8(shader + 1u));
    wr32(p + 0x1Cu, 0u);
    wr32(p + 0x10u, rd16(shader + 4u));
    put_tag(p, 0x10000002u, 0u, count | 0x6C028000u);
    count += 2u;
    p += 0x30u;
    n += 44;
    if (const std::uint32_t lights = rd32(shader + 0xCu)) {
        // (a shader with lights: its own function, with the count where the game's function keeps it)
        const std::uint32_t count_at = c.r[29].w[0] - below;
        wr32(count_at, count);
        args(c, p, count_at, 0u, shader);
        n += 3 + guest(c, lights, below + 0x20u);
        p = c.r[2].w[0];
        count = rd32(count_at);
    }
    // the registers (0x342EA0): CLAMP of the rectangle, and the block kept for the last flags and CLAMP
    const std::uint32_t texture = rd32(obj + 4u), flags = rd32(desc + 0x40u);
    const std::uint64_t clamp = clamp_of(c, texture, desc + 0x10u);
    std::uint64_t mode;
    if (clamp) mode = ((flags & 0x1000u) ? 0u : 2u) | ((flags & 0x2000u) ? 0u : 8u) | clamp;
    else mode = (((flags >> 12) ^ 1u) & 1u) | ((flags & 0x2000u) ? 0u : 4u);
    if (flags != rd32(obj + 0x20u) || mode != rd64(obj + 0x18u) || !rd32(obj + 0x10u)) {
        registers(obj, flags, mode, n);
        wr32(obj + 0x20u, flags);
        wr64(obj + 0x18u, mode);
    }
    put_tag(p, 0x30000003u, tag_address(rd32(obj + 0x10u)), count | 0x64098000u);
    p += 0x10u;
    put_tag(p, 0x10000001u, 0u, 0u);
    // PRIM's bits: by the texture's own function, the blend and the renderer's
    std::uint32_t prim = 0x1Cu;
    {
        const std::uint32_t entry = rd32(texture + 0x2Cu) + 0x20u, method = rd32(entry + 4u);
        if (method != 0x0031E5D8u) {
            // (0x31E5D8, every texture's in the fight, says 0)
            args(c, texture + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), texture, c.r[6].w[0], c.r[7].w[0]);
            n += guest(c, method, below + 0x30u);
            if (c.r[2].d[0]) prim = 0xCu;
        }
    }
    if (flags & 0xFu) prim |= 0x40u;
    if (flags & 0x8000u) prim |= rd32(kState + 0xD4u) & 0x20u;
    wr32(p + 8u, prim);
    wr32(p + 0x10u, 0u);
    wr32(obj + 8u, p + 0x18u);
    p += 0x20u;
    put_tag(p, 0x10000000u, 0u, 0x14000025u);
    n += 97;
    return p + 0x10u;
}

// 0x326048: the second half: two quadwords (the descriptor's first and its colour or ones), six pairs (the
// rectangle, a sign and a sine of the angle, eight bytes, the texture's size as shifts, two flags), the four
// corners of the descriptor's kind, and the return. Where the list ends.
std::uint32_t tail(std::uint32_t obj, std::uint32_t p, std::uint32_t desc, std::int32_t &n) {
    const std::uint32_t flags = rd32(desc + 0x40u), from = desc & ~15u;
    put_tag(p, 0x10000002u, 0u, 0x6C028000u);
    copy_words(p + 0x10u, from, 4);
    if (flags & 0x20u) copy_words(p + 0x20u, from + 0x30u, 4);
    else
        for (std::uint32_t k = 0; k < 4; ++k) wr32(p + 0x20u + k * 4u, 0x3F800000u);
    p += 0x30u;
    put_tag(p, 0x10000003u, 0u, 0x64068002u);
    p += 0x10u;
    const std::uint32_t angle = rd32(desc + 0x28u);
    const std::uint32_t index = (angle & 0x4000u) ? 0x4000u - (angle & 0x3FFFu) : angle & 0x3FFFu;
    wr32(p + 0x14u, rd32(kSines + index * 4u) | ((angle & 0x8000u) << 16));
    wr32(p + 0x10u, ((angle + 0x4000u) & 0x8000u) ? 0xBF800000u : 0x3F800000u);
    copy_words(p, from + 0x10u, 4);
    copy_words(p + 0x18u, desc + 0x20u, 2);
    const std::uint64_t tex0 = rd64(rd32(obj + 4u) + 0x38u);
    wr32(p + 0x20u, 0x8000u >> ((tex0 >> 26) & 15u));
    wr32(p + 0x24u, 0x8000u >> ((tex0 >> 30) & 15u));
    wr32(p + 0x28u, (flags >> 5) & 1u);
    wr32(p + 0x2Cu, ((flags >> 6) ^ 1u) & 1u);
    p += 0x30u;
    put_tag(p, 0x30000002u, tag_address(kCorners + (rd32(desc + 0x2Cu) << 5)), 0x64048008u);
    put_tag(p + 0x10u, 0x60000000u, 0u, 0x14000000u);
    n += (angle & 0x4000u) ? 201 : 199;
    return p + 0x20u;
}

// 0x342CC0: the list (still in its buffer; it will lie where the frame's memory goes on) is linked in: among the
// lists drawn last (flag 0x800), among those drawn back to front by the depth of the sprite's place (a blend), or
// by its texture (the game's function).
void link(Cpu &c, std::uint32_t obj, std::uint32_t buffer, std::uint32_t flags, std::uint32_t below, std::int32_t &n) {
    const std::uint32_t pair = rd32(obj + 0xCu) + (rd32(c.r[28].w[0] - 0x3330u) << 3) + 0x10u;
    const std::uint64_t programs = rd64(pair);
    const std::uint32_t texture = rd32(obj + 4u);
    if (flags & 0x800u) {
        const std::uint32_t heap = rd32(kHeapAt);
        n += 30 + sorted(kLists + 0x40u, texture, heap, rd32(obj + 8u) - buffer + heap, 0u, programs);
    } else if (flags & 0xFu) {
        const std::uint32_t heap = rd32(kHeapAt);
        // (0x3267B8: the depth is minus the z of VF21, which keeps it)
        const std::uint32_t depth = fp::sub(c.vu0.vf[0].w[2], c.vu0.vf[21].w[2]);
        c.vu0.vf[21].w[2] = depth;
        n += 46 + sorted(rd32(kLists), texture, heap, rd32(obj + 8u) - buffer + heap, depth, programs);
    } else {
        args(c, kLists, texture, rd32(obj + 8u), 0u);
        c.r[7].d[0] = programs;
        c.r[8].d[0] = 0;
        n += 29 + guest(c, 0x00320618u, below);
    }
}

}

// The functions below keep to the game's calling convention (arguments in a0.., the result in v0 as the game leaves
// it, sp as at the game's `jal`, gp the game's); what else they change is their line's in tekken5_ee_spr.txt. A
// negative number: not taken, nothing changed (the game's function has to run). They know one class of sprite
// object, the one at 0x43F140 (table 0x461ED8, the hot caller 0x325B78); 0x43F180's (0x325BA0, table 0x461E80) is
// left to the game's code.

// 00325DE0  void sprite(Sprites *s, const Sprite *d): a sprite's list, built in a free buffer of the scratchpad, linked
// in and copied to the frame's memory (the copy is the game's DMA from the scratchpad, done here without the DMA, as
// tekken5_ee.cpp's to_frame does it)
//   a0 the sprites' object (0x43F140), a1 the sprite's descriptor (+0 place xyz, +0x10 rectangle, +0x20 two words,
//   +0x28 angle, +0x2C corner kind, +0x30 colour, +0x40 flags, +0x44 texture number); sp, gp. No result. Not taken:
//   another class of object or of the texture table, or no free buffer of the scratchpad.
std::int32_t t5_spr_build(Cpu &c) {
    const std::uint32_t obj = c.r[4].w[0], desc = c.r[5].w[0];
    if (rd32(obj + 0x24u) != kSprite || rd32(kTextures + 4u) != kTexturesClass) return -1;
    std::uint32_t slot = 0;
    while (slot < 4 && rd32(kSlots + 0xCu + slot * 4u)) ++slot;
    if (slot == 4) return -1;
    const std::uint32_t buffer = 0x70000000u + slot * 0xC00u;
    std::int32_t n = 105 + 9 * static_cast<std::int32_t>(slot);
    wr32(kSlots + 0xCu + slot * 4u, 1u);
    wr32(kSlots, rd32(kSlots) + 1u);
    wr32(obj + 4u, texture_of(rd32(desc + 0x44u), n));
    const std::uint32_t end = tail(obj, head(c, obj, buffer, desc, 0x80u, n), desc, n);
    const std::uint32_t flags = rd32(desc + 0x40u);
    if (flags & 0xFu) {
        // the sprite's place into VF21, the depth to be made of it; the planes' word marked
        Reg128 &place = c.vu0.vf[21];
        place.w[0] = rd32(desc), place.w[1] = rd32(desc + 4u), place.w[2] = rd32(desc + 8u);
        place.w[3] = (place.w[2] & 0x80000000u) ? 0xFFFFFFFFu : 0u;
        wr32(kDepth + 0x5Cu, 0u);
        wr32(kState + 0xB4u, rd32(kState + 0xB4u) | 0xCu);
        n += 16;
    }
    link(c, obj, buffer, flags, 0x60u, n);
    if (const std::uint32_t bytes = end - buffer) {
        const std::uint32_t heap = rd32(kHeapAt);
        wr32(kHeapAt, heap + bytes);
        n += 34 + free_buffer();
        const std::uint8_t *const from = span(buffer, bytes);
        std::uint8_t *const to = span(heap & (kRamSize - 1u), bytes);
        if (from && to) [[likely]] {
            std::memcpy(to, from, bytes);
        } else {
            for (std::uint32_t k = 0; k < bytes; k += 4) st32((heap & 0x0FFFFFFFu) + k, ld32(buffer + k));
        }
        wr32(kSlots + 8u, buffer);
    }
    if (rd32(kSlots + 8u) == buffer) {
        wr32(kSlots + 4u, buffer);
        wr32(kSlots + 8u, 0u);
    } else {
        // (nothing to copy: the buffer is free at once)
        wr32(kSlots + 0xCu + slot * 4u, 0u);
        n += 10 * static_cast<std::int32_t>(slot);
    }
    const std::uint32_t users = rd32(kSlots) - 1u;
    wr32(kSlots, users);
    if (static_cast<std::int32_t>(users) <= 0) n += 2 + free_buffer();
    return n;
}

// 00326180  Tag *head(Sprites *s, Tag *p, const Sprite *d): a0 object, a1 where the list goes on, a2 descriptor; sp,
// gp; v0 where the list goes on after it (its upper half as the game leaves it: 0x3262B8's CLAMP lanes).
std::int32_t t5_spr_head(Cpu &c) {
    const std::uint32_t obj = c.r[4].w[0];
    if (rd32(obj + 0x24u) != kSprite) return -1;
    std::int32_t n = 0;
    const std::uint32_t p = head(c, obj, c.r[5].w[0], c.r[6].w[0], 0x40u, n);
    c.r[2].sd[0] = static_cast<std::int32_t>(p);
    return n;
}

// 00326048  Tag *tail(Sprites *s, Tag *p, const Sprite *d): a0 object, a1 p, a2 descriptor; v0 the end of the list
// (upper half: the descriptor's quadword at +0x10's upper half, as the game leaves it).
std::int32_t t5_spr_tail(Cpu &c) {
    const std::uint32_t obj = c.r[4].w[0], desc = c.r[6].w[0];
    if (rd32(obj + 0x24u) != kSprite) return -1;
    std::int32_t n = 0;
    const std::uint32_t p = tail(obj, c.r[5].w[0], desc, n);
    // (the register the rectangle's quadword went through)
    c.r[2].d[1] = rd64((desc & ~15u) + 0x18u);
    c.r[2].sd[0] = static_cast<std::int32_t>(p);
    return n;
}

// 00342CC0  void link(Sprites *s, Tag *buffer, int flags): a0 object (its +4 texture, +8 where TEX0 goes in the list,
// +0xC shader), a1 the scratchpad buffer the list is in, a2 the descriptor's flags; sp, gp. No result. Flag 0x800:
// 0x320788's work, flags & 0xF: 0x320670's with the depth -VF21.z (VF21.z is left so, f0/f12 are not reproduced),
// else 0x320618 is called (guest; tekken5_ee_tex.cpp's t5_tex_link does it as host code).
std::int32_t t5_spr_link(Cpu &c) {
    const std::uint32_t obj = c.r[4].w[0], flags = c.r[6].w[0];
    if (!(flags & 0x800u) && (flags & 0xFu) && rd32(obj + 0x24u) != kSprite) return -1;
    std::int32_t n = 0;
    link(c, obj, c.r[5].w[0], flags, 0x20u, n);
    return n;
}

}
