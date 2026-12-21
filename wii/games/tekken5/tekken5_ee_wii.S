/* SPDX-License-Identifier: MIT
   Tekken 5's functions written for the host (tekken5_ee*.cpp), the parts in Broadway's paired singles.
   The game's product of two matrices (VMULAX, VMADDAY, VMADDAZ, VMADDW a row): row j of the result is a's four rows
   weighted by the four numbers of b's row j. Two floats a register: a row's product is eight instructions where the
   scalar sums are sixteen, and a's rows are loaded once. The same sums in the same order as the C++ (a multiply and
   add in one, as the Wii's natives are compiled), so the same bits.
   GQR0 is 0 (floats, no scale), as libogc leaves it. */

    .text

    /* f10, f11: the row of b in f8 (x y), f9 (z w) through a's rows in f0..f7 */
    .macro  row
    ps_muls0    10, 0, 8
    ps_muls0    11, 1, 8
    ps_madds1   10, 2, 8, 10
    ps_madds1   11, 3, 8, 11
    ps_madds0   10, 4, 9, 10
    ps_madds0   11, 5, 9, 11
    ps_madds1   10, 6, 9, 10
    ps_madds1   11, 7, 9, 11
    .endm

    .macro  rows_of_a base, at
    psq_l       0, \at(\base), 0, 0
    psq_l       1, \at+8(\base), 0, 0
    psq_l       2, \at+16(\base), 0, 0
    psq_l       3, \at+24(\base), 0, 0
    psq_l       4, \at+32(\base), 0, 0
    psq_l       5, \at+40(\base), 0, 0
    psq_l       6, \at+48(\base), 0, 0
    psq_l       7, \at+56(\base), 0, 0
    .endm

/* void t5_mx_mul(float *out, const float *a, const float *b): sixteen floats each, the host's. out may be a or b. */
    .globl t5_mx_mul
    .type t5_mx_mul, @function
t5_mx_mul:
    rows_of_a   4, 0
    .irp j, 0, 16, 32, 48
    psq_l       8, \j(5), 0, 0
    psq_l       9, \j+8(5), 0, 0
    row
    psq_st      10, \j(3), 0, 0
    psq_st      11, \j+8(3), 0, 0
    .endr
    blr
    .size t5_mx_mul, . - t5_mx_mul

/* void t5_mx_mul_acc(float *out, const float *a, const float *b, float *acc): the same, and the last row's sum of
   its first three terms in acc: what the vector unit's programs at 0xC00 and 0xC80 leave in the accumulator. out may
   be a or b. */
    .globl t5_mx_mul_acc
    .type t5_mx_mul_acc, @function
t5_mx_mul_acc:
    rows_of_a   4, 0
    .irp j, 0, 16, 32
    psq_l       8, \j(5), 0, 0
    psq_l       9, \j+8(5), 0, 0
    row
    psq_st      10, \j(3), 0, 0
    psq_st      11, \j+8(3), 0, 0
    .endr
    psq_l       8, 48(5), 0, 0
    psq_l       9, 56(5), 0, 0
    ps_muls0    10, 0, 8
    ps_muls0    11, 1, 8
    ps_madds1   10, 2, 8, 10
    ps_madds1   11, 3, 8, 11
    ps_madds0   10, 4, 9, 10
    ps_madds0   11, 5, 9, 11
    psq_st      10, 0(6), 0, 0
    psq_st      11, 8(6), 0, 0
    ps_madds1   10, 6, 9, 10
    ps_madds1   11, 7, 9, 11
    psq_st      10, 48(3), 0, 0
    psq_st      11, 56(3), 0, 0
    blr
    .size t5_mx_mul_acc, . - t5_mx_mul_acc

/* void t5_mx_mul_le(uint8_t *out, const uint8_t *a, const uint8_t *b): the same on the game's memory (little-endian
   floats, any alignment of four): the words turned onto the stack and from it. out may be a or b. */
    .macro  turned_in from, to
    lwbrx       0, 0, \from
    lwbrx       6, 8, \from
    lwbrx       7, 9, \from
    lwbrx       11, 10, \from
    addi        \from, \from, 16
    stw         0, \to(1)
    stw         6, \to+4(1)
    stw         7, \to+8(1)
    stw         11, \to+12(1)
    .endm

    .globl t5_mx_mul_le
    .type t5_mx_mul_le, @function
t5_mx_mul_le:
    stwu        1, -144(1)
    li          8, 4
    li          9, 8
    li          10, 12
    .irp j, 8, 24, 40, 56
    turned_in   4, \j
    .endr
    .irp j, 72, 88, 104, 120
    turned_in   5, \j
    .endr
    rows_of_a   1, 8
    .irp j, 0, 16, 32, 48
    psq_l       8, 72+\j(1), 0, 0
    psq_l       9, 80+\j(1), 0, 0
    row
    psq_st      10, 8+\j(1), 0, 0
    psq_st      11, 16+\j(1), 0, 0
    .endr
    .irp j, 8, 24, 40, 56
    lwz         0, \j(1)
    lwz         6, \j+4(1)
    lwz         7, \j+8(1)
    lwz         11, \j+12(1)
    stwbrx      0, 0, 3
    stwbrx      6, 8, 3
    stwbrx      7, 9, 3
    stwbrx      11, 10, 3
    addi        3, 3, 16
    .endr
    addi        1, 1, 144
    blr
    .size t5_mx_mul_le, . - t5_mx_mul_le
