/*
 * Mutation fuzzer for the core. For every mutated input it checks that
 *   - the output is the same no matter how the input is cut into chunks,
 *   - no call writes more than flick_bound() promised (exact-size buffers, so
 *     AddressSanitizer catches a single byte too many),
 *   - the output never grows beyond the input,
 *   - the assembler kernels give the same bytes as the C ones.
 * Usage: fuzz ITERATIONS SEED file...
 */
#include "../src/flick.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint64_t rs;

/* every feature there is */
#define X(id, f, lv) | f
static const uint32_t ALL = 0 FLICK_FEATURES(X);
#undef X

static uint32_t
rnd(void)
{
    rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
    return (uint32_t) (rs >> 16);
}

static const char *const dict[] = {
    "<", ">", "</", "<!--", "-->", "--!>", "<script>", "</script>", "<style>",
    "</style>", "\"", "'", "=", "/", "<!", "<![CDATA[", "]]>", "<pre>", "</pre>",
    "<svg>", "</svg>", "<p>", "</p>", "<li>", "</li>", "<table>", "<tr>", "<td>",
    "</td>", "</tr>", "</table>", "<title>", "</title>", "<textarea>", "`", "${",
    "}", "/*", "*/", "//", "\n", " ", "\\", "<body>", "</body>", "</html>",
    "<html>", "<head>", "</head>", "<tbody>", "<!--flickschusterei:off-->",
    "<!--flickschusterei:on-->", "<foreignObject>", "<plaintext>", "url(", "<br/>",
    " class=\"a  b\"", " style=\"a: b;\"", " onclick=\"a  b\"", "<!-- x -->",
    "<script type=application/json>", "\xef\xbb\xbf", "\xe2\x80\xa8", "-", "!",
};

static size_t
minify(const flick_cfg *cfg, const uint8_t *in, size_t len, int chunked, uint8_t *out)
{
    flick     *s = flick_create(cfg);
    size_t   off = 0, o = 0, b, w;
    uint8_t *x;

    while (off < len) {
        size_t m = len - off;

        if (chunked) {
            size_t c = (rnd() % 4 == 0) ? 1 + rnd() % 3 : 1 + rnd() % 300;

            if (c < m) m = c;
        }
        b = flick_bound(s, m);
        x = malloc(b ? b : 1);
        w = flick_feed(s, in + off, m, x);
        if (w > b) { fprintf(stderr, "bound violated in feed\n"); abort(); }
        memcpy(out + o, x, w);
        o += w;
        free(x);
        off += m;
    }
    b = flick_bound(s, 0);
    x = malloc(b);
    w = flick_finish(s, x);
    if (w > b) { fprintf(stderr, "bound violated in finish\n"); abort(); }
    memcpy(out + o, x, w);
    o += w;
    free(x);
    flick_destroy(s);
    return o;
}

/* the input goes to a file of its own, since several runs may share a directory */
static int
report(const char *what, const uint8_t *buf, size_t len, long it, const flick_cfg *cfg)
{
    char  name[64];
    FILE *f;

    snprintf(name, sizeof(name), "fuzz-fail-%ld.bin", (long) getpid());
    f = fopen(name, "wb");
    if (f) { fwrite(buf, 1, len, f); fclose(f); }
    fprintf(stderr, "%s (iteration %ld, flags %x ws %d c %d max_tag %u); input in %s\n",
            what, it, cfg->flags, cfg->whitespace, cfg->comments, cfg->max_tag, name);
    return 1;
}

int
main(int argc, char **argv)
{
    long      iters, it;
    int       nseed = argc - 3, i;
    uint8_t **seed, *buf, *o1, *o2;
    size_t   *slen;
    const size_t cap = 8192;
    unsigned  cpu;

    if (argc < 4) { fprintf(stderr, "usage: fuzz ITERATIONS SEED file...\n"); return 2; }
    iters = atol(argv[1]);
    cpu = flick_cpu();
    rs = (uint64_t) atol(argv[2]) * 0x9e3779b97f4a7c15ull + 1;
    seed = malloc(sizeof(*seed) * nseed);
    slen = malloc(sizeof(*slen) * nseed);
    for (i = 0; i < nseed; i++) {
        FILE *f = fopen(argv[i + 3], "rb");
        long  n;

        if (!f) { perror(argv[i + 3]); return 1; }
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        seed[i] = malloc(n ? n : 1);
        slen[i] = fread(seed[i], 1, n, f);
        fclose(f);
    }
    buf = malloc(cap + 512);
    o1 = malloc(2 * cap + 4096);
    o2 = malloc(2 * cap + 4096);

    for (it = 0; it < iters; it++) {
        flick_cfg cfg;
        int     si = rnd() % nseed, m, nm = 1 + rnd() % 8;
        size_t  len, start, n1, n2;

        /* a window of a seed file, then a few mutations */
        len = slen[si] < cap ? slen[si] : 1 + rnd() % cap;
        start = slen[si] > len ? rnd() % (slen[si] - len) : 0;
        memcpy(buf, seed[si] + start, len);
        for (m = 0; m < nm && len; m++) {
            size_t pos = rnd() % len;

            switch (rnd() % 5) {
            case 0: buf[pos] = (uint8_t) rnd(); break;
            case 1: len = pos; break;
            case 2: {
                const char *d = dict[rnd() % (sizeof(dict) / sizeof(dict[0]))];
                size_t      dl = strlen(d);

                if (len + dl <= cap + 256) {
                    memmove(buf + pos + dl, buf + pos, len - pos);
                    memcpy(buf + pos, d, dl);
                    len += dl;
                }
                break;
            }
            case 3: {
                size_t n = 1 + rnd() % 40;

                if (pos + n < len) { memmove(buf + pos, buf + pos + n, len - pos - n); len -= n; }
                break;
            }
            default: {
                size_t n = 1 + rnd() % 60, from = rnd() % len;

                if (from + n <= len && pos + n <= len) memmove(buf + pos, buf + from, n);
            }
            }
        }

        flick_cfg_default(&cfg);
        flick_cfg_level(&cfg, rnd() % 4 ? FLICK_LEVEL_MAX : rnd() % 4);
        if (rnd() % 3 == 0) cfg.flags = rnd() & ALL;
        if (rnd() % 3 == 0) cfg.whitespace = (uint8_t) (rnd() % 3);
        if (rnd() % 3 == 0) cfg.comments = (uint8_t) (rnd() % 3);
        if (rnd() % 8 == 0) cfg.max_tag = 256 + rnd() % 64;
        if (rnd() % 4 == 0) cfg.max_script = rnd() % 1024;

        n1 = minify(&cfg, buf, len, 0, o1);
        n2 = minify(&cfg, buf, len, 1, o2);
        if (n1 != n2 || memcmp(o1, o2, n1)) {
            return report("chunking changes the output", buf, len, it, &cfg);
        }
        flick_set_cpu(0);
        n2 = minify(&cfg, buf, len, 1, o2);
        flick_set_cpu(cpu);
        if (n1 != n2 || memcmp(o1, o2, n1)) {
            return report("C and assembler kernels differ", buf, len, it, &cfg);
        }
        if (n1 > len) {
            return report("output grew", buf, len, it, &cfg);
        }
    }
    printf("%ld iterations ok\n", iters);
    return 0;
}
