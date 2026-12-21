// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the fighters' move lists, written for the host (ps2/ee_native.hpp). The list is
// tekken5_ee_moves.txt.
//
// A move list (a fighter's current move: fighter +0xC4 -> +0x14) is an array of 24-byte entries:
//   +0x00 u16 kind: below 0x8000 a button / direction command (bits 0..10 buttons, 0x7800 how the buttons count);
//             0x8000 the end; 0x8001..0x8004 a charge or tap pattern read from the input history; 0x8005 a jump into
//             a shared list (entry +0x08 its index in fighter +0x54 -> +0x1B0, 24 bytes each), 0x8006 the jump's
//             return; above 0x8006 a motion (a sequence of steps in fighter +0x54 -> +0x1E8, 8 bytes each, index
//             kind - 0x8007: +0 u16 the frames it may take, +2 u16 the number of steps, +4 the steps, 4 bytes each:
//             u16 buttons as the kind, u16 directions as +0x02)
//   +0x02 u16 directions (0 any; 0x4000..0x4003 special; else bits 0..3 / 4..7 / 8..11 that must be held)
//   +0x04 the conditions and actions: 4-byte pairs (u16 code, u16 argument) ended by code 0x141 (0x202E60 tests a
//             code, 0x20E248 carries it out)
//   +0x08 u16 the shared list's index (0x8005)   +0x0C the move it leads to (its first word's bits: 0x40000 ...)
//   +0x10 / +0x12 u16 the first and the last frame of the current move in which the entry counts
//   +0x16 u16 flags: 1 no command, 2 not now, 8 / 0x10 / 0x40 / 0x80 (see scan below)
// The fighter (offsets): +0x3C u16 the player (the input history at 0x3AA620 + 0x6F0 * player: +4 the ring's index,
// +0x12 / +0x212 / +0x412 three rings of 256 u16, as +0x6AA / +0x6AC / +0x6AE are now), +0x6AA u16 the directions,
// +0x6AC u16 the buttons pressed now, +0x6AE u16 the buttons held, +0x6B0 1: only moves with bit 0x40000 count.

#include "tekken5_ee.hpp"

#include <cstdint>

namespace ps2::native {

namespace {

using u32 = std::uint32_t;
using s32 = std::int32_t;

constexpr u32 kHistory = 0x003AA620u, kHistoryStride = 0x6F0u, kFighterSize = 0x6B4u;

// One of the game's functions from here, with ra kept (the caller's translation does not read it again, but the
// game's function leaves it as it was).
inline s32 run_guest(Cpu &c, u32 pc, u32 frame) {
    const std::uint64_t ra = c.r[31].d[0];
    const s32 n = guest(c, pc, frame);
    c.r[31].d[0] = ra;
    return n;
}

[[gnu::always_inline]] inline u32 u16_of(const std::uint8_t *p, u32 off) { return load<std::uint16_t>(p + off); }
[[gnu::always_inline]] inline s32 s16_of(const std::uint8_t *p, u32 off) { return static_cast<std::int16_t>(load<std::uint16_t>(p + off)); }
[[gnu::always_inline]] inline u32 u32_of(const std::uint8_t *p, u32 off) { return load<std::uint32_t>(p + off); }

// (the history ring's index one step back)
[[gnu::always_inline]] inline s32 back(s32 i) { return i > 0 ? i - 1 : 0xFF; }

// The buttons of a command (mask & 0x87FF) against what is held and pressed; the instructions of the test.
struct Buttons {
    bool ok;
    s32 n;
};
[[gnu::always_inline]] inline Buttons buttons(u32 m, u32 held, u32 pressed) {
    if (m == 0) return {true, 0};
    if ((m & 0x400u) && !(m & held)) return {false, 1};
    const bool ok = (m & pressed) != 0;
    return {ok, (m & 0x400u) ? (ok ? 6 : 5) : (ok ? 4 : 3)};
}

// The directions of a command (0x278D68 and its two copies): `dirs` what is held (+0x6AA), `t3` the command's
// directions, `kind` its buttons word, `pressed` the buttons pressed (bits 0x800..0x4000 become directions' bits
// 0x1000..0x8000 when the kind asks for it). The value is the game's (0x4002 / 0x4003 give bits, not a truth); `n` the
// instructions from the first test to the way out, as `first` (4 or 5) and `motion` (the two copies' last tests) say.
[[gnu::always_inline]] inline u32 directions(u32 dirs, u32 t3, u32 kind, u32 pressed, s32 first, bool motion, s32 &n) {
    n += first;
    if (dirs == 0x4004u) return t3 == 0;
    n += 4;
    if (t3 == 0x4001u) return (dirs & 0xF0u) == 0;
    n += 3;
    if (t3 < 0x4002u) {
        n += 2;
        if (t3 == 0) return 1;
        n += 4;
        if (t3 == 0x4000u) return (dirs & 0xFu) == 0;
        n += 2;
    } else {
        n += 2;
        if (t3 == 0x4002u) return dirs & 0xFu;
        n += 3;
        if (t3 == 0x4003u) return dirs & 0xF0u;
        n += 1;
    }
    u32 t1 = t3 & 0xFu, t0 = t3 & 0xF0u;
    const u32 t6 = t3 & 0xF00u;
    n += 4;
    if (kind & 0x7800u) {
        n += 32;
        dirs |= (pressed & 0x7800u) << 1;
        if (kind & 0x800u) t1 |= 0x1000u;
        if (kind & 0x1000u) t1 |= 0x2000u;
        if (kind & 0x2000u) t0 |= 0x4000u;
        if (kind & 0x4000u) t0 |= 0x8000u;
    }
    n += 2;
    if (t1) {
        n += 2;
        if (t3 & 0x1000u) {
            n += 2;
            if (!(dirs & t1)) return n += 2, 0;
        } else {
            n += 3;
            if (t3 & 0x2000u) {
                n += 26;
                if (t1 & 1u) t0 |= 0x10u;
                if (t1 & 2u) t0 |= 0x20u;
                if (t1 & 4u) t0 |= 0x40u;
                if (t1 & 8u) t0 |= 0x80u;
                if (t1 & 0x1000u) t0 |= 0x4000u;
                if (t1 & 0x2000u) t0 |= 0x8000u;
                if (!(dirs & t1)) return n += 2, 0;
            } else {
                n += 3;
                if ((dirs & t1) != t1) return 0;
            }
        }
    }
    n += 2;
    if (t0) {
        n += 2;
        if ((dirs & t0) != t0) return 0;
    }
    n += 2;
    if (!t6) return motion ? (n += 1, 1) : 1;
    if (motion) {
        n += 2;
        if ((dirs & t6) != t6) return 0;
        n += 1;
        return 1;
    }
    n += 3;
    if ((dirs & t6) != t6) return 0;
    n += 1;
    return 1;
}

// 0x279208 / 0x279358 (kinds 0x8003 / 0x8004): a button `key` (0x100 / 4) tapped between presses of 0x20 within
// fifteen frames back in the history (+0x212's ring); `n` from the case's first instruction.
s32 tap_pattern(const std::uint8_t *f, u32 key, bool fourth, s32 &n) {
    n += 16;
    if ((u16_of(f, 0x6AC) & 0x87FFu) != 0x20u) return n += 10, 0;
    const u32 hist = kHistory + u16_of(f, 0x3C) * kHistoryStride;
    s32 t0 = back(static_cast<s32>(rd32(hist + 4u)));
    s32 a3 = 0xF;
    n += 8;
    const auto at = [&](s32 i) { return rd16(hist + 0x212u + static_cast<u32>(i) * 2u) & 0x87FFu; };
    for (;;) {
        n += 2;
        if (a3 <= 0) break;
        t0 = back(t0);
        const u32 v = at(t0);
        n += 11;
        if (v == 0x20u) {
            n += 2;
            a3 = static_cast<std::int16_t>(a3 - 1);
            continue;
        }
        n += 2;
        if (v != key) return n += 8, 0;
        n += 8;
        a3 = static_cast<std::int16_t>(a3 + 1);
        t0 = static_cast<u32>(t0) < 0xFFu ? t0 + 1 : 0;
        break;
    }
    t0 = back(t0);
    n += 10;
    if (at(t0) != key) return n += 8, 0;
    a3 = static_cast<std::int16_t>(a3 - 1);
    n += 8;
    u32 v;
    for (;;) {
        n += 2;
        if (a3 <= 0) return n += 10, 0;
        t0 = back(t0);
        v = at(t0);
        n += 10;
        if (v != key) break;
        n += 2;
        a3 = static_cast<std::int16_t>(a3 - 1);
    }
    n += fourth ? 2 : 4;
    if (v != 0x20u) return n += 8, 0;
    n += 11;
    return a3 > 0;
}

// 0x278F78 / 0x2790C0 (kinds 0x8001 / 0x8002): `key` (0x40 / 0x10) held now, after some frames of 0x20 and of `key`
// in the history (+0x212's ring); `n` from the case's first instruction.
s32 hold_pattern(const std::uint8_t *f, u32 key, bool second, s32 &n) {
    const u32 hist = kHistory + u16_of(f, 0x3C) * kHistoryStride;
    n += 15;
    if ((u16_of(f, 0x6AE) & 0x87FFu) != key) return n += 10, 0;
    s32 a2 = back(back(static_cast<s32>(rd32(hist + 4u))));
    const auto at = [&](s32 i) { return rd16(hist + 0x212u + static_cast<u32>(i) * 2u) & 0x87FFu; };
    n += 17;
    if (at(a2) != 0x20u) return n += 8, 0;
    a2 = back(a2);
    u32 a1 = 0x13u;
    u32 v = at(a2);
    n += 15;
    bool run = true;
    if (v == 0x20u) {
        n += 1;
        u32 next = (a1 + 0xFFFFu) & 0xFFFFu;
        for (;;) {
            a1 = next;
            n += 3;
            if (a1 == 0) {
                run = false;
                break;
            }
            a2 = back(a2);
            v = at(a2);
            n += 9;
            if (v != 0x20u) break;
            next = (a1 + 0xFFFFu) & 0xFFFFu;
        }
    }
    if (run) {
        n += 2;
        if (v != key) return n += 8, 0;
    }
    n += 4;
    for (;;) {
        n += 2;
        if (a1 == 0) return n += 11, 0;
        a2 = back(a2);
        v = at(a2);
        if (second) {
            n += 8;
            if (v != key) return n += 12, 1;
            n += 2;
        } else {
            n += 9;
            if (v != key) return n += 10, 1;
            n += 2;
        }
        a1 = (a1 + 0xFFFFu) & 0xFFFFu;
    }
}

// 0x2794C0: a motion (kinds above 0x8006): its steps from the last back, the last against what is held and pressed
// now (unless its directions are 0), the others against the history within the motion's frames; a frame that does
// not match is passed over if no direction was held in it. `n` from 0x2794C0.
s32 motion(const std::uint8_t *f, u32 kind, bool only_flagged, s32 &n) {
    // (the motion's record: kind * 8 - 0x40038 is record kind - 0x8007, wrapped as the game's addu)
    const u32 rec = rd32(u32_of(f, 0x54) + 0x1E8u) + kind * 8u - 0x40038u;
    const u32 count = rd16(rec + 2u);
    u32 step = rd32(rec + 4u) + count * 4u - 4u;
    s32 s0 = static_cast<s32>(count) - 1;
    s32 s2 = static_cast<s32>(rd16(rec)) - 1;
    const u32 hist = kHistory + u16_of(f, 0x3C) * kHistoryStride;
    s32 t8 = static_cast<s32>(rd32(hist + 4u));
    n += 27;
    if (rd16(step + 2u) == 0) {
        n += 5;
        t8 = static_cast<u32>(t8) < 0xFFu ? t8 + 1 : 0;
    } else {
        const u32 t5 = rd16(step), t3 = rd16(step + 2u);
        const Buttons b = buttons(t5 & 0x87FFu, u16_of(f, 0x6AE), u16_of(f, 0x6AC));
        n += 6 + (b.n == 0 ? 1 : b.n == 1 ? 5 : b.n == 3 ? 8 : b.n == 4 ? 9 : b.n == 5 ? 10 : 11) + 2;
        u32 v0;
        if (!b.ok) {
            v0 = 0;
        } else {
            n += 2;
            if (only_flagged) {
                v0 = t3 == 0;
            } else {
                v0 = directions(u16_of(f, 0x6AA), t3, t5, u16_of(f, 0x6AC), 5, true, n);
                n += 1;
            }
        }
        n += 2;
        if (!v0) return n += 8, 0;
        n += 2;
        if (s0 <= 0) return n += 2 + 1 + 8, 1;
        n += 1;
        step -= 4u;
        s0 -= 1;
    }
    n += 6;
    t8 = back(t8);
    if (s2 < 0) return n += 9, 0;
    n += 3;
    for (;;) {
        t8 = back(t8);
        const u32 kind_ = rd16(step);
        const u32 at = hist + 2u + static_cast<u32>(t8) * 2u;
        const u32 dirs = rd16(at + 0x10u), held = rd16(at + 0x410u), pressed = rd16(at + 0x210u);
        const Buttons b = buttons(kind_ & 0x87FFu, held, pressed);
        n += 13 + (b.n == 0 ? 1 : b.n == 1 ? 5 : b.n == 3 ? 7 : b.n == 4 ? 8 : b.n == 5 ? 9 : 10) + 2;
        u32 v0;
        if (!b.ok) {
            v0 = 0;
        } else {
            n += 2;
            const u32 t3 = rd16(step + 2u);
            if (only_flagged) {
                n += 3;
                v0 = t3 == 0;
            } else {
                v0 = directions(dirs, t3, kind_, pressed, 4, true, n);
                n += 1;
            }
        }
        n += 2;
        if (!v0) {
            n += 2;
            if (dirs & 0xFu) return n += 8, 0;
        } else {
            n += 2;
            if (s0 <= 0) return n += 1 + 8, 1;
            n += 3;
            step -= 4u;
            s0 -= 1;
        }
        n += 3;
        s2 -= 1;
        if (s2 < 0) return n += 9, 0;
    }
}

// 0x278CB8: whether entry `e` of a move list is what the fighter `f` (at `fa`) has put in. The value is the game's v0
// (a truth, or bits of the directions); `n` the instructions.
u32 command(const std::uint8_t *f, u32 e, s32 &n) {
    const u32 flags = rd16(e + 0x16u);
    n += 13;
    if (flags & 1u) return n += 8, 1;
    const u32 kind = rd16(e), t3 = rd16(e + 2u);
    bool only_flagged = false;
    n += 5;
    if (u32_of(f, 0x6B0) == 1u) {
        n += 5;
        only_flagged = (rd32(rd32(e + 0x0Cu)) & 0x40000u) == 0;
    }
    n += 3;
    if (!(kind & 0x8000u)) {
        const Buttons b = buttons(kind & 0x87FFu, u16_of(f, 0x6AE), u16_of(f, 0x6AC));
        n += (b.n == 0 ? 4 : b.n == 1 ? 8 : b.n == 3 ? 11 : b.n == 4 ? 12 : b.n == 5 ? 13 : 14) + 2;
        if (!b.ok) return n += 8, 0;
        n += 2;
        if (only_flagged) return n += 8, t3 == 0;
        const u32 v = directions(u16_of(f, 0x6AA), t3, kind, u16_of(f, 0x6AC), 4, false, n);
        n += 2 + 8;
        return v;
    }
    n += 4;
    if (kind > 0x8006u) {
        return static_cast<u32>(motion(f, kind, only_flagged, n));
    }
    n += 4;
    if (kind - 0x8000u >= 5u) return n += 8, 0;
    n += 6;
    switch (kind) {
    case 0x8001u: return static_cast<u32>(hold_pattern(f, 0x40u, false, n));
    case 0x8002u: return static_cast<u32>(hold_pattern(f, 0x10u, true, n));
    case 0x8003u: return static_cast<u32>(tap_pattern(f, 0x100u, false, n));
    case 0x8004u: return static_cast<u32>(tap_pattern(f, 4u, true, n));
    default: return n += 2 + 8, 0;
    }
}

// 0x202E60 for the codes the fight tests most: false, the code is another (the game's function runs). `who` the
// fighter (a1), `other` a2, `arg` the code's argument; `v` the game's value, `n` its instructions.
[[gnu::always_inline]] inline bool condition(Cpu &c, const std::uint8_t *who, u32 other, u32 code, u32 arg, u32 &v, s32 &n) {
    if (code & 0x8000u) return v = 1, n += 24, true;
    if (code >= 0x141u) return v = 0, n += 30, true;
    switch (code) {
    case 0x000: v = 1, n += 39; return true;
    case 0x032: v = rd16(other + 0x150u) == 0x512u, n += 41; return true;
    case 0x037: v = s16_of(who, 0x80) >= 0x4001, n += 41; return true;
    case 0x03F: v = s16_of(who, 0x7E) >= 0x3FFF, n += 41; return true;
    case 0x040: {
        const s32 t = s16_of(who, 0x7E);
        if (t >= 0) return v = 0, n += 41, true;
        if (static_cast<u32>(t & 0xFFFF) > 0xBFFFu) return v = 0, n += 45, true;
        return v = 1, n += 48, true;
    }
    case 0x063: v = rd32(other + 0xCCu) & 4u, n += 40; return true;
    case 0x06C:
        if (u32_of(who, 0x69C) != 0) return v = 0, n += 42, true;
        return v = rd32(0x003A83C0u) != 7u, n += 46, true;
    case 0x071: case 0x072: case 0x073: case 0x074: {
        const bool flag = who[0x1BE] != 0;
        if ((code == 0x071 || code == 0x073) ? flag : !flag) return v = 0, n += 40, true;
        const bool low = s16_of(who, 0x80) < 0x4001;
        if (code <= 0x072) return low ? (v = 0, n += 44) : (v = 1, n += 47), true;
        return low ? (v = 1, n += 47) : (v = 0, n += 44), true;
    }
    case 0x07D: v = 0, n += 38; return true;
    case 0x08D: {
        const s32 h = s16_of(who, 0x3E);
        if (arg == 0xBu || arg == 0x1Eu) {
            const s32 base = arg == 0xBu ? 27 + 3 : 27 + 5;
            if (h == 0xB) return v = 1, n += base + 3 + 12, true;
            if (h != 0x1E) return v = 0, n += base + 3 + 2 + 2 + 9, true;
            return v = 1, n += base + 3 + 2 + 2 + 12, true;
        }
        if (arg == 8u || arg == 0x1Fu) {
            const s32 base = arg == 8u ? 27 + 11 : 27 + 12;
            if (h == 8) return v = 1, n += base + 12, true;
            if (h != 0x1F) return v = 0, n += base + 4 + 9, true;
            return v = 1, n += base + 4 + 12, true;
        }
        return v = h == static_cast<s32>(arg), n += 51, true;
    }
    case 0x095:
        if (arg != 0) return v = who[0x1BC] == arg, n += 42, true;
        if (who[0x1BC] == 0) return v = 1, n += 44, true;
        return false;
    case 0x0A3: v = u16_of(who, 0x2C8) >= arg, n += 42; return true;
    case 0x0AC: v = u16_of(who, 0x2CA) <= arg, n += 42; return true;
    case 0x0FF: v = u32_of(who, 0x6B0) == arg, n += 41; return true;
    default: return false;
    }
    (void)c;
}

// 0x27EB60: whether every condition of entry `e` holds (the codes up to 0x141, each through 0x202E60 until one does
// not); `fa` the fighter (`f` its memory), `other` the third argument.
u32 conditions(Cpu &c, u32 e, u32 fa, const std::uint8_t *f, u32 other, u32 frame, s32 &n) {
    u32 p = rd32(e + 4u);
    n += 13;
    if (rd16(p) == 0x141u) return n += 8, 1;
    n += 1;
    u32 all = 1;
    do {
        n += 2;
        if (all) {
            const u32 code = rd16(p);
            u32 v;
            if (!condition(c, f, other, code, rd16(p + 2u), v, n)) {
                args(c, p, fa, other, 0);
                n += run_guest(c, 0x00202E60u, frame);
                v = c.r[2].w[0] | c.r[2].w[1];
            }
            all = v != 0;
            n += 5;
        }
        p += 4u;
        n += 5;
    } while (rd16(p) != 0x141u);
    return n += 8, all;
}

}

// 0x278CB8 (a0 the fighter, a1 the entry): the command of a move list's entry put in or not.
std::int32_t t5_moves_command(Cpu &c) {
    const u32 fa = c.r[4].w[0];
    const std::uint8_t *const f = span(fa, kFighterSize);
    if (!f) return run_guest(c, 0x00278CB8u, 0);
    s32 n = 0;
    const u32 v = command(f, c.r[5].w[0], n);
    c.r[2].d[0] = v;
    return n;
}

// 0x27EB60 (a0 the entry, a1 the fighter, a2 the other): the entry's conditions all hold or not.
std::int32_t t5_moves_conditions(Cpu &c) {
    const u32 fa = c.r[5].w[0];
    const std::uint8_t *const f = span(fa, kFighterSize);
    if (!f) return run_guest(c, 0x0027EB60u, 0);
    s32 n = 0;
    const u32 e = c.r[4].w[0], other = c.r[6].w[0];
    const u32 v = conditions(c, e, fa, f, other, 0x30u, n);
    c.r[2].d[0] = v;
    return n;
}

// 0x27A138 (a0 the list, a1 the current move's frame, a2 the fighter, a3 the other): the first entry whose command
// is put in and whose conditions hold, its actions carried out (0x27B038), or the list's end. Flag 0x40 ends the scan
// at an entry taken; 0x80 on the entry found goes on (fighter +0x2C4 not 0); gp - 0x3580 is cleared where an entry's
// last frame is not past, gp - 0x357C where an entry with flag 0x10 is looked at; fighter +0x178 is 0 while an entry
// with flag 8 is tested and 1 once one is taken. An entry whose +0x0C points at 0x3FFF leads to the list's end.
std::int32_t t5_moves_scan(Cpu &c) {
    const u32 fa = c.r[6].w[0];
    std::uint8_t *const f = span(fa, kFighterSize);
    std::uint8_t *const g = span(c.r[28].w[0] - 0x3580u, 8);
    if (!f || !g) return -1;
    const s32 frame = static_cast<s32>(c.r[5].w[0]);
    const u32 other = c.r[7].w[0];
    // gp - 0x3580 and gp - 0x357C set; 0x202E10: the two players' records of the fighter cleared
    store<std::uint32_t>(g, 1);
    store<std::uint32_t>(g + 4u, 1);
    for (u32 i = 0; i < 2; ++i) {
        store<std::uint16_t>(f + 0x1C2u + 2u * i, 0);
        store<std::uint32_t>(f + 0x1D0u + 4u * i, 0x7FFu);
        store<std::uint32_t>(f + 0x1D8u + 4u * i, 0xFFFFu);
    }
    s32 n = 17 + 32;
    u32 e = c.r[4].w[0], from = 0, kind, target;
start:  // 0x27A17C
    kind = rd16(e);
    n += 4;
    if (kind == 0x8000u) {
        target = rd32(e + 0x0Cu);
        goto found;
    }
    n += 1;
look:  // 0x27A190
    n += 3;
    if (kind == 0x8005u) {
        from = e;
        e = rd32(u32_of(f, 0x54) + 0x1B0u) + rd16(from + 8u) * 24u;
        n += 9 + 1;
        goto entry;
    }
    n += 2;
    if (kind == 0x8006u) {
        n += 2;
        e = from;
        goto skip;
    }
entry: {  // 0x27A1D4
    const u32 last = rd16(e + 0x12u), first = rd16(e + 0x10u);
    if (!(static_cast<s32>(last) < frame)) store<std::uint32_t>(g, 0);
    n += 8;
    if (frame < static_cast<s32>(first)) {
        e += 24u;
        goto next;
    }
    n += 4;
    if (static_cast<s32>(last) < frame) {
        e += 24u;
        goto next;
    }
    u32 flags = rd16(e + 0x16u);
    if (flags & 0x10u) store<std::uint32_t>(g + 4u, 0);
    n += 9;
    if (flags & 8u) {
        n += 3;
        store<std::uint16_t>(f + 0x178u, 0);
        flags = rd16(e + 0x16u);
    }
    n += 2;
    if (flags & 2u) {
        e += 24u;
        goto next;
    }
    n += 3;
    if (!command(f, e, n)) {
        n += 2;
        goto skip;
    }
    n += 2 + 3;
    if (!conditions(c, e, fa, f, other, 0x60u, n)) {
        n += 2;
        goto skip;
    }
    n += 2 + 3;
    args(c, e, fa, other, 0);
    n += run_guest(c, 0x0027B038u, 0x30u);
    flags = rd16(e + 0x16u);
    n += 4;
    if (flags & 8u) {
        n += 2;
        store<std::uint16_t>(f + 0x178u, 1);
        flags = rd16(e + 0x16u);
    }
    n += 3;
    if (flags & 0x40u) {
        target = rd32(e + 0x0Cu);
        goto found;
    }
}
skip:  // 0x27A294
    n += 1;
    e += 24u;
next:  // 0x27A298
    kind = rd16(e);
    n += 4;
    if (kind != 0x8000u) goto look;
    n += 1;
    target = rd32(e + 0x0Cu);
found:  // 0x27A2AC
    n += 4;
    if (rd32(target) == 0x3FFFu) {
        n += 4;
        if (rd16(e) != 0x8000u) {
            n += 3;
            e += 24u;
            while (rd16(e) != 0x8000u) {
                n += 7;
                e += 24u;
            }
            n += 7 + 1;
        }
    }
    n += 3;  // 0x27A2F8
    if (rd16(e + 0x16u) & 0x80u) {
        n += 3;
        if (rd16(e) != 0x8000u) {
            n += 3;
            if (s16_of(f, 0x2C4) != 0) {
                n += 2;
                e += 24u;
                goto start;
            }
        }
    } else {
        n += 1;
    }
    n += 8;
    c.r[2].sd[0] = static_cast<s32>(e);
    return n;
}

}

