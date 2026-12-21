// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): functions of the game's fight module written for the host (ps2/ee_native.hpp). The list that
// names them for eerecomp is tekken5_ee.txt; each stands for the function at the address its comment gives, in the
// image the list names. What a function leaves in registers nothing reads again is in the list, not here.

#include "tekken5_ee.hpp"
#include "ps2/phase.hpp"
#include "tekken5_direct.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

// The functions of the files beside this one (tekken5_ee_draw.cpp, tekken5_ee_tex.cpp) that the functions here call
// where the game's own were called: a build without those files has none of them, and the game's code runs.
[[gnu::weak]] std::int32_t t5_draw_block_view(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_block_clip(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_block_screen(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_block_fog(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_camera_word(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_camera_depth(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_light_colours(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_light_ambient(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_light_rows(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_lights_eye(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_lights_asked(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_part_extra(Cpu &c);
[[gnu::weak]] std::int32_t t5_draw_object_seen(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_link(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_sorted(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_sorted_first(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_depth(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_table(Cpu &c);
[[gnu::weak]] std::int32_t t5_tex_constant(Cpu &c, std::uint32_t function);

namespace {

// One of the game's functions called from here, with the stack pointer where the caller's frame would end: the
// host's function for it where there is one (and it takes the call), else the translation (ee::call_guest, a round
// through the dispatcher).
std::int32_t routed(Cpu &c, std::uint32_t pc, std::uint32_t frame) {
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - frame);
    std::int32_t n = -1;
    switch (pc) {
    case 0x00322C70u: if (t5_draw_block_view) n = t5_draw_block_view(c); break;
    case 0x00322B88u: if (t5_draw_block_clip) n = t5_draw_block_clip(c); break;
    case 0x00322C08u: if (t5_draw_block_screen) n = t5_draw_block_screen(c); break;
    case 0x0033F658u: if (t5_draw_block_fog) n = t5_draw_block_fog(c); break;
    case 0x003396C8u: if (t5_draw_camera_word) n = t5_draw_camera_word(c); break;
    case 0x00339688u: if (t5_draw_camera_depth) n = t5_draw_camera_depth(c); break;
    case 0x003230D8u: if (t5_draw_light_colours) n = t5_draw_light_colours(c); break;
    case 0x003231F8u: if (t5_draw_light_ambient) n = t5_draw_light_ambient(c); break;
    case 0x00322D80u: if (t5_draw_light_rows) n = t5_draw_light_rows(c); break;
    case 0x0033FC48u: if (t5_draw_lights_eye) n = t5_draw_lights_eye(c); break;
    case 0x003400A8u: if (t5_draw_lights_asked) n = t5_draw_lights_asked(c); break;
    case 0x0034AE10u: if (t5_draw_part_extra) n = t5_draw_part_extra(c); break;
    case 0x00345F60u: if (t5_draw_object_seen) n = t5_draw_object_seen(c); break;
    case 0x00320618u: if (t5_tex_link) n = t5_tex_link(c); break;
    case 0x00320670u: if (t5_tex_sorted) n = t5_tex_sorted(c); break;
    case 0x00320788u: if (t5_tex_sorted_first) n = t5_tex_sorted_first(c); break;
    case 0x00322750u: if (t5_tex_depth) n = t5_tex_depth(c); break;
    case 0x00322190u: if (t5_tex_table) n = t5_tex_table(c); break;
    // (a texture's function that returns a constant)
    default: if (t5_tex_constant) n = t5_tex_constant(c, pc); break;
    }
    if (n < 0) n = ee::call_guest(c, pc);
    c.r[29].d[0] = sp;
    return n;
}

}


// 003405D8  int gather(Matrix *out, const Matrix *bones, const u8 *indices): the matrices (64 bytes each) of the bones
// the list names, one after the other; the list ends with 0xFF or after ten. Returns how many.
std::int32_t t5_gather(Cpu &c) {
    const std::uint32_t out = c.r[4].w[0], bones = c.r[5].w[0], list = c.r[6].w[0];
    // (what the loop will touch is looked at first: nothing is written before the call is taken)
    const std::uint8_t *l = span(list, 10);
    if (!l) return -1;
    std::uint32_t n = 0;
    while (n < 10 && l[n] != 0xFF) ++n;
    if (!n) {
        c.r[2].d[0] = 0;
        return 7;
    }
    std::uint8_t *o = span(out & ~15u, n * 64u);
    if (!o) return -1;
    const std::uint8_t *last = nullptr;
    for (std::uint32_t k = 0; k < n; ++k)
        if (!span((bones + (static_cast<std::uint32_t>(l[k]) << 6)) & ~15u, 64)) return -1;
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::uint8_t *m = span((bones + (static_cast<std::uint32_t>(l[k]) << 6)) & ~15u, 64);
        // (the game's loop reads a quadword and writes it before it reads the next: so does this, for a list that
        // names a place the output has already covered)
        for (int q = 0; q < 4; ++q) copy16(o + k * 64u + q * 16, m + q * 16);
        last = o + k * 64u + 48;
    }
    // (the register the quadwords went through: its upper half is the last one's)
    c.r[2].d[1] = load<std::uint64_t>(last + 8);
    c.r[2].d[0] = n;
    // 5 and 3 to the loop, 20 a matrix, 3 for every look at the next index, 2 to return
    return 10 + static_cast<std::int32_t>(n * 20u + (n == 10 ? 9u : n) * 3u);
}

// 00212050  float dot(const float a[3], const float b[3])
std::int32_t t5_dot3(Cpu &c) {
    const std::uint8_t *a = span(c.r[4].w[0], 12), *b = span(c.r[5].w[0], 12);
    if (!a || !b) return -1;
    float acc = settled(ldf(a) * ldf(b));
    acc = settled(acc + ldf(a + 4) * ldf(b + 4));
    c.f[0].v = settled(acc + ldf(a + 8) * ldf(b + 8));
    return 10;
}

// 00211E10  void sub(Vector *out, const Vector *a, const Vector *b): four floats
std::int32_t t5_vsub(Cpu &c) {
    std::uint8_t *o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint8_t *a = span(c.r[5].w[0] & ~15u, 16), *b = span(c.r[6].w[0] & ~15u, 16);
    if (!o || !a || !b) return -1;
    const float x = settled(ldf(a) - ldf(b)), y = settled(ldf(a + 4) - ldf(b + 4)), z = settled(ldf(a + 8) - ldf(b + 8)),
                w = settled(ldf(a + 12) - ldf(b + 12));
    stf(o, x);
    stf(o + 4, y);
    stf(o + 8, z);
    stf(o + 12, w);
    return 5;
}

// 00211F68  float normalize(Vector *out, const Vector *v): v's x, y, z over its length, w = 0; returns 1 / length (its
// bits in v0)
std::int32_t t5_normalize(Cpu &c) {
    std::uint8_t *o = span(c.r[4].w[0] & ~15u, 16);
    const std::uint32_t from = c.r[5].w[0];
    const std::uint8_t *v = span(from, 12), *q = span(from & ~15u, 16);
    if (!o || !v || !q) return -1;
    const float x = ldf(v), y = ldf(v + 4), z = ldf(v + 8);
    float acc = settled(x * x);
    acc = settled(acc + y * y);
    FpuReg one, length, inverse;
    one = 0x3F800000u;
    length.v = settled(acc + z * z);
    inverse = fp::ee::rsqrt(c.fcr31, one, length);
    const float by = inverse.v;
    // (the vector is read again as a quadword, at the aligned address)
    const float vx = settled(ldf(q) * by), vy = settled(ldf(q + 4) * by), vz = settled(ldf(q + 8) * by);
    stf(o, vx);
    stf(o + 4, vy);
    stf(o + 8, vz);
    store<std::uint32_t>(o + 12, 0u);
    c.r[2].sd[0] = static_cast<std::int32_t>(static_cast<std::uint32_t>(inverse));
    return 16;
}

// 002124E8  void multiply(Matrix *out, const Matrix *a, const Matrix *b): out = a * b, columns of four floats
std::int32_t t5_matmul(Cpu &c) {
    std::uint8_t *o = span(c.r[4].w[0] & ~15u, 64);
    const std::uint8_t *pa = span(c.r[5].w[0] & ~15u, 64), *pb = span(c.r[6].w[0] & ~15u, 64);
    if (!o || !pa || !pb) return -1;
#if defined(__wii__)
    t5_mx_mul_le(o, pa, pb);
    return 29;
#endif
    float a[16], b[16], r[16];
    for (int i = 0; i < 16; ++i) {
        a[i] = ldf(pa + i * 4);
        b[i] = ldf(pb + i * 4);
    }
    for (int j = 0; j < 4; ++j) {
        const float bx = b[j * 4], by = b[j * 4 + 1], bz = b[j * 4 + 2], bw = b[j * 4 + 3];
        for (int i = 0; i < 4; ++i) {
            float acc = settled(a[i] * bx);
            acc = settled(acc + a[4 + i] * by);
            acc = settled(acc + a[8 + i] * bz);
            r[j * 4 + i] = settled(acc + a[12 + i] * bw);
        }
    }
    for (int i = 0; i < 16; ++i) stf(o + i * 4, r[i]);
    return 29;
}

// 0033F760  void flag(u32 *word, long on): bit 4 of the word set or cleared
std::int32_t t5_flag16(Cpu &c) {
    std::uint8_t *const p = span(c.r[4].w[0], 4);
    if (!p) return -1;
    const std::uint32_t was = load<std::uint32_t>(p);
    const bool on = c.r[5].d[0] != 0;
    const std::uint32_t now = on ? was | 0x10u : was & ~0x10u;
    store<std::uint32_t>(p, now);
    c.r[2].sd[0] = static_cast<std::int32_t>(now);
    return on ? 5 : 6;
}

// 00224648  int find(Table *t, long key): whether one of the table's entries (8 bytes each, from the table's start to
// the pointer at its +0x7F8) starts with the key
std::int32_t t5_find(Cpu &c) {
    const std::uint32_t table = c.r[4].w[0];
    const std::uint8_t *const last = span(table + 0x7F8u, 4);
    if (!last) return -1;
    const std::uint32_t end = load<std::uint32_t>(last);
    if (c.r[4].d[0] == static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(end)))) {
        c.r[2].d[0] = 0;
        return 7;
    }
    const std::uint64_t key = c.r[5].d[0];
    std::int32_t count = 6;
    for (std::uint32_t at = table;; at += 8u) {
        const std::uint8_t *const entry = span(at, 4);
        // (a table that leaves main memory is left to the game's code from the start: nothing has been written)
        if (!entry) return -1;
        if (static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(load<std::uint32_t>(entry)))) == key) {
            c.r[2].d[0] = 1;
            return count + 7;
        }
        count += 9;
        if (at + 8u == end) break;
    }
    c.r[2].d[0] = 0;
    return count + 3;
}

namespace {

// The renderer's state at 0x400D00: the world matrix its blocks were made of, and what is marked for making anew
// when the matrix changes (the game's function at 0x322288 on 0x400D68, and bit 0 of the lights' word).
constexpr std::uint32_t kWorld = 0x00400D00u;

// VF28 to VF31 against the matrix kept at 0x400D00: where they differ, they are kept there and the blocks marked.
// True: they differed.
inline bool world_changed(Cpu &c) {
    std::uint8_t *const kept = PS2_RAM + kWorld;
    bool same = true;
    for (unsigned i = 0; i < 4 && same; ++i)
        for (unsigned k = 0; k < 4; ++k)
            if (load<std::uint32_t>(kept + i * 16u + k * 4u) != c.vu0.vf[28 + i].w[k]) same = false;
    if (same) return false;
    for (unsigned i = 0; i < 4; ++i) put128(kept + i * 16u, c.vu0.vf[28 + i]);
    std::uint8_t *const marks = PS2_RAM + kWorld + 0x68u;
    for (const std::uint32_t at : {0x38u, 0x04u, 0x0Cu, 0x14u, 0x28u}) store<std::uint32_t>(marks + at, 1u);
    store<std::uint32_t>(marks + 0x4Cu, load<std::uint32_t>(marks + 0x4Cu) | 3u);
    std::uint8_t *const lights = PS2_RAM + kWorld + 0x50u;
    store<std::uint32_t>(lights, load<std::uint32_t>(lights) | 1u);
    return true;
}

}

// 003494D8  void push(Saved *s, const Matrix *bone): with a bone, the world matrix (VF28 to VF31) is kept in s and
// multiplied by the bone's (the vector unit's program at 0xC00, with the bone in VF24 to VF27); s says whether
std::int32_t t5_matrix_push(Cpu &c) {
    const std::uint32_t save = c.r[4].w[0], bone = c.r[5].w[0];
    std::uint8_t *const s = span(save, 0x44);
    if (!s || (save & 15u)) return -1;
    if (!c.r[5].d[0]) {
        store<std::uint32_t>(s + 0x40, 0u);
        return 9;
    }
    const std::uint8_t *const b = span(bone, 64);
    if (!b || (bone & 15u)) return -1;
    store<std::uint32_t>(s + 0x40, 1u);
    for (unsigned i = 0; i < 4; ++i) put128(s + i * 16u, c.vu0.vf[28 + i]);
    for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[24 + i], b + i * 16u);
#if defined(__wii__)
    {
        // The program at 0xC00: VF28..31's rows weighted by each row of VF24..27 into VF28..31, the first three of
        // them into VF24..26 as well, and the last row's first three terms left in the accumulator. Here in paired
        // singles (single precision where the program's sums are in doubles and rounded once: the last bit).
        Reg128 product[4];
        t5_mx_mul_acc(floats_of(product), floats_of(&c.vu0.vf[28]), floats_of(&c.vu0.vf[24]), floats_of(&c.vu0.acc));
        for (unsigned i = 0; i < 4; ++i) c.vu0.vf[28 + i] = product[i];
        for (unsigned i = 0; i < 3; ++i) c.vu0.vf[24 + i] = product[i];
    }
#else
    vcallms(c, 0xC00u);
#endif
    return world_changed(c) ? 64 : 42;
}

// 00349608  void pop(Saved *s): the world matrix as push kept it, if it did
std::int32_t t5_matrix_pop(Cpu &c) {
    const std::uint32_t save = c.r[4].w[0];
    std::uint8_t *const s = span(save, 0x44);
    if (!s || (save & 15u)) return -1;
    if (!load<std::uint32_t>(s + 0x40)) return 12;
    for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[28 + i], s + i * 16u);
    const bool changed = world_changed(c);
    store<std::uint32_t>(s + 0x40, 0u);
    return changed ? 60 : 38;
}

namespace {

// 0x33F1A8's work: the records (8 bytes: a float to sort by, a word) lo to hi of `list` in the order of their floats,
// equal ones as they stood, by halves merged through `spare`. The same steps as the game's, so the same bytes in both.
std::int32_t merge_sort(std::uint8_t *list, std::uint8_t *spare, std::int32_t lo, std::int32_t hi) {
    if (!(lo < hi)) return 26;
    const std::int32_t sum = lo + hi, mid = (sum + static_cast<std::int32_t>(static_cast<std::uint32_t>(sum) >> 31)) >> 1;
    std::int32_t count = 48 + merge_sort(list, spare, lo, mid) + merge_sort(list, spare, mid + 1, hi);
    std::int32_t held = 0;
    for (std::int32_t i = lo; i <= mid; ++i, ++held) std::memcpy(spare + held * 8, list + i * 8, 8);
    count += held * 8;
    std::int32_t right = mid + 1, to = lo, left = 0;
    while (right <= hi && left < held) {
        if (ldf(spare + left * 8) <= ldf(list + right * 8)) std::memcpy(list + to++ * 8, spare + left++ * 8, 8);
        else std::memmove(list + to++ * 8, list + right++ * 8, 8);
        count += 13;
    }
    for (; left < held; ++left, ++to) {
        std::memcpy(list + to * 8, spare + left * 8, 8);
        count += 7;
    }
    return count;
}

}

// 0033F1A8  void sort(void *, Record *list, int lo, int hi, Record *spare): a merge sort of the parts drawn back to
// front, by their depths (it calls itself: here the whole of it)
std::int32_t t5_sort_depth(Cpu &c) {
    const std::int32_t lo = c.r[6].sw[0], hi = c.r[7].sw[0];
    if (!(lo < hi)) return 26;
    if (lo < 0 || hi - lo > 0x4000) return -1;
    std::uint8_t *const list = span(c.r[5].w[0], static_cast<std::uint32_t>(hi + 1) * 8u);
    std::uint8_t *const spare = span(c.r[8].w[0], static_cast<std::uint32_t>(hi - lo + 1) * 8u);
    if (!list || !spare) return -1;
    return merge_sort(list, spare, lo, hi);
}

// 0031ED98  int take(Pool *p, Entry *e, long way): the entry's place in the pool for this frame (the pool's word at
// 0x416 says which frame): the one it has, or a new one written into the pool's table; 0 when the pool is full
std::int32_t t5_pool_take(Cpu &c) {
    const std::uint32_t pool = c.r[4].w[0], entry = c.r[5].w[0];
    std::uint8_t *const p = span(pool, 0x418), *const e = span(entry, 0x1C);
    if (!p || !e) return -1;
    const std::uint32_t frame = load<std::uint16_t>(p + 0x416);
    if (frame == load<std::uint32_t>(e + 0x18)) {
        c.r[2].d[0] = load<std::uint16_t>(e + 0x14);
        return 8;
    }
    const std::uint32_t used = load<std::uint16_t>(p + 0x400);
    c.r[2].d[0] = 0;
    if (used == 0x80u) return 13;
    const std::uint32_t size = load<std::uint16_t>(e + 0x12);
    if (static_cast<std::int16_t>(load<std::uint16_t>(p + 0x408)) < static_cast<std::int32_t>(size)) return 19;
    std::uint32_t at;
    const bool up = c.r[6].d[0] == 1;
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
    c.r[2].d[0] = at;
    return up ? 42 : 41;
}

// 00322288  void mark(Blocks *b): the renderer's blocks are to be made anew
std::int32_t t5_mark_blocks(Cpu &c) {
    std::uint8_t *const b = span(c.r[4].w[0], 0x50);
    if (!b) return -1;
    for (const std::uint32_t at : {0x38u, 0x04u, 0x0Cu, 0x14u, 0x28u}) store<std::uint32_t>(b + at, 1u);
    store<std::uint32_t>(b + 0x4C, load<std::uint32_t>(b + 0x4C) | 3u);
    return 11;
}

// 0033F408  void plane_y(Clip *o): the y of VF22 is the plane VF20 at the place VF21 (x, y, z, 1); the object's
// word says the plane is to be made first (the game's function at 0x33F5D0) and is told it is done
std::int32_t t5_plane_y(Cpu &c) {
    const std::uint32_t object = c.r[4].w[0];
    std::uint8_t *const o = span(object, 8);
    if (!o) return -1;
    std::int32_t count = 23;
    if (load<std::uint32_t>(o + 4) & 2u) {
        count += 3 + routed(c, 0x0033F5D0u, 0x10);
    }
    Vu0Regs &v = c.vu0;
    const float a = settled(0.0f + lane(v.vf[20], 0)), b = settled(0.0f + lane(v.vf[20], 1)), d = settled(0.0f + lane(v.vf[20], 2)), e = settled(0.0f + lane(v.vf[20], 3));
    set_lane(v.vf[1], 1, a), set_lane(v.vf[2], 1, b), set_lane(v.vf[3], 1, d), set_lane(v.vf[4], 1, e);
    float acc = settled(a * lane(v.vf[21], 0));
    acc = settled(acc + b * lane(v.vf[21], 1));
    acc = settled(acc + d * lane(v.vf[21], 2));
    set_lane(v.acc, 1, acc);
    set_lane(v.vf[22], 1, settled(acc + e * lane(v.vf[0], 3)));
    store<std::uint32_t>(o + 4, load<std::uint32_t>(o + 4) & ~4u);
    return count;
}

// 0033F470  void plane_z(Clip *o): VF23 is the matrix VF16 to VF19 at the place VF21, and its w the z of VF22
// (0x33F4D0 makes the matrix first where the object's word says so)
std::int32_t t5_plane_z(Cpu &c) {
    const std::uint32_t object = c.r[4].w[0];
    std::uint8_t *const o = span(object, 8);
    if (!o) return -1;
    std::int32_t count = 20;
    if (load<std::uint32_t>(o + 4) & 1u) {
        count += 3 + routed(c, 0x0033F4D0u, 0x10);
    }
    Vu0Regs &v = c.vu0;
    const float x = lane(v.vf[21], 0), y = lane(v.vf[21], 1), z = lane(v.vf[21], 2), w = lane(v.vf[0], 3);
    for (unsigned k = 0; k < 4; ++k) {
        float acc = settled(lane(v.vf[16], k) * x);
        acc = settled(acc + lane(v.vf[17], k) * y);
        acc = settled(acc + lane(v.vf[18], k) * z);
        set_lane(v.acc, k, acc);
        set_lane(v.vf[23], k, settled(acc + lane(v.vf[19], k) * w));
    }
    store<std::uint32_t>(o + 4, load<std::uint32_t>(o + 4) & ~8u);
    v.vf[22].w[2] = v.vf[23].w[3];
    return count;
}

namespace {

// A DMA tag for VIF1 as the renderer writes them: the tag's word, the address it names (the scratchpad's as the DMA
// wants it), and the VIF command in its last word.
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
// (a reference to `quads` quadwords at p, unpacked to where the list's count stands; the count goes on by them)
inline void put_block(std::uint32_t at, std::uint32_t p, std::uint32_t quads, std::uint32_t unpack, std::uint32_t count_at) {
    const std::uint32_t count = rd32(count_at);
    put_tag(at, 0x30000000u | quads, tag_address(p), count | unpack);
    wr32(count_at, count + quads);
}

constexpr std::uint32_t kState = 0x00400D00u, kCamera = 0x00400480u, kHeapAt = 0x00400414u;

}

// 003496D0  Tag *head(Part *, Tag *p, int *count, int flags): the tags of what a list has of its model as a whole
// (two matrices and the fog; with flag 2 the two matrices of the clipping pass), each block made anew first where
// the renderer's state says it is stale
std::int32_t t5_list_head(Cpu &c) {
    std::uint32_t p = c.r[5].w[0];
    const std::uint32_t count_at = c.r[6].w[0], flags = c.r[7].w[0];
    std::int32_t n = 105;
    // (a block whose word says it is stale: the game's function makes it)
    const auto fresh = [&](std::uint32_t mark, std::uint32_t maker) {
        if (!rd32(mark)) return;
        args(c, mark, c.r[5].w[0], c.r[6].w[0], c.r[7].w[0]);
        n += 3 + routed(c, maker, 0x40);
        wr32(mark, 0u);
    };
    fresh(kState + 0xA0u, 0x00322C70u);
    put_block(p, rd32(kState + 0xA4u), 5, 0x6C058000u, count_at);
    if (rd32(kState + 0x6Cu)) {
        // the matrix to the screen: the camera's times the world's, by the vector unit's programs
        const std::uint32_t block = rd32(kHeapAt);
        wr32(kState + 0x70u, block);
        wr32(block, 0x32u);
        args(c, kCamera, block + 8u, c.r[6].w[0], c.r[7].w[0]);
        n += routed(c, 0x003396C8u, 0x40);
        args(c, kCamera, block + 0xCu, c.r[6].w[0], c.r[7].w[0]);
        n += routed(c, 0x00339688u, 0x40);
#if defined(__wii__)
        if (std::uint8_t *const to = span(block + 0x10u, 64); to && span(kCamera + 0x100u, 64)) {
            // The programs at 0xD00 (VF12..15 pushed to VF8..11, VF28..31 to VF12..15), 0xC80 (VF24..27's rows
            // weighted by each row of VF28..31, into VF28..31) and 0xD40 (popped back): VF28..31 and VF12..15 end
            // as they were, VF8..11 as VF12..15, and the product goes to the block from where it is made.
            for (unsigned i = 0; i < 4; ++i) c.vu0.vf[8 + i] = c.vu0.vf[12 + i];
            for (unsigned i = 0; i < 4; ++i) get128(c.vu0.vf[24 + i], PS2_RAM + kCamera + 0x100u + i * 16u);
            Reg128 product[4];
            t5_mx_mul_acc(floats_of(product), floats_of(&c.vu0.vf[24]), floats_of(&c.vu0.vf[28]), floats_of(&c.vu0.acc));
            for (unsigned i = 0; i < 4; ++i) put128(to + i * 16u, product[i]);
        } else
#endif
        {
            vcallms(c, 0xD00u);
            for (unsigned i = 0; i < 4; ++i) ld128(kCamera + 0x100u + i * 16u, c.vu0.vf[24 + i]);
            vcallms(c, 0xC80u);
            for (unsigned i = 0; i < 4; ++i) st128(block + 0x10u + i * 16u, c.vu0.vf[28 + i]);
            vcallms(c, 0xD40u);
        }
        wr32(kHeapAt, block + 0x50u);
        wr32(kState + 0x6Cu, 0u);
        n += 36;
    }
    put_block(p + 0x10u, rd32(kState + 0x70u), 5, 0x6C058000u, count_at);
    fresh(kState + 0xC8u, 0x0033F658u);
    put_block(p + 0x20u, rd32(kState + 0xD0u), 3, 0x6C038000u, count_at);
    p += 0x30u;
    if (flags & 2u) {
        fresh(kState + 0x90u, 0x00322B88u);
        put_block(p, rd32(kState + 0x94u), 5, 0x6C058000u, count_at);
        fresh(kState + 0x98u, 0x00322C08u);
        put_block(p + 0x10u, rd32(kState + 0x9Cu), 5, 0x6C058000u, count_at);
        p += 0x20u;
        n += 58;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(p);
    return n;
}

// 0033F990  Tag *lights(Tag *p, int *count): the tags of the lights' blocks (their colours, the ambient, their rows;
// with the renderer's lights of kind 2 the highlight's too), each made anew first where the lights' word says so
std::int32_t t5_lights(Cpu &c) {
    constexpr std::uint32_t kLights = kState + 0x40u;
    std::uint32_t p = c.r[4].w[0];
    const std::uint32_t count_at = c.r[5].w[0];
    std::int32_t n = 95;
    const auto fresh = [&](std::uint32_t bit, std::uint32_t maker) {
        if (!(rd32(kLights + 0x10u) & bit)) return;
        const std::uint64_t a1 = c.r[5].d[0];
        c.r[4].sd[0] = static_cast<std::int32_t>(kLights);
        n += 6 + routed(c, maker, 0x30);
        c.r[5].d[0] = a1;
        wr32(kLights + 0x10u, rd32(kLights + 0x10u) & ~bit);
    };
    const auto block = [&](std::uint32_t at, std::uint32_t quads, std::uint32_t unpack, std::uint32_t elements) {
        const std::uint32_t count = rd32(count_at);
        put_tag(p, 0x30000000u | quads, tag_address(rd32(kLights + at)), count | unpack);
        wr32(count_at, count + elements);
        p += 0x10u;
    };
    fresh(0x10u, 0x003230D8u);
    fresh(8u, 0x003231F8u);
    fresh(1u, 0x00322D80u);
    block(0x14u, 6, 0x68088000u, 8);
    block(0x18u, 1, 0x68018000u, 1);
    block(0x1Cu, 6, 0x6C068000u, 6);
    if (rd32(kLights + 0xCu) == 2u) {
        fresh(4u, 0x00323368u);
        block(0x24u, 3, 0x600A8000u, 10);
        n += 28;
    }
    c.r[2].sd[0] = static_cast<std::int32_t>(p);
    return n;
}

namespace {

constexpr std::uint32_t kSlots = 0x004003C0u;

// 0x338860's work without its wait: the scratchpad buffer a list was last built in is free again. (The game waits
// there for the DMA that copies a list out of the scratchpad; here that copy is done where it is asked for.)
inline void free_buffer() {
    const std::uint32_t buffer = rd32(kSlots + 4u);
    wr32(kSlots + 8u, 0u);
    if (!buffer) return;
    for (std::uint32_t i = 0, at = 0x70000000u; i < 4; ++i, at += 0xC00u)
        if (rd32(kSlots + 0xCu + i * 4u) && at == buffer) {
            wr32(kSlots + 0xCu + i * 4u, 0u);
            break;
        }
    wr32(kSlots + 4u, 0u);
}

// A list out of the scratchpad into the frame's memory, as the game's DMA from the scratchpad copies it; where it lies then.
inline std::uint32_t to_frame(std::uint32_t buffer, std::uint32_t bytes) {
    const std::uint32_t heap = rd32(kHeapAt);
    wr32(kHeapAt, heap + bytes);
    free_buffer();
    const std::uint8_t *const from = span(buffer, bytes);
    std::uint8_t *const to = span(heap & (kRamSize - 1u), bytes);
    if (from && to && !(bytes & 15u)) [[likely]] {
        // (quadwords, two doubles each: four instructions for sixteen bytes; the library's copy is made for any
        // bytes anywhere and takes a cycle a byte of these few hundred, three hundred lists a frame. On the console the
        // whole lines it writes are made in the cache first, dcbz: the frame's memory is in MEM2, and a store into a
        // line that is not in the cache reads it from there first, ~150 cycles, to write over all of it)
#if defined(__wii__)
        const std::uintptr_t first = (reinterpret_cast<std::uintptr_t>(to) + 31u) & ~std::uintptr_t{31}, end = (reinterpret_cast<std::uintptr_t>(to) + bytes) & ~std::uintptr_t{31};
        for (std::uintptr_t line = first; line < end; line += 32u) __asm__ volatile("dcbz 0,%0" : : "r"(line) : "memory");
#endif
        for (std::uint32_t k = 0; k < bytes; k += 16) {
            double a, b;
            std::memcpy(&a, from + k, 8);
            std::memcpy(&b, from + k + 8, 8);
            std::memcpy(to + k, &a, 8);
            std::memcpy(to + k + 8, &b, 8);
        }
    } else if (from && to) {
        std::memcpy(to, from, bytes);
    } else {
        for (std::uint32_t k = 0; k < bytes; k += 4) st32((heap & 0x0FFFFFFFu) + k, ld32(buffer + k));
    }
    wr32(kSlots + 8u, 0u);
    wr32(kSlots + 4u, buffer);
    return heap;
}

}

// 00338860  void done(Slots *s): the DMA out of the scratchpad waited for, and the buffer it copied given back
std::int32_t t5_buffer_free(Cpu &c) {
    if (c.r[4].w[0] != kSlots) return -1;
    free_buffer();
    return 24;
}

// 00349A78  void link(Part *part, Texture *t, u32 *patch, Tag *end, Tag *buffer, int flags): the list built in the
// scratchpad goes to the frame's memory and into the frame: by its texture (a part drawn as it comes) or among the
// parts drawn back to front. The copy is the game's DMA from the scratchpad, done here without the DMA.
std::int32_t t5_list_link(Cpu &c) {
    const std::uint32_t part = c.r[4].w[0], texture = c.r[5].w[0], patch = c.r[6].w[0], end = c.r[7].w[0], buffer = c.r[8].w[0], flags = c.r[9].w[0];
    const std::uint32_t bytes = end - buffer, kind = rd16(part + 0x16u), flag4 = (kind & 4u) ? 1u : 0u;
    const std::uint32_t pair = rd32(part + 0xCu) + (rd32(c.r[28].w[0] - 0x3330u) << 3) + ((flags & 4u) ? 0x28u : 0x10u);
    const std::uint64_t programs = static_cast<std::uint64_t>(rd32(pair)) | (static_cast<std::uint64_t>(rd32(pair + 4u)) << 32);
    std::int32_t n = 110;
    if (!(kind & 1u)) {
        args(c, 0x00401180u, texture, patch, 0u);
        c.r[7].d[0] = programs;
        c.r[8].d[0] = flag4;
        n += routed(c, 0x00320618u, 0x60);
        to_frame(buffer, bytes);
        return n;
    }
    const std::uint32_t heap = to_frame(buffer, bytes);
    if (!(kind & 2u) && !rd32(kState + 0x68u + 0x5Cu)) {
        args(c, kState + 0x68u, texture, patch, end);
        n += routed(c, 0x00322750u, 0x60);
    }
    if (!(kind & 2u)) c.f[12] = rd32(kState + 0x68u + 84u);
    args(c, 0x00401180u, texture, heap, patch - buffer + heap);
    c.r[8].d[0] = programs;
    c.r[9].d[0] = flag4;
    n += routed(c, (kind & 2u) ? 0x00320788u : 0x00320670u, 0);
    return n;
}

// 00349FC8  void emit(Part *part, Tag *buffer, Tag *p, int count, int flags): the rest of a part's list (the shader's
// words, its lights, the material, the GS's registers with the texture's, MSCAL, the vertices, the return), then
// the list is handed on (0x349A78: copied to the frame's memory and linked in). What the game's own functions make
// of it (the lights, the texture, the depth) they make.
std::int32_t t5_part_emit(Cpu &c) {
    const std::uint32_t part = c.r[4].w[0], buffer = c.r[5].w[0], flags = c.r[8].w[0];
    std::uint32_t p = c.r[6].w[0];
    const std::uint32_t frame = c.r[29].w[0] - 0x60u, count_at = frame, patch_at = frame + 4u;
    std::int32_t n = 192;
    wr32(count_at, c.r[7].w[0]);
    const std::uint32_t shader = rd32(part + 0xCu);
    // the shader's words: its routine, 5, a byte, flag 4; two of its words and two of the renderer's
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
        put_tag(p, 0x10000002u, 0u, count | 0x6C028000u);
        wr32(count_at, count + 2u);
    }
    p += 0x30u;
    if (const std::uint32_t lights = rd32(shader + 0xCu)) {
        args(c, p, count_at, 0u, shader);
        c.r[8].sd[0] = static_cast<std::int32_t>(flags);
        c.r[9].d[0] = 5;
        c.r[10].sd[0] = static_cast<std::int32_t>(shader);
        if (lights == 0x0033F990u) {
            // (the commonest: host code too)
            const std::uint64_t sp = c.r[29].d[0];
            c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x60u);
            n += t5_lights(c);
            c.r[29].d[0] = sp;
        } else {
            n += routed(c, lights, 0x60);
        }
        p = c.r[2].w[0];
    }
    put_block(p, rd32(part + 8u), 3, 0x68048000u, count_at);
    wr32(count_at, rd32(count_at) + 1u);  // (four elements in three quadwords)
    p += 0x10u;
    if (rd8(part + 0x1Cu)) {
        args(c, part, p, count_at, c.r[7].w[0]);
        n += 4 + routed(c, 0x0034AE10u, 0x60);
        p = c.r[2].w[0];
    }
    // (the PRIM the list sets: blended for a part that is)
    {
        const std::uint32_t prim = rd32(kState + 0xD4u);
        wr32(kState + 0xD4u, (rd16(part + 0x16u) & 1u) ? prim | 0x40u : prim & ~0x40u);
    }
    std::uint32_t texture;
    if (rd16(part + 0x16u) & 0x8000u) {
        texture = rd32(part);
    } else {
        // (the texture by its number: the game's table of them)
        n += 12 + routed(c, 0x00322190u, 0x60);
        const std::uint32_t table = c.r[2].w[0], entry = rd32(table) + 0x80u;
        args(c, table + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), rd32(part), patch_at, table);
        n += routed(c, rd32(entry + 4u), 0x60);
        texture = rd32(patch_at);
    }
    if (rd16(part + 0x16u) & 4u) {
        args(c, part, p, count_at, texture);
        c.r[8].sd[0] = static_cast<std::int32_t>(patch_at);
        n += 6 + routed(c, 0x0034AE98u, 0x60);
        p = c.r[2].w[0];
    } else {
        // the registers: six of the part's own, then PRIM, the depth and (written in later) the texture's TEX0
        const std::uint32_t count = rd32(count_at);
        put_tag(p, 0x30000003u, tag_address(rd32(part + 4u)), count | 0x64098000u);
        const std::uint32_t tail = p + 0x10u;
        put_tag(tail, 0x10000001u, 0u, 0u);
        const std::uint32_t entry = rd32(texture + 0x2Cu) + 0x20u;
        args(c, texture + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), p, count_at, texture);
        n += routed(c, rd32(entry + 4u), 0x60);
        std::uint32_t prim = rd32(kState + 0xD4u);
        if (c.r[2].d[0]) prim &= ~0x10u;
        wr32(tail + 8u, prim);
        if (!rd32(kState + 0x68u + 0x5Cu)) {
            args(c, kState + 0x68u, p, count_at, texture);
            n += 3 + routed(c, 0x00322750u, 0x60);
        }
        const std::uint32_t depth = rd32(kState + 0x68u + 88u);
        c.f[0] = depth;
        wr32(tail + 16u, depth);
        wr32(patch_at, p + 0x28u);
        p += 0x30u;
    }
    put_tag(p, 0x10000000u, 0u, 0x14000025u);
    put_tag(p + 0x10u, 0x30000000u | rd16(part + 0x14u), tag_address(rd32(part + 0x10u)), 0u);
    put_tag(p + 0x20u, 0x60000000u, 0u, 0u);
    args(c, part, texture, rd32(patch_at), p + 0x30u);
    c.r[8].sd[0] = static_cast<std::int32_t>(buffer);
    c.r[9].sd[0] = static_cast<std::int32_t>(flags);
    {
        // (the link, 0x349A78: host code too)
        const std::uint64_t sp = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x60u);
        n += t5_list_link(c);
        c.r[29].d[0] = sp;
    }
    return n;
}

namespace {

// What the two tests of a group share: its ball into VF21 and the renderer's state, the planes' word marked.
inline void ball_of(Cpu &c, std::uint32_t group) {
    for (unsigned k = 0; k < 4; ++k) c.vu0.vf[21].w[k] = rd32(group + 8u + k * 4u);
    // (the ball went through v0 as a quadword: its upper half stays there)
    c.r[2].w[2] = c.vu0.vf[21].w[2];
    c.r[2].w[3] = c.vu0.vf[21].w[3];
    const std::uint32_t radius = rd32(group + 4u);
    c.f[0] = radius;
    wr32(kState + 0xB8u, radius);
    wr32(kState + 0xC4u, 0u);
    wr32(kState + 0xB4u, rd32(kState + 0xB4u) | 0xCu);
}
// The ball against the clip planes (the vector unit's CLIP and its flags, as the game asks them): 1 for a ball that
// reaches into the view.
inline std::uint32_t ball_seen(Cpu &c, std::int32_t &n) {
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x10u);
    c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0xB0u);
    n += 3 + t5_plane_y(c);
    vu::clip(c.vu0, 22u, 21u);
    std::uint32_t seen = 0;
    n += 9;
    if (!(cfc2(c, 18u) & 8u)) {
        if (rd32(kState + 0xB4u) & 8u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0xB0u);
            n += 3 + t5_plane_z(c);
        }
        vu::clip(c.vu0, 23u, 21u);
        vu::clip(c.vu0, 22u, 21u);
        seen = (cfc2(c, 18u) & 0xAA8u) ? 0u : 1u;
        n += 15;
    }
    c.r[29].d[0] = sp;
    return seen;
}

}

// 003490D8  int seen(Group *g): whether a group of a model no bone moves reaches into the view
std::int32_t t5_group_seen(Cpu &c) {
    const std::uint32_t group = c.r[4].w[0];
    if (rd8(group) & 1u) {
        c.r[2].d[0] = 0;
        return 14;
    }
    ball_of(c, group);
    std::int32_t n = 34;
    c.r[2].d[0] = rd32(kState + 0xB0u) ? ball_seen(c, n) : 1u;
    return n;
}

// 003492D0  int seen(Group *g): the same for a group of a model bones move (tested only where the group says so)
std::int32_t t5_bone_group_seen(Cpu &c) {
    const std::uint32_t group = c.r[4].w[0];
    if (rd8(group) & 1u) {
        c.r[2].d[0] = 0;
        return 13;
    }
    ball_of(c, group);
    std::int32_t n = 33;
    c.r[2].d[0] = (rd8(group) & 0x10u) && rd32(kState + 0xB0u) ? ball_seen(c, n) : 1u;
    return n;
}

namespace {

// 0x3490B0 to 0x340530: a part's bones into its list (the routine's word, how many, their matrices) behind p; the
// list's place after them. A shader without the routine takes none.
inline std::uint32_t bones_list(Cpu &c, std::uint32_t part, std::uint32_t p, std::uint32_t count_at, std::uint32_t bones, std::int32_t &n) {
    n += 20;
    if (!rd32(rd32(part + 0xCu) + 8u)) return p;
    wr32(p + 0x10u, 0x1CCu);
    args(c, p + 0x20u, bones, part + 0x1Eu, bones);
    n += 45 + t5_gather(c);
    const std::uint32_t matrices = c.r[2].w[0], quads = matrices * 4u + 1u, count = rd32(count_at);
    wr32(p + 0x14u, matrices);
    put_tag(p, 0x10000000u | quads, 0u, count | (quads << 16) | 0x6C008000u);
    wr32(count_at, count + quads);
    return p + 0x20u + matrices * 64u;
}

// ---- a part as a record (tekken5_direct.hpp) ---------------------------------------------------------------------
// Whether a part's list would be one a record can stand for, as far as the part says.
inline bool direct_fits(std::uint32_t part, std::uint32_t flags) {
    unsigned why = 0;
    (void)flags;
    if (rd16(part + 0x16u) & 4u) why = 2;
    else if (rd32(kState + 0xE4u)) why = 5;
    if (why) ++t5::g_direct_counts[why];
    return why == 0;
}

// The blocks a part's list has between its fixed ones, as its makers' tags name them: the usual lights' three, and
// what any other maker put (DirectMore: where, how many elements of how many words; a count tag's data is in the
// buffer still).
struct DirectMore {
    std::uint32_t colours = 0, ambient = 0, rows = 0;
    std::uint32_t clip[2] = {0, 0};  // (the clipping pass's two matrices, for a part it may cut)
    std::uint32_t lights = 0, extra = 0, quads = 0;  // (how many blocks behind the lights' place, behind the material; their quadwords)
    struct Block {
        std::uint32_t address, form, bytes;  // (bytes: of data in the buffer at `address`, else 0)
    } block[t5::kDirectMost];
};
// The tags a maker put from `from` to `to` (the buffer's spare room), taken as blocks: references to main memory
// and counts with their data behind them, each a whole UNPACK of 32-bit words to where the list stands. False: a
// tag of another form.
inline bool direct_tags(std::uint32_t from, std::uint32_t to, DirectMore &m, std::uint32_t &blocks) {
    for (std::uint32_t at = from; at < to;) {
        const std::uint32_t tag = rd32(at), address = rd32(at + 4u), command = rd32(at + 12u);
        const std::uint32_t id = tag >> 28, quads = tag & 0xFFFFu, num = (command >> 16) & 0xFFu;
        std::uint32_t lanes;
        switch (command >> 24) {
        case 0x6C: lanes = 4; break;
        case 0x68: lanes = 3; break;
        case 0x64: lanes = 2; break;
        default: return false;
        }
        if ((id != 1 && id != 3) || (tag >> 16) != (id << 12) || rd32(at + 8u) != 0 || !(command & 0x8000u) || !num || num * lanes > quads * 4u) return false;
        if (m.lights + m.extra == t5::kDirectMost) return false;
        DirectMore::Block &b = m.block[m.lights + m.extra];
        b.form = num | (lanes << 8);
        if (id == 3) {
            if (address & 0x80000000u) return false;
            b.address = address;
            b.bytes = 0;
            at += 0x10u;
        } else {
            b.address = at + 0x10u;
            b.bytes = quads * 16u;
            at += 0x10u + quads * 16u;
        }
        ++blocks;
        m.quads += num;
    }
    return true;
}

// The makers of a part's blocks called as part_list calls them (the head's, the lights', the extra's), for the
// blocks they make anew and for what they would put into the list: their tags go to the buffer's spare room, which
// nothing sends anywhere. False: tags a record cannot stand for (the part gets the game's list, whose makers are
// then called again). On entry the stack pointer is part_list's frame.
bool direct_blocks(Cpu &c, std::uint32_t part, std::uint32_t flags, std::uint32_t buffer, std::uint32_t count_at, DirectMore &m, std::int32_t &n) {
    constexpr std::uint32_t kSpare = 0xA00u, kSpareExtra = 0xB80u;
    const std::uint32_t shader = rd32(part + 0xCu), frame = c.r[29].w[0] - 0x60u, emit_count_at = frame;
    args(c, part, buffer + kSpare, count_at, flags);
    n += t5_list_head(c);
    if (flags & 2u) {
        m.clip[0] = rd32(kState + 0x94u);
        m.clip[1] = rd32(kState + 0x9Cu);
        m.quads += 10u;
    }
    if (const std::uint32_t lights = rd32(shader + 0xCu)) {
        wr32(emit_count_at, 0u);
        args(c, buffer + kSpare, emit_count_at, 0u, shader);
        c.r[8].sd[0] = static_cast<std::int32_t>(flags);
        c.r[9].d[0] = 5;
        c.r[10].sd[0] = static_cast<std::int32_t>(shader);
        if (lights == 0x0033F990u && rd32(kState + 0x4Cu) != 2u) {
            // (the usual three: no need to read their tags)
            const std::uint64_t sp = c.r[29].d[0];
            c.r[29].sd[0] = static_cast<std::int32_t>(frame);
            n += t5_lights(c);
            c.r[29].d[0] = sp;
            m.colours = rd32(kState + 0x54u);
            m.ambient = rd32(kState + 0x58u);
            m.rows = rd32(kState + 0x5Cu);
        } else {
            if (lights == 0x0033F990u) {
                const std::uint64_t sp = c.r[29].d[0];
                c.r[29].sd[0] = static_cast<std::int32_t>(frame);
                n += t5_lights(c);
                c.r[29].d[0] = sp;
            } else {
                n += routed(c, lights, 0x60);
            }
            const std::uint32_t end = c.r[2].w[0];
            if (end < buffer + kSpare || end > buffer + kSpareExtra || !direct_tags(buffer + kSpare, end, m, m.lights)) {
                ++t5::g_direct_counts[4];
                return false;
            }
        }
    }
    if (rd8(part + 0x1Cu)) {
        wr32(emit_count_at, 0u);
        args(c, part, buffer + kSpareExtra, emit_count_at, 0u);
        n += 4 + routed(c, 0x0034AE10u, 0x60);
        const std::uint32_t end = c.r[2].w[0];
        if (end < buffer + kSpareExtra || end > buffer + 0xC00u || !direct_tags(buffer + kSpareExtra, end, m, m.extra)) {
            ++t5::g_direct_counts[3];
            return false;
        }
    }
    return true;
}

// part_list's work for such a part after direct_blocks: the bones gathered, the texture found, the depth, the link
// into the frame, as t5_part_emit does them, but of the list itself only the record is written. `gather`: the part
// takes bones.
std::int32_t direct_list(Cpu &c, std::uint32_t part, std::uint32_t flags, std::uint32_t bones, std::uint32_t buffer, bool gather, const DirectMore &m) {
    const std::uint32_t shader = rd32(part + 0xCu);
    const std::uint32_t frame = c.r[29].w[0] - 0x60u, emit_count_at = frame, patch_at = frame + 4u;
    std::int32_t n = 150;
    // the blocks more, and the data of those that lie in the buffer's spare room
    const std::uint32_t more = m.lights + m.extra;
    std::uint32_t end = buffer + t5::kDirectMore + ((more * 8u + 15u) & ~15u);
    for (std::uint32_t k = 0; k < more; ++k) {
        const DirectMore::Block &b = m.block[k];
        std::uint32_t address = b.address;
        if (b.bytes) {
            for (std::uint32_t i = 0; i < b.bytes; i += 4u) wr32(end + i, rd32(b.address + i));
            address = 0x80000000u | (end - buffer);
            end += b.bytes;
        }
        wr32(buffer + t5::kDirectMore + k * 8u, address);
        wr32(buffer + t5::kDirectMore + k * 8u + 4u, b.form);
    }
    std::uint32_t matrices = 0, bones_at = 0;
    if (gather && rd32(shader + 8u)) {
        bones_at = end - buffer;
        // (a model whose bones were found moved between a record and its drawing: gathered, tekken5_direct.hpp)
        const int how = (bones & 0x70000000u) == 0x70000000u || (bones & 15u) || t5::bones_moved(bones) ? 0 : t5::direct_bones();
        if (how) {
            // the bones' numbers (as 0x3405D8 reads them: until 0xFF, ten at most), not their matrices; and the word
            // of what the bones hold now
            std::uint32_t numbers[3] = {~0u, ~0u, ~0u}, held = 0;
            for (; matrices < 10u; ++matrices) {
                const std::uint32_t number = rd8(part + 0x1Eu + matrices);
                if (number == 0xFFu) break;
                numbers[matrices >> 2] = (numbers[matrices >> 2] & ~(0xFFu << ((matrices & 3u) * 8u))) | (number << ((matrices & 3u) * 8u));
                const std::uint32_t bone = (bones + (number << 6)) & ~15u;
                held = t5::bones_word(held, rd32(bone), rd32(bone + 20u), rd32(bone + 48u), rd32(bone + 52u), rd32(bone + 56u));
            }
            wr32(end, 0x1CCu);
            wr32(end + 4u, matrices);
            wr32(end + 8u, bones);
            wr32(end + 12u, held);
            wr32(end + 0x10u, numbers[0]);
            wr32(end + 0x14u, numbers[1]);
            wr32(end + 0x18u, numbers[2]);
            wr32(end + 0x1Cu, 0u);
            end += 0x20u;
            n += 40;
        }
        if (how != 1) {
            const std::uint32_t at = end;
            args(c, at + (how ? 0u : 0x10u), bones, part + 0x1Eu, bones);
            n += 65 + t5_gather(c);
            if (!how) {
                matrices = c.r[2].w[0];
                wr32(at, 0x1CCu);
                wr32(at + 4u, matrices);
                wr32(at + 8u, 0u);
                wr32(at + 12u, 0u);
                end += 0x10u;
            }
            end += matrices * 64u;
        }
    }
    // (the PRIM the list sets: blended for a part that is)
    {
        const std::uint32_t prim = rd32(kState + 0xD4u);
        wr32(kState + 0xD4u, (rd16(part + 0x16u) & 1u) ? prim | 0x40u : prim & ~0x40u);
    }
    std::uint32_t texture;
    if (rd16(part + 0x16u) & 0x8000u) {
        texture = rd32(part);
    } else {
        n += 12 + routed(c, 0x00322190u, 0x60);
        const std::uint32_t table = c.r[2].w[0], entry = rd32(table) + 0x80u;
        args(c, table + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), rd32(part), patch_at, table);
        n += routed(c, rd32(entry + 4u), 0x60);
        texture = rd32(patch_at);
    }
    // The registers' last three, where a list has them behind the tag of the part's six: the texture's function is
    // shown that tag as the game shows it (and the count the list would stand at), and is expected to leave both alone.
    const std::uint32_t p = buffer + 0x40u, tail = p + 0x10u, registers = rd32(part + 4u);
    const std::uint32_t count = 19u + (m.colours ? 15u : 0u) + m.quads + (matrices ? matrices * 4u + 1u : 0u);
    wr32(emit_count_at, count);
    put_tag(p, 0x30000003u, tag_address(registers), count | 0x64098000u);
    put_tag(tail, 0x10000001u, 0u, 0u);
    wr32(tail + 20u, 0u);
    {
        const std::uint32_t entry = rd32(texture + 0x2Cu) + 0x20u;
        args(c, texture + static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(entry)))), p, emit_count_at, texture);
        n += routed(c, rd32(entry + 4u), 0x60);
    }
    std::uint32_t prim = rd32(kState + 0xD4u);
    if (c.r[2].d[0]) prim &= ~0x10u;
    if (rd32(emit_count_at) != count || rd32(p) != 0x30000003u || rd32(p + 0xCu) != (count | 0x64098000u) || rd32(tail) != 0x10000001u) ++t5::g_direct_counts[7];
    wr32(tail + 8u, prim);
    wr32(tail + 12u, 0u);
    if (!rd32(kState + 0x68u + 0x5Cu)) {
        args(c, kState + 0x68u, p, emit_count_at, texture);
        n += 3 + routed(c, 0x00322750u, 0x60);
    }
    const std::uint32_t depth = rd32(kState + 0x68u + 88u);
    c.f[0] = depth;
    wr32(tail + 16u, depth);
    wr32(patch_at, p + 0x28u);
    // the record
    wr32(buffer, 0x60000000u);
    wr32(buffer + 4u, 0u);
    wr32(buffer + 8u, t5::kDirectMagic);
    wr32(buffer + 12u, 0u);
    wr32(buffer + t5::kDirectView, rd32(kState + 0xA4u));
    wr32(buffer + t5::kDirectMatrix, rd32(kState + 0x70u));
    wr32(buffer + t5::kDirectFog, rd32(kState + 0xD0u));
    wr32(buffer + t5::kDirectColours, m.colours);
    wr32(buffer + t5::kDirectAmbient, m.ambient);
    wr32(buffer + t5::kDirectRows, m.rows);
    wr32(buffer + t5::kDirectMaterial, rd32(part + 8u));
    wr32(buffer + t5::kDirectRegisters, registers);
    wr32(buffer + t5::kDirectStream, rd32(part + 0x10u));
    wr32(buffer + t5::kDirectQuads, rd16(part + 0x14u) | (matrices << 16) | ((bones_at >> 4) << 24));
    wr32(buffer + t5::kDirectShader, rd16(shader + 4u) | (rd16(shader + 2u) << 16));
    wr32(buffer + t5::kDirectFirst, rd32(shader + 8u));
    wr32(buffer + t5::kDirectMask, rd32(kState + 0xE4u));
    wr32(buffer + t5::kDirectDepthBits, rd32(kState + 0xE0u));
    wr32(buffer + t5::kDirectBits, rd8(shader + 1u) | ((flags & 4u) << 8) | (m.lights << 16) | (m.extra << 24));
    wr32(buffer + t5::kDirectClip, m.clip[0]);
    wr32(buffer + t5::kDirectClip + 4u, m.clip[1]);
    wr32(buffer + 0x54u, 0u);
    ++t5::g_direct_counts[0];
    // the link (0x349A78), as t5_part_emit ends
    args(c, part, texture, rd32(patch_at), end);
    c.r[8].sd[0] = static_cast<std::int32_t>(buffer);
    c.r[9].sd[0] = static_cast<std::int32_t>(flags);
    {
        const std::uint64_t sp = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(frame);
        n += t5_list_link(c);
        c.r[29].d[0] = sp;
    }
    return n;
}

// 0x345C60 and 0x3465D0: one part of a model into a list of its own, built in a free buffer of the scratchpad.
// `near_at`, `far_at`: where the two alphas lie (from the global pointer) below which a part is left out, or goes
// the way of the parts that fade.
std::int32_t part_list(Cpu &c, std::uint32_t frame_bytes, std::int32_t near_at, std::int32_t far_at, bool skinned) {
    const phase::Scope phase_scope(phase::kEmit);
    const std::uint32_t part = c.r[4].w[0], flags = c.r[5].w[0], bones = c.r[6].w[0], gp = c.r[28].w[0];
    const std::uint64_t sp = c.r[29].d[0];
    const std::uint32_t count_at = c.r[29].w[0] - frame_bytes;
    const bool own_alpha = rd8(part + 0x1Eu) == 0xFFu;
    const std::uint32_t alpha_bits = own_alpha ? rd32(part + 0x20u) : 0x3F800000u;
    const float alpha = float_of(alpha_bits);
    c.f[0] = rd32(gp + static_cast<std::uint32_t>(near_at));
    const bool left_out = alpha < float_of(rd32(gp + static_cast<std::uint32_t>(near_at)));
    fpu_compare(c, left_out);
    if (left_out) return 22;
    std::uint32_t buffer = 0;
    for (std::uint32_t i = 0; i < 4; ++i)
        if (!rd32(kSlots + 0xCu + i * 4u)) {
            wr32(kSlots + 0xCu + i * 4u, 1u);
            buffer = 0x70000000u + i * 0xC00u;
            break;
        }
    std::int32_t n = 60;
    c.r[29].sd[0] = static_cast<std::int32_t>(count_at);
    wr32(count_at, 0u);
    if (t5::direct_on()) {
        if (alpha < float_of(rd32(gp + static_cast<std::uint32_t>(far_at)))) {
            ++t5::g_direct_counts[6];
        } else if (direct_fits(part, flags)) {
            DirectMore more;
            if (direct_blocks(c, part, flags, buffer, count_at, more, n)) {
                c.f[0] = rd32(gp + static_cast<std::uint32_t>(far_at));
                fpu_compare(c, false);
                n += direct_list(c, part, flags, bones, buffer, skinned && !own_alpha, more);
                c.r[29].d[0] = sp;
                return n;
            }
            // (the game's list after all: from its start)
            wr32(count_at, 0u);
        }
    }
    args(c, part, buffer, count_at, flags);
    n += t5_list_head(c);
    std::uint32_t p = c.r[2].w[0];
    if (skinned && !own_alpha) p = bones_list(c, part, p, count_at, bones, n);
    c.f[0] = rd32(gp + static_cast<std::uint32_t>(far_at));
    args(c, part, buffer, p, rd32(count_at));
    c.r[8].sd[0] = static_cast<std::int32_t>(flags);
    const bool fades = alpha < float_of(rd32(gp + static_cast<std::uint32_t>(far_at)));
    fpu_compare(c, fades);
    if (fades) {
        // (a part that fades: the game's own way, 0x347380 and 0x34A3A0)
        c.f[12] = alpha_bits;
        c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0x1F4u);
        n += routed(c, 0x00347380u, 0);
        args(c, part, buffer, p, rd32(count_at));
        c.r[8].sd[0] = static_cast<std::int32_t>(flags);
        n += routed(c, 0x0034A3A0u, 0);
    } else {
        n += t5_part_emit(c);
    }
    c.r[29].d[0] = sp;
    return n;
}

}

// 00345C60  void part(Part *p, int flags): a part of a model no bone moves
std::int32_t t5_part(Cpu &c) { return part_list(c, 0x40, -27016, -27012, false); }
// 003465D0  void part(Part *p, int flags, Matrix *bones): a part of a model bones move
std::int32_t t5_bone_part(Cpu &c) { return part_list(c, 0x50, -27008, -27004, true); }

// 003491D8, 003493E0  int flags(Group *g): what a part of the group is drawn with: 2 where the group's ball reaches
// over the planes the clipping pass cuts at (asked only where the group or the renderer says so), 4 for the
// group's or the renderer's own flag
std::int32_t t5_part_flags(Cpu &c) {
    const std::uint32_t group = c.r[4].w[0];
    std::uint32_t kind = rd8(group), flags = 0;
    std::int32_t n = 24;
    if ((kind & 2u) || rd32(kState + 0xDCu)) {
        const std::uint64_t sp = c.r[29].d[0];
        c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x20u);
        if (rd32(kState + 0xB4u) & 4u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0xB0u);
            n += 3 + t5_plane_y(c);
        }
        if (rd32(kState + 0xB4u) & 8u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0xB0u);
            n += 3 + t5_plane_z(c);
        }
        c.r[29].d[0] = sp;
        vu::clip(c.vu0, 23u, 21u);
        vu::clip(c.vu0, 22u, 21u);
        if ((cfc2(c, 18u) & 0x554u) != 0x554u) flags = 2u;
        kind = rd8(group);
        n += 22;
    }
    if ((kind & 4u) || rd32(kState + 0xD8u)) flags |= 4u;
    c.r[2].d[0] = flags;
    return n;
}

namespace {

// (0x349010: the place behind a group's parts)
inline std::uint32_t parts_end(std::uint32_t group) { return group + 0x18u + rd16(group + 2u) * 0x28u; }

}

// 00345DA0  Group *group(Group *g): the parts of a group of a model no bone moves, if the group is seen; the
// place behind it
std::int32_t t5_group(Cpu &c) {
    const std::uint32_t group = c.r[4].w[0];
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x30u);
    std::int32_t n = 20 + t5_group_seen(c);
    std::uint32_t at = parts_end(group);
    if (c.r[2].w[0]) {
        const std::uint32_t parts = rd16(group + 2u);
        at = group + 0x18u;
        for (std::uint32_t i = 0; i < parts; ++i, at += 0x28u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(group);
            n += 9 + t5_part_flags(c);
            args(c, at, c.r[2].w[0], 0u, 0u);
            n += t5_part(c);
        }
    } else {
        n += 8 + static_cast<std::int32_t>(rd16(group + 2u)) * 6;
    }
    c.r[29].d[0] = sp;
    c.r[2].sd[0] = static_cast<std::int32_t>(at);
    return n;
}

// 00346740  Group *group(Group *g, Matrix *bones): the same for a model bones move, under the group's bone
std::int32_t t5_bone_group(Cpu &c) {
    const std::uint32_t group = c.r[4].w[0], bones = c.r[5].w[0];
    const std::uint64_t sp = c.r[29].d[0];
    const std::uint32_t save = c.r[29].w[0] - 0x80u;
    if ((save & 15u) || (bones & 15u) || !span(save, 0x44) || !span(bones, 64)) return -1;
    c.r[29].sd[0] = static_cast<std::int32_t>(save);
    const std::uint32_t bone = rd8(group + 1u);
    args(c, save, bone == 0xFFu ? 0u : bones + (bone << 6), 0u, 0u);
    std::int32_t n = 30 + t5_matrix_push(c);
    c.r[4].sd[0] = static_cast<std::int32_t>(group);
    n += t5_bone_group_seen(c);
    std::uint32_t at = parts_end(group);
    if (c.r[2].w[0]) {
        if (rd8(group) & 0x20u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(kState + 0x68u);
            n += routed(c, 0x00322750u, 0);
            c.r[4].sd[0] = static_cast<std::int32_t>(save);
            n += t5_matrix_pop(c);
        }
        const std::uint32_t parts = rd16(group + 2u);
        at = group + 0x18u;
        for (std::uint32_t i = 0; i < parts; ++i, at += 0x28u) {
            c.r[4].sd[0] = static_cast<std::int32_t>(group);
            n += 10 + t5_part_flags(c);
            args(c, at, c.r[2].w[0], bones, 0u);
            n += t5_bone_part(c);
        }
    } else {
        n += 10 + static_cast<std::int32_t>(rd16(group + 2u)) * 6;
    }
    c.r[4].sd[0] = static_cast<std::int32_t>(save);
    n += 12 + t5_matrix_pop(c);
    c.r[29].d[0] = sp;
    c.r[2].sd[0] = static_cast<std::int32_t>(at);
    return n;
}

namespace {

// The end of a model's drawing (0x345E40, 0x346848): one user of the scratchpad's buffers fewer, and with the last
// the buffer the last list was built in is free.
inline void users_done() {
    const std::int32_t users = static_cast<std::int32_t>(rd32(kSlots)) - 1;
    wr32(kSlots, static_cast<std::uint32_t>(users));
    if (users <= 0) free_buffer();
}

}

// 00345E40  void object(Model *m): a model no bone moves: the world matrix noted where it changed, the model's ball
// against the view (the game's function at 0x345F60), then its groups
std::int32_t t5_object(Cpu &c) {
    const phase::Scope phase_scope(phase::kObjects);
    const std::uint32_t model = c.r[4].w[0];
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x30u);
    std::int32_t n = 40 + (world_changed(c) ? 17 : 0);
    c.r[4].sd[0] = static_cast<std::int32_t>(model);
    n += routed(c, 0x00345F60u, 0);
    if (c.r[2].d[0]) {
        wr32(kSlots, rd32(kSlots) + 1u);
        const std::uint32_t groups = rd16(model + 0xAu);
        std::uint32_t at = model + 0x20u;
        for (std::uint32_t i = 0; i < groups; ++i) {
            c.r[4].sd[0] = static_cast<std::int32_t>(at);
            n += 6 + t5_group(c);
            at = c.r[2].w[0];
        }
        users_done();
        n += 12;
    }
    c.r[29].d[0] = sp;
    return n;
}

// 00346848  void object(Model *m, Matrix *bones): a model bones move
std::int32_t t5_bone_object(Cpu &c) {
    const phase::Scope phase_scope(phase::kObjects);
    const std::uint32_t model = c.r[4].w[0], bones = c.r[5].w[0];
    if ((c.r[29].w[0] & 15u) || (bones & 15u) || !span(bones, 64) || !span(c.r[29].w[0] - 0x100u, 0x100)) return -1;
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x30u);
    std::int32_t n = 50 + (world_changed(c) ? 17 : 0);
    wr32(kSlots, rd32(kSlots) + 1u);
    const std::uint32_t groups = rd16(model + 0xAu);
    std::uint32_t at = model + 0x20u;
    for (std::uint32_t i = 0; i < groups; ++i) {
        args(c, at, bones, 0u, 0u);
        const std::int32_t took = t5_bone_group(c);
        if (took < 0) {
            // (a group the host code does not take, which its own tests above should have ruled out: the game's)
            args(c, at, bones, 0u, 0u);
            n += routed(c, 0x00346740u, 0);
        } else {
            n += 6 + took;
        }
        at = c.r[2].w[0];
    }
    users_done();
    c.r[29].d[0] = sp;
    return n;
}

// ---- the fight's own arithmetic ----------------------------------------------------------------------------------------------

// 002DD030  float angle(Table *, float y, float x): see angle_of
std::int32_t t5_angle(Cpu &c) {
    float out;
    if (!angle_of(c, c.f[12].v, c.f[13].v, out)) return -1;
    c.f[0].v = out;
    return 33;
}

// 00207A50  int crosses(const Vector *from, const Vector *to, const Wall *wall): whether the way from one place to
// another, seen from above, goes through a wall (four corners and its normal, 0x50 bytes). The game's function and
// the five it calls keep everything in their frames: here it is values, and nothing of the memory is written.
// (The one way that is not taken here: a way that runs along the wall after all, 0x2058E8.)
std::int32_t t5_wall_crossed(Cpu &c) {
    const std::uint8_t *const from = span(c.r[4].w[0] & ~15u, 16), *const to = span(c.r[5].w[0] & ~15u, 16), *const wall = span(c.r[6].w[0] & ~15u, 0x50);
    if (!from || !to || !wall || (c.r[29].w[0] & 15u)) return -1;
    const std::uint32_t gp = c.r[28].w[0];
    Vec a = vec_at(from), b = vec_at(to);
    a.y = 100.0f;
    b.y = 100.0f;
    const Vec corner = vec_at(wall);
    Vec normal = vec_at(wall + 0x40);
    normal.x = -normal.x;
    normal.z = -normal.z;
    normal.y = 0.0f;
    normal.w = 1.0f;
    normal = unit(c, normal);
    Vec v = minus(corner, a);
    v.y = 0.0f;
    const float side_a = dot(normal, v);
    v = minus(corner, b);
    v.y = 0.0f;
    const float side_b = dot(normal, v);
    c.r[2].d[0] = 0;
    // (`to` went through v0 as a quadword: its upper half stays there)
    c.r[2].w[2] = load<std::uint32_t>(to + 8);
    c.r[2].w[3] = load<std::uint32_t>(to + 12);
    // (both ends on one side of it)
    if (!le(settled(side_a * side_b), 0.0f)) return 128;
    Vec way = minus(b, a);
    way.w = 1.0f;
    way = unit(c, way);
    if (eq(dot(normal, way), 0.0f)) return 170;
    // 0x205B98: where the way meets the wall's plane
    Vec along = minus(b, a);
    normal = unit(c, normal);
    along = unit(c, along);
    const float at_wall = -dot(normal, corner), at_b = dot(normal, b), step = dot(normal, along);
    if (eq(step, 0.0f)) return -1;
    const float t = quotient(c, -settled(at_b + at_wall), step);
    const Vec meet = {settled(settled(t * along.x) + b.x), settled(settled(t * along.y) + b.y), settled(settled(t * along.z) + b.z), 1.0f};
    // 0x2059D8: the wall and that place turned so that the wall lies along x; the place between the wall's ends
    float angle;
    if (!angle_of(c, normal.z, normal.x, angle)) return -1;
    float turn = settled(angle - from_bits(rd32(gp - 31968u)));
    if (lt(from_bits(rd32(gp - 31964u)), turn)) turn = settled(turn - from_bits(rd32(gp - 31960u)));
    else if (lt(turn, from_bits(rd32(gp - 31956u)))) turn = settled(turn + from_bits(rd32(gp - 31952u)));
    float sine, cosine;
    sine_cosine(c, turn, sine, cosine);
    // (the matrix's columns: (cosine, 0, -sine, 0), (0, 1, 0, 0), (sine, 0, cosine, 0), (0, 0, 0, 1); a product's x and y)
    const auto turned_x = [&](const Vec &p) {
        float acc = settled(cosine * p.x);
        acc = settled(acc + 0.0f * p.y);
        acc = settled(acc + sine * p.z);
        return settled(acc + 0.0f * p.w);
    };
    const auto turned_y = [&](const Vec &p) {
        float acc = settled(0.0f * p.x);
        acc = settled(acc + 1.0f * p.y);
        acc = settled(acc + 0.0f * p.z);
        return settled(acc + 0.0f * p.w);
    };
    std::uint32_t least_x = rd32(0x00152104u), most_x = rd32(0x00152108u), least_y = least_x, most_y = most_x;
    for (std::uint32_t i = 0; i < 4; ++i) {
        const Vec p = vec_at(wall + i * 16u);
        const std::uint32_t x = bits_of(turned_x(p)), y = bits_of(turned_y(p));
        least_x = fp::min(x, least_x);
        most_x = fp::max(x, most_x);
        least_y = fp::min(y, least_y);
        most_y = fp::max(y, most_y);
    }
    const float height = settled(from_bits(most_y) - from_bits(least_y)), x = turned_x(meet);
    c.r[2].d[0] = le(50.0f, height) && le(from_bits(least_x), x) && le(x, from_bits(most_x)) ? 1u : 0u;
    return 563;
}

}
