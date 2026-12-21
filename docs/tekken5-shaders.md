# Tekken 5's VU1 shaders: families, parameters, recognition

Working document (2026-11-16). Input: the 147 VU1 images with entry 0x2800 or 0x2810 that `wii/tools/vu_static.py`
found on the disc (`generated/tekken5.vu/vu1`). The tools that make it, run by the title's generation:
`wii/tools/vu_sym.py` (the symbolic executor, generic: `vu_sym.py <image.bin> --entry 0x2800 [--select 47.z=1]`
prints a middle vertex's packet words) and `wii/games/tekken5/tools/shader_kinds.py <vu1 dir> <out dir>
[--json families.json]` (this engine's classification: writes `tekken5_shader_kinds.inc`, a `t5::ShaderKind` row
for each of the 127 model shaders, and with --json every image's family, parameters and paths).

## Summary

* "Code" below is the hash `Refused::note` prints for T5_PART_STATS: FNV-1a 32 over the 0x180 bytes from the entry.
  It is **not unique per function**: eight codes are shared by two images, and in six of those pairs the two images
  differ in function (cull on in one, off in the other: F79EF1E4, 9325F245, C060C34F, E4F10D0B, C146F7B6,
  93179CBC). A table keyed by this code alone would mis-draw.
* 147 images = **127 model shaders** in the strip format the engine's models use, **9 effect shaders** of other forms,
  the sprite and screen-copy programs, and **7 images that are not shaders** (skinning routines the extractor placed
  at 0x2800 by guess).
* The 127 model shaders are the output of **one shader generator** with a handful of independent options. Grouped by
  what the colour is made of they form 9 families: `lit` 32, `highlight` 24, `specular` 20, `flat` 20, `coloured` 17,
  `coloured_ambient` 4, `hair` 4, `projected` 4, `lit_env` 2. Every one of them transforms the position the same way
  (VF28-31, divide by w), makes the same six clip tests and has the same fog/no-draw word; they differ only in
  colour, alpha, texture coordinates, cull, the extra lights, and an edit of the packet's TEX0.
* 13 images match an existing body by its CRC (the 11 model bodies, sprite, screen_copy). No other image is the same
  function as an existing body to the bit, but **five are the same function except that they clear TEX0.TCC** in the
  packet head (CCEC91FC=lit_fog, 1D29AA57=lit_cull, D5C2F438=coloured_fog/cull, 5918A10B=coloured_plain,
  46D70315=flat_fog), and many more differ from an existing kind in **one parameter** (see "Existing bodies").
* The story stage's four unmatched shaders are ordinary members:
  `EB1867C1` (9F2205DF) = coloured_fog with ST from vertex quadword 4; `2BC962B9` (933DEE2F) = flat_fog with ST
  from quadword 4; `18E2E1F3` (4677CA9C) = coloured + cull with an *angular reflection map* (ST computed from the
  normal, the eye place M54 and the matrix M4-7, with EATANxy); `F1B8FBAE` (0EBDA4E0) = flat + cull with the same
  reflection map. `089E6292` (DD8D4E47, the KO second's clip-pass shader) = flat + cull with a projected texture
  (texture matrix in quadwords 32-35).

## Method

A symbolic executor of VU1 micro code (`wii/tools/vu_sym.py`): integer registers and control flow
concrete, float data symbolic (expression DAGs), pairs executed with pair semantics, VF reads stalled on FMAC
latency 4, Q/P/MAC/clip flags visible after their latencies (DIV 7, RSQRT 13, EFU per op, flags 4). A shader is run
with VI1 = TOP (header w = 6 vertices), VI2 = the output packet; every flag word the prologue branches on (ILW from
a fixed quadword, then IBEQ/IBNE/IBLEZ) is a *selector*, and each shader is run once per selector combination
(values 0, 1, 4). The packet it leaves is grouped into vertices (output stride, input stride inferred from which
stream quadwords each output word reads) and the words of a middle vertex are printed as canonical expressions
(sums and products flattened and sorted, matrix rows abstracted, register names replaced by what the setup program
put there). `shader_kinds.py` turns those expressions into parameters and table rows. Run time for all 147: about 11 s. Checked against the hand-written bodies: lit_fog, coloured_fog/cull/plain, highlight_* and lit_env come
out exactly as their comments in `tekken5_vu1.cpp` describe them.

Names used in expressions (the setup program's walk, `setup_run`, puts the same numbers in registers and memory):
`MATc` = VF28-31 = M0-3 (model to GS); `LROWr` = VF21-23 = M25-27 (light directions, rows: light i is lane i);
`LCOLi` = VF24-26.xyz = M32-34.xyz (light colours); `AMB` = VF27.xyz = M31.xyz; `FOGMIN/MAX/SCALE/OFF` =
VF24-27.w = M46; `FAR` = M24.w; vertex `v.qk` = quadword k of a vertex (five a vertex from VI1 + 1).

## The model shader (all 127)

Inputs per vertex (stride 5 from VI1 + 1, count in VI1's w):
| q | content | used by |
|---|---|---|
| q0 | x y z floats, w: bit 15 = the stream's no-draw flag | all |
| q1 | normal (floats) | lit, highlight, specular, hair, lit_env, env/reflect ST |
| q2 | colour, four integers (ITOF0) | coloured, vcol mod/add, vertex alpha, hair (as a -1..1 tangent) |
| q3 | s t floats | ST = q3 (the stream's `64nn8004`) |
| q4 | s t floats | ST = q4 in 22 shaders (q3 is then not read at all) |

Prologue selectors (ILW from fixed quadwords): **47.z** set: fixed fog word = 47.w for every vertex (all 127; a few
shaders store 47.w = 0x7F0 themselves on that path); **31.w** > 0: point-light path, 31.w lights (38 shaders, the
ones without `dir4`); **40.w**: number of squarings of the highlight term (highlight, specular). Shaders with `dir4`
have no 31.w selector.

Per vertex: P = MAT·q0 (x, y, z, w); Q = 1/w; XYZ = FTOI4(P.xyz·Q); ST = (s·Q, t·Q, Q); fog = FTOI4(clamp(FOGOFF +
FOGSCALE·w, FOGMIN, FOGMAX)) or 47.w; XYZF2.w = fog | (q0.w & 0x8000) | ADC. ADC: the six tests CLIP vs FAR, 0 and
4095.94 (three CLIPs, FCAND 0x010A85: X,Y in [0, 4095.94], Z in [0, FAR]) of the vertex or the two before (history
IADD/IAND 7), or the cull test. Cull: OPMULA/OPMSUB of the last two screen edges (the earlier one negated every
second vertex), FMAND with 0x20 (sign of z) → ADC. Packet: tag at VI2+4 (count|0x8000, y z = M48.y z: NREG 3, ST
RGBAQ XYZF2), vertices from VI2+5, three quadwords each, XGKICK VI2, JR VI15.

Colour (RGB) options, all clamped by MINI 255 (128 in lit_env and two hair shaders), FTOI0:
* `lit`: AMB + Σi LCOLi·max(0, LROW·N)  (three directional lights)
  * `+dir4`: + Σ M35..38 · max(0, (M28..30 rows)·N)  (four more directional lights, always on)
  * `+point4` (31.w path only): + Σ M35..38 · max(0, (Lp − P)·N) · clamp(atten.w·|Lp−P| + atten'.w, 0, 1) / |Lp−P|,
    Lp from M28-30 (lane = light), attenuation pairs in M32-39.w
  * `vcol mod`: AMB + (Σ lights) · q2/128 ; `vcol add`: AMB + Σ lights + q2
* `vertex`: q2 as it is (integers straight into RGBAQ)
* `vertex + ambient`: AMB + q2, no clamp (`coloured_ambient`)
* `flat`: 128, 128, 128
* `hair`: lit + rim (1 − max(V·N,0))² · max(−L·V, 0) + Kajiya-Kay term 1 − (T·H)² with T = q2/128 − 1, H = V + L;
  31.w is *stored* by the shader (3 or 1: how many lights get the term)

Highlight/specular term (eye = M53, a direction, or M52, a place: V = normalize(M52 − P)): R = 2(h·N)N − h,
s_i = max(0, LROW_i·R), squared 40.w times;
* `highlight` (in alpha, with TEX0.TFX set to HIGHLIGHT2 by the shader, `|= 0x18` on the head's TEX0 high word):
  alpha = min(Σ w_i s_i, 255), w_i = factor · max(M39+i .xyz) stored to M59-61.w (factor 4 or 1), or `own`: × q2.w/32
* `specular` (in RGB): + Σ M39..41 · s_i, alpha unchanged

Alpha: `material` = FTOI0(128·M48.w); `vertex*material` = FTOI0(ITOF0(q2.w)·M48.w) (some with min 255, some ×128);
`vertex*M48.z` (the env-mapped coloured ones); `highlight` as above.

Texture coordinates (all ×Q):
* `q3`, `q4`: the vertex's s t
* `env M8-10` / `env M4-6`: m = M·N (rows 8-10 or 4-6), s = 0.5 + 0.5 m.x, t = 0.5 − 0.5 m.y (lit_env's formula)
* `reflect M8-11` (GL sphere map): p = M8-11·P, R = reflect(p/|p|, n), m = 1/|R + (0,0,1)|, s = 0.5 + 0.5 R.x m,
  t = 0.5 − 0.5 R.y m
* `reflect M4-7, eye M54` (angular map about Y): n = M4-6·N, e = M54 − (M4-7·P), R = 2(n·e)n − e,
  r = (2/π)·atan(|R.xz| / |R.y|) (EATANxy), s = 0.5 + 0.5 r R.x/|R.xz|, t = 0.5 + 0.5 r R.z/|R.xz|.
  M4-7 and M54 come from list commands 0x0240 (four quadwords, like 0x0250 for M8-11), 0x02D8 (the eye, M54.xyz)
  and 0x1090, which turns M4-7 and M54 by the command's 3×3 (each c' = c.x r1 + c.y r2 + c.z r3 + (0, 0, 0, c.w)).
  All three are in `setup_run`; a list with 0x1090 is never drawn whole (it turns M54 by what it holds). The flat
  and coloured shaders with this map (the story stage's water, 18E2E1F3 and F1B8FBAE) are table kinds: part_hook
  works the coordinates out for every vertex of every frame (`Angular`), the part never kept (T5_ANGULAR=0: the
  game's way). The game's clipping pass redraws the triangles that cross the near plane its own way, a lighter
  quad over the water near the eye; the transform unit clips them and the map stays smooth.
* `projected M32-35`: (s, t, q) = M32-35·P (setup command 0x06A8 puts the texture matrix there); two shaders use q
  as the GS's Q, two divide s,t by it themselves. These also compute the ADC into the word without a branch and
  write 57.z (the clip-pass request) themselves.
* `fixed point` (59C89481, one shader): q3 + an offset from the direction of M54 relative to (−5500, 7000, −13600),
  i.e. a per-part constant (a texture-matrix translation): a stage's sky.

Head edits (the shader changes the packet head the setup program prepared, before it is kicked):
`TEX0.TFX=HIGHLIGHT2` (|= 0x18 on VI2+2's y: every highlight shader and two hair ones), `TEX0.TCC=0` (&= ~4: twelve
shaders, the twins of ordinary ones), `PRIM=line strip` (the two effect_lines).

Cost in VU cycles a vertex (default path, from the executor's pipeline model: rough): lit 24-47, coloured 27-62,
flat 24-60, highlight 43-74, specular 41-74, hair 98-130; the point-light path adds ~60.

## Existing bodies and the kinds of part_hook

part_hook does not run a shader's arithmetic; it needs to know (`struct Kind`): the look (Lit / Coloured / Flat /
Shiny / Env), cull, for Shiny tint/own/factor (only with T5_HIGHLIGHTS=1), the conditions plain31/plain47, and that
the stream has the layout `parse()` expects. In those terms the 127 model shaders need these parameters:

| parameter | values | what part_hook / GX needs for it |
|---|---|---|
| look | lit (incl. highlight, specular, hair, lit_env), coloured, coloured_ambient, flat, projected | the channel: lights, vertex colour or a constant |
| cull | on / off | `Kind::cull` (exists) |
| extra lights | none, dir4 (M28-30 rows, M35-38 colours), point4 path (31.w) | dir4: four more GX directional lights from memory, not from VF21-27; point4: keep `plain31` |
| vcol | none, mod, add | GX material colour from the vertex (mod; ambient is not modulated on the VU, small difference), add: a second channel/TEV add |
| clamp | 255 / 128 | 128: lit_env only (exists) |
| highlight | none, alpha (eye M53/M52, factor 4/1/own), RGB specular (M39-41) | dropped on the Wii today (accuracy relaxed): highlight and specular shaders draw as lit |
| alpha | material, vertex×material(×128, max 255), vertex×M48.z | the strip's alpha or the vertex alpha times a scale (exists for coloured) |
| ST | q3, q4, env M8-10, env M4-6, reflect sphere M8-11, reflect angular M4-7+M54, projected M32-35, sky offset | q4: `parse()` must accept the ST unpack at +5 (see open questions); env M4-6: the env rows from quadwords 4-6 instead of 8-10; reflect: per-vertex ST on the CPU (or approximate by env); projected: GX texgen from position with M32-35 |
| head edit | none, TEX0.TCC=0, TEX0.TFX=HIGHLIGHT2 | the hook must apply it to the head it writes (it does `|24` for Shiny; TCC=0 is not done anywhere) |
| fog | depth; 47.z: fixed 47.w | `plain47` (exists) |

What an existing body can serve, by family (the full per-shader list is in the tables below, column "nearest kind"):
* **Same function but TEX0.TCC cleared** (one parameter: the head edit): CCEC91FC → lit_fog, 1D29AA57 → lit_cull,
  D5C2F438 → coloured_fog/coloured_cull, 5918A10B → coloured_plain, 46D70315 → flat_fog. Without the edit they would
  draw with the texture's alpha.
* **Only cull differs**: flat without cull (07F2B77F, 13B0BB0C, DE9D056E; FAD29AAA also TCC=0) → a flat_fog row with
  cull false; highlight_own with cull (6602CA41); highlight_coloured with cull is highlight_cull+tint (3F8523F6).
* **Only the highlight's eye differs** (M52 place instead of M53 direction; irrelevant while highlights are dropped):
  2470E617 → highlight_plain, 71447C59 → highlight_cull, BBA7C012 → highlight_coloured, B56B9713 → highlight_cull
  with tint.
* **Only ST from q4** (needs the stream form with ST at +5): 9F2205DF (EB1867C1, story) → coloured_fog,
  A58620C7 → coloured_plain, 933DEE2F (2BC962B9, story) → flat_fog, 040CBC60 → lit_fog, 1F1DB24E → lit_cull,
  EBA72312 → flat without cull.
* **Only ST from an env matrix**: flat/coloured + env M8-10 or M4-6 (78B407F3, 7F5952D3, 9B195D86, E81DA56A,
  06935EF7, BD1E8DC2, F140C360, 7694FE7D) → the Env path of the hook with a flat/vertex colour instead of lights.
* **Only dir4** (seven directional lights): 3C2F1D97, 276664D9, B5EEB2C7, 3E4C55B1, … → lit_fog / lit_cull /
  highlight_* with four more GX lights.
* **Only the specular term in RGB** (dropping it = lit): 8B4246EE, 2A750D6E (no cull), 8A642172, 29471136 (cull).
* **vcol / alpha**: lit shaders that modulate or add the vertex colour and take the vertex alpha (20 of the 32 lit
  ones; in highlight, `tint` = vcol mod, the existing highlight_coloured).
* No existing body: the angular and sphere reflection maps (the story stage's 4677CA9C and 0EBDA4E0 and 12 more),
  projected (089E6292 and 3 more), hair (4), coloured_ambient (4), the sky offset (1).

## Recognition rules

### Primary: run the shader symbolically (generic, independent of register allocation and order)

What the scripts do, as a generation-time tool next to `vu_static.py` (it writes a table: program key → Kind
parameters, compiled into the title or read at start; part_hook then looks a shader up by the program the code
holds — `vu::program_at` — not by the 0x180-byte hash, which is ambiguous):

1. Execute from the entry with VI1 = TOP (TOP.w = n), VI2 = packet; integers concrete, floats symbolic; the
   pipeline rules above (they matter: the loops are software-pipelined and the clip flags are read 4 pairs late).
2. Selectors = fixed-quadword words (ILW from VI0-based addresses) that reach a branch; run each combination.
3. Group the packet into vertices; take a middle vertex; canonicalise its words. Then the tests are on expressions:
   * position: XYZF2.xyz = FTOI4(MAT·q0 · 1/(MAT·q0).w) — reject anything else (effects).
   * colour: strip FTOI0 and MINI(·, C) (clamp C); classify the sum's terms: `AMB`; `LCOLi·max(0,LROW·q1)` (dir3);
     `M35+i·max(0, M28-30·q1)` (dir4); `(M28-30 lane − q0)·q1` (point4); `M39+i·max(0, LROW·R)` (specular);
     `·0.0078125·ITOF0(q2)` (vcol mod) / `+ITOF0(q2)` (add); q2 alone (vertex); 128 (flat); `1 − (…·(q2/128−1))²`
     (hair).
   * alpha: `128·M48.w`, `M48.w·ITOF0(q2.w)` …; terms with M53/M52 and LROW with factor `max(M39-41.xyz)` → highlight.
   * ST: `q3·Q`, `q4·Q`; `(0.5 ± 0.5·(Mb..b+2·q1))·Q` → env, b = 4 or 8; EATANxy over a reflected vector built from
     M4-7 and M54 → angular reflect; ERLENG of R+(0,0,1) built from M8-11 → sphere reflect; `M32-35·q0` → projected.
   * cull: the no-draw bit depends on FMAND(0x20) of a cross product of screen positions of v, v−1, v−2.
     (**Not** "the program has FMAND": eight no-cull shaders compute the cross product and FMAND and never use it.)
   * fog: `FOGOFF + FOGSCALE·w` clamped, or 47.w.
   * head edit: a store to VI2+2.y (`|0x18` or `&0xFFFB`) or VI2+1.x (PRIM).
4. Anything whose words do not fit is "special" and stays the program (effects, sprite, copy, routines).

### Cheap structural tests (pre-filter or cross-check; each was checked against the symbolic result)

| test on the reachable code | means |
|---|---|
| `ILW.z vi, 47(vi0)` + IBEQ/IBNE in the first ~10 pairs | model shader with the fixed-fog path (all 127; plain47 condition) |
| `ILW.w vi, 31(vi0)` reaching a branch in the prologue | point-light path (31.w) (50 images read 31.w, 38 branch on it); a store `ISW.w 31(vi0)` = the four hair shaders |
| `ILW.w vi, 40(vi0)` | highlight/specular exponent loop |
| three CLIPw + `FCAND vi1, 0x010A85` | the six screen tests (all model shaders); 0x03FFFF = clip-space test vs a second matrix (effects that request the clip pass); 0x00F3CF = ±2048 window (sprite, lines) |
| `IADDIU viN, viN, 5` loop step | 5-quadword vertex (model); 3 or 2 = effect layouts |
| LQ of 25-27, 31-34, 39-45, 53 or 52, and stores to 59-63.w | highlight (loads its lights itself) |
| LQ of 28-30 and 35-38 outside the 31.w path | dir4 |
| LQ of 4-7 + LQ of 54 + EATANxy | angular reflection ST |
| LQ of 8-11, ERLENG | sphere reflection ST; LQ 8-10 without ERLENG and LOI ±0.5 → env M8-10 (4-6 likewise) |
| LQ of 32-35 + no light loads | projected |
| `ISW.y 2(vi2)` after ILW.y of it with ISUBIU −5 / IADDIU 24 | TCC=0 / HIGHLIGHT2 head edit |
| LOI 0.0078125 and ITOF0 of the colour quadword in the light sum | vcol mod (but every shader loads 0.0078125; the dataflow decides) |
| `MINI` with LOI 128 instead of 255 on RGB | clamp 128 |
| index 936 + ILW from VI1+203, no XGKICK | a skinning routine, not a shader |

The structural tests are not enough alone (dead FMAND; vcol constant loaded but unused; q3/q4 decided by the
vertex pointer's offsets in a software-pipelined loop where the pointer is often stale for the first vertex).

## Shaders that fit no model family

| family | members | what | share |
|---|---|---|---|
| effect_strip | 0AF52828 (2810), A1B92B70 (2810) | coloured strip with a 3-quadword vertex (place, colour ints, st), fog paths | not in the recordings |
| effect_strip | BB482D4D, BEA182DE | 3-quadword vertex with float colour ×128, ST × VF23 (scale); BB48: clip-space test vs the second matrix (VF17-20) and writes 57.z (asks for the clip pass); BEA1: screen ±2048 window, x/y not divided | BB482D4D recorded in 14 images (effects) |
| effect_lines | 5DD634F1, 70474FF0 | 2-quadword vertex (place, float colour ×255), no texture, PRIM changed to line strip | 5DD634F1 recorded |
| billboard | 0AB6D3F2, 981B261B, E60C36F3 | a point becomes a camera-facing quad (4 vertices each; M52/M53, ERLENG); 0AB6 and A1B9 are the two entries of one block | 68197D90: 0.06 M steps in fight3900's 2 s |
| sprite | 148240D1 (= sprite), DA5AD08D | DA5A: sprite variant with a clip-space test and the clip-pass request | sprite 0.8 M |
| screen_copy | F727D5AE (= screen_copy), A5B6AF96 (2810: the same block's body) | | 0.3 M |
| skin_routine | 8B4AC0A5, 9C0BE1EC, A5DB5C13, BC527225, BE028B38, C47BFEB7, D6D40497 | VI1+203 weights, bones at 936+index: two- to four-bone variants of the 0x1F80 routine; not shaders (placed at 0x2800 by the extractor's guess) | - |

Share of a frame: in fight3900's VU statistics (`games/tekken5/vustats`, 2 s) the shader steps are 104.8 M; the
existing bodies' codes take 104.66 M of them (F79D07A2 28.8, F5C9A0FD 19.7, 0C4A55DB 12.7, 1C458F4F 11.2, C0A71997
10.3, CAEB0B81 7.0, CC7E5EC1 6.1, C4E97A37 3.8, 3AA3F194 2.8, FFFC041D 1.0, 6C18913D 0.1 M; sprite 0.8, copy 0.3),
the rest is 089E6292 0.10 and 68197D90 0.06 M. So in a fight the unmatched ones are 0.15 % of shader work; the
story stage (no statistics recorded) is where they matter: its four model shaders are all members of the model
families (see Summary). There are no statistics for other stages; 25 of the 147 images were ever recorded in runs.

## Open questions

* **ST in q4**: 22 shaders read ST from vertex quadword 4 and never q3. The scroll routine 0x13E8 works in place on
  the quadword 50.y names, so this is most likely a stream that unpacks ST to +5 (`64nn8005`) — perhaps with 50.y = 4
  for scrolled ones; parse() accepts only `64nn8004` and part_hook only `second == 3`. Check with T5_PART_STATS:
  the story stage's EB1867C1/2BC962B9 parts should then be refused as "form".
* Cull sense: all cull shaders use the same FMAND 0x20 and parity flip as coloured_fog, so presumably the same
  "clockwise not drawn"; six of them branch on it (IBNE), the others OR it in. Not verified pixel-wise.
* The point-light path with a highlight from M52 (B56B9713, BBA7C012, 31.w = 4) gives a highlight that reads older
  vertices in the executor: either the program's own pipelining with that path or the executor's EFU timing model.
* 47.z paths that differ from the default path in more than the fog: 1BEC6A00 (flat 128 and fog 0x7F0 on that
  path), 05553BCB (fog 0x7F0), 4DB13569 (ambient replaced by VF23 on that path), 9C643F52 (factor 1 on one path,
  own on the other), several lit ones (alpha max 255 only on the depth path). Real code differences as far as the
  disassembly shows (1BEC6A00 stores 47.w = 2032 itself); they mean a Kind needs per-path parameters or plain47.
* The hair family's colours are rich (rim + anisotropic); dropping the highlight terms leaves lit × nothing of the
  vertex colour (q2 is a tangent there, not a colour). Probably fighters' hair: look at it before simplifying.
* "Recorded" uses the hashes of the images in `games/tekken5/vu1` (the PC runs' recordings); it says which shaders
  the fights and the story path reach, not how often outside fight3900.

## The tables

Columns: code = the T5_PART_STATS hash; lights: `dir3 (+point4 @31.w)` = three lights, four point lights on the 31.w
path; cpv = VU cycles a vertex on the default path (executor estimate); nearest kind = existing body by parameters
with the differing parameters in parentheses (`dir4, point4` both appear when a shader has dir4 instead of the
point path); seen = recorded in `games/tekken5/vu1`, and steps in fight3900.

#### lit (32)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 1D29AA57 | 34895568 | dir3 (+point4 @31.w) |  | material | q3 | cull |  | TEX0.TCC=0 | 36 | lit_cull (head) |  |
| 276664D9 | 5ECF213E | dir3+dir4 |  | material | q3 | cull |  |  | 41 | lit_cull (dir4, point4) |  |
| 3C2F1D97 | AAAEDFD5 | dir3+dir4 |  | material | q3 |  |  |  | 36 | lit_fog (dir4, point4) |  |
| 5E0DF99F | C4012D55 | dir3+dir4 |  | material | q3 |  |  | TEX0.TCC=0 | 36 | lit_fog (dir4, point4, head) |  |
| 68607308 | CAEB0B81 | dir3 (+point4 @31.w) |  | material | q3 | cull |  |  | 36 | **lit_cull** (CRC) | rec 7.0M |
| A0A65CE2 | 30342C7D | dir3+dir4 |  | material | q3 | cull |  | TEX0.TCC=0 | 41 | lit_cull (dir4, point4, head) |  |
| CCEC91FC | CE0222EF | dir3 (+point4 @31.w) |  | material | q3 |  |  | TEX0.TCC=0 | 24 | lit_fog (head) |  |
| ED4F33CA | F79D07A2 | dir3 (+point4 @31.w) |  | material | q3 |  |  |  | 24 | **lit_fog** (CRC) | rec 28.8M |
| 4FF5CD4F | 84496FE3 | dir3 (+point4 @31.w) | add | vertex*material | q3 |  |  |  | 27 | lit_fog (vcol, alpha) |  |
| 701B2DC5 | 9DC7BAEE | dir3+dir4 | add | vertex*material, max 255 | q3 | cull |  |  | 44 | lit_cull (dir4, point4, vcol, alpha) |  |
| 8B890AC0 | 2253A147 | dir3 (+point4 @31.w) | add | vertex*material | q3 | cull |  |  | 37 | lit_cull (vcol, alpha) |  |
| A1545436 | 574AE942 | dir3+dir4 | add | vertex*material*128, max 255 | q3 |  |  |  | 39 | lit_fog (dir4, point4, vcol, alpha) |  |
| 3AAF27B7 | 0DE22234 | dir3 (+point4 @31.w) | mod | vertex*material | q3 |  |  |  | 29 | lit_fog (vcol, alpha) |  |
| 412D063D | 31F9B062 | dir3 (+point4 @31.w) | mod | vertex*material | q3 | cull |  |  | 39 | lit_cull (vcol, alpha) |  |
| 69B6FE0D | 82589E92 | dir3+dir4 | mod | vertex*material, max 255 | q3 |  |  |  | 42 | lit_fog (dir4, point4, vcol, alpha) |  |
| 8DF6E57E | A400F41B | dir3+dir4 | mod | vertex*material, max 255 | q3 |  |  | TEX0.TCC=0 | 42 | lit_fog (dir4, point4, vcol, alpha, head) |  |
| BCC7E791 | 2B69A18E | dir3 (+point4 @31.w) | mod | vertex*material | q3 |  |  | TEX0.TCC=0 | 29 | lit_fog (vcol, alpha, head) |  |
| CADC8760 | DAE81DCE | dir3+dir4 | mod | vertex*material, max 255 | q3 | cull |  | TEX0.TCC=0 | 47 | lit_cull (dir4, point4, vcol, alpha, head) |  |
| D296E31F | E40B33BC | dir3+dir4 | mod | vertex*material, max 255 | q3 | cull |  |  | 47 | lit_cull (dir4, point4, vcol, alpha) |  |
| FCDC65C2 | 32A159B5 | dir3 (+point4 @31.w) | mod | vertex*material | q3 | cull |  | TEX0.TCC=0 | 39 | lit_cull (vcol, alpha, head) |  |
| 040CBC60 | 7C357D10 | dir3 (+point4 @31.w) |  | material | q4 |  |  |  | 24 | lit_fog (st) |  |
| 1F1DB24E | C2D59C61 | dir3 (+point4 @31.w) |  | material | q4 | cull |  |  | 36 | lit_cull (st) |  |
| 76139D88 | 1C5D06DD | dir3+dir4 |  | material | q4 |  |  |  | 36 | lit_fog (st, dir4, point4) |  |
| DB5E286A | 4568BA56 | dir3+dir4 |  | material | q4 | cull |  |  | 41 | lit_cull (st, dir4, point4) |  |
| 0749AFA6 | F640C1C5 | dir3+dir4 | add | vertex*material, max 255 | q4 | cull |  |  | 44 | lit_cull (st, dir4, point4, vcol, alpha) |  |
| 3E64F847 | DA341C4B | dir3 (+point4 @31.w) | add | vertex*material | q4 |  |  |  | 27 | lit_fog (st, vcol, alpha) |  |
| 5BEB1C1C | 7A305115 | dir3+dir4 | add | vertex*material*128, max 255 | q4 |  |  |  | 39 | lit_fog (st, dir4, point4, vcol, alpha) |  |
| CD190196 | 17D2C94B | dir3 (+point4 @31.w) | add | vertex*material | q4 | cull |  |  | 37 | lit_cull (st, vcol, alpha) |  |
| 041F87FE | 16B5949E | dir3 (+point4 @31.w) | mod | vertex*material | q4 | cull |  |  | 39 | lit_cull (st, vcol, alpha) |  |
| 3C1B6CEC | 3473A66F | dir3+dir4 | mod | vertex*material, max 255 | q4 | cull |  |  | 47 | lit_cull (st, dir4, point4, vcol, alpha) |  |
| 6B294484 | 6143031F | dir3+dir4 | mod | vertex*material*128, max 255 | q4 |  |  |  | 42 | lit_fog (st, dir4, point4, vcol, alpha) |  |
| 7F8B047B | 40CF131C | dir3 (+point4 @31.w) | mod | vertex*material | q4 |  |  |  | 29 | lit_fog (st, vcol, alpha) |  |

#### highlight (24)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 0114528E | 671D8880 | dir3+dir4 |  | highlight | q3 | cull | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 69 | highlight_own (dir4, point4, cull) |  |
| 2470E617 | F79EF1E4 | dir3 (+point4 @31.w) |  | highlight | q3 |  | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 55 | highlight_plain (eye) |  |
| 3E4C55B1 | 0325D59D | dir3+dir4 |  | highlight | q3 | cull | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 62 | highlight_cull (dir4, point4) |  |
| 6602CA41 | 1B652E73 | dir3 (+point4 @31.w) |  | highlight | q3 | cull | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 56 | highlight_own (cull) |  |
| 69F78DB3 | 0C4A55DB | dir3 (+point4 @31.w) |  | highlight | q3 | cull | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 47 | **highlight_cull** (CRC) | rec 12.7M |
| 71447C59 | F79EF1E4 | dir3 (+point4 @31.w) |  | highlight | q3 | cull | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 55 | highlight_cull (eye) |  |
| 7368B1E0 | 9325F245 | dir3+dir4 |  | highlight | q3 |  | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 70 | highlight_plain (dir4, point4, eye) |  |
| 802002FA | 9325F245 | dir3+dir4 |  | highlight | q3 | cull | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 70 | highlight_cull (dir4, point4, eye) |  |
| 94B0C10F | C4E97A37 | dir3 (+point4 @31.w) |  | highlight | q3 |  | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 43 | **highlight_plain** (CRC) | rec 3.8M |
| 9C643F52 | E70B7F77 | dir3+dir4 |  | highlight | q3 |  | eye M53, x1 | TEX0.TFX=HIGHLIGHT2 | 57 | highlight_plain (dir4, point4, factor) |  |
| B5EEB2C7 | CB2F81D2 | dir3+dir4 |  | highlight | q3 |  | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 55 | highlight_plain (dir4, point4) |  |
| CE1E4064 | C0A71997 | dir3 (+point4 @31.w) |  | highlight | q3 |  | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 45 | **highlight_own** (CRC) | rec 10.3M |
| 074B34AF | EEB44A74 | dir3+dir4 | mod | highlight | q3 |  | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 62 | highlight_own (dir4, point4, vcol) |  |
| 1695FD3A | 76F84E26 | dir3+dir4 | mod | highlight | q3 |  | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 60 | highlight_coloured (dir4, point4) |  |
| 3F8523F6 | 05C48360 | dir3 (+point4 @31.w) | mod | highlight | q3 | cull | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 51 | highlight_cull (vcol) |  |
| 49B55BEB | C146F7B6 | dir3+dir4 | mod | highlight | q3 | cull | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 74 | highlight_cull (dir4, point4, vcol, eye) |  |
| 5122A53B | 0FBFA444 | dir3 (+point4 @31.w) | mod | highlight | q3 |  | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 49 | highlight_own (vcol) |  |
| 58015DE3 | C09F1A89 | dir3+dir4 | mod | highlight | q3 | cull | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 69 | highlight_own (dir4, point4, vcol, cull) |  |
| 64CB71AD | C146F7B6 | dir3+dir4 | mod | highlight | q3 |  | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 74 | highlight_coloured (dir4, point4, eye) |  |
| 6A84B91A | CAA150E9 | dir3+dir4 | mod | highlight | q3 | cull | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 67 | highlight_cull (dir4, point4, vcol) |  |
| 8E34593D | 1C458F4F | dir3 (+point4 @31.w) | mod | highlight | q3 |  | eye M53, x4 | TEX0.TFX=HIGHLIGHT2 | 44 | **highlight_coloured** (CRC) | rec 11.2M |
| 931A07E7 | 226AF377 | dir3 (+point4 @31.w) | mod | highlight | q3 | cull | eye M53, own (vtx a/32) | TEX0.TFX=HIGHLIGHT2 | 57 | highlight_own (vcol, cull) |  |
| B56B9713 | E4F10D0B | dir3 (+point4 @31.w) | mod | highlight | q3 | cull | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 63 | highlight_cull (vcol, eye) |  |
| BBA7C012 | E4F10D0B | dir3 (+point4 @31.w) | mod | highlight | q3 |  | eye M52, x4 | TEX0.TFX=HIGHLIGHT2 | 63 | highlight_coloured (eye) |  |

#### specular (20)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 27DEF47F | 93179CBC | dir3+dir4 |  | material | q3 |  | spec RGB eye M52 |  | 70 | lit_fog (dir4, point4, spec) |  |
| 29471136 | B11C34FA | dir3 (+point4 @31.w) |  | material | q3 | cull | spec RGB eye M52 |  | 55 | lit_cull (spec) |  |
| 2A750D6E | 6C3D618D | dir3 (+point4 @31.w) |  | material | q3 |  | spec RGB eye M52 |  | 55 | lit_fog (spec) |  |
| 3591E608 | 87D06910 | dir3+dir4 |  | material | q3 |  | spec RGB eye M53 |  | 55 | lit_fog (dir4, point4, spec) |  |
| 56A0B1E5 | 93179CBC | dir3+dir4 |  | material | q3 | cull | spec RGB eye M52 |  | 70 | lit_cull (dir4, point4, spec) |  |
| 8A642172 | 1932C55E | dir3 (+point4 @31.w) |  | material | q3 | cull | spec RGB eye M53 |  | 48 | lit_cull (spec) |  |
| 8B4246EE | 156CB481 | dir3 (+point4 @31.w) |  | material | q3 |  | spec RGB eye M53 |  | 41 | lit_fog (spec) |  |
| 8D58E46F | E31E8C77 | dir3+dir4 |  | material | q3 | cull | spec RGB eye M53 |  | 62 | lit_cull (dir4, point4, spec) |  |
| 04E5E081 | B988CB52 | dir3 (+point4 @31.w) | mod | vertex*material | q3 | cull | spec RGB eye M53 |  | 53 | lit_cull (spec, vcol, alpha) |  |
| 39C721B0 | BEFFF1EA | dir3 (+point4 @31.w) | mod | vertex*material*128, max 255 | q3 | cull | spec RGB eye M52 |  | 64 | lit_cull (spec, vcol, alpha) |  |
| 4DB13569 | 8AE00ECB | dir3+dir4 | mod | vertex*material | q3 |  | spec RGB eye M53 |  | 60 | lit_fog (dir4, point4, spec, vcol, alpha) |  |
| 5C2099E3 | FC9FB105 | dir3 (+point4 @31.w) | mod | vertex*material | q3 |  | spec RGB eye M53 |  | 46 | lit_fog (spec, vcol, alpha) |  |
| 6206A7F7 | CB9030ED | dir3+dir4 | mod | vertex*material | q3 | cull | spec RGB eye M53 |  | 67 | lit_cull (dir4, point4, spec, vcol, alpha) |  |
| 780C3866 | C060C34F | dir3+dir4 | mod | vertex*material, max 255 | q3 | cull | spec RGB eye M52 |  | 74 | lit_cull (dir4, point4, spec, vcol, alpha) |  |
| 9F52E78C | C060C34F | dir3+dir4 | mod | vertex*material, max 255 | q3 |  | spec RGB eye M52 |  | 74 | lit_fog (dir4, point4, spec, vcol, alpha) |  |
| A3CBD7C2 | C71F4A68 | dir3 (+point4 @31.w) | mod | vertex*material*128, max 255 | q3 |  | spec RGB eye M52 |  | 61 | lit_fog (spec, vcol, alpha) |  |
| 060B9411 | 56C49E99 | dir3 (+point4 @31.w) |  | material | q4 |  | spec RGB eye M53 |  | 41 | lit_fog (st, spec) |  |
| 292B6992 | AB8A06F6 | dir3 (+point4 @31.w) |  | material | q4 | cull | spec RGB eye M53 |  | 48 | lit_cull (st, spec) |  |
| 76557854 | D3574FA0 | dir3+dir4 |  | material | q4 | cull | spec RGB eye M53 |  | 62 | lit_cull (st, dir4, point4, spec) |  |
| D347809A | A81657DF | dir3+dir4 |  | material | q4 |  | spec RGB eye M53 |  | 55 | lit_fog (st, dir4, point4, spec) |  |

#### lit_env (2)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 5EA8A4A8 | CC7E5EC1 | dir3 |  | material | env M8-10 | cull | max 128 |  | 37 | **lit_env_cull** (CRC) | rec 6.1M |
| 90FEAC8A | 3AA3F194 | dir3 |  | material | env M8-10 |  | max 128 |  | 32 | **lit_env** (CRC) | rec 2.8M |

#### hair (4)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 85FF3E3F | C92AB1D8 | dir3 |  | material | q3 | cull | spec RGB eye M52; tangent q2 |  | 130 | lit_fog (rgb, point4, spec, vcol, cull) |  |
| 97AE9005 | C500E7FA | dir3 |  | highlight | q3 | cull | eye M52, x12; spec RGB eye M52; max 128; tangent q2 | TEX0.TFX=HIGHLIGHT2 | 130 | highlight_coloured (rgb, clamp, point4, spec, eye, factor, cull) |  |
| 9C1B264E | 88A24F1E | dir3 |  | material | q3 | cull | spec RGB eye M52; tangent q2 |  | 98 | lit_fog (rgb, point4, spec, vcol, cull) |  |
| 9E736DDD | 5F1E15D0 | dir3 |  | highlight | q3 | cull | eye M52, x1; spec RGB eye M52; max 128; tangent q2 | TEX0.TFX=HIGHLIGHT2 | 98 | highlight_coloured (rgb, clamp, point4, spec, eye, factor, cull) |  |

#### coloured (17)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 7694FE7D | FF9A1395 |  |  | vertex*M48.z | env M4-6 |  |  |  | 33 | coloured_plain (st, alpha) |  |
| F140C360 | 14CFD8A4 |  |  | vertex*M48.z | env M4-6 | cull |  |  | 39 | coloured_fog (st, alpha) |  |
| 06935EF7 | DE62A778 |  |  | vertex*M48.z | env M8-10 | cull |  |  | 39 | coloured_fog (st, alpha) |  |
| BD1E8DC2 | DB951EE1 |  |  | vertex*M48.z | env M8-10 |  |  |  | 33 | coloured_plain (st, alpha) |  |
| 2A051330 | F5C9A0FD |  |  | vertex*material | q3 | cull |  |  | 30 | **coloured_cull+coloured_fog** (CRC) | rec 19.7M |
| 5918A10B | 580F0C66 |  |  | vertex*material | q3 |  |  | TEX0.TCC=0 | 27 | coloured_plain (head) |  |
| C494EA2A | 6C18913D |  |  | vertex*material | q3 |  |  |  | 27 | **coloured_plain** (CRC) | rec 0.1M |
| D5C2F438 | 888ED4C0 |  |  | vertex*material | q3 | cull |  | TEX0.TCC=0 | 30 | coloured_fog (head) |  |
| 9F2205DF | EB1867C1 |  |  | vertex*material | q4 | cull |  |  | 30 | coloured_fog (st) | rec |
| A58620C7 | 39C881A1 |  |  | vertex*material | q4 |  |  |  | 27 | coloured_plain (st) |  |
| 05553BCB | E88B5BB3 |  |  | vertex*material | reflect M4-7, eye M54 | cull | fog const 0x7F0/depth |  | 53 | coloured_fog (st) |  |
| 4677CA9C | 18E2E1F3 |  |  | vertex*material | reflect M4-7, eye M54 | cull | fog depth (clamped twice)/fixed 47.w |  | 62 | coloured_fog (st) | rec |
| 59854D48 | 938B13E2 |  |  | vertex*material | reflect M4-7, eye M54 | cull |  |  | 57 | coloured_fog (st) |  |
| B7DE7A52 | 7144D3E3 |  |  | vertex*material | reflect M4-7, eye M54 |  |  |  | 52 | coloured_plain (st) |  |
| F0B473E8 | 6B04AD3E |  |  | vertex*material | reflect M4-7, eye M54 |  |  |  | 48 | coloured_plain (st) |  |
| 1BEC6A00 | A9D160AC |  |  | vertex*material | reflect M8-11 | cull | fog const 0x7F0/depth; 47.z path: flat |  | 53 | coloured_fog (st) |  |
| 86B0DA18 | AAA120FD |  |  | vertex*material | reflect M8-11 |  |  |  | 48 | coloured_plain (st) |  |

#### coloured_ambient (4)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 972DAB1F | 276B5C8A |  | add | vertex*material | q3 |  |  |  | 29 | coloured_plain (rgb, ambient, vcol) |  |
| F33205A7 | 11AC7C12 |  | add | vertex*material | q3 | cull |  |  | 37 | coloured_fog (rgb, ambient, vcol) |  |
| 6887C8AE | 6570C412 |  | add | vertex*material | q4 | cull |  |  | 37 | coloured_fog (st, rgb, ambient, vcol) |  |
| 8652DB68 | EE55D482 |  | add | vertex*material | q4 |  |  |  | 29 | coloured_plain (st, rgb, ambient, vcol) |  |

#### flat (20)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 9B195D86 | E1FE4820 |  |  | material | env M4-6 | cull |  |  | 35 | flat_fog (st) |  |
| E81DA56A | A3E40744 |  |  | material | env M4-6 |  |  |  | 25 | flat_fog (st, cull) |  |
| 78B407F3 | C37393E8 |  |  | material | env M8-10 | cull |  |  | 31 | flat_fog (st) |  |
| 7F5952D3 | BD7264F0 |  |  | material | env M8-10 |  |  |  | 25 | flat_fog (st, cull) | rec |
| 59C89481 | B5A552F7 |  |  | material | other (fixed point -5500 7000 -13600) | cull |  |  | 30 | flat_fog (st) |  |
| 07F2B77F | C537D5AB |  |  | material | q3 |  |  |  | 24 | flat_fog (cull) |  |
| 13B0BB0C | 346F8434 |  |  | material | q3 |  |  |  | 24 | flat_fog (cull) | rec |
| 46D70315 | CB15DAFB |  |  | material | q3 | cull |  | TEX0.TCC=0 | 29 | flat_fog (head) |  |
| 4FE94F3D | FFFC041D |  |  | material | q3 | cull |  |  | 29 | **flat_fog** (CRC) | rec 1.0M |
| DE9D056E | 346F8434 |  |  | material | q3 |  |  |  | 24 | flat_fog (cull) | rec |
| FAD29AAA | 060A972E |  |  | material | q3 |  |  | TEX0.TCC=0 | 24 | flat_fog (cull, head) |  |
| 933DEE2F | 2BC962B9 |  |  | material | q4 | cull |  |  | 29 | flat_fog (st) | rec |
| EBA72312 | D13AA360 |  |  | material | q4 |  |  |  | 24 | flat_fog (st, cull) |  |
| 0EBDA4E0 | F1B8FBAE |  |  | material | reflect M4-7, eye M54 | cull | fog depth (clamped twice)/fixed 47.w |  | 60 | flat_fog (st) | rec |
| 0F7CC2D7 | D1DB6968 |  |  | material | reflect M4-7, eye M54 | cull |  |  | 51 | flat_fog (st) |  |
| 1CFBF305 | ACE2480E |  |  | material | reflect M4-7, eye M54 |  |  |  | 52 | flat_fog (st, cull) |  |
| 4D987426 | 13535A2F |  |  | material | reflect M4-7, eye M54 | cull |  |  | 55 | flat_fog (st) |  |
| D53A501D | B056B857 |  |  | material | reflect M4-7, eye M54 |  |  |  | 45 | flat_fog (st, cull) |  |
| 587F5BD4 | 5C10E073 |  |  | material | reflect M8-11 | cull |  |  | 51 | flat_fog (st) |  |
| B1F52D0D | 598A0A28 |  |  | material | reflect M8-11 |  |  |  | 45 | flat_fog (st, cull) |  |

#### projected (4)

| key | code | lights | vcol | alpha | st | cull | extra | head | cpv | body / nearest kind (differs) | seen |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 4427C822 | 4B002493 |  |  | material | projected M32-35 | cull |  |  | 47 | flat_fog (st) |  |
| 69A890D9 | FE83D31B |  |  | material | projected M32-35 | cull |  |  | 36 | flat_fog (st) |  |
| DD8D4E47 | 089E6292 |  |  | material | projected M32-35 (q too) | cull |  |  | 36 | flat_fog (st) | rec 0.1M |
| FC97B5F4 | B31F74E9 |  |  | material | projected M32-35 (q too) | cull |  |  | 35 | flat_fog (st) |  |

#### effect_strip (4)

| key | entry | code | seen |
|---|---|---|---|
| 0AF52828F2AC0FD6 | 2810 | 0B889529 |  |
| A1B92B7021C67538 | 2810 | 1CD61318 |  |
| BB482D4D0DD5A9EC | 2800 | 35DD91E3 | rec |
| BEA182DE97C2AB6C | 2800 | AC5E6E84 |  |

#### effect_lines (2)

| key | entry | code | seen |
|---|---|---|---|
| 5DD634F1B50AFEF6 | 2800 | 6D8A5E6B | rec |
| 70474FF01F39337D | 2800 | EA7EEF4E |  |

#### billboard (3)

| key | entry | code | seen |
|---|---|---|---|
| 0AB6D3F212821F52 | 2800 | 68197D90 | rec 0.06M |
| 981B261BE8D0519A | 2800 | 68197D90 | rec 0.06M |
| E60C36F3753CEFCF | 2800 | A80DAF81 |  |

#### sprite (2)

| key | entry | code | seen |
|---|---|---|---|
| 148240D140C70B03 | 2800 | 431AB210 **sprite** | rec 0.81M |
| DA5AD08D0AEC3D43 | 2800 | 591A8788 |  |

#### screen_copy (2)

| key | entry | code | seen |
|---|---|---|---|
| A5B6AF96BE20082B | 2810 | 1AE4A08A |  |
| F727D5AE0CE7370F | 2800 | 17A7DD3C **screen_copy** | rec 0.32M |

#### skin_routine (7)

| key | entry | code | seen |
|---|---|---|---|
| 8B4AC0A504987168 | 2800 | 3A68EBA7 |  |
| 9C0BE1EC7AF2FD80 | 2800 | 5A021DBC |  |
| A5DB5C1391B41096 | 2800 | 79FEF15C |  |
| BC527225DFF7D306 | 2800 | 1010362E |  |
| BE028B38E56D4962 | 2800 | 735A71D3 |  |
| C47BFEB7297CD2A1 | 2800 | 8796AC64 |  |
| D6D404970F3AAAA2 | 2800 | 780290D6 |  |
