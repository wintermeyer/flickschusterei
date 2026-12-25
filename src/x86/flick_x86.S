/*
 * x86-64 kernels (System V ABI): SSSE3 and AVX2. The C references in
 * ../flick_dsp.c define the results.
 *
 * Every routine is called with at least one block of input, looks at whole
 * blocks only and returns either the index of the first hit or the number of
 * bytes examined; the caller finishes the tail with the next smaller version
 * and then in C. The NEON file explains the two ways to classify a block.
 *
 * pshufb looks at the low nibble by itself and gives 0 for bytes from 0x80 up.
 * No set has a member up there, so the lookup needs no mask.
 */
#if defined(__x86_64__) && !defined(_WIN32) && !defined(FLICK_NO_ASM)

        .intel_syntax noprefix

#ifdef __APPLE__
#define SYM(x) _##x
#define FUNC(x) .globl SYM(x) ; .private_extern SYM(x) ; .p2align 4 ; SYM(x):
#define RODATA .section __TEXT,__const
#else
#define SYM(x) x
#define FUNC(x) .globl x ; .hidden x ; .type x, @function ; .p2align 4 ; x:
#define RODATA .section .rodata
#endif

        RODATA
        .p2align 5
flick_ws_amp:                               /* \t \n \f \r ' ' and &, by low nibble */
        .byte   0x20, 0, 0, 0, 0, 0, 0x26, 0, 0, 0x09, 0x0a, 0, 0x0c, 0x0d, 0, 0
flick_x0f:
        .fill   16, 1, 0x0f
flick_lt:
        .fill   16, 1, 0x3c
flick_sp:
        .fill   16, 1, 0x20
        .p2align 5
flick_below:                                /* loaded from +32-i: ff in lanes below i */
        .fill   32, 1, 0xff
        .fill   32, 1, 0

        .text

/*
 * size_t flick_text_copy_ssse3(uint8_t *dst, const uint8_t *src, size_t n)
 *
 * With A = whitespace, '<' or '&', a byte is a hit if it is in A and is not
 * ' ', or if it is in A and the byte before it is ' '. In the second case the
 * span ends at that space already; the caller takes the step back.
 */
FUNC(flick_text_copy_ssse3)
        endbr64
        movdqa  xmm8, [rip + flick_ws_amp]
        movdqa  xmm9, [rip + flick_lt]
        movdqa  xmm10, [rip + flick_sp]
        xor     eax, eax
        xor     r8d, r8d                    /* the last block ended in ' ' */
        sub     rdx, 16
flick_tc_ssse3_loop:
        movdqu  xmm0, [rsi + rax]
        movdqa  xmm1, xmm8
        pshufb  xmm1, xmm0
        pcmpeqb xmm1, xmm0
        movdqa  xmm2, xmm0
        pcmpeqb xmm2, xmm9
        por     xmm1, xmm2
        movdqa  xmm3, xmm0
        pcmpeqb xmm3, xmm10
        movdqu  [rdi + rax], xmm0
        pmovmskb ecx, xmm1                  /* A */
        pmovmskb r9d, xmm3                  /* ' ' */
        lea     r10d, [r8 + r9 * 2]         /* the byte before is ' ' */
        mov     r8d, r9d
        shr     r8d, 15
        not     r9d
        or      r9d, r10d
        and     ecx, r9d
        jnz     flick_tc_ssse3_hit
        add     rax, 16
        cmp     rax, rdx
        jbe     flick_tc_ssse3_loop
        ret
flick_tc_ssse3_hit:
        bsf     ecx, ecx
        add     rax, rcx
        ret

/* size_t flick_text_copy_avx2(uint8_t *dst, const uint8_t *src, size_t n) */
FUNC(flick_text_copy_avx2)
        endbr64
        vbroadcasti128 ymm8, [rip + flick_ws_amp]
        vbroadcasti128 ymm9, [rip + flick_lt]
        vbroadcasti128 ymm10, [rip + flick_sp]
        xor     eax, eax
        xor     r8d, r8d
        sub     rdx, 32
flick_tc_avx2_loop:
        vmovdqu ymm0, [rsi + rax]
        vpshufb ymm1, ymm8, ymm0
        vpcmpeqb ymm1, ymm1, ymm0
        vpcmpeqb ymm2, ymm0, ymm9
        vpor    ymm1, ymm1, ymm2
        vpcmpeqb ymm3, ymm0, ymm10
        vmovdqu [rdi + rax], ymm0
        vpmovmskb ecx, ymm1
        vpmovmskb r9d, ymm3
        lea     r10d, [r8 + r9 * 2]
        mov     r8d, r9d
        shr     r8d, 31
        not     r9d
        or      r9d, r10d
        and     ecx, r9d
        jnz     flick_tc_avx2_hit
        add     rax, 32
        cmp     rax, rdx
        jbe     flick_tc_avx2_loop
        vzeroupper
        ret
flick_tc_avx2_hit:
        bsf     ecx, ecx
        add     rax, rcx
        vzeroupper
        ret

/*
 * size_t flick_copy_until_ssse3(uint8_t *dst, const uint8_t *src, size_t n,
 *                               const uint8_t nib[32])
 *
 * Member iff nib[c & 15] & nib[16 + (c >> 4)].
 */
FUNC(flick_copy_until_ssse3)
        endbr64
        movdqu  xmm8, [rcx]
        movdqu  xmm9, [rcx + 16]
        movdqa  xmm10, [rip + flick_x0f]
        pxor    xmm11, xmm11
        xor     eax, eax
        sub     rdx, 16
flick_cu_ssse3_loop:
        movdqu  xmm0, [rsi + rax]
        movdqa  xmm1, xmm8
        pshufb  xmm1, xmm0
        movdqa  xmm2, xmm0
        psrlw   xmm2, 4
        pand    xmm2, xmm10
        movdqa  xmm3, xmm9
        pshufb  xmm3, xmm2
        movdqu  [rdi + rax], xmm0
        pand    xmm1, xmm3
        pcmpeqb xmm1, xmm11                 /* not a member */
        pmovmskb ecx, xmm1
        xor     ecx, 0xffff
        jnz     flick_cu_ssse3_hit
        add     rax, 16
        cmp     rax, rdx
        jbe     flick_cu_ssse3_loop
        ret
flick_cu_ssse3_hit:
        bsf     ecx, ecx
        add     rax, rcx
        ret

/* size_t flick_copy_until_avx2(uint8_t *dst, const uint8_t *src, size_t n, nib) */
FUNC(flick_copy_until_avx2)
        endbr64
        vbroadcasti128 ymm8, [rcx]
        vbroadcasti128 ymm9, [rcx + 16]
        vbroadcasti128 ymm10, [rip + flick_x0f]
        vpxor   xmm11, xmm11, xmm11
        xor     eax, eax
        sub     rdx, 32
flick_cu_avx2_loop:
        vmovdqu ymm0, [rsi + rax]
        vpshufb ymm1, ymm8, ymm0
        vpsrlw  ymm2, ymm0, 4
        vpand   ymm2, ymm2, ymm10
        vpshufb ymm2, ymm9, ymm2
        vmovdqu [rdi + rax], ymm0
        vpand   ymm1, ymm1, ymm2
        vpcmpeqb ymm1, ymm1, ymm11
        vpmovmskb ecx, ymm1
        inc     ecx                         /* all ones become 0; else the lowest set bit is the first member */
        jnz     flick_cu_avx2_hit
        add     rax, 32
        cmp     rax, rdx
        jbe     flick_cu_avx2_loop
        vzeroupper
        ret
flick_cu_avx2_hit:
        bsf     ecx, ecx
        add     rax, rcx
        vzeroupper
        ret

/*
 * size_t flick_attr_span_ssse3(const uint8_t *p, size_t n, const uint8_t nib[32],
 *                              unsigned quote, unsigned *cls)
 *
 * Looks for the quote and or-s nib[c & 15] & nib[16 + (c >> 4)] over the bytes
 * before it.
 */
FUNC(flick_attr_span_ssse3)
        endbr64
        movdqu  xmm8, [rdx]
        movdqu  xmm9, [rdx + 16]
        movdqa  xmm10, [rip + flick_x0f]
        pxor    xmm5, xmm5
        movd    xmm11, ecx
        pshufb  xmm11, xmm5                 /* the quote in every lane */
        xor     eax, eax
        sub     rsi, 16
flick_as_ssse3_loop:
        movdqu  xmm0, [rdi + rax]
        movdqa  xmm1, xmm8
        pshufb  xmm1, xmm0
        movdqa  xmm2, xmm0
        psrlw   xmm2, 4
        pand    xmm2, xmm10
        movdqa  xmm3, xmm9
        pshufb  xmm3, xmm2
        pand    xmm1, xmm3
        pcmpeqb xmm0, xmm11
        pmovmskb ecx, xmm0
        test    ecx, ecx
        jnz     flick_as_ssse3_hit
        por     xmm5, xmm1
        add     rax, 16
        cmp     rax, rsi
        jbe     flick_as_ssse3_loop
        jmp     flick_as_ssse3_done
flick_as_ssse3_hit:
        bsf     ecx, ecx
        add     rax, rcx
        lea     rdx, [rip + flick_below + 32]
        sub     rdx, rcx
        movdqu  xmm0, [rdx]
        pand    xmm1, xmm0                  /* only the bytes before the quote */
        por     xmm5, xmm1
flick_as_ssse3_done:
        pshufd  xmm1, xmm5, 0x4e
        por     xmm5, xmm1
        pshufd  xmm1, xmm5, 0xb1
        por     xmm5, xmm1
        movd    ecx, xmm5
        mov     edx, ecx
        shr     edx, 16
        or      ecx, edx
        mov     edx, ecx
        shr     edx, 8
        or      ecx, edx
        movzx   ecx, cl
        mov     [r8], ecx
        ret

/* size_t flick_attr_span_avx2(const uint8_t *p, size_t n, nib, quote, cls) */
FUNC(flick_attr_span_avx2)
        endbr64
        vbroadcasti128 ymm8, [rdx]
        vbroadcasti128 ymm9, [rdx + 16]
        vbroadcasti128 ymm10, [rip + flick_x0f]
        vpxor   xmm5, xmm5, xmm5
        vmovd   xmm11, ecx
        vpbroadcastb ymm11, xmm11
        xor     eax, eax
        sub     rsi, 32
flick_as_avx2_loop:
        vmovdqu ymm0, [rdi + rax]
        vpshufb ymm1, ymm8, ymm0
        vpsrlw  ymm2, ymm0, 4
        vpand   ymm2, ymm2, ymm10
        vpshufb ymm2, ymm9, ymm2
        vpand   ymm1, ymm1, ymm2
        vpcmpeqb ymm0, ymm0, ymm11
        vpmovmskb ecx, ymm0
        test    ecx, ecx
        jnz     flick_as_avx2_hit
        vpor    ymm5, ymm5, ymm1
        add     rax, 32
        cmp     rax, rsi
        jbe     flick_as_avx2_loop
        jmp     flick_as_avx2_done
flick_as_avx2_hit:
        bsf     ecx, ecx
        add     rax, rcx
        lea     rdx, [rip + flick_below + 32]
        sub     rdx, rcx
        vpand   ymm1, ymm1, [rdx]           /* only the bytes before the quote */
        vpor    ymm5, ymm5, ymm1
flick_as_avx2_done:
        vextracti128 xmm1, ymm5, 1
        vpor    xmm5, xmm5, xmm1
        vpshufd xmm1, xmm5, 0x4e
        vpor    xmm5, xmm5, xmm1
        vpshufd xmm1, xmm5, 0xb1
        vpor    xmm5, xmm5, xmm1
        vmovd   ecx, xmm5
        mov     edx, ecx
        shr     edx, 16
        or      ecx, edx
        mov     edx, ecx
        shr     edx, 8
        or      ecx, edx
        movzx   ecx, cl
        mov     [r8], ecx
        vzeroupper
        ret

        .att_syntax prefix
#endif

#if defined(__ELF__)
        .section .note.GNU-stack,"",@progbits
#endif
