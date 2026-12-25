/* C reference kernels, CPU detection and the run-time choice. See flick_dsp.h. */
#include "flick_dsp.h"

#include <string.h>

#define HIDDEN __attribute__((visibility("hidden")))

static int
is_ws(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

static int
is_stop(uint8_t c)
{
    return is_ws(c) || c == '<' || c == '&';
}

size_t
flick_text_copy_c(uint8_t *dst, const uint8_t *src, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        uint8_t c = src[i];

        if (c <= '<' && is_stop(c)
            && (c != ' ' || i + 1 == n || is_stop(src[i + 1])))
            break;
        dst[i] = c;
    }
    return i;
}

size_t
flick_copy_until_c(uint8_t *dst, const uint8_t *src, size_t n, const flick_set *set)
{
    size_t i;

    for (i = 0; i < n && !set->lut[src[i]]; i++) dst[i] = src[i];
    return i;
}

size_t
flick_attr_span_c(const uint8_t *p, size_t n, const flick_set *set,
                  uint8_t quote, unsigned *cls)
{
    unsigned r = 0;
    size_t   i;

    for (i = 0; i < n && p[i] != quote; i++) r |= set->lut[p[i]];
    *cls = r;
    return i;
}

int
flick_classes_init(flick_set *set, const char *members, const uint8_t *bits)
{
    size_t i;
    int    c;

    memset(set, 0, sizeof(*set));
    for (i = 0; members[i]; i++) {
        uint8_t m = (uint8_t) members[i];

        set->nib[m & 15] |= bits[i];
        set->nib[16 + (m >> 4)] |= bits[i];
        set->lut[m] = bits[i];
    }
    for (c = 0; c < 256; c++) {
        if ((set->nib[c & 15] & set->nib[16 + (c >> 4)]) != set->lut[c]) return 0;
    }
    return 1;
}

/*
 * Each distinct high nibble among the members gets one bit; a low nibble
 * carries the bits of the rows it occurs in. Exact for up to eight rows.
 */
void
flick_set_init(flick_set *set, const char *members)
{
    const uint8_t *m;
    unsigned       nbits = 0;

    memset(set, 0, sizeof(*set));
    for (m = (const uint8_t *) members; *m; m++) {
        uint8_t *hi = &set->nib[16 + (*m >> 4)];

        if (!*hi && nbits < 8) *hi = (uint8_t) (1u << nbits++);
        set->nib[*m & 15] |= *hi;
        set->lut[*m] = 1;
    }
}

#if !defined(FLICK_NO_ASM) && defined(__aarch64__)
#define FLICK_ARCH_AARCH64 1
#elif !defined(FLICK_NO_ASM) && defined(__x86_64__) && !defined(_WIN32)
#define FLICK_ARCH_X86_64 1
#endif

/*
 * The assembler routines work on whole blocks only and return the index of
 * the first hit, or the number of bytes they looked at. The C reference then
 * finishes from there, which also makes the result exact by construction. A
 * routine that stops with a whole block still ahead has found its hit, so the
 * tail call is skipped.
 *
 * text_copy looks at each byte together with the one before it, so where it
 * stops the space in front may turn out not to belong to the span: one step
 * back, for a hit as well as at the end of the last block.
 */
#define KERNELS(isa, blk, text_tail, until_tail, attr_tail)                \
    HIDDEN size_t flick_text_copy_##isa(uint8_t *dst, const uint8_t *src,  \
                                        size_t n);                         \
    HIDDEN size_t flick_copy_until_##isa(uint8_t *dst, const uint8_t *src, \
                                         size_t n, const uint8_t *nib);    \
    HIDDEN size_t flick_attr_span_##isa(const uint8_t *p, size_t n,        \
                                        const uint8_t *nib, unsigned quote, \
                                        unsigned *cls);                    \
                                                                           \
    static size_t                                                          \
    text_copy_##isa(uint8_t *dst, const uint8_t *src, size_t n)            \
    {                                                                      \
        size_t r = 0;                                                      \
                                                                           \
        if (n >= (blk)) {                                                  \
            r = flick_text_copy_##isa(dst, src, n);                        \
            if (r && src[r - 1] == ' ') r--;                               \
            if (n - r > (blk)) return r;                                   \
        }                                                                  \
        return r + text_tail(dst + r, src + r, n - r);                     \
    }                                                                      \
                                                                           \
    static size_t                                                          \
    copy_until_##isa(uint8_t *dst, const uint8_t *src, size_t n,           \
                     const flick_set *set)                                 \
    {                                                                      \
        size_t r = 0;                                                      \
                                                                           \
        if (n >= (blk)) {                                                  \
            r = flick_copy_until_##isa(dst, src, n, set->nib);             \
            if (n - r >= (blk)) return r;                                  \
        }                                                                  \
        return r + until_tail(dst + r, src + r, n - r, set);               \
    }                                                                      \
                                                                           \
    static size_t                                                          \
    attr_span_##isa(const uint8_t *p, size_t n, const flick_set *set,      \
                    uint8_t quote, unsigned *cls)                          \
    {                                                                      \
        size_t   r = 0;                                                    \
        unsigned c = 0;                                                    \
                                                                           \
        if (n >= (blk)) {                                                  \
            r = flick_attr_span_##isa(p, n, set->nib, quote, cls);         \
            if (n - r >= (blk)) return r;                                  \
            c = *cls;                                                      \
        }                                                                  \
        r += attr_tail(p + r, n - r, set, quote, cls);                     \
        *cls |= c;                                                         \
        return r;                                                          \
    }

#define USE(isa)                                                           \
    do {                                                                   \
        flick_dsp.text_copy = text_copy_##isa;                             \
        flick_dsp.copy_until = copy_until_##isa;                           \
        flick_dsp.attr_span = attr_span_##isa;                             \
    } while (0)

#ifdef FLICK_ARCH_AARCH64
KERNELS(neon, 16, flick_text_copy_c, flick_copy_until_c, flick_attr_span_c)
#endif

#ifdef FLICK_ARCH_X86_64
KERNELS(ssse3, 16, flick_text_copy_c, flick_copy_until_c, flick_attr_span_c)
/* less than two blocks are left to the narrow version */
KERNELS(avx2, 32, text_copy_ssse3, copy_until_ssse3, attr_span_ssse3)
#endif

unsigned
flick_cpu_detect(void)
{
#if defined(FLICK_ARCH_AARCH64)
    return FLICK_CPU_NEON; /* part of the base architecture */
#elif defined(FLICK_ARCH_X86_64)
    unsigned f = 0;

    __builtin_cpu_init();
    if (__builtin_cpu_supports("ssse3")) f |= FLICK_CPU_SSSE3;
    if (__builtin_cpu_supports("avx2")) f |= FLICK_CPU_AVX2; /* includes the OS check */
    return f;
#else
    return 0;
#endif
}

flick_dsp_t flick_dsp = {
    flick_text_copy_c, flick_copy_until_c, flick_attr_span_c
};

void
flick_dsp_init(unsigned cpu_flags)
{
    flick_dsp.text_copy = flick_text_copy_c;
    flick_dsp.copy_until = flick_copy_until_c;
    flick_dsp.attr_span = flick_attr_span_c;
    cpu_flags &= flick_cpu_detect();
    (void) cpu_flags;

#ifdef FLICK_ARCH_AARCH64
    if (cpu_flags & FLICK_CPU_NEON) USE(neon);
#endif
#ifdef FLICK_ARCH_X86_64
    if (cpu_flags & FLICK_CPU_SSSE3) USE(ssse3);
    if (cpu_flags & FLICK_CPU_AVX2) USE(avx2);
#endif
}
