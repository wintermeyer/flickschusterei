/*
 * Kernels: the few inner loops worth hand-written assembler.
 *
 * Every kernel has a C reference in flick_dsp.c. An assembler version replaces
 * it at run time when the CPU supports it, and must return exactly what the
 * reference returns (tools/checkasm.c compares them). Building with
 * -DFLICK_NO_ASM, or on any other architecture, leaves the C versions in place.
 */
#ifndef FLICK_DSP_H
#define FLICK_DSP_H

#include <stddef.h>
#include <stdint.h>

#define FLICK_CPU_SSE2  0x1u
#define FLICK_CPU_SSSE3 0x2u
#define FLICK_CPU_AVX2  0x4u
#define FLICK_CPU_NEON  0x8u

/* a set of ASCII bytes, in the two forms the kernels want */
typedef struct {
    uint8_t nib[32];  /* member iff nib[c & 15] & nib[16 + (c >> 4)] */
    uint8_t lut[256]; /* member iff lut[c] */
} flick_set;

typedef struct {
    /*
     * Length of the longest prefix of p[0..n) that passes through whitespace
     * collapsing unchanged: it has no '<', no whitespace other than ' ', and
     * every ' ' is followed by a byte that is neither whitespace nor '<'.
     */
    size_t (*text_span)(const uint8_t *p, size_t n);

    /* index of the first byte of p[0..n) that is in the set, or n */
    size_t (*find_set)(const uint8_t *p, size_t n, const flick_set *set);

    /* number of leading HTML whitespace bytes (space \t \n \f \r) in p[0..n) */
    size_t (*ws_span)(const uint8_t *p, size_t n);

    /* the class bits (see flick_classes_init) of all bytes of p[0..n), or-ed */
    unsigned (*class_or)(const uint8_t *p, size_t n, const flick_set *set);
} flick_dsp_t;

extern flick_dsp_t flick_dsp;

void     flick_set_init(flick_set *set, const char *members);
/*
 * A set whose members carry class bits: members[i] gets bits[i]. All members
 * sharing a bit must share their high nibble. Returns 0 if the two tables
 * cannot express the classes exactly.
 */
int      flick_classes_init(flick_set *set, const char *members, const uint8_t *bits);
unsigned flick_cpu_detect(void);
void     flick_dsp_init(unsigned cpu_flags); /* picks the best version per kernel */

size_t flick_text_span_c(const uint8_t *p, size_t n);
size_t flick_find_set_c(const uint8_t *p, size_t n, const flick_set *set);
size_t flick_ws_span_c(const uint8_t *p, size_t n);
unsigned flick_class_or_c(const uint8_t *p, size_t n, const flick_set *set);

#endif
