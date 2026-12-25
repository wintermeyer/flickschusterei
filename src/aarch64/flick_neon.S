/*
 * NEON kernels. The C references in ../flick_dsp.c define the results.
 *
 * Every routine is called with n >= 16, looks at whole 16-byte blocks only and
 * returns either the index of the first hit or the number of bytes examined;
 * the caller finishes the tail in C.
 *
 * Two ways to classify a block, both also found in the browsers' tokenizers:
 *   - one table: tbl(t, c & 15) == c. Three instructions, for sets whose
 *     members all differ in the low nibble (Firefox: htmlaccel.h, WebKit:
 *     HTMLDocumentParserFastPath.cpp).
 *   - two tables: tbl(lo, c & 15) & tbl(hi, c >> 4). Five instructions, for
 *     any set within eight rows of the ASCII table, and with class bits.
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
Lflick_ws_amp:                              // \t \n \f \r ' ' and &, by low nibble
        .byte   0x20, 0, 0, 0, 0, 0, 0x26, 0, 0, 0x09, 0x0a, 0, 0x0c, 0x0d, 0, 0
Lflick_below:                               // loaded from +16-i: ff in lanes below i
        .byte   -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
        .byte   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0

/*
 * size_t flick_text_copy_neon(uint8_t *dst, const uint8_t *src, size_t n)
 *
 * With A = whitespace, '<' or '&', a byte is a hit if it is in A and is not
 * ' ', or if it is in A and the byte before it is ' '. In the second case the
 * span ends at that space already; the caller takes the step back.
 */
FUNC(flick_text_copy_neon)
        hint    #34                         // bti c
        adr     x5, Lflick_ws_amp
        ldr     q16, [x5]
        movi    v17.16b, #0x0f
        movi    v18.16b, #0x3c              // '<'
        movi    v19.16b, #0x20              // ' '
        movi    v5.16b, #0                  // spaces of the block before
        mov     x3, #0
        sub     x4, x2, #16
1:      ldr     q0, [x1, x3]
        and     v1.16b, v0.16b, v17.16b
        tbl     v1.16b, {v16.16b}, v1.16b
        cmeq    v2.16b, v0.16b, v18.16b
        cmeq    v1.16b, v1.16b, v0.16b
        cmeq    v3.16b, v0.16b, v19.16b
        str     q0, [x0, x3]
        orr     v1.16b, v1.16b, v2.16b      // A
        ext     v4.16b, v5.16b, v3.16b, #15 // the byte before is ' '
        orn     v4.16b, v4.16b, v3.16b      // ... or this one is not
        and     v1.16b, v1.16b, v4.16b
        shrn    v1.8b, v1.8h, #4
        fmov    x5, d1
        mov     v5.16b, v3.16b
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
