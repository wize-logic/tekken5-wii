// SPDX-License-Identifier: MIT
#pragma once
// What a model shader of Tekken 5's engine computes, as tools/shader_kinds.py works it out from the shader's micro code
// (docs/tekken5-shaders.md): the engine's shaders all come from one generator, and a part drawn by GX's transform unit
// needs only these parameters, not the program. The table, tekken5_shader_kinds.inc, is made from the disc by
// generate.sh into the translation's folder: a row for every model shader found there, by its program key (the key
// ps2::vu has the program under, runtime/include/ps2/vu_ops.hpp program_key).
#include <cstdint>

namespace t5 {

enum class ShaderLook : std::uint8_t {
    Lit,              // ambient + the lights times the normal (and the vertex colour: vcol)
    Coloured,         // the vertex's own colour
    ColouredAmbient,  // ambient + the vertex's colour, not clamped
    Flat,             // 128, 128, 128
    Hair,             // lit + a rim and an anisotropic term (the vertex colour is a tangent there)
    Projected,        // flat, the texture's coordinates from the place by a texture matrix (quadwords 32-35)
};

enum class ShaderSt : std::uint8_t {
    Q3,          // the vertex's s t in quadword 3
    Q4,          // in quadword 4 (quadword 3 not read)
    Env8,        // from the normal by the rows in quadwords 8-10: 0.5 + 0.5 m.x, 0.5 - 0.5 m.y
    Env4,        // the same by quadwords 4-6
    Sphere8,     // a sphere map of the place reflected about the normal, by quadwords 8-11
    Angular4,    // an angular map about Y by quadwords 4-7 and the eye in 54 (EATANxy)
    Projected32, // (s, t, q) = quadwords 32-35 times the place
    Sky,         // quadword 3 plus an offset from the eye's direction (one shader)
    None,        // no texture's coordinates (an untextured shader)
};

enum class ShaderVcol : std::uint8_t { None, Mod, Add };
enum class ShaderAlpha : std::uint8_t {
    Material,        // 128 * quadword 48's w
    VertexMaterial,  // the vertex's alpha * quadword 48's w
    VertexM48z,      // the vertex's alpha * quadword 48's z
    Highlight,       // the highlight term (in alpha)
};
enum class ShaderHead : std::uint8_t { None, TccOff, Highlight2 };  // the shader's edit of the packet head's TEX0

struct ShaderKind {
    std::uint64_t key;      // the program's key at its entry
    std::uint16_t entry;    // in bytes (0x2800 or 0x2810)
    ShaderLook look;
    ShaderSt st;
    ShaderVcol vcol;
    ShaderAlpha alpha;
    ShaderHead head;
    bool cull;              // triangles that turn clockwise on the screen are left out
    bool clamp128;          // colours held to 128, not 255
    bool dir4;              // four more directional lights (rows 28-30, colours 35-38), always on
    bool point31;           // a point-light path while quadword 31's w is set
    bool highlight_rgb;     // a specular term added to RGB (lights 39-41)
    bool highlight_alpha;   // the highlight term in alpha (ShaderAlpha::Highlight)
    bool highlight_own;     // its weights times the vertex's alpha / 32
    float highlight_factor; // its weights' factor (4 or 1)
    bool fixed_fog_same;    // with quadword 47's z set the shader differs only in its fog word (47.w for every vertex)
};

}  // namespace t5
