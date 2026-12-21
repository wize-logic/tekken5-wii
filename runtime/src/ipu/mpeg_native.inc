// SPDX-License-Identifier: MIT
// Sony's libmpeg (PsIIlibmpeg 3000) sceMpegGetPicture on the host: one picture of an MPEG-2 video stream decoded here,
// not by the library's code issuing the IPU a command for every macroblock and doing the motion compensation on the
// EE (a few thousand commands a picture, ten times the Wii's time for a frame). Included at the end of ipu.cpp: the
// bits come through the IPU's own input (the toIPU DMA the game's Nodata callback starts, pull/have), the blocks are
// read with the IPU's VLC tables and dequantised as it does, the colours are its CSC's (convert_block).
//
// What the library keeps that the game reads afterwards is kept as it keeps it (the offsets are libmpeg 3.0's, as
// Tekken 5's boot program has it): the return value (1, or -1 when the stream ended by an abort), sys[0] (IsEnd), the
// picture counters (sys+4, +0x128, +0xC0, the state at +8), mp->frameCount, pts/dts (-1), flags, width and height.
// The three reference pictures are the library's own buffers in the game's memory, in its layout (macroblocks in
// columns, Y 16x16 then Cb and Cr 8x8 each, 384 bytes). The picture order is the library's: after an I or P picture
// the reference before it is output, a B picture as soon as it is decoded, one picture a call.
//
// A stream the library's own code had begun (a state saved in a movie) goes on from its next start code, its pictures
// from the next I picture on. (The library's code cannot take a call back from here: run from its translation inside
// a host function, it waits for the IPU and the DMA far longer than ee::translated allows.) PS2_MPEG_LOG=1 logs each
// picture's hash as the next call comes, to compare runs.
//
// The blocks are the IPU's way to read and dequantise, with an integer IDCT (idct_fast) in place of its double one:
// a picture differs from the library's way by a level or two in some pixels (IDCT rounding, and the library's
// motion compensation), Tekken 5's opening movie by at most 6 of 255.
//
// Where the GS's backend takes them (gs::host_picture_format, the Wii's 16-bit images), the output is GX tiles in the
// game's picture buffer, column by column as the game uploads it, not 32-bit pixels: the backend takes the uploads as
// those textures (gs::host_picture), nothing converted or copied again. As kHostYuv (the Wii) they are the planes
// themselves: GX's TEV converts them as it draws, the CPU converts nothing. And where the host falls behind the stream (a
// call takes longer than a picture's time leaves it, lately: mpeg_skip_b), B pictures are passed over and the one
// before shown again, as a player behind its stream does: the Wii decodes the I and P pictures of Tekken 5's movies
// at 30 a second, not yet the B pictures as well.

#include "ps2/ee_native.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "../gs/gs.hpp"

#include <chrono>

namespace ps2::ipu {
namespace {

struct MpegAbort {};


// libmpeg 3.0's private state (sys) and the public sceMpeg
constexpr std::uint32_t kSysIsEnd = 0x0, kSysDecoded = 0x4, kSysState = 0x8, kSysNodata = 0x18, kSysFirstOut = 0xC0,
                        kSysFrames = 0x10C, kSysCount = 0x128, kSysOutput = 0x834, kSysAbort = 0x878;

struct MpegNative {
    std::uint32_t mp = 0, sys = 0;
    bool active = false;  // this stream is the host's (begun at state 0)
    Cpu *cpu = nullptr;
    // the sequence
    int mb_w = 0, mb_h = 0;
    bool progressive_sequence = true;
    std::uint8_t intra[64], nonintra[64];  // natural order, as the IPU keeps them
    // the picture
    int pct = 0, f_code[2][2] = {{15, 15}, {15, 15}}, dc_precision = 0, structure = 3, tff = 0, frame_pred_frame_dct = 1;
    int q_scale_type = 0, intra_vlc = 0, alternate = 0, rff = 0, progressive_frame = 1;
    // the three buffers: what each holds (the output's flags), and which are the references
    std::uint32_t buffer[3] = {};
    struct Held {
        bool valid = false;
        int pct = 0, structure = 3, tff = 0, rff = 0, progressive_frame = 1, progressive_sequence = 1;
    } held[3];
    int fwd = -1, bwd = -1;
    // the macroblocks' prediction state
    int pmv[2][2] = {};  // [forward/backward][x/y], half pels
    int last_type = 0;   // the last macroblock's type (a skipped one in a B picture predicts as it did)
    std::uint32_t pending = ~0u;  // a start code read past the last slice, whose header comes next
    // B pictures passed over where the host is behind (mpeg_skip_b): the last picture output, shown again
    std::uint32_t last_rgb = 0;
    double average_us = 0;  // the time a call that decodes takes, lately (one that passes a B picture over is not counted)
    bool passed_over = false;  // this call passed a B picture over
    // the stream's picture period (its sequence header's frame rate), and the host's time from one call to the next,
    // lately: a player that keeps up is called once a picture period
    double picture_us = 1e6 * 1001.0 / 30000.0;
    double period_us = 0;
    std::chrono::steady_clock::time_point last_call{};
    // A picture begun by the call before (picture_ahead): what is to become of it, and the start code its slices go
    // on from (the work of an I or P picture, two or three times a B picture's, shared with the call before it)
    struct Plan {
        bool active = false;
        int kind = 0;  // kPlanDecode, kPlanSkipB, kPlanMissing
        int target = 0;
        bool done = false;  // all its slices decoded
        std::uint32_t code = 0;
    } ahead;
};
MpegNative g_mpeg;

inline std::uint32_t gw(std::uint32_t a) { return load<std::uint32_t>(PS2_RAM + (a & 0x01FFFFFCu)); }
inline void sw(std::uint32_t a, std::uint32_t v) { store<std::uint32_t>(PS2_RAM + (a & 0x01FFFFFCu), v); }
inline std::uint8_t *ram(std::uint32_t a) { return PS2_RAM + (a & 0x01FFFFFFu); }

// The game's Nodata callback (sys+0x18: function, data, gp), as libmpeg calls it when the IPU's input runs dry: it
// starts the toIPU DMA with the next chunk of the stream, or (none left) aborts the library. True: there may be more.
bool mpeg_refill() {
    MpegNative &m = g_mpeg;
    Cpu &c = *m.cpu;
    const std::uint32_t func = gw(m.sys + kSysNodata), data = gw(m.sys + kSysNodata + 4), gp = gw(m.sys + kSysNodata + 8);
    if (!func || gw(m.sys + kSysAbort)) return false;
    // (the caller's registers as they were after: the library's call leaves nothing else the game reads)
    Reg128 saved[32], hi = c.hi, lo = c.lo;
    FpuReg f[32];
    std::memcpy(saved, c.r, sizeof saved);
    std::memcpy(f, c.f, sizeof f);
    const std::uint32_t sa = c.sa, fcr31 = c.fcr31;
    const std::uint32_t sp = (c.r[29].w[0] - 64u) & ~15u;
    sw(sp + 16, 1);  // the callback's data: {type: sceMpegCbNodata}
    c.r[29].sd[0] = static_cast<std::int32_t>(sp);
    c.r[28].sd[0] = static_cast<std::int32_t>(gp);
    c.r[4].sd[0] = static_cast<std::int32_t>(m.mp);
    c.r[5].sd[0] = static_cast<std::int32_t>(sp + 16);
    c.r[6].sd[0] = static_cast<std::int32_t>(data);
    ee::call_guest(c, func);
    std::memcpy(c.r, saved, sizeof saved);
    std::memcpy(c.f, f, sizeof f);
    c.hi = hi, c.lo = lo, c.sa = sa, c.fcr31 = fcr31;
    static const bool log = !os::env("PS2_MPEG_LOG").empty();
    if (log && gw(m.sys + kSysAbort)) std::fprintf(stderr, "[mpeg] the stream ended (aborted) at frame %llu after %u pictures (player +0x98 %u, +0x80 %u)\n", static_cast<unsigned long long>(ps2::frame_count()), gw(m.sys + kSysCount), gw(m.mp + 0x98), gw(m.mp + 0x80));
    return !gw(m.sys + kSysAbort);
}

void byte_align() { g_bit = (g_bit + 7) & ~std::size_t{7}; }

// to the next start code (00 00 01 xx); its last byte, the bits after the code
std::uint32_t next_start_code() {
    byte_align();
    for (;;) {
        if (peek(24) == 1u) {
            skip(24);
            return get(8);
        }
        skip(8);
        commit();
    }
}

void load_matrix(std::uint8_t *to) {
    for (int k = 0; k < 64; ++k) to[kZigzag[k]] = static_cast<std::uint8_t>(get(8));
}

void sequence_header() {
    MpegNative &m = g_mpeg;
    const std::uint32_t w = get(12), h = get(12);
    skip(4);  // aspect
    static constexpr double kRates[16] = {0, 24000.0 / 1001, 24, 25, 30000.0 / 1001, 30, 50, 60000.0 / 1001, 60};
    if (const double rate = kRates[get(4)]; rate > 0) m.picture_us = 1e6 / rate;
    skip(18 + 1 + 10 + 1);  // bit rate, marker, vbv, constrained
    m.mb_w = static_cast<int>((w + 15) / 16);
    m.mb_h = static_cast<int>((h + 15) / 16);
    // the three pictures' room, as the library's setup (0x109BF8) takes it when the size changes: its allocator
    // (sys+0x118: base, size, current, mark) back to the mark Create left, then three of mb_w * mb_h * 384 bytes on
    // 64-byte boundaries
    const std::uint32_t w16 = static_cast<std::uint32_t>(m.mb_w * 16), h16 = static_cast<std::uint32_t>(m.mb_h * 16);
    if (gw(m.mp) != w16 || gw(m.mp + 4) != h16 || !gw(m.sys + kSysFrames)) {
        const std::uint32_t at = m.sys + 0x118, bytes = static_cast<std::uint32_t>(m.mb_w * m.mb_h * 384);
        std::uint32_t cur = gw(at + 12);
        for (int i = 0; i < 3; ++i) {
            const std::uint32_t start = (cur + 63u) & ~63u;
            if (start + bytes > gw(at) + gw(at + 4)) throw BadCode{};
            sw(m.sys + kSysFrames + 4u * static_cast<std::uint32_t>(i), start);
            cur = start + bytes;
        }
        sw(at + 8, cur);
        for (auto &h : m.held) h.valid = false;
    }
    for (int i = 0; i < 3; ++i) m.buffer[i] = gw(m.sys + kSysFrames + 4u * static_cast<std::uint32_t>(i)) & 0x01FFFFFFu;
    if (get(1)) load_matrix(m.intra);
    else std::memcpy(m.intra, kDefaultIntra, 64);
    if (get(1)) load_matrix(m.nonintra);
    else std::memset(m.nonintra, 16, 64);
    std::memcpy(g_intra_iq, m.intra, 64);
    std::memcpy(g_nonintra_iq, m.nonintra, 64);
    store<std::uint32_t>(ram(m.mp), static_cast<std::uint32_t>(m.mb_w * 16));
    store<std::uint32_t>(ram(m.mp + 4), static_cast<std::uint32_t>(m.mb_h * 16));
    g_ctrl |= 0x800000u;  // MPEG-1 until a sequence extension says otherwise (as the library sets IPU_CTRL.MP1)
}

void extension() {
    MpegNative &m = g_mpeg;
    switch (get(4)) {
    case 1:  // sequence
        skip(8);
        m.progressive_sequence = get(1);
        skip(2 + 2 + 2 + 12 + 1 + 8 + 1 + 2 + 5);
        g_ctrl &= ~0x800000u;
        break;
    case 3:  // quant matrix
        if (get(1)) load_matrix(m.intra), std::memcpy(g_intra_iq, m.intra, 64);
        if (get(1)) load_matrix(m.nonintra), std::memcpy(g_nonintra_iq, m.nonintra, 64);
        break;
    case 8:  // picture coding
        m.f_code[0][0] = static_cast<int>(get(4));
        m.f_code[0][1] = static_cast<int>(get(4));
        m.f_code[1][0] = static_cast<int>(get(4));
        m.f_code[1][1] = static_cast<int>(get(4));
        m.dc_precision = static_cast<int>(get(2));
        m.structure = static_cast<int>(get(2));
        m.tff = static_cast<int>(get(1));
        m.frame_pred_frame_dct = static_cast<int>(get(1));
        skip(1);  // concealment motion vectors (none in a frame stream that decodes here, see decode_picture)
        m.q_scale_type = static_cast<int>(get(1));
        m.intra_vlc = static_cast<int>(get(1));
        m.alternate = static_cast<int>(get(1));
        m.rff = static_cast<int>(get(1));
        skip(1);
        m.progressive_frame = static_cast<int>(get(1));
        // IPU_CTRL as the library sets it: IDP, QST, IVF, AS
        g_ctrl = (g_ctrl & ~0x7F0000u) | (static_cast<std::uint32_t>(m.dc_precision) << 16) | (m.alternate ? 0x100000u : 0u) |
                 (m.intra_vlc ? 0x200000u : 0u) | (m.q_scale_type ? 0x400000u : 0u);
        break;
    default:
        break;
    }
}

// The 8x8 inverse DCT in integers (Chen-Wang, 11-bit constants, libmpeg2's C version with its scale: its coefficients
// come sixteen times larger, these as the IPU's, so the columns end by 13 bits and not 17), in place on the coefficients in natural order, the result held to -256..255 and written
// to `out` with `stride`. (The IPU's own, ipu.cpp idct, sums in double precision: a picture of 1120 macroblocks was
// 30 ms of the Wii's time in it.)
constexpr int kW1 = 2841, kW2 = 2676, kW3 = 2408, kW5 = 1609, kW6 = 1108, kW7 = 565;
[[gnu::always_inline]] inline void butterfly(int &t0, int &t1, int w0, int w1, int d0, int d1) {
    const int tmp = w0 * (d0 + d1);
    t0 = tmp + (w1 - w0) * d1;
    t1 = tmp - (w1 + w0) * d0;
}
void idct_fast(std::int16_t *b, std::int16_t *out, int stride, bool first_row = false) {
    for (int r = 0; r < (first_row ? 1 : 8); ++r) {
        std::int16_t *const p = b + r * 8;
        if (!(p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7])) {
            const std::int16_t v = static_cast<std::int16_t>((p[0] * 2048 + 2048) >> 12);
            for (int k = 0; k < 8; ++k) p[k] = v;
            continue;
        }
        int t0 = (p[0] << 11) + 2048, t1 = t0, t2, t3;
        const int e4 = p[4] << 11;
        t0 += e4, t1 -= e4;
        butterfly(t2, t3, kW6, kW2, p[6], p[2]);
        const int a0 = t0 + t2, a1 = t1 + t3, a2 = t1 - t3, a3 = t0 - t2;
        int u0, u1, u2, u3;
        butterfly(u0, u1, kW7, kW1, p[7], p[1]);
        butterfly(u2, u3, kW3, kW5, p[3], p[5]);
        const int b0 = u0 + u2, b3 = u1 + u3;
        u0 -= u2, u1 -= u3;
        const int b1 = ((u0 + u1) >> 8) * 181, b2 = ((u0 - u1) >> 8) * 181;
        p[0] = static_cast<std::int16_t>((a0 + b0) >> 12), p[1] = static_cast<std::int16_t>((a1 + b1) >> 12);
        p[2] = static_cast<std::int16_t>((a2 + b2) >> 12), p[3] = static_cast<std::int16_t>((a3 + b3) >> 12);
        p[4] = static_cast<std::int16_t>((a3 - b3) >> 12), p[5] = static_cast<std::int16_t>((a2 - b2) >> 12);
        p[6] = static_cast<std::int16_t>((a1 - b1) >> 12), p[7] = static_cast<std::int16_t>((a0 - b0) >> 12);
    }
    const auto hold = [](int v) { return static_cast<std::int16_t>(v < -256 ? -256 : v > 255 ? 255 : v); };
    if (first_row) {
        // (only the first row of coefficients: each column one value all down, as the pass below makes it)
        std::int16_t v[8];
        for (int col = 0; col < 8; ++col) v[col] = hold(((b[col] << 11) + 4096) >> 13);
        for (int y = 0; y < 8; ++y)
            for (int col = 0; col < 8; ++col) out[y * stride + col] = v[col];
        return;
    }
    for (int col = 0; col < 8; ++col) {
        const std::int16_t *const p = b + col;
        int t0 = (p[0] << 11) + 4096, t1 = t0, t2, t3;
        const int e4 = p[32] << 11;
        t0 += e4, t1 -= e4;
        butterfly(t2, t3, kW6, kW2, p[48], p[16]);
        const int a0 = t0 + t2, a1 = t1 + t3, a2 = t1 - t3, a3 = t0 - t2;
        int u0, u1, u2, u3;
        butterfly(u0, u1, kW7, kW1, p[56], p[8]);
        butterfly(u2, u3, kW3, kW5, p[24], p[40]);
        const int b0 = u0 + u2, b3 = u1 + u3;
        u0 -= u2, u1 -= u3;
        const int b1 = ((u0 + u1) >> 8) * 181, b2 = ((u0 - u1) >> 8) * 181;
        std::int16_t *const o = out + col;
        o[0] = hold((a0 + b0) >> 13), o[stride] = hold((a1 + b1) >> 13), o[2 * stride] = hold((a2 + b2) >> 13), o[3 * stride] = hold((a3 + b3) >> 13);
        o[4 * stride] = hold((a3 - b3) >> 13), o[5 * stride] = hold((a2 - b2) >> 13), o[6 * stride] = hold((a1 - b1) >> 13), o[7 * stride] = hold((a0 - b0) >> 13);
    }
}

// One block (ipu.cpp decode_block's reading and dequantisation, the coefficients straight into their places) through
// idct_fast to `out` with `stride`
void block_fast(std::int16_t *out, int stride, int channel, bool intra, std::uint32_t qsc) {
    alignas(8) std::int16_t f[64] = {};
    const DctLookup &table = intra && intra_vlc_one() ? tables().dct1 : tables().dct0;
    const bool table_one = &table == &tables().dct1;
    const std::uint8_t *const scan = alternate_scan() ? kAlternate : kZigzag;
    const std::uint8_t *const weights = intra ? g_intra_iq : g_nonintra_iq;
    const int scale = !nonlinear_q() ? static_cast<int>(qsc) * 2 : kNonLinearScale[qsc & 31u];
    int sum = 0, index = 0;
    bool rows = false;  // (a coefficient below the first row)
    const auto put = [&](int k, int v) {
        const int r = scan[k];
        int x;
        if (intra && k == 0) {
            x = v * (8 >> dc_precision());
        } else {
            const int sign = v > 0 ? 1 : -1;
            x = intra ? (v * weights[r] * scale * 2) / 32 : ((2 * v + sign) * weights[r] * scale) / 32;
        }
        x = x < -2048 ? -2048 : x > 2047 ? 2047 : x;
        f[r] = static_cast<std::int16_t>(x);
        sum += x;
        rows |= r >= 8;
    };
    if (intra) {
        g_dc[channel] = static_cast<std::int16_t>(g_dc[channel] + read_dc_diff(channel));
        put(0, g_dc[channel]);
        index = 1;
    } else if (bits_left() >= 16 ? (window(g_bit) >> 63) != 0 : peek(1) != 0) {
        put(0, get(2) & 1u ? -1 : 1);
        index = 1;
    }
    for (;;) {
        const std::size_t left = bits_left();
        if (left >= std::max<std::size_t>(table.bits, 4)) {
            const std::uint64_t w = window(g_bit);
            if (index && (table_one ? (w >> 60) == 6u : (w >> 62) == 2u)) {
                g_bit += table_one ? 4 : 2;
                break;
            }
            const DctEntry &e = table.entries[w >> (64 - table.bits)];
            if (!e.length) throw BadCode{};
            unsigned used = e.length;
            int run, level;
            if (e.run == kEscape) {
                run = static_cast<int>((w << used) >> 58);
                used += 6;
                const int v = static_cast<int>((w << used) >> 52);
                used += 12;
                level = v & 0x800 ? v - 0x1000 : v;
            } else {
                run = e.run;
                level = (w << used) >> 63 ? -e.level : e.level;
                used += 1;
            }
            if (used <= left) {
                g_bit += used;
                index += run;
                if (index >= 64) throw BadCode{};
                put(index++, level);
                continue;
            }
        }
        if (index && (table_one ? peek(4) == 6u : peek(2) == 2u)) {
            skip(table_one ? 4 : 2);
            break;
        }
        int run = 0, level = 0;
        read_coefficient(table, run, level);
        index += run;
        if (index >= 64) throw BadCode{};
        put(index++, level);
    }
    // (the mismatch control's nudge of the last coefficient, by one, moves no output of a block with nothing else
    // below its first row by more than a twentieth: such a block takes the first-row way without it)
    if (!(sum & 1) && rows) f[63] = static_cast<std::int16_t>(f[63] + (f[63] & 1 ? -1 : 1));
    idct_fast(f, out, stride, !rows);
}

// A macroblock's six blocks (the coded ones by the pattern; intra all) into raw: Y 16x16, Cb, Cr 8x8; the others 0
// (the coded ones only; the pattern of them is returned: bit 5 - k for block k)
unsigned macroblock_fast(std::int16_t *raw, bool intra, std::uint32_t qsc) {
    const unsigned cbp = intra ? 0x3Fu : decode(tables().cbp) & 0xFFu;
    for (int k = 0; k < 6; ++k) {
        std::int16_t *const at = k < 4 ? raw + (k >> 1) * 128 + (k & 1) * 8 : raw + 256 + (k - 4) * 64;
        const int stride = k < 4 ? 16 : 8;
        if (cbp & (32u >> k)) block_fast(at, stride, k < 4 ? 0 : k - 3, intra, qsc);
    }
    return cbp;
}

// The IPU's CSC (convert_block, RGB32) by tables: the same bytes. Alpha is 0x80 where TH0 and TH1 are 0 (as the
// library sets them); otherwise convert_block does it.
struct CscTables {
    int luma[256], r_cr[256], g_cb[256], g_cr[256], b_cb[256];
    std::uint8_t hold[1024];  // (v >> 7) + 384 held to 0..255
    CscTables() {
        for (int i = 0; i < 256; ++i) {
            luma[i] = 149 * std::max(0, i - 16);
            r_cr[i] = 204 * (i - 128) + 64;
            g_cb[i] = -50 * (i - 128);
            g_cr[i] = -104 * (i - 128) + 64;
            b_cb[i] = 258 * (i - 128) + 64;
        }
        for (int i = 0; i < 1024; ++i) hold[i] = static_cast<std::uint8_t>(std::clamp(i - 384, 0, 255));
    }
};
void convert_fast(const std::uint8_t *raw, std::uint8_t *dst) {
    if (g_th0 || g_th1) return convert_block<false>(raw, dst);
    static const CscTables t;
    std::uint32_t *o = reinterpret_cast<std::uint32_t *>(dst);
    for (int y = 0; y < 16; ++y) {
        const std::uint8_t *luma = raw + y * 16, *cb_row = raw + 256 + (y / 2) * 8, *cr_row = raw + 320 + (y / 2) * 8;
        for (int x = 0; x < 8; ++x) {
            const int add_r = t.r_cr[cr_row[x]], add_g = t.g_cb[cb_row[x]] + t.g_cr[cr_row[x]], add_b = t.b_cb[cb_row[x]];
            for (int k = 0; k < 2; ++k) {
                const int lum = t.luma[luma[2 * x + k]];
                // (lum + add) >> 7 lies in -384..639
                const std::uint32_t r = t.hold[((lum + add_r) >> 7) + 384], g = t.hold[((lum + add_g) >> 7) + 384], b = t.hold[((lum + add_b) >> 7) + 384];
                *o++ = kBigEndianHost ? (r << 24) | (g << 16) | (b << 8) | 0x80u : 0x80000000u | (b << 16) | (g << 8) | r;
            }
        }
    }
}

// A macroblock column of the picture (the buffer's macroblocks (x, 0 .. mb_h - 1), Y Cb Cr each) as GX RGB5A3
// tiles, 4x4 texels of 16 bits big-endian, four tiles a row of them: gs::host_picture's form. The colours are the
// CSC's (convert_fast), five bits of each; opaque (the CSC's alpha 0x80).
void column_tiles(const std::uint8_t *mbs, int mb_h, std::uint8_t *out) {
    static const CscTables t;
    for (int my = 0; my < mb_h; ++my, mbs += 384) {
        const std::uint8_t *const luma = mbs, *const cb = mbs + 256, *const cr = mbs + 320;
        for (int y = 0; y < 16; ++y) {
            // (tile row my * 4 + y / 4; row y & 3 of its four tiles)
            std::uint8_t *const row = out + (static_cast<std::size_t>(my * 4 + y / 4) * 4) * 32 + (y & 3) * 8;
            const std::uint8_t *const cb_row = cb + (y / 2) * 8, *const cr_row = cr + (y / 2) * 8;
            for (int x = 0; x < 16; x += 2) {
                const int add_r = t.r_cr[cr_row[x / 2]], add_g = t.g_cb[cb_row[x / 2]] + t.g_cr[cr_row[x / 2]], add_b = t.b_cb[cb_row[x / 2]];
                for (int k = 0; k < 2; ++k) {
                    const int lum = t.luma[luma[y * 16 + x + k]];
                    const std::uint32_t r = t.hold[((lum + add_r) >> 7) + 384], g = t.hold[((lum + add_g) >> 7) + 384], b = t.hold[((lum + add_b) >> 7) + 384];
                    const std::uint32_t v = 0x8000u | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                    std::uint8_t *const at = row + ((x + k) / 4) * 32 + ((x + k) & 3) * 2;
                    at[0] = static_cast<std::uint8_t>(v >> 8);
                    at[1] = static_cast<std::uint8_t>(v);
                }
            }
        }
    }
}

// A macroblock column of a picture (planes as `buffer` holds them: plane_at) as gs::kHostYuv: Y (16 x 16 mb_h) then
// Cb and Cr (8 x 8 mb_h each) as GX I8 tiles (8 x 4 texels, 32 bytes; a plane's tiles in rows): a tile's rows are 8
// bytes of a plane's row, a chroma column's tiles its rows in turn.
const std::uint8_t *plane_at(std::uint32_t buffer, int plane);
void column_yuv(std::uint32_t buffer, int x, int mb_w, int mb_h, std::uint8_t *out) {
    const int pw = mb_w * 16, cw = mb_w * 8;
    const std::uint8_t *const luma = plane_at(buffer, 0) + x * 16;
    for (int y = 0; y < mb_h * 16; ++y) {
        std::uint8_t *const row = out + (y >> 2) * 64 + (y & 3) * 8;
        std::memcpy(row, luma + y * pw, 8);
        std::memcpy(row + 32, luma + y * pw + 8, 8);
    }
    std::uint8_t *const cb = out + mb_h * 256, *const cr = cb + mb_h * 64;
    const std::uint8_t *const cb_in = plane_at(buffer, 1) + x * 8, *const cr_in = plane_at(buffer, 2) + x * 8;
    for (int y = 0; y < mb_h * 8; ++y) {
        std::memcpy(cb + y * 8, cb_in + y * cw, 8);
        std::memcpy(cr + y * 8, cr_in + y * cw, 8);
    }
}
std::size_t column_bytes(int mb_h) { return static_cast<std::size_t>(mb_h) * (gs::host_picture_format() == gs::kHostYuv ? 384u : 512u); }

// A picture's planes in its buffer: Y (16 mb_w x 16 mb_h bytes in rows), then Cb and Cr (8 mb_w x 8 mb_h each); a
// macroblock's prediction reads its references there in place (the library's own layout, the IPU's macroblocks one
// after another, had every prediction gather its block first)
const std::uint8_t *plane_at(std::uint32_t buffer, int plane) {
    const std::uint32_t luma = static_cast<std::uint32_t>(g_mpeg.mb_w * g_mpeg.mb_h * 256);
    return ram(buffer + (plane == 0 ? 0u : plane == 1 ? luma : luma + luma / 4));
}
// A macroblock (Y 16 x 16, Cb, Cr 8 x 8, one after another as `mb`) out of the picture at (mx, my)
void load_mb(std::uint32_t buffer, int mx, int my, std::uint8_t *mb) {
    const int pw = g_mpeg.mb_w * 16, cw = pw / 2;
    const std::uint8_t *const y = plane_at(buffer, 0) + my * 16 * pw + mx * 16;
    for (int r = 0; r < 16; ++r) std::memcpy(mb + r * 16, y + r * pw, 16);
    for (int k = 1; k < 3; ++k) {
        const std::uint8_t *const c = plane_at(buffer, k) + my * 8 * cw + mx * 8;
        for (int r = 0; r < 8; ++r) std::memcpy(mb + 192 + 64 * k + r * 8, c + r * cw, 8);
    }
}

// A w x h block of a reference's plane (0: Y, 1: Cb, 2: Cr) from (x, y), clamped to the picture, into `out` (stride w):
// a block that reaches past the picture's edge
void fetch(std::uint32_t buffer, int plane, int x, int y, int w, int h, std::uint8_t *out) {
    const MpegNative &m = g_mpeg;
    const int size = plane ? 8 : 16, pw = m.mb_w * size, ph = m.mb_h * size;
    const std::uint8_t *const p = plane_at(buffer, plane);
    for (int j = 0; j < h; ++j) {
        const std::uint8_t *const row = p + std::clamp(y + j, 0, ph - 1) * pw;
        for (int i = 0; i < w; ++i) out[j * w + i] = row[std::clamp(x + i, 0, pw - 1)];
    }
}

// The prediction of a w x h block from (x, y) in half pels of a plane: the MPEG-2 interpolations, into `out`, or
// (avg) averaged with what `out` holds (the second direction of a bidirectional macroblock)
// (four bytes in a word at a time: (a + b + 1) >> 1 and (a + b + c + d + 2) >> 2 of each byte)
[[gnu::always_inline]] inline std::uint32_t word_at(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
[[gnu::always_inline]] inline std::uint32_t avg2(std::uint32_t a, std::uint32_t b) { return (a | b) - (((a ^ b) & 0xFEFEFEFEu) >> 1); }
[[gnu::always_inline]] inline std::uint32_t avg4(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    const std::uint32_t lo = (a & 0x03030303u) + (b & 0x03030303u) + (c & 0x03030303u) + (d & 0x03030303u) + 0x02020202u;
    const std::uint32_t hi = ((a >> 2) & 0x3F3F3F3Fu) + ((b >> 2) & 0x3F3F3F3Fu) + ((c >> 2) & 0x3F3F3F3Fu) + ((d >> 2) & 0x3F3F3F3Fu);
    return hi + ((lo >> 2) & 0x03030303u);
}
template <int Hx, int Hy, bool Avg>
void interpolate(const std::uint8_t *s, int sw_, int w, int h, std::uint8_t *out, int os) {
    for (int j = 0; j < h; ++j, s += sw_, out += os)
        for (int i = 0; i < w; i += 4) {
            std::uint32_t v;
            if constexpr (!Hx && !Hy) v = word_at(s + i);
            else if constexpr (Hx && !Hy) v = avg2(word_at(s + i), word_at(s + i + 1));
            else if constexpr (!Hx && Hy) v = avg2(word_at(s + i), word_at(s + i + sw_));
            else v = avg4(word_at(s + i), word_at(s + i + 1), word_at(s + i + sw_), word_at(s + i + sw_ + 1));
            if constexpr (Avg) v = avg2(word_at(out + i), v);
            std::memcpy(out + i, &v, 4);
        }
}
void predict(std::uint32_t buffer, int plane, int x2, int y2, int w, int h, std::uint8_t *out, int os, bool avg) {
    const int x = x2 >> 1, y = y2 >> 1, hx = x2 & 1, hy = y2 & 1;
    const int pw = g_mpeg.mb_w * (plane ? 8 : 16), ph = g_mpeg.mb_h * (plane ? 8 : 16);
    std::uint8_t edge[17 * 17 + 8];
    const std::uint8_t *src;
    int sw_;
    if (x >= 0 && y >= 0 && x + w + hx <= pw && y + h + hy <= ph) {
        src = plane_at(buffer, plane) + y * pw + x;
        sw_ = pw;
    } else {
        sw_ = w + hx;
        fetch(buffer, plane, x, y, sw_, h + hy, edge);
        src = edge;
    }
    switch (hx | hy << 1 | (avg ? 4 : 0)) {
    case 0: interpolate<0, 0, false>(src, sw_, w, h, out, os); break;
    case 1: interpolate<1, 0, false>(src, sw_, w, h, out, os); break;
    case 2: interpolate<0, 1, false>(src, sw_, w, h, out, os); break;
    case 3: interpolate<1, 1, false>(src, sw_, w, h, out, os); break;
    case 4: interpolate<0, 0, true>(src, sw_, w, h, out, os); break;
    case 5: interpolate<1, 0, true>(src, sw_, w, h, out, os); break;
    case 6: interpolate<0, 1, true>(src, sw_, w, h, out, os); break;
    default: interpolate<1, 1, true>(src, sw_, w, h, out, os); break;
    }
}

// A macroblock's prediction by the directions in `type`, straight into the picture `target` at (mx, my) (its planes;
// a reference is never the picture being decoded)
void predict_mb(std::uint32_t target, int mx, int my, int type) {
    MpegNative &m = g_mpeg;
    const int pw = m.mb_w * 16, cw = pw / 2;
    std::uint8_t *const y = const_cast<std::uint8_t *>(plane_at(target, 0)) + my * 16 * pw + mx * 16;
    std::uint8_t *const cb = const_cast<std::uint8_t *>(plane_at(target, 1)) + my * 8 * cw + mx * 8;
    std::uint8_t *const cr = const_cast<std::uint8_t *>(plane_at(target, 2)) + my * 8 * cw + mx * 8;
    bool have = false;
    for (int r = 0; r < 2; ++r) {
        if (!(type & (r ? 0x04 : 0x08))) continue;
        const std::uint32_t buffer = m.buffer[r ? m.bwd : m.fwd];
        const int vx = m.pmv[r][0], vy = m.pmv[r][1];
        predict(buffer, 0, mx * 32 + vx, my * 32 + vy, 16, 16, y, pw, have);
        const int cx = vx / 2, cy = vy / 2;  // (the chroma's vector: half the luma's, toward zero)
        predict(buffer, 1, mx * 16 + cx, my * 16 + cy, 8, 8, cb, cw, have);
        predict(buffer, 2, mx * 16 + cx, my * 16 + cy, 8, 8, cr, cw, have);
        have = true;
    }
}

int motion_delta(int r, int t) {
    const int code = static_cast<std::int16_t>(decode(tables().motion) & 0xFFFFu);
    const int r_size = g_mpeg.f_code[r][t] - 1;
    if (r_size == 0 || code == 0) return code;
    const int residual = static_cast<int>(get(static_cast<unsigned>(r_size)));
    const int delta = ((std::abs(code) - 1) << r_size) + residual + 1;
    return code < 0 ? -delta : delta;
}

void motion_vectors(int r) {
    MpegNative &m = g_mpeg;
    for (int t = 0; t < 2; ++t) {
        const int f = 1 << (m.f_code[r][t] - 1);
        int v = m.pmv[r][t] + motion_delta(r, t);
        const int low = -16 * f, high = 16 * f - 1;
        if (v < low) v += 32 * f;
        else if (v > high) v -= 32 * f;
        m.pmv[r][t] = v;
    }
}

void reset_dc() { g_dc[0] = g_dc[1] = g_dc[2] = static_cast<std::int16_t>(128 << g_mpeg.dc_precision); }

// 0..255 of -512..767 (a prediction and a residual; an intra block's values)
struct Saturate {
    std::uint8_t at[1280];
    Saturate() {
        for (int i = 0; i < 1280; ++i) at[i] = static_cast<std::uint8_t>(std::clamp(i - 512, 0, 255));
    }
    std::uint8_t operator()(int v) const { return at[v + 512]; }
};
const Saturate g_saturate;

// The coded blocks of a macroblock (`cbp`, macroblock_fast's) onto what the picture holds there, held to 0..255
// (intra: onto 0, the blocks alone)
template <bool Intra>
void put_blocks(std::uint32_t target, int mx, int my, const std::int16_t *raw, unsigned cbp) {
    const int pw = g_mpeg.mb_w * 16, cw = pw / 2;
    for (int k = 0; k < 6; ++k) {
        if (!(cbp & (32u >> k))) continue;
        std::uint8_t *o;
        const std::int16_t *in;
        int os, is;
        if (k < 4) {
            o = const_cast<std::uint8_t *>(plane_at(target, 0)) + (my * 16 + (k >> 1) * 8) * pw + mx * 16 + (k & 1) * 8;
            in = raw + (k >> 1) * 128 + (k & 1) * 8;
            os = pw, is = 16;
        } else {
            o = const_cast<std::uint8_t *>(plane_at(target, k - 3)) + my * 8 * cw + mx * 8;
            in = raw + 256 + (k - 4) * 64;
            os = cw, is = 8;
        }
        for (int r = 0; r < 8; ++r, o += os, in += is)
            for (int x = 0; x < 8; ++x) o[x] = g_saturate(Intra ? in[x] : o[x] + in[x]);
    }
}

// The slices of a frame picture into the buffer `target` (or, target 0, past them), up to the next start code that is
// not a slice's (kept in `pending`)
// With a deadline (the host's clock, in microseconds; 0: none) it stops at a slice's start once that has come: false,
// and `code` the slice's code to go on from (decode_slices_until again). True: the picture's slices are done, and the
// start code after them is in `pending`.
std::uint64_t clock_us() { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
bool decode_slices_until(std::uint32_t target, std::uint32_t &code, std::uint64_t deadline) {
    MpegNative &m = g_mpeg;
    const int total = m.mb_w * m.mb_h;
    while (code >= 0x01u && code <= 0xAFu && !target) code = next_start_code();
    while (code >= 0x01u && code <= 0xAFu) {
        if (deadline && clock_us() >= deadline) return false;
        const int row = static_cast<int>(code) - 1;
        std::uint32_t qsc = get(5);
        if (get(1)) {
            skip(8);
            while (get(1)) skip(8);
        }
        reset_dc();
        m.pmv[0][0] = m.pmv[0][1] = m.pmv[1][0] = m.pmv[1][1] = 0;
        m.last_type = 0;
        int address = row * m.mb_w - 1;
        for (;;) {
            int increment = 0;
            for (;;) {
                const std::uint32_t v = decode(tables().mbai) & 0xFFFFu;
                if (v == 0x22u) continue;
                if (v == 0x23u) {
                    increment += 33;
                    continue;
                }
                increment += static_cast<int>(v);
                break;
            }
            // skipped macroblocks: a P picture's the forward reference's (vector 0), a B picture's as the one before
            for (int k = 1; k < increment; ++k) {
                const int a = address + k;
                if (a < 0 || a >= total) throw BadCode{};
                const int mx = a % m.mb_w, my = a / m.mb_w;
                if (m.pct == 2) {
                    m.pmv[0][0] = m.pmv[0][1] = 0;
                    predict_mb(target, mx, my, 0x08);
                } else {
                    predict_mb(target, mx, my, m.last_type & 0x0C);
                }
            }
            if (increment > 1) reset_dc();
            address += increment;
            if (address < 0 || address >= total) throw BadCode{};
            const int mx = address % m.mb_w, my = address / m.mb_w;
            const Lookup &types = m.pct == 1 ? tables().mb_i : m.pct == 2 ? tables().mb_p : tables().mb_b;
            const int type = static_cast<int>(decode(types) & 0x1Fu);
            if (type & 0x10) qsc = get(5);
            std::int16_t raw[384];
            if (type & 0x01) {
                // intra (no concealment vectors here): the vectors start again, the picture is the blocks
                m.pmv[0][0] = m.pmv[0][1] = m.pmv[1][0] = m.pmv[1][1] = 0;
                put_blocks<true>(target, mx, my, raw, macroblock_fast(raw, true, qsc));
            } else {
                reset_dc();
                if (type & 0x08) motion_vectors(0);
                if (type & 0x04) motion_vectors(1);
                int dirs = type & 0x0C;
                if (m.pct == 2 && !(type & 0x08)) {
                    // a P macroblock without a vector: the forward reference's, vector 0
                    m.pmv[0][0] = m.pmv[0][1] = 0;
                    dirs = 0x08;
                }
                if (type & 0x02) {
                    predict_mb(target, mx, my, dirs);
                    put_blocks<false>(target, mx, my, raw, macroblock_fast(raw, false, qsc));
                } else {
                    predict_mb(target, mx, my, dirs);
                }
                m.last_type = dirs;
            }
            if (type & 0x01) m.last_type = 0;
            commit();
            // the slice ends where the next start code begins (23 zero bits)
            std::size_t avail;
            if (peek_soft(23, avail) == 0u) break;
        }
        code = next_start_code();
    }
    m.pending = code;
    return true;
}
void decode_slices(std::uint32_t target, std::uint32_t code) { decode_slices_until(target, code, 0); }


// One picture to the game: the buffer `index` through the IPU's CSC into rgb32 (1024 bytes a macroblock, in the
// buffers' order), and the public fields of what was output
void output(std::uint32_t rgb, int index) {
    MpegNative &m = g_mpeg;
    const int total = m.mb_w * m.mb_h;
    if (gs::host_picture_format() == gs::kHostYuv) {
        const std::uint32_t stride = static_cast<std::uint32_t>(m.mb_h * 1024);
        for (int x = 0; x < m.mb_w; ++x) column_yuv(m.buffer[index], x, m.mb_w, m.mb_h, ram(rgb + static_cast<std::uint32_t>(x) * stride));
        gs::host_picture(rgb & 0x01FFFFFFu, stride, static_cast<std::uint32_t>(m.mb_w), 16, static_cast<std::uint32_t>(m.mb_h * 16));
    } else if (gs::host_picture_format() == gs::kHostRgb5a3) {
        // (the GS's backend takes the columns the game uploads as GX tiles written here: no 32-bit pixels between)
        const std::uint32_t stride = static_cast<std::uint32_t>(m.mb_h * 1024);
        std::vector<std::uint8_t> column(static_cast<std::size_t>(m.mb_h) * 384u);
        for (int x = 0; x < m.mb_w; ++x) {
            for (int y = 0; y < m.mb_h; ++y) load_mb(m.buffer[index], x, y, column.data() + y * 384);
            column_tiles(column.data(), m.mb_h, ram(rgb + static_cast<std::uint32_t>(x) * stride));
        }
        gs::host_picture(rgb & 0x01FFFFFFu, stride, static_cast<std::uint32_t>(m.mb_w), 16, static_cast<std::uint32_t>(m.mb_h * 16));
    } else {
        std::uint8_t mb[384];
        for (int i = 0; i < total; ++i) {
            load_mb(m.buffer[index], i / m.mb_h, i % m.mb_h, mb);
            convert_fast(mb, ram(rgb + static_cast<std::uint32_t>(i * 1024)));
        }
    }
    const MpegNative::Held &h = m.held[index];
    const std::uint32_t flags = static_cast<std::uint32_t>(h.pct | h.structure << 3 | h.rff << 5 | h.tff << 6 | h.progressive_frame << 7 | h.progressive_sequence << 8);
    for (std::uint32_t at : {0x10u, 0x14u, 0x18u, 0x1Cu, 0x28u, 0x2Cu, 0x30u, 0x34u}) sw(m.mp + at, 0xFFFFFFFFu);
    sw(m.mp + 0x20, flags);
    sw(m.mp + 0x38, 0);
    if (gw(m.sys + kSysState) != 2) {
        sw(m.sys + kSysState, 2);
        sw(m.sys + kSysFirstOut, gw(m.sys + kSysCount));
    }
    sw(m.sys + kSysOutput, 1);
    m.last_rgb = rgb;
}

// Whether to pass over the next B picture: where the game calls for pictures clearly further apart than the stream's
// picture period, lately (the host is behind: its work for a picture and the rest of the game's in that time do not
// fit), as a player behind its stream does. Only the Wii's runner is paced by the display; elsewhere (the PC's
// checker, slower or faster than real time as its drawing goes) none is passed over. PS2_MPEG_SKIP=0: never, 1: every
// B picture.
bool mpeg_skip_b() {
    static const std::string mode = os::env("PS2_MPEG_SKIP");
    if (mode == "0") return false;
    if (mode == "1") return true;
#if defined(__wii__)
    return g_mpeg.period_us > g_mpeg.picture_us * 1.25;
#else
    return false;
#endif
}

// A picture header and what follows it to the first slice, and what is to become of the picture: decoded (into which
// buffer), passed over (a B picture while the host is behind), or not decoded (its references are missing)
enum { kPlanDecode, kPlanSkipB, kPlanMissing };
MpegNative::Plan begin_picture() {
    MpegNative &m = g_mpeg;
    skip(10);
    m.pct = static_cast<int>(get(3));
    skip(16);
    if (m.pct == 2 || m.pct == 3) skip(4);
    if (m.pct == 3) skip(4);
    while (get(1)) skip(8);
    std::uint32_t code = next_start_code();
    while (code == 0xB5u || code == 0xB2u) {
        if (code == 0xB5u) extension();
        code = next_start_code();
    }
    if (m.pct == 4) m.pct = 3;  // (a D picture as a B, as the library takes it)
    if (m.structure != 3 || !m.frame_pred_frame_dct || m.pct < 1 || m.pct > 3 || (g_ctrl & 0x800000u)) {
        static bool said = false;
        if (!said) said = true, std::fprintf(stderr, "[mpeg] a picture of structure %d, frame_pred_frame_dct %d, type %d: not decoded here\n", m.structure, m.frame_pred_frame_dct, m.pct);
        throw BadCode{};
    }
    MpegNative::Plan plan;
    plan.active = true;
    plan.code = code;
    plan.kind = kPlanDecode;
    if (m.pct == 3) {
        plan.target = 2;
        if (!m.held[m.fwd].valid || !m.held[m.bwd].valid) plan.kind = kPlanMissing;
        else if (mpeg_skip_b() && m.last_rgb && gw(m.sys + kSysDecoded)) plan.kind = kPlanSkipB;
    } else {
        std::swap(m.fwd, m.bwd);
        plan.target = m.bwd;
        if (m.pct == 2 && !m.held[m.fwd].valid) {
            m.held[plan.target].valid = false;
            plan.kind = kPlanMissing;
        }
    }
    if (plan.kind == kPlanDecode) {
        if (gw(m.sys + kSysState) == 0) sw(m.sys + kSysState, 1);
        m.held[plan.target].valid = false;
    }
    return plan;
}

// The rest of a picture begun (its slices, all or those left) and what is due output into `rgb`. True: a picture was
// output.
bool finish_picture(MpegNative::Plan &plan, std::uint32_t rgb) {
    MpegNative &m = g_mpeg;
    if (plan.kind == kPlanMissing) {
        if (!plan.done) decode_slices(0, plan.code);  // (its references are missing: neither decoded nor output)
        return false;
    }
    if (plan.kind == kPlanSkipB) {
        if (m.last_rgb != rgb) {
            // passed over: the picture before it again (no reference needs a B picture)
            decode_slices(0, plan.code);
            if (gs::host_picture_format() != gs::kHostNone) {
                const std::uint32_t stride = static_cast<std::uint32_t>(m.mb_h * 1024);
                for (int x = 0; x < m.mb_w; ++x) std::memcpy(ram(rgb + static_cast<std::uint32_t>(x) * stride), ram(m.last_rgb + static_cast<std::uint32_t>(x) * stride), column_bytes(m.mb_h));
                gs::host_picture(rgb & 0x01FFFFFFu, stride, static_cast<std::uint32_t>(m.mb_w), 16, static_cast<std::uint32_t>(m.mb_h * 16));
            } else {
                std::memcpy(ram(rgb), ram(m.last_rgb), static_cast<std::size_t>(m.mb_w * m.mb_h) * 1024u);
            }
            m.last_rgb = rgb;
            m.passed_over = true;
            sw(m.mp + 0x20, (gw(m.mp + 0x20) & ~7u) | 3u);
            sw(m.sys + kSysOutput, 1);
            sw(m.mp + 8, gw(m.sys + kSysCount) - gw(m.sys + kSysFirstOut));
            sw(m.sys + kSysCount, gw(m.sys + kSysCount) + 1);
            sw(m.sys + kSysDecoded, gw(m.sys + kSysDecoded) + 1);
            return true;
        }
        // (the picture before it is in this very buffer: decoded after all)
        plan.kind = kPlanDecode;
        if (gw(m.sys + kSysState) == 0) sw(m.sys + kSysState, 1);
        m.held[plan.target].valid = false;
    }
    const int target = plan.target;
    if (!plan.done) decode_slices(m.buffer[target], plan.code);
    m.held[target] = {true, m.pct, m.structure, m.tff, m.rff, m.progressive_frame, m.progressive_sequence ? 1 : 0};
    bool out = false;
    if (gw(m.sys + kSysDecoded)) {
        const int due = m.pct == 3 ? target : m.fwd;
        if (m.held[due].valid) {
            output(rgb, due);
            out = true;
        }
    }
    sw(m.mp + 8, gw(m.sys + kSysCount) - gw(m.sys + kSysFirstOut));
    sw(m.sys + kSysCount, gw(m.sys + kSysCount) + 1);
    sw(m.sys + kSysDecoded, gw(m.sys + kSysDecoded) + 1);
    return out;
}

bool picture(std::uint32_t rgb) {
    MpegNative::Plan plan = begin_picture();
    return finish_picture(plan, rgb);
}

// After a call's picture: the next picture begun and its slices decoded while the call has taken less than a
// picture's work, lately (`deadline`), for the next call to finish. Headers on the way are read; anything else (the
// sequence's end) is left for the next call. The Wii's runner only (PS2_MPEG_AHEAD=0|1): there a call's time is a
// vblank's, and an I or P picture alone took two.
bool mpeg_ahead_on() {
    static const std::string mode = os::env("PS2_MPEG_AHEAD");
    if (!mode.empty()) return mode != "0";
#if defined(__wii__)
    return true;
#else
    return false;
#endif
}
void picture_ahead(std::uint64_t deadline) {
    MpegNative &m = g_mpeg;
    for (;;) {
        const std::uint32_t code = m.pending != ~0u ? m.pending : next_start_code();
        m.pending = ~0u;
        if (code == 0xB3u) sequence_header();
        else if (code == 0xB5u) extension();
        else if (code == 0xB8u) skip(27);
        else if (code == 0x00u) break;
        else {
            m.pending = code;
            return;
        }
    }
    m.ahead = begin_picture();
    if (m.ahead.kind == kPlanDecode) m.ahead.done = decode_slices_until(m.buffer[m.ahead.target], m.ahead.code, deadline);
}

// (PS2_MPEG_LOG: the hash of the picture the last call output, logged as the next call comes, by which time the game
// has read it)
void observe(std::uint32_t mp, std::uint32_t rgb) {
    static bool on = !os::env("PS2_MPEG_LOG").empty();
    static std::uint32_t last_rgb = 0, last_mp = 0, calls = 0;
    if (on && last_rgb) {
        const std::uint32_t sys = gw(last_mp + 0x40);
        std::uint64_t h = 1469598103934665603ull;
        const std::uint8_t *p = ram(last_rgb);
        for (std::uint32_t i = 0; i < 1120u * 1024u; i += 4) h = (h ^ load<std::uint32_t>(p + i)) * 1099511628211ull;
        std::fprintf(stderr, "[mpeg] call %u: frameCount %u flags %03X isEnd %u decoded %u count %u first %u: %016llX\n", calls, gw(last_mp + 8), gw(last_mp + 0x20),
                     gw(sys), gw(sys + kSysDecoded), gw(sys + kSysCount), gw(sys + kSysFirstOut), static_cast<unsigned long long>(h));
    }
    last_rgb = rgb, last_mp = mp, ++calls;
}

}  // namespace
}  // namespace ps2::ipu

namespace ps2::native {

// sceMpegGetPicture(mp, rgb32, mbcount): a0, a1, a2; the result in v0
std::int32_t libmpeg_get_picture(Cpu &c) {
    using namespace ps2::ipu;
    const std::uint32_t mp = c.r[4].w[0], rgb = c.r[5].w[0], mbcount = c.r[6].w[0];
    observe(mp, rgb);
    if (rgb & 0x3Fu) {
        c.r[2].sd[0] = -1;
        return 200;
    }
    const std::uint32_t sys = gw(mp + 0x40);
    MpegNative &m = g_mpeg;
    // (the game's Reset: the state back to 0 with a picture held here; or another stream)
    if (!m.active || m.mp != mp || m.sys != sys || (gw(sys + kSysState) == 0 && m.held[m.fwd].valid)) {
        // a stream the library's code had begun (a state saved in a movie) goes on from its next start code, its
        // pictures from the next I picture on
        m = MpegNative{};
        m.mp = mp, m.sys = sys, m.active = true;
        m.fwd = 0, m.bwd = 1;
        std::memcpy(m.intra, g_intra_iq, 64);
        std::memcpy(m.nonintra, g_nonintra_iq, 64);
        static bool said = false;
        if (!said) said = true, std::fprintf(stderr, "[mpeg] the host decodes the stream of mp %08X (sys %08X, state %u)\n", mp, sys, gw(sys + kSysState));
    }
    if (gw(sys + kSysAbort)) {
        c.r[2].sd[0] = -1;
        return 200;
    }
    for (int i = 0; i < 3; ++i) m.buffer[i] = gw(sys + kSysFrames + 4u * static_cast<std::uint32_t>(i)) & 0x01FFFFFFu;
    sw(sys + kSysIsEnd, 0);
    sw(sys + kSysOutput, 0);
    m.cpu = &c;
    g_refill = mpeg_refill;
    const auto started = std::chrono::steady_clock::now();
    {
        // (a gap of a quarter of a second or more is another movie, or the game busy elsewhere: begun afresh)
        const double since = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(started - m.last_call).count());
        m.period_us = since < 250000.0 ? m.period_us * 0.75 + since * 0.25 : 0.0;
        m.last_call = started;
    }
    std::int32_t result = 1;
    bool output_picture = false;
    m.passed_over = false;
    try {
        bool done = false;
        if (m.ahead.active) {
            done = output_picture = finish_picture(m.ahead, rgb);
            m.ahead.active = false;
            if (gw(sys + kSysAbort)) result = -1, done = true;
        }
        for (; !done;) {
            const std::uint32_t code = m.pending != ~0u ? m.pending : next_start_code();
            m.pending = ~0u;
            switch (code) {
            case 0xB3: sequence_header(); break;
            case 0xB5: extension(); break;
            case 0xB8: skip(27); break;
            case 0xB7:
                // the end of the sequence: the last reference out, and the stream ended
                if (gw(sys + kSysDecoded) && m.held[m.bwd].valid) output(rgb, m.bwd);
                sw(sys + kSysIsEnd, 1);
                done = true;
                break;
            case 0x00: done = output_picture = picture(rgb); break;
            default:
                if (code >= 0x01u && code <= 0xAFu) decode_slices(0, code);
                break;
            }
            if (gw(sys + kSysAbort)) result = -1, done = true;
        }
    } catch (const NeedData &) {
        result = -1;  // (no more of the stream: the game's callback aborted the library)
    } catch (const BadCode &) {
        std::fprintf(stderr, "[mpeg] the stream does not decode here (bit %zu of %zu bytes)\n", g_bit, g_in.size());
        result = -1;
    }
    if (result == 1 && output_picture && mpeg_ahead_on() && !gw(sys + kSysAbort)) {
        // (the next picture begun: until the call has taken a picture's work, lately)
        const std::uint64_t begun = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(started.time_since_epoch()).count());
        try {
            picture_ahead(begun + static_cast<std::uint64_t>(m.average_us));
        } catch (const NeedData &) {
            m.ahead.active = false;  // (the stream ended: the next call says so)
        } catch (const BadCode &) {
            std::fprintf(stderr, "[mpeg] the stream does not decode here (bit %zu of %zu bytes), ahead\n", g_bit, g_in.size());
            m.ahead.active = false;
        }
    }
    g_refill = nullptr;
    (void)mbcount;
    static const bool log = !os::env("PS2_MPEG_LOG").empty();
    if (log && gw(sys + kSysCount) % 30 == 0) std::fprintf(stderr, "[mpeg] frame %llu: picture %u, result %d, available %u, avg %.1f ms, period %.1f ms\n", static_cast<unsigned long long>(ps2::frame_count()), gw(sys + kSysCount), result, gw(mp + 0x98), m.average_us / 1000.0, m.period_us / 1000.0);
    const double took = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
    if (!m.passed_over) m.average_us = m.average_us * 0.75 + took * 0.25;
    c.r[2].sd[0] = result;
    // (what the library's code takes for a picture, roughly: the game's timing goes on as it did)
    return 1500000;
}

}  // namespace ps2::native
