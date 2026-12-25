/*
 * checkasm: every assembler kernel against its C reference.
 *
 *   checkasm          compare results on random and adversarial inputs
 *   checkasm --bench  also time each version
 *
 * Every input and every output buffer ends right before an unreadable page and
 * is tried at every length, so a kernel that reads or writes one byte too far
 * crashes.
 */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include "../src/flick.h"
#include "../src/flick_dsp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static uint64_t rs = 0x9e3779b97f4a7c15ull;

static uint32_t
rnd(void)
{
    rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
    return (uint32_t) (rs >> 16);
}

static const struct { const char *name; unsigned flags; } CPUS[] = {
    { "ssse3", FLICK_CPU_SSSE3 },
    { "avx2", FLICK_CPU_SSSE3 | FLICK_CPU_AVX2 },
    { "neon", FLICK_CPU_NEON },
};
#define NCPUS (sizeof(CPUS) / sizeof(CPUS[0]))

static const char *const SETS[] = {
    " \t\n\r\f\"'=<>`", " \t\n\r\f/>=", "<", "&\"'", "\x01\x7f", "azAZ09_-",
    "\"\\\n\r", " \t\n\r\f/;\"'\\(",
};
#define NSETS (sizeof(SETS) / sizeof(SETS[0]))

/* bytes that matter to the kernels, so that hits are frequent */
static const char HOT[] = " \t\n\r\f\v<>=\"'`/&;az\x1f\x21\x3b\x3d\x80\xbc\xff";

static void
fill(uint8_t *p, size_t n, int kind)
{
    size_t i;

    for (i = 0; i < n; i++) {
        switch (kind) {
        case 0: p[i] = (uint8_t) rnd(); break;
        case 1: p[i] = (uint8_t) HOT[rnd() % (sizeof(HOT) - 1)]; break;
        case 2: p[i] = (uint8_t) (rnd() % 12 ? 'a' + rnd() % 26 : ' '); break;
        case 4: p[i] = (uint8_t) " \t\n\f\r"[rnd() % 5]; break;
        default: p[i] = 'x';
        }
    }
    /* mostly clean input with a single stop somewhere */
    if (kind >= 3 && n && rnd() % 4) p[rnd() % n] = (uint8_t) HOT[rnd() % (sizeof(HOT) - 1)];
}

static uint8_t *src_end, *dst_end; /* first byte of an unreadable page each */

static uint8_t *
guarded(void)
{
    size_t   pg = (size_t) sysconf(_SC_PAGESIZE);
    uint8_t *m = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);

    if (m == MAP_FAILED || mprotect(m + pg, pg, PROT_NONE)) {
        perror("checkasm: guard page");
        exit(1);
    }
    return m + pg;
}

static int
fail(const char *kernel, const char *isa, size_t n, size_t a, size_t b, const char *what)
{
    fprintf(stderr, "FAIL %s [%s] len %zu: C %zu, asm %zu%s\n", kernel, isa, n, a, b, what);
    return -1;
}

static int
check(unsigned flags, const char *name)
{
    flick_dsp_t ref, asm_;
    flick_set   sets[NSETS], cls;
    static const uint8_t bits[] = { 1, 2, 4, 8, 0x10, 0x10, 0x10, 0x10, 0x20, 0x20, 0x20, 0x40 };
    static const uint8_t quotes[] = { '"', '\'', 'x', 0xff };
    uint8_t     orig[300];
    size_t      n, k;
    int         kind, rep, used = 0;

    flick_set_cpu(0);
    ref = flick_dsp;
    flick_set_cpu(flags);
    asm_ = flick_dsp;
    for (k = 0; k < NSETS; k++) flick_set_init(&sets[k], SETS[k]);
    if (!src_end) { src_end = guarded(); dst_end = guarded(); }
    if (!flick_classes_init(&cls, "&\"' \t\n\f\r<=>`", bits)) {
        fprintf(stderr, "FAIL class tables are not exact\n");
        return -1;
    }

    for (n = 0; n <= 300; n++) {
        for (kind = 0; kind < 5; kind++) {
            for (rep = 0; rep < 60; rep++) {
                uint8_t *p = src_end - n, *d = dst_end - n;
                uint8_t  scratch[300];
                size_t   a, b;

                fill(p, n, kind);
                memcpy(orig, p, n);

                /* k == NSETS is text_copy, the others are copy_until */
                for (k = 0; k <= NSETS; k++) {
                    const char *kn = k < NSETS ? "copy_until" : "text_copy";

                    memset(d, 0xee, n);
                    if (n) d[-1] = 0xee;
                    a = k < NSETS ? ref.copy_until(scratch, p, n, &sets[k])
                                  : ref.text_copy(scratch, p, n);
                    b = k < NSETS ? asm_.copy_until(d, p, n, &sets[k])
                                  : asm_.text_copy(d, p, n);
                    if (a != b) return fail(kn, name, n, a, b, "");
                    if (memcmp(d, p, b) || (n && d[-1] != 0xee))
                        return fail(kn, name, n, a, b, ", wrong copy");
                    b = k < NSETS ? asm_.copy_until(p, p, n, &sets[k])
                                  : asm_.text_copy(p, p, n);
                    if (a != b || memcmp(p, orig, n))
                        return fail(kn, name, n, a, b, ", in place");
                }
                for (k = 0; k < sizeof(quotes); k++) {
                    unsigned ca = 1234, cb = 5678;

                    a = ref.attr_span(p, n, &cls, quotes[k], &ca);
                    b = asm_.attr_span(p, n, &cls, quotes[k], &cb);
                    if (a != b) return fail("attr_span", name, n, a, b, "");
                    if (ca != cb) return fail("attr_span", name, n, ca, cb, " (classes)");
                }
            }
        }
    }
    used += asm_.text_copy != ref.text_copy;
    used += asm_.copy_until != ref.copy_until;
    used += asm_.attr_span != ref.attr_span;
    return used;
}

static double
now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/* nanoseconds per call for inputs of one length; as inside a page, more input follows the stop */
static void
bench_one(size_t len)
{
    enum { N = 64, K = 3 };
    static const char *const kname[K] = { "text_copy", "copy_until", "attr_span" };
    static uint8_t  text[N][4096 + 64], word[N][4096 + 64];
    static uint8_t  out[4096 + 64];
    static const uint8_t bits[] = { 1, 2, 4, 8, 0x10, 0x10, 0x10, 0x10, 0x20, 0x20, 0x20, 0x40 };
    flick_set         set, cls;
    size_t          i, j, c, nv = 0;
    volatile size_t sink = 0;
    unsigned        cl;
    double          t[K][NCPUS + 1];
    const char     *names[NCPUS + 1];

    flick_set_init(&set, SETS[0]);
    flick_classes_init(&cls, "&\"' \t\n\f\r<=>`", bits);
    for (i = 0; i < N; i++) {
        for (j = 0; j < len; j++) {
            word[i][j] = (uint8_t) ('a' + rnd() % 26);
            text[i][j] = (j % 7 == 6) ? ' ' : word[i][j];
        }
        text[i][len - 1] = 'z';
        text[i][len] = '<';
        word[i][len] = '"';
    }

    for (c = 0; c <= NCPUS; c++) {
        unsigned flags = c ? CPUS[c - 1].flags : 0;
        long     iters = (long) (40000000 / (len + 20)), r;
        int      k;

        if (c && flick_set_cpu(flags) != flags) continue;
        if (!c) flick_set_cpu(0);
        names[nv] = c ? CPUS[c - 1].name : "c";
        for (k = 0; k < K; k++) {
            double t0 = now();

            for (r = 0; r < iters; r++) {
                switch (k) {
                case 0: sink += flick_dsp.text_copy(out, text[r % N], len + 32); break;
                case 1: sink += flick_dsp.copy_until(out, word[r % N], len + 32, &set); break;
                default: sink += flick_dsp.attr_span(word[r % N], len + 32, &cls, '"', &cl);
                }
            }
            t[k][nv] = (now() - t0) / (double) iters * 1e9;
        }
        nv++;
    }

    for (i = 0; i < K; i++) {
        printf("%-10s %5zu bytes", kname[i], len);
        for (c = 0; c < nv; c++) {
            printf("  %s %6.1f ns", names[c], t[i][c]);
            if (c) printf(" (%.1fx)", t[i][0] / t[i][c]);
        }
        printf("\n");
    }
    (void) sink;
}

int
main(int argc, char **argv)
{
    size_t c;
    int    tested = 0;

    flick_global_init();
    for (c = 0; c < NCPUS; c++) {
        int used;

        if (flick_set_cpu(CPUS[c].flags) != CPUS[c].flags) continue;
        used = check(CPUS[c].flags, CPUS[c].name);
        if (used < 0) return 1;
        printf("%-6s ok (%d kernels in assembler)\n", CPUS[c].name, used);
        tested++;
    }
    if (!tested) printf("no assembler for this CPU; C only\n");

    if (argc > 1 && !strcmp(argv[1], "--bench")) {
        bench_one(8);
        bench_one(32);
        bench_one(128);
        bench_one(1024);
    }
    return 0;
}
