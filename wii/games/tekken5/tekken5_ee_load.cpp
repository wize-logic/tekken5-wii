// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): what the fight module spends a scene change in (beside tekken5_ee.cpp; the lines of the list
// are in tekken5_ee_load.txt): the unpacking of the archives' LZ, the heap the loaded objects are given blocks of, and
// a list of entries kept in the order of a key that loading adds to and takes from.
//
// What the functions here work on:
//   a heap (0x33AAA0 makes one): +0 and +4 the ring of the free blocks (the heap is the ring's head), +0x10 and +0x14
//       the ring of the blocks in use (the heap + 0x10 its head), kept in the order of their addresses, +0x2C the
//       rounding of a block's size (a mask: 0x7F). A block: +0 next, +4 previous, +8 its size with its head of 16
//       bytes; what it is for follows the head.
//   a list by key: +4 its entries (8 bytes each: a word, and a word of 28 bits and four flags), +8 how many, +0x10 a
//       run for every key 0 to 255 (8 bytes: where the key's entries start, and how many): the entries lie in the
//       order of their keys, each key's run behind the one before it.

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

namespace {

// The game's instructions for the parts of 0x1F1250 (the sums of the translation's blocks): the call and the flag
// byte 0 that ends the stream (0x1F1250, 0x1F12F0, 0x1F12F8), a flag byte read and its test (0x1F12F0, 0x1F1258),
// the rest of a flag byte that has items (0x1F1264, and 0x1F12EC after its last item), a literal (0x1F1270, 0x1F1278,
// 0x1F12DC), a back-reference (0x1F1270, 0x1F1290, 0x1F12DC) and each byte it copies (0x1F12C0).
constexpr std::uint32_t kLzEnds = 2 + 2 + 2, kLzFlag = 2 + 3, kLzItems = 3 + 1, kLzLiteral = 2 + 5 + 4, kLzReference = 2 + 12 + 4,
                        kLzCopied = 7;

// (the stream from guest addresses, a byte at a time through the runtime's loads and stores, as the game's code: what
// is left of a stream that comes near either end of main memory; n the instructions so far)
[[gnu::noinline, gnu::cold]] std::uint32_t lz_careful(std::uint32_t from, std::uint32_t to, std::uint32_t n) {
    for (;;) {
        std::uint32_t flags = ld8(from++);
        if (flags == 0u) return n + kLzEnds;
        n += kLzFlag;
        if (flags == 1u) continue;
        n += kLzItems;
        do {
            if (flags & 1u) {
                st8(to++, ld8(from++));
                n += kLzLiteral;
            } else {
                const std::uint32_t high = ld8(from), low = ld8(from + 1u);
                const std::uint32_t v = high << 8 | low;
                from += 2u;
                std::uint32_t at = to - ((v & 0x7FFu) ? (v & 0x7FFu) : 0x800u);
                std::uint32_t length = (v >> 11) ? (v >> 11) : 32u;
                n += kLzReference + kLzCopied * length;
                do st8(to++, ld8(at++));
                while (--length);
            }
            flags >>= 1;
        } while (flags >= 2u);
    }
}

// (the runs of a list by key from `first` to 255 start `by` later; in place when the list is in main memory or the
// scratchpad, as the game's loop does it, one run after the other)
inline void runs_move(std::uint32_t list, std::uint32_t first, std::uint32_t by) {
    if (std::uint8_t *const runs = span(list + 0x10u, 0x800u)) [[likely]] {
        for (std::uint32_t k = first; k <= 0xFFu; ++k) {
            std::uint8_t *const start = runs + k * 8u;
            store<std::uint32_t>(start, load<std::uint32_t>(start) + by);
        }
        return;
    }
    for (std::uint32_t k = first; k <= 0xFFu; ++k) {
        const std::uint32_t start = list + 0x10u + k * 8u;
        wr32(start, rd32(start) + by);
    }
}

}

// 001F1250  void lz_unpack(const u8 *from, u8 *to): the LZ of the game's archives (tools/tk5_archive.py, lz_unpack).
//   a0 the packed stream, a1 where it unpacks to; no result, nothing on the stack.
// A flag byte carries up to seven items, the lowest bit first, above the last of them a 1 that ends the byte (a flag
// byte 0 ends the stream, 1 has no items): a bit 1 is a literal byte, a bit 0 a back-reference of two bytes, big
// endian, a distance of 11 bits (0 is 0x800) and a length of 5 (0 is 32), copied a byte at a time from behind where
// the output is (a distance shorter than the length repeats what it copies). Nothing tells where the stream or the
// output end: the caller knows. Not taken when either address is not main memory's; a stream that comes within a
// group's reach of either end of main memory (or within 0x800 of its start, which a back-reference reaches behind)
// goes on through the runtime's loads and stores, as the game's code would.
std::int32_t t5_lz(Cpu &c) {
    const std::uint32_t from = c.r[4].w[0], to = c.r[5].w[0];
    if (from >= kRamSize || to >= kRamSize) return -1;
    std::uint8_t *const ram = PS2_RAM;
    // (a flag byte's group reads at most 7 * 2 bytes and the next flag byte, writes at most 7 * 32)
    const std::uint8_t *const in_end = ram + (kRamSize - 16u);
    const std::uint8_t *const out_end = ram + (kRamSize - 7u * 32u);
    const std::uint8_t *in = ram + from;
    std::uint8_t *out = ram + to;
    std::uint32_t n = 0;
    for (;;) {
        if (in > in_end || out > out_end || out < ram + 0x800u) [[unlikely]]
            return static_cast<std::int32_t>(lz_careful(static_cast<std::uint32_t>(in - ram), static_cast<std::uint32_t>(out - ram), n));
        std::uint32_t flags = *in++;
        if (flags == 0u) return static_cast<std::int32_t>(n + kLzEnds);
        n += kLzFlag;
        if (flags == 1u) continue;
        n += kLzItems;
        // (seven literals: copied whole unless the output runs into what is still to be read of the stream)
        if (flags == 0xFFu && !(out > in && out < in + 7)) {
            std::uint8_t bytes[7];
            std::memcpy(bytes, in, 7);
            std::memcpy(out, bytes, 7);
            in += 7;
            out += 7;
            n += 7u * kLzLiteral;
            continue;
        }
        do {
            if (flags & 1u) {
                *out++ = *in++;
                n += kLzLiteral;
            } else {
                const std::uint32_t v = static_cast<std::uint32_t>(in[0]) << 8 | in[1];
                in += 2;
                const std::uint32_t distance = (v & 0x7FFu) ? (v & 0x7FFu) : 0x800u;
                std::uint32_t length = (v >> 11) ? (v >> 11) : 32u;
                n += kLzReference + kLzCopied * length;
                const std::uint8_t *at = out - distance;
                // (eight bytes at a time where each eight are behind the output whole: the same as byte by byte)
                if (length >= 8u && distance >= 8u) {
                    do {
                        std::uint32_t w[2];
                        std::memcpy(w, at, 8);
                        std::memcpy(out, w, 8);
                        at += 8;
                        out += 8;
                        length -= 8u;
                    } while (length >= 8u);
                }
                for (; length; --length) *out++ = *at++;
            }
            flags >>= 1;
        } while (flags >= 2u);
    }
}

// 0032C1B8  void *heap_take(Heap *h, u32 size): a block of the heap, the first free one that is large enough.
//   a0 the heap, a1 the size wanted; sp. v0 what the block is for (its head + 16), 0 when no free block is large
//   enough. The size wanted and the head, rounded up by the heap's mask, is taken from the first free block that has
//   it: the whole block unless more than 16 bytes would be left, which become a free block of their own in its place
//   in the ring. The block goes into the ring of those in use in front of the first one with a higher address (the
//   walks of the two rings are where the game's time goes). The game keeps its walks' pointers in a frame of 0x90
//   bytes on the stack (nine words there that nothing reads after it); these are the host's locals. Not taken when a0
//   is not a 32-bit value as the console keeps one (the game compares it with the blocks as 64 bits).
std::int32_t t5_heap_take(Cpu &c) {
    const std::uint32_t h = c.r[4].w[0];
    if (c.r[4].sd[0] != static_cast<std::int32_t>(h)) return -1;
    std::uint32_t block = rd32(h);
    const std::uint32_t mask = rd32(h + 0x2Cu);
    const std::uint32_t need = (c.r[5].w[0] + 0x10u + mask) & ~mask;
    std::int32_t n = 17;
    if (block == h) {
        c.r[2].sd[0] = 0;
        return n + 3;
    }
    n += 5;
    std::uint32_t size;
    for (;;) {
        size = rd32(block + 8u);
        n += 4;
        if (size >= need) break;
        n += 8;
        block = rd32(block);
        if (block == h) {
            c.r[2].sd[0] = 0;
            return n + 3;
        }
    }
    n += 3;
    if (need + 0x10u < size) {
        // (what is left behind the block: a free block in its place)
        const std::uint32_t next = rd32(block);
        const std::uint32_t rest = block + need;
        wr32(rest, next);
        wr32(rest + 4u, rd32(next + 4u));
        const std::uint32_t before = rd32(next + 4u);
        wr32(before, rest);
        wr32(next + 4u, rest);
        wr32(rest + 8u, rd32(block + 8u) - need);
        wr32(block + 8u, need);
        n += 14;
    }
    // (out of the free ring)
    {
        const std::uint32_t before = rd32(block + 4u);
        wr32(before, rd32(block));
        const std::uint32_t before_again = rd32(block + 4u);
        const std::uint32_t next = rd32(block);
        wr32(next + 4u, before_again);
    }
    // (into the ring in use, in front of the first block with a higher address, or last)
    const std::uint32_t used = h + 0x10u;
    std::uint32_t after = rd32(used);
    n += 20;
    if (after != used) {
        n += 4;
        if (!(block < after)) {
            n += 5;
            for (std::uint32_t at = after;;) {
                const std::uint32_t next = rd32(at);
                n += 9;
                after = next;
                if (next == used) break;
                n += 4;
                if (block < next) break;
                at = next;
            }
            n += 1;
        }
    }
    wr32(block, after);
    wr32(block + 4u, rd32(after + 4u));
    const std::uint32_t before = rd32(after + 4u);
    wr32(before, block);
    wr32(after + 4u, block);
    c.r[2].sd[0] = static_cast<std::int32_t>(block + 0x10u);
    return n + 10 + 2;
}

// 00339E58  int keyed_add(Keyed *l, u32 key, u32 word, a3, t0, t1, t2, u32 field): an entry at the end of its key's run.
//   a0 the list, a1 the key (0 to 255), a2 the entry's first word, t3 the 28 bits of its second, a3, t1, t0 and t2
//   its flags (bits 28 to 31: not 0 as 64-bit registers); sp. v0 1.
// The entries from the run's end on move up by one (the game moves them a byte at a time, from the last), the entry
// is written in the room, and the runs of the keys above start one later. The game keeps s0 on the stack. Not taken
// (nothing is changed) for a key above 255, a list whose count is below the run's end, or entries to move outside
// main memory and the scratchpad.
std::int32_t t5_keyed_add(Cpu &c) {
    const std::uint32_t list = c.r[4].w[0], key = c.r[5].w[0];
    if (key > 0xFFu) return -1;
    const std::uint32_t run = list + 0x10u + key * 8u;
    const std::uint32_t entries = rd32(list + 4u);
    const std::uint32_t at = rd32(run) + rd32(run + 4u);
    const std::uint32_t behind = rd32(list + 8u) - at;
    if (behind > kRamSize / 8u) return -1;
    const std::uint32_t from = entries + at * 8u, bytes = behind * 8u;
    // (the game moves them the other way, from the first, where the two addresses' low 28 bits wrap: not here)
    if (((from + 8u) & 0x0FFFFFFFu) < (from & 0x0FFFFFFFu)) return -1;
    std::int32_t n = 27 + 5 + 44 + 7 * static_cast<std::int32_t>(0xFFu - key) + 4;
    std::uint32_t place = entries;
    if (bytes) {
        std::uint8_t *const p = span(from, bytes + 8u);
        if (!p) return -1;
        std::memmove(p + 8, p, bytes);
        n += 2 + 7 * static_cast<std::int32_t>(bytes);
        place = rd32(list + 4u);
    }
    place += at * 8u;
    const std::uint32_t flags = (c.r[7].d[0] ? 1u << 28 : 0u) | (c.r[9].d[0] ? 1u << 29 : 0u) | (c.r[8].d[0] ? 1u << 30 : 0u) |
                                (c.r[10].d[0] ? 1u << 31 : 0u);
    wr32(place, c.r[6].w[0]);
    wr32(place + 4u, (c.r[11].w[0] & 0x0FFFFFFFu) | flags);
    wr32(run + 4u, rd32(run + 4u) + 1u);
    wr32(list + 8u, rd32(list + 8u) + 1u);
    runs_move(list, key + 1u, 1u);
    c.r[2].sd[0] = 1;
    return n;
}

// 0033A010  void keyed_drop(Keyed *l, Entry *e): an entry out of the list.
//   a0 the list, a1 the entry. No result. Nothing when the entry is not one of the list's (its index, the distance
//   from the first over 8 as a signed number, not below the count). The key whose run has it is the last one whose
//   run starts at or before it (keys 1 to 255 are looked at, the first run starting above it ends the search); the
//   run is one shorter, the entries behind it move down by one (the game moves them a byte at a time, from the
//   first) and the runs of the keys above start one earlier. Not taken (nothing is changed) for entries to move
//   outside main memory and the scratchpad.
std::int32_t t5_keyed_drop(Cpu &c) {
    const std::uint32_t list = c.r[4].w[0];
    const std::uint32_t entries = rd32(list + 4u), count = rd32(list + 8u);
    const std::uint32_t at = static_cast<std::uint32_t>(static_cast<std::int32_t>(c.r[5].w[0] - entries) >> 3);
    if (at >= count) return 8 + 2;
    std::uint32_t key;
    std::int32_t n;
    if (at < rd32(list + 0x18u)) {
        key = 0;
        n = 8 + 5 + 2;
    } else {
        n = 8 + 5 + 1;
        key = 0xFFu;
        for (std::uint32_t k = 2;; ++k) {
            if (k >= 0x100u) {
                n += 4;
                break;
            }
            n += 9;
            if (at < rd32(list + 0x10u + k * 8u)) {
                key = k - 1u;
                n += 1;
                break;
            }
        }
    }
    const std::uint32_t behind = count - 1u - at;
    if (behind > kRamSize / 8u) return -1;
    const std::uint32_t to = entries + at * 8u, bytes = behind * 8u;
    // (the game moves them the other way, from the last, where the two addresses' low 28 bits wrap: not here)
    if ((to & 0x0FFFFFFFu) >= ((to + 8u) & 0x0FFFFFFFu)) return -1;
    std::uint8_t *p = nullptr;
    if (bytes && !(p = span(to, bytes + 8u))) return -1;
    const std::uint32_t run = list + 0x14u + key * 8u;
    wr32(run, rd32(run) - 1u);
    wr32(list + 8u, rd32(list + 8u) - 1u);
    n += 23 + 3 + 3 + 2;
    if (bytes) {
        std::memmove(p, p + 8, bytes);
        n += 3 + 7 * static_cast<std::int32_t>(bytes);
    } else {
        n += 1;
    }
    if (key < 0xFFu) {
        n += 3 + 7 * static_cast<std::int32_t>(0xFFu - key);
        runs_move(list, key + 1u, ~0u);
    }
    return n;
}

}
