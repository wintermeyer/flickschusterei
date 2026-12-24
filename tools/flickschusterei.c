/* flick command line tool: minify a file or stdin, mainly for tests and benchmarks. */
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
        "usage: flick [options] [file]\n"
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
        "  --bench N                 run N times, print MB/s to stderr\n"
        "  --cpu c|sse2|ssse3|avx2|neon|auto   kernels to use (default auto)\n"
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

int
main(int argc, char **argv)
{
    flick_cfg     cfg;
    const char *file = NULL;
    size_t      chunk = 0, len = 0, cap = 1 << 16, outlen = 0, n;
    int         bench = 0, i, r;
    uint8_t    *in, *out;
    FILE       *f;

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
        else if (!strcmp(a, "--bench") && v) { bench = atoi(v); i++; }
        else if (!strcmp(a, "--cpu") && v) {
            unsigned want = !strcmp(v, "c") ? 0
                            : !strcmp(v, "sse2") ? FLICK_CPU_SSE2
                            : !strcmp(v, "ssse3") ? (FLICK_CPU_SSE2 | FLICK_CPU_SSSE3)
                            : !strcmp(v, "avx2") ? (FLICK_CPU_SSE2 | FLICK_CPU_SSSE3 | FLICK_CPU_AVX2)
                            : !strcmp(v, "neon") ? FLICK_CPU_NEON : ~0u;

            if (strcmp(v, "auto") && flick_set_cpu(want) != want) {
                fprintf(stderr, "flickschusterei: --cpu %s is not available here\n", v);
                return 4;
            }
            i++;
        }
        else if (!strcmp(a, "--cpus")) {
            unsigned c = flick_cpu();

            printf("c%s%s%s%s\n", c & FLICK_CPU_SSE2 ? " sse2" : "", c & FLICK_CPU_SSSE3 ? " ssse3" : "",
                   c & FLICK_CPU_AVX2 ? " avx2" : "", c & FLICK_CPU_NEON ? " neon" : "");
            return 0;
        }
        else if (a[0] == '-' && a[1]) usage();
        else file = a;
    }

    f = (file && strcmp(file, "-")) ? fopen(file, "rb") : stdin;
    if (!f) { perror(file); return 1; }
    in = malloc(cap);
    while ((n = fread(in + len, 1, cap - len, f)) > 0) {
        len += n;
        if (len == cap) in = realloc(in, cap *= 2);
    }
    if (!chunk) chunk = len ? len : 1;
    out = malloc(len + 4096);

    for (r = 0; r < (bench ? bench : 1); r++) {
        flick     *s = flick_create(&cfg);
        size_t   off, o = 0;
        uint8_t *tmp = bench ? NULL : malloc(chunk + cfg.max_tag + 4096);

        for (off = 0; off < len; off += chunk) {
            size_t m = len - off < chunk ? len - off : chunk;

            if (bench) {
                o += flick_feed(s, in + off, m, out + o);
            } else {
                /* a separate, exactly sized buffer lets ASan check flick_bound() */
                size_t   b = flick_bound(s, m);
                uint8_t *x = malloc(b ? b : 1);
                size_t   w = flick_feed(s, in + off, m, x);

                if (w > b) { fprintf(stderr, "flickschusterei: bound violated\n"); return 3; }
                memcpy(out + o, x, w);
                o += w;
                free(x);
            }
        }
        {
            size_t   b = flick_bound(s, 0);
            uint8_t *x = malloc(b);
            size_t   w = flick_finish(s, x);

            if (w > b) { fprintf(stderr, "flickschusterei: bound violated\n"); return 3; }
            memcpy(out + o, x, w);
            o += w;
            free(x);
        }
        outlen = o;
        free(tmp);
        flick_destroy(s);
    }

    if (bench) {
        clock_t  t0 = clock();
        double   sec;

        for (r = 0; r < bench; r++) {
            flick   *s = flick_create(&cfg);
            size_t off, o = 0;

            for (off = 0; off < len; off += chunk) {
                size_t m = len - off < chunk ? len - off : chunk;

                o += flick_feed(s, in + off, m, out + o);
            }
            o += flick_finish(s, out + o);
            flick_destroy(s);
        }
        sec = (double) (clock() - t0) / CLOCKS_PER_SEC;
        fprintf(stderr, "%zu -> %zu bytes, %.0f MB/s\n", len, outlen,
                (double) len * bench / sec / 1e6);
    } else {
        fwrite(out, 1, outlen, stdout);
    }
    return 0;
}
