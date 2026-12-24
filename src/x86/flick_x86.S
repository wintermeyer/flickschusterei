/*
 * x86-64 kernels (System V ABI): SSE2, SSSE3 and AVX2. The C references in
 * ../flick_dsp.c define the results.
 *
 * Every routine looks at whole blocks only and returns either the index of
 * the first hit or the number of bytes examined; the caller finishes the tail
 * with the next smaller version and then in C.
 */
#if defined(__x86_64__) && !defined(_WIN32) && !defined(FLICK_NO_ASM)

        .intel_syntax noprefix

#ifdef __APPLE__
#define SYM(x) _##x
#define FUNC(x) .globl SYM(x) ; .private_extern SYM(x) ; .p2align 4 ; SYM(x):
#else
#define SYM(x) x
#define FUNC(x) .globl x ; .hidden x ; .type x, @function ; .p2align 4 ; x:
#endif

#define BROADCAST_X(reg, tmp, value) \
        mov     tmp, value ; \
        movd    reg, tmp ; \
        pshufd  reg, reg, 0

        .text

/*
 * size_t flick_text_span_sse2(const uint8_t *p, size_t n)
 *
 * A byte ends the span if it is '<' or \t \n \f \r, or if it is ' ' and the
 * byte after it is whitespace or '<'. The look-ahead needs one byte past the
 * block, so a block is only taken while 17 bytes remain.
 *
 * SSE2 has no unsigned byte compare: x <= 1 is written as min(x, 1) == x.
 */
FUNC(flick_text_span_sse2)
        endbr64
        xor     eax, eax
        cmp     rsi, 17
        jb      flick_ts_sse2_done
        lea     rcx, [rsi - 16]
        BROADCAST_X(xmm8, edx, 0x3c3c3c3c)
        BROADCAST_X(xmm9, edx, 0x20202020)
        BROADCAST_X(xmm10, edx, 0x09090909)
        BROADCAST_X(xmm11, edx, 0x0c0c0c0c)
        BROADCAST_X(xmm12, edx, 0x01010101)
flick_ts_sse2_loop:
        movdqu  xmm0, [rdi + rax]           /* this byte */
        movdqu  xmm1, [rdi + rax + 1]       /* the byte after it */

        movdqa  xmm2, xmm0
        pcmpeqb xmm2, xmm8
        movdqa  xmm3, xmm0
        pcmpeqb xmm3, xmm9                  /* this is ' ' */
        movdqa  xmm4, xmm0
        psubb   xmm4, xmm10
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4                  /* \t \n */
        por     xmm2, xmm5
        movdqa  xmm4, xmm0
        psubb   xmm4, xmm11
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4                  /* \f \r */
        por     xmm2, xmm5                  /* this is '<' or a control */

        movdqa  xmm6, xmm1
        pcmpeqb xmm6, xmm8
        movdqa  xmm7, xmm1
        pcmpeqb xmm7, xmm9
        por     xmm6, xmm7
        movdqa  xmm4, xmm1
        psubb   xmm4, xmm10
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4
        por     xmm6, xmm5
        movdqa  xmm4, xmm1
        psubb   xmm4, xmm11
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4
        por     xmm6, xmm5                  /* next is whitespace or '<' */

        pand    xmm3, xmm6
        por     xmm2, xmm3
        pmovmskb edx, xmm2
        test    edx, edx
        jnz     flick_ts_sse2_hit
        add     rax, 16
        cmp     rax, rcx
        jb      flick_ts_sse2_loop
flick_ts_sse2_done:
        ret
flick_ts_sse2_hit:
        bsf     edx, edx
        add     rax, rdx
        ret

/* size_t flick_text_span_avx2(const uint8_t *p, size_t n): 32 bytes a block */
FUNC(flick_text_span_avx2)
        endbr64
        xor     eax, eax
        cmp     rsi, 33
        jb      flick_ts_avx2_done
        lea     rcx, [rsi - 32]
        mov     edx, 0x3c
        vmovd   xmm8, edx
        vpbroadcastb ymm8, xmm8
        mov     edx, 0x20
        vmovd   xmm9, edx
        vpbroadcastb ymm9, xmm9
        mov     edx, 9
        vmovd   xmm10, edx
        vpbroadcastb ymm10, xmm10
        mov     edx, 12
        vmovd   xmm11, edx
        vpbroadcastb ymm11, xmm11
        mov     edx, 1
        vmovd   xmm12, edx
        vpbroadcastb ymm12, xmm12
flick_ts_avx2_loop:
        vmovdqu ymm0, [rdi + rax]
        vmovdqu ymm1, [rdi + rax + 1]

        vpcmpeqb ymm2, ymm0, ymm8
        vpcmpeqb ymm3, ymm0, ymm9
        vpsubb  ymm4, ymm0, ymm10
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm2, ymm2, ymm5
        vpsubb  ymm4, ymm0, ymm11
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm2, ymm2, ymm5

        vpcmpeqb ymm6, ymm1, ymm8
        vpcmpeqb ymm7, ymm1, ymm9
        vpor    ymm6, ymm6, ymm7
        vpsubb  ymm4, ymm1, ymm10
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm6, ymm6, ymm5
        vpsubb  ymm4, ymm1, ymm11
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm6, ymm6, ymm5

        vpand   ymm3, ymm3, ymm6
        vpor    ymm2, ymm2, ymm3
        vpmovmskb edx, ymm2
        test    edx, edx
        jnz     flick_ts_avx2_hit
        add     rax, 32
        cmp     rax, rcx
        jb      flick_ts_avx2_loop
flick_ts_avx2_done:
        vzeroupper
        ret
flick_ts_avx2_hit:
        bsf     edx, edx
        add     rax, rdx
        vzeroupper
        ret

/*
 * size_t flick_find_set_ssse3(const uint8_t *p, size_t n, const uint8_t nib[32])
 *
 * Member iff nib[c & 15] & nib[16 + (c >> 4)]. pshufb yields zero for an index
 * with the top bit set, so the first lookup takes the byte as it is: bytes
 * from 0x80 up are never members.
 */
FUNC(flick_find_set_ssse3)
        endbr64
        xor     eax, eax
        cmp     rsi, 16
        jb      flick_fs_ssse3_done
        lea     rcx, [rsi - 15]
        movdqu  xmm4, [rdx]
        movdqu  xmm5, [rdx + 16]
        BROADCAST_X(xmm6, r8d, 0x0f0f0f0f)
        pxor    xmm7, xmm7
flick_fs_ssse3_loop:
        movdqu  xmm0, [rdi + rax]
        movdqa  xmm1, xmm0
        psrlw   xmm1, 4
        pand    xmm1, xmm6
        movdqa  xmm2, xmm4
        pshufb  xmm2, xmm0
        movdqa  xmm3, xmm5
        pshufb  xmm3, xmm1
        pand    xmm2, xmm3
        pcmpeqb xmm2, xmm7                  /* 0xff where not a member */
        pmovmskb edx, xmm2
        xor     edx, 0xffff
        jnz     flick_fs_ssse3_hit
        add     rax, 16
        cmp     rax, rcx
        jb      flick_fs_ssse3_loop
flick_fs_ssse3_done:
        ret
flick_fs_ssse3_hit:
        bsf     edx, edx
        add     rax, rdx
        ret

/* size_t flick_find_set_avx2(const uint8_t *p, size_t n, const uint8_t nib[32]) */
FUNC(flick_find_set_avx2)
        endbr64
        xor     eax, eax
        cmp     rsi, 32
        jb      flick_fs_avx2_done
        lea     rcx, [rsi - 31]
        vbroadcasti128 ymm4, xmmword ptr [rdx]
        vbroadcasti128 ymm5, xmmword ptr [rdx + 16]
        mov     r8d, 0x0f
        vmovd   xmm6, r8d
        vpbroadcastb ymm6, xmm6
        vpxor   xmm7, xmm7, xmm7
flick_fs_avx2_loop:
        vmovdqu ymm0, [rdi + rax]
        vpsrlw  ymm1, ymm0, 4
        vpand   ymm1, ymm1, ymm6
        vpshufb ymm2, ymm4, ymm0
        vpshufb ymm3, ymm5, ymm1
        vpand   ymm2, ymm2, ymm3
        vpcmpeqb ymm2, ymm2, ymm7
        vpmovmskb edx, ymm2
        not     edx
        test    edx, edx
        jnz     flick_fs_avx2_hit
        add     rax, 32
        cmp     rax, rcx
        jb      flick_fs_avx2_loop
flick_fs_avx2_done:
        vzeroupper
        ret
flick_fs_avx2_hit:
        bsf     edx, edx
        add     rax, rdx
        vzeroupper
        ret

/*
 * size_t flick_ws_span_sse2(const uint8_t *p, size_t n)
 *
 * Counts leading bytes that are ' ' \t \n \f \r.
 */
FUNC(flick_ws_span_sse2)
        endbr64
        xor     eax, eax
        cmp     rsi, 16
        jb      flick_ws_sse2_done
        lea     rcx, [rsi - 15]
        BROADCAST_X(xmm9, edx, 0x20202020)
        BROADCAST_X(xmm10, edx, 0x09090909)
        BROADCAST_X(xmm11, edx, 0x0c0c0c0c)
        BROADCAST_X(xmm12, edx, 0x01010101)
flick_ws_sse2_loop:
        movdqu  xmm0, [rdi + rax]
        movdqa  xmm2, xmm0
        pcmpeqb xmm2, xmm9
        movdqa  xmm4, xmm0
        psubb   xmm4, xmm10
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4
        por     xmm2, xmm5
        movdqa  xmm4, xmm0
        psubb   xmm4, xmm11
        movdqa  xmm5, xmm4
        pminub  xmm5, xmm12
        pcmpeqb xmm5, xmm4
        por     xmm2, xmm5                  /* whitespace */
        pmovmskb edx, xmm2
        xor     edx, 0xffff
        jnz     flick_ws_sse2_hit
        add     rax, 16
        cmp     rax, rcx
        jb      flick_ws_sse2_loop
flick_ws_sse2_done:
        ret
flick_ws_sse2_hit:
        bsf     edx, edx
        add     rax, rdx
        ret

/* size_t flick_ws_span_avx2(const uint8_t *p, size_t n) */
FUNC(flick_ws_span_avx2)
        endbr64
        xor     eax, eax
        cmp     rsi, 32
        jb      flick_ws_avx2_done
        lea     rcx, [rsi - 31]
        mov     edx, 0x20
        vmovd   xmm9, edx
        vpbroadcastb ymm9, xmm9
        mov     edx, 9
        vmovd   xmm10, edx
        vpbroadcastb ymm10, xmm10
        mov     edx, 12
        vmovd   xmm11, edx
        vpbroadcastb ymm11, xmm11
        mov     edx, 1
        vmovd   xmm12, edx
        vpbroadcastb ymm12, xmm12
flick_ws_avx2_loop:
        vmovdqu ymm0, [rdi + rax]
        vpcmpeqb ymm2, ymm0, ymm9
        vpsubb  ymm4, ymm0, ymm10
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm2, ymm2, ymm5
        vpsubb  ymm4, ymm0, ymm11
        vpminub ymm5, ymm4, ymm12
        vpcmpeqb ymm5, ymm5, ymm4
        vpor    ymm2, ymm2, ymm5
        vpmovmskb edx, ymm2
        not     edx
        test    edx, edx
        jnz     flick_ws_avx2_hit
        add     rax, 32
        cmp     rax, rcx
        jb      flick_ws_avx2_loop
flick_ws_avx2_done:
        vzeroupper
        ret
flick_ws_avx2_hit:
        bsf     edx, edx
        add     rax, rdx
        vzeroupper
        ret

/*
 * unsigned flick_class_or_ssse3(const uint8_t *p, size_t n, const uint8_t nib[32])
 *
 * n is at least 16. Or-s nib[c & 15] & nib[16 + (c >> 4)] over all bytes. The
 * last block is the final 16 bytes whatever n is: or-ing a byte twice changes
 * nothing, so no tail is left over.
 */
FUNC(flick_class_or_ssse3)
        endbr64
        movdqu  xmm4, [rdx]
        movdqu  xmm5, [rdx + 16]
        BROADCAST_X(xmm6, r8d, 0x0f0f0f0f)
        pxor    xmm7, xmm7
        lea     rsi, [rdi + rsi - 16]       /* start of the last block */
flick_co_ssse3_loop:
        cmp     rdi, rsi
        cmova   rdi, rsi
        movdqu  xmm0, [rdi]
        movdqa  xmm1, xmm0
        psrlw   xmm1, 4
        pand    xmm1, xmm6
        movdqa  xmm2, xmm4
        pshufb  xmm2, xmm0
        movdqa  xmm3, xmm5
        pshufb  xmm3, xmm1
        pand    xmm2, xmm3
        por     xmm7, xmm2
        lea     rdi, [rdi + 16]             /* keeps the flags of the cmp above */
        jb      flick_co_ssse3_loop
        movdqa  xmm0, xmm7
        psrldq  xmm0, 8
        por     xmm7, xmm0
        movq    rax, xmm7
        mov     rdx, rax
        shr     rdx, 32
        or      rax, rdx
        mov     edx, eax
        shr     edx, 16
        or      eax, edx
        mov     edx, eax
        shr     edx, 8
        or      eax, edx
        and     eax, 0xff
        ret

/* unsigned flick_class_or_avx2(...): n is at least 32, the last block overlaps */
FUNC(flick_class_or_avx2)
        endbr64
        vbroadcasti128 ymm4, xmmword ptr [rdx]
        vbroadcasti128 ymm5, xmmword ptr [rdx + 16]
        mov     r8d, 0x0f
        vmovd   xmm6, r8d
        vpbroadcastb ymm6, xmm6
        vpxor   xmm7, xmm7, xmm7
        lea     rsi, [rdi + rsi - 32]
flick_co_avx2_loop:
        cmp     rdi, rsi
        cmova   rdi, rsi
        vmovdqu ymm0, [rdi]
        vpsrlw  ymm1, ymm0, 4
        vpand   ymm1, ymm1, ymm6
        vpshufb ymm2, ymm4, ymm0
        vpshufb ymm3, ymm5, ymm1
        vpand   ymm2, ymm2, ymm3
        vpor    ymm7, ymm7, ymm2
        lea     rdi, [rdi + 32]
        jb      flick_co_avx2_loop
        vextracti128 xmm0, ymm7, 1
        vpor    xmm7, xmm7, xmm0
        vpsrldq xmm0, xmm7, 8
        vpor    xmm7, xmm7, xmm0
        vmovq   rax, xmm7
        mov     rdx, rax
        shr     rdx, 32
        or      rax, rdx
        mov     edx, eax
        shr     edx, 16
        or      eax, edx
        mov     edx, eax
        shr     edx, 8
        or      eax, edx
        and     eax, 0xff
        vzeroupper
        ret

#endif

#if defined(__ELF__)
        .section .note.GNU-stack,"",%progbits
#endif
