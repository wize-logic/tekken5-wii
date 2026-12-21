// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): where the renderer's lists go once they are built (beside tekken5_ee.cpp; the lines of the
// list are in tekken5_ee_tex.txt). A part drawn as it comes is appended to the list of its texture; a part drawn
// back to front gets a record among the sorted ones, and those are written out when the pass ends. A texture is
// given its place in the GS's memory for the frame the first time a list names it.
//
// What the functions here work on:
//   the frame's memory, 0x400400: +0x14 the next free byte (lists grow upwards), +0x18 the top (what the textures'
//       uploads are written to grows downwards), +0x2C the last tag of the frame's chain and +0x30 where the chain
//       goes on after it, +0x3C and +0x40 the same for the chain of the uploads
//   the scratchpad's four buffers, 0x4003C0: +0 users, +4 the buffer the next wait gives back, +8 the buffer a DMA is
//       copying, +0xC four words "in use" (buffer n is 0x70000000 + n * 0xC00)
//   a texture: +0xC its entry for the pool (see t5_pool_take: +0x12 size, +0x14 place, +0x18 the pool's frame), +0x28
//       the entry's table of functions, +0x2C the texture's, +0x30 its palette (an object with an entry at +0xC too),
//       +0x38 its TEX0 without the places, +0x40 its list ("bucket"): +0 the places for TEX0 (texture | palette << 37),
//       +0xC the frame it was last used in, +0x10 the `next` tag of its last part, +0x14 where its list ends,
//       +0x18 the vector unit's program its last part loaded, +0x1C where programs are loaded to
//   the pool of the GS's memory for textures, 0x43D280: 0x80 entries of 8 bytes (the address of the data, the place,
//       two bytes), +0x400 how many, +0x402 and +0x404 the two ends of what is free, +0x408 how much is,
//       +0x40A to +0x40E what +0x400 to +0x404 were before the last texture, +0x416 the pool's frame
//   the sorted parts (three lists in the manager at 0x401180, the current one's address in its first word): 0x800
//       records of 32 bytes (texture, palette, where TEX0 is written, the part's list, the program's address and
//       size, a byte "TEX0 is written whole", a byte "and two words more"), +0x10000 their keys (a depth and the
//       record's address), +0x14000 how many, +0x14004 and +0x14008 a depth for every part instead of its own
//
// A table of functions has 8 bytes an entry: what is added to the object, and the function. The classes the fight's
// textures have answer with constants (see known()); another class's functions are called.
//
// The DMA out of the scratchpad (channel 8) is started as the game starts it, through the registers: the runtime's
// DMAC copies at the write of the start bit. The wait for it (0x338860) is tekken5_ee.cpp's t5_buffer_free.

#include "tekken5_ee.hpp"

#include "gs/gs.hpp"
#include "ps2/os.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

constexpr std::uint32_t kSlots = 0x004003C0u, kHeap = 0x00400400u, kPool = 0x0043D280u, kFrameNumber = 0x00440440u;
constexpr std::uint32_t kChain = kHeap + 0x2Cu, kUploads = kHeap + 0x3Cu;

// (words at the renderer's own addresses, which are main memory's)
[[gnu::always_inline]] inline std::uint32_t at32(std::uint32_t a) { return load<std::uint32_t>(PS2_RAM + a); }
[[gnu::always_inline]] inline void set32(std::uint32_t a, std::uint32_t v) { store<std::uint32_t>(PS2_RAM + a, v); }

// The game's memory at a: main memory, also where the game names it through a mirror (the frame's lists are written
// at 0x2... and 0x3...), or the scratchpad; nothing for anything else.
[[gnu::always_inline]] inline std::uint8_t *place_of(std::uint32_t a, std::uint32_t bytes) {
    if (std::uint8_t *const p = span(a, bytes)) [[likely]] return p;
    const std::uint32_t top = a >> 28;
    std::uint32_t p;
    if (top == 2u || top == 3u) p = a & 0x0FFFFFFFu;
    else if (top >= 8u && top < 0xCu) p = a & 0x1FFFFFFFu;
    else return nullptr;
    return p <= kRamSize - bytes ? PS2_RAM + p : nullptr;
}
[[gnu::always_inline]] inline void put64(std::uint32_t a, std::uint64_t v) {
    if (std::uint8_t *const p = place_of(a, 8)) [[likely]] store<std::uint64_t>(p, v);
    else st64(a, v);
}
[[gnu::always_inline]] inline std::uint64_t get64(std::uint32_t a) {
    if (const std::uint8_t *const p = place_of(a, 8)) [[likely]] return load<std::uint64_t>(p);
    return ld64(a);
}
// (a quadword: the address's low four bits do not count)
[[gnu::always_inline]] inline void put_quad(std::uint32_t a, std::uint64_t low, std::uint64_t high) {
    a &= ~15u;
    if (std::uint8_t *const p = place_of(a, 16)) [[likely]] {
        store<std::uint64_t>(p, low);
        store<std::uint64_t>(p + 8, high);
        return;
    }
    Reg128 r;
    r.d[0] = low;
    r.d[1] = high;
    st128(a, r);
}
[[gnu::always_inline]] inline void wr8(std::uint32_t a, std::uint8_t v) {
    if (std::uint8_t *const p = place_of(a, 1)) [[likely]] *p = v;
    else st8(a, v);
}

// One of the game's functions called from here, with the stack pointer it would be called with.
inline std::int32_t guest_at(Cpu &c, std::uint32_t pc, std::uint32_t sp) {
    const std::uint64_t kept = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(sp);
    const std::int32_t n = ee::call_guest(c, pc);
    c.r[29].d[0] = kept;
    return n;
}
[[gnu::always_inline]] inline void set(Reg128 &r, std::uint32_t v) { r.sd[0] = static_cast<std::int32_t>(v); }

// A DMA tag's first half: its word and the address it names (the scratchpad's as the DMA wants it).
[[gnu::always_inline]] inline std::uint32_t tag_address(std::uint32_t p) { return (p & 0x70000000u) == 0x70000000u ? p | 0xF0000000u : p & 0x0FFFFFFFu; }
[[gnu::always_inline]] inline std::uint64_t tag(std::uint32_t word, std::uint32_t p) { return word | (static_cast<std::uint64_t>(tag_address(p)) << 32); }
constexpr std::uint32_t kNext = 0x20000000u, kCall = 0x50000000u;

// A chain of the frame (kChain, kUploads) goes on with a piece: the chain's last tag names the piece, and the piece's
// own last tag (at `last`) names where the chain went on before.
inline void chain_on(std::uint32_t chain, std::uint32_t piece, std::uint32_t last) {
    put64(at32(chain) | 0x30000000u, tag(kNext, piece));
    put_quad(last, tag(kNext, at32(chain + 4u)), 0u);
    set32(chain, last);
}

// 0x338860 as tekken5_ee.cpp has it (t5_buffer_free): the buffer a list was last built in is free again.
inline void free_buffer() {
    const std::uint32_t buffer = at32(kSlots + 4u);
    set32(kSlots + 8u, 0u);
    if (!buffer) return;
    for (std::uint32_t i = 0, at = 0x70000000u; i < 4; ++i, at += 0xC00u)
        if (at32(kSlots + 0xCu + i * 4u) && at == buffer) {
            set32(kSlots + 0xCu + i * 4u, 0u);
            break;
        }
    set32(kSlots + 4u, 0u);
}
constexpr std::int32_t kFreeCount = 24;

// A free buffer of the scratchpad taken: its address, or 0 when the four are in use (the game goes on with 0 then,
// and so does this). `found`, `none`: the instructions of the game's search behind the loop, which differ by function.
inline std::uint32_t take_buffer(std::int32_t &n, std::int32_t found, std::int32_t none) {
    for (std::uint32_t i = 0; i < 4; ++i)
        if (!at32(kSlots + 0xCu + i * 4u)) {
            set32(kSlots + 0xCu + i * 4u, 1u);
            n += 4 + 9 * static_cast<std::int32_t>(i) + found;
            return 0x70000000u + i * 0xC00u;
        }
    n += 36 + none;
    return 0u;
}

// A function is done with its buffer: the one the DMA copied last is given back by the next wait, another at once.
inline void buffer_done(std::uint32_t buffer, std::int32_t &n) {
    if (buffer == at32(kSlots + 8u)) {
        set32(kSlots + 4u, buffer);
        set32(kSlots + 8u, 0u);
        n += 3;
        return;
    }
    n += 5;
    for (std::uint32_t i = 0, at = 0x70000000u; i < 4; ++i, at += 0xC00u) {
        if (at32(kSlots + 0xCu + i * 4u) && at == buffer) {
            set32(kSlots + 0xCu + i * 4u, 0u);
            n += 5;
            break;
        }
        n += at32(kSlots + 0xCu + i * 4u) ? 10 : 9;
    }
}

// One user of the buffers fewer; with the last the wait is made.
inline void user_done(std::int32_t &n) {
    const std::int32_t users = static_cast<std::int32_t>(at32(kSlots)) - 1;
    set32(kSlots, static_cast<std::uint32_t>(users));
    n += 6;
    if (users <= 0) {
        free_buffer();
        n += 2 + kFreeCount;
    }
}

// The game's DMA out of the scratchpad, as the game starts it: how many quadwords, where to, where from in the
// scratchpad, the channel's bit of D_STAT, and the start bit (the reads the game makes after each write give nothing).
inline void from_scratchpad(std::uint32_t buffer, std::uint32_t to, std::uint32_t bytes) {
    st32(0x1000D020u, bytes >> 4);
    st32(0x1000D010u, to & 0x0FFFFFFFu);
    st32(0x1000D080u, buffer & 0x3FFFu);
    st32(0x1000E010u, 0x100u);
    st32(0x1000D000u, 0x100u);
}

// What the functions of the textures' classes return that return a constant: 0x31E5D8 (the texture is no picture drawn
// to), 0x33D010 (its entry has no place of its own), 0x31E1F0 and 0x31E1F8 (two words for the registers behind TEX0)
// return 0, 0x31E110 (how many pictures a texture has) returns 1.
[[gnu::always_inline]] inline bool known(std::uint32_t function, std::uint64_t &value) {
    switch (function) {
    case 0x0031E5D8u: case 0x0033D010u: case 0x0031E1F0u: case 0x0031E1F8u: value = 0; return true;
    case 0x0031E110u: value = 1; return true;
    default: return false;
    }
}

// The function at `entry` of the table an object has at `table`, called with the object alone: what it returns.
inline std::uint64_t method(Cpu &c, std::uint32_t object, std::uint32_t table, std::uint32_t entry, std::uint32_t sp, std::int32_t &n) {
    const std::uint32_t e = rd32(object + table) + entry, function = rd32(e + 4u);
    std::uint64_t value;
    if (known(function, value)) [[likely]] {
        n += 2;
        return value;
    }
    set(c.r[4], object + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(e)))));
    n += guest_at(c, function, sp);
    return c.r[2].d[0];
}

// 0x31ED98 (tekken5_ee.cpp's t5_pool_take) between the pool and an entry as they lie in the host's memory.
inline std::uint32_t pool_take(std::uint8_t *p, std::uint8_t *e, bool up, std::int32_t &n) {
    const std::uint32_t frame = load<std::uint16_t>(p + 0x416);
    if (frame == load<std::uint32_t>(e + 0x18)) {
        n += 8;
        return load<std::uint16_t>(e + 0x14);
    }
    const std::uint32_t used = load<std::uint16_t>(p + 0x400);
    if (used == 0x80u) {
        n += 13;
        return 0u;
    }
    const std::uint32_t size = load<std::uint16_t>(e + 0x12);
    if (static_cast<std::int16_t>(load<std::uint16_t>(p + 0x408)) < static_cast<std::int32_t>(size)) {
        n += 19;
        return 0u;
    }
    std::uint32_t at;
    if (up) {
        at = load<std::uint16_t>(p + 0x402);
        store<std::uint16_t>(p + 0x402, static_cast<std::uint16_t>(at + size));
    } else {
        at = (load<std::uint16_t>(p + 0x404) - size) & 0xFFFFu;
        store<std::uint16_t>(p + 0x404, static_cast<std::uint16_t>(at));
    }
    std::uint8_t *const row = p + used * 8u;
    const std::uint8_t b17 = e[0x17], b16 = e[0x16];
    const std::uint32_t word = load<std::uint32_t>(e + 8);
    store<std::uint16_t>(e + 0x14, static_cast<std::uint16_t>(at));
    store<std::uint32_t>(e + 0x18, frame);
    row[7] = b17;
    store<std::uint32_t>(row, word);
    store<std::uint16_t>(row + 4, static_cast<std::uint16_t>(at));
    row[6] = b16;
    store<std::uint16_t>(p + 0x408, static_cast<std::uint16_t>(load<std::uint16_t>(p + 0x408) - size));
    store<std::uint16_t>(p + 0x400, static_cast<std::uint16_t>(load<std::uint16_t>(p + 0x400) + 1u));
    n += up ? 42 : 41;
    return at;
}

// 0x31EC40: a texture's place in the pool for this frame (0: the pool has no room), taken from the low end, which is
// then brought to a multiple of 32. What the pool was before is noted first (0x31F010 puts it back). `sp`: the stack
// pointer the game's function is called with.
std::uint32_t take(Cpu &c, std::uint32_t pool, std::uint32_t texture, std::uint32_t sp, std::int32_t &n) {
    std::uint8_t *const p = span(pool, 0x41C), *const t = span(texture, 0x40);
    std::uint64_t pictures = 0;
    if (!p || !t || !known(rd32(load<std::uint32_t>(t + 0x2C) + 0x7Cu), pictures) || pictures != 1u) [[unlikely]] {
        // (a texture of several pictures, or one that is not in main memory: the game's function)
        set(c.r[4], pool);
        set(c.r[5], texture);
        n += guest_at(c, 0x0031EC40u, sp);
        return c.r[2].w[0];
    }
    const std::uint32_t used = load<std::uint16_t>(p + 0x400);
    if (used == 0x80u) {
        n += 21;
        return 0u;
    }
    store<std::uint16_t>(p + 0x40A, static_cast<std::uint16_t>(used));
    store<std::uint16_t>(p + 0x40C, load<std::uint16_t>(p + 0x402));
    store<std::uint16_t>(p + 0x40E, load<std::uint16_t>(p + 0x404));
    const std::uint32_t at = pool_take(p, t + 0xC, true, n);
    if (!at) {
        n += 32;
        return 0u;
    }
    n += 48;
    const std::uint32_t low = load<std::uint16_t>(p + 0x402);
    if (low & 0x1Fu) {
        std::int32_t step = 0x20 - static_cast<std::int32_t>(low & 0x1Fu);
        const std::int32_t room = static_cast<std::int16_t>(load<std::uint16_t>(p + 0x408));
        if (room < step) step = room;
        store<std::uint16_t>(p + 0x408, static_cast<std::uint16_t>(load<std::uint16_t>(p + 0x408) - static_cast<std::uint32_t>(step)));
        store<std::uint16_t>(p + 0x402, static_cast<std::uint16_t>(low + static_cast<std::uint32_t>(step)));
        n += 9;
    }
    return at;
}

// 0x31ED68: a palette's place in the pool for this frame, taken from the high end (0: no room).
std::uint32_t take_palette(Cpu &c, std::uint32_t pool, std::uint32_t palette, std::uint32_t sp, std::int32_t &n) {
    std::uint8_t *const p = span(pool, 0x41C), *const e = span(palette + 0xCu, 0x1C);
    if (!p || !e) [[unlikely]] {
        set(c.r[4], pool);
        set(c.r[5], palette);
        n += guest_at(c, 0x0031ED68u, sp);
        return c.r[2].w[0];
    }
    if (load<std::uint16_t>(p + 0x400) == 0x80u) {
        n += 10;
        return 0u;
    }
    n += 12;
    return pool_take(p, e, false, n);
}

// 0x31F010: the pool as it was before the last texture took its place.
inline void take_back(std::uint8_t *p, std::int32_t &n) {
    n += 6;
    if (!load<std::uint16_t>(p + 0x400)) return;
    n += 11;
    const std::uint32_t low = load<std::uint16_t>(p + 0x402), was = load<std::uint16_t>(p + 0x40C);
    const std::uint32_t room = load<std::uint16_t>(p + 0x408) + (low - was);
    store<std::uint16_t>(p + 0x400, load<std::uint16_t>(p + 0x40A));
    store<std::uint16_t>(p + 0x404, load<std::uint16_t>(p + 0x40E));
    store<std::uint16_t>(p + 0x408, static_cast<std::uint16_t>(room));
    store<std::uint16_t>(p + 0x402, static_cast<std::uint16_t>(was));
}

// 0x31EE58: a texture and its palette are given their places in the pool for this frame, and the two places (the
// texture's, the palette's << 37: TEX0's TBP0 and CBP) are written to `out_at`, 8 bytes; they are returned in `places`
// too. A pool without room is emptied first (the game's functions 0x31F328 and 0x31F0C0: its textures are sent to the
// GS, and tags for that are written at p). Returns p behind what was written there (p itself, but for that).
std::uint32_t place(Cpu &c, std::uint32_t pool, std::uint32_t p, std::uint32_t texture, std::uint32_t palette, std::uint32_t out_at, std::uint32_t sp,
                    std::int32_t &n, std::uint64_t &places) {
    std::uint8_t *const pl = span(pool, 0x41C);
    const std::uint8_t *const t = span(texture, 0x40), *const pal = span(palette, 0x20);
    std::uint64_t placed = 1;
    if (!pl || !t || !pal || !known(rd32(load<std::uint32_t>(t + 0x28) + 0x24u), placed) || placed) [[unlikely]] {
        // (an entry that has its place already, by a class this does not know: the game's function)
        set(c.r[4], pool);
        set(c.r[5], p);
        set(c.r[6], texture);
        set(c.r[7], palette);
        set(c.r[8], out_at);
        n += guest_at(c, 0x0031EE58u, sp);
        places = get64(out_at);
        return c.r[2].w[0];
    }
    const std::uint32_t frame = sp - 0x40u, size = load<std::uint16_t>(t + 0x1E);
    if (!size) {
        places = 0;
        put64(out_at, 0u);
        n += 40;
        return p;
    }
    n += 32;
    std::uint32_t at = take(c, pool, texture, frame, n);
    if (!at) [[unlikely]] {
        // (no room: the pool is emptied, the whole of it where the texture is larger than half)
        set(c.r[4], pool);
        set(c.r[5], p);
        n += 12 + guest_at(c, load<std::uint16_t>(pl + 0x410) < size ? 0x0031F328u : 0x0031F0C0u, frame);
        p = c.r[2].w[0];
        at = take(c, pool, texture, frame, n);
    }
    if (!load<std::uint16_t>(pal + 0x1E)) {
        places = at;
        put64(out_at, places);
        n += 17;
        return p;
    }
    std::uint32_t palette_at = take_palette(c, pool, palette, frame, n);
    if (!palette_at) [[unlikely]] {
        // (no room for the palette: the texture's place is given back, the pool emptied, and both are placed anew)
        take_back(pl, n);
        set(c.r[4], pool);
        set(c.r[5], p);
        n += 28 + guest_at(c, 0x0031F0C0u, frame);
        p = c.r[2].w[0];
        at = take(c, pool, texture, frame, n);
        palette_at = take_palette(c, pool, palette, frame, n);
    }
    places = static_cast<std::uint64_t>(at) | (static_cast<std::uint64_t>(palette_at) << 37);
    put64(out_at, places);
    n += 21;
    return p;
}

// 0x31F998: a texture's first list of the frame. The texture is given its place in the GS's memory (what that writes
// into a buffer of the scratchpad, if anything, is copied into the frame's memory and linked into the frame's chain),
// and its list starts in the frame's memory with two tags: the first is where the chain comes in and is rewritten
// with every part that is appended, the second is where the chain goes on behind the texture's parts.
void first_use(Cpu &c, std::uint32_t bucket, std::uint8_t *b, std::uint32_t texture, std::uint32_t sp, std::int32_t &n) {
    if (load<std::uint32_t>(b + 0xC) == at32(kFrameNumber)) {
        n += 29;
        return;
    }
    n += 22;
    const std::uint32_t buffer = take_buffer(n, 8, 1);
    set32(kSlots, at32(kSlots) + 1u);
    const std::uint32_t palette = rd32(texture + 0x30u);
    n += 19;
    std::uint64_t places;
    const std::uint32_t end = place(c, kPool, buffer, texture, palette, bucket, sp - 0x60u, n, places);
    n += 3;
    if (end != buffer) [[unlikely]] {
        const std::uint32_t bytes = end - buffer, heap = at32(kHeap + 0x14u);
        set32(kHeap + 0x14u, heap + bytes + 0x10u);
        free_buffer();
        from_scratchpad(buffer, heap, bytes);
        set32(kSlots + 8u, buffer);
        chain_on(kChain, heap, heap + bytes);
        n += 62 + kFreeCount;
    }
    const std::uint32_t node = at32(kHeap + 0x14u);
    set32(kHeap + 0x14u, node + 0x20u);
    chain_on(kChain, node, node + 0x10u);
    store<std::uint32_t>(b + 0x14, node + 0x10u);
    store<std::uint32_t>(b + 0x10, node);
    put_quad(node | 0x30000000u, tag(kNext, node + 0x10u), 0u);
    store<std::uint32_t>(b + 0x18, 0u);
    store<std::uint32_t>(b + 0xC, at32(kFrameNumber));
    n += 58;
    buffer_done(buffer, n);
    user_done(n);
    n += 11;
}

// MPG tags for a program of the vector unit: `words` instructions at `source`, loaded to `to` (in instructions), 256
// at most with a tag. The place behind the tags.
inline std::uint32_t program_tags(std::uint32_t p, std::uint32_t source, std::uint32_t words, std::uint32_t to, std::int32_t &n) {
    while (words) {
        const std::uint32_t now = words < 0x101u ? words : 0x100u;
        put_quad(p, (((now + 1u) >> 1) | 0x30000000u) | (static_cast<std::uint64_t>(tag_address(source)) << 32),
                 static_cast<std::uint64_t>(to | ((now & 0xFFu) << 16) | 0x4A000000u) << 32);
        source += now * 8u;
        to += now;
        words -= now;
        p += 0x10u;
        n += 24;
    }
    return p;
}

// 0x31FFF0: a part's list is appended to its texture's. Two tags in the frame's memory, directly in front of where
// the part's list will be copied to: a `call` of it, and the `next` that the following part will rewrite; in between,
// the tags that load the part's program where the texture's last part ran another. The texture's TEX0 goes into the
// part's list at `patch` (still in the scratchpad), with two more words where `more` says so.
void append(Cpu &c, std::uint32_t bucket, std::uint8_t *b, std::uint32_t texture, const std::uint8_t *t, std::uint32_t patch, bool patched,
            std::uint64_t program, std::uint32_t more, std::uint32_t sp, std::int32_t &n) {
    n += 15;
    first_use(c, bucket, b, texture, sp - 0x50u, n);
    const std::uint32_t heap = at32(kHeap + 0x14u);
    put_quad(heap, tag(kCall, heap + 0x20u), 0u);
    put64(load<std::uint32_t>(b + 0x10) | 0x30000000u, tag(kNext, heap));
    put_quad(heap + 0x10u, tag(kNext, load<std::uint32_t>(b + 0x14)), 0u);
    store<std::uint32_t>(b + 0x10, heap + 0x10u);
    n += 54;
    std::uint32_t p = heap + 0x20u;
    const std::uint32_t source = static_cast<std::uint32_t>(program), words = static_cast<std::uint32_t>(program >> 32) >> 3;
    if (source != load<std::uint32_t>(b + 0x18)) {
        n += 5;
        if (words) {
            n += 7;
            p = program_tags(p, source, words, load<std::uint32_t>(b + 0x1C), n);
        }
        store<std::uint32_t>(b + 0x18, source);
        n += 2;
    }
    set32(kHeap + 0x14u, p);
    n += 3;
    if (patched) {
        put64(patch, load<std::uint64_t>(t + 0x38) | load<std::uint64_t>(b));
        n += 6;
        if (more & 1u) {
            put64(patch + 8u, method(c, texture, 0x2Cu, 0x88u, sp - 0x50u, n));
            put64(patch + 0x10u, method(c, texture, 0x2Cu, 0x90u, sp - 0x50u, n));
            n += 14;
        }
    }
    n += 9;
}

// 0x33EBE0: a record among the sorted parts. Returns its address.
inline std::uint32_t node(std::uint32_t list, std::uint8_t *l, std::uint32_t texture, std::uint32_t body, std::uint32_t patch, std::uint32_t depth) {
    const std::uint32_t count = load<std::uint32_t>(l + 0x14000), at = list + count * 0x20u;
    std::uint8_t *const key = l + 0x10000 + count * 8u, *const r = l + count * 0x20u;
    store<std::uint32_t>(key, depth);
    store<std::uint32_t>(key + 4, at);
    store<std::uint32_t>(r, texture);
    const std::uint32_t palette = rd32(texture + 0x30u);
    store<std::uint32_t>(r + 8, patch);
    store<std::uint32_t>(r + 4, palette);
    store<std::uint32_t>(r + 0xC, body);
    store<std::uint64_t>(r + 0x10, 0u);
    r[0x18] = 0;
    r[0x19] = 0;
    store<std::uint32_t>(l + 0x14000, load<std::uint32_t>(l + 0x14000) + 1u);
    return at;
}
constexpr std::int32_t kNodeCount = 49;

// 0x320670 and 0x320788 behind what tells them apart: a part drawn back to front is noted in a list of sorted parts,
// with its program (written out with it) and whether its TEX0 has the two words more.
std::int32_t sorted(Cpu &c, std::uint32_t list, std::int32_t n) {
    std::uint8_t *const l = span(list, 0x1400C);
    if (!l) return -1;
    if (load<std::uint32_t>(l + 0x14000) >= 0x800u) return n + 4;
    n += 5;
    if (load<std::uint32_t>(l + 0x14004)) {
        c.f[12] = load<std::uint32_t>(l + 0x14008);
        n += 3;
    }
    const std::uint32_t at = node(list, l, c.r[5].w[0], c.r[6].w[0], c.r[7].w[0], static_cast<std::uint32_t>(c.f[12]));
    std::uint8_t *const r = l + (at - list);
    r[0x18] = 1;
    store<std::uint64_t>(r + 0x10, c.r[8].d[0]);
    n += 2 + kNodeCount + 7 + 4;
    if (c.r[9].w[0] & 1u) {
        r[0x19] = 1;
        ++n;
    }
    return n;
}

}

// The functions below keep to the game's calling convention: arguments in a0 to t1 (and f12), the result in v0 where
// the game's function has one; each can be called from host code with the registers set so and the stack pointer
// where the game's caller would have it (sp as at the game's `jal`: what the function keeps of its own lies below it,
// what it calls is called with sp minus its frame). The registers it changes beyond those are its line's (in
// tekken5_ee_tex.txt: r= read, w= written as the game leaves them, k=/kf=/kv=/km= left as they are or changed
// otherwise; a caller must not read them afterwards). A negative number: the call was not taken and nothing has been
// changed (the game's own function has to run: guest(c, pc, frame)). gp must be the game's (a texture of a class not
// known here, and a pool without room, are left to the game's functions, called from here).

// For host code that calls a texture's function through its table (tekken5_ee.cpp's t5_part_emit: the entry at 0x20
// of the table at the texture's +0x2C): where the function is one of those that return a constant, v0 is set as it
// leaves it and the instructions it runs are returned (2); otherwise a negative number, and the function is to be
// called.
std::int32_t t5_tex_constant(Cpu &c, std::uint32_t function) {
    std::uint64_t value;
    if (!known(function, value)) return -1;
    c.r[2].d[0] = value;
    return 2;
}

// 0031F998  void first(Bucket *b, Texture *t): the texture's first list of the frame (see first_use)
//   a0 the bucket (texture + 0x40), a1 the texture; sp, gp. No result.
std::int32_t t5_tex_first(Cpu &c) {
    const std::uint32_t bucket = c.r[4].w[0];
    std::uint8_t *const b = span(bucket, 0x20);
    if (!b) return -1;
    std::int32_t n = 0;
    first_use(c, bucket, b, c.r[5].w[0], c.r[29].w[0], n);
    return n;
}

// 00320618  void link(Manager *, Texture *t, u64 *patch, u64 program, long more): a part's list appended to its
// texture's (0x31FFF0, with 0x31F998 on the texture's first use in the frame; see append)
//   a0 not looked at (the draw manager 0x401180), a1 the texture, a2 where TEX0 goes in the part's list (still in
//   the scratchpad; 0: nothing is patched), a3 the program as 64 bits (source address low, bytes high), t0 bit 0:
//   two words more after TEX0 (the texture's functions vt[0x88], vt[0x90]); sp, gp. No result. This is what
//   t5_list_link calls as guest(c, 0x320618, 0x60): set a0..t0 as it does, sp down by 0x60, and call this.
std::int32_t t5_tex_link(Cpu &c) {
    const std::uint32_t texture = c.r[5].w[0], bucket = texture + 0x40u;
    std::uint8_t *const b = span(bucket, 0x20);
    const std::uint8_t *const t = span(texture, 0x40);
    if (!b || !t) return -1;
    std::int32_t n = 8;
    append(c, bucket, b, texture, t, c.r[6].w[0], c.r[6].d[0] != 0, c.r[7].d[0], c.r[8].w[0], c.r[29].w[0] - 0x20u, n);
    return n;
}

// 0033EBE0  Record *note(List *l, Texture *t, Tag *body, u64 *patch, float depth): a record among the sorted parts
//   a0 the list, a1 the texture, a2 the body, a3 the patch, f12 the depth (bits); v0 the record. Not taken when the
//   list is full (the game's callers test that first).
std::int32_t t5_tex_node(Cpu &c) {
    const std::uint32_t list = c.r[4].w[0];
    std::uint8_t *const l = span(list, 0x14004);
    if (!l || load<std::uint32_t>(l + 0x14000) >= 0x800u) return -1;
    set(c.r[2], node(list, l, c.r[5].w[0], c.r[6].w[0], c.r[7].w[0], static_cast<std::uint32_t>(c.f[12])));
    return kNodeCount;
}

// 00320670  void sorted(Manager *m, Texture *t, Tag *body, u64 *patch, u64 program, long more, float depth): a part
// drawn back to front goes into the manager's current list of sorted parts (nothing when that has 0x800). f12 is the
// list's own depth afterwards where the list has one.
//   a0 the manager (its word 0: the current list), a1 texture, a2 body (in the frame's memory), a3 patch, t0 the
//   program (64 bits), t1 bit 0 the two words more, f12 the depth; sp. No result (f12 as described).
std::int32_t t5_tex_sorted(Cpu &c) {
    const std::uint8_t *const m = span(c.r[4].w[0], 4);
    if (!m) return -1;
    return sorted(c, load<std::uint32_t>(m), 13);
}

// 00320788  the same into the manager's first list (at its +0x40), with the depth 0 (f12 is 0 afterwards, or the
// list's own depth). Registers as 0x320670's.
std::int32_t t5_tex_sorted_first(Cpu &c) {
    const std::uint32_t list = c.r[4].w[0] + 0x40u;
    if (!span(list, 0x1400C)) return -1;
    c.f[12] = 0u;
    return sorted(c, list, 14);
}

// 0033ECA0  void flush(List *l): the sorted parts written out in their order (the keys are sorted before this is
// called). In pieces of at most 0xB00 bytes, built in a buffer of the scratchpad and copied to the frame's memory by
// the DMA: for every part, what placing its texture writes (see place), the tags of its program where the part before
// ran another, and a `call` of its list; the texture's TEX0 goes into the list, which is in the frame's memory by
// now. The pieces together are linked into the frame's chain. The list's count is left as it is.
//   a0 the list (records at +0, keys at +0x10000, count at +0x14000); sp, gp. No result. The DMA out of the
//   scratchpad is started through channel 8's registers exactly as the game starts it (QWC, MADR, SADR, D_STAT, CHCR
//   in that order; the runtime's DMAC copies at the write of CHCR), the wait for the one before is t5_buffer_free's
//   work (free_buffer).
std::int32_t t5_tex_flush(Cpu &c) {
    const std::uint32_t list = c.r[4].w[0], sp = c.r[29].w[0] - 0x80u;
    const std::uint8_t *const l = span(list, 0x14004);
    if (!l) return -1;
    std::uint32_t left = load<std::uint32_t>(l + 0x14000);
    if (!left) return 41;
    if (left > 0x800u) return -1;
    std::int32_t n = 34;
    std::uint32_t heap = at32(kHeap + 0x14u);
    const std::uint32_t start = heap;
    // (the program the part before ran, and where programs are loaded to: 0x325810's two words)
    std::uint32_t program = 0u;
    const std::uint32_t load_at = 0x500u;
    const std::uint8_t *key = l + 0x10000;
    while (left) {
        const std::uint32_t buffer = take_buffer(n, 9, 2), end = buffer + 0xB00u;
        set32(kSlots, at32(kSlots) + 1u);
        std::uint32_t p = buffer;
        n += 13;
        if (p < end) {
            n += 3;
            do {
                const std::uint32_t record = load<std::uint32_t>(key + 4), texture = rd32(record);
                std::uint64_t places;
                n += 12;
                p = place(c, kPool, p, texture, rd32(record + 4u), sp + 0x18u, sp, n, places);
                if (const std::uint32_t source = rd32(record + 0x10u)) {
                    n += 8;
                    if (source != program) {
                        const std::uint32_t words = rd32(record + 0x14u) >> 3;
                        n += 5;
                        if (words) {
                            n += 7;
                            p = program_tags(p, source, words, load_at, n);
                        }
                        program = source;
                    }
                }
                put_quad(p, tag(kCall, rd32(record + 0xCu)), 0u);
                p += 0x10u;
                n += 13;
                if (const std::uint32_t patch = rd32(record + 8u)) {
                    n += 3;
                    if (rd8(record + 0x18u)) {
                        put64(patch, places | get64(rd32(record) + 0x38u));
                        n += 7;
                        if (rd8(record + 0x19u)) {
                            put64(rd32(record + 8u) + 8u, method(c, rd32(record), 0x2Cu, 0x88u, sp, n));
                            put64(rd32(record + 8u) + 0x10u, method(c, rd32(record), 0x2Cu, 0x90u, sp, n));
                            n += 20;
                        }
                    } else {
                        put64(patch, get64(patch) + places);
                        n += 5;
                    }
                } else {
                    ++n;
                }
                key += 8;
                --left;
                n += 5;
            } while (p < end && left);
            // (the last part's way out of the loop is shorter than the way round)
            n -= p < end ? 1 : 2;
        }
        free_buffer();
        from_scratchpad(buffer, heap, p - buffer);
        heap += p - buffer;
        set32(kSlots + 4u, buffer);
        set32(kSlots + 8u, 0u);
        n += 37 + kFreeCount;
        user_done(n);
        n += 2;
    }
    chain_on(kChain, start, heap);
    set32(kHeap + 0x14u, heap + 0x10u);
    return n + 49;
}

// A texture's packet as the game's files have them, which a record of t5_tex_upload calls behind its BITBLTBUF: a
// count tag of three registers (TRXPOS 0, TRXREG with the size, TRXDIR 0), an IMAGE tag (in the same count for a
// palette, in one of its own for a picture), a reference to the pixels, a return. True: it is that and nothing
// else; where its pixels lie in main memory, its size, the pixels' quadwords.
inline bool upload_packet(std::uint32_t data, std::uint32_t &pixels, std::uint32_t &w, std::uint32_t &h, std::uint32_t &quads) {
    if ((data & 0x70000000u) == 0x70000000u) return false;
    const std::uint32_t at = data & 0x0FFFFFFFu;
    const std::uint8_t *const q = at <= kRamSize - 0x80u ? PS2_RAM + at : nullptr;
    if (!q) return false;
    const auto word = [&](std::uint32_t k) { return load<std::uint32_t>(q + k); };
    const std::uint32_t first = word(0);
    if ((first != 0x10000003u && first != 0x10000004u) || word(4) != 0) return false;
    // (the three registers: values and address bytes)
    if (word(0x10) != 0 || word(0x14) != 0 || word(0x18) != 0x51u || word(0x1C) != 0 || word(0x28) != 0x52u || word(0x2C) != 0 || word(0x30) != 0 || word(0x34) != 0 ||
        word(0x38) != 0x53u || word(0x3C) != 0)
        return false;
    w = word(0x20);
    h = word(0x24);
    std::uint32_t image = 0x40u;
    if (first == 0x10000003u) {
        if (word(0x40) != 0x10000001u || word(0x44) != 0) return false;
        image = 0x50u;
    }
    const std::uint32_t reference = word(image + 0x10u);
    quads = reference & 0xFFFFu;
    pixels = word(image + 0x14u);
    if (word(image) != (0x8000u | quads) || word(image + 4u) != 0x18000000u || word(image + 8u) != 0 || word(image + 0xCu) != 0) return false;
    if ((reference >> 16) != 0x3000u || !quads || (pixels & 0xF000000Fu) || pixels >= kRamSize || quads * 16u > kRamSize - pixels) return false;
    if (word(image + 0x20u) != 0x60000000u) return false;
    return w - 1u < 1024u && h - 1u < 1024u;
}
// (T5_UPLOADS=0: the game's own records)
inline bool host_uploads() {
    static const bool on = ps2::os::env("T5_UPLOADS") != "0" && ps2::os::env("PS2_EE_NATIVE_CHECK").empty() && ps2::os::env("PS2_EE_NATIVE_POISON").empty();
    return on;
}

// 0031F5B0  void upload(Pool *pool): the textures the pool has placed are sent to the GS. For each a record of three
// quadwords (a `call` of its data, and the GS's registers for where it goes: the entry's place and two bytes), built
// in a buffer of the scratchpad, 64 at a time, and copied by the DMA to the top of the frame's memory; the records
// together are linked into the frame's chain of uploads.
//   a0 the pool (0x43D280); sp. No result. The DMA as in t5_tex_flush.
std::int32_t t5_tex_upload(Cpu &c) {
    const std::uint32_t pool = c.r[4].w[0];
    const std::uint8_t *entry = span(pool, 0x41C);
    if (!entry) return -1;
    std::uint32_t left = load<std::uint16_t>(entry + 0x400);
    const std::uint32_t start = at32(kHeap + 0x18u) - (left * 0x30u + 0x10u);
    std::uint32_t to = start;
    set32(kSlots, at32(kSlots) + 1u);
    set32(kHeap + 0x18u, start);
    std::int32_t n = 30;
    if (left) n += 10;
    while (left) {
        n += 4;
        const std::uint32_t buffer = take_buffer(n, 8, 1), now = left < 0x40u ? left : 0x40u;
        set32(kSlots, at32(kSlots) + 1u);
        n += 11 + 13;
        for (std::uint32_t i = 0, p = buffer; i < now; ++i, p += 0x30u, entry += 8) {
            const std::uint32_t data = load<std::uint32_t>(entry);
            n += (data & 0x70000000u) == 0x70000000u ? 27 : 28;
            if (std::uint32_t pixels, w, h, quads; host_uploads() && upload_packet(data, pixels, w, h, quads)) {
                // (the same three quadwords of the record, said the port's way: gs.hpp, kHostUpload)
                const Reg128 word = gs::host_upload_word(pixels, load<std::uint16_t>(entry + 4), entry[6], entry[7], w, h, quads);
                put_quad(p, 0x10000002u, 0u);
                put64(p + 0x10u, 0x1000000000008001ull);
                put64(p + 0x18u, 0xEu);
                put64(p + 0x20u, word.d[0]);
                put64(p + 0x28u, word.d[1]);
                continue;
            }
            put_quad(p, tag(0x50000002u, data), 0u);
            put64(p + 0x10u, 0x1000000000000004ull);
            put64(p + 0x18u, 0xEu);
            put64(p + 0x28u, 0x50u);
            put64(p + 0x20u, (static_cast<std::uint64_t>(entry[7]) << 56) | (static_cast<std::uint64_t>(entry[6]) << 48) |
                                 (static_cast<std::uint64_t>(load<std::uint16_t>(entry + 4)) << 32));
        }
        ++n;
        free_buffer();
        from_scratchpad(buffer, to, now * 0x30u);
        to += now * 0x30u;
        left -= now;
        set32(kSlots + 4u, buffer);
        set32(kSlots + 8u, 0u);
        n += 7 + kFreeCount + 31;
        user_done(n);
        n += 2;
    }
    user_done(n);
    chain_on(kUploads, start, to);
    return n + 42;
}

// 00322750  void depth(Blocks *b): how far in front of the camera the middle of the part's ball (VF21, through the
// world matrix VF28 to VF31) lies: the z of the camera's matrix (0x400480) times that place. Kept in the blocks at
// +0x58, with the ball's radius (+0x50) added at +0x54, and +0x5C says the two are valid.
//   a0 the blocks (0x400D68). No result in v0; f1 the depth, f0 depth + radius, VF1 (xyz: the place, z the depth),
//   VF24..VF27 the camera's matrix, ACC as the game leaves them (all reproduced; the VU flags are not).
std::int32_t t5_tex_depth(Cpu &c) {
    std::uint8_t *const b = span(c.r[4].w[0], 0x60);
    if (!b) return -1;
    Vu0Regs &v = c.vu0;
    const std::uint8_t *const camera = PS2_RAM + 0x00400480u;
    for (unsigned i = 0; i < 4; ++i) get128(v.vf[24 + i], camera + i * 16u);
    const float x = lane(v.vf[21], 0), y = lane(v.vf[21], 1), z = lane(v.vf[21], 2), w = lane(v.vf[0], 3);
    float at[3];
    for (unsigned k = 0; k < 3; ++k) {
        float acc = settled(lane(v.vf[28], k) * x);
        acc = settled(acc + lane(v.vf[29], k) * y);
        acc = settled(acc + lane(v.vf[30], k) * z);
        set_lane(v.acc, k, acc);
        at[k] = settled(acc + lane(v.vf[31], k) * w);
    }
    set_lane(v.vf[1], 0, at[0]);
    set_lane(v.vf[1], 1, at[1]);
    float acc = settled(lane(v.vf[24], 2) * at[0]);
    acc = settled(acc + lane(v.vf[25], 2) * at[1]);
    acc = settled(acc + lane(v.vf[26], 2) * at[2]);
    set_lane(v.acc, 2, acc);
    const float depth = settled(acc + lane(v.vf[27], 2) * w);
    set_lane(v.vf[1], 2, depth);
    c.f[1] = bits_of(depth);
    const float reach = settled(depth + ldf(b + 0x50));
    c.f[0] = bits_of(reach);
    store<std::uint32_t>(b + 0x5C, 1u);
    stf(b + 0x58, depth);
    stf(b + 0x54, reach);
    return 24;
}

// 00322190  Table *textures(): the table the textures are found in by their numbers (always the one at 0x43D6C4)
//   no arguments; v0 the table (v1, 0x43D6C0, is not reproduced).
std::int32_t t5_tex_table(Cpu &c) {
    c.r[2].d[0] = 0x0043D6C4u;
    return 5;
}


}
