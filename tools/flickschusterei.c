/* flick command line tool: minify a file or stdin, mainly for tests and benchmarks. */
#define _POSIX_C_SOURCE 200809L
#include "../src/flick.h"
#include "../src/flick_dsp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
usage(void)
{
    fputs(
        "usage: flickschusterei [options] [file]\n"
        "  --whitespace off|collapse|aggressive\n"
        "  --comments keep|safe|all\n"
        "  --keep-comment PREFIX     always keep comments starting with PREFIX\n"
        "  --enable NAME / --disable NAME\n"
        "      attr-quotes attr-empty attr-bool attr-default attr-class attr-css\n"
        "      attr-js self-close end-tags start-tags css js json keep-newlines\n"
        "      keep-bang control sort-attrs sort-class lowercase attr-entities\n"
        "      entities lenient\n"
        "  --none                    start from everything disabled\n"
        "  --max-tag BYTES\n"
        "  --chunk BYTES             feed the input in pieces of this size\n"
        "  --bench N file...         time N rounds over the files, print the fastest pass of each\n"
        "  --cpu c|ssse3|avx2|neon|auto   kernels to use (default auto)\n"
        "  --cpus                    list what this CPU offers\n",
        stderr);
    exit(2);
}

static uint32_t
flag(const char *n)
{
    static const struct { const char *n; uint32_t f; } t[] = {
        { "attr-quotes", FLICK_F_ATTR_QUOTES }, { "attr-empty", FLICK_F_ATTR_EMPTY },
        { "attr-bool", FLICK_F_ATTR_BOOL }, { "attr-default", FLICK_F_ATTR_DEFAULT },
        { "attr-class", FLICK_F_ATTR_CLASS }, { "attr-css", FLICK_F_ATTR_CSS },
        { "attr-js", FLICK_F_ATTR_JS }, { "self-close", FLICK_F_SELF_CLOSE },
        { "end-tags", FLICK_F_END_TAGS }, { "start-tags", FLICK_F_START_TAGS },
        { "css", FLICK_F_CSS }, { "js", FLICK_F_JS }, { "json", FLICK_F_JSON },
        { "keep-newlines", FLICK_F_KEEP_NEWLINES }, { "keep-bang", FLICK_F_KEEP_BANG },
        { "control", FLICK_F_CONTROL }, { "sort-attrs", FLICK_F_SORT_ATTRS },
        { "sort-class", FLICK_F_SORT_CLASS }, { "lowercase", FLICK_F_LOWERCASE },
        { "attr-entities", FLICK_F_ATTR_ENTITIES },
        { "entities", FLICK_F_ENTITIES }, { "lenient", FLICK_F_LENIENT },
    };
    size_t i;

    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if (!strcmp(t[i].n, n)) return t[i].f;
    }
    fprintf(stderr, "flickschusterei: unknown feature %s\n", n);
    exit(2);
}

static uint8_t *
slurp(const char *file, size_t *plen)
{
    size_t   len = 0, cap = 1 << 16, n;
    uint8_t *in = malloc(cap);
    FILE    *f = (file && strcmp(file, "-")) ? fopen(file, "rb") : stdin;

    if (!f) { perror(file); exit(1); }
    while ((n = fread(in + len, 1, cap - len, f)) > 0) {
        len += n;
        if (len == cap) in = realloc(in, cap *= 2);
    }
    if (f != stdin) fclose(f);
    *plen = len;
    return in;
}

/* one document in exactly sized buffers, which lets ASan check flick_bound() */
static int
minify(const flick_cfg *cfg, const uint8_t *in, size_t len, size_t chunk)
{
    flick *s = flick_create(cfg);
    size_t off = 0;
    int    last = 0;

    while (!last) {
        size_t   m = len - off < chunk ? len - off : chunk, b, w;
        uint8_t *x;

        last = m == 0;
        b = flick_bound(s, m);
        x = malloc(b);
        w = last ? flick_finish(s, x) : flick_feed(s, in + off, m, x);
        if (w > b) { fprintf(stderr, "flickschusterei: bound violated\n"); return 3; }
        fwrite(x, 1, w, stdout);
        free(x);
        off += m;
    }
    flick_destroy(s);
    return 0;
}

static double
now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/*
 * The files take turns. Running one page many times in a row would let the
 * branch predictor learn it by heart, which no server gets to do.
 */
static int
bench(const flick_cfg *cfg, char **files, int nfiles, size_t chunk, int rounds)
{
    typedef struct { uint8_t *in; size_t len, out; double best; } doc;
    doc     *d = calloc((size_t) nfiles, sizeof(*d));
    uint8_t *out;
    size_t   max = 0;
    int      i, r;

    for (i = 0; i < nfiles; i++) {
        d[i].in = slurp(files[i], &d[i].len);
        if (d[i].len > max) max = d[i].len;
    }
    out = malloc(max + cfg->max_tag + 4096);
    for (r = 0; r < rounds; r++) {
        for (i = 0; i < nfiles; i++) {
            double t = now();
            flick *s = flick_create(cfg);
            size_t off, o = 0, step = chunk ? chunk : d[i].len;

            for (off = 0; off < d[i].len; off += step)
                o += flick_feed(s, d[i].in + off, d[i].len - off < step ? d[i].len - off : step, out + o);
            o += flick_finish(s, out + o);
            flick_destroy(s);
            t = now() - t;
            if (!r || t < d[i].best) d[i].best = t;
            d[i].out = o;
        }
    }
    for (i = 0; i < nfiles; i++)
        printf("%s: %zu -> %zu bytes, %.2f us\n", files[i], d[i].len, d[i].out, d[i].best * 1e6);
    return 0;
}

int
main(int argc, char **argv)
{
    flick_cfg     cfg;
    char      **files;
    size_t      chunk = 0, len;
    int         rounds = 0, nfiles = 0, i;
    uint8_t    *in;

    files = calloc((size_t) argc, sizeof(*files));
    flick_cfg_default(&cfg);
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;

        if (!strcmp(a, "--none")) {
            cfg.flags = 0; cfg.whitespace = FLICK_WS_OFF; cfg.comments = FLICK_COMMENTS_KEEP;
        } else if (!strcmp(a, "--whitespace") && v) {
            cfg.whitespace = !strcmp(v, "off") ? FLICK_WS_OFF
                             : !strcmp(v, "collapse") ? FLICK_WS_COLLAPSE : FLICK_WS_AGGRESSIVE;
            i++;
        } else if (!strcmp(a, "--comments") && v) {
            cfg.comments = !strcmp(v, "keep") ? FLICK_COMMENTS_KEEP
                           : !strcmp(v, "all") ? FLICK_COMMENTS_ALL : FLICK_COMMENTS_SAFE;
            i++;
        } else if (!strcmp(a, "--keep-comment") && v && cfg.nkeep < FLICK_MAX_KEEP) {
            cfg.keep[cfg.nkeep] = v;
            cfg.keep_len[cfg.nkeep++] = (uint8_t) strlen(v);
            i++;
        } else if (!strcmp(a, "--enable") && v) { cfg.flags |= flag(v); i++; }
        else if (!strcmp(a, "--disable") && v) { cfg.flags &= ~flag(v); i++; }
        else if (!strcmp(a, "--max-tag") && v) { cfg.max_tag = (uint32_t) atol(v); i++; }
        else if (!strcmp(a, "--chunk") && v) { chunk = (size_t) atol(v); i++; }
        else if (!strcmp(a, "--bench") && v) { rounds = atoi(v); i++; }
        else if (!strcmp(a, "--cpu") && v) {
            unsigned want = !strcmp(v, "c") ? 0
                            : !strcmp(v, "ssse3") ? FLICK_CPU_SSSE3
                            : !strcmp(v, "avx2") ? (FLICK_CPU_SSSE3 | FLICK_CPU_AVX2)
                            : !strcmp(v, "neon") ? FLICK_CPU_NEON : ~0u;

            if (strcmp(v, "auto") && flick_set_cpu(want) != want) {
                fprintf(stderr, "flickschusterei: --cpu %s is not available here\n", v);
                return 4;
            }
            i++;
        }
        else if (!strcmp(a, "--cpus")) {
            unsigned c = flick_cpu();

            printf("c%s%s%s\n", c & FLICK_CPU_SSSE3 ? " ssse3" : "", c & FLICK_CPU_AVX2 ? " avx2" : "", c & FLICK_CPU_NEON ? " neon" : "");
            return 0;
        }
        else if (a[0] == '-' && a[1]) usage();
        else files[nfiles++] = argv[i];
    }

    if (rounds > 0 && nfiles) return bench(&cfg, files, nfiles, chunk, rounds);
    if (rounds > 0 || nfiles > 1) usage();
    in = slurp(files[0], &len);
    return minify(&cfg, in, len, chunk ? chunk : len + 1);
}
