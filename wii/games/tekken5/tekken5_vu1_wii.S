/* SPDX-License-Identifier: MIT
   Tekken 5's VU1 programs by hand (tekken5_vu1.cpp), the parts in Broadway's paired singles: a pair of floats in one
   register, so a three-lane operation of the vector unit is two instructions (x and y together, z alone) and a
   vector goes in or out with two loads or stores. A multiply and add is one fused instruction here, so the last bit
   of a result can differ from the C++ of the other hosts.
   GQR0 is 0 (floats, no scale), as libogc leaves it. */

    .text

/* void t5_skin_ps(float *position, float *normal, const float *const *bones, const float *weights, unsigned count)
   One vertex of the skinning routine (tekken5_vu1.cpp, skin): its position and normal (three floats each) moved by
   `count` bones (1 to 4), each a pointer to four columns of four floats, with the weights' floats; the results over
   the position and the normal. Per bone, in the program's order: P += c0 a.x + c1 a.y + c2 a.z + c3 w and
   N += c0 m.x + c1 m.y + c2 m.z, with a = position * w and m = normal * w. */
    .globl t5_skin_ps
    .type t5_skin_ps, @function
t5_skin_ps:
    psq_l       0, 0(3), 0, 0       /* f0: p.x p.y */
    psq_l       1, 8(3), 1, 0       /* f1: p.z 1 */
    psq_l       2, 0(4), 0, 0       /* f2: n.x n.y */
    psq_l       3, 8(4), 1, 0       /* f3: n.z 1 */
    mtctr       7
    lwz         9, 0(5)
    lfs         8, 0(6)
    ps_muls0    9, 0, 8             /* f9: a.x a.y */
    ps_muls0    10, 1, 8            /* f10: a.z w */
    ps_muls0    11, 2, 8            /* f11: m.x m.y */
    ps_muls0    12, 3, 8            /* f12: m.z w */
    psq_l       13, 0(9), 0, 0      /* c0 */
    psq_l       8, 8(9), 1, 0
    ps_muls0    4, 13, 9            /* f4 f5: P */
    ps_muls0    5, 8, 9
    ps_muls0    6, 13, 11           /* f6 f7: N */
    ps_muls0    7, 8, 11
    b           2f
1:  lwzu        9, 4(5)
    lfsu        8, 4(6)
    ps_muls0    9, 0, 8
    ps_muls0    10, 1, 8
    ps_muls0    11, 2, 8
    ps_muls0    12, 3, 8
    psq_l       13, 0(9), 0, 0
    psq_l       8, 8(9), 1, 0
    ps_madds0   4, 13, 9, 4
    ps_madds0   5, 8, 9, 5
    ps_madds0   6, 13, 11, 6
    ps_madds0   7, 8, 11, 7
2:  psq_l       13, 16(9), 0, 0     /* c1 */
    psq_l       8, 24(9), 1, 0
    ps_madds1   4, 13, 9, 4
    ps_madds1   5, 8, 9, 5
    ps_madds1   6, 13, 11, 6
    ps_madds1   7, 8, 11, 7
    psq_l       13, 32(9), 0, 0     /* c2 */
    psq_l       8, 40(9), 1, 0
    ps_madds0   4, 13, 10, 4
    ps_madds0   5, 8, 10, 5
    ps_madds0   6, 13, 12, 6
    ps_madds0   7, 8, 12, 7
    psq_l       13, 48(9), 0, 0     /* c3: the position only */
    psq_l       8, 56(9), 1, 0
    ps_madds1   4, 13, 10, 4
    ps_madds1   5, 8, 10, 5
    bdnz        1b
    psq_st      4, 0(3), 0, 0
    psq_st      5, 8(3), 1, 0
    psq_st      6, 0(4), 0, 0
    psq_st      7, 8(4), 1, 0
    blr
    .size t5_skin_ps, . - t5_skin_ps

/* const uint8_t *t5_skin_part(const uint8_t *records, float *out, const uint8_t *mem, unsigned count)
   A whole part through the same sums (tekken5_vu1.cpp, skin_part, SkinSource): a vertex's record is 16 bytes, its
   position and normal as int16 (GQR1 and GQR4 hold their scales), its first bone's place in `mem` and the number of
   bones that count, 1 to 4, or 0 for one bone whose weight is 1 (half the vertices of a fight, which then have no
   products with their weight); with bones, 16 bytes more: four weights as uint16 (GQR5, 2^-15) and three more
   places. Its place and normal go to `out`, six floats a vertex. Returns the records after the last.
   (The records were 52 bytes of floats: on the console the sums wait for the lines more than they work. A dcbt
   ahead did nothing: Broadway's L1 takes one miss at a time.) */
    .globl t5_skin_part
    .type t5_skin_part, @function
t5_skin_part:
    li          12, -1              /* (the bone whose matrix f6..f13 hold as it is: none yet) */
3:  psq_l       0, 0(3), 0, 1       /* f0: p.x p.y */
    psq_l       1, 4(3), 1, 1       /* f1: p.z 1 */
    psq_l       2, 8(3), 0, 4       /* f2: n.x n.y */
    psq_l       3, 12(3), 1, 4      /* f3: n.z 1 */
    lhz         7, 14(3)
    lhz         9, 6(3)
    cmpwi       7, 0
    beq         4f                  /* one bone of weight 1: its matrix as it is */
    add         9, 9, 5
    li          12, -1
    /* The bones' matrices, each times its weight, summed in f6..f13 (four columns, x y and z w): the vertex then
       goes through one matrix. (A bone's share of the vertex, summed bone by bone, is thirteen instructions more
       for every bone after the first; the sums differ in their last bit.) */
    mtctr       7
    psq_l       4, 16(3), 1, 5      /* f4: w0 */
    addi        10, 3, 22           /* the bones' places, one before the second's */
    addi        11, 3, 16           /* the weights */
    addi        3, 3, 16            /* (the record's second half) */
    psq_l       5, 0(9), 0, 0
    ps_muls0    6, 5, 4
    psq_l       5, 8(9), 1, 0
    ps_muls0    7, 5, 4
    psq_l       5, 16(9), 0, 0
    ps_muls0    8, 5, 4
    psq_l       5, 24(9), 1, 0
    ps_muls0    9, 5, 4
    psq_l       5, 32(9), 0, 0
    ps_muls0    10, 5, 4
    psq_l       5, 40(9), 1, 0
    ps_muls0    11, 5, 4
    psq_l       5, 48(9), 0, 0
    ps_muls0    12, 5, 4
    psq_l       5, 56(9), 1, 0
    ps_muls0    13, 5, 4
    bdz         6f
1:  lhzu        9, 2(10)
    psq_lu      4, 2(11), 1, 5
    add         9, 9, 5
    psq_l       5, 0(9), 0, 0
    ps_madds0   6, 5, 4, 6
    psq_l       5, 8(9), 1, 0
    ps_madds0   7, 5, 4, 7
    psq_l       5, 16(9), 0, 0
    ps_madds0   8, 5, 4, 8
    psq_l       5, 24(9), 1, 0
    ps_madds0   9, 5, 4, 9
    psq_l       5, 32(9), 0, 0
    ps_madds0   10, 5, 4, 10
    psq_l       5, 40(9), 1, 0
    ps_madds0   11, 5, 4, 11
    psq_l       5, 48(9), 0, 0
    ps_madds0   12, 5, 4, 12
    psq_l       5, 56(9), 1, 0
    ps_madds0   13, 5, 4, 13
    bdnz        1b
    b           6f
4:  cmpw        9, 12               /* the bone of the vertex before, as most are: its matrix is there */
    beq         6f
    mr          12, 9
    add         9, 9, 5
    psq_l       6, 0(9), 0, 0       /* c0 */
    psq_l       7, 8(9), 1, 0
    psq_l       8, 16(9), 0, 0      /* c1 */
    psq_l       9, 24(9), 1, 0
    psq_l       10, 32(9), 0, 0     /* c2 */
    psq_l       11, 40(9), 1, 0
    psq_l       12, 48(9), 0, 0     /* c3: the position only */
    psq_l       13, 56(9), 1, 0
6:  ps_muls0    4, 6, 0             /* P = c0 p.x + c1 p.y + c2 p.z + c3 */
    ps_muls0    5, 7, 0
    ps_madds1   4, 8, 0, 4
    ps_madds1   5, 9, 0, 5
    ps_madds0   4, 10, 1, 4
    ps_madds0   5, 11, 1, 5
    ps_add      4, 4, 12
    ps_add      5, 5, 13
    psq_st      4, 0(4), 0, 0
    psq_st      5, 8(4), 1, 0
    ps_muls0    4, 6, 2             /* N = c0 n.x + c1 n.y + c2 n.z */
    ps_muls0    5, 7, 2
    ps_madds1   4, 8, 2, 4
    ps_madds1   5, 9, 2, 5
    ps_madds0   4, 10, 3, 4
    ps_madds0   5, 11, 3, 5
    subic.      6, 6, 1
    psq_st      4, 12(4), 0, 0
    psq_st      5, 20(4), 1, 0
    addi        3, 3, 16
    addi        4, 4, 24
    bne         3b
    blr
    .size t5_skin_part, . - t5_skin_part

/* void t5_highlight_ps(const float *moved, const float *tint, uint32_t *out, unsigned count, const float *k)
   The colours of a whole part under a highlight shader (tekken5_vu1.cpp, highlight_colours): per vertex, with n its
   normal (three floats, twelve bytes on from `moved`, a vertex every 24 bytes) and t its own colour (four floats of
   `tint`; not read unless the constants ask for it):
     d = max(L n, 0);  k = 2 (h . n);  R = n k - h;  s = max(L R, 0), squared `squares` times, times t.w / 32 (own)
     rgb = ambient + c0 d.x + c1 d.y + c2 d.z            (tinted: ambient + (c0 d.x + c1 d.y + c2 d.z) t.rgb / 128)
     alpha = 2 (w0 s.x + w1 s.y + w2 s.z)                (the GS's alpha, 128 for one, as GX's 255)
   written as four bytes r, g, b, a by quantized stores, which cut the fraction off and hold the number to 0..255
   (the program's MINI with 255 and FTOI0).
   The constants, floats: [0] l0.x l0.y  [8] l1.x l1.y  [16] l2.x l2.y  [24] l0.z -  [32] l1.z -  [40] l2.z -
   [48] h.x h.y  [56] h.z -  [64] amb.r amb.g  [72] amb.b -  [80] c0.r c0.g  [88] c0.b -  [96] c1.r c1.g  [104] c1.b -
   [112] c2.r c2.g  [120] c2.b -  [128] w0 w1  [136] w2 -  [144] 1/128  [148] 1/32  [152] squares (a word)
   [156] flags (a word: 1 tinted, 2 own). GQR3 is set for bytes. */
    .globl t5_highlight_ps
    .type t5_highlight_ps, @function
t5_highlight_ps:
    stwu        1, -160(1)
    stfd        14, 8(1)
    stfd        15, 16(1)
    stfd        16, 24(1)
    stfd        17, 32(1)
    stfd        18, 40(1)
    stfd        19, 48(1)
    stfd        20, 56(1)
    stfd        21, 64(1)
    stfd        22, 72(1)
    stfd        23, 80(1)
    stfd        24, 88(1)
    stfd        25, 96(1)
    stfd        26, 104(1)
    stfd        27, 112(1)
    stfd        28, 120(1)
    stfd        29, 128(1)
    stfd        30, 136(1)
    stfd        31, 144(1)
    lis         9, 0x0004
    ori         9, 9, 0x0004
    mtspr       915, 9              /* GQR3: bytes, no scale */
    psq_l       14, 0(7), 0, 0      /* L0xy */
    psq_l       15, 8(7), 0, 0      /* L1xy */
    psq_l       16, 16(7), 0, 0     /* L2xy */
    psq_l       17, 24(7), 0, 0     /* L0z */
    psq_l       18, 32(7), 0, 0     /* L1z */
    psq_l       19, 40(7), 0, 0     /* L2z */
    psq_l       20, 48(7), 0, 0     /* Hxy */
    psq_l       21, 56(7), 0, 0     /* Hz */
    psq_l       22, 64(7), 0, 0     /* ambient r g */
    psq_l       23, 72(7), 0, 0     /* ambient b */
    psq_l       24, 80(7), 0, 0     /* c0 r g */
    psq_l       25, 88(7), 0, 0     /* c0 b */
    psq_l       26, 96(7), 0, 0     /* c1 r g */
    psq_l       27, 104(7), 0, 0    /* c1 b */
    psq_l       28, 112(7), 0, 0    /* c2 r g */
    psq_l       29, 120(7), 0, 0    /* c2 b */
    psq_l       30, 128(7), 0, 0    /* w0 w1 */
    psq_l       31, 136(7), 0, 0    /* w2 */
    lwz         8, 152(7)           /* squares */
    lwz         10, 156(7)          /* flags */
    ps_sub      13, 14, 14          /* f13: 0 0 */
    addi        3, 3, 12            /* the normals */
1:  psq_l       0, 0(3), 0, 0       /* f0: n.x n.y */
    psq_l       1, 8(3), 1, 0       /* f1: n.z 1 */
    /* d = max(L n, 0): f2 (x y), f3 (z) */
    ps_muls0    2, 14, 0
    ps_muls0    3, 17, 0
    ps_madds1   2, 15, 0, 2
    ps_madds1   3, 18, 0, 3
    ps_madds0   2, 16, 1, 2
    ps_madds0   3, 19, 1, 3
    ps_sel      2, 2, 2, 13
    ps_sel      3, 3, 3, 13
    /* k = 2 (h . n): f4 */
    ps_mul      4, 20, 0            /* h.x n.x, h.y n.y */
    ps_sum0     4, 4, 4, 4          /* their sum */
    fmadds      4, 21, 1, 4         /* + h.z n.z */
    fadds       4, 4, 4
    /* R = n k - h: f5 (x y), f6 (z) */
    ps_muls0    5, 0, 4
    fmsubs      6, 1, 4, 21
    ps_sub      5, 5, 20
    /* s = max(L R, 0): f7 (x y), f8 (z) */
    ps_muls0    7, 14, 5
    ps_muls0    8, 17, 5
    ps_madds1   7, 15, 5, 7
    ps_madds1   8, 18, 5, 8
    ps_madds0   7, 16, 6, 7
    ps_madds0   8, 19, 6, 8
    ps_sel      7, 7, 7, 13
    ps_sel      8, 8, 8, 13
    cmpwi       8, 0
    ble         3f
    mtctr       8
2:  ps_mul      7, 7, 7
    ps_mul      8, 8, 8
    bdnz        2b
3:  andi.       0, 10, 2            /* own: the highlight times the vertex colour's w / 32 */
    beq         4f
    lfs         9, 12(4)
    lfs         10, 148(7)
    fmuls       9, 9, 10
    ps_muls0    7, 7, 9
    ps_muls0    8, 8, 9
4:  /* alpha = 2 (w . s): f9 */
    ps_mul      9, 30, 7
    ps_sum0     9, 9, 9, 9
    fmadds      9, 31, 8, 9
    fadds       9, 9, 9
    andi.       0, 10, 1
    bne         5f
    /* rgb = ambient + c0 d.x + c1 d.y + c2 d.z: f10 (r g), f11 (b) */
    ps_madds0   10, 24, 2, 22
    ps_madds0   11, 25, 2, 23
    ps_madds1   10, 26, 2, 10
    ps_madds1   11, 27, 2, 11
    ps_madds0   10, 28, 3, 10
    ps_madds0   11, 29, 3, 11
    b           6f
5:  /* tinted: the lights' sum times the vertex's colour / 128, and the ambient */
    ps_muls0    10, 24, 2
    ps_muls0    11, 25, 2
    ps_madds1   10, 26, 2, 10
    ps_madds1   11, 27, 2, 11
    ps_madds0   10, 28, 3, 10
    ps_madds0   11, 29, 3, 11
    lfs         12, 144(7)
    psq_l       5, 0(4), 0, 0       /* t.r t.g */
    psq_l       6, 8(4), 1, 0       /* t.b */
    ps_muls0    5, 5, 12
    ps_muls0    6, 6, 12
    ps_madd     10, 10, 5, 22
    ps_madd     11, 11, 6, 23
6:  ps_merge00  11, 11, 9           /* b, alpha */
    subic.      6, 6, 1
    psq_st      10, 0(5), 0, 3
    psq_st      11, 2(5), 0, 3
    addi        3, 3, 24
    addi        4, 4, 16
    addi        5, 5, 4
    bne         1b
    lfd         14, 8(1)
    lfd         15, 16(1)
    lfd         16, 24(1)
    lfd         17, 32(1)
    lfd         18, 40(1)
    lfd         19, 48(1)
    lfd         20, 56(1)
    lfd         21, 64(1)
    lfd         22, 72(1)
    lfd         23, 80(1)
    lfd         24, 88(1)
    lfd         25, 96(1)
    lfd         26, 104(1)
    lfd         27, 112(1)
    lfd         28, 120(1)
    lfd         29, 128(1)
    lfd         30, 136(1)
    lfd         31, 144(1)
    addi        1, 1, 160
    blr
    .size t5_highlight_ps, . - t5_highlight_ps
