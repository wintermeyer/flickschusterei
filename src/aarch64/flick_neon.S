/*
 * NEON kernels. The C references in ../flick_dsp.c define the results.
 *
 * Both routines look at whole 16-byte blocks only and return either the index
 * of the first hit or the number of bytes examined; the caller finishes the
 * tail in C.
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

/*
 * size_t flick_text_span_neon(const uint8_t *p, size_t n)
 *
 * A byte ends the span if it is '<' or \t \n \f \r, or if it is ' ' and the
 * byte after it is whitespace or '<'. The look-ahead needs one byte past the
 * block, so a block is only taken while 17 bytes remain.
 */
FUNC(flick_text_span_neon)
        hint    #34                         // bti c
        mov     x2, #0
        cmp     x1, #17
        b.lo    9f
        sub     x3, x1, #16
        movi    v16.16b, #0x3c              // '<'
        movi    v17.16b, #0x20              // ' '
        movi    v18.16b, #9
        movi    v19.16b, #12
        movi    v20.16b, #2
1:      add     x4, x0, x2
        ldr     q0, [x4]                    // this byte
        ldur    q1, [x4, #1]                // the byte after it
        cmeq    v2.16b, v0.16b, v16.16b
        cmeq    v3.16b, v0.16b, v17.16b     // this is ' '
        sub     v4.16b, v0.16b, v18.16b
        sub     v5.16b, v0.16b, v19.16b
        cmhi    v4.16b, v20.16b, v4.16b     // \t \n
        cmhi    v5.16b, v20.16b, v5.16b     // \f \r
        orr     v2.16b, v2.16b, v4.16b
        orr     v2.16b, v2.16b, v5.16b      // this is '<' or a control
        cmeq    v6.16b, v1.16b, v16.16b
        cmeq    v7.16b, v1.16b, v17.16b
        sub     v4.16b, v1.16b, v18.16b
        sub     v5.16b, v1.16b, v19.16b
        cmhi    v4.16b, v20.16b, v4.16b
        cmhi    v5.16b, v20.16b, v5.16b
        orr     v6.16b, v6.16b, v7.16b
        orr     v4.16b, v4.16b, v5.16b
        orr     v6.16b, v6.16b, v4.16b      // next is whitespace or '<'
        and     v3.16b, v3.16b, v6.16b
        orr     v2.16b, v2.16b, v3.16b
        shrn    v2.8b, v2.8h, #4            // 4 bits per byte
        fmov    x5, d2
        cbnz    x5, 2f
        add     x2, x2, #16
        cmp     x2, x3
        b.lo    1b
9:      mov     x0, x2
        ret
2:      rbit    x5, x5
        clz     x5, x5
        add     x0, x2, x5, lsr #2
        ret

/*
 * size_t flick_find_set_neon(const uint8_t *p, size_t n, const uint8_t nib[32])
 *
 * Member iff nib[c & 15] & nib[16 + (c >> 4)]. Bytes from 0x80 up index the
 * empty upper half of the second table.
 */
FUNC(flick_find_set_neon)
        hint    #34                         // bti c
        mov     x3, #0
        cmp     x1, #16
        b.lo    9f
        sub     x4, x1, #15
        ldp     q16, q17, [x2]
        movi    v18.16b, #0x0f
1:      ldr     q0, [x0, x3]
        and     v1.16b, v0.16b, v18.16b
        ushr    v2.16b, v0.16b, #4
        tbl     v1.16b, {v16.16b}, v1.16b
        tbl     v2.16b, {v17.16b}, v2.16b
        and     v1.16b, v1.16b, v2.16b
        cmtst   v1.16b, v1.16b, v1.16b
        shrn    v1.8b, v1.8h, #4
        fmov    x5, d1
        cbnz    x5, 2f
        add     x3, x3, #16
        cmp     x3, x4
        b.lo    1b
9:      mov     x0, x3
        ret
2:      rbit    x5, x5
        clz     x5, x5
        add     x0, x3, x5, lsr #2
        ret

/*
 * size_t flick_ws_span_neon(const uint8_t *p, size_t n)
 *
 * Counts leading bytes that are ' ' \t \n \f \r.
 */
FUNC(flick_ws_span_neon)
        hint    #34                         // bti c
        mov     x2, #0
        cmp     x1, #16
        b.lo    9f
        sub     x3, x1, #15
        movi    v17.16b, #0x20
        movi    v18.16b, #9
        movi    v19.16b, #12
        movi    v20.16b, #2
1:      ldr     q0, [x0, x2]
        cmeq    v2.16b, v0.16b, v17.16b
        sub     v4.16b, v0.16b, v18.16b
        sub     v5.16b, v0.16b, v19.16b
        cmhi    v4.16b, v20.16b, v4.16b
        cmhi    v5.16b, v20.16b, v5.16b
        orr     v2.16b, v2.16b, v4.16b
        orr     v2.16b, v2.16b, v5.16b      // whitespace
        mvn     v2.16b, v2.16b
        shrn    v2.8b, v2.8h, #4
        fmov    x5, d2
        cbnz    x5, 2f
        add     x2, x2, #16
        cmp     x2, x3
        b.lo    1b
9:      mov     x0, x2
        ret
2:      rbit    x5, x5
        clz     x5, x5
        add     x0, x2, x5, lsr #2
        ret

/*
 * unsigned flick_class_or_neon(const uint8_t *p, size_t n, const uint8_t nib[32])
 *
 * n is at least 16. Or-s nib[c & 15] & nib[16 + (c >> 4)] over all bytes. The
 * last block is the final 16 bytes whatever n is: or-ing a byte twice changes
 * nothing, so no tail is left over.
 */
FUNC(flick_class_or_neon)
        hint    #34                         // bti c
        ldp     q16, q17, [x2]
        movi    v18.16b, #0x0f
        movi    v3.16b, #0
        add     x1, x0, x1
        sub     x1, x1, #16                 // start of the last block
1:      cmp     x0, x1
        csel    x0, x1, x0, hi
        ldr     q0, [x0], #16
        and     v1.16b, v0.16b, v18.16b
        ushr    v2.16b, v0.16b, #4
        tbl     v1.16b, {v16.16b}, v1.16b
        tbl     v2.16b, {v17.16b}, v2.16b
        and     v1.16b, v1.16b, v2.16b
        orr     v3.16b, v3.16b, v1.16b
        b.lo    1b                          // flags of the cmp above: more blocks
        fmov    x4, d3
        mov     x5, v3.d[1]
        orr     x4, x4, x5
        orr     x4, x4, x4, lsr #32
        orr     x4, x4, x4, lsr #16
        orr     x4, x4, x4, lsr #8
        and     x0, x4, #0xff
        ret

#endif

#if defined(__ELF__)
        .section .note.GNU-stack,"",%progbits
#endif
