/*
 * Kernels: the few inner loops worth hand-written assembler.
 *
 * Every kernel has a C reference in flick_dsp.c. An assembler version replaces
 * it at run time when the CPU supports it, and must return exactly what the
 * reference returns (tools/checkasm.c compares them). Building with
 * -DFLICK_NO_ASM, or on any other architecture, leaves the C versions in place.
 *
 * The copying kernels store each block before they know where the span ends, so
 * dst[0..n) may be overwritten past the returned length. dst must either equal
 * src or not come close behind it: see span_copy() in flick.c.
 */
#ifndef FLICK_DSP_H
#define FLICK_DSP_H

#include <stddef.h>
#include <stdint.h>

#define FLICK_CPU_SSSE3 0x1u
#define FLICK_CPU_AVX2  0x2u
#define FLICK_CPU_NEON  0x4u

/* a set of ASCII bytes, in the two forms the kernels want */
typedef struct {
    uint8_t nib[32];  /* member iff nib[c & 15] & nib[16 + (c >> 4)] */
    uint8_t lut[256]; /* member iff lut[c] */
} flick_set;

typedef struct {
    /*
     * Copies the longest prefix of src[0..n) that passes through whitespace
     * collapsing unchanged, and returns its length. The prefix has no '<', no
     * '&', no whitespace other than ' ', and every ' ' in it is followed by a
     * byte that is neither whitespace nor '<' nor '&'.
     */
    size_t (*text_copy)(uint8_t *dst, const uint8_t *src, size_t n);

    /* copies up to the first byte of src[0..n) that is in the set; its index, or n */
    size_t (*copy_until)(uint8_t *dst, const uint8_t *src, size_t n, const flick_set *set);

    /*
     * Index of the first `quote` in p[0..n), or n. *cls gets the class bits
     * (see flick_classes_init) of all bytes before it, or-ed.
     */
    size_t (*attr_span)(const uint8_t *p, size_t n, const flick_set *set,
                        uint8_t quote, unsigned *cls);
} flick_dsp_t;

extern flick_dsp_t flick_dsp;

void     flick_set_init(flick_set *set, const char *members);
/*
 * A set whose members carry class bits: members[i] gets bits[i]. All members
 * sharing a bit must share their high nibble. Returns 0 if the two tables
 * cannot express the classes exactly.
 */
int      flick_classes_init(flick_set *set, const char *members, const uint8_t *bits);
/* the classes of the bytes of an attribute value, as flick.c tells them apart */
int      flick_attr_classes(flick_set *set);
unsigned flick_cpu_detect(void);
void     flick_dsp_init(unsigned cpu_flags); /* picks the best version per kernel */

size_t flick_text_copy_c(uint8_t *dst, const uint8_t *src, size_t n);
size_t flick_copy_until_c(uint8_t *dst, const uint8_t *src, size_t n, const flick_set *set);
size_t flick_attr_span_c(const uint8_t *p, size_t n, const flick_set *set,
                         uint8_t quote, unsigned *cls);

#endif
