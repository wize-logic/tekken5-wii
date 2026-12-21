// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): T5_FIGHT=<stage>:<fighter 1>:<fighter 2>, a fight of the console against itself on a stage
// chosen from outside, for timing every stage (wii/games/tekken5/README.md, tools/stage_sweep.py).
//
// The game's own variables, found in its code and memory (README.md, "The fight's variables"):
//   0x3A8880        the stage (0..17; the stage's files are TK5DATA1 entries 1110 + 4 * stage + 0..3, 0x1F09B8)
//   0x155198 + 4p   player p's fighter: a row of the table at 0x465B68 (79 rows of 36 bytes: the character and the
//                   costume; word 1 is the character, the index of the names at 0x46A260), 0x219910 / 0x219928
//   0x155C20/0x155C48  the story's ladder: the stage and the opponent (model, costume) of each of its 9 matches
//   0x3A88A0/A4     the console plays player 1 / 2 (0x216990, the match's start, from the pads' mask 0x3A88A8)
//   0x3A8AD0 + 0x8D0p  the fighters; +0x1BC 1: the console plays him (0x1F1D70)
//   0x3A8864        the game's scene: 6 from the setup of a match on (the menus 2, the movies 5)
//   0x3A8868        the scene's step: 0x10 while the match is loaded and fought
// The route is the story battle's (the presses of the boot script when no --press is given): its setup chooses the
// fighters and the stage at the scene's start (the frame 0x3A8864 becomes 6), and the match reads them again when it
// loads, after the story's pages, hundreds of frames later; from that frame on this writes them, the ladder and the
// console's sides every vblank. The pads' mask stays: without it the story's pages are not turned by the presses.
#include "host/title.hpp"

#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace ps2wii::title {

namespace {

constexpr std::uint32_t kStage = 0x003A8880u;
constexpr std::uint32_t kFighters = 0x00155198u;
constexpr std::uint32_t kScene = 0x003A8864u;
constexpr std::uint32_t kStep = 0x003A8868u;
constexpr std::uint32_t kLadder = 9;                  // (the story's matches)
constexpr std::uint32_t kLadderStages = 0x00155C20u;   // (their stages, 0x21AD08)
constexpr std::uint32_t kLadderFighters = 0x00155C48u; // (their opponents: character, costume; 0x21AC88)
constexpr std::uint32_t kConsolePlays = 0x003A88A0u;  // (two words: the console plays player 1, player 2)
constexpr std::uint32_t kFighterObjects = 0x003A8AD0u; // (the fighters, 0x8D0 bytes each; +0x1BC 1: the console's)
constexpr std::uint32_t kFighterBytes = 0x8D0u;
constexpr std::uint32_t kFightOn = 0x003A8878u;   // (1 from the first round's start on, seen in the runs)
constexpr std::uint32_t kRows = 0x00465B68u;      // (79 rows of 9 words)
constexpr std::uint32_t kRowCount = 79;
constexpr std::uint32_t kNames = 0x0046A260u;     // (33 pointers to the characters' names)
constexpr std::uint32_t kCharacters = 33;
constexpr std::uint32_t kStages = 18;

// (the boot script: the memory card's question (no card: go on), the movie skipped, the
// difficulty, story battle, the first fighter, the story's pages; the fight starts near vblank 4250)
const char *const kRoute[] = {"400:start", "1750:left", "1850:cross", "2300:start", "2700:start", "2900:cross",
                              "3100:cross", "3300:cross", "3500:start", "3700:start", "3900:start"};

struct Fight {
    std::uint32_t stage = 0;
    int character[2] = {0, 0};  // (or -1: a row was given)
    std::uint32_t row[2] = {0, 0};
    bool in_match = false;
    bool rows_known = false;
    bool off = false;
    std::uint32_t step = 0;
    std::uint32_t on = 0;
    std::uint64_t setups = 0, loads = 0;
};
Fight g_fight;

std::string name_of(std::uint32_t character) {
    if (character >= kCharacters) return "?";
    const std::uint32_t p = ps2::slow_ld32(kNames + character * 4u);
    std::string s;
    for (std::uint32_t i = 0; p && i < 32; ++i) {
        const char c = static_cast<char>(ps2::slow_ld8(p + i));
        if (!c) break;
        s += c;
    }
    return s;
}

// A character's first row (its first costume): the table is in the game's module, which is in memory from the boot
// program's first frames on.
bool rows_of_characters() {
    for (int p = 0; p < 2; ++p) {
        if (g_fight.character[p] < 0) continue;
        bool found = false;
        for (std::uint32_t r = 0; r < kRowCount && !found; ++r)
            if (ps2::slow_ld32(kRows + r * 36u + 4u) == static_cast<std::uint32_t>(g_fight.character[p])) {
                g_fight.row[p] = r;
                found = true;
            }
        if (!found) return false;
    }
    return true;
}

std::uint32_t character_of_row(std::uint32_t row) { return row < kRowCount ? ps2::slow_ld32(kRows + row * 36u + 4u) : ~0u; }

void vblank() {
    Fight &f = g_fight;
    if (f.off) return;
    const std::uint32_t scene = ps2::slow_ld32(kScene);
    const std::uint64_t frame = ps2::frame_count();
    if (scene != 6) {
        if (f.in_match) std::fprintf(stderr, "[t5] T5_FIGHT: the story is over at vblank %llu (scene %u)\n", static_cast<unsigned long long>(frame), scene);
        f.in_match = false;
        return;
    }
    if (!f.rows_known) {
        if (!rows_of_characters()) {
            std::fprintf(stderr, "[t5] T5_FIGHT: a character with no row in the table at 0x465B68; the game's own fight is played\n");
            f.off = true;
            return;
        }
        f.rows_known = true;
        std::fprintf(stderr, "[t5] T5_FIGHT: stage %u, %s (row %u) against %s (row %u), the console playing both\n", f.stage,
                     name_of(character_of_row(f.row[0])).c_str(), f.row[0], name_of(character_of_row(f.row[1])).c_str(), f.row[1]);
    }
    if (!f.in_match) {
        f.in_match = true;
        ++f.setups;
        std::fprintf(stderr, "[t5] T5_FIGHT: story %llu set up at vblank %llu (the game chose stage %u, rows %u and %u)\n", static_cast<unsigned long long>(f.setups),
                     static_cast<unsigned long long>(frame), ps2::slow_ld32(kStage), ps2::slow_ld32(kFighters), ps2::slow_ld32(kFighters + 4u));
    }
    // (the story's ladder, made when its first match is set up: every match of it on this stage against fighter 2)
    const std::uint32_t second = ps2::slow_ld32(kRows + f.row[1] * 36u);
    for (std::uint32_t k = 0; k < kLadder; ++k) {
        ps2::slow_st32(kLadderStages + k * 4u, f.stage);
        ps2::slow_st32(kLadderFighters + k * 8u, second & 0xFFFFu);
        ps2::slow_st32(kLadderFighters + k * 8u + 4u, second >> 16);
    }
    ps2::slow_st32(kStage, f.stage);
    ps2::slow_st32(kFighters, f.row[0]);
    ps2::slow_st32(kFighters + 4u, f.row[1]);
    const std::uint32_t step = ps2::slow_ld32(kStep);
    if (step != f.step) {
        if (step == 0x10)
            std::fprintf(stderr, "[t5] T5_FIGHT: match %llu loading at vblank %llu, stage %u\n", static_cast<unsigned long long>(++f.loads), static_cast<unsigned long long>(frame), f.stage);
        else
            std::fprintf(stderr, "[t5] T5_FIGHT: step %X at vblank %llu\n", step, static_cast<unsigned long long>(frame));
        f.step = step;
    }
    // (both played by the console: what the match's start, 0x216990, made of the pads' players, and the fighters'
    // own flags it set, 0x1F1D70; the pads' players themselves stay, the story's pages are turned by the pad)
    ps2::slow_st32(kConsolePlays, 1);
    ps2::slow_st32(kConsolePlays + 4u, 1);
    for (std::uint32_t p = 0; p < 2; ++p) ps2::slow_st8(kFighterObjects + p * kFighterBytes + 0x1BCu, 1);
    const std::uint32_t on = ps2::slow_ld32(kFightOn);
    if (on != f.on) {
        if (on == 1)
            std::fprintf(stderr, "[t5] T5_FIGHT: the fight is on at vblank %llu (match %llu, stage %u, rows %u and %u)\n", static_cast<unsigned long long>(frame),
                         static_cast<unsigned long long>(f.loads), ps2::slow_ld32(kStage), ps2::slow_ld32(kFighters), ps2::slow_ld32(kFighters + 4u));
        else
            std::fprintf(stderr, "[t5] T5_FIGHT: the fight is off at vblank %llu (%u)\n", static_cast<unsigned long long>(frame), on);
        f.on = on;
    }
}

}

// (title::start: T5_FIGHT read once; nothing is changed when it is not set)
void fight_start() {
    const std::string spec = ps2::os::env("T5_FIGHT");
    if (spec.empty()) return;
    unsigned stage = 0;
    char a[16] = {}, b[16] = {};
    if (std::sscanf(spec.c_str(), "%u:%15[^:]:%15s", &stage, a, b) != 3 || stage >= kStages) {
        std::fprintf(stderr, "[t5] T5_FIGHT=%s: not <stage 0..%u>:<fighter>:<fighter> (a character 0..%u, or r<row> 0..%u); ignored\n", spec.c_str(), kStages - 1,
                     kCharacters - 1, kRowCount - 1);
        return;
    }
    g_fight.stage = stage;
    const char *const fighters[2] = {a, b};
    for (int p = 0; p < 2; ++p) {
        const char *s = fighters[p];
        const bool row = s[0] == 'r';
        const unsigned long n = std::strtoul(s + (row ? 1 : 0), nullptr, 10);
        if (row ? n >= kRowCount : n >= kCharacters) {
            std::fprintf(stderr, "[t5] T5_FIGHT=%s: fighter %s out of range; ignored\n", spec.c_str(), s);
            return;
        }
        g_fight.character[p] = row ? -1 : static_cast<int>(n);
        if (row) g_fight.row[p] = static_cast<std::uint32_t>(n);
    }
    // (the route: the boot script's presses, unless the run has presses of its own)
    if (ps2::g_options.presses.empty()) {
        for (const char *p : kRoute) {
            ps2::Press press;
            if (ps2::parse_press(p, press)) ps2::g_options.presses.push_back(press);
        }
        std::fprintf(stderr, "[t5] T5_FIGHT: the story battle's route from power-on, %zu presses up to vblank 3900\n", sizeof kRoute / sizeof kRoute[0]);
    }
    ps2::g_options.on_vblank = [previous = ps2::g_options.on_vblank] {
        if (previous) previous();
        vblank();
    };
}

}
