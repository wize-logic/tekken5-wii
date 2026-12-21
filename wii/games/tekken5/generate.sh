#!/bin/bash
# SPDX-License-Identifier: MIT
# Tekken 5 (SLUS-21059): the game's translation for this title's runner, from the disc alone.
#
#   wii/games/tekken5/generate.sh <game data folder> <out folder> [VAR=value ...]
#
# <game data folder> (never in the repository) holds the disc: disc.iso, and disc/SLUS_210.59 (the boot program, a
# file of the disc). The code the boot program unpacks from the disc's archives (two modules at 0x1F0180 and
# 0x488000) is taken out of disc.iso by tools/tk5_archive.py, and eerecomp searches all of it for code; the vector
# units' programs are found in it by wii/tools/vu_static.py and compiled by vurecomp: nothing comes from runs of the
# game. (The IOP's compiled blocks, iop_blocks.cpp, are not made here: they only speed up the IOP's interpreter.) Optional in the folder: hot_entries.txt (calls counted by a profile: which entries a unit
# compares first, a matter of speed only).
# The host functions' lists (tekken5_ee.txt first, then every tekken5_ee_<what>.txt but those whose name matches
# SKIP, a pattern for grep -E) are joined into <out folder>.natives.txt for eerecomp --natives, each list's functions
# the fight module's (its image line before every list) unless the list names another image. The units held in
# registers are this folder's hot_units.txt. EERECOMP names the translator (default build/tools/eerecomp);
# VAR=value pairs go into its environment.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
data=${1:?the game data folder}; out=${2:?the out folder}; shift 2
lists=$(ls "$here"/tekken5_ee_*.txt | grep -Ev "${SKIP:-^$}" || true)
{
    cat "$here/tekken5_ee.txt"
    for list in $lists; do
        echo "image a_001F0180_TK5DATA3_05"
        cat "$list"
    done
} > "$out.natives.txt"
rm -rf "$out.modules"
python3 -I "$here/tools/tk5_archive.py" ee-images "$data/disc.iso" "$out.modules" > "$out.log"
hot=(); [ -f "$data/hot_entries.txt" ] && hot=(--hot-entries "$data/hot_entries.txt")
# (cover.txt, beside this script: the stretches of code that fights run with a -DPS2_COVER build began, the files
# its PS2_COVER_OUT named joined with sort -u; what they do not name leaves the hot units for MEM2 on the Wii)
[ -f "$here/cover.txt" ] && hot+=(--cover "$here/cover.txt")
# (far.txt: every run's lines, the boot's and the menus' too, with " F" where a stretch's loads and stores left main
# memory: the stretches that ran and never did get their loads and stores without the test, eerecomp --far)
[ -f "$here/far.txt" ] && hot+=(--far "$here/far.txt")
env "$@" "${EERECOMP:-$root/build/tools/eerecomp}" "$data/disc/SLUS_210.59" --aot "$out.modules" \
    --vu0-flags-readers "${hot[@]}" --held-units "$here/hot_units.txt" --natives "$out.natives.txt" --out "$out" >> "$out.log" 2>&1
tail -1 "$out.log"
# The vector units' programs, found in the same code (wii/tools/vu_static.py: where the game uploads them and which
# entries it starts; --bal: the kernel's subroutines too, which the list readers start as programs of their own)
rm -rf "$out.vu"
rm -f "$out"/vu1_*.cpp
python3 -I "$root/wii/tools/vu_static.py" --bal -o "$out.vu" "$data/disc/SLUS_210.59" "$out.modules"/*.bin > "$out.vu.log" 2>&1
# The kernel's routines (below 0x2800) are started by the words of a model's list, which are the models' data, not
# code: a routine only some stages' lists name (0x0790, the moonlit field's) is no call's or jump's target anywhere.
# --wide takes every stretch after a jump as an entry; of those, the kernel's are added (the shaders' own would be
# 130 programs more that nothing starts). Without them such a routine ran in the interpreter: a quarter of a frame.
rm -rf "$out.vuw"
python3 -I "$root/wii/tools/vu_static.py" --bal --wide -o "$out.vuw" "$data/disc/SLUS_210.59" "$out.modules"/*.bin > "$out.vuw.log" 2>&1
for image in "$out.vuw"/vu1/*.bin; do
    name=$(basename "$image"); entry=${name##*_}; entry=${entry%.bin}
    if [ $((16#$entry)) -lt $((16#2800)) ] && [ ! -e "$out.vu/vu1/$name" ]; then cp "$image" "$out.vu/vu1/$name"; fi
done
rm -rf "$out.vuw"
"${VURECOMP:-$root/build/tools/vurecomp}" "$out.vu/vu1" "$out" --vu0-dir "$out.vu/vu0" --fast >> "$out.vu.log" 2>&1
tail -1 "$out.vu.log"
# What each model shader computes (tools/shader_kinds.py: the table tekken5_vu1.cpp draws the shaders no hand-written
# body stands for by)
python3 -I "$here/tools/shader_kinds.py" "$out.vu/vu1" "$out" | tail -1
