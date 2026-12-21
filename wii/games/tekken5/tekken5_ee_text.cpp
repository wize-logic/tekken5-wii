// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): the HUD's text, written for the host. The list is tekken5_ee_text.txt.
//
// The text object (0x3BE7E0, the only one; offsets from it):
//   +0x00 + 8 * k  the fonts' records (a word: the font, 0x330AA0's argument is the record's address)
//   +0xA4          the number of fonts      +0xA8   the string, u16 codes (0x800), ended by a 0
//   +0x10A8        what the layout makes: 0x800 entries of 48 bytes, one per character (below)
//   +0x190D0       the string's length      +0x190D4 the number of entries
//   +0x194E0 s16   the font (-1: the first font whose highest code, u16 at 0x3BE7C8 + 2k, is not below the code)
//   +0x194E2 s16   the cell width (flag 2)  +0x194E4 u16 flags: 1 on, 2 fixed cells, 4 / 8 lines right / centred,
//                                                  0x10 / 0x20 the whole text shifted (0x2D72B0)
//   +0x194E8 word  a shift added to every character's y    +0x194F0 / F4 / F8 x, y, z where the text goes on
//   +0x194FC       the x lines start at     +0x19500 colour r, g, b (/255), a (/128), floats
//   +0x19510 / 14  scale x, y               +0x19518 the extra distance between lines
// The string's commands (0xFFF0 + k, then their arguments): 0 x, 1 y, 6 z, 2 colour (two halves of the word r g b a),
// 3 scale (percent; negative: x only), 4 font, 5 mode (bits 0..1 the lines' alignment, 2 fixed cells, 4..5 the
// shift), 7 the extra line distance, 8 the y shift, 9 alpha. Other codes are characters; 0xA a new line, 0xD nothing.
// An entry: +0 s16 font, +2 x, +4 y + shift, +6 z (s16), +8 / +A scale x / y in percent, +C the colour word, +0x10
// the glyph's 32 bytes with its first word made the texture number (0x40002800 + font).
// 0x2D7300 lays the string out into the entries, then draws them font by font: 0x330D08 (0x330B48) places a glyph
// and makes it a sprite through 0x325B78 -> 0x325DE0 (tekken5_ee_spr.cpp's t5_spr_build).

#include "tekken5_ee.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::native {

std::int32_t t5_camera_glyph(Cpu &c);
std::int32_t t5_spr_build(Cpu &c);

namespace {

constexpr std::uint32_t kText = 0x003BE7E0u, kLimits = 0x003BE7C8u, kSprites = 0x0043F140u;
constexpr std::uint32_t kFonts = 0xA4u, kString = 0xA8u, kEntries = 0x10A8u, kLen = 0x190D0u, kCount = 0x190D4u,
                        kFont = 0x194E0u, kCell = 0x194E2u, kFlags = 0x194E4u, kShift = 0x194E8u, kX = 0x194F0u,
                        kY = 0x194F4u, kZ = 0x194F8u, kX0 = 0x194FCu, kColour = 0x19500u, kSx = 0x19510u, kSy = 0x19514u,
                        kLead = 0x19518u;
constexpr std::uint32_t kSize = 0x19520u;

const float kSixtyFourth = 0.015625f, kHalf = 0.5f, kHundred = 100.0f, k255 = 255.0f, k128th = 0.0078125f;

[[gnu::always_inline]] inline std::uint32_t u16_at(const std::uint8_t *p) { return load<std::uint16_t>(p); }
[[gnu::always_inline]] inline std::int32_t s16_at(const std::uint8_t *p) { return static_cast<std::int16_t>(load<std::uint16_t>(p)); }
[[gnu::always_inline]] inline float f16(std::int32_t v) { return static_cast<float>(v); }
[[gnu::always_inline]] inline std::uint32_t cvt(float v) { return fp::cvt_w_s(bits_of(v)); }

// The string has nothing the host's layout leaves to the game: a character code from 0x2122 (the double-byte
// characters, whose font choice keeps a register of the caller's, and 0xE015..0xE023's marks), mode 0x10 / 0x20
// (0x2D72B0), or no end within its 0x800 codes (the end at `len` is the one 0x2D7300 writes first).
bool plain(const std::uint8_t *str, std::uint32_t len) {
    unsigned args = 0;
    bool mode = false;
    for (std::uint32_t i = 0; i < 0x800u; ++i) {
        const std::uint32_t t = i == len ? 0u : u16_at(str + 2u * i);
        if (args) {
            if (mode && ((t & 0x30u) == 0x10u || (t & 0x30u) == 0x20u)) return false;
            mode = false;
            --args;
            continue;
        }
        if (!t) return true;
        if (t - 0xFFF0u < 10u) {
            args = t == 0xFFF2u ? 2u : 1u;
            mode = t == 0xFFF5u;
            continue;
        }
        if (t >= 0x2122u) return false;
    }
    return false;
}

// 0x330AA0 (tekken5_ee_camera.cpp): the glyph of a code in the font of the record at `record`, 0 if it has none.
[[gnu::always_inline]] inline std::uint32_t glyph(Cpu &c, std::uint32_t record, std::uint32_t code, std::int32_t &n) {
    c.r[4].sd[0] = static_cast<std::int32_t>(record);
    c.r[5].sd[0] = static_cast<std::int32_t>(code);
    n += t5_camera_glyph(c);
    return c.r[2].w[0];
}

// The font of a code below 0x2122 (0x2D7B48, 0x2D7088): the object's, or for -1 the first whose highest code is not
// below it; -1 for none.
std::int32_t font_of(const std::uint8_t *o, std::uint32_t code, std::int32_t &n) {
    const std::int32_t f = s16_at(o + kFont);
    if (f != -1) {
        n += 1;
        return f;
    }
    const std::int32_t fonts = static_cast<std::int32_t>(load<std::uint32_t>(o + kFonts));
    n += 5;
    if (fonts <= 0) return -1;
    n += 4;
    if (!(rd16(kLimits) < code)) {
        n += 2;
        return 0;
    }
    for (std::int32_t i = 1;; ++i) {
        n += 3;
        if (!(i < fonts)) return -1;
        n += 5;
        if (!(rd16(kLimits + 2u * static_cast<std::uint32_t>(i)) < code)) {
            n += 2;
            return i;
        }
        n += 1;
    }
}

// 0x2D6FF0  int width(Text *t, u16 *s): the width of the line from s on (to its end, a new line, or a command of x,
// scale or font): the glyphs' advances (or the cells) times scale x, summed in floats, truncated.
std::int32_t width(Cpu &c, const std::uint8_t *o, std::uint32_t i, std::int32_t &n) {
    const std::uint8_t *const str = o + kString;
    float sum = 0.0f;
    n += 13;
    for (;;) {
        const std::uint32_t t = u16_at(str + 2u * i);
        if (!t) {
            n += 2;
            break;
        }
        if (t == 0xAu) {
            n += 4;
            break;
        }
        n += 7;
        if (t > 0xFFEFu) {
            n += 3;
            if (t == 0xFFF0u) break;
            switch (t) {
            case 0xFFF1u: n += 8, i += 2; continue;
            case 0xFFF6u: n += 10, i += 2; continue;
            case 0xFFF2u: n += 12, i += 3; continue;
            case 0xFFF3u: n += 9; break;
            case 0xFFF4u: n += 11; break;
            case 0xFFF5u: n += 18, i += 2; continue;
            case 0xFFF7u: n += 20, i += 2; continue;
            case 0xFFF8u: n += 22, i += 2; continue;
            case 0xFFF9u: n += 23, i += 2; continue;
            default: n += 22, i += 1; continue;
            }
            break;
        }
        n += 8;
        const std::int32_t f = font_of(o, t, n);
        n += 2;
        if (f == -1) {
            n += 4;
            ++i;
            continue;
        }
        n += 7;
        const std::uint32_t g = glyph(c, kText + static_cast<std::uint32_t>(f) * 8u, t, n);
        n += 2;
        if (!g) {
            n += 4;
            ++i;
            continue;
        }
        std::int32_t w;
        if (u16_at(o + kFlags) & 2u) {
            w = static_cast<std::int32_t>(static_cast<std::uint32_t>(s16_at(o + kCell)) << 6);
            n += 5 + 8;
        } else {
            w = static_cast<std::int32_t>(static_cast<std::int16_t>(rd16(g + 0xCu))) + static_cast<std::int16_t>(rd16(g + 8u));
            n += 6 + 5;
        }
        sum = settled(sum + settled(static_cast<float>(w) * ldf(o + kSx)));
        n += 5 + 3;
        ++i;
    }
    n += 9;
    return static_cast<std::int32_t>(cvt(sum));
}

// The x of a line made to end at (flag 4) or be centred on (flag 8) where it is: 0x2D7D0C / 0x2D7D50.
float align(Cpu &c, const std::uint8_t *o, std::uint32_t next, float x, std::int32_t &n) {
    if (u16_at(o + kFlags) & 4u) x = settled(x - static_cast<float>(width(c, o, next, n) / 128)), n += 17;
    n += 3;
    if (u16_at(o + kFlags) & 8u) x = settled(x - static_cast<float>(width(c, o, next, n) / 64)), n += 15;
    return x;
}

// The sprite of an entry's glyph (0x330D08 -> 0x330B48 with a2 = a3 = 0, 0x325B78): the descriptor is the layout's
// own frame (d, at sp - 0xF0): +0 x, +4 y, +8 z, +0x10 u, v, w, h, +0x20 scale x, y, +0x28 angle, +0x2C corner kind,
// +0x30 colour, +0x40 flags, +0x44 texture.
void draw(Cpu &c, std::uint8_t *d, std::uint32_t desc, const std::uint8_t *g, float x, float y, float z, float sx, float sy, std::int32_t &n) {
    const float gx = settled(settled(f16(s16_at(g + 8u)) * kSixtyFourth) * sx);
    stf(d, settled(x + gx));
    const float gy = settled(settled(f16(s16_at(g + 0xAu)) * kSixtyFourth) * sy);
    stf(d + 4u, settled(y + (-gy)));
    stf(d + 8u, z);
    stf(d + 0x18u, static_cast<float>(g[0x14]));
    stf(d + 0x1Cu, static_cast<float>(g[0x15]));
    stf(d + 0x10u, static_cast<float>(u16_at(g + 4u)));
    stf(d + 0x14u, static_cast<float>(u16_at(g + 6u)));
    stf(d + 0x20u, sx);
    stf(d + 0x24u, sy);
    store<std::uint32_t>(d + 0x44u, load<std::uint32_t>(g));
    const std::uint64_t sp = c.r[29].d[0];
    c.r[4].sd[0] = static_cast<std::int32_t>(kSprites);
    c.r[5].sd[0] = static_cast<std::int32_t>(desc);
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 0x130u);
    std::int32_t took = t5_spr_build(c);
    if (took < 0) took = guest(c, 0x00325DE0u, 0u);
    c.r[29].d[0] = sp;
    n += 7 + 75 + 9 + took;
}

}

// 002D7300  void text(Text *t)   a0 (0x3BE7E0); sp, gp. No result (v0 is left 0x3BE7E0, its upper half killed). The HUD's text of the frame: the string at
// +0xA8 laid out into entries, the entries drawn as sprites font by font, the string and the entries emptied. Not
// taken: another object, or a string plain() refuses.
std::int32_t t5_text_layout(Cpu &c) {
    if (c.r[4].w[0] != kText) return -1;
    std::uint8_t *const o = span(kText, kSize);
    const std::uint32_t desc = c.r[29].w[0] - 0xF0u;
    std::uint8_t *const d = span(desc, 0x48u);
    if (!o || !d) return -1;
    const auto done = [&](std::int32_t n) {
        store<std::uint32_t>(o + kCount, 0u);
        store<std::uint32_t>(o + kLen, 0u);
        store<std::uint32_t>(o + kShift, 0u);
        c.r[2].sd[0] = static_cast<std::int32_t>(kText);
        return n + 25;
    };
    if (!(u16_at(o + kFlags) & 1u)) return done(22);
    const std::uint32_t len = load<std::uint32_t>(o + kLen);
    std::uint8_t *const str = o + kString;
    if (len >= 0x800u || !plain(str, len)) return -1;

    const std::uint32_t gp = c.r[28].w[0];
    std::int32_t n = 81;
    store<std::uint16_t>(str + 2u * len, 0u);
    store<std::uint32_t>(o + kLen, len + 1u);
    store<std::uint32_t>(o + kShift, 0u);
    store<std::uint32_t>(o + kLead, 0u);
    float x = ldf(o + kX), y = ldf(o + kY), z = ldf(o + kZ), sx = ldf(o + kSx), sy = ldf(o + kSy);
    std::uint32_t colour = 0, flags40 = 0xA1u;
    std::int32_t drawn = 0;
    unsigned state = 0;
    bool angle = false;
    float advance = 0.0f;
    const auto code = [&](std::uint32_t i) { return u16_at(str + 2u * i); };

    if (code(0)) {
        for (std::uint32_t i = 0;; ++i) {
            const std::uint32_t t = code(i);
            const std::int32_t v = static_cast<std::int16_t>(t);
            std::int32_t bottom = 1;  // (0x2D82B4's load of the count; 0 where the way goes to 0x2D82B8)
            switch (state) {
            case 2:  // x
                n += 2 + 16;
                x = f16(v);
                stf(o + kX0, x);
                stf(o + kX, x);
                state = 0;
                if (u16_at(o + kFlags) & 4u) n += 2;
                x = align(c, o, i + 1u, x, n);
                break;
            case 3:  // y
                n += 4 + 9;
                y = f16(v);
                stf(o + kY, y);
                state = 0;
                break;
            case 9:  // z
                n += 6 + 9;
                z = f16(v);
                stf(o + kZ, z);
                state = 0;
                break;
            case 0xA:  // the extra line distance
                n += 8 + 8;
                stf(o + kLead, f16(v));
                state = 0;
                break;
            case 0xB:  // the y shift
                n += 10 + 6;
                store<std::uint32_t>(o + kShift, static_cast<std::uint32_t>(v));
                state = 0;
                break;
            case 4:  // colour, the low half
                n += 12 + 4;
                colour = t;
                state = 5;
                break;
            case 5: {  // colour, the high half
                n += 14 + 65;
                colour |= t << 16;
                const float g = quotient(c, static_cast<float>((colour >> 8) & 0xFFu), k255);
                const float a = settled(static_cast<float>(colour >> 24) * k128th);
                const float b = quotient(c, static_cast<float>((colour >> 16) & 0xFFu), k255);
                const float r = quotient(c, static_cast<float>(colour & 0xFFu), k255);
                stf(o + kColour + 0xCu, a);
                stf(o + kColour + 4u, g);
                stf(o + kColour + 8u, b);
                stf(o + kColour, r);
                state = 0;
                break;
            }
            case 0xC: {  // alpha
                n += 16 + 20;
                const float a = settled(static_cast<float>(t) * k128th);
                colour = (colour & 0x00FFFFFFu) | ((t & 0xFFu) << 24);
                stf(o + kColour + 0xCu, a);
                state = 0;
                break;
            }
            case 6: {  // scale
                n += 18;
                if (v > 0) {
                    n += 20;
                    sx = sy = quotient(c, static_cast<float>(t), kHundred);
                    stf(o + kSx, sx);
                    stf(o + kSy, sy);
                } else {
                    n += 22;
                    sx = quotient(c, static_cast<float>(static_cast<std::int32_t>(0x10000u - t)), kHundred);
                    sy = 1.0f;
                    stf(o + kSy, sy);
                    stf(o + kSx, sx);
                }
                const float lo = from_bits(rd32(gp - 27428u)), hi = from_bits(rd32(gp - 27424u));
                const float fx = ldf(o + kSx);
                bool out;
                n += 7;
                if (lt(fx, lo)) {
                    out = true, n += 4;
                } else if (n += 4, lt(hi, fx)) {
                    out = true, n += 3;
                } else {
                    const float fy = ldf(o + kSy);
                    n += 6;
                    if (lt(fy, lo)) out = true, n += 2;
                    else if (n += 3, lt(hi, fy)) out = true, n += 3;
                    else out = false, n += 4;
                }
                flags40 = out ? (flags40 | 0x40u) : (flags40 & ~0x40u);
                state = 0;
                break;
            }
            case 7:  // font
                n += 20 + 6;
                store<std::uint16_t>(o + kFont, static_cast<std::uint16_t>(t));
                state = 0;
                break;
            case 8: {  // mode (0x10 / 0x20 are not here: plain())
                n += 21 + 5;
                std::uint32_t f = u16_at(o + kFlags);
                if ((t & 0x30u) == 0u) {
                    n += 16 + 1;
                    store<std::uint32_t>(o + kShift, 0u);
                    f &= 0xFFCFu;
                } else {
                    n += 6;
                }
                f = (t & 4u) ? (f | 2u) : (f & 0xFFFDu);
                n += 2 + ((t & 4u) ? 5 : 4) + 8;
                store<std::uint16_t>(o + kFlags, static_cast<std::uint16_t>(f));
                switch (t & 3u) {
                case 0:
                    n += 4 + 6;
                    if (f & 0xCu) x = ldf(o + kX0), n += 5;
                    f &= 0xFFF3u;
                    n += 5;
                    break;
                case 1:
                    n += 7;
                    if ((f & 0xCu) != 4u) x = settled(ldf(o + kX0) - static_cast<float>(width(c, o, i + 1u, n) / 128)), n += 14;
                    f = (f | 4u) & ~8u;
                    n += 6 + 5;
                    break;
                case 2:
                    n += 4 + 7;
                    if ((f & 0xCu) != 8u) x = settled(ldf(o + kX0) - static_cast<float>(width(c, o, i + 1u, n) / 64)), n += 14;
                    f = (f & ~4u) | 8u;
                    n += 5 + 5;
                    break;
                default:
                    n += 6;
                    bottom = 0;
                    break;
                }
                if ((t & 3u) != 3u) store<std::uint16_t>(o + kFlags, static_cast<std::uint16_t>(f));
                state = 0;
                break;
            }
            default: {  // a command, or a character
                n += 22;
                if (t - 0xFFF0u < 10u) {
                    static constexpr unsigned kState[10] = {2, 3, 4, 6, 7, 8, 9, 0xA, 0xB, 0xC};
                    static constexpr std::int32_t kCost[10] = {6, 8, 12, 14, 16, 18, 10, 20, 22, 24};
                    state = kState[t - 0xFFF0u];
                    n += kCost[t - 0xFFF0u];
                    break;
                }
                n += 24 + 8;
                const std::int32_t f = font_of(o, t, n);
                n += 4 + 3;
                if (f == -1) break;
                n += 3;
                if (t == 0xDu) break;
                n += 2;
                if (t == 0xAu) {
                    n += 23;
                    x = ldf(o + kX0);
                    const std::uint32_t record = rd32(kText + static_cast<std::uint32_t>(f) * 8u);
                    const float h = from_bits(fp::cvt_s_w(rd32(record + 4u)));
                    y = settled(y + settled(settled(h * sy) + ldf(o + kLead)));
                    if (u16_at(o + kFlags) & 4u) n += 1;
                    x = align(c, o, i + 1u, x, n);
                    break;
                }
                n += 2;
                if (!(u16_at(o + kFont) < 3u)) {
                    n += 1;
                    bottom = 0;
                    break;
                }
                n += 4;
                const std::uint32_t ga = glyph(c, kText + static_cast<std::uint32_t>(f) * 8u, t, n);
                n += 3;
                if (!ga) break;
                n += 27;
                std::uint8_t gl[32];
                if (const std::uint8_t *const p = span(ga, 32u)) {
                    std::memcpy(gl, p, 32);
                } else {
                    for (std::uint32_t b = 0; b < 32u; ++b) gl[b] = static_cast<std::uint8_t>(rd8(ga + b));
                }
                store<std::uint32_t>(gl, 0x40002800u + static_cast<std::uint32_t>(f));
                const std::uint32_t count = load<std::uint32_t>(o + kCount);
                angle = true;
                if (!(static_cast<std::int32_t>(count) < 0x800)) {
                    n += 3;
                    ++drawn;
                    break;
                }
                n += 34;
                store<std::uint32_t>(o + kCount, count + 1u);
                std::uint8_t *const e = o + kEntries + count * 48u;
                std::uint32_t ex = cvt(settled(x + kHalf));
                const float gx = settled(f16(s16_at(gl + 8u)) * kSixtyFourth);
                const float gw = settled(f16(s16_at(gl + 0xCu)) * kSixtyFourth);
                advance = settled(gx + gw);
                const bool cells = u16_at(o + kFlags) & 2u;
                if (cells) {
                    n += 13;
                    float m = settled(f16(s16_at(o + kCell)) - advance);
                    m = settled(m * sx);
                    m = settled(m * kHalf);
                    ex = cvt(settled(x + m));
                }
                n += 53;
                store<std::uint16_t>(e + 2u, static_cast<std::uint16_t>(ex));
                store<std::uint16_t>(e + 4u, static_cast<std::uint16_t>(u16_at(o + kShift) + cvt(y)));
                store<std::uint16_t>(e + 6u, static_cast<std::uint16_t>(cvt(z)));
                store<std::uint16_t>(e + 8u, static_cast<std::uint16_t>(cvt(settled(ldf(o + kSx) * kHundred))));
                store<std::uint32_t>(e + 0xCu, colour);
                store<std::uint16_t>(e + 0xAu, static_cast<std::uint16_t>(cvt(settled(ldf(o + kSy) * kHundred))));
                std::memcpy(e + 0x10u, gl, 32);
                store<std::uint16_t>(e, static_cast<std::uint16_t>(f));
                n += 6;
                if (u16_at(o + kFlags) & 2u) {
                    n += 8;
                    x = settled(x + settled(f16(s16_at(o + kCell)) * sx));
                } else {
                    n += 5;
                    if (lt(from_bits(rd32(gp - 27420u)), sx)) {
                        n += 3;
                        x = settled(x + settled(advance * sx));
                    } else {
                        n += 17;
                        float a = settled(advance * 70.0f);
                        float b = settled(advance * 30.0f);
                        a = settled(a * sx);
                        b = quotient(c, b, kHundred);
                        a = quotient(c, a, kHundred);
                        x = settled(x + settled(b + a));
                    }
                }
                n += 1 + 3;
                ++drawn;
                break;
            }
            }
            // 0x2D82B4: the count of characters, the next code
            n += bottom + 5;
            if (!(drawn < 0x800)) break;
            if (state) {
                n += 1;
                continue;
            }
            n += 3;
            if (!code(i + 1u)) break;
        }
    }

    // the second pass: the entries, font by font
    n += 1 + 10;
    stf(o + kX, x);
    stf(o + kY, y);
    store<std::uint32_t>(d + 0x2Cu, 0u);
    store<std::uint32_t>(d + 0x40u, flags40);
    if (angle) store<std::uint32_t>(d + 0x28u, 0u);
    const float unit = from_bits(rd32(gp - 27416u));
    std::int32_t fonts = static_cast<std::int32_t>(load<std::uint32_t>(o + kFonts));
    if (fonts > 0) n += 3;
    for (std::int32_t f = 0; f < fonts; ++f) {
        std::int32_t count = static_cast<std::int32_t>(load<std::uint32_t>(o + kCount));
        n += 2;
        if (count > 0) {
            n += 6;
            for (std::int32_t k = 0; k < count;) {
                const std::uint8_t *const e = o + kEntries + static_cast<std::uint32_t>(k) * 48u;
                ++k;
                n += 10 + 4;
                if (s16_at(e) != f) continue;
                const std::uint32_t col = load<std::uint32_t>(e + 0xCu);
                const float g = quotient(c, static_cast<float>((col >> 8) & 0xFFu), k255);
                const float a = settled(static_cast<float>(col >> 24) * k128th);
                const float r = quotient(c, static_cast<float>(col & 0xFFu), k255);
                const float sxe = settled(f16(s16_at(e + 8u)) * unit);
                const float sye = settled(f16(s16_at(e + 0xAu)) * unit);
                const float b = quotient(c, static_cast<float>((col >> 16) & 0xFFu), k255);
                stf(o + kColour + 0xCu, a);
                stf(o + kColour + 4u, g);
                stf(o + kColour, r);
                stf(o + kColour + 8u, b);
                stf(d + 0x30u, r);
                stf(d + 0x34u, g);
                stf(d + 0x38u, b);
                stf(d + 0x3Cu, a);
                n += 79 + 3;
                draw(c, d, desc, e + 0x10u, f16(s16_at(e + 2u)), f16(s16_at(e + 4u)), f16(s16_at(e + 6u)), sxe, sye, n);
                count = static_cast<std::int32_t>(load<std::uint32_t>(o + kCount));
            }
            n += 1;
        }
        n += 4;
        fonts = static_cast<std::int32_t>(load<std::uint32_t>(o + kFonts));
    }
    return done(n + 1);
}


// --- 0x2FFE38: a fighter's model made ready for its bones -----------------------------------------------------------

namespace {

// a quadword of floats as LQC2 reads it (the address's low four bits dropped)
struct Row {
    float v[4];
};

[[gnu::always_inline]] inline Row row_at(std::uint32_t a) {
    a &= ~15u;
    Row r;
    if (const std::uint8_t *const p = span(a, 16)) [[likely]] {
        for (unsigned l = 0; l < 4; ++l) r.v[l] = ldf(p + l * 4u);
    } else {
        for (unsigned l = 0; l < 4; ++l) r.v[l] = from_bits(rd32(a + l * 4u));
    }
    return r;
}

[[gnu::always_inline]] inline void row_out(std::uint32_t a, const Row &r) {
    a &= ~15u;
    if (std::uint8_t *const p = span(a, 16)) [[likely]] {
        for (unsigned l = 0; l < 4; ++l) stf(p + l * 4u, r.v[l]);
    } else {
        for (unsigned l = 0; l < 4; ++l) wr32(a + l * 4u, bits_of(r.v[l]));
    }
}

// (LQ and SQ of a quadword: the bits as they are)
[[gnu::always_inline]] inline void quad_copy(std::uint32_t to, std::uint32_t from) {
    to &= ~15u, from &= ~15u;
    std::uint8_t *const p = span(to, 16);
    const std::uint8_t *const q = span(from, 16);
    if (p && q) [[likely]] {
        copy16(p, q);
        return;
    }
    std::uint32_t w[4];
    for (unsigned l = 0; l < 4; ++l) w[l] = rd32(from + l * 4u);
    for (unsigned l = 0; l < 4; ++l) wr32(to + l * 4u, w[l]);
}

// VMULAX / VMADDAY / VMADDAZ / VMADDW: the rows m[0..3] weighted by the four numbers of r
[[gnu::always_inline]] inline Row weighted4(const Row m[4], const Row &r) {
    Row o;
    for (unsigned l = 0; l < 4; ++l) {
        float acc = settled(m[0].v[l] * r.v[0]);
        acc = settled(acc + m[1].v[l] * r.v[1]);
        acc = settled(acc + m[2].v[l] * r.v[2]);
        o.v[l] = settled(acc + m[3].v[l] * r.v[3]);
    }
    return o;
}

// the same with three rows (VMADDZ last)
[[gnu::always_inline]] inline Row weighted3(const Row m[3], const Row &r) {
    Row o;
    for (unsigned l = 0; l < 4; ++l) {
        float acc = settled(m[0].v[l] * r.v[0]);
        acc = settled(acc + m[1].v[l] * r.v[1]);
        o.v[l] = settled(acc + m[2].v[l] * r.v[2]);
    }
    return o;
}

[[gnu::always_inline]] inline void set_vf(Reg128 &vf, const Row &r) {
    for (unsigned l = 0; l < 4; ++l) vf.w[l] = bits_of(r.v[l]);
}

// One of the game's functions this one calls, the host's when there is one: the arguments in a0, a1, sp where the
// game's function has it (the caller's frame below the caller's sp).
std::int32_t call(Cpu &c, std::int32_t (*host)(Cpu &), std::uint32_t pc, std::uint32_t frame) {
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - frame);
    std::int32_t n = host(c);
    c.r[29].d[0] = sp;
    if (n < 0) n = guest(c, pc, frame);
    return n;
}

}

std::int32_t t5_fighter_bones(Cpu &c);
std::int32_t t5_fighter_skin(Cpu &c);

// 002FFE38  void skeleton(Model *m, Fighter *f)   a0, a1; sp, gp. No result. For a model of 22 bones (m + 0x38's +2):
// the fighter's 22 bone matrices (f + 0x894's +0x1C: 0x90 bytes apart, three rows each) copied to the model's
// (m + 0x3C, 64 bytes each) by the table at 0x481DF0 (-1: none); the model's matrix 1 made the product of two of the
// fighter's (+0x90 weighted by the rows of +0x120, the fourth row 0 0 0 1), its matrix 3's rotation turned by the
// fighter's +0x240 (0x25BBA0); unless f + 0x40 is 0x1B, for each of four attached things (m + 0x68 + 4k, +8 its
// matrix, +4 another) the second's matrix in the first's frame (the inverse of a rotation and a place) to the
// model's +0x480 + 64k (three rows). Then m's +0x34 cleared, 0x2FE650 (the bones in the world, from f + 0x6E0), with
// f + 0x40 at 0x1B the four things' second matrices copied to m + 0x40's +0x480 + 64k, and 0x2FEA78 (the skin's).
// What the vector unit is left with: VF12..VF15 as the game's (they are the last of the first two products), VF4..11,
// ACC and the flags killed (0x2FE650 and 0x2FEA78 kill them as well).
std::int32_t t5_text_skeleton(Cpu &c) {
    const std::uint32_t m = c.r[4].w[0], f = c.r[5].w[0];
    if (!f) return 14;
    const std::uint32_t s0 = rd32(m + 0x3Cu);
    const bool posed = rd32(f + 0x40u) << 16 == 0x1Bu << 16;
    std::int32_t n = 15;
    if (rd16(rd32(m + 0x38u) + 2u) == 0x16u) {
        const std::uint32_t table = rd32(rd32(f + 0x894u) + 0x1Cu);
        n += 5;
        for (std::uint32_t k = 0; k < 0x16u; ++k) {
            const std::uint32_t at = rd32(0x00481DF0u + k * 4u);
            n += 8;
            if (static_cast<std::int32_t>(at) < 0) continue;
            const std::uint32_t to = s0 + (at << 6), from = table + k * 0x90u;
            quad_copy(to, from);
            quad_copy(to + 16u, from + 16u);
            quad_copy(to + 32u, from + 32u);
            n += 11;
        }
        // the model's matrix 1: the rows of +0x90 weighted by those of +0x120 (VF12..15 by VF8..10)
        Row a[4], b[3];
        for (unsigned k = 0; k < 4; ++k) a[k] = row_at(table + 0x90u + k * 16u);
        for (unsigned k = 0; k < 3; ++k) b[k] = row_at(table + 0x120u + k * 16u);
        for (unsigned k = 0; k < 3; ++k) row_out(s0 + 0x40u + k * 16u, weighted4(a, b[k]));
        row_out(s0 + 0x70u, Row{{0.0f, 0.0f, 0.0f, 1.0f}});
        for (unsigned k = 1; k < 4; ++k) set_vf(c.vu0.vf[12 + k], a[k]);
        // 0x25BBA0 (s0 + 0xC0 turned by table + 0x240, in place)
        Row r[3];
        for (unsigned k = 0; k < 3; ++k) r[k] = row_at(s0 + 0xC0u + k * 16u);
        Row last{};
        for (unsigned k = 0; k < 3; ++k) {
            last = weighted3(r, row_at(table + 0x240u + k * 16u));
            row_out(s0 + 0xC0u + k * 16u, last);
        }
        set_vf(c.vu0.vf[12], last);
        n += 30 + 19 + 3;
        if (!posed) {
            n += 5;
            for (std::uint32_t k = 0; k < 4; ++k) {
                const std::uint32_t p = rd32(m + 0x68u + k * 4u);
                n += 3;
                if (!p) {
                    n += 1 + 3;
                    continue;
                }
                const std::uint32_t t0 = rd32(p + 8u), t1 = rd32(p + 4u);
                const Row a0 = row_at(t0), a1 = row_at(t0 + 16u), a2 = row_at(t0 + 32u), t = row_at(t0 + 48u);
                // the rotation's transpose (PEXTLW, PEXTUW, PCPYLD, PCPYUD with VF0's 0 for w) and the place turned back
                Row inv[4] = {Row{{a0.v[0], a1.v[0], a2.v[0], 0.0f}}, Row{{a0.v[1], a1.v[1], a2.v[1], 0.0f}},
                              Row{{a0.v[2], a1.v[2], a2.v[2], 0.0f}}, t};
                for (unsigned l = 0; l < 3; ++l) {
                    float acc = settled(0.0f + 0.0f);
                    acc = settled(acc - inv[0].v[l] * t.v[0]);
                    acc = settled(acc - inv[1].v[l] * t.v[1]);
                    inv[3].v[l] = settled(acc - inv[2].v[l] * t.v[2]);
                }
                const std::uint32_t out = s0 + (k << 6) + 0x480u;
                for (unsigned j = 0; j < 3; ++j) row_out(out + j * 16u, weighted4(inv, row_at(t1 + j * 16u)));
                n += 63 + 3;
            }
        } else {
            n += 1;
        }
    }
    n += 1;
    wr32(s0 + 0x34u, 0u);
    args(c, m, f + 0x6E0u, 0u, 0u);
    n += 3 + call(c, t5_fighter_bones, 0x002FE650u, 0xA0u);
    n += 4;
    if (posed) {
        const std::uint32_t t0 = rd32(m + 0x40u);
        n += 4;
        for (std::uint32_t k = 0; k < 4; ++k) {
            const std::uint32_t p = rd32(m + 0x68u + k * 4u);
            n += 8;
            if (!p) continue;
            const std::uint32_t from = rd32(p + 4u), to = t0 + (k << 6) + 0x480u;
            quad_copy(to, from);
            quad_copy(to + 16u, from + 16u);
            quad_copy(to + 32u, from + 32u);
            n += 9;
        }
    }
    c.r[4].sd[0] = static_cast<std::int32_t>(m);
    n += 2 + call(c, t5_fighter_skin, 0x002FEA78u, 0xA0u);
    return n + 6;
}

// --- 0x32E3F0: VF28..31 inverted -------------------------------------------------------------------------------------

namespace {

[[gnu::always_inline]] inline float neg(float a) { return from_bits(bits_of(a) ^ 0x80000000u); }

// 0x32E1D0  float decompose(float m[4][4], int idx[4]): m decomposed in place (LU, rows by idx, the pivot the largest
// of a column scaled by its row's largest); the determinant's sign times the pivots' product, 0 at a row of zeros or a
// pivot of zero (tekken5_ee_camera.cpp has the same for the camera's projection).
bool decompose(Cpu &c, float (&m)[4][4], unsigned (&idx)[4], std::int32_t &n) {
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
            n += 14 + 8 + 11 * static_cast<std::int32_t>(3 - j) + 1 + 3;
        }
        n += 4;
    }
    n += 1 + 2;
    return !eq(d, 0.0f);
}

}

// 0032E3F0  void invert()   reads sp. VF28..VF31 (a matrix, a row each) inverted: decomposed by 0x32E1D0, then each
// column of the identity solved for; a matrix found singular is left as it is. Only the stack and VF28..31 change.
std::int32_t t5_text_inverse(Cpu &c) {
    float m[4][4], inv[4][4];
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) m[i][k] = from_bits(c.vu0.vf[28 + i].w[k]);
    unsigned idx[4];
    std::int32_t n = 12 + 4;
    if (!decompose(c, m, idx, n)) return n + 5;
    n += 2 + 16 * 7 + 5;
    for (unsigned j = 0; j < 4; ++j) {
        n += 6;
        for (unsigned i = 0; i < 4; ++i) {
            float f2 = idx[i] == j ? 1.0f : 0.0f;
            n += idx[i] == j ? 7 : 8;
            if (i) {
                for (unsigned k = 0; k < i; ++k) f2 = settled(f2 - settled(m[idx[i]][k] * inv[k][j]));
                n += 4 + 8 * static_cast<std::int32_t>(i) + 1;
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
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) c.vu0.vf[28 + i].w[k] = bits_of(inv[i][k]);
    return n + 4 + 5;
}


// --- 0x32B9D8: the camera's view from an eye, a point looked at and an up ------------------------------------------

std::int32_t t5_camera_view(Cpu &c);

namespace {

[[gnu::always_inline]] inline Vec vec3_at(std::uint32_t a) {
    if (const std::uint8_t *const p = span(a, 12)) [[likely]] return {ldf(p), ldf(p + 4), ldf(p + 8), 0.0f};
    return {from_bits(rd32(a)), from_bits(rd32(a + 4u)), from_bits(rd32(a + 8u)), 0.0f};
}

// 0x32ECE0: a x b (MULA, MSUB)
[[gnu::always_inline]] inline Vec cross(const Vec &a, const Vec &b) {
    return {settled(settled(a.y * b.z) - b.y * a.z), settled(settled(a.z * b.x) - b.z * a.x), settled(settled(a.x * b.y) - b.x * a.y), 0.0f};
}

}

// 0032B9D8  void look(const Vector *eye, const Vector *at, const Vector *up)   a0, a1, a2; sp, gp. v0: 0x3393E0's.
// 0x32BCB0's view matrix (its rows the columns x = unit(unit(up) x d), y = d x x, d = unit(eye - at), the place
// -(x.eye, y.eye, d.eye) and 1), copied (0x32C158) to the frame and given to the camera (0x3393E0 with 0x400480).
std::int32_t t5_text_look(Cpu &c) {
    const std::uint32_t frame = c.r[29].w[0] - 0x90u;
    std::uint8_t *const m = span(frame, 64);
    if (!m) return -1;
    const Vec eye = vec3_at(c.r[4].w[0]), at = vec3_at(c.r[5].w[0]);
    const Vec up = unit(c, vec3_at(c.r[6].w[0]));
    const Vec d = unit(c, minus(eye, at));
    const Vec x = unit(c, cross(up, d));
    const Vec y = cross(d, x);
    stf(m + 0x00u, x.x), stf(m + 0x04u, y.x), stf(m + 0x08u, d.x), store<std::uint32_t>(m + 0x0Cu, 0u);
    stf(m + 0x10u, x.y), stf(m + 0x14u, y.y), stf(m + 0x18u, d.y), store<std::uint32_t>(m + 0x1Cu, 0u);
    stf(m + 0x20u, x.z), stf(m + 0x24u, y.z), stf(m + 0x28u, d.z), store<std::uint32_t>(m + 0x2Cu, 0u);
    stf(m + 0x30u, neg(dot(x, eye))), stf(m + 0x34u, neg(dot(y, eye))), stf(m + 0x38u, neg(dot(d, eye)));
    stf(m + 0x3Cu, 1.0f);
    std::int32_t n = 20 + 226 + 116;
    c.r[4].sd[0] = 0x00400480;
    c.r[5].sd[0] = static_cast<std::int32_t>(frame);
    const std::uint64_t sp = c.r[29].d[0];
    c.r[29].sd[0] = static_cast<std::int32_t>(frame);
    std::int32_t took = t5_camera_view(c);
    c.r[29].d[0] = sp;
    if (took < 0) took = guest(c, 0x003393E0u, 0x90u);
    return n + took;
}

// --- 0x358188: a sound's level through its groups -------------------------------------------------------------------

// 00358188  int level(int group, Level *out)   a0 (s16), a1. The sound engine's groups (32 bytes each from 0x1BE780:
// +0 the record whose +4 (s16) is the parent group, -1 for none; +4 a float level, +8 s16 a step, +0xA s16 a voice
// slot, -1 for none; +0xC s8 the group in use, 0x358368): from the group up to the root, out +0 the levels' product,
// +4 (u16) the steps summed less 0x40 a level (the last's not), +6 (u16) the slots kept, +8 their slots (bytes),
// +0x28 their groups. v0: 0, or 0x80000007 at a group not in use (or not one of the 32).
std::int32_t t5_text_level(Cpu &c) {
    std::int32_t group = static_cast<std::int16_t>(c.r[4].w[0]);
    const std::uint32_t out = c.r[5].w[0];
    std::uint8_t *const o = span(out, 8);
    if (!o) return -1;
    store<std::uint16_t>(o + 6, 0u);
    float level = 1.0f;
    std::int32_t steps = 0, sum = 0;
    std::int32_t n = 22;
    for (;;) {
        const std::uint32_t at = 0x001BE780u + (static_cast<std::uint32_t>(group) << 5);
        n += 4 + 2;
        // 0x358368
        const bool used = rd8(at + 0xCu) != 0;
        bool ok;
        if (!used) ok = false, n += 9;
        else if (!(group < 32)) ok = false, n += 10;
        else ok = group >= 0, n += ok ? 12 : 13;
        if (!ok) {
            c.r[2].sd[0] = static_cast<std::int32_t>(0x80000007u);
            return n + 3 + 11;
        }
        const std::uint8_t *const g = span(at, 16);
        const std::uint32_t record = g ? load<std::uint32_t>(g) : rd32(at);
        const std::int32_t slot = static_cast<std::int16_t>(g ? load<std::uint16_t>(g + 0xA) : rd16(at + 0xAu));
        n += 2;
        if (slot != -1) {
            const std::uint32_t k = load<std::uint16_t>(o + 6);
            const std::uint32_t b = out + 8u + k;
            if (std::uint8_t *const q = span(b, 1)) *q = static_cast<std::uint8_t>(slot);
            else st8(b, static_cast<std::uint8_t>(slot));
            if (std::uint8_t *const q = span(b + 0x20u, 1)) *q = static_cast<std::uint8_t>(group);
            else st8(b + 0x20u, static_cast<std::uint8_t>(group));
            store<std::uint16_t>(o + 6, static_cast<std::uint16_t>(k + 1u));
            n += 10;
        }
        const std::int32_t step = static_cast<std::int16_t>(g ? load<std::uint16_t>(g + 8) : rd16(at + 8u));
        const float f = g ? ldf(g + 4) : from_bits(rd32(at + 4u));
        group = static_cast<std::int16_t>(rd16(record + 4u));
        sum = static_cast<std::int32_t>(static_cast<std::uint32_t>(steps) + static_cast<std::uint32_t>(step));
        level = settled(level * f);
        steps = static_cast<std::int32_t>(static_cast<std::uint32_t>(sum) - 0x40u);
        n += 7;
        if (group < 0) break;
    }
    store<std::uint16_t>(o + 4, static_cast<std::uint16_t>(sum));
    stf(o, level);
    c.r[2].sd[0] = 0;
    return n + 3 + 11;
}


// --- 0x35D538: the sound engine's voices' states, once a frame ------------------------------------------------------

// 0035D538  void voice_states()   reads sp, gp. For each of the 48 voices on in the mask at gp - 0x3830 (64 bits)
// whose time (0x1D2AE8 + 4i) has reached its record's +0x50 (records of 0x6C bytes from 0x1D1378, +1 the state the
// engine sees): by the voice's own state (0x1D2AB8 + i): 1 a record at 2 made 1 and the voice's count (0x1D2BA8 + 4i)
// cleared; 3 the count raised and at 10 0x35C3F8(i); 0 0x35C1E8(i) unless the record is at 2; 2 the record made 4
// unless it is at 2. The two calls are the game's code (guest; 6 in the fight's 60 frames).
std::int32_t t5_text_voices(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0];
    std::uint8_t *const rec0 = span(0x001D1378u, 48u * 0x6Cu);
    std::uint8_t *const times = span(0x001D2AE8u, 48u * 4u), *const states = span(0x001D2AB8u, 48u),
                        *const counts = span(0x001D2BA8u, 48u * 4u);
    const std::uint8_t *const maskp = span(gp - 0x3830u, 8);
    if (!rec0 || !times || !states || !counts || !maskp) return -1;
    std::int32_t n = 22;
    for (std::uint32_t i = 0; i < 48u; ++i) {
        std::uint8_t *const rec = rec0 + i * 0x6Cu;
        const std::uint64_t mask = load<std::uint32_t>(maskp) | static_cast<std::uint64_t>(load<std::uint32_t>(maskp + 4)) << 32;
        n += 7 + 4;
        if (!((mask >> i) & 1u)) continue;
        n += 7;
        if (load<std::uint32_t>(times + i * 4u) < load<std::uint32_t>(rec + 0x50u)) continue;
        const std::uint32_t state = states[i];
        n += 2;
        if (state == 1u) {
            n += 2 + 3;
            if (rec[1] == 2u) rec[1] = 1u, n += 1;
            store<std::uint32_t>(counts + i * 4u, 0u);
            continue;
        }
        n += 2;
        if (state == 3u) {
            n += 3;
            if (rec[1] == 2u) continue;
            const std::uint32_t k = load<std::uint32_t>(counts + i * 4u) + 1u;
            store<std::uint32_t>(counts + i * 4u, k);
            n += 5;
            if (static_cast<std::int32_t>(k) < 10) continue;
            c.r[4].sd[0] = static_cast<std::int32_t>(i);
            n += 4 - 1 + guest(c, 0x0035C3F8u, 0x50u);
            continue;
        }
        n += 2;
        if (state == 0u) {
            n += 3;
            if (rec[1] == 2u) {
                n += 1 - 1;
                continue;
            }
            c.r[4].sd[0] = static_cast<std::int32_t>(i);
            n += 4 - 1 + guest(c, 0x0035C1E8u, 0x50u);
            continue;
        }
        n += 2;
        if (state != 2u) {
            n += 1 - 1;
            continue;
        }
        n += 3;
        if (rec[1] == 2u) continue;
        rec[1] = 4u;
        n += 1;
    }
    return n + 11;
}

}
