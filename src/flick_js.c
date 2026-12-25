/*
 * Flickschusterei - renames the local variables of a script (js_rename) and
 * writes statements and values the short way (js_syntax).
 *
 * Needs the whole script and a real parser, unlike the rest of the core. The
 * parser accepts a little more than ECMAScript, which is harmless: a program
 * that is not valid does not run, renamed or not. It never accepts less
 * silently. Whatever it does not understand makes it give up, and the script
 * stays as it is: so do scripts with eval() or with(), where a name can be
 * looked up at run time.
 *
 * What is visible outside the script keeps its name: globals, imports and
 * exports. So do names that some code reads out of a function's source
 * ("$scope", "require"), and functions declared inside a block, whose scope
 * depends on the mode.
 */
#include "flick_js.h"

#include <stdlib.h>
#include <string.h>

enum {
    T_EOF = 256, T_ID, T_KW, T_NUM, T_STR, T_TPL, T_PRIV,
    T_BIN,      /* an operator between two operands, and only that */
    T_ASSIGN,   /* "+=" and so on, but not "=" and "/=" */
    T_DIVA,     /* "/=", or the start of a regular expression */
    T_INC, T_ARROW, T_DOTS, T_OPT
};

#define KEYWORDS(X) \
    X(break) X(case) X(catch) X(class) X(const) X(continue) X(debugger) \
    X(default) X(delete) X(do) X(else) X(enum) X(export) X(extends) X(false) \
    X(finally) X(for) X(function) X(if) X(import) X(in) X(instanceof) X(new) \
    X(null) X(return) X(super) X(switch) X(this) X(throw) X(true) X(try) \
    X(typeof) X(var) X(void) X(while) X(with)
/* names to the lexer, but never new names, and some have a meaning in places */
#define WORDS(X) \
    X(as) X(async) X(await) X(get) X(let) X(of) X(set) X(static) X(yield) \
    /* errors in strict mode, so they must not disappear */ \
    X(implements) X(interface) X(package) X(private) X(protected) X(public) \
    X(eval) X(undefined) X(arguments) X(require) X(exports) X(module) X(__proto__)

enum {
    W_NONE,
#define X(w) W_##w,
    KEYWORDS(X)
    W_LAST_KEYWORD,
    WORDS(X)
#undef X
    W_COUNT
};

static const char *const WORD_TEXT[] = {
    "",
#define X(w) #w,
    KEYWORDS(X)
    "",
    WORDS(X)
#undef X
};

#define NONE      0xffffffffu
#define MAX_DEPTH 256   /* of statements and expressions inside each other */

typedef struct {
    const uint8_t *s;
    uint32_t       len, next, hash;
    uint32_t       sym;       /* the symbol outside of all scopes, or NONE */
    uint8_t        pinned;
} name_t;

/* the last two: the parameters around it have a scope of their own */
enum { S_BLOCK, S_FUNC, S_BODY, S_CATCH };

typedef struct {
    uint32_t parent, var;     /* var: the function scope that holds it */
    uint32_t syms, through;   /* lists: declared here; from outside, used here */
    uint64_t names;           /* a bit is set for each name declared here, see NAME_BIT */
    uint8_t  kind;
} scope_t;

#define NAME_BIT(n) ((uint64_t) 1 << ((n) & 63))

typedef struct { uint32_t name, scope, from; uint8_t var, fname; } decl_t;
typedef struct { uint32_t pos, name, scope, sym; uint8_t shorthand, undef; } use_t;
typedef struct {
    uint32_t name, scope, next, uses;
    uint32_t fin;             /* the final name if it has up to four bytes, or 0 */
    uint8_t  renamed, fname;  /* fname: the name of a function expression */
} sym_t;
typedef struct { uint32_t sym, next; } link_t;
typedef struct { uint32_t a, b, v; } pair_t;   /* v: value + 1 */

typedef struct {
    uint32_t p, ts, before;   /* behind the token, its start, the end of the one before */
    int      t, w;
    uint8_t  nl;              /* a line ended in front of it */
    uint32_t name;
} lex_t;
typedef struct { uint32_t pos, del; uint8_t n; char ins[7]; } edit_t;

typedef struct {
    const uint8_t *s;
    uint32_t       n;
    lex_t          l;
    int            err, depth;
    uint32_t       sole;       /* the end of a parenthesis that was a whole operand, or 0 */
    int            arrow;      /* the expression just read ended in an arrow function */
    uint32_t       undefs;     /* counts */
    uint64_t       work;       /* see spend() */
    uint8_t        syntax, simple;   /* simple: the last statement was one without parts */
    uint8_t        module, noin, in_async, in_gen, exporting;
    uint32_t       scope;
    int           *has_expr;   /* set by a default value among the parameters */

    name_t   *names;  uint32_t nnames, cnames;
    scope_t  *scopes; uint32_t nscopes, cscopes;
    decl_t   *decls;  uint32_t ndecls, cdecls;
    use_t    *uses;   uint32_t nuses, cuses;
    sym_t    *syms;   uint32_t nsyms, csyms;
    edit_t   *edits;  uint32_t nedits, cedits;
    link_t   *links;  uint32_t nlinks, clinks;
    uint32_t *ntab;   uint32_t ntabsize;
} js_t;

static void
fail(js_t *j)
{
    /* every loop and every choice looks at one of these */
    j->err = 1;
    j->l.t = T_EOF;
    j->l.w = W_NONE;
}

/* read on from an earlier place; a failure is final */
static void
back(js_t *j, const lex_t *at)
{
    if (!j->err) j->l = *at;
}

/*
 * A script can be written to make us slow: arrow functions in the parameters of
 * arrow functions, names that share a hash, many blocks around many names. So
 * every loop that is not plainly linear pays for its steps, and a script that
 * costs far more than any real one stays as it is.
 */
#ifndef WORK
#define WORK 40   /* steps per byte */
#endif

static void
spend(js_t *j, uint32_t steps)
{
    j->work += steps;
    if (j->work > (uint64_t) WORK * j->n + 1000) fail(j);
}

/* room for one more element; 0 if there is no memory */
static int
grow(js_t *j, void **a, uint32_t n, uint32_t *cap, size_t size)
{
    uint32_t c;
    void    *b;

    if (n < *cap) return 1;
    c = *cap ? *cap * 2 : 64;
    b = realloc(*a, c * size);
    if (!b) { fail(j); return 0; }
    *a = b;
    *cap = c;
    return 1;
}
#define ROOM(j, a) grow(j, (void **) &(j)->a, (j)->n##a, &(j)->c##a, sizeof(*(j)->a))

/* ------------------------------------------------------------------ */
/* names                                                               */

static uint32_t
name_of(js_t *j, const uint8_t *s, uint32_t len)
{
    uint32_t h = 2166136261u, i, *slot;

    for (i = 0; i < len; i++) h = (h ^ s[i]) * 16777619u;
    if (j->nnames >= j->ntabsize) {
        uint32_t  size = j->ntabsize ? j->ntabsize * 4 : 1024;
        uint32_t *t = malloc(size * sizeof(*t));

        if (!t) { fail(j); return 0; }
        memset(t, 0xff, size * sizeof(*t));
        for (i = 0; i < j->nnames; i++) {
            j->names[i].next = t[j->names[i].hash & (size - 1)];
            t[j->names[i].hash & (size - 1)] = i;
        }
        free(j->ntab);
        j->ntab = t;
        j->ntabsize = size;
    }
    slot = &j->ntab[h & (j->ntabsize - 1)];
    for (i = *slot; i != NONE && !j->err; i = j->names[i].next, spend(j, 1))
        if (j->names[i].hash == h && j->names[i].len == len && !memcmp(j->names[i].s, s, len)) return i;
    if (!ROOM(j, names)) return 0;
    i = j->nnames++;
    j->names[i].s = s;
    j->names[i].len = len;
    j->names[i].hash = h;
    j->names[i].next = *slot;
    j->names[i].sym = NONE;
    j->names[i].pinned = s[0] == '$';
    *slot = i;
    return i;
}

/* the words come first, so that a name's number tells whether it is one */
static void
words_init(js_t *j)
{
    int w;

    for (w = 0; w < W_COUNT && !j->err; w++) {
        const char *t = w == W_LAST_KEYWORD ? "\x01" : w ? WORD_TEXT[w] : "\x02";

        name_of(j, (const uint8_t *) t, (uint32_t) strlen(t));
        if (!j->err) j->names[w].pinned = w < W_as || w == W_await || w == W_let || w >= W_static;
    }
}

/* ------------------------------------------------------------------ */
/* tokens                                                              */

/* letters, digits, '_', '$' and everything outside ASCII, one bit each */
static const uint32_t ID_BYTE[8] = {
    0x00000000u, 0x03ff0010u, 0x87fffffeu, 0x07fffffeu,
    0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu
};

static int
id_byte(uint8_t c)
{
    return (int) (ID_BYTE[c >> 5] >> (c & 31) & 1);
}

/* 1 if a space or line end outside ASCII is among these bytes */
static int
odd_space(const uint8_t *p, const uint8_t *e)
{
    for (; p < e; p++) {
        if (*p < 0xc2) continue;
        if (*p == 0xc2 && p + 1 < e && p[1] == 0xa0) return 1;
        if (*p == 0xe1 && p + 2 < e && p[1] == 0x9a && p[2] == 0x80) return 1;
        if (*p == 0xe2 && p + 2 < e && (p[1] == 0x80 || p[1] == 0x81)) return 1;
        if (*p == 0xe3 && p + 2 < e && p[1] == 0x80 && p[2] == 0x80) return 1;
        if (*p == 0xef && p + 2 < e && p[1] == 0xbb && p[2] == 0xbf) return 1;
    }
    return 0;
}

/* U+2028 and U+2029, which end a line comment; browsers rarely meet them */
static int
odd_line(const uint8_t *p, const uint8_t *e)
{
    while (p + 2 < e && (p = memchr(p, 0xe2, (size_t) (e - p - 2))))
        if (p[1] == 0x80 && (p[2] | 1) == 0xa9) return 1;
        else p++;
    return 0;
}

/*
 * Skips what is only the inside of a string, eight bytes at a time: stops at
 * or before the first quote c, backslash or control character.
 */
static uint32_t
string_skip(const uint8_t *s, uint32_t p, uint32_t n, uint8_t c)
{
    const uint64_t ones = 0x0101010101010101ull, high = 0x80 * ones;

    for (; n - p >= 8; p += 8) {
        uint64_t x, q, b;

        memcpy(&x, s + p, 8);
        q = x ^ c * ones;
        b = x ^ '\\' * ones;
        if ((((x - 0x20 * ones) & ~x) | ((q - ones) & ~q) | ((b - ones) & ~b)) & high) break;
    }
    return p;
}

static void
scan(js_t *j)
{
    const uint8_t *s = j->s;
    uint32_t       p = j->l.p, n = j->n;
    uint8_t        c, d, e;

    if (j->err) return;
    j->l.before = p;
    j->l.nl = p == 0;
    for (;;) {
        while (p < n && (s[p] == ' ' || (s[p] >= '\t' && s[p] <= '\r'))) {
            if (s[p] == '\n' || s[p] == '\r') j->l.nl = 1;
            p++;
        }
        if (p + 1 >= n || s[p] != '/') break;
        if (s[p + 1] == '/') {
            uint32_t b = p;

            while (p < n && s[p] != '\n' && s[p] != '\r') p++;
            if (odd_line(s + b, s + p)) { fail(j); return; }
        } else if (s[p + 1] == '*') {
            uint32_t b = p;

            for (p += 2; p + 1 < n && !(s[p] == '*' && s[p + 1] == '/'); p++)
                if (s[p] == '\n' || s[p] == '\r') j->l.nl = 1;
            if (p + 1 >= n || odd_line(s + b, s + p)) { fail(j); return; }
            p += 2;
        } else {
            break;
        }
    }
    j->l.ts = p;
    j->l.w = W_NONE;
    if (p >= n) { j->l.p = p; j->l.t = T_EOF; return; }
    c = s[p];
    d = p + 1 < n ? s[p + 1] : 0;
    e = p + 2 < n ? s[p + 2] : 0;

    if ((c >= '0' && c <= '9') || (c == '.' && d >= '0' && d <= '9')) {
        if (c == '0' && ((d | 32) == 'x' || (d | 32) == 'b' || (d | 32) == 'o')) {
            while (p < n && id_byte(s[p])) p++;
        } else {
            while (p < n && ((s[p] >= '0' && s[p] <= '9') || s[p] == '_')) p++;
            if (p < n && s[p] == '.') {
                p++;
                while (p < n && ((s[p] >= '0' && s[p] <= '9') || s[p] == '_')) p++;
            }
            if (p < n && (s[p] | 32) == 'e') {
                p++;
                if (p < n && (s[p] == '+' || s[p] == '-')) p++;
                while (p < n && s[p] >= '0' && s[p] <= '9') p++;
            }
            if (p < n && s[p] == 'n') p++;
            if (p < n && id_byte(s[p])) { fail(j); return; }
        }
        j->l.t = T_NUM;
        j->l.p = p;
        return;
    }
    if (id_byte(c) || c == '#') {
        uint32_t b = p++;

        while (p < n && id_byte(s[p])) p++;
        if ((p < n && s[p] == '\\') || odd_space(s + b, s + p)) { fail(j); return; }
        j->l.p = p;
        if (c == '#') { j->l.t = T_PRIV; return; }
        j->l.name = name_of(j, s + b, p - b);
        if (j->err) return;
        j->l.w = j->l.name < W_COUNT ? (int) j->l.name : W_NONE;
        j->l.t = j->l.w && j->l.w < W_LAST_KEYWORD ? T_KW : T_ID;
        return;
    }
    switch (c) {
    case '"': case '\'':
        for (p = string_skip(s, p + 1, n, c); p < n && s[p] != c; p++) {
            if (s[p] == '\\') {
                if (p + 2 < n && s[p + 1] == '\r' && s[p + 2] == '\n') p++;
                p++;
            } else if (s[p] == '\n' || s[p] == '\r') {
                break;
            }
        }
        if (p >= n || s[p] != c) { fail(j); return; }
        j->l.t = T_STR;
        j->l.p = p + 1;
        return;
    case '(': case ')': case '[': case ']': case '{': case '}': case ';':
    case ',': case ':': case '~': case '`':
        j->l.t = c;
        j->l.p = p + 1;
        return;
    case '.':
        j->l.t = d == '.' && e == '.' ? T_DOTS : '.';
        j->l.p = p + (j->l.t == '.' ? 1 : 3);
        return;
    case '?':
        if (d == '.' && !(e >= '0' && e <= '9')) { j->l.t = T_OPT; j->l.p = p + 2; return; }
        if (d == '?') { j->l.t = e == '=' ? T_ASSIGN : T_BIN; j->l.p = p + 2 + (e == '='); return; }
        j->l.t = '?';
        j->l.p = p + 1;
        return;
    case '=':
        if (d == '>') { j->l.t = T_ARROW; j->l.p = p + 2; return; }
        if (d == '=') { j->l.t = T_BIN; j->l.p = p + 2 + (e == '='); return; }
        j->l.t = '=';
        j->l.p = p + 1;
        return;
    case '!':
        if (d == '=') { j->l.t = T_BIN; j->l.p = p + 2 + (e == '='); return; }
        j->l.t = '!';
        j->l.p = p + 1;
        return;
    case '/':
        j->l.t = d == '=' ? T_DIVA : '/';
        j->l.p = p + 1 + (d == '=');
        return;
    case '+': case '-':
        if (d == c) {
            if (c == '-' && e == '>' && j->l.nl) { fail(j); return; }   /* "-->" */
            j->l.t = T_INC;
            j->l.p = p + 2;
            return;
        }
        j->l.t = d == '=' ? T_ASSIGN : c;
        j->l.p = p + 1 + (d == '=');
        return;
    case '<': case '>': case '&': case '|': case '*': case '%': case '^':
        if (c == '<' && d == '!' && e == '-') { fail(j); return; }      /* "<!--" */
        p++;
        if (c != '%' && c != '^')
            while (p < n && s[p] == c && p < j->l.ts + (c == '>' ? 3 : 2)) p++;
        j->l.t = c == '*' && p == j->l.ts + 1 ? '*' : T_BIN;
        if (p < n && s[p] == '=') {
            p++;
            /* "<=" and ">=" compare */
            j->l.t = (c == '<' || c == '>') && p == j->l.ts + 2 ? T_BIN : T_ASSIGN;
        }
        j->l.p = p;
        return;
    }
    fail(j);
}

static void
next(js_t *j)
{
    uint32_t from = j->l.p;

    scan(j);
    spend(j, j->l.p > from ? j->l.p - from + 1 : 1);
}

/* the token before was a slash where an operand belongs */
static void
regex(js_t *j)
{
    const uint8_t *s = j->s;
    uint32_t       p = j->l.ts + 1;
    int            cls = 0;

    for (; p < j->n && (cls || s[p] != '/'); p++) {
        if (s[p] == '\\') p++;
        else if (s[p] == '[') cls = 1;
        else if (s[p] == ']') cls = 0;
        if (p < j->n && (s[p] == '\n' || s[p] == '\r')) { fail(j); return; }
    }
    if (p >= j->n) { fail(j); return; }
    p++;
    while (p < j->n && id_byte(s[p])) p++;
    spend(j, p - j->l.ts);
    j->l.p = p;
    next(j);
}

static void expression(js_t *j);
static void assign(js_t *j);
static void alone(js_t *j);
static void operand(js_t *j);
static void statement(js_t *j, int list);
static int  value_ends(js_t *j);
static int  let(js_t *j);

static int
is(js_t *j, int t)
{
    return j->l.t == t;
}

static int
take(js_t *j, int t)
{
    if (j->l.t != t) return 0;
    next(j);
    return 1;
}

static void
want(js_t *j, int t)
{
    if (j->l.t != t) fail(j);
    else next(j);
}

static int
take_word(js_t *j, int w)
{
    if (j->l.w != w) return 0;
    next(j);
    return 1;
}

/* ------------------------------------------------------------------ */
/* shorter ways to write the same syntax                               */

static void
edit(js_t *j, uint32_t pos, uint32_t del, const char *ins)
{
    edit_t *e;

    if (!j->syntax || j->err || !ROOM(j, edits)) return;
    e = &j->edits[j->nedits++];
    e->pos = pos;
    e->del = del;
    e->n = (uint8_t) strlen(ins);
    memcpy(e->ins, ins, e->n);
}

/* removes a bracket; a space takes its place where two words would meet */
static void
edit_bracket(js_t *j, uint32_t pos)
{
    int words = pos && pos + 1 < j->n && id_byte(j->s[pos - 1]) && id_byte(j->s[pos + 1]);

    edit(j, pos, 1, words ? " " : "");
}

/* 1 if nothing worth keeping stands between the current token and the one before */
static int
blank_before(js_t *j)
{
    uint32_t i = j->l.before, end = j->l.ts;

    while (i < end) {
        if (j->s[i] == ' ' || (j->s[i] >= '\t' && j->s[i] <= '\r')) {
            i++;
        } else if (j->s[i] == '/' && i + 3 < end && j->s[i + 1] == '*' && j->s[i + 2] != '!') {
            for (i += 2; i + 1 < end && (j->s[i] != '*' || j->s[i + 1] != '/'); i++) ;
            i += 2;
        } else if (j->s[i] == '/' && i + 1 < end && j->s[i + 1] == '/') {
            while (i < end && j->s[i] != '\n' && j->s[i] != '\r') i++;
        } else {
            return 0;   /* a comment to keep, or an odd space */
        }
    }
    return 1;
}

/* no line end is needed here; the lexer behind us could not tell */
static void
join_lines(js_t *j)
{
    const edit_t *e = j->nedits ? &j->edits[j->nedits - 1] : NULL;

    if (e && e->pos == j->l.before && e->del) return;   /* a ';' is there now */
    if (j->l.nl && !is(j, '/') && !is(j, T_DIVA) && blank_before(j))
        edit(j, j->l.before, j->l.ts - j->l.before, "");
}

/* between two elements; behind the last one it can go */
static void
comma(js_t *j, int end, int rest)
{
    uint32_t at = j->l.ts;

    if (is(j, end)) return;
    want(j, ',');
    /* "(...a,)" is an error and has to stay one */
    if (is(j, end) && !rest) edit(j, at, 1, "");
}

static void
semicolon(js_t *j)
{
    if (is(j, ';')) {
        uint32_t at = j->l.ts;

        next(j);
        if (is(j, '}') || is(j, T_EOF)) edit(j, at, 1, "");
    } else if (!is(j, '}') && !is(j, T_EOF)) {
        if (!j->l.nl) fail(j);
        else if (blank_before(j)) edit(j, j->l.before, j->l.ts - j->l.before, ";");
    }
}

/* behind the "`" or the "}" that ends a substitution */
static void
template(js_t *j)
{
    for (;;) {
        const uint8_t *s = j->s;
        uint32_t       p = j->l.p;

        if (j->err) return;
        while (p < j->n && s[p] != '`' && !(s[p] == '$' && p + 1 < j->n && s[p + 1] == '{'))
            p += 1 + (s[p] == '\\');
        if (p >= j->n) { fail(j); return; }
        spend(j, p - j->l.p);
        if (s[p] == '`') {
            j->l.p = p + 1;
            next(j);
            return;
        }
        j->l.p = p + 2;
        next(j);
        {
            uint8_t noin = j->noin;

            j->noin = 0;
            expression(j);
            j->noin = noin;
        }
        if (!is(j, '}')) { fail(j); return; }
        j->l.p = j->l.ts + 1;
    }
}

/* ------------------------------------------------------------------ */
/* scopes                                                              */

static uint32_t
push(js_t *j, int kind)
{
    uint32_t old = j->scope;

    if (!ROOM(j, scopes)) return old;
    j->scope = j->nscopes++;
    j->scopes[j->scope].parent = old;
    j->scopes[j->scope].var = kind == S_BLOCK || kind == S_CATCH ? j->scopes[old].var : j->scope;
    j->scopes[j->scope].syms = j->scopes[j->scope].through = NONE;
    j->scopes[j->scope].names = 0;
    j->scopes[j->scope].kind = (uint8_t) kind;
    return old;
}

/* the current token names a variable, declared elsewhere or by the caller */
static void
use(js_t *j, int shorthand)
{
    if (!is(j, T_ID) || j->l.w == W_eval || j->l.w == W_await || j->l.w == W_yield || j->l.w == W_let) {
        fail(j);
        return;
    }
    if (!ROOM(j, uses)) return;
    j->uses[j->nuses].pos = j->l.ts;
    j->uses[j->nuses].name = j->l.name;
    j->uses[j->nuses].scope = j->scope;
    j->uses[j->nuses].sym = NONE;
    j->uses[j->nuses].shorthand = (uint8_t) shorthand;
    j->uses[j->nuses].undef = 0;
    j->nuses++;
}

enum { D_VAR, D_LEX };

static void
declare(js_t *j, int kind, int shorthand)
{
    use(j, shorthand);
    if (j->err || !ROOM(j, decls)) return;
    if (j->exporting && j->scope == 0) j->names[j->l.name].pinned = 1;
    j->decls[j->ndecls].name = j->l.name;
    j->decls[j->ndecls].scope = kind == D_VAR ? j->scopes[j->scope].var : j->scope;
    j->decls[j->ndecls].from = j->scope;
    j->decls[j->ndecls].var = kind == D_VAR;
    j->decls[j->ndecls].fname = 0;
    j->ndecls++;
}

static void
key(js_t *j)
{
    if (is(j, '[')) {
        uint8_t noin = j->noin;

        if (j->has_expr) *j->has_expr = 1;
        next(j);
        j->noin = 0;
        assign(j);
        j->noin = noin;
        want(j, ']');
    } else if (is(j, T_ID) || is(j, T_KW) || is(j, T_STR) || is(j, T_NUM) || is(j, T_PRIV)) {
        next(j);
    } else {
        fail(j);
    }
}

static void
initializer(js_t *j)
{
    if (!is(j, '=')) return;
    if (j->has_expr) *j->has_expr = 1;
    next(j);
    alone(j);
}

/* what stands between "var" or "(" and its value: a name or a pattern */
static void
binding(js_t *j, int kind)
{
    int rest;

    if (++j->depth > MAX_DEPTH) fail(j);
    if (take(j, '[')) {
        while (!j->err && !is(j, ']')) {
            if (take(j, ',')) continue;
            rest = take(j, T_DOTS);
            binding(j, kind);
            initializer(j);
            comma(j, ']', rest);
        }
        want(j, ']');
    } else if (take(j, '{')) {
        while (!j->err && !is(j, '}')) {
            rest = take(j, T_DOTS);
            if (rest) {
                binding(j, kind);
            } else {
                lex_t at = j->l;

                key(j);
                if (take(j, ':')) {
                    binding(j, kind);
                } else {
                    lex_t behind = j->l;

                    if (at.t != T_ID) fail(j);
                    if (!j->err) {
                        j->l = at;
                        declare(j, kind, 1);
                        back(j, &behind);
                    }
                }
                initializer(j);
            }
            comma(j, '}', rest);
        }
        want(j, '}');
    } else {
        declare(j, kind, 0);
        next(j);
    }
    j->depth--;
}

/* one of a list: the line break behind its '}' can go */
static void
list_item(js_t *j)
{
    statement(j, 1);
    if (!j->err && j->s[j->l.before - 1] == '}') join_lines(j);
}

static void
statements(js_t *j, int end)
{
    while (!j->err && !is(j, end)) {
        if (is(j, T_EOF)) { fail(j); return; }
        list_item(j);
    }
}

typedef struct { uint8_t noin, in_async, in_gen, exporting; uint32_t scope; int *has_expr; } fn_t;

static fn_t
fn_enter(js_t *j, int async, int gen)
{
    fn_t f;

    f.noin = j->noin; f.in_async = j->in_async; f.in_gen = j->in_gen; f.exporting = j->exporting;
    f.has_expr = j->has_expr;
    f.scope = push(j, S_FUNC);
    j->noin = 0;
    j->in_async = (uint8_t) async;
    j->in_gen = (uint8_t) gen;
    j->exporting = 0;
    j->has_expr = NULL;
    return f;
}

static void
fn_leave(js_t *j, fn_t f)
{
    j->noin = f.noin; j->in_async = f.in_async; j->in_gen = f.in_gen; j->exporting = f.exporting;
    j->has_expr = f.has_expr;
    j->scope = f.scope;
}

static void
parameters(js_t *j)
{
    int has_expr = 0;

    j->has_expr = &has_expr;
    want(j, '(');
    while (!j->err && !is(j, ')')) {
        int rest = take(j, T_DOTS);

        binding(j, D_LEX);
        initializer(j);
        comma(j, ')', rest);
    }
    want(j, ')');
    j->has_expr = NULL;
    /* a default value does not see the variables of the body */
    if (has_expr) push(j, S_BODY);
}

static void
body(js_t *j)
{
    want(j, '{');
    statements(j, '}');
    want(j, '}');
}

/* from the "(" of the parameters on */
static void
function(js_t *j, int async, int gen)
{
    fn_t f = fn_enter(j, async, gen);

    parameters(j);
    body(j);
    fn_leave(j, f);
}

/* at the parameters; "async" is behind us */
static void
arrow(js_t *j, int async)
{
    fn_t f = fn_enter(j, async, 0);

    if (is(j, '(')) {
        uint32_t open = j->l.ts, uses = j->nuses;
        lex_t    at = j->l;
        int      plain;

        next(j);
        plain = is(j, T_ID) && !j->l.nl;
        next(j);
        plain = plain && is(j, ')') && !j->l.nl;
        back(j, &at);
        parameters(j);
        if (plain && j->nuses == uses + 1) {
            edit_bracket(j, open);
            edit(j, j->l.before - 1, 1, "");
        }
    } else {
        declare(j, D_LEX, 0);
        next(j);
    }
    if (j->l.nl) fail(j);
    want(j, T_ARROW);
    if (is(j, '{')) {
        body(j);
    } else {
        j->noin = f.noin;
        assign(j);
    }
    fn_leave(j, f);
    j->arrow = 1;
}

/* ------------------------------------------------------------------ */
/* expressions                                                         */

typedef struct { lex_t l; uint32_t nscopes, ndecls, nuses, nedits; } mark_t;

static mark_t
mark(js_t *j)
{
    mark_t m;

    m.l = j->l; m.nscopes = j->nscopes; m.ndecls = j->ndecls; m.nuses = j->nuses;
    m.nedits = j->nedits;
    return m;
}

static void
rewind_to(js_t *j, const mark_t *m)
{
    if (j->err) return;
    back(j, &m->l); j->nscopes = m->nscopes; j->ndecls = m->ndecls; j->nuses = m->nuses;
    j->nedits = m->nedits;
}

/* a list up to the closing bracket, holes and spreads included */
static void
list(js_t *j, int end)
{
    uint8_t noin = j->noin;
    int     rest;

    j->noin = 0;
    next(j);
    while (!j->err && !is(j, end)) {
        if (take(j, ',')) continue;
        rest = take(j, T_DOTS);
        alone(j);
        comma(j, end, rest);
    }
    j->noin = noin;
    want(j, end);
}

/* 1: the token is a word like "get" and what follows makes it a modifier */
static int
modifier(js_t *j, int in_class)
{
    lex_t at;
    int   yes;

    if (j->l.w != W_get && j->l.w != W_set && j->l.w != W_async && !(in_class && j->l.w == W_static)) return 0;
    at = j->l;
    next(j);
    yes = !(is(j, '(') || is(j, ',') || is(j, '}') || is(j, ':') || is(j, '=') || is(j, ';') || is(j, T_EOF))
          && !(at.w == W_async && j->l.nl)
          && !((at.w == W_get || at.w == W_set) && is(j, '*'));
    if (!yes) back(j, &at);
    return yes;
}

/* the inside of an object literal or a class body */
static void
members(js_t *j, int in_class)
{
    uint8_t noin = j->noin;

    j->noin = 0;
    want(j, '{');
    while (!j->err && !is(j, '}')) {
        lex_t at;
        int   async = 0, gen = 0;

        if (in_class && take(j, ';')) continue;
        if (!in_class && take(j, T_DOTS)) {
            assign(j);
            comma(j, '}', 1);
            continue;
        }
        for (;;) {
            int w = j->l.w;

            if (!modifier(j, in_class)) break;
            if (w == W_async) async = 1;
            if (w == W_static && is(j, '{')) break;
        }
        if (in_class && is(j, '{')) {
            fn_t f = fn_enter(j, 0, 0);

            body(j);
            fn_leave(j, f);
            continue;
        }
        if (take(j, '*')) gen = 1;
        at = j->l;
        key(j);
        if (is(j, '(')) {
            function(j, async, gen);
            if (in_class) join_lines(j);
        } else if (in_class) {
            if (is(j, '=')) {
                fn_t f = fn_enter(j, 0, 0);

                next(j);
                assign(j);
                fn_leave(j, f);
            }
            semicolon(j);
            continue;
        } else if (take(j, ':')) {
            alone(j);
        } else {
            lex_t behind = j->l;

            if (at.t != T_ID) fail(j);
            if (!j->err) {
                j->l = at;
                use(j, 1);
                back(j, &behind);
            }
            /* "{a = 1}" is a pattern whose "=" comes later */
            if (take(j, '=')) assign(j);
        }
        if (!in_class) comma(j, '}', 0);
    }
    j->noin = noin;
    want(j, '}');
}

/* behind "class"; the name of a declaration belongs to the scope around it */
static void
class(js_t *j, int declaration)
{
    uint32_t old = j->scope;

    if (!declaration) push(j, S_BLOCK);
    if (is(j, T_ID)) {
        declare(j, D_LEX, 0);
        next(j);
    }
    if (take_word(j, W_extends)) {
        operand(j);
        if (j->arrow) fail(j);
    }
    members(j, 1);
    j->scope = old;
}

static void
function_expression(js_t *j, int async)
{
    uint32_t old = j->scope;
    int      gen;

    next(j);
    gen = take(j, '*');
    if (is(j, T_ID)) {
        /* visible in the function only; a parameter may have the same name */
        push(j, S_BLOCK);
        declare(j, D_LEX, 0);
        if (!j->err) j->decls[j->ndecls - 1].fname = 1;
        next(j);
    }
    function(j, async, gen);
    j->scope = old;
}

/* returns where it ends if one expression without a comma was in there */
static uint32_t
parenthesis(js_t *j)
{
    mark_t   at = mark(j);
    uint8_t  noin = j->noin;
    uint32_t end;
    int      odd = 0, n = 0;

    j->noin = 0;
    next(j);
    if (is(j, ')')) odd = 1;
    while (!j->err && !is(j, ')')) {
        if (take(j, T_DOTS)) odd = 1;
        assign(j);
        n++;
        if (!is(j, ',')) break;
        next(j);
        if (is(j, ')')) odd = 1;
    }
    j->noin = noin;
    end = j->l.p;
    want(j, ')');
    if (is(j, T_ARROW)) {
        rewind_to(j, &at);
        arrow(j, 0);
        return 0;
    }
    if (odd) fail(j);
    return n == 1 ? end : 0;
}

static void
name_or_arrow(js_t *j, int named)
{
    mark_t at = mark(j);

    if (j->l.w == W_async) {
        next(j);
        if (!j->l.nl) {
            if (j->l.w == W_function) { function_expression(j, 1); return; }
            if (is(j, T_ID)) { arrow(j, 1); return; }
            if (is(j, '(')) {
                mark_t open = mark(j);

                list(j, ')');
                if (is(j, T_ARROW)) {
                    rewind_to(j, &open);
                    arrow(j, 1);
                    return;
                }
            }
        }
        rewind_to(j, &at);
    }
    use(j, 0);
    next(j);
    if (is(j, T_ARROW)) {
        rewind_to(j, &at);
        arrow(j, 0);
    } else if (j->syntax && at.l.w == W_undefined && !named && value_ends(j) && !is(j, '=') && !is(j, T_ASSIGN) && !is(j, T_DIVA)) {
        j->uses[j->nuses - 1].undef = 1;
        j->undefs++;
    }
}

/* 1 if nothing binds tighter to the operand before the current token */
static int
value_ends(js_t *j)
{
    return !is(j, '.') && !is(j, T_OPT) && !is(j, '[') && !is(j, '(') && !is(j, '`') && !is(j, T_INC)
           && !(is(j, T_BIN) && j->l.p == j->l.ts + 2 && j->s[j->l.ts] == '*');
}

/* 5000 -> 5e3, 0.5 -> .5 */
static void
number(js_t *j)
{
    uint32_t i, e = j->l.p, z;
    char     exp[7];
    int      n = 0;

    if (e - j->l.ts > 2 && j->s[j->l.ts] == '0' && j->s[j->l.ts + 1] == '.'
        && j->s[j->l.ts + 2] >= '0' && j->s[j->l.ts + 2] <= '9')
        edit(j, j->l.ts, 1, "");
    if (j->s[j->l.ts] < '1' || j->s[j->l.ts] > '9') return;
    for (i = j->l.ts; i < e; i++)
        if (j->s[i] < '0' || j->s[i] > '9') return;
    for (z = e; j->s[z - 1] == '0'; z--) { }
    if (e - z < 3 || e - z > 99) return;
    exp[n++] = 'e';
    if (e - z > 9) exp[n++] = (char) ('0' + (e - z) / 10);
    exp[n++] = (char) ('0' + (e - z) % 10);
    exp[n] = 0;
    edit(j, z, e - z, exp);
}

/* one operand with its prefixes, calls and member accesses */
static void
operand(js_t *j)
{
    uint32_t start = j->l.ts, sole = 0, undefs = j->undefs;
    int      named = 0;   /* behind new, delete, ++ or --: a name has to stay one */

    if (++j->depth > MAX_DEPTH) fail(j);
    for (;;) {
        if (is(j, '!') || is(j, '~') || is(j, '+') || is(j, '-') || is(j, T_INC)
            || j->l.w == W_typeof || j->l.w == W_void || j->l.w == W_delete
            || (j->l.w == W_await && j->in_async))
        {
            if (is(j, T_INC) || j->l.w == W_delete) named = 1;
            next(j);
        } else if (take_word(j, W_new)) {
            named = 1;
            if (!is(j, '.')) continue;
            next(j);
            break;   /* new.target */
        } else {
            break;
        }
    }

    switch (j->l.t) {
    case T_NUM: number(j); next(j); break;
    case T_STR: case T_PRIV: next(j); break;
    case '`': template(j); break;
    case '/': case T_DIVA: regex(j); break;
    case '(':
        sole = parenthesis(j);
        if (j->undefs != undefs && (named || is(j, T_INC))) fail(j);   /* delete(undefined) */
        break;
    case '[': list(j, ']'); break;
    case '{': members(j, 0); break;
    case T_ID:
        name_or_arrow(j, named);
        break;
    case T_KW:
        switch (j->l.w) {
        case W_this: case W_null: case W_super: next(j); break;
        case W_true: case W_false: {
            lex_t at = j->l;

            next(j);
            if (value_ends(j) && !named) edit(j, at.ts, at.p - at.ts, at.w == W_true ? "!0" : "!1");
            break;
        }
        case W_function: function_expression(j, 0); break;
        case W_class: next(j); class(j, 0); break;
        case W_import:
            next(j);
            if (!is(j, '(') && !is(j, '.')) fail(j);
            break;
        default: fail(j);
        }
        break;
    default: fail(j);
    }

    while (!j->err && !j->arrow) {
        if (is(j, '.') || is(j, T_OPT)) {
            int opt = is(j, T_OPT);

            next(j);
            if (is(j, T_ID) || is(j, T_KW) || is(j, T_PRIV)) next(j);
            else if (!opt || !(is(j, '(') || is(j, '[') || is(j, '`'))) fail(j);
        } else if (is(j, '(')) {
            list(j, ')');
        } else if (is(j, '[')) {
            uint8_t noin = j->noin;

            j->noin = 0;
            next(j);
            expression(j);
            j->noin = noin;
            want(j, ']');
        } else if (is(j, '`')) {
            template(j);
        } else {
            if (is(j, T_INC) && !j->l.nl) next(j);
            break;
        }
    }
    /* with nothing in front of it and nothing behind it */
    j->sole = sole && sole == j->l.before && j->s[start] == '(' ? sole : 0;
    j->depth--;
}

static void
assign(js_t *j)
{
    int      n = 0;   /* operands */
    uint32_t undefs = j->undefs;

    if (++j->depth > MAX_DEPTH) fail(j);
    while (!j->err) {
        if (j->in_gen && take_word(j, W_yield)) {
            if (j->l.nl || is(j, ')') || is(j, ']') || is(j, '}') || is(j, ',') || is(j, ';')
                || is(j, ':') || is(j, T_EOF) || j->l.w == W_in || j->l.w == W_of) break;
            take(j, '*');
            continue;
        }
        operand(j);
        if (n++) j->sole = 0;
        if (j->arrow) { j->arrow = 0; break; }
        if (take(j, '?')) {
            uint8_t noin = j->noin;

            j->noin = 0;
            assign(j);
            j->noin = noin;
            want(j, ':');
            n++;
        } else if (is(j, T_BIN) || is(j, '*') || is(j, '+') || is(j, '-') || is(j, '/')
                   || is(j, T_ASSIGN) || is(j, T_DIVA)
                   || j->l.w == W_instanceof || (j->l.w == W_in && !j->noin)) {
            if (is(j, T_ASSIGN) && j->undefs != undefs) fail(j);
            next(j);
        } else {
            if (take(j, '=')) {
                if (j->undefs != undefs) fail(j);   /* a pattern that assigns to it */
                alone(j);
                j->sole = 0;
            }
            break;
        }
    }
    j->depth--;
}

/* a whole element, argument or value: brackets around all of it can go */
static void
alone(js_t *j)
{
    uint32_t open = j->l.ts;
    int      paren = is(j, '(');

    j->sole = 0;
    assign(j);
    if (!paren || !j->sole || j->noin) return;
    if (!is(j, ',') && !is(j, ')') && !is(j, ']') && !is(j, '}') && !is(j, ';')) return;
    edit_bracket(j, open);
    edit(j, j->sole - 1, 1, "");
}

static void
expression(js_t *j)
{
    do assign(j); while (take(j, ','));
}

/* ------------------------------------------------------------------ */
/* statements                                                          */

/* behind "var", "let" or "const" */
static void
declarations(js_t *j, int kind)
{
    do {
        binding(j, kind);
        initializer(j);
    } while (take(j, ','));
}

/* a whole statement; the same word again right behind it continues the list */
static void
declaration_statement(js_t *j, int kind, int word, int list_level)
{
    for (;;) {
        lex_t    at;
        uint32_t from;
        int      gap;

        declarations(j, kind);
        at = j->l;
        from = is(j, ';') ? j->l.ts : j->l.before;
        if (!j->syntax || j->err || !list_level || j->exporting) break;
        if (is(j, ';')) next(j);
        else if (!j->l.nl) break;
        gap = blank_before(j);
        if (j->l.w != word || !gap) { back(j, &at); break; }
        if (word == W_let ? !let(j) : (next(j), 0)) break;
        if (!blank_before(j)) { back(j, &at); break; }
        edit(j, from, j->l.ts - from, ",");
    }
    semicolon(j);
}

/* "let" starts a declaration here */
static int
let(js_t *j)
{
    lex_t at = j->l;
    int   yes;

    if (at.w != W_let) return 0;
    next(j);
    yes = is(j, T_ID) || is(j, '[') || is(j, '{');
    if (!yes) fail(j);   /* a variable of that name: too odd */
    return yes;
}

static void
function_statement(js_t *j, int async, int list_level)
{
    int gen;

    next(j);
    gen = take(j, '*');
    if (is(j, T_ID)) {
        int top = list_level && j->scopes[j->scope].var == j->scope;

        declare(j, top ? D_VAR : D_LEX, 0);
        /* in sloppy mode it is a variable of the function around it, too */
        if (!top && !j->err) j->names[j->l.name].pinned = 1;
        next(j);
    } else if (!j->exporting) {
        fail(j);
    }
    function(j, async, gen);
}

static void
parens(js_t *j)
{
    want(j, '(');
    expression(j);
    want(j, ')');
    join_lines(j);
}

static void
block(js_t *j)
{
    uint32_t old = push(j, S_BLOCK);

    body(j);
    j->scope = old;
}

/* the block behind an if, else or loop: around one plain statement it can go */
static void
branch(js_t *j)
{
    uint32_t old = push(j, S_BLOCK), open = j->l.ts, first;
    int      n = 0, blank;

    want(j, '{');
    first = j->l.ts;
    blank = blank_before(j);
    while (!j->err && !is(j, '}')) {
        if (is(j, T_EOF)) { fail(j); return; }
        list_item(j);
        if (!j->simple) n++;
        n++;
    }
    want(j, '}');
    j->scope = old;
    if (n == 1) {
        if (blank) edit(j, open, first - open, id_byte(j->s[open - 1]) && id_byte(j->s[first]) ? " " : "");
        else edit_bracket(j, open);
        edit(j, j->l.before - 1, 1, is(j, '}') || is(j, T_EOF) ? "" : ";");
    }
}

static void
for_statement(js_t *j)
{
    uint32_t old = push(j, S_BLOCK), undefs = j->undefs;

    next(j);
    if (j->l.w == W_await) next(j);
    want(j, '(');
    j->noin = 1;
    if (take_word(j, W_var)) declarations(j, D_VAR);
    else if (take_word(j, W_const) || let(j)) declarations(j, D_LEX);
    else if (!is(j, ';')) expression(j);
    j->noin = 0;
    if (j->l.w == W_in || j->l.w == W_of) {
        if (j->undefs != undefs) fail(j);
        next(j);
        expression(j);
    } else {
        want(j, ';');
        if (!is(j, ';')) expression(j);
        want(j, ';');
        if (!is(j, ')')) expression(j);
    }
    want(j, ')');
    join_lines(j);
    statement(j, 0);
    j->scope = old;
}

static void
try_statement(js_t *j)
{
    next(j);
    block(j);
    if (take_word(j, W_catch)) {
        uint32_t old = push(j, S_BLOCK);

        if (take(j, '(')) {
            int has_expr = 0, *outer = j->has_expr;

            j->has_expr = &has_expr;
            binding(j, D_LEX);
            j->has_expr = outer;
            want(j, ')');
            if (has_expr) push(j, S_CATCH);
        }
        body(j);
        j->scope = old;
    }
    if (take_word(j, W_finally)) block(j);
}

static void
switch_statement(js_t *j)
{
    uint32_t old;

    next(j);
    parens(j);
    old = push(j, S_BLOCK);
    want(j, '{');
    while (!j->err && !is(j, '}')) {
        if (take_word(j, W_case)) {
            expression(j);
            want(j, ':');
        } else if (take_word(j, W_default)) {
            want(j, ':');
        } else {
            list_item(j);
        }
    }
    want(j, '}');
    j->scope = old;
}

/* imported and exported names stay, with everything that shares them */
static void
pin_until(js_t *j, int end)
{
    while (!j->err && !is(j, end)) {
        if (is(j, T_EOF)) fail(j);
        if (is(j, T_ID)) j->names[j->l.name].pinned = 1;
        next(j);
    }
    next(j);
}

static void
statement(js_t *j, int list_level)
{
    if (++j->depth > MAX_DEPTH) fail(j);
again:
    switch (j->l.w) {
    case W_NONE: break;
    case W_const: next(j); declaration_statement(j, D_LEX, W_const, list_level); goto done;
    case W_let: if (let(j)) declaration_statement(j, D_LEX, W_let, list_level); goto done;
    case W_var: next(j); declaration_statement(j, D_VAR, W_var, list_level); goto simple;
    case W_function: function_statement(j, 0, list_level); goto done;
    case W_class: next(j); class(j, 1); goto done;
    case W_if:
        next(j);
        parens(j);
        statement(j, 0);
        if (!take_word(j, W_else)) goto done;
        list_level = 0;
        goto again;
    case W_for: for_statement(j); goto done;
    case W_while: next(j); parens(j); list_level = 0; goto again;
    case W_do:
        next(j);
        statement(j, 0);
        if (!take_word(j, W_while)) fail(j);
        parens(j);
        if (!take(j, ';') && !is(j, '}') && !is(j, T_EOF)) edit(j, j->l.before, 0, ";");
        goto done;
    case W_return: case W_throw:
        next(j);
        if (!is(j, ';') && !is(j, '}') && !is(j, T_EOF) && !j->l.nl) expression(j);
        semicolon(j);
        goto simple;
    case W_break: case W_continue:
        next(j);
        if (is(j, T_ID) && !j->l.nl) next(j);
        semicolon(j);
        goto simple;
    case W_debugger: next(j); semicolon(j); goto done;
    case W_try: try_statement(j); goto done;
    case W_switch: switch_statement(j); goto done;
    case W_import: {
        lex_t at = j->l;

        next(j);
        if (is(j, '(') || is(j, '.')) {
            back(j, &at);
            break;
        }
        if (!j->module) fail(j);
        pin_until(j, T_STR);
        semicolon(j);
        goto done;
    }
    case W_export:
        if (!j->module) fail(j);
        next(j);
        if (is(j, '{') || is(j, '*')) {
            /* up to the end of the line or the ";": names, "from" and a string */
            while (!j->err && !is(j, ';') && !is(j, T_EOF)) {
                int last = is(j, '}') || is(j, T_STR);

                if (is(j, T_ID)) j->names[j->l.name].pinned = 1;
                next(j);
                if (last && !(j->l.t == T_ID && j->names[j->l.name].len == 4
                              && !memcmp(j->names[j->l.name].s, "from", 4))) break;
            }
            semicolon(j);
            goto done;
        }
        j->exporting = 1;
        if (take_word(j, W_default)) {
            lex_t at = j->l;
            int   async = take_word(j, W_async) && !j->l.nl;

            if (j->l.w == W_function) {
                function_statement(j, async, 1);
            } else {
                back(j, &at);
                if (take_word(j, W_class)) {
                    class(j, 1);
                } else {
                    j->exporting = 0;
                    assign(j);
                    semicolon(j);
                }
            }
        } else {
            statement(j, 1);
        }
        j->exporting = 0;
        goto done;
    default: break;
    }

    if (is(j, '{')) {
        if (list_level) block(j); else branch(j);
        goto done;
    }
    if (is(j, ';')) {
        uint32_t at = j->l.ts;

        next(j);
        /* a string behind it must not become a directive */
        if (list_level && !is(j, T_STR)) edit(j, at, 1, "");
        goto done;
    }
    if (is(j, T_ID)) {
        lex_t at = j->l;

        next(j);
        if (take(j, ':')) { list_level = 0; goto again; }
        if (at.w == W_async && j->l.w == W_function && !j->l.nl) {
            function_statement(j, 1, list_level);
            goto done;
        }
        back(j, &at);
    }
    expression(j);
    semicolon(j);
simple:
    j->depth--;
    j->simple = 1;
    return;
done:
    j->depth--;
    j->simple = 0;
}

/* ------------------------------------------------------------------ */
/* who is who                                                          */

typedef struct { pair_t *a; uint32_t n, size; } map_t;

static uint32_t
map_slot(js_t *j, const map_t *m, uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9e3779b1u ^ b * 0x85ebca77u;

    for (h ^= h >> 15; ; h++, spend(j, 1)) {
        const pair_t *x = &m->a[h & (m->size - 1)];

        /* without a budget any place will do: nobody uses it then */
        if (j->err || !x->v || (x->a == a && x->b == b)) return h & (m->size - 1);
    }
}

/* the value of (a, b), or NONE */
static uint32_t
map_get(js_t *j, const map_t *m, uint32_t a, uint32_t b)
{
    uint32_t i = m->size ? map_slot(j, m, a, b) : 0;

    return m->size && !j->err ? m->a[i].v - 1 : NONE;
}

/* a table for n pairs; it grows by itself if there are more */
static void
map_init(js_t *j, map_t *m, uint32_t n)
{
    uint32_t size = 16;

    if (j->err) return;
    while (size < n * 2) size *= 2;
    m->a = calloc(size, sizeof(*m->a));
    if (m->a) m->size = size; else fail(j);
}

/* 1 if (a, b) is new */
static int
map_add(js_t *j, map_t *m, uint32_t a, uint32_t b, uint32_t v)
{
    uint32_t i;

    if (j->err) return 0;
    if (m->n * 2 >= m->size) {
        map_t big;

        big.n = m->n;
        big.size = m->size ? m->size * 2 : 64;
        big.a = calloc(big.size, sizeof(*big.a));
        if (!big.a) { fail(j); return 0; }
        for (i = 0; i < m->size && !j->err; i++)
            if (m->a[i].v) big.a[map_slot(j, &big, m->a[i].a, m->a[i].b)] = m->a[i];
        free(m->a);
        *m = big;
    }
    i = map_slot(j, m, a, b);
    if (j->err || m->a[i].v) return 0;
    m->a[i].a = a; m->a[i].b = b; m->a[i].v = v + 1;
    m->n++;
    return 1;
}

static uint32_t
pack(const uint8_t *s, uint32_t len)
{
    uint32_t v = 0;

    if (len > 4) return 0;
    while (len--) v = v << 8 | s[len];
    return v;
}

static uint32_t
new_symbol(js_t *j, uint32_t name, uint32_t scope)
{
    sym_t *y;

    if (!ROOM(j, syms)) return NONE;
    y = &j->syms[j->nsyms];
    y->name = name;
    y->scope = scope;
    y->next = NONE;
    y->uses = 0;
    y->renamed = y->fname = 0;
    y->fin = pack(j->names[name].s, j->names[name].len);
    return j->nsyms++;
}

/* finds the declaration of every name, and what each scope takes from outside */
static void
resolve(js_t *j, map_t *decl, map_t *seen)
{
    uint32_t i, k, y;

    map_init(j, decl, j->ndecls);
    map_init(j, seen, j->nuses < 32768 ? j->nuses : 32768);
    for (i = 0; i < j->ndecls && !j->err; i++) {
        decl_t *d = &j->decls[i];

        if (map_get(j, decl, d->scope, d->name) != NONE) continue;
        y = new_symbol(j, d->name, d->scope);
        if (j->err) return;
        map_add(j, decl, d->scope, d->name, y);
        j->syms[y].fname = d->fname;
        j->syms[y].next = j->scopes[d->scope].syms;
        j->scopes[d->scope].syms = y;
        j->scopes[d->scope].names |= NAME_BIT(d->name);
    }
    for (i = 0; i < j->ndecls && !j->err; i++) {
        decl_t *d = &j->decls[i];

        /* a parameter and a "var" next to a default value are two variables with
           one name; with "let" or "const" that is an error, and has to stay one */
        if (j->scopes[d->scope].kind >= S_BODY
            && map_get(j, decl, j->scopes[d->scope].parent, d->name) != NONE) j->names[d->name].pinned = 1;
        if (!d->var) continue;
        /* "catch (e) { var e }" are two variables, too */
        for (k = d->from; k != d->scope && !j->err; k = j->scopes[k].parent, spend(j, 1))
            if (map_get(j, decl, k, d->name) != NONE) j->names[d->name].pinned = 1;
    }
    for (i = 0; i < j->nuses && !j->err; i++) {
        use_t *u = &j->uses[i];

        for (k = u->scope; k != NONE && !j->err; k = j->scopes[k].parent, spend(j, 1)) {
            if (!(j->scopes[k].names & NAME_BIT(u->name))) continue;   /* most of the time */
            u->sym = map_get(j, decl, k, u->name);
            if (u->sym != NONE) break;
        }
        if (u->sym == NONE) {
            u->sym = j->names[u->name].sym;
            if (u->sym == NONE) u->sym = j->names[u->name].sym = new_symbol(j, u->name, NONE);
            if (j->err) return;
        }
        j->syms[u->sym].uses++;
        for (k = u->scope; k != j->syms[u->sym].scope; k = j->scopes[k].parent) {
            /* these take the most memory */
            if (j->nlinks > j->n / 2 + 1000) fail(j);
            if (j->err || !map_add(j, seen, k, u->sym, 0)) break;
            if (!ROOM(j, links)) return;
            j->links[j->nlinks].sym = u->sym;
            j->links[j->nlinks].next = j->scopes[k].through;
            j->scopes[k].through = j->nlinks++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* new names                                                           */

/* the k-th name: "e", "t", ... "ee", "te", ... Letters that are frequent in
   any text come first, the rest as other minifiers have it */
static uint32_t
candidate(uint32_t k)
{
    static const char C[] = "etanbcdfghijklmopqrsuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
    uint32_t v = (uint8_t) C[k % 53];
    int      shift = 8;

    for (k /= 53; k; k = (k - 1) / 63, shift += 8) {
        if (shift > 24) return 0;
        v |= (uint32_t) (uint8_t) C[(k - 1) % 63] << shift;
    }
    return v;
}

static void
assign_names(js_t *j, map_t *taken)
{
    uint32_t *r = malloc((j->nsyms + 1) * sizeof(*r));
    uint32_t i, k, s, y;

    if (!r) { fail(j); return; }
    /* pinned names and words are out of reach everywhere */
    for (i = 1; i < j->nnames; i++)
        if ((i < W_COUNT || j->names[i].pinned) && j->names[i].len <= 4)
            map_add(j, taken, NONE, pack(j->names[i].s, j->names[i].len), 0);

    /* a scope comes after the one around it */
    for (s = 0; s < j->nscopes && !j->err; s++) {
        uint32_t n = 0;

        for (k = j->scopes[s].through; k != NONE; k = j->links[k].next)
            map_add(j, taken, s, j->syms[j->links[k].sym].fin, 0);
        /* the body must not declare the parameters again */
        if (j->scopes[s].kind >= S_BODY)
            for (y = j->scopes[j->scopes[s].parent].syms; y != NONE; y = j->syms[y].next)
                map_add(j, taken, s, j->syms[y].fin, 0);
        for (y = j->scopes[s].syms; y != NONE; y = j->syms[y].next) {
            if ((s == 0 && !j->module) || j->names[j->syms[y].name].pinned) {
                map_add(j, taken, s, j->syms[y].fin, 0);
                continue;
            }
            /* nobody calls the function by this name */
            if (j->syms[y].fname && j->syms[y].uses == 1) {
                j->syms[y].renamed = 1;
                j->syms[y].fin = 0;
                continue;
            }
            r[n++] = y;
        }
        /* r[] runs backwards. In the order of the source "function(e,t,n)"
           comes up again and again */
        for (i = n, k = 0; i-- > 0 && !j->err; ) {
            uint32_t c;

            do {
                spend(j, 1);
                c = j->err ? 0 : candidate(k++);
                if (!c) { fail(j); break; }
            } while (map_get(j, taken, NONE, c) != NONE || map_get(j, taken, s, c) != NONE);
            j->syms[r[i]].renamed = c != j->syms[r[i]].fin;
            j->syms[r[i]].fin = c;
        }
    }
    free(r);
}

static int
edit_cmp(const void *a, const void *b)
{
    const edit_t *x = a, *y = b;

    if (x->pos != y->pos) return x->pos < y->pos ? -1 : 1;
    return (x->del > y->del) - (x->del < y->del);
}

/* what a use of a variable turns into; 0 if it stays */
static int
use_edit(const js_t *j, const use_t *u, edit_t *e)
{
    uint32_t fin = j->syms[u->sym].fin, len = j->names[u->name].len;

    e->pos = u->pos;
    e->del = len;
    e->n = 0;
    if (u->undef && j->syms[u->sym].scope == NONE) {
        memcpy(e->ins, "void 0", e->n = 6);
        return 1;
    }
    if (!j->syms[u->sym].renamed) return 0;
    if (u->shorthand) {
        e->pos += len;
        e->del = 0;
        e->ins[e->n++] = ':';
    }
    for (; fin; fin >>= 8) e->ins[e->n++] = (char) fin;
    return 1;
}

static uint8_t *
write_out(js_t *j, size_t *out_n)
{
    uint8_t *b, *o;
    uint32_t i, k, from = 0;
    size_t   n = j->n;
    edit_t   u;
    int      have;

    /* the names come in the order of the source, only the others need sorting */
    if (j->nedits) qsort(j->edits, j->nedits, sizeof(*j->edits), edit_cmp);
    for (i = 0; i < j->nedits; i++) n = n - j->edits[i].del + j->edits[i].n;
    for (k = 0; k < j->nuses; k++)
        if (use_edit(j, &j->uses[k], &u)) n = n - u.del + u.n;
    if (n >= j->n || !(b = malloc(n + 1))) return NULL;
    for (o = b, i = k = 0, have = 0; ; ) {
        const edit_t *e;

        while (!have && k < j->nuses) have = use_edit(j, &j->uses[k++], &u);
        if (i < j->nedits && (!have || edit_cmp(&j->edits[i], &u) <= 0)) e = &j->edits[i++];
        else if (have) { e = &u; have = 0; }
        else break;
        if (e->pos < from) { free(b); return NULL; }   /* cannot happen */
        memcpy(o, j->s + from, e->pos - from);
        o += e->pos - from;
        memcpy(o, e->ins, e->n);
        o += e->n;
        from = e->pos + e->del;
    }
    memcpy(o, j->s + from, j->n - from);
    *out_n = n;
    return b;
}

uint8_t *
flick_js_rewrite(const uint8_t *s, size_t n, int what, size_t *out_n)
{
    js_t     j;
    map_t    decl, seen, taken;
    uint8_t *out = NULL;

    if (n > 0x7fffffff) return NULL;
    memset(&j, 0, sizeof(j));
    memset(&decl, 0, sizeof(decl));
    memset(&seen, 0, sizeof(seen));
    memset(&taken, 0, sizeof(taken));
    j.s = s;
    j.n = (uint32_t) n;
    j.module = (what & FLICK_JS_MODULE) != 0;
    j.syntax = (what & FLICK_JS_SYNTAX) != 0;
    j.in_async = j.module;
    words_init(&j);
    push(&j, S_FUNC);
    if (!j.err) {
        j.scopes[0].parent = NONE;
        next(&j);
        statements(&j, T_EOF);
    }
    if (!j.err) resolve(&j, &decl, &seen);
    if (!j.err && (what & FLICK_JS_RENAME)) assign_names(&j, &taken);
    if (!j.err) out = write_out(&j, out_n);
    free(decl.a); free(seen.a); free(taken.a);
    free(j.names); free(j.scopes); free(j.decls); free(j.uses); free(j.syms); free(j.links); free(j.edits); free(j.ntab);
    return out;
}
