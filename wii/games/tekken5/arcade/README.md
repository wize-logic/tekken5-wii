# Tekken 5: Arcade History and Devil Within (placeholder)

The disc holds five more games, each a PS2 program of its own: the three Tekkens and StarBlade of the Arcade History
menu, and "Tekken: Devil Within" of the main menu. None is translated yet: the work now is Tekken 5 itself. Choosing
one stops the runner with a screen that names the game
(`arcade.cpp`, `host/title.hpp` `other_program`), where it used to stop with "program asked to run another
executable".

| Game | On the disc | Linked at, entry | Unpacked |
|---|---|---|---|
| Tekken | TK5DATA3 entry 0 (LZ-packed ELF) | 0x100000, 0x100134 | 1.5 MB |
| Tekken 2 | TK5DATA3 entry 1 | 0x100000, 0x100134 | 2.7 MB |
| Tekken 3 | TK5DATA3 entry 2 | 0x100000, 0x16F61C | 8.4 MB |
| StarBlade | TK5DATA3 entry 3 | 0x100000, 0x10001C | 1.5 MB |
| Devil Within | TK5DATA3 entry 4 | 0x100000, 0x10069C | 3.1 MB |

How they run: Tekken 5's main module calls LoadExecPS2 (0x2ED63C) on `TK5DATA4.BIN`, the arcade launcher, an ELF at
0x1E00000 (entry 0x1E0001C); the launcher reads the game's packed ELF to 0xA00400, unpacks it (the game's LZ,
`tools/tk5_archive.py`), and runs it; the game's own `argv[1][2]` choice is '1', '2', '3', 's' or 'd'. Their files:
Tekken 1 to 3 share TK5DATA3 entry 7 (a named file system), StarBlade TK5DATA3 entry 8, Devil Within TK5DATA2 (its
directory is in its ELF at 0x362900). The formats are in `tools/tk5_archive.py`'s header.

What doing them takes, later:

- each program translated from the disc like Tekken 5 (`tk5_archive.py extract --only TK5DATA3 --kinds ee-elf`, then
  eerecomp on the ELF), with its own vector programs (`wii/tools/vu_static.py`: Devil Within gives 146);
- on the Wii, a DOL of its own for each (the memory holds one game's code: Tekken 5's is 21.7 MB) and a hand-over
  between DOLs for LoadExecPS2: the runtime already stops with the request (`ps2::exec_request`), so a runner can
  start the right DOL with the arguments, and start Tekken 5's again when the game exits back;
- Tekken 2's files include `flash00.0`, which holds R3000 code (most likely the arcade board's program): how the PS2
  program uses it is to be looked at before its translation is planned.
