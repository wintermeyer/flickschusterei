/*
 * NEON kernels. The C references in ../flick_dsp.c define the results.
 *
 * Every routine is called with n >= 16, looks at whole 16-byte blocks only and
 * returns either the index of the first hit or the number of bytes examined;
 * the caller finishes the tail in C.
 *
 * Two ways to classify a block:
 *   - one table of 64 bytes: tbl(t, c). One instruction, for sets below 64;
 *     tbl gives 0 for every index past its table.
 *   - two tables: tbl(lo, c & 15) & tbl(hi, c >> 4). Five instructions, for
 *     any set within eight rows of the ASCII table, and with class bits.
 * The x86 file has a third, which the browsers' tokenizers use as well
 * (Firefox: htmlaccel.h, WebKit: HTMLDocumentParserFastPath.cpp):
 * tbl(t, c & 15) == c, for sets whose members all differ in the low nibble.
 *
 * The loops count an index up and compare it. Counting a negative index up to
 * zero saves the compare, but measured no faster on an Apple M4.
 *
 * The position of a hit comes from shrn, which leaves 4 bits per byte.
 */
#if defined(__aarch64__) && !defined(FLICK_NO_ASM)

#ifdef __APPLE__
#define SYM(x) _##x
#define FUNC(x) .globl SYM(x) %% .private_extern SYM(x) %% .p2align 4 %% SYM(x):
#else
#define SYM(x) x
#define FUNC(x) .globl x ; .hidden x ; .type x, %function ; .p2align 4 ; x:
#endif

        .text

        .p2align 4
Lflick_stop:                                // bytes 0 to 63: 0x11 for ' ', 0x22 for \t \n \f \r & <
        .byte   0, 0, 0, 0, 0, 0, 0, 0, 0, 0x22, 0x22, 0, 0x22, 0x22, 0, 0
        .byte   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        .byte   0x11, 0, 0, 0, 0, 0, 0x22, 0, 0, 0, 0, 0, 0, 0, 0, 0
        .byte   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x22, 0, 0, 0
Lflick_below:                               // loaded from +16-i: ff in lanes below i
        .byte   -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
        .byte   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0

/*
 * size_t flick_text_copy_neon(uint8_t *dst, const uint8_t *src, size_t n)
 *
 * With A = whitespace, '<' or '&', a byte is a hit if it is in A and is not
 * ' ', or if it is in A and the byte before it is ' '. In the second case the
 * span ends at that space already; the caller takes the step back.
 *
 * All of A lies below 64, so one lookup in a table of 64 bytes classifies a
 * block, and tbl gives 0 for every byte from 64 up. shrn leaves a nibble for
 * each byte: 1 for ' ', 2 for the rest of A. The rule about the byte before
 * is then one addition: a 1 moved up by one byte turns a 1 into a 2, and a
 * hit is a nibble with bit 1 set.
 */
FUNC(flick_text_copy_neon)
        hint    #34                         // bti c
        adr     x5, Lflick_stop
        ld1     {v16.16b, v17.16b, v18.16b, v19.16b}, [x5]
        sub     x4, x2, #16
        mov     x6, #0                      // 1 if the block before ended in ' '
        mov     x3, #0
1:      ldr     q0, [x1, x3]
        tbl     v1.16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v0.16b
        str     q0, [x0, x3]
        shrn    v1.8b, v1.8h, #4
        fmov    x5, d1
        and     x7, x5, #0x1111111111111111
        orr     x6, x6, x7, lsl #4          // 1 where the byte before is ' '
        add     x5, x5, x6
        lsr     x6, x7, #60
        tst     x5, #0x2222222222222222
        b.ne    2f
        add     x3, x3, #16
        cmp     x3, x4
        b.ls    1b
        mov     x0, x3
        ret
2:      and     x5, x5, #0x2222222222222222
        rbit    x5, x5
        clz     x5, x5
        add     x0, x3, x5, lsr #2
        ret

/*
 * size_t flick_copy_until_neon(uint8_t *dst, const uint8_t *src, size_t n,
 *                              const uint8_t nib[32])
 *
 * Member iff nib[c & 15] & nib[16 + (c >> 4)]. Bytes from 0x80 up index the
 * empty upper half of the second table.
 */
FUNC(flick_copy_until_neon)
        hint    #34                         // bti c
        ldp     q16, q17, [x3]
        movi    v18.16b, #0x0f
        mov     x3, #0
        sub     x4, x2, #16
1:      ldr     q0, [x1, x3]
        and     v1.16b, v0.16b, v18.16b
        ushr    v2.16b, v0.16b, #4
        tbl     v1.16b, {v16.16b}, v1.16b
        tbl     v2.16b, {v17.16b}, v2.16b
        str     q0, [x0, x3]
        cmtst   v1.16b, v1.16b, v2.16b
        shrn    v1.8b, v1.8h, #4
        fmov    x5, d1
        cbnz    x5, 2f
        add     x3, x3, #16
        cmp     x3, x4
        b.ls    1b
        mov     x0, x3
        ret
2:      rbit    x5, x5
        clz     x5, x5
        add     x0, x3, x5, lsr #2
        ret

/*
 * size_t flick_attr_span_neon(const uint8_t *p, size_t n, const uint8_t nib[32],
 *                             unsigned quote, unsigned *cls)
 *
 * Looks for the quote and or-s nib[c & 15] & nib[16 + (c >> 4)] over the bytes
 * before it.
 */
FUNC(flick_attr_span_neon)
        hint    #34                         // bti c
        ldp     q16, q17, [x2]
        movi    v18.16b, #0x0f
        dup     v19.16b, w3
        movi    v5.16b, #0
        mov     x2, #0
        sub     x6, x1, #16
1:      ldr     q0, [x0, x2]
        and     v2.16b, v0.16b, v18.16b
        ushr    v3.16b, v0.16b, #4
        tbl     v2.16b, {v16.16b}, v2.16b
        tbl     v3.16b, {v17.16b}, v3.16b
        cmeq    v1.16b, v0.16b, v19.16b
        and     v2.16b, v2.16b, v3.16b
        shrn    v1.8b, v1.8h, #4
        fmov    x5, d1
        cbnz    x5, 2f
        orr     v5.16b, v5.16b, v2.16b
        add     x2, x2, #16
        cmp     x2, x6
        b.ls    1b
        b       3f
2:      rbit    x5, x5
        clz     x5, x5
        lsr     x5, x5, #2
        adr     x7, Lflick_below + 16
        sub     x7, x7, x5
        ldr     q1, [x7]
        and     v2.16b, v2.16b, v1.16b      // only the bytes before the quote
        orr     v5.16b, v5.16b, v2.16b
        add     x2, x2, x5
3:      ext     v1.16b, v5.16b, v5.16b, #8
        orr     v1.8b, v1.8b, v5.8b
        fmov    x5, d1
        orr     x5, x5, x5, lsr #32
        orr     w5, w5, w5, lsr #16
        orr     w5, w5, w5, lsr #8
        and     w5, w5, #0xff
        str     w5, [x4]
        mov     x0, x2
        ret

#endif

#if defined(__ELF__)
        .section .note.GNU-stack,"",%progbits
#endif
