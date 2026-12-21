// SPDX-License-Identifier: MIT
// Tekken 5 (SLUS-21059): a model's part handed from the game's renderer to the Wii's without a PS2 list between them.
//
// The game writes every part of a model as a DMA list of its own (a dozen tags: matrices, fog, bones, the shader's
// words, the lights, the material, the GS's registers, MSCAL, the vertices, a return), copies it into the frame's
// memory and calls it from the frame's chain; the list's reader (tekken5_vu1.cpp, body_hook) then walks those tags
// to find again what the writer (tekken5_ee.cpp, part_list) knew. Both ends are this port's code, so for the parts
// both know they share a record instead: where the list would stand, one tag and what the reader needs.
//
//   +0x00  the tag: a return (id 6, nothing to send); its first VIF word a NOP whose low bits are kDirectMagic
//          (a list of the game's own has 0 there), so the chain does nothing with it if nobody reads the record
//   +0x10  the blocks, where they lie in main memory: the view's, the matrix's, the fog's, the lights' colours (0: a
//          part that is not lit)
//   +0x20  the lights' ambient and rows, the material's, the registers' six of the part
//   +0x30  the vertices and how many quadwords (with the bones' count << 16 and where their quadword stands, in
//          quadwords from the record's start, << 24); the shader's words (as the list's 0x0760 block has them)
//   +0x40  the renderer's two words (its state's +0xE4, +0xE0); the shader's byte, the list's flag 4 << 8, and how
//          many more blocks there are: behind the lights' place << 16, behind the material << 24
//   +0x4C  for a part the clipping pass may cut: that pass's two matrices' blocks (else 0)
//   +0x58  PRIM, 0; the depth, a word; TEX0 (two words, written in later by the game through its patch address,
//          which is this record's +0x68): the registers' last three, as a list has them behind its registers' tag
//   +0x70  the blocks more, two words each: where it lies (bit 31: in the record itself, so many bytes from its
//          start) and its elements' count with the words an element has << 8. They are what the game's makers of a
//          part's other tags put (lights that are not the usual three, the eye's block, a scroll): unpacked in their
//          order where a list has them
//   then   the data of the blocks that lie in the record; with bones, from the next whole quadword: a quadword
//          (0x1CC, how many, where the model's bones lie or 0, with those the word of what they held: bones_word), then either 64 bytes a bone, gathered as the game
//          gathers them into a list (0), or a quadword with the bones' numbers, a byte each: the reader takes each
//          bone's matrix from the model's own when it draws, which is the same matrix as long as the frame's chain
//          is drawn before the game moves the bones again (direct_bones: T5_BONES=copy gathers, =check does both
//          and the reader compares)
// A part that asks for anything else (registers of the other kind, a block of a form this does not take, a fade)
// gets the game's list as before.
#pragma once
#include <cstdint>

namespace t5 {

constexpr std::uint32_t kDirectMagic = 0x00D12EC7u;
// (words of the record, from its start)
enum : std::uint32_t {
    kDirectView = 0x10, kDirectMatrix = 0x14, kDirectFog = 0x18, kDirectColours = 0x1C,
    kDirectAmbient = 0x20, kDirectRows = 0x24, kDirectMaterial = 0x28, kDirectRegisters = 0x2C,
    kDirectStream = 0x30, kDirectQuads = 0x34,
    kDirectShader = 0x38,                         // (the shader's routine word, its shader's place << 16)
    kDirectFirst = 0x3C,                          // (the shader's word at +8: the bones' routine)
    kDirectMask = 0x40, kDirectDepthBits = 0x44,  // (the renderer's state +0xE4, +0xE0)
    kDirectBits = 0x48,
    kDirectClip = 0x4C,                           // (two words)
    kDirectTail = 0x58,                           // (PRIM, 0, depth, a word, TEX0 low, high)
    kDirectMore = 0x70,
    kDirectMost = 8,                              // (blocks more, at most)
};

// Whether parts go as records: the reader is there to take them (T5_DIRECT=0: never).
bool direct_on();
// How a record has its bones: 0 gathered (T5_BONES=copy), 1 by their numbers, 2 both for the reader to compare.
int direct_bones();
// A record's bones by their numbers are the model's own as they are when the part is drawn: the same as when the
// record was written while nothing moves them in between. A model drawn more than once a frame out of the same bones,
// each time in another pose (a stage's penguins, its dancers), is moved in between: every one of them would be drawn
// as the last. So the record brings a word made of what its bones held when it was written (bones_word over each
// bone's matrix: five of its words, the place and two of the turn), the reader makes the word again from what it
// reads, and where the two differ it says so (bones_moved_note); the records of that model then bring their bones
// gathered (bones_moved), from the next frame on.
inline std::uint32_t bones_word(std::uint32_t sum, std::uint32_t w0, std::uint32_t w5, std::uint32_t w12, std::uint32_t w13, std::uint32_t w14) {
    sum = (sum << 5 | sum >> 27) ^ w0;
    sum = (sum << 5 | sum >> 27) ^ w5;
    sum = (sum << 5 | sum >> 27) ^ w12;
    sum = (sum << 5 | sum >> 27) ^ w13;
    return (sum << 5 | sum >> 27) ^ w14;
}
bool bones_moved(std::uint32_t base);
void bones_moved_note(std::uint32_t base);
extern std::uint32_t g_bones_moved_count, g_bones_moved_notes;
// (0 records written; why a part got the game's list: 1 clipped, 2 its registers' kind, 3 a block of its extra's
// that is not of a form taken, 4 one of its lights', 5 the frame's mask, 6 a fade; 7 the texture's function changed
// what it was shown)
extern std::uint32_t g_direct_counts[8];

}
