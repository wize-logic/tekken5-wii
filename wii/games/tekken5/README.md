# Tekken 5 (SLUS-21059)

The code written for this game. Everything else it runs on is the generic runtime (`wii/README.md`); nothing here is
linked into another title's runner.

| File | What |
|---|---|
| `tekken5_vu1.cpp`, `tekken5_vu1_wii.S` | the game's vector unit programs by hand (skinning, its shaders), the readers of its model lists (`part_hook`, `body_hook`, `whole_draw`), and the runner's side of the title (`ps2wii::title`, `host/title.hpp`) |
| `tekken5_ee.cpp`, `tekken5_ee_<what>.cpp`, `tekken5_ee.hpp` | functions of the game's EE code as host code |
| `tekken5_direct.hpp` | a model's part as a record both ends of the renderer share, in place of the PS2 list between them (below) |
| `tekken5_ee.txt`, `tekken5_ee_<what>.txt` | their lists for `eerecomp --natives`: address, name, the registers read, written and left dead |
| `tekken5_ee_wii.S` | their matrix products in paired singles |
| `hot_units.txt` | Wii: the units of the translation a profile of the fight found hot (built for speed, the rest small) |
| `generate.sh` | the translation from the disc: the modules, eerecomp, the vector programs |
| `tools/tk5_archive.py` | the disc's archives: list, extract, verify, the code modules |
| `CMakeLists.txt` | the targets `ps2wii_tekken5` and `ps2check_tekken5` (`ps2_add_title`) |

## Building

Everything comes from the disc, nothing from runs of the game. The game data folder (never in the repository, here
`games/tekken5`) holds `disc.iso` and `disc/SLUS_210.59` (the boot program, a file of the disc); optionally
`hot_entries.txt` (calls counted by a profile, a matter of speed only).

    cmake -S . -B build/tools -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build/tools eerecomp vurecomp ioprecomp
    wii/games/tekken5/generate.sh games/tekken5 generated/tekken5
    cmake -S wii -B build/wii-host -G Ninja -DPS2_TEKKEN5_GENERATED=$PWD/generated/tekken5
    ninja -C build/wii-host ps2check_tekken5
    cmake -S wii -B build/wii -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Wii.cmake -DPS2_TEKKEN5_GENERATED=$PWD/generated/tekken5
    ninja -C build/wii ps2wii_tekken5 ps2wii_loader   # build/wii/ps2wii_tekken5.dol; the SD card's folder is sd:/ps2/tekken5

generate.sh unpacks the two code modules the boot program loads (`tools/tk5_archive.py ee-images`: TK5DATA3 entries
5 and 6, at 0x1F0180 and 0x488000), has eerecomp search all their code and the boot program's, finds the vector units'
programs in that code (`wii/tools/vu_static.py --bal`) and compiles them (vurecomp). `SKIP=<pattern>` after the
folders leaves lists of host functions out; the build then takes the same files out with
`-DPS2_TEKKEN5_EE_FILES=<the tekken5_ee_<what>.cpp files kept>`.

`tools/tk5_archive.py list|extract|verify|modules <iso>` is the disc's archives: their formats, the game's LZ and the
XOR of two of them, all found in the game's code (the file's header says where). The disc also holds five more
programs the arcade launcher (TK5DATA4.BIN) runs: Tekken, Tekken 2, Tekken 3, StarBlade and Devil Within (TK5DATA3
entries 0 to 4); they are not translated yet.

## A part without its list: the record

The game's renderer writes every part of a model as a DMA list of its own (a dozen tags, copied into the frame's
memory and called from the frame's chain), and the list's reader (`tekken5_vu1.cpp`, `body_hook`) walks those tags
to find again what the writer (`tekken5_ee.cpp`, `part_list`) knew. Both ends are this port's code, so they share
a record instead (`tekken5_direct.hpp`): one tag (a return with a mark in a VIF word that is a NOP) and behind it
where the part's blocks lie, the shader's words, the registers' last three and the bones. The makers of the
lights' and the extra block's tags are still called (they make the blocks anew), their tags read where they were
put and taken into the record as blocks; nothing of the list is copied into the frame's memory but the record
(112 bytes and the bones, against some 500).

`read_direct` puts the blocks where a list's UNPACKs would have (the same `Body` as `read_rest` makes from tags),
so `whole_draw` and the usual way through the setup program run on either. A record has no tags to be left to,
so what a list is left to its tags for is done here for a record: a cycle of 4/4 (the frame's first parts: made
1/1, `vif::list_cycle_plain`), VIF1 stalled by a command with the interrupt bit (the chain waits and the hook is
asked again, `dmac::ListTaken::again`), the registers' routine's other ways (`setup_run` hands them to the game's
code), a part the clipping pass may cut (the list is put into VU1's memory for that pass's programs).

A model's parts come one after the other with one matrix, one fog and one set of lights, so the reader takes
those blocks out of the game's memory once and lets their copies stand for the records that name the same
blocks (`T5_SAME_BLOCKS=0`: for each). A record has its bones as their numbers and where the model's bones lie,
not as their matrices gathered: the reader takes each bone's matrix from the model as it draws, once, where the
game gathered them into the list, the list was copied into the frame's memory and the reader copied them out of
it (`T5_BONES=copy`: gathered; `=check`: both, compared as they are drawn: from power-on through a fight on the
console 1.35 million bones, none other than gathered).

In a fight all parts but the ones that fade go as records (99.7 %; the PC's frames are the same byte for byte).
`T5_DIRECT=0` writes the game's lists; `T5_PART_STATS=1` counts the records and why a part got a list.

## A texture without its packets: `gs::kHostUpload`

The game sends some two hundred textures and palettes to the GS every frame (`t5_tex_upload`, 0x31F5B0): for
each a record that sets BITBLTBUF and calls the texture's own packet (TRXPOS, TRXREG, TRXDIR, an IMAGE tag, a
reference to the pixels, a return). The host function reads that packet where it lies and puts one A+D quadword
in the record's place, to an address the GS does not have (`gs.hpp`, `kHostUpload`): the pixels' address, where
they go and their size. The GS's code does with it what the registers and the pixels would have done, unless
the drawing backend takes it (`gx_gpu.cpp`, `host_upload`): pixels from the same place as the ones the slot
holds, with the same few words, are left alone, nothing made ready for drawing undone; the others (the game
puts textures over each other within a frame, six in ten are another picture than the slot held) go the usual
way, `store_upload`, found again by their content. The slots are looked up by a table now, not through the map.

Story fight on the console, `T5_UPLOADS=0` against the default: 23.79 -> 23.13 ms a frame.

## A new host function

It goes in with two clean runs on the PC in each scene it is called in (`PS2_GS=gpu build/wii-host/ps2check_tekken5
--disc <iso> --load-state <state> --frames <n>`): `PS2_EE_NATIVE_CHECK=<n>` compares it with the translation from
the same state (memory, registers, the FPU's and the vector unit's; `PS2_EE_NATIVE_ONLY=<pc>` compares that function
alone, every n-th call), and `PS2_EE_NATIVE_POISON=1` fills the registers its line calls dead.

## Switches of the title's code (the runner's `--env NAME=value`)

`PS2_NO_NATIVE=1` leaves the compiled vector unit programs in place, `PS2_NO_NATIVE_SHADERS=1` all but the skinning;
`T5_WHOLE=0`, `T5_SPRITES=0`, `T5_BODIES=0`, `T5_PROGRAMS=0` turn the list readers' steps off one by one, `T5_DIRECT=0` the parts' records, `T5_UPLOADS=0` the textures' one-quadword uploads;
`T5_COLOURED=0|1|hw` is the dust shader's way, `T5_KEPT_KB=<n>` the kept parts' room; `T5_PROJECTED=0` leaves the projected shaders (the fighters' shadows on the ground) to the game's programs; `T5_KIND_TABLE=0` leaves the shaders known only from the table (`shader_kind.hpp`) to the game, `T5_ANGULAR=0` those with the angular reflection map; `T5_PART_STATS=1` with the
runner's `--census` (or as a checker's run ends) says what became of the parts and lists. (The others are read where `tekken5_vu1.cpp` uses them.)

## A fight of the console against itself on any stage: `T5_FIGHT`

`T5_FIGHT=<stage>:<fighter 1>:<fighter 2>` (`tekken5_fight.cpp`) makes the first match the game sets up a fight on
that stage between those fighters, both played by the console, and every match after it the same. A fighter is a
character 0..32 (its first costume) or `r<row>`, a row 0..78 of the game's fighter table (any costume). Not set, the
title registers nothing and the game is as before.

Route: the story battle's, from power-on, with a fixed script of presses that the switch adds itself when the run
has none (`--press`): the memory card's question (no card: go on), the intro movie skipped, the difficulty, "story
battle", the first fighter, the story's pages: `400:start 1750:left 1850:cross 2300:start 2700:start 2900:cross
3100:cross 3300:cross 3500:start 3700:start 3900:start`. The match is set up at vblank
3151, loads from about 3750, and the first round starts near 4160. The attract fight could not be the route: on a
console with no memory card (the runners' default) the game stops at the memory card's question and then at the
difficulty's, waiting for a pad, so the attract mode never comes without presses. The script expects no memory card:
with one the questions do not come and the presses fall elsewhere.

The log says what happened (`[t5] T5_FIGHT: ...`): the choice, "story N set up", "match N loading at vblank V", "step S",
"the fight is on / off at vblank V", "the story is over".

How long it goes on: the story's matches are of rounds of up to 60 s, two rounds won. In the check run (stage 5, Jin
against Feng, from nav3000.state to vblank 10000) round 1 started at vblank 4163 and ended by a KO after about 28 s,
round 2 started at 6813 and Feng won it near 8800 (about 33 s): some 60 s of fighting, 80 s with the replays. Then
"YOU LOSE" and the story's "CONTINUE?" countdown (vblank ~9480), which waits for a pad: when player 1 loses the
match the fighting stops there (nothing presses continue yet). When player 1 wins, the story's next match is set up
the same way (the ladder is overwritten), not seen in a run yet.

On the Wii (the runner's options in config.txt, or the loader's arguments):

    --env T5_FIGHT=<stage>:<fighter 1>:<fighter 2> --draw-every 1 --report-every 60 --census --run <N>

with `--run 7800` for a minute of fighting (the first round starts near vblank 4160). The title's vblank call comes
after the runner's own (`host/main_wii.cpp` chains `g_options.on_vblank` when a title set it in `title::start`).

### The fight's variables (found in the code of the main module, e5, and confirmed by writing them)

| Address | What | How it was found and confirmed |
|---|---|---|
| `0x3A8880` | the stage, 0..17 | the one word that was 0 / 2 / 2 in dumps of fights on the dragon temple and on the waterfall (twice), read by 61 places; the stage's files are TK5DATA1 entries `1110 + 4 * stage + 0..3` (`0x1F09B8`, table `0x462F98`), which the disc trace of a fight's loading showed (entries 1118..1121 for stage 2); writing it gave the stage asked for in every run of the sweep |
| `0x155198 + 4p` | player p's fighter: a row of the table at `0x465B68` | `gp - 0x36D8`, getter `0x219910`, setter `0x219928`; P1 0x47 (Raven, 2nd costume) and P2 0x49 / 0x0D / 0x1A (Feng, Nina, Jin) in the three fights' dumps |
| `0x465B68` | the fighter table: 79 rows of 9 words; word 0 = costume << 16 / the character's model, word 1 = the character (the index of the names at `0x46A260`) | read by `0x218D20..0x218DE8` (the names' getters `0x239230`, `0x239248`) |
| `0x155C20`, `0x155C48` | the story's ladder: 9 stages, 9 opponents (character's model, costume), made when the story starts | `0x21AD08` (stage of match n), `0x21AC88` (opponent of match n); the story reads them again when a match loads, so these are written too |
| `0x3A88A8` | bit p: player p has a pad | `0x2158A8`, `0x2198C8`; cleared, the story's pages are not turned by the pad any more (so the switch leaves it) |
| `0x3A88A0`, `0x3A88A4` | the console plays player 1 / player 2 | written by the match's start, `0x216990`, from `0x3A88A8`; with the fighters' `+0x1BC` the switch's way to make the console play both |
| `0x3A8AD0 + 0x8D0 p` | the fighters; `+0x1BC` 1: played by the console (0 / 1 in the story's dumps), set by `0x1F1D70` | P1 stood still and only guarded until this was written; written, he fights (pictures of the sweep) |
| `0x3A8864`, `0x3A8868` | the game's scene (6 from a match's setup on; the menus 2, the movies 5) and its step (0x10 from the match's loading on) | PS2_TRACK runs of the story's route |
| `0x3A8878` | 1 from the first round's start on | PS2_TRACK runs |
| `0x3A83C0` | the mode: 1 the attract fight (`0x21A0B8` picks two fighters and a stage at random), 2 story ... | the switch on it at `0x215948` |

Stages: 18, ids 0..17, a group of four TK5DATA1 entries each (1110..1181; the entries after them are empty or
aliases); the game's random choice (`0x21A0B8`) takes from a list of up to 30 the unlocked ones. All 18 load and
are fought on the PC (the sweep below, 2026-11-19, Jin against Feng). The game's names for them are pictures, so
these are what the sweep showed:

| Id | Stage | Id | Stage |
|---|---|---|---|
| 0 | stone dragons, a temple in the mountains | 9 | green neon laboratory |
| 1 | burning temple | 10 | ice floe with penguins |
| 2 | waterfall with totem poles | 11 | red sky, a shrine under a big moon |
| 3 | wooden hall lit from its windows | 12 | arena with a turning gold sign |
| 4 | city rooftop by day | 13 | seaside terrace with columns and onlookers |
| 5 | moonlit field with ruins | 14 | dark lava rocks with a ghostly giant (the last boss's, it seems) |
| 6 | dark cavern with gold and candles | 15 | misty forest swamp |
| 7 | garden of red flowers by a mansion | 16 | lava rocks under a grey sky |
| 8 | hall with an orange rose window | 17 | black void with a grey square floor: no scenery (`0x3059F8` sets it with fighter row 79) |

Characters (index: name, rows): 0 Paul 0-1, 1 Law 2-4, 2 Lei 5-6, 3 King 7-8, 4 Yoshimitsu 9-11, 5 Nina 12-13,
6 Hwoarang 14-15, 7 Xiaoyu 16-20, 8 Christie 21-22, 9 Jin 25-27, 10 Julia 28-29, 11 Kuma 30, 12 Panda 31,
13 Bryan 32-33, 14 Heihachi 34-35, 15 Kazuya 36-37, 16 Lee 38-40, 17 Steve 41-42, 18 Marduk 43-44,
19 Mokujin 45-46, 20 Eddy 23-24, 21 Jack-5 47-48, 22 Roger Jr. 49-50, 23 Anna 51-53, 24 Wang 54-55, 25 Ganryu 56-58,
26 Asuka 59-62, 27 Bruce 63-65, 28 Baek 66-67, 29 Devil Jin 68-69, 30 Raven 70-72, 31 Feng 73-74, 32 Jinpachi 75-78.

### Every stage on the PC: `tools/stage_sweep.py`

    wii/games/tekken5/tools/stage_sweep.py --stages 0-17 --fighters 9:31 --jobs 6 [--load-state <nav3000.state>]
    wii/games/tekken5/tools/stage_sweep.py --cov --stages 0-17     # the coverage build, PS2_GS=gpu, PS2_COVER_OUT

runs the PC checker once a stage (six at a time), keeps a few pictures of each fight as PNG, a contact sheet
(`contact.png`) and `report.txt` (fought or not, the vblanks of the loading and of the first round). `--cov` takes
`build/wii-host-cov/ps2check_tekken5` (a build with `-DCMAKE_CXX_FLAGS=-DPS2_COVER`) and writes the code each stage's
run went through to `build/sweep/cover/stage_NN.txt`. The file's header has the options.
