# tekken5-wii

Tekken 5 (USA, SLUS-21059) for the Wii: the PS2 game's code translated ahead of time into one Wii DOL, with the rest
of the PS2 supplied by a runtime and the Graphics Synthesizer replaced by a renderer on GX. Goal: 60 fps and the
right picture on a real console.

Nothing from the game is in this repository: no disc files, no translated code, no dumps or frames. You build it
from your own disc.

- [`wii/README.md`](wii/README.md): the port, how to build it and run it on a console, and where its speed stands.
- [`wii/games/tekken5/`](wii/games/tekken5/README.md): what is written for Tekken 5 alone.
- [`docs/ps2-native-recomp.md`](docs/ps2-native-recomp.md): the recompiler this grew from.

Started in [ps2-native-recomp-wii](https://github.com/wize-logic/ps2-native-recomp-wii), a fork of
[ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp), itself built on
[ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) by Samir Nuri (all MIT). The Wii layer under `wii/wl`
is copied from [WiiLibs](https://github.com/wize-logic/WiiLibs) (MIT).
