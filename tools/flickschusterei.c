/*
 * flickschusterei: minify HTML files or a pipe. docs/flickschusterei.1 is the
 * manual. The options at the end of --help serve the tests and benchmarks.
 */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#include "../src/flick.h"
#include "../src/flick_dsp.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PROG  "flickschusterei"
#define CHUNK 65536

enum { EX_FILE = 1, EX_ARGS = 2 };

/* on the command line with '-' for '_' */
static const struct { const char *name; uint32_t flag; int level; } FEATURES[] = {
#define X(id, f, lv) { #id, f, lv },
    FLICK_FEATURES(X)
#undef X
};
#define NFEATURES (sizeof(FEATURES) / sizeof(FEATURES[0]))

static struct {
    flick_cfg   cfg;
    const char *output;    /* -o */
    const char *suffix;    /* of the backup, with -i */
    const char *compressor;
    size_t      chunk;
    int         in_place, recursive, dry_run, verbose;
} opt;

typedef struct { size_t in, out; } sizes;

/* the file being written, removed again if a signal ends the program */
static char *volatile tmp_name;

static void
complain(const char *fmt, ...)
{
    va_list ap;

    fputs(PROG ": ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* what the system said about a file; 0 */
static int
sys_error(const char *name)
{
    complain("%s: %s", name, strerror(errno));
    return 0;
}

static void
bad_usage(const char *fmt, const char *arg)
{
    complain(fmt, arg);
    fputs("Try '" PROG " --help' for more information.\n", stderr);
    exit(EX_ARGS);
}

static void *
need(void *p)
{
    if (!p) { complain("out of memory"); exit(EX_FILE); }
    return p;
}

static void
help(void)
{
    static const char *const label[] = { "  safe:", "  standard, also:", "  max, also:", "  none:" };
    static const int         level[] = { FLICK_LEVEL_SAFE, FLICK_LEVEL_STANDARD, FLICK_LEVEL_MAX, 0 };
    const char              *c;
    size_t                   i, lv;

    printf(
        "Usage: " PROG " [OPTION]... [FILE]\n"
        "  or:  " PROG " -i [OPTION]... FILE...\n"
        "  or:  " PROG " -ri [OPTION]... DIRECTORY...\n"
        "Minify HTML. With no FILE, or when FILE is -, read standard input.\n"
        "The result goes to standard output unless -i or -o is given.\n\n"
        "  -i, --in-place[=SUFFIX]  replace the files; keep a backup if SUFFIX is given\n"
        "  -o, --output=FILE        write to FILE, which may be the input file\n"
        "  -r, --recursive          take all .html and .htm files below a directory\n"
        "  -n, --dry-run            write nothing, show what would be saved\n"
        "  -v, --verbose            show the sizes on standard error\n"
        "  -h, --help               show this help\n"
        "  -V, --version            show the version\n\n"
        "What to remove:\n"
        "  -l, --level=LEVEL        safe (default): comments and spare whitespace in text;\n"
        "                           standard: all that leaves valid HTML and the same DOM;\n"
        "                           max: everything known to work in browsers;\n"
        "                           none: start with everything off\n"
        "These change single points of a level:\n"
        "  -w, --whitespace=MODE    off, collapse or aggressive\n"
        "  -c, --comments=MODE      keep, safe or all\n"
        "      --keep-comment=TEXT  keep comments that start with TEXT\n"
        "      --enable=FEATURE,... switch features on\n"
        "      --disable=FEATURE,...\n"
        "                           switch features off; js,attr-js leaves all\n"
        "                           JavaScript alone\n"
        "      --max-tag=BYTES      leave longer tags alone (default %d)\n"
        "      --max-script=BYTES   neither rename in nor rewrite longer scripts\n"
        "                           (default %d)\n"
        "      --compressor=COMMAND compress both versions, like 'brotli -c', and give\n"
        "                           out the original if the result comes out larger\n\n"
        "Features, under the level that switches them on:\n", FLICK_MAX_TAG, FLICK_MAX_SCRIPT);
    for (lv = 0; lv < 4; lv++) {
        size_t col = 80;

        fputs(label[lv], stdout);
        for (i = 0; i < NFEATURES; i++) {
            size_t n = strlen(FEATURES[i].name) + 1;

            if (FEATURES[i].level != level[lv]) continue;
            if (col + n > 76) { fputs("\n   ", stdout); col = 2; }
            putchar(' ');
            for (c = FEATURES[i].name; *c; c++) putchar(*c == '_' ? '-' : *c);
            col += n;
        }
        putchar('\n');
    }
    fputs("\n"
        "For tests and benchmarks:\n"
        "      --chunk=BYTES        feed the input in pieces of this size\n"
        "      --bench=N            time N rounds over the files, print the fastest\n"
        "      --cpu=NAME           c, ssse3, avx2, neon or auto\n"
        "      --cpus               list the kernels this CPU can use\n\n"
        "Exit status: 0 if all is well, 1 if a file failed, 2 for wrong usage.\n", stdout);
}

static uint32_t
feature(const char *name)
{
    uint32_t flags = 0;
    size_t   i, k;

again:
    for (i = 0; i < NFEATURES; i++) {
        const char *f = FEATURES[i].name;

        for (k = 0; f[k] && name[k] == (f[k] == '_' ? '-' : f[k]); k++) { }
        if (f[k] || (name[k] && name[k] != ',')) continue;
        flags |= FEATURES[i].flag;
        if (!name[k]) return flags;
        name += k + 1;
        goto again;
    }
    bad_usage("unknown feature '%s'", name);
    return 0;
}

/* the position of arg in a list of names */
static int
choice(const char *what, const char *arg, const char *const *names)
{
    int i;

    for (i = 0; names[i]; i++)
        if (!strcmp(names[i], arg)) return i;
    bad_usage(what, arg);
    return 0;
}

static uint32_t
number(const char *arg)
{
    char         *end;
    unsigned long v;

    errno = 0;
    v = strtoul(arg, &end, 10);
    if (*arg < '0' || *arg > '9' || *end || errno || !v || v > 0x7fffffff)
        bad_usage("'%s' is not a valid number", arg);
    return (uint32_t) v;
}

/* 1571327 -> "1,571,327"; the messages are English, and so are the numbers */
static const char *
grouped(size_t n, char buf[32])
{
    char *p = buf + 31;
    int   digits = 0;

    *p = 0;
    do {
        if (digits && digits % 3 == 0) *--p = ',';
        *--p = (char) ('0' + n % 10);
        digits++;
    } while (n /= 10);
    return p;
}

static void
report(const char *name, sizes z)
{
    char a[32], b[32];

    fprintf(stderr, "%s: %s -> %s bytes (%.1f %% smaller)\n", name, grouped(z.in, a),
            grouped(z.out, b), z.in ? 100.0 * (double) (z.in - z.out) / (double) z.in : 0.0);
}

/* ------------------------------------------------------------------ */
/* one document                                                        */

/*
 * Reads fd to its end and writes the result to out, or nowhere if that is
 * NULL. Output from a pipe is passed on at once. Every output buffer has
 * exactly the promised size, so that ASan can check flick_bound().
 */
static int
stream(int fd, const char *name, FILE *out, const char *outname, sizes *z)
{
    uint8_t    *in = need(malloc(opt.chunk));
    flick      *s = need(flick_create(&opt.cfg));
    struct stat st;
    int         live = fstat(fd, &st) || !S_ISREG(st.st_mode), ok = 0;

    z->in = z->out = 0;
    for (;;) {
        ssize_t  n = read(fd, in, opt.chunk);
        size_t   w;
        uint8_t *buf;

        if (n < 0) {
            if (errno == EINTR) continue;
            sys_error(name);
            break;
        }
        if (!z->in && n >= 2 && ((in[0] == 0xff && in[1] == 0xfe) || (in[0] == 0xfe && in[1] == 0xff))) {
            complain("%s: UTF-16 is not supported", name);
            break;
        }
        buf = need(malloc(flick_bound(s, (size_t) n)));
        w = n ? flick_feed(s, in, (size_t) n, buf) : flick_finish(s, buf);
        z->in += (size_t) n;
        z->out += w;
        if (out) {
            fwrite(buf, 1, w, out);
            if (live || !n) fflush(out);
        }
        free(buf);
        if (out && ferror(out)) {
            sys_error(outname);
            break;
        }
        if (!n) {
            ok = !flick_degraded(s);
            if (!ok) complain("%s: out of memory", name);
            break;
        }
    }
    flick_destroy(s);
    free(in);
    return ok;
}

static void
on_signal(int sig)
{
    if (tmp_name) unlink(tmp_name);
    signal(sig, SIG_DFL);
    raise(sig);
}

/* attributes may have changed places, so the size alone does not tell */
static int
same_content(int a, int b, size_t n)
{
    char  *buf = need(malloc(2 * CHUNK));
    size_t off = 0;

    while (off < n) {
        ssize_t x = pread(a, buf, CHUNK, (off_t) off);

        if (x <= 0 || pread(b, buf + CHUNK, (size_t) x, (off_t) off) != x
            || memcmp(buf, buf + CHUNK, (size_t) x)) break;
        off += (size_t) x;
    }
    free(buf);
    return off >= n;
}

/* a hard link, so that the file never lacks its name; not every disk has them */
static int
make_backup(const char *file)
{
    char *bak = need(malloc(strlen(file) + strlen(opt.suffix) + 1));
    int   ok;

    strcpy(bak, file);
    strcat(bak, opt.suffix);
    unlink(bak);
    ok = !link(file, bak) || !rename(file, bak);
    if (!ok) sys_error(bak);
    free(bak);
    return ok;
}

/* a device or a named pipe: there is nothing to replace */
static int
write_to(int fd, const char *name, const char *target, sizes *z)
{
    FILE *out = fopen(target, "wb");
    int   ok = out && stream(fd, name, out, target, z);

    if (!out || (fclose(out) && ok)) {
        sys_error(target);
        ok = 0;
    }
    return ok;
}

/*
 * Writes the result next to the target and moves it into place, so that the
 * target is always either the old or the new file, even if it is the input.
 * An unchanged file is not touched, which keeps its date for make and rsync.
 */
static int
replace(int fd, const char *name, const char *target, int walked, sizes *z)
{
    struct stat st, src;
    /* of a file that was found, not named, only what is open can be trusted */
    int         exists = !(walked ? fstat(fd, &st) : stat(target, &st)), same = 0, ok, tfd;
    const char *label = walked ? name : target;
    char       *real, *t;
    FILE       *out;

    if (exists && !S_ISREG(st.st_mode)) return write_to(fd, name, target, z);
    if (!exists) {
        mode_t mask = umask(0);

        umask(mask);
        st.st_mode = 0666 & ~mask;
    }
    /* through a symlink, to the file it points to */
    real = need(exists && !walked ? realpath(target, NULL) : strdup(target));
    t = need(malloc(strlen(real) + 8));
    strcpy(t, real);
    strcat(t, ".XXXXXX");
    tfd = mkstemp(t);
    if (tfd < 0) {
        complain("%s: cannot create a temporary file: %s", label, strerror(errno));
        free(t);
        free(real);
        return 0;
    }
    tmp_name = t;
    out = need(fdopen(tfd, "wb"));
    ok = stream(fd, name, out, label, z);
    if (ok && exists) {
        if (z->in == z->out && !fstat(fd, &src) && src.st_dev == st.st_dev && src.st_ino == st.st_ino)
            same = same_content(fd, tfd, z->in);
        /* before the mode, which it can clear bits of; only root may give files away */
        if (fchown(tfd, st.st_uid, st.st_gid)) errno = 0;
    }
    if (ok && fchmod(tfd, st.st_mode & 07777)) {
        sys_error(label);
        ok = 0;
    }
    if (fclose(out) && ok) {
        sys_error(label);
        ok = 0;
    }
    if (ok && !same) {
        ok = !opt.suffix || make_backup(real);
        if (ok && rename(t, real)) {
            sys_error(label);
            ok = 0;
        }
    }
    if (!ok || same) unlink(t);
    tmp_name = NULL;
    free(t);
    free(real);
    return ok;
}

/*
 * Makes the directory of a file found by -r the current one and returns the
 * name in there, or NULL. Below the directory given by the user (the first
 * `root` bytes) no symlink is followed: whoever may write to the tree could
 * swap one in after the walk and have root rewrite a file somewhere else.
 */
static const char *
enter(const char *file, size_t root)
{
    char *path = need(strdup(file)), *p = path + root, *e;
    int   dir, sub, ok;

    if (*p) *p++ = '\0';
    dir = open(root ? path : "/", O_RDONLY | O_DIRECTORY);
    while (dir >= 0) {
        while (*p == '/') p++;
        if (!(e = strchr(p, '/'))) break;
        *e = '\0';
        sub = openat(dir, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(dir);
        dir = sub;
        p = e + 1;
    }
    ok = dir >= 0 && !fchdir(dir);
    if (!ok) sys_error(file);
    if (dir >= 0) close(dir);
    p = ok ? strrchr(file, '/') + 1 : NULL;
    free(path);
    return p;
}

/* what --compressor makes of a file, in bytes; 0 if it fails */
static size_t
compressed(int fd)
{
    char    buf[4096];
    size_t  n = 0;
    ssize_t r;
    int     p[2], status = -1;
    pid_t   pid;

    if (lseek(fd, 0, SEEK_SET) || pipe(p)) return 0;
    pid = fork();
    if (!pid) {
        if (dup2(fd, STDIN_FILENO) >= 0 && dup2(p[1], STDOUT_FILENO) >= 0) {
            close(p[0]);
            close(p[1]);
            execl("/bin/sh", "sh", "-c", opt.compressor, (char *) NULL);
        }
        _exit(127);
    }
    close(p[1]);
    while ((r = read(p[0], buf, sizeof(buf))) > 0 || (r < 0 && errno == EINTR))
        if (r > 0) n += (size_t) r;
    close(p[0]);
    if (pid < 0) return 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) ;
    return status ? 0 : n;
}

/*
 * Fewer bytes can compress to more, by chance. With --compressor both versions
 * are tried, and if the original wins, everything is switched off for this
 * file. *fd becomes a file that can be read again. Returns 0 after an error.
 */
static int
choose(int *fd, const char *name)
{
    FILE       *in = NULL, *out = tmpfile();
    struct stat st;
    sizes       z;
    int         ok = 0;
    size_t      before, after;

    if (out && (fstat(*fd, &st) || !S_ISREG(st.st_mode))) {
        flick_cfg cfg = opt.cfg;

        in = tmpfile();
        flick_cfg_level(&opt.cfg, FLICK_LEVEL_NONE);
        if (in && stream(*fd, name, in, "temporary file", &z)) *fd = dup(fileno(in));
        else *fd = -1;
        opt.cfg = cfg;
    }
    if (!out || *fd < 0) {
        complain("%s: cannot make a temporary copy", name);
    } else if (!lseek(*fd, 0, SEEK_SET) && stream(*fd, name, out, "temporary file", &z)) {
        before = z.in ? compressed(*fd) : 1;
        after = z.in ? compressed(fileno(out)) : 1;
        ok = before && after;
        if (ok && after > before) flick_cfg_level(&opt.cfg, FLICK_LEVEL_NONE);
        if (!ok) complain("'%s' failed", opt.compressor);
    }
    if (out) fclose(out);
    if (in) fclose(in);
    if (*fd >= 0) lseek(*fd, 0, SEEK_SET);
    return ok;
}

static int
process(const char *file, const char *target, int walked, sizes *z)
{
    flick_cfg   cfg = opt.cfg;
    int         is_stdin = !strcmp(file, "-"), fd, ok;
    const char *name = is_stdin ? "standard input" : file;
    struct stat st;

    fd = is_stdin ? STDIN_FILENO : open(target, O_RDONLY | (walked ? O_NOFOLLOW | O_NONBLOCK : 0));
    if (fd < 0 || fstat(fd, &st)) return sys_error(name);
    if (S_ISDIR(st.st_mode)) {
        complain("%s: is a directory (use -r)", name);
        ok = 0;
    } else if (opt.in_place && !S_ISREG(st.st_mode)) {
        complain("%s: not a regular file", name);
        ok = 0;
    } else if (opt.compressor && !choose(&fd, name)) {
        ok = 0;
    } else if (opt.dry_run) {
        ok = stream(fd, name, NULL, NULL, z);
    } else if (opt.in_place || opt.output) {
        ok = replace(fd, name, opt.in_place ? target : opt.output, walked, z);
    } else {
        ok = stream(fd, name, stdout, "standard output", z);
    }
    opt.cfg = cfg;
    if (fd > STDIN_FILENO) close(fd);
    if (ok && opt.verbose) report(name, *z);
    return ok;
}

/* ------------------------------------------------------------------ */
/* the list of files                                                   */

static struct {
    char  **name;
    size_t *root;     /* length of the directory it was found under, or NAMED */
    size_t  n, cap;
    size_t  walk;     /* the value for what visit() finds */
    int     failed;
} list;

#define NAMED ((size_t) -1)

static void
list_add(const char *name, size_t root)
{
    if (list.n == list.cap) {
        list.cap = list.cap ? 2 * list.cap : 64;
        list.name = need(realloc(list.name, list.cap * sizeof(*list.name)));
        list.root = need(realloc(list.root, list.cap * sizeof(*list.root)));
    }
    list.root[list.n] = root;
    list.name[list.n++] = need(strdup(name));
}

static int
visit(const char *path, const struct stat *st, int type, struct FTW *f)
{
    const char *dot = strrchr(path + f->base, '.');

    (void) st;
    if (type == FTW_DNR || type == FTW_NS) {
        complain("%s: %s", path, strerror(EACCES));
        list.failed = 1;
    } else if (type == FTW_F && dot && (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm"))) {
        list_add(path, list.walk);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* benchmark                                                           */

static uint8_t *
slurp(const char *file, size_t *plen)
{
    size_t   len = 0, cap = CHUNK, n;
    uint8_t *in = need(malloc(cap));
    FILE    *f = fopen(file, "rb");

    if (!f) { sys_error(file); exit(EX_FILE); }
    while ((n = fread(in + len, 1, cap - len, f)) > 0) {
        len += n;
        if (len == cap) in = need(realloc(in, cap *= 2));
    }
    fclose(f);
    *plen = len;
    return in;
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
static void
bench(char **files, size_t nfiles, uint32_t rounds)
{
    typedef struct { uint8_t *in; size_t len, out; double best; } doc;
    doc     *d = need(calloc(nfiles, sizeof(*d)));
    uint8_t *out;
    size_t   max = 0, i;
    uint32_t r;

    for (i = 0; i < nfiles; i++) {
        d[i].in = slurp(files[i], &d[i].len);
        if (d[i].len > max) max = d[i].len;
    }
    out = need(malloc(max + opt.cfg.max_tag + 4096));
    for (r = 0; r < rounds; r++) {
        for (i = 0; i < nfiles; i++) {
            double t = now();
            flick *s = need(flick_create(&opt.cfg));
            size_t off, o = 0, step = opt.chunk;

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
}

/* ------------------------------------------------------------------ */

static void
use_cpu(const char *name)
{
    static const char *const names[] = { "c", "ssse3", "avx2", "neon", "auto", NULL };
    static const unsigned    flags[] = {
        0, FLICK_CPU_SSSE3, FLICK_CPU_SSSE3 | FLICK_CPU_AVX2, FLICK_CPU_NEON
    };
    int i = choice("unknown CPU '%s'", name, names);

    if (i < 4 && flick_set_cpu(flags[i]) != flags[i]) {
        complain("--cpu=%s is not available here", name);
        exit(EX_FILE);
    }
}

int
main(int argc, char **argv)
{
    /* in the order of FLICK_LEVEL_*, FLICK_WS_* and FLICK_COMMENTS_* */
#define X(name, v) [v] = #name,
    static const char *const levels[] = { [FLICK_LEVEL_NONE] = "none", FLICK_LEVELS(X) NULL };
    static const char *const ws[] = { FLICK_WS_MODES(X) NULL };
    static const char *const comments[] = { FLICK_COMMENT_MODES(X) NULL };
#undef X
    enum { O_KEEP = 256, O_ENABLE, O_DISABLE, O_MAXTAG, O_MAXSCRIPT, O_COMPRESSOR, O_CHUNK, O_BENCH, O_CPU, O_CPUS };
    static const struct option longopts[] = {
        { "in-place", optional_argument, NULL, 'i' }, { "output", required_argument, NULL, 'o' },
        { "recursive", no_argument, NULL, 'r' }, { "dry-run", no_argument, NULL, 'n' },
        { "verbose", no_argument, NULL, 'v' }, { "help", no_argument, NULL, 'h' },
        { "version", no_argument, NULL, 'V' }, { "whitespace", required_argument, NULL, 'w' },
        { "comments", required_argument, NULL, 'c' }, { "keep-comment", required_argument, NULL, O_KEEP },
        { "enable", required_argument, NULL, O_ENABLE }, { "disable", required_argument, NULL, O_DISABLE },
        { "level", required_argument, NULL, 'l' }, { "max-tag", required_argument, NULL, O_MAXTAG },
        { "max-script", required_argument, NULL, O_MAXSCRIPT },
        { "compressor", required_argument, NULL, O_COMPRESSOR },
        { "chunk", required_argument, NULL, O_CHUNK }, { "bench", required_argument, NULL, O_BENCH },
        { "cpu", required_argument, NULL, O_CPU }, { "cpus", no_argument, NULL, O_CPUS },
        { NULL, 0, NULL, 0 }
    };
    static const int signals[] = { SIGINT, SIGTERM, SIGHUP };
    uint32_t rounds = 0;
    sizes    total = { 0, 0 };
    size_t   i;
    int      c, failed, home = -1, level = FLICK_LEVEL_SAFE, whitespace = -1, comment = -1;
    uint32_t on = 0, off = 0;

    opt.chunk = CHUNK;
    flick_cfg_default(&opt.cfg);
    while ((c = getopt_long(argc, argv, "io:rnvhVl:w:c:", longopts, NULL)) != -1) {
        switch (c) {
        case 'i':
            /* only the long form has a suffix: "-iv" must not make "*v" backups */
            opt.in_place = 1;
            if (optarg && *optarg) opt.suffix = optarg;
            break;
        case 'o': opt.output = optarg; break;
        case 'r': opt.recursive = 1; break;
        case 'n': opt.dry_run = opt.verbose = 1; break;
        case 'v': opt.verbose = 1; break;
        case 'h': help(); goto flush;
        case 'V': puts(PROG " " FLICK_VERSION); goto flush;
        case 'l': level = choice("unknown level '%s'", optarg, levels); break;
        case 'w': whitespace = choice("unknown whitespace mode '%s'", optarg, ws); break;
        case 'c': comment = choice("unknown comment mode '%s'", optarg, comments); break;
        case O_KEEP:
            if (opt.cfg.nkeep == FLICK_MAX_KEEP || strlen(optarg) > FLICK_KEEP_LEN)
                bad_usage("--keep-comment=%s: too many or too long", optarg);
            opt.cfg.keep[opt.cfg.nkeep] = optarg;
            opt.cfg.keep_len[opt.cfg.nkeep++] = (uint8_t) strlen(optarg);
            break;
        case O_ENABLE: on |= feature(optarg); off &= ~on; break;
        case O_DISABLE: off |= feature(optarg); on &= ~off; break;
        case O_MAXTAG: opt.cfg.max_tag = number(optarg); break;
        case O_MAXSCRIPT: opt.cfg.max_script = number(optarg); break;
        case O_COMPRESSOR: opt.compressor = optarg; break;
        case O_CHUNK: opt.chunk = number(optarg); break;
        case O_BENCH: rounds = number(optarg); break;
        case O_CPU: use_cpu(optarg); break;
        case O_CPUS: {
            unsigned f = flick_cpu();

            printf("c%s%s%s\n", f & FLICK_CPU_SSSE3 ? " ssse3" : "",
                   f & FLICK_CPU_AVX2 ? " avx2" : "", f & FLICK_CPU_NEON ? " neon" : "");
            goto flush;
        }
        default:
            fputs("Try '" PROG " --help' for more information.\n", stderr);
            return EX_ARGS;
        }
    }

    /* the order of the options does not matter */
    flick_cfg_level(&opt.cfg, level);
    opt.cfg.flags = (opt.cfg.flags | on) & ~off;
    if (whitespace >= 0) opt.cfg.whitespace = (uint8_t) whitespace;
    if (comment >= 0) opt.cfg.comments = (uint8_t) comment;

    if (opt.in_place && opt.output) bad_usage("%s cannot be combined", "-i and -o");
    if (opt.recursive && !opt.in_place && !opt.dry_run) bad_usage("%s needs -i or -n", "-r");

    for (; optind < argc; optind++) {
        struct stat st;

        if (opt.recursive && !stat(argv[optind], &st) && S_ISDIR(st.st_mode)) {
            /* a symlink given by name is followed, those inside are left alone */
            char  *dir = need(malloc(strlen(argv[optind]) + 3));
            size_t n;

            strcpy(dir, argv[optind]);
            for (n = strlen(dir); n > 1 && dir[n - 1] == '/'; n--) dir[n - 1] = '\0';
            if (!lstat(dir, &st) && S_ISLNK(st.st_mode)) strcat(dir, "/.");
            list.walk = strcmp(dir, "/") ? strlen(dir) : 0;
            if (nftw(dir, visit, 32, FTW_PHYS)) {
                sys_error(dir);
                list.failed = 1;
            }
            free(dir);
        } else {
            list_add(argv[optind], NAMED);
        }
    }
    if (rounds) {
        if (!list.n) bad_usage("%s needs files", "--bench");
        bench(list.name, list.n, rounds);
        goto flush;
    }
    if (!opt.recursive && !list.n) {
        if (opt.in_place) bad_usage("%s needs files", "-i");
        list_add("-", NAMED);
    }
    if (list.n > 1 && !opt.in_place && !opt.dry_run) bad_usage("%s: several files need -i", list.name[1]);

    for (i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        if (signal(signals[i], SIG_IGN) != SIG_IGN) signal(signals[i], on_signal);

    if (opt.recursive && (home = open(".", O_RDONLY | O_DIRECTORY)) < 0) {
        complain("current directory: %s", strerror(errno));
        return EX_FILE;
    }
    failed = list.failed;
    for (i = 0; i < list.n; i++) {
        const char *file = list.name[i], *target = file;
        int         walked = list.root[i] != NAMED;
        sizes       z;

        if (walked) target = enter(file, list.root[i]);
        if (target && process(file, target, walked, &z)) {
            total.in += z.in;
            total.out += z.out;
        } else {
            failed = 1;
        }
        if (walked && fchdir(home)) { complain("%s", strerror(errno)); return EX_FILE; }
    }
    if (opt.verbose && list.n > 1) report("total", total);
    return failed ? EX_FILE : 0;

flush:
    if (fflush(stdout) || ferror(stdout)) {
        complain("standard output: %s", strerror(errno));
        return EX_FILE;
    }
    return 0;
}
