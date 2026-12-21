# Wii port

A recompiled PS2 title as one Wii DOL. The EE code is translated ahead of time (nothing is compiled on
the console), the runtime supplies the rest of the PS2, and the Graphics Synthesizer is replaced by a
renderer on GX rather than emulated. First title: Tekken 5 (USA), target 60 fps in Dolphin.

Nothing from a game is committed: no disc files, generated code, dumps or frames.

## Layout

What is the same for every game and what is written for one are kept apart: nothing outside `games/` knows which
game runs.

| Path | What |
|---|---|
| `wl/` | modules copied from [WiiLibs](https://github.com/wize-logic/WiiLibs) (MIT): `base`, `codec`, `platform` (libogc backend, host backend), `gxsoft` (GX drawn in software on the host) |
| `gs/` | the Graphics Synthesizer on GX (`gx_gpu.cpp`): the runtime's drawing backend |
| `iop/` | the sound chip's mixing in paired singles |
| `host/` | the runner (`main_wii.cpp`: the DOL) and its launcher's screen (`launcher.c`), the headless checker (`check_main.cpp`), the disc reader, the linker script, `title.hpp`: what a title's own code is to the runner, and `title_none.cpp`: none |
| `games/<title>/` | a title's own code and its `CMakeLists.txt`: hand-written vector unit programs, readers of its display lists, functions of its EE code as host code and their lists, its hot units. `games/tekken5/` is the first |
| `cmake/` | WiiLibs' build helpers, the ppc-be toolchain file, `Ps2Title.cmake` (`ps2_add_title`: a runner from a translation and a title's code) |
| `tools/` | `dolphin_run.py` (headless Dolphin runs), `qemu_icount.py`, `png_compare.py`, `wl_profile.py`, `profile_groups.py`, `ps2_disc.py` |

## Building

    export DEVKITPRO=/opt/devkitpro
    cmake -S wii -B build/wii-host -G Ninja <titles>                                    # x86-64, for checks
    cmake -S wii -B build/wii-be -G Ninja -DCMAKE_TOOLCHAIN_FILE=wii/cmake/powerpc-linux-gnu.cmake <titles>
    cmake -S wii -B build/wii-dol -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Wii.cmake <titles>

The libraries `ps2rt` (the runtime with GX as the GS) and `ps2host` (the runner's pieces) are built in every case
and hold no game's code. `<titles>` says which runners there are:

- **The generic runner**, any game as it was translated and nothing more: `-DPS2_GENERATED=<folder eerecomp and
  vurecomp wrote>` makes the targets `ps2wii` (on the Wii `ps2wii.dol`) and, off the Wii, `ps2check`.
  `-DPS2WII_TITLE=<name>` is its folder on the SD card (`sd:/ps2/<name>`), `-DPS2_TITLE_FLAGS`, `-DPS2_HI_SHARE`
  and `-DPS2_HOT_UNITS` as below.
- **A title's runner**, with the code written for that game: each folder of `games/` has its own switch.
  `-DPS2_TEKKEN5_GENERATED=<folder>` makes `ps2wii_tekken5` (`ps2wii_tekken5.dol`) and `ps2check_tekken5`. Its
  translation is not the generic one: it calls the title's host functions, so it is made with their list
  (`games/tekken5/generate.sh <game data> <out folder>`, which joins the lists and runs `eerecomp --natives`).
  The title's `CMakeLists.txt` names its sources, how they are compiled, its hot units and its own switches
  (`PS2_TEKKEN5_FLAGS`, `PS2_TEKKEN5_HI_SHARE`, `PS2_TEKKEN5_HOT_UNITS`, `PS2_TEKKEN5_EE_FILES`) and calls
  `ps2_add_title` (`cmake/Ps2Title.cmake`).

Both can be in one build folder; the programs are written to its top.

A new title is a folder `games/<name>/` with a `CMakeLists.txt` that calls `ps2_add_title(<name> GENERATED ...
SOURCES ...)` and sources that define `ps2wii::title::name`, `display_name`, `start` and `report` (`host/title.hpp`): `start`
registers what the title has with the runtime (`ps2::vu::register_programs`, `ps2::vif::set_hook`,
`ps2::dmac::set_list_hook`); host functions for its EE code are found by the translation through eerecomp's
`--natives` list.

The Wii has no room to build all of a game for speed: `tools/profile_groups.py <elf> <profile.txt> <vblanks>
--hot-units hot.txt` lists the units a profile found busy (the runner's `--profile first:vblanks:hz` writes one), and
the hot units' list (`-DPS2_HOT_UNITS=hot.txt`, a title's `HOT_UNITS`) builds those with their loads, stores and
vector instructions in place; the others are built small.

`eerecomp --hot-entries <file>` takes the functions called most (the file a run of an `eerecomp --count-calls`
build writes with `PS2_CALL_COUNTS=<file>` set) and compares for a unit's few commonest entries before the switch
that every entry goes through: a jump through a table is one Dolphin looks up each time.

`eerecomp --held-units hot.txt` (the same list) keeps the guest's registers in locals of a unit's function from
block to block in those units: they are written back to the Cpu only where the code calls or leaves, and read only
where it is entered or a call comes back. With the calls counted (`--hot-entries`), a function that calls nothing
and is called often is written again where such a unit calls it. The other units write the registers back at every
label, which is smaller code.

`eerecomp --natives <list>` names functions of the game that a title has its own code for (`ps2/ee_native.hpp`;
Tekken 5's are `games/tekken5/tekken5_ee.cpp` and the files `tekken5_ee_<what>.cpp` beside it): where the game
calls one, the translation calls the host's function. The list is `games/tekken5/tekken5_ee.txt` with the
`tekken5_ee_<what>.txt` files behind it (`generate.sh` joins them).
A line says which registers the function reads and writes and which it leaves with values nothing reads again; the
caller writes back and reads again only those. On the PC, `PS2_EE_NATIVE_CHECK=<n>` runs the host's function and
the translation from the same state and compares memory, registers and the count of instructions (the first 64
calls of each and then every n-th), and `PS2_EE_NATIVE_POISON=1` fills the registers a line calls dead after every
call: a run that draws the same frames has not read them. A new function goes in with both runs clean.

`ioprecomp <blocks.txt> --out <the same folder>` writes the IOP's hot blocks as C++ (`iop_blocks.cpp`): the blocks
of the IOP's interpreter that a run on the PC with `PS2_IOP_BLOCK_DUMP=<blocks.txt>` found, each a function that
does what the interpreter does with the same words. The interpreter calls it where it finds those words at that
place and interprets the rest (`ps2/iop_blocks.hpp`; `PS2_IOP_NATIVE=0` interprets everything). A block's words are
compared with the IOP's memory again only after a write where they lie: whatever writes that memory outside the
interpreter takes its pointer from `iop::ram_w` (`iop/iop.hpp`), and `PS2_IOP_CHECK_BLOCKS=1` on the PC compares
every block every time, to find a writer that does not.

## The launcher

Started from the Homebrew Channel, the runner shows a launcher before the game (`host/launcher.h`, in the way of
melee-wii's and Nookery-Wii's): Start, Sound (`--sound`), Frames (auto skip or every frame: `--draw-every auto` or
`1`), a Diagnostics tick box and Exit, moved through with a GameCube controller, a Wii Remote (sideways; upright
with a Nunchuk) or a Classic Controller; HOME goes back to the loader. Diagnostics is `--census`, `--report-every
60` and the hardware counters (as an empty `hwcount.txt` would arm them). The choices are kept in
`sd:/ps2/<title>/launcher.txt` (sound, every_frame, diagnostics as `key=0|1`; a missing or damaged file gives sound
on, auto, no diagnostics). A run with `--net` (the network runs of `tools/wii_net_run.py`) or `--no-launcher`
(arguments or `config.txt`) has no launcher, and what the arguments or `config.txt` say explicitly wins over its
choices. `--launcher-press <frame>:<button>[+<button>]` (up down left right a b start home; frames of the
launcher's screen, a retrace each) presses its buttons for a test in Dolphin.

## Speed

### On the console

The real Wii is the judge (Dolphin charges a cycle an instruction and nothing for memory; the console's time is
mostly its caches'). `tools/wii_net_run.py` sends a build to a Wii in the Homebrew Channel and brings back its log;
the runner's `hwcount.txt` counters report the frame's time and the processor's stalls every half second.
Tekken 5's story fight from power-on: 31.1 ms a frame on 2026-11-17, 25.2 ms (40 a second) on 2026-11-19; the goal
is 16.7.

What a frame costs is counted exactly by the step census (`--step-census <vblank>:<frames>`,
`wl/platform/stepcensus.h`, `tools/step_census.py <elf> <files> --groups <file>`): the thread is single-stepped and
every instruction's line of code and every load's and store's line of memory are marked. A fight's frame: 11.4
million instructions, 1.7 MB of code and 2.5 MB of memory touched, through a second-level cache of 256 KB; a line
from MEM1 costs about 49 cycles, from MEM2 about 153. So the build keeps what a frame touches in MEM1:

- A **cover** (`games/tekken5/cover.txt`): the stretches of straight code that fights ran, written by runs of a PC
  build with `-DCMAKE_CXX_FLAGS=-DPS2_COVER` (`PS2_COVER_OUT=<file>`, joined with `sort -u`) and read by
  `eerecomp --cover`. A unit none of whose code ran goes to MEM2 whole; every other unit is divided by the
  compiler (`PS2_COLD_BLOCKS`: `-O2` in `-Os`'s ways, `-freorder-blocks-and-partition`, r12 and CTR kept free for
  the linker's islands) and only what ran stays in MEM1. A stretch the cover missed still runs, from MEM2.
- The EE's memory **by pages** (`PS2_RAM_PAGES`, `host/guest_mem_wii.c`): mapped by the page table at 0x30010000,
  4 MB of it in a pool of MEM1; the pages a frame uses are found by their referenced bits and moved into the pool.
  Dolphin does not start such a build (`-DPS2_RAM_PAGES=OFF` for it).
- The scratchpad, the skinning's vertices and the kept parts' records in MEM1.

The heap is what limits the build: a fight leaves 1.5 to 2 MB free, and the code is 24 MB (15 MB of it never ran).

### In Dolphin

The measure is the console's own time: a vblank of the game must cost the Wii's processor no more than 16.7 ms at
Dolphin's stock clock (no CPU clock override), every frame drawn. The runner's report line gives it (vblanks a second
of the console's clock), and `--profile first:vblanks:hz` with `tools/profile_groups.py` says where it goes.

Tekken 5's fight, with sound (`--sound --iop-delay-floor 8000`), by the work a vblank (the console's time less the
wait for the display; 16.7 ms is the display's rate): the end of the first round and its replay 15 to 16 ms, the
second round's fight from its own save state 15.8 ms. In a run that goes on from the first round into the second,
1 second of 59 is over 16.68 ms, by three hundredths (16.71 ms, 59.9 a second), and the second round's first three
are just under it (16.5 to 16.6); the mean is 15.2 ms. It was 69 ms without sound.

Those figures are the fight's, from its save states; the other fights' states are 14.75 to 15.0 ms, the story
battle's stage (the waterfall) 16.8 ms (56 to 60 vblanks a second). Started from power-on with a script of presses
(no memory card, the story battle chosen) the Wii runner draws the loading screen at 10 to 13.4 ms a vblank and the
loading game after it (StarBlade, its own program in the second module, `tekken5_ee_starblade.cpp`) at 12 ms,
passes the memory card prompt (6 ms), plays the opening movie with every picture at 14 to 16.8 ms (`runtime/src/ipu/
mpeg_native.inc`: Sony's libmpeg decoded on the host, its pictures written as Y, Cb, Cr planes the TEV converts,
each call's work shared with the next picture's; B pictures are passed over only while the Wii falls behind the
stream; its first seconds 57 to 59 vblanks a second, then 60), goes through the menus (3 to 12 ms) and the cutscene
before the fight (13 to 14.5 ms) into the story battle's fight, 16.65 ms on average there and 18.3 in its worst
second (heavier than from a save state: the heap a boot leaves holds the kept parts' room at its least), with the
heap 0.9 MB free at least. The work a vblank is a mean: a scene whose frames are uneven (the movie's I and P pictures were twice a B
picture's) can miss retraces under 16.7 ms, so the vblanks a second are looked at as well. What the heap holds is said when an
allocation fails (`[gx] holds:`), and `PS2_GX_STATS=1` says it every sixty frames. At the display's rate the vblanks a second
no longer say what is to spare: the report's "display: N us waited a vblank" is the time a finished frame waited for
a buffer of the display, and the work is the rest. The build option `PS2_SPANS` counts the console's time in named
stretches of the runtime (`ps2/spans.hpp`; it costs up to 2 ms itself), with the steps of a list's way through
`body_hook` and `whole_draw`, of a texture's bind and of an upload as "span of" lines, and with `T5_PART_STATS=1`
what became of the model parts and lists (taken, made, whole, the usual way and why); `--profile
first:vblanks:hz:callers` samples it. By part, roughly, from the samples of the second round's first seconds: the
host functions that stand for the game's own 3.6 ms, the game's translated code 2.4, GX's state, textures and calls
3.2, the lists read and drawn from their tags 2.1, the fighters' skinning 1.4, the DMA and the VIF 0.8, the IOP 0.6,
the sound chip 0.5.

The Wii's time is the instructions it runs (Dolphin charges a cycle for most, five for an integer multiplication,
forty for a division, one for a float's), so what was once done for Dolphin's translator on the host (sums in double
precision, a test on stored bits) cost the console time and is gone. The runner's memory is nearly all taken (the
program is 21.5 MB of code): the hot units with `-O2` are 1.8 MB more than the heap has.

On a Wii the Homebrew Channel starts `apps/<title>/boot.dol`, which is `ps2wii_loader.dol` (`wii/loader`): the runner
itself (`program.dol` beside it, 24 MB for Tekken 5 with a code section in MEM2) is more than the Homebrew Channel
lists or loads, so the loader reads it into MEM2, shuts libogc down and puts its sections in place from the top of
MEM1 (`go.S`); HOME in the game still goes back to the Homebrew Channel.

Network runs (`tools/wii_net_run.py`) need the Homebrew Channel only once a session. Its network start can fail with
no second try, which left the Wii out of reach in the middle of a series of runs. So a loader started for a network
run (`--program=net:<port>`) is also sent its own DOL. It keeps that copy in MEM2 below the crash mailbox (0x93370000 to
0x933d0000, `wl/platform/return_area.h`) and puts a reload stub of its own at 0x80001800 (`loader/return_stub.S`,
keeping the Homebrew Channel's). Every way out of the runner, an exit, a crash's reload, a GPU hang's and the watchdog's,
then starts the loader again. The loader reloads IOS, starts the network with no limit on tries, and waits for the next
run on the same port. `wii_net_run.py` sends a run straight to a loader that waits, its arguments over that connection;
otherwise it uses wiiload through the Homebrew Channel. A network run also has a watchdog: no guest vblank for 30 s
goes the same way back. The reset button, while the loader waits, puts the Homebrew Channel's stub back and returns to
it. The runner keeps its MEM2 arena below the area while a loader is kept there (384 KB less heap).

The SD card holds the whole disc, as it does to play the game: `tools/ps2_disc.py split <iso> sd:/ps2/tekken5
--piece 1G` writes disc.000 to disc.004 (4.48 GB, FAT32's files under 4 GB), which the runner reads by the prefix.
A pack of the sectors some runs read (`tools/ps2_disc.py pack`) is smaller, but another way through the game reads
outside it ("sector N is not in the pack") and goes on with zeros: a VS screen whose movie never comes, a division by
zero in the sound code (a break at 0x365588).

What brought it from 69:
- a model's vertices go to GX's transform unit as they are, with the game's matrix and lights (`gs.hpp`,
  StripTransform), and a model's part is taken whole from VIF1's stream, without unpacking it into VU1's memory
  (`vif.hpp`, Hook; `games/tekken5/tekken5_vu1.cpp`, part_hook): 750 of a fight frame's 795 parts, the ones marked for the
  game's clipper and the ones whose texture moves among them. A part no bone moves is a GX display list made once and
  called again; a part bones move is skinned in paired singles into an array GX reads by a kept list of indices;
- the frame's copy onto the shown field (a VU1 program that sends a grid of 280 pairs of sprites) is two sprites;
- the EE's registers stay in locals of a unit's function across its blocks, and small functions that call nothing
  are written again where they are called (`eerecomp --held-units`, `--hot-entries`);
- a DMA tag's words and its data reach VIF1 in one call (a game's lists are thousands of small tags a frame), a word
  of a hardware register goes straight to its handler, and nothing asks for the thread's role where the vector unit
  has no thread of its own;
- the IOP's hot blocks are C++ (`ioprecomp`), and a voice of the sound chip nobody hears steps a block at a time;
- what Dolphin charges more than a cycle for is kept out of what runs thousands of times a frame: a division is
  forty cycles and a multiplication five (the dispatcher's unit lookup, the textures' hash, a DMA register's channel);
- a palette's load reads the backend's own table and is known by a key, where the layer below copied and compared
  the 512 bytes of each of the hundred palettes a frame binds in turn.
- a model's list is read where the DMA's tags point (`dmac.hpp`, ListHook; `games/tekken5/tekken5_vu1.cpp`, body_hook): its
  setup commands are gathered from the tags' data and the setup program's walk runs on them, with no round of the
  DMA and the VIF for each tag and nothing unpacked to be read back;
- functions of the game are host code where that is shorter than their instructions (`eerecomp --natives`,
  `games/tekken5/tekken5_ee.cpp`): the ones that move quadwords through 128-bit registers and compare them with the MMI
  instructions gain most, a function of plain vector sums little (the translation's are paired singles already).
  The renderer's way from a model to its lists is host code from the top (a model, its groups and their tests
  against the view, a part, its list's head, bones, lights and registers): a host function calls the next as such,
  and reaches the scratchpad, where the lists are built, in place. A host function that calls the game's own
  (`ee::call_guest`) pays the dispatcher for it, so one whose work is mostly such calls gains nothing by itself;
- a list leaves the scratchpad by a copy where the game programs the DMA from the scratchpad for it (ten accesses
  of hardware registers for each of a frame's 270 lists): the channel's registers are left as they were;
- the parts of one model list share its setup: only the first looks up the shader, writes the GS's registers and
  opens GX, a later one that is kept is its skinning and its list's call; and the shader a list brings is not put
  into VU1's memory until something runs a program there (`vif.hpp`, set_program_watch): the part knows it by where
  its code lies in the game's memory;
- a highlight shader's parts are lit by the transform unit like the lit ones, without the highlight the game adds
  from every vertex's alpha (`T5_HIGHLIGHTS=1` works the colours out as the console does): the port is asked to look
  like the game, not to be the console;
- a run of the first vector unit's sums is one piece of paired singles with its registers kept in the processor's
  from one sum to the next (`eerecomp`'s vu_run, `PS2_VU0_RUN` in `ps2/vu.hpp`): a sum that writes single lanes was
  a helper working lane by lane, the commonest kind in the game's physics. `-DPS2_VU0_RUNS=2` builds the runs and
  the calls they replace and compares what both leave, run by run, on the console itself: the PC's build has only
  the calls, so that is where a change to the runs is checked (the report line `[vu0-run] n runs compared, 0 differ`).

- a list all of whose parts are kept GX lists is drawn from its DMA blocks (`games/tekken5/tekken5_vu1.cpp`, whole_draw):
  the matrix, the lights, the material and the GS's registers are read where the tags point, the bones go to where
  the skinning reads them, each part's list is called; VIF1, VU1 and the part hook are left out. What a list is
  (which kept part stands where in its stream, under which shader) is written down while it goes the usual way;
  98 % of a fight's kept parts are in such lists, a clipped model's among them. `T5_WHOLE=0` turns it off;
- an environment map's part (lit_env) is lit by the transform unit, which makes the texture's coordinates from the
  normals (`WL_GX_DIRECT_TG_NORMAL`), with a TEV stage that doubles the lit colour and holds it to 1 before the
  texture, the shader's hold at 128 (`T5_ENV=cpu`: colours and coordinates for every vertex of every frame);
- the sprite shader (the fight's bars, numbers and effects, 44 lists a frame) is host code, and its lists are drawn
  from their tags like a model's (`T5_SPRITES=shader`, `=0`);
- forty more functions of the game are host code (`games/tekken5/tekken5_ee_*.cpp`): the fight's wall tests and its small
  matrix and angle library, the decoding of a packed motion frame, the stage's near-list and floors, what links a
  list to its texture or among the sorted parts, the sorted parts' flush, a sprite's list, the blocks a list refers
  to. Those the renderer's own host functions call are called as such;
- a small picture's GX image is kept by its content like a large one's (a font's glyphs were made again every frame);
- `--iop-delay-floor <microseconds>`: an IOP thread that asks to sleep for less sleeps that long. Tekken 5's sound
  driver looks at its queue every 200 microseconds, eighty times a frame, which was most of what the IOP ran; with
  2000 the sound chip's output over ten seconds of the fight is the same sample for sample (PC, `PS2_DUMP_AUDIO`),
  with 8000 it differs by 0.2 of 9400 RMS in the last half second;
- `--sound`: the sound chip's output goes to the Wii's audio (AESND's stream voice). The chip's voices are then
  mixed, in floats: a voice's sample is a dozen instructions in paired singles (`iop/spu2_mix_wii.S`: a quantised
  load brings two neighbours in as floats, left and right are one register), a block of its samples is decoded with
  a table and two multiply-and-adds, the reverb runs on a ring of floats of its own, and a voice whose envelope's
  next step is not due takes its samples with one level. What the game can see of a voice is the whole numbers'
  code as before (`PS2_SPU2_FLOAT=0`: all of it);
- sums and products are kept as the processor makes them (`PS2_FP_LOOSE`, and `PS2_NATIVE_LOOSE` for the host
  functions): the test for an infinity or a NaN after each was three instructions, most of a matrix product.
  Quotients and roots keep it; comparisons stay the console's order (the processor's own compare changes the fight);
- the host functions' matrix products are paired singles (`games/tekken5/tekken5_ee_wii.S`), a skinned vertex goes through
  one matrix, the bones' weighted and summed, and the natives and the runtime are built with `-O3`;
- a part after a model's first is one call into the GX layer (`wl_gx_direct_part_again`: the arrays' cache lines
  written back, their two addresses and the list's call as bytes into the FIFO), a palette has a place among GX's
  eight and is not loaded again while it holds it, and a whole list is known by the programs it runs, not by all
  that VU1 holds (the effects' shaders come and go at 0x2800);
- what is kept of the models (their display lists, a skinned part's vertices) may hold what the heap can spare,
  1.5 to 2.5 MB (it had 1.5, which one fight fills, and made parts anew every frame once the view turned); a whole
  list not in the table takes the place of the one not drawn for longest, not of whatever stood first; the display
  lists' two rooms are taken as the runner starts, so that MEM1's rest is not lost to the heap;
- the dust about the fighters' feet (a shader of its own, `coloured_plain`) goes through the transform unit like
  the other parts, except where a square of it comes nearer than the nearest depth (`T5_COLOURED`);
- the sound chip works in batches of 64 samples;
- Tekken 5's movies (Sony's libmpeg 3.0) are decoded on the host (`runtime/src/ipu/mpeg_native.inc`, bound at
  sceMpegGetPicture): the bits through the IPU's input as the game's callback feeds it, its VLC tables and CSC, an
  integer IDCT, the library's buffers and picture order; the output written as GX tiles in the game's own buffer,
  which the GS's backend takes as textures when the game uploads them (`gs::host_picture`), and the MMI byte and
  halfword operations a word at a time for what of the game's code still uses them. 155 ms a vblank to 17;
- a GS blend by the destination's alpha is GX's by the EFB's (RGBA6), so a stage's ground layers blend as drawn;
- the display lists' rooms are 640 KB each (the story stage fills 552), the kept parts are looked for in sixteen
  places, the angular reflection map of the story stage's water and the fighters' elliptic angle limits are host code;
- a hundred and sixty of the game's functions are host code by now (`games/tekken5/tekken5_ee_*.cpp`): the fighters'
  dynamics, bones and logic, the camera, the HUD's text. One that only repeats the game's sums gains nothing; one
  that folds the calls and keeps its values in locals does.

Where the runtime's own time goes is best found by timing a stretch's steps on the console's clock
(`ps2::spans::KeySpan` in a `PS2_SPANS` build, the report's "span of" lines): the sampled profile gives a caller's
cost to the small routines it calls (under Dolphin a sample falls where a block of the translator starts: the time
of a leaf that is one block goes to whoever called it). Under Dolphin the clock moves at the ends of the translator's blocks, so a step
of a few dozen instructions reads as nothing or as its neighbours' time: steps of a microsecond and more are right,
and their sum is.
The Wii's heap is nearly full: the kept parts hold 1.5 MB at most, and the modules' code checks are numbers for
blocks of words (3 MB less than a word and its offset each).

What Dolphin's host pays is a second, different question (`tools/dolphin_hostprof.py`, the runner's `--host-cost` and
`--mem-cost`): with the clock override at 400 % the same fight takes this PC 18.3 ms a vblank. Work done for the host
alone (a store `stwbrx v,0,p` goes to Dolphin's interpreter; scalar doubles beat paired singles there) does not count
towards the console's time.

`--draw-every auto`, the runner's default, leaves a frame undrawn when the one before it ended late, so the game
keeps its speed where the console cannot draw every frame; `--draw-every 1` draws them all. The runner has no sound
yet: the sound chip's voices run as the game sees them, and nothing is mixed while nothing takes the sound
(`PS2_SPU2_MIX=1` mixes all the same).

## Commits

    <area>: <what changes, imperative, at most 72 characters>

    <body only when the reason or a measurement is not obvious from the subject, wrapped at 72>

Areas: `wii` (runner, build), `gx` (the GS replacement), `runtime`, `recomp`, `vu`, `tools`, `docs`.
One finished task per commit; no trailers.
