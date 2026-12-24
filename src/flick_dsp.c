/* C reference kernels, CPU detection and the run-time choice. See flick_dsp.h. */
#include "flick_dsp.h"

#include <string.h>

#define HIDDEN __attribute__((visibility("hidden")))

static int
is_ws(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

size_t
flick_text_span_c(const uint8_t *p, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        uint8_t c = p[i];

        if (c > '<') continue;
        if (c == '<') break;
        if (c == ' ') {
            if (i + 1 == n || is_ws(p[i + 1]) || p[i + 1] == '<') break;
        } else if (is_ws(c)) {
            break;
        }
    }
    return i;
}

size_t
flick_find_set_c(const uint8_t *p, size_t n, const flick_set *set)
{
    size_t i;

    for (i = 0; i < n && !set->lut[p[i]]; i++) { }
    return i;
}

size_t
flick_ws_span_c(const uint8_t *p, size_t n)
{
    size_t i;

    for (i = 0; i < n && is_ws(p[i]); i++) { }
    return i;
}

unsigned
flick_class_or_c(const uint8_t *p, size_t n, const flick_set *set)
{
    unsigned r = 0;
    size_t   i;

    for (i = 0; i < n; i++) r |= set->lut[p[i]];
    return r;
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
 * The assembler routines work on whole blocks only. The searching ones return
 * the index of the first hit, or the number of bytes they looked at; the C
 * reference then finishes from there, which also makes the result exact by
 * construction. A routine that stops with a whole block still ahead has found
 * its hit, so the tail call is skipped.
 */
#define SEARCH1(name, isa, blk)                                            \
    static size_t name##_##isa(const uint8_t *p, size_t n)                 \
    {                                                                      \
        size_t r = flick_##name##_##isa(p, n);                               \
        if (n - r >= (blk)) return r;                                      \
        return r + flick_##name##_c(p + r, n - r);                           \
    }

#define CLASS_OR(isa, blk)                                                 \
    static unsigned class_or_##isa(const uint8_t *p, size_t n,             \
                                   const flick_set *set)                     \
    {                                                                      \
        if (n >= (blk)) return flick_class_or_##isa(p, n, set->nib);         \
        return flick_class_or_c(p, n, set);                                  \
    }

#ifdef FLICK_ARCH_AARCH64

HIDDEN size_t flick_text_span_neon(const uint8_t *p, size_t n);
HIDDEN size_t flick_ws_span_neon(const uint8_t *p, size_t n);
HIDDEN size_t flick_find_set_neon(const uint8_t *p, size_t n, const uint8_t *nib);
HIDDEN unsigned flick_class_or_neon(const uint8_t *p, size_t n, const uint8_t *nib);

SEARCH1(text_span, neon, 17)
SEARCH1(ws_span, neon, 16)
CLASS_OR(neon, 16)

static size_t
find_set_neon(const uint8_t *p, size_t n, const flick_set *set)
{
    size_t r = flick_find_set_neon(p, n, set->nib);

    if (n - r >= 16) return r;
    return r + flick_find_set_c(p + r, n - r, set);
}

#endif

#ifdef FLICK_ARCH_X86_64

HIDDEN size_t flick_text_span_sse2(const uint8_t *p, size_t n);
HIDDEN size_t flick_text_span_avx2(const uint8_t *p, size_t n);
HIDDEN size_t flick_ws_span_sse2(const uint8_t *p, size_t n);
HIDDEN size_t flick_ws_span_avx2(const uint8_t *p, size_t n);
HIDDEN size_t flick_find_set_ssse3(const uint8_t *p, size_t n, const uint8_t *nib);
HIDDEN size_t flick_find_set_avx2(const uint8_t *p, size_t n, const uint8_t *nib);
HIDDEN unsigned flick_class_or_ssse3(const uint8_t *p, size_t n, const uint8_t *nib);
HIDDEN unsigned flick_class_or_avx2(const uint8_t *p, size_t n, const uint8_t *nib);

SEARCH1(text_span, sse2, 17)
SEARCH1(ws_span, sse2, 16)
CLASS_OR(ssse3, 16)

/* the wide versions leave less than two blocks to the narrow ones */
static size_t
text_span_avx2(const uint8_t *p, size_t n)
{
    size_t r = flick_text_span_avx2(p, n);

    if (n - r >= 33) return r;
    return r + text_span_sse2(p + r, n - r);
}

static size_t
ws_span_avx2(const uint8_t *p, size_t n)
{
    size_t r = flick_ws_span_avx2(p, n);

    if (n - r >= 32) return r;
    return r + ws_span_sse2(p + r, n - r);
}

static size_t
find_set_ssse3(const uint8_t *p, size_t n, const flick_set *set)
{
    size_t r = flick_find_set_ssse3(p, n, set->nib);

    if (n - r >= 16) return r;
    return r + flick_find_set_c(p + r, n - r, set);
}

static size_t
find_set_avx2(const uint8_t *p, size_t n, const flick_set *set)
{
    size_t r = flick_find_set_avx2(p, n, set->nib);

    if (n - r >= 32) return r;
    return r + find_set_ssse3(p + r, n - r, set);
}

static unsigned
class_or_avx2(const uint8_t *p, size_t n, const flick_set *set)
{
    if (n >= 32) return flick_class_or_avx2(p, n, set->nib);
    return class_or_ssse3(p, n, set);
}

#endif

unsigned
flick_cpu_detect(void)
{
#if defined(FLICK_ARCH_AARCH64)
    return FLICK_CPU_NEON; /* part of the base architecture */
#elif defined(FLICK_ARCH_X86_64)
    unsigned f = FLICK_CPU_SSE2; /* part of the base architecture */

    __builtin_cpu_init();
    if (__builtin_cpu_supports("ssse3")) f |= FLICK_CPU_SSSE3;
    if (__builtin_cpu_supports("avx2")) f |= FLICK_CPU_AVX2; /* includes the OS check */
    return f;
#else
    return 0;
#endif
}

flick_dsp_t flick_dsp = { flick_text_span_c, flick_find_set_c, flick_ws_span_c, flick_class_or_c };

void
flick_dsp_init(unsigned cpu_flags)
{
    flick_dsp.text_span = flick_text_span_c;
    flick_dsp.find_set = flick_find_set_c;
    flick_dsp.ws_span = flick_ws_span_c;
    flick_dsp.class_or = flick_class_or_c;
    cpu_flags &= flick_cpu_detect();

#ifdef FLICK_ARCH_AARCH64
    if (cpu_flags & FLICK_CPU_NEON) {
        flick_dsp.text_span = text_span_neon;
        flick_dsp.find_set = find_set_neon;
        flick_dsp.ws_span = ws_span_neon;
        flick_dsp.class_or = class_or_neon;
    }
#endif
#ifdef FLICK_ARCH_X86_64
    if (cpu_flags & FLICK_CPU_SSE2) {
        flick_dsp.text_span = text_span_sse2;
        flick_dsp.ws_span = ws_span_sse2;
    }
    if (cpu_flags & FLICK_CPU_SSSE3) {
        flick_dsp.find_set = find_set_ssse3;
        flick_dsp.class_or = class_or_ssse3;
    }
    if (cpu_flags & FLICK_CPU_AVX2) {
        flick_dsp.text_span = text_span_avx2;
        flick_dsp.ws_span = ws_span_avx2;
        flick_dsp.find_set = find_set_avx2;
        flick_dsp.class_or = class_or_avx2;
    }
#endif
}
