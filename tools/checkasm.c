/*
 * checkasm: every assembler kernel against its C reference.
 *
 *   checkasm          compare results on random and adversarial inputs
 *   checkasm --bench  also time each version
 *
 * Every input ends right before an unreadable page and is tried at every
 * length, so a kernel that reads one byte too far crashes.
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
    { "sse2", FLICK_CPU_SSE2 },
    { "ssse3", FLICK_CPU_SSE2 | FLICK_CPU_SSSE3 },
    { "avx2", FLICK_CPU_SSE2 | FLICK_CPU_SSSE3 | FLICK_CPU_AVX2 },
    { "neon", FLICK_CPU_NEON },
};
#define NCPUS (sizeof(CPUS) / sizeof(CPUS[0]))

static const char *const SETS[] = {
    " \t\n\r\f\"'=<>`", " \t\n\r\f/>=", "<", "&\"'", "\x01\x7f", "azAZ09_-",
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

static uint8_t *guard; /* first byte of the unreadable page */

static int
check(unsigned flags, const char *name)
{
    flick_dsp_t ref, asm_;
    flick_set   sets[NSETS], cls;
    static const uint8_t bits[] = { 1, 2, 4, 8, 0x10, 0x10, 0x10, 0x10, 0x20, 0x20, 0x20, 0x40 };
    size_t    len, k;
    int       kind, rep, used = 0;

    flick_set_cpu(0);
    ref = flick_dsp;
    flick_set_cpu(flags);
    asm_ = flick_dsp;
    for (k = 0; k < NSETS; k++) flick_set_init(&sets[k], SETS[k]);
    if (!guard) {
        size_t   pg = (size_t) sysconf(_SC_PAGESIZE);
        uint8_t *m = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);

        if (m == MAP_FAILED || mprotect(m + pg, pg, PROT_NONE)) {
            perror("checkasm: guard page");
            return -1;
        }
        guard = m + pg;
    }
    if (!flick_classes_init(&cls, "&\"' \t\n\f\r<=>`", bits)) {
        fprintf(stderr, "FAIL class tables are not exact\n");
        return -1;
    }

    for (len = 1; len <= 300; len++) {
        for (kind = 0; kind < 5; kind++) {
            for (rep = 0; rep < 60; rep++) {
                /* the data ends where the allocation ends */
                size_t   n = len, a, b;
                uint8_t *p = guard - n;

                fill(p, n, kind);

                a = ref.text_span(p, n);
                b = asm_.text_span(p, n);
                if (a != b) {
                    fprintf(stderr, "FAIL text_span [%s] len %zu: C %zu, asm %zu\n", name, n, a, b);
                    return -1;
                }
                a = ref.ws_span(p, n);
                b = asm_.ws_span(p, n);
                if (a != b) {
                    fprintf(stderr, "FAIL ws_span [%s] len %zu: C %zu, asm %zu\n", name, n, a, b);
                    return -1;
                }
                a = ref.class_or(p, n, &cls);
                b = asm_.class_or(p, n, &cls);
                if (a != b) {
                    fprintf(stderr, "FAIL class_or [%s] len %zu: C %zx, asm %zx\n", name, n, a, b);
                    return -1;
                }
                for (k = 0; k < NSETS; k++) {
                    a = ref.find_set(p, n, &sets[k]);
                    b = asm_.find_set(p, n, &sets[k]);
                    if (a != b) {
                        fprintf(stderr, "FAIL find_set [%s] set %zu len %zu: C %zu, asm %zu\n",
                                name, k, n, a, b);
                        return -1;
                    }
                }
            }
        }
    }
    used += asm_.text_span != ref.text_span;
    used += asm_.find_set != ref.find_set;
    used += asm_.ws_span != ref.ws_span;
    used += asm_.class_or != ref.class_or;
    return used;
}

static double
now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/* nanoseconds per call for inputs of one length; the stop is at the very end */
static void
bench_one(size_t len)
{
    enum { N = 64, K = 4 };
    static const char *const kname[K] = { "text_span", "ws_span", "find_set", "class_or" };
    static uint8_t  text[N][4096 + 64], ws[N][4096 + 64], word[N][4096 + 64];
    static const uint8_t bits[] = { 1, 2, 4, 8, 0x10, 0x10, 0x10, 0x10, 0x20, 0x20, 0x20, 0x40 };
    flick_set         set, cls;
    size_t          i, j, c, nv = 0;
    volatile size_t sink = 0;
    double          t[K][NCPUS + 1];
    const char     *names[NCPUS + 1];

    flick_set_init(&set, SETS[0]);
    flick_classes_init(&cls, "&\"' \t\n\f\r<=>`", bits);
    for (i = 0; i < N; i++) {
        for (j = 0; j < len; j++) {
            word[i][j] = (uint8_t) ('a' + rnd() % 26);
            text[i][j] = (j % 7 == 6) ? ' ' : word[i][j];
            ws[i][j] = ' ';
        }
        text[i][len - 1] = 'z';
        text[i][len] = '<';
        word[i][len] = '"';
        ws[i][len] = 'x';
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
                case 0: sink += flick_dsp.text_span(text[r % N], len + 1); break;
                case 1: sink += flick_dsp.ws_span(ws[r % N], len + 1); break;
                case 2: sink += flick_dsp.find_set(word[r % N], len + 1, &set); break;
                default: sink += flick_dsp.class_or(word[r % N], len, &cls);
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
