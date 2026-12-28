/*
 * flick - streaming HTML flickschusterei core. See flick.h for the contract.
 *
 * Design in one paragraph: a hand-written HTML tokenizer that mirrors the
 * WHATWG tokenizer states closely enough to find token boundaries exactly,
 * plus three tiny streaming lexers (CSS, JS, JSON) for raw-text elements.
 * Text, comments and raw text are processed byte-stream style with a few
 * bytes of state. Tags need to be seen whole; a tag split across two input
 * chunks is parked in the carry buffer. A script is collected only for
 * js_rename and js_syntax. No transformation adds bytes, which is what makes
 * the flick_bound() contract hold.
 */
#include "flick.h"
#include "flick_dsp.h"
#include "flick_js.h"

#include <stdlib.h>
#include <string.h>

/*
 * Where the time goes is known (see the page table in docs/development.md):
 * short tags, short names, short values. The path they take is laid out in
 * one piece, and what is rare on real pages sits in functions of its own. A
 * profile-guided build does the same; this gets most of it from any compiler.
 */
#if defined(__GNUC__)
#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))
#define NOINLINE    static __attribute__((noinline))
#else
#define LIKELY(x)   (x)
#define UNLIKELY(x) (x)
#define INLINE      static
#define COLD        static
#define NOINLINE    static
#endif

/* ------------------------------------------------------------------ */
/* character tables                                                   */

#define T_WS      0x01  /* HTML whitespace */
#define T_NAMEEND 0x02  /* ends a tag name: ws / > */
#define T_ATTREND 0x04  /* ends an attribute name: ws / > = */
#define T_UNSAFE  0x08  /* not allowed in an unquoted attribute value */
#define T_ALPHA   0x10
#define T_TXTSTOP 0x20  /* ws or '<' */
#define T_CSSID   0x40  /* CSS identifier-ish char */
#define T_DIGIT   0x80

static uint8_t T[256];
static uint8_t LOW[256];

/* JS character classes */
enum { J_PUNCT, J_WORD, J_WS, J_NL, J_UNI };
static uint8_t JC[256];
static uint8_t JNEXT[256]; /* a newline before this char never triggers ASI */

static int g_init;
static unsigned g_cpu;
static flick_set CLS_ATTR;
static flick_set SET_DQ, SET_SQ, SET_TPL, SET_JSON, SET_QUOTES, SET_TEXT; /* these end a run inside a string */
static flick_set SET_CSS;    /* what css_feed() has to look at one by one */

/* what an attribute value contains, found in one pass (flick_dsp.attr_span) */
#define C_AMP    0x01u
#define C_DQ     0x02u
#define C_SQ     0x04u
#define C_UNSAFE 0xfeu /* quotes, whitespace, = < > ` : needs quoting */
#define C_WS     0x18u
#define C_LT     0x20u /* < = > */
#define C_ENDS   0x98u /* whitespace and > : what really ends an unquoted value */

static void kw_tables_init(void);
static void fmt_keys_init(void);
static void css_tables_init(void);

int
flick_attr_classes(flick_set *set)
{
    /* one bit per row of the ASCII table, plus one each for & " ' */
    static const uint8_t bits[] = {
        C_AMP, C_DQ, C_SQ, 0x08, 0x10, 0x10, 0x10, 0x10, 0x20, 0x20, 0x80, 0x40
    };

    return flick_classes_init(set, "&\"' \t\n\f\r<=>`", bits);
}

void
flick_global_init(void)
{
    int c;
    const char *p;

    if (g_init) return;
    for (c = 0; c < 256; c++) {
        uint8_t t = 0;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f')
            t |= T_WS | T_NAMEEND | T_ATTREND | T_UNSAFE | T_TXTSTOP;
        if (c == '/' || c == '>') t |= T_NAMEEND | T_ATTREND;
        if (c == '=') t |= T_ATTREND;
        if (c == '"' || c == '\'' || c == '=' || c == '<' || c == '>' || c == '`')
            t |= T_UNSAFE;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) t |= T_ALPHA | T_CSSID;
        if (c >= '0' && c <= '9') t |= T_DIGIT | T_CSSID;
        if (c == '_' || c == '-' || c >= 0x80) t |= T_CSSID;
        if (c == '<') t |= T_TXTSTOP;
        T[c] = t;
        LOW[c] = (uint8_t) ((c >= 'A' && c <= 'Z') ? c + 32 : c);

        if ((t & (T_ALPHA | T_DIGIT)) || c == '_' || c == '$' || c == '\\'
            || c == '#' || c == '@' || c >= 0x80)
            JC[c] = J_WORD;
        else if (c == ' ' || c == '\t' || c == '\v' || c == '\f')
            JC[c] = J_WS;
        else if (c == '\n' || c == '\r')
            JC[c] = J_NL;
        else
            JC[c] = J_PUNCT;
        /* lead bytes of the whitespace outside ASCII, see JS_UNI2 */
        if (c == 0xc2 || (c >= 0xe1 && c <= 0xe3) || c == 0xef) JC[c] = J_UNI;
    }
    for (p = ".,)]=?:%&|^>"; *p; p++) JNEXT[(uint8_t) *p] = 1;
    kw_tables_init();
    css_tables_init();
    flick_set_init(&SET_DQ, "\"\\\n\r\f");
    flick_set_init(&SET_SQ, "'\\\n\r\f");
    flick_set_init(&SET_TPL, "`\\$");
    flick_set_init(&SET_QUOTES, "\"'\\");
    flick_set_init(&SET_TEXT, "<&");
    flick_set_init(&SET_JSON, "\"\\");
    flick_set_init(&SET_CSS, " \t\n\r\f/;\"'\\(");
    flick_attr_classes(&CLS_ATTR);
    fmt_keys_init();
    g_cpu = flick_cpu_detect();
    flick_dsp_init(g_cpu);
    g_init = 1;
}

unsigned
flick_cpu(void)
{
    flick_global_init();
    return g_cpu;
}

unsigned
flick_set_cpu(unsigned flags)
{
    flick_global_init();
    g_cpu = flags & flick_cpu_detect();
    flick_dsp_init(g_cpu);
    return g_cpu;
}

/* the features that change tags; without one of them tags are copied as they are */
#define TAG_FEATURES (FLICK_F_ATTR_QUOTES | FLICK_F_ATTR_EMPTY | FLICK_F_ATTR_BOOL | FLICK_F_ATTR_DEFAULT \
    | FLICK_F_ATTR_CLASS | FLICK_F_ATTR_CSS | FLICK_F_ATTR_JS | FLICK_F_SELF_CLOSE | FLICK_F_END_TAGS \
    | FLICK_F_START_TAGS | FLICK_F_SORT_ATTRS | FLICK_F_SORT_CLASS | FLICK_F_LOWERCASE | FLICK_F_ATTR_ENTITIES \
    | FLICK_F_ENTITIES | FLICK_F_LENIENT | FLICK_F_SVG_PATH | FLICK_F_SVG_XMLNS | FLICK_F_SVG_CLOSE)

#define ISWS(c)    (T[(uint8_t) (c)] & T_WS)
#define ISALPHA(c) (T[(uint8_t) (c)] & T_ALPHA)
#define ISHEX(c)   ((T[(uint8_t) (c)] & T_DIGIT) || (LOW[(uint8_t) (c)] >= 'a' && LOW[(uint8_t) (c)] <= 'f'))

/*
 * Copy a span of known length. Most are short, so 16 bytes go out blindly
 * where that much input is left, and 17 to 32 as two halves that overlap;
 * FLICK_SLACK pays for what is written past n.
 * in_end is the end of the input v points into.
 */
INLINE uint8_t *
put(uint8_t *o, const uint8_t *v, size_t n, const uint8_t *in_end)
{
    if (LIKELY(n <= 16 && (size_t) (in_end - v) >= 16)) {
        memcpy(o, v, 16);
    } else if (n > 16 && n <= 32) {
        memcpy(o, v, 16);
        memcpy(o + n - 16, v + n - 16, 16);
    } else {
        memcpy(o, v, n);
    }
    return o + n;
}

/*
 * copy_until() for the lexers, which may run in place with the output a few
 * bytes behind the input. A whole block stored there would run over input that
 * is still to be read, so that case goes byte by byte.
 */
INLINE size_t
span_copy(uint8_t *dst, const uint8_t *src, size_t n, const flick_set *set)
{
    if ((uintptr_t) src - (uintptr_t) dst - 1 < 32) return flick_copy_until_c(dst, src, n, set);
    return flick_dsp.copy_until(dst, src, n, set);
}

/* ------------------------------------------------------------------ */
/* names as numbers                                                    */

/* a name of up to 16 bytes in two words, first byte lowest, padded with 0 */
typedef struct { uint64_t k0, k1; } name16;

INLINE uint64_t
load64(const uint8_t *p)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint64_t x;

    memcpy(&x, p, 8);
    return x;
#else
    uint64_t x = 0;
    int      i;

    for (i = 8; i-- > 0; ) x = x << 8 | p[i];
    return x;
#endif
}

INLINE void
store64(uint8_t *p, uint64_t x)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    memcpy(p, &x, 8);
#else
    int i;

    for (i = 0; i < 8; i++) p[i] = (uint8_t) (x >> (8 * i));
#endif
}

/* A-Z to a-z in all eight bytes, everything else unchanged */
INLINE uint64_t
lower64(uint64_t x)
{
    const uint64_t ones = 0x0101010101010101ull;
    uint64_t       low7 = x & (0x7f * ones);
    uint64_t       ge_a = low7 + ((0x80 - 'A') * ones);
    uint64_t       gt_z = low7 + ((0x7f - 'Z') * ones);

    return x | (((ge_a ^ gt_z) & ~x & (0x80 * ones)) >> 2);
}

/* name_load() where the input ends too soon to load two words */
COLD name16
name_load_tail(const uint8_t *p, size_t n)
{
    name16 r = { 0, 0 };
    size_t i;

    for (i = 0; i < n; i++)
        *(i < 8 ? &r.k0 : &r.k1) |= (uint64_t) LOW[p[i]] << (8 * (i & 7));
    return r;
}

/* the first n bytes of p in lower case; all zero if there are more than 16 */
INLINE name16
name_load(const uint8_t *p, size_t n, const uint8_t *in_end)
{
    name16 r = { 0, 0 };

    if (UNLIKELY(n > 16)) return r;
    if (UNLIKELY((size_t) (in_end - p) < 16)) return name_load_tail(p, n);
    r.k0 = load64(p);
    if (LIKELY(n <= 8)) {
        if (n < 8) r.k0 &= ((uint64_t) 1 << (8 * n)) - 1;
    } else {
        r.k1 = load64(p + 8);
        if (n < 16) r.k1 &= ((uint64_t) 1 << (8 * (n - 8))) - 1;
        r.k1 = lower64(r.k1);
    }
    r.k0 = lower64(r.k0);
    return r;
}

/* write a name of n <= 16 bytes; touches 16 bytes */
INLINE uint8_t *
name_put(uint8_t *o, name16 k, size_t n)
{
    store64(o, k.k0);
    store64(o + 8, k.k1);
    return o + n;
}

/* the same for a name of any length, k being what name_load() made of it */
INLINE uint8_t *
put_lower(uint8_t *o, const uint8_t *p, size_t n, name16 k)
{
    if (n <= 16) return name_put(o, k, n);
    while (n--) *o++ = LOW[*p++];
    return o;
}

/* ------------------------------------------------------------------ */
/* element table (sorted by name, binary searched)                    */

#define EF_VOID    0x0001
#define EF_BLOCK   0x0002  /* whitespace next to its tags is not rendered */
#define EF_TRANSP  0x0004  /* not rendered itself: keeps the boundary state */
#define EF_PRE     0x0008
#define EF_RAW     0x0010
#define EF_PCLOSE  0x0020  /* </p> may be omitted before this start tag */
#define EF_IMPL    0x0040  /* its end tag generates implied end tags */
#define EF_HEAD    0x0080  /* blocks <body> omission */
#define EF_FOREIGN 0x0100
#define EF_OMIT    0x0200  /* end tag is optional */
/* for the lenient end-tag rule, see pend_resolve() */
#define EF_ORD     0x0400  /* ordinary element: neither special nor formatting */
#define EF_LPOP    0x0800  /* its end tag pops everything down to its element */
#define EF_LDROP   0x1000  /* special, but its end tag may be left to an EF_LPOP one */

#define B  EF_BLOCK
#define BP (EF_BLOCK | EF_PCLOSE | EF_IMPL)
#define BI (EF_BLOCK | EF_IMPL)
#define V  EF_VOID
#define O  EF_ORD
#define LC EF_LPOP
#define LD (EF_LPOP | EF_LDROP)

#define ELEMENTS(X) \
    X(a, 0) \
    X(abbr, O) \
    X(address, BP | LD) \
    X(applet, EF_IMPL) \
    X(area, V) \
    X(article, BP | LD) \
    X(aside, BP | LD) \
    X(audio, O) \
    X(base, V | B | EF_TRANSP | EF_HEAD) \
    X(basefont, V | EF_HEAD) \
    X(bdi, O) \
    X(bdo, O) \
    X(bgsound, V | EF_HEAD) \
    X(blockquote, BP | LD) \
    X(body, BI | EF_OMIT) \
    X(br, V | B) \
    X(button, EF_IMPL | LC) \
    X(canvas, O) \
    X(caption, BI | EF_OMIT) \
    X(center, BP | LD) \
    X(cite, O) \
    X(col, V | B) \
    X(colgroup, B | EF_OMIT) \
    X(data, O) \
    X(datalist, 0) \
    X(dd, BI | EF_OMIT | LD) \
    X(del, O) \
    X(details, BP | LD) \
    X(dfn, O) \
    X(dialog, BP | LD) \
    X(dir, BP | LD) \
    X(div, BP | LD) \
    X(dl, BP | LD) \
    X(dt, BI | EF_OMIT | LD) \
    X(embed, V) \
    X(fieldset, BP | LD) \
    X(figcaption, BP | LD) \
    X(figure, BP | LD) \
    X(footer, BP | LD) \
    X(foreignobject, 0) \
    X(form, BP) \
    X(h1, BP | LD) \
    X(h2, BP | LD) \
    X(h3, BP | LD) \
    X(h4, BP | LD) \
    X(h5, BP | LD) \
    X(h6, BP | LD) \
    X(head, B | EF_HEAD | EF_OMIT) \
    X(header, BP | LD) \
    X(hgroup, BP | LD) \
    X(hr, V | B | EF_PCLOSE) \
    X(html, BI | EF_HEAD | EF_OMIT) \
    X(iframe, EF_RAW) \
    X(img, V) \
    X(input, V) \
    X(ins, O) \
    X(kbd, O) \
    X(keygen, V) \
    X(label, O) \
    X(legend, B) \
    X(li, BI | EF_OMIT | LD) \
    X(link, V | EF_TRANSP | EF_HEAD) \
    X(listing, BI | EF_PRE | LD) \
    X(main, BP | LD) \
    X(mark, O) \
    X(marquee, EF_IMPL) \
    X(math, EF_FOREIGN) \
    X(menu, BP | LD) \
    X(meta, V | EF_TRANSP | EF_HEAD) \
    X(nav, BP | LD) \
    X(noembed, EF_RAW) \
    X(noframes, EF_RAW | EF_HEAD) \
    X(noscript, EF_HEAD) \
    X(object, EF_IMPL) \
    X(ol, BP | LC) \
    X(optgroup, B | EF_OMIT) \
    X(option, B | EF_OMIT) \
    X(output, O) \
    X(p, B | EF_PCLOSE | EF_OMIT | LD) \
    X(param, V) \
    X(picture, O) \
    X(plaintext, EF_RAW | B) \
    X(pre, BP | EF_PRE | LD) \
    X(q, O) \
    X(rp, EF_OMIT) \
    X(rt, EF_OMIT) \
    X(ruby, 0) \
    X(samp, O) \
    X(script, EF_RAW | EF_TRANSP | EF_HEAD) \
    X(search, BP | LD) \
    X(section, BP | LD) \
    X(select, 0) \
    X(source, V) \
    X(span, O) \
    X(style, EF_RAW | EF_TRANSP | EF_HEAD) \
    X(sub, O) \
    X(summary, BI | LD) \
    X(sup, O) \
    X(svg, EF_FOREIGN) \
    X(table, BP) \
    X(tbody, BI | EF_OMIT) \
    X(td, BI | EF_OMIT | LC) \
    X(template, EF_TRANSP | EF_HEAD | EF_IMPL) \
    X(textarea, EF_RAW) \
    X(tfoot, BI | EF_OMIT) \
    X(th, BI | EF_OMIT | LC) \
    X(thead, BI | EF_OMIT) \
    X(time, O) \
    X(title, EF_RAW | B | EF_TRANSP | EF_HEAD) \
    X(tr, BI | EF_OMIT) \
    X(track, V) \
    X(ul, BP | LC) \
    X(var, O) \
    X(video, O) \
    X(wbr, V) \
    X(xmp, EF_RAW | B)

enum {
    E_none = 0,
#define X(n, f) E_##n,
    ELEMENTS(X)
#undef X
    E_count
};

typedef char flick_ids_fit_a_set[E_count <= 128 ? 1 : -1];

typedef struct {
    const char *name;
    uint8_t     len;
    uint16_t    fl;
} el_t;

static const el_t EL[E_count] = {
    { "", 0, 0 },
#define X(n, f) { #n, sizeof(#n) - 1, (uint16_t) (f) },
    ELEMENTS(X)
#undef X
};

#undef B
#undef BP
#undef BI
#undef V

/*
 * Short lower-case names (elements, special attributes) are found through a
 * small open-addressing hash over the name packed into two 64-bit words.
 */
typedef struct {
    name16  k;
    uint8_t val; /* 0: empty slot */
} kw_ent;

#define KW_EL_BITS   9
#define KW_ATTR_BITS 7

static kw_ent KW_EL[1 << KW_EL_BITS];
static name16 EL_KEY[E_count];
static kw_ent KW_ATTR[1 << KW_ATTR_BITS];
#define KW_SVG_BITS  7
static kw_ent KW_SVG[1 << KW_SVG_BITS];

static unsigned
kw_hash(name16 k, int bits)
{
    return (unsigned) (((k.k0 ^ (k.k1 * 0xff51afd7ed558ccdull)) * 0x9e3779b97f4a7c15ull)
                       >> (64 - bits));
}

static void
kw_add(kw_ent *tab, int bits, const char *name, int val)
{
    size_t   n = strlen(name);
    name16   k = name_load((const uint8_t *) name, n, (const uint8_t *) name + n);
    unsigned h = kw_hash(k, bits);

    while (tab[h].val) h = (h + 1) & ((1u << bits) - 1);
    tab[h].k = k;
    tab[h].val = (uint8_t) val;
}

INLINE int
kw_find(const kw_ent *tab, int bits, name16 k)
{
    unsigned h = kw_hash(k, bits);

    for (;;) {
        const kw_ent *e = &tab[h];

        if (!e->val) return 0;
        if (e->k.k0 == k.k0 && e->k.k1 == k.k1) return e->val;
        h = (h + 1) & ((1u << bits) - 1);
    }
}

static int
el_lookup(name16 k)
{
    return kw_find(KW_EL, KW_EL_BITS, k);
}

/* what the open element stack holds: the id, or a hash of an unknown name */
static uint16_t
name_key(int id, name16 k)
{
    return (uint16_t) (id ? (unsigned) id : 0x8000u | kw_hash(k, 15));
}

/* the keys of the formatting elements, which the parser keeps a list of */
static uint16_t FMT_KEYS[14];

static void
fmt_keys_init(void)
{
    static const char *const names[14] = {
        "a", "b", "big", "code", "em", "font", "i", "nobr", "s", "small", "strike", "strong", "tt", "u"
    };
    unsigned i;

    for (i = 0; i < 14; i++) {
        uint8_t buf[32] = { 0 };
        size_t  n = strlen(names[i]);
        name16  k;

        memcpy(buf, names[i], n);
        k = name_load(buf, n, buf + sizeof(buf));
        FMT_KEYS[i] = name_key(el_lookup(k), k);
    }
}

/* ------------------------------------------------------------------ */
/* JS lexer: drops comments and whitespace, renames nothing            */

/*
 * "\u002F" in a string is "/" and nothing else. Serializers write it so that
 * no "</script" can come up in the data they embed, and use it for every
 * slash in there. It stays behind a '<', and behind "pt": "</script\u002F" and
 * "</noscript\u002F" would become end tags.
 *
 * "\u003C" is '<' in the same way. The tokenizer of HTML cares about a '<' in
 * a script only for what follows it: "</script", "</noscript", "<script" and
 * "<!--". So it stays in front of '!', "sc", "/sc" and "/no", and "\u002F"
 * behind it stays as above.
 *
 * While we do not know how an escape goes on, the first `held` bytes of it
 * wait here: up to six of the escape, then up to two that follow "\u003C".
 */
typedef struct {
    uint8_t held;
    uint8_t lt;     /* with five or more held: it is "\u003", not "\u002" */
    uint8_t low;    /* with six or more held: 'c', not 'C' */
    uint8_t la[2];  /* with seven or eight held: what follows the escape */
    uint8_t prev;   /* the last byte written inside the string */
    uint8_t prev2;  /* and the one before it */
    uint8_t on;     /* FLICK_F_JS_REWRITE */
} str_esc;

/* must "\u002F" stay? */
INLINE int
esc_stays(const str_esc *e)
{
    return e->prev == '<' || ((e->prev | 0x20) == 't' && (e->prev2 | 0x20) == 'p');
}

/*
 * How a '<' and the bytes behind it go together: 0 it must stay an escape,
 * 1 it may be written, 2 the next byte decides. n of the bytes are known.
 */
INLINE int
lt_fits(const uint8_t *q, unsigned n)
{
    unsigned a = q[0] | 0x20;

    if (q[0] == '!') return 0;
    if (q[0] == '/') {
        if (n < 2) return 2;
        a = q[1] | 0x20;
        if (a != 's' && a != 'n') return 1;
        if (n < 3) return 2;
        return (q[2] | 0x20) != (a == 's' ? 'c' : 'o');
    }
    if (a != 's') return 1;
    if (n < 2) return 2;
    return (q[1] | 0x20) != 'c';
}

/* n bytes that end at o were written */
INLINE void
esc_note(str_esc *e, const uint8_t *o, size_t n)
{
    if (n) {
        e->prev2 = n > 1 ? o[-2] : e->prev;
        e->prev = o[-1];
    }
}

/* what waited is written as it was; nothing happens if nothing did */
INLINE uint8_t *
esc_flush(str_esc *e, uint8_t *o)
{
    static const char start[] = "\\u00";
    unsigned          n = e->held;

    memcpy(o, start, n < 4 ? n : 4);
    if (n > 4) o[4] = e->lt ? '3' : '2';
    if (n > 5) o[5] = e->low ? 'c' : 'C';
    if (n > 6) { o[6] = e->la[0]; o[7] = e->la[1]; }
    e->held = 0;
    return o + n;
}

/* a '<' for the "\u003C" that waited, then what followed it */
INLINE uint8_t *
esc_lt(str_esc *e, uint8_t *o)
{
    unsigned n = e->held - 6u;

    *o++ = '<';
    memcpy(o, e->la, 2);
    o += n;
    esc_note(e, o, n + 1);
    e->held = 0;
    return o;
}

/* the string ends here: nothing more follows a "\u003C" that waited */
INLINE uint8_t *
esc_end(str_esc *e, uint8_t *o)
{
    return e->held >= 6 ? esc_lt(e, o) : esc_flush(e, o);
}

/* p is at a backslash, or behind what is held of an escape */
static const uint8_t *
esc_run(str_esc *e, const uint8_t *p, const uint8_t *end, uint8_t **po)
{
    uint8_t *o = *po;

    if (!e->held) {
        if (e->on && end - p >= 9 && !memcmp(p, "\\u00", 4)) {
            uint8_t c = 0;

            if (p[4] == '2' && (p[5] | 0x20) == 'f' && !esc_stays(e)) c = '/';
            else if (p[4] == '3' && (p[5] | 0x20) == 'c' && lt_fits(p + 6, 3)) c = '<';
            if (c) {
                *o = e->prev = c;
                *po = o + 1;
                return p + 6;
            }
        }
        e->held = 1;
        p++;
    }
    while (p < end) {
        uint8_t c = *p;

        if (e->held == 1 && (c != 'u' || !e->on)) {
            /* some other escape: these two bytes belong together */
            o = esc_flush(e, o);
            *o++ = c;
            esc_note(e, o, 2);
            p++;
            break;
        }
        if (e->held >= 6) {
            /* c follows "\u003C"; it is taken only if it does not decide */
            unsigned n = e->held - 6u;
            uint8_t  q[3];
            int      fits;

            q[0] = e->la[0]; q[1] = e->la[1];
            q[n] = c;
            fits = lt_fits(q, n + 1);
            if (fits == 2) {
                e->la[n] = c;
                e->held++;
                p++;
                continue;
            }
            if (fits) {
                o = esc_lt(e, o);
            } else {
                o = esc_flush(e, o);
                e->prev = 'u';
            }
            break;
        }
        if (e->held == 4 && c == '3') {
            e->lt = 1;
        } else if (e->held == 4 && c == '2' && !esc_stays(e)) {
            e->lt = 0;
        } else if (e->held == 5 && e->lt && (c | 0x20) == 'c') {
            e->low = c == 'c';
        } else if (e->held == 5 && !e->lt && (c | 0x20) == 'f') {
            *o++ = e->prev = '/';
            e->held = 0;
            p++;
            break;
        } else if (e->held > 3 || c != (uint8_t) "\\u00"[e->held]) {
            /* not one of the two: what is written of it is no '<' and no "pt" */
            o = esc_flush(e, o);
            e->prev = 'u';
            break;
        }
        p++;
        e->held++;
    }
    *po = o;
    return p;
}

enum {
    JS_CODE, JS_VERBATIM, JS_SLASH, JS_DOT,
    JS_UNI2, JS_UNI3,
    JS_LC, JS_LC_E2, JS_LC_E280,
    JS_BC_START, JS_BC, JS_BC_STAR, JS_BCK, JS_BCK_STAR,
    JS_KEY, JS_HOLD, JS_STR, JS_STR_ESC_CR,
    JS_TPL, JS_TPL_ESC, JS_TPL_DOLLAR,
    JS_RE, JS_RE_ESC, JS_RE_CLASS, JS_RE_CLASS_ESC
};

enum {
    JT_NONE, JT_OPEN, JT_WORD, JT_STR, JT_REGEX, JT_INCDEC,
    JT_CPAREN, JT_CPAREN_CTRL, JT_CBRACK, JT_CBRACE
};

#define JS_TPL_MAX 8
#define JS_HOLD_MAX 65536   /* longer strings keep the quotes they have */
#define JS_KEY_MAX 40   /* longer keys keep their quotes */

/* a string whose end is not there yet, without its opening quote */
typedef struct {
    uint8_t *b;
    size_t   len, cap;
    int      esc;      /* it ends in a backslash that belongs to the next byte */
} js_hold;

typedef struct {
    js_hold *hold;     /* NULL: the quotes of strings stay */
    uint8_t  st, last, prev, ws, ls, gap, hc, q, cnl, cu, keep_bang, uni;
    str_esc  esc;
    uint8_t  wlen, wdot;
    char     w[12];
    uint8_t  tdepth;
    uint16_t tbrace[JS_TPL_MAX];
    uint16_t pdepth;
    uint64_t paren;
    /*
     * One bit per open bracket, the innermost lowest. A brace has it set if it
     * opens an object literal or a pattern for sure, and not a block; round and
     * square brackets always have it, no statement starts in there.
     */
    uint64_t expr;
    uint8_t  keys, klen, kq;
    uint8_t  key[JS_KEY_MAX];
} jsmin;

static void
js_init(jsmin *j, uint32_t f)
{
    memset(j, 0, sizeof(*j));
    j->ls = 1;
    j->keep_bang = (f & FLICK_F_KEEP_BANG) != 0;
    j->keys = j->esc.on = (f & FLICK_F_JS_REWRITE) != 0;
}

static uint8_t *js_feed(jsmin *j, const uint8_t *p, const uint8_t *end, uint8_t *o);

/* room for n bytes in a buffer that grows; 0 if there is no memory */
static int
room(uint8_t **b, size_t *cap, size_t n)
{
    size_t   c = n < 512 ? 1024 : 2 * n;
    uint8_t *p;

    if (n <= *cap) return 1;
    p = realloc(*b, c);
    if (!p) return 0;
    *b = p;
    *cap = c;
    return 1;
}

/* the end of a string is not coming, or too far away: go on without it */
static uint8_t *
js_hold_flush(jsmin *j, uint8_t *o)
{
    size_t n;

    if (j->st != JS_HOLD) return o;
    *o++ = j->esc.prev = j->q;
    j->st = JS_STR;
    n = j->hold->len;
    j->hold->len = 0;
    j->hold->esc = 0;
    return n ? js_feed(j, j->hold->b, j->hold->b + n, o) : o;
}

/* the closing quote, or whatever ends a string by mistake; end if neither is here */
static const uint8_t *
js_str_end(const uint8_t *p, const uint8_t *end, uint8_t q, int *esc)
{
    for (; p < end; p++) {
        if (*esc) *esc = 0;
        else if (*p == '\\') *esc = 1;
        else if (*p == q || *p == '\n' || *p == '\r') break;
    }
    return p;
}

/* writes a string with the quotes that need fewer backslashes, '"' if in doubt */
static uint8_t *
js_str_put(const uint8_t *v, const uint8_t *e, str_esc *esc, uint8_t *o)
{
    const uint8_t *p;
    size_t         dq = 0, sq = 0;
    uint8_t        q;

    if (memchr(v, '\\', (size_t) (e - v))) {
        for (p = v; p < e; p++) {
            if (*p == '\\') p++;
            dq += *p == '"';
            sq += *p == '\'';
        }
    } else {
        for (p = v; p < e; p++) { dq += *p == '"'; sq += *p == '\''; }
    }
    q = dq <= sq ? '"' : '\'';
    *o++ = esc->prev = q;
    for (p = v; p < e; ) {
        uint8_t c;

        if (!esc->held) {
            size_t n = flick_dsp.copy_until(o, p, (size_t) (e - p), &SET_QUOTES);

            o += n; p += n;
            esc_note(esc, o, n);
            if (p == e) break;
        }
        c = *p;
        if (c == '\\' && (p[1] == '"' || p[1] == '\'')) {
            c = *++p;
        } else if (c == '\\') {
            p = esc_run(esc, p, e, &o);
            continue;
        }
        if (c == q) *o++ = '\\';
        *o++ = c;
        esc_note(esc, o, 1);
        p++;
    }
    o = esc_end(esc, o);
    *o++ = q;
    return o;
}

/* the string that might have been a key is none, or cannot do without quotes */
static uint8_t *
js_key_flush(jsmin *j, uint8_t *o)
{
    if (j->st != JS_KEY) return o;
    if (j->kq && j->hold) j->q = '"';   /* there is no quote in a key */
    *o++ = j->q;
    memcpy(o, j->key, j->klen);
    o += j->klen;
    if (j->kq) {
        *o++ = j->q;
        j->st = JS_CODE; j->last = JT_STR; j->prev = j->q;
    } else {
        j->st = JS_STR; esc_note(&j->esc, o, (size_t) j->klen + 1);
    }
    return o;
}

/* 1: keyword after which an expression (or a regex) follows, 2: if/while/for/with */
static int
js_kw(const jsmin *j)
{
    const char *w = j->w;

    if (j->wdot) return 0;
    switch (j->wlen) {
    case 2:
        if (!memcmp(w, "if", 2)) return 2;
        return !memcmp(w, "in", 2) || !memcmp(w, "of", 2) || !memcmp(w, "do", 2);
    case 3:
        if (!memcmp(w, "for", 3)) return 2;
        return !memcmp(w, "new", 3);
    case 4:
        if (!memcmp(w, "with", 4)) return 2;
        return !memcmp(w, "case", 4) || !memcmp(w, "else", 4) || !memcmp(w, "void", 4);
    case 5:
        if (!memcmp(w, "while", 5)) return 2;
        return !memcmp(w, "throw", 5) || !memcmp(w, "yield", 5)
               || !memcmp(w, "await", 5) || !memcmp(w, "break", 5);
    case 6:
        return !memcmp(w, "return", 6) || !memcmp(w, "typeof", 6)
               || !memcmp(w, "delete", 6);
    case 8:
        return !memcmp(w, "continue", 8);
    case 10:
        return !memcmp(w, "instanceof", 10);
    }
    return 0;
}

static int
js_nl_removable(const jsmin *j, uint8_t c)
{
    if (c == '-') return 0;               /* a line may start with "-->" */
    if (c == '}' || c == ';') return 1;
    switch (j->last) {
    case JT_OPEN:
        return 1;
    case JT_CPAREN: case JT_CPAREN_CTRL: case JT_CBRACK: case JT_CBRACE:
    case JT_STR: case JT_REGEX:
        return JNEXT[c];
    case JT_WORD:
        return JNEXT[c] && js_kw(j) == 0;
    }
    return 0;
}

static int
js_need_space(const jsmin *j, uint8_t c)
{
    uint8_t p = j->prev;

    if (JC[c] == J_WORD) {
        if (JC[p] == J_WORD && p != 0) return 1;
        /* a regex and its flags, or the number "1." and a word */
        if (j->last == JT_REGEX || (j->last == JT_WORD && p == '.')) return 1;
        return 0;
    }
    if ((c == '+' || c == '-') && p == c) return 1;
    if (p == '/' && (c == '/' || c == '*')) return 1;
    if (p == '<' && (c == '!' || c == '/')) return 1;
    if (c == '.' && (T[p] & T_DIGIT)) return 1;
    return 0;
}

/* emit whatever separator the pending whitespace requires before token char c */
NOINLINE uint8_t *
js_sep_ws(jsmin *j, uint8_t c, uint8_t *o)
{
    uint8_t ws = j->ws;

    j->ws = 0;
    j->gap = 1;
    if (j->last == JT_NONE) return o;
    if (ws == 2 && !js_nl_removable(j, c)) { *o++ = '\n'; return o; }
    if (js_need_space(j, c)) *o++ = ' ';
    return o;
}

INLINE uint8_t *
js_sep(jsmin *j, uint8_t c, uint8_t *o)
{
    return j->ws ? js_sep_ws(j, c, o) : o;
}

/* stop minifying: everything from here on is copied byte for byte */
static uint8_t *
js_go_verbatim(jsmin *j, uint8_t *o)
{
    uint8_t st;

    o = js_key_flush(j, js_hold_flush(j, o));
    st = j->st;
    if (st == JS_VERBATIM) return o;
    j->st = JS_VERBATIM;
    switch (st) {
    case JS_CODE: case JS_SLASH: case JS_DOT:
    case JS_LC: case JS_LC_E2: case JS_LC_E280:
    case JS_BC_START: case JS_BC: case JS_BC_STAR:
        if (j->ws && j->last != JT_NONE) *o++ = (j->ws == 2) ? '\n' : ' ';
        j->ws = 0;
        break;
    case JS_STR:
        return esc_flush(&j->esc, o);
    default:
        return o;
    }
    switch (st) {
    case JS_SLASH: *o++ = '/'; break;
    case JS_DOT: *o++ = '.'; break;
    case JS_LC: *o++ = '/'; *o++ = '/'; break;
    case JS_LC_E2: *o++ = '/'; *o++ = '/'; *o++ = 0xe2; break;
    case JS_LC_E280: *o++ = '/'; *o++ = '/'; *o++ = 0xe2; *o++ = 0x80; break;
    case JS_BC_START: case JS_BC: *o++ = '/'; *o++ = '*'; break;
    case JS_BC_STAR: *o++ = '/'; *o++ = '*'; *o++ = '*'; break;
    }
    return o;
}

/*
 * c opens a bracket: keep track of what kind. A script that starts with '{' or
 * '[' is data without a type, for JSON.parse(): its keys keep their quotes.
 */
INLINE void
js_open(jsmin *j, uint8_t c, uint8_t ws)
{
    unsigned x = 1;

    if (j->last == JT_NONE && c != '(') j->keys = 0;
    if (c == '{') {
        switch (j->prev) {
        case '=': case '(': case '[': case ',': case '?': case '&': case '|':
            break;
        case ':':    /* a value or the rest of "a ? b : c", unless it is a label */
            x = j->expr & 1;
            break;
        default:
            x = j->last == JT_WORD && ws != 2 && !j->wdot && j->wlen == 6 && !memcmp(j->w, "return", 6);
        }
    }
    j->expr = j->expr << 1 | x;
}

/* a character outside ASCII is complete and written */
static void
js_uni(jsmin *j, int is_ws, uint8_t c)
{
    j->st = JS_CODE;
    if (is_ws) {
        j->prev = ' ';
        j->gap = 1;
        return;
    }
    if (j->last != JT_WORD || j->gap) j->wdot = 0;
    j->wlen = 12;   /* no keyword */
    j->last = JT_WORD;
    j->prev = c;
    j->gap = 0;
    j->ls = 0;
    j->hc = 0;
}

static uint8_t *
js_feed(jsmin *j, const uint8_t *p, const uint8_t *end, uint8_t *o)
{
    while (p < end) {
        uint8_t c = *p;

        switch (j->st) {

        case JS_VERBATIM:
            memmove(o, p, (size_t) (end - p));   /* may run in place */
            return o + (end - p);

        case JS_CODE: {
            uint8_t  k = JC[c], hadws, first;
            uint8_t *w0;
            size_t   n;

            if (k == J_WORD) {
                o = js_sep(j, c, o);
                if (j->last != JT_WORD || j->gap) {
                    j->wlen = 0;
                    j->wdot = (j->prev == '.');
                }
                j->gap = 0;
                w0 = o;
                do { *o++ = c; p++; } while (p < end && JC[c = *p] == J_WORD);
                /* w holds the word if it is short enough to be a keyword */
                n = (size_t) (o - w0);
                if (j->wlen + n > 11) j->wlen = 12;
                else {
                    if (!j->wlen) memcpy(j->w, w0, 12); /* garbage after n, inside the slack */
                    else memcpy(j->w + j->wlen, w0, n);
                    j->wlen = (uint8_t) (j->wlen + n);
                }
                j->prev = o[-1];
                j->last = JT_WORD;
                j->ls = 0;
                j->hc = 0;
                continue;
            }
            if (k == J_UNI) {
                o = js_sep(j, 'a', o);
                j->uni = c;
                *o++ = c; p++;
                j->st = JS_UNI2;
                continue;
            }
            if (k == J_WS) { if (!j->ws) j->ws = 1; p++; continue; }
            if (k == J_NL) { j->ws = 2; j->ls = 1; p++; continue; }
            if (c == '/') { j->st = JS_SLASH; p++; continue; }
            if (c == '.') {
                if (j->ws == 2) { j->st = JS_DOT; p++; continue; }
                if (j->last == JT_WORD && !j->ws && !j->gap && !j->wdot && (T[(uint8_t) j->w[0]] & T_DIGIT)) {
                    /* the dot of "1." or "1.5": still the same number */
                    j->wdot = 1;
                    *o++ = c; p++;
                    j->prev = c;
                    continue;
                }
            }

            hadws = j->ws;
            first = j->ls;
            o = js_sep(j, c, o);
            j->ls = 0;
            j->gap = 1;
            p++;

            if (c == '"' || c == '\'') {
                j->q = c; j->hc = 0;
                if (j->keys && (j->expr & 1) && (j->prev == '{' || j->prev == ',')) {
                    j->st = JS_KEY; j->klen = j->kq = 0;
                    continue;
                }
                if (j->hold) {
                    /* most strings are all here and need no second look */
                    o[0] = '"';
                    n = span_copy(o + 1, p, (size_t) (end - p), c == '"' ? &SET_DQ : &SET_SQ);
                    if (n <= JS_HOLD_MAX && p + n < end && p[n] == c && (c == '"' || !memchr(p, '"', n))) {
                        p += n + 1;
                        o += n + 1;
                        *o++ = j->prev = '"';
                        j->last = JT_STR;
                        continue;
                    }
                    j->st = JS_HOLD;
                    continue;
                }
                *o++ = j->esc.prev = c; j->st = JS_STR;
                continue;
            }
            if (c == '`') {
                if (j->tdepth >= JS_TPL_MAX) {
                    j->st = JS_VERBATIM; *o++ = c;
                    continue;
                }
                j->tbrace[j->tdepth++] = 0;
                *o++ = c; j->st = JS_TPL; j->hc = 0;
                continue;
            }

            switch (c) {
            case '(':
                js_open(j, c, hadws);
                j->paren = (j->paren << 1)
                           | (uint64_t) (j->last == JT_WORD && js_kw(j) == 2);
                j->pdepth++;
                j->last = JT_OPEN;
                break;
            case ')':
                j->expr >>= 1;
                if (j->pdepth) {
                    j->pdepth--;
                    j->last = (j->paren & 1) ? JT_CPAREN_CTRL : JT_CPAREN;
                    j->paren >>= 1;
                } else {
                    j->last = JT_CPAREN;
                }
                break;
            case '[': js_open(j, c, hadws); j->last = JT_OPEN; break;
            case ']': j->expr >>= 1; j->last = JT_CBRACK; break;
            case '{':
                js_open(j, c, hadws);
                if (j->tdepth) j->tbrace[j->tdepth - 1]++;
                j->last = JT_OPEN;
                break;
            case '}':
                if (j->tdepth) {
                    if (j->tbrace[j->tdepth - 1] == 0) {
                        *o++ = c; j->prev = c; j->st = JS_TPL; j->hc = 0;
                        continue;
                    }
                    j->tbrace[j->tdepth - 1]--;
                }
                j->expr >>= 1;
                j->last = JT_CBRACE;
                break;
            case '+': case '-':
                if (j->prev == c && !hadws && j->last == JT_OPEN) j->last = JT_INCDEC;
                else j->last = JT_OPEN;
                break;
            default:
                j->last = JT_OPEN;
            }

            if (c == '-') {
                if (first) j->hc = 1;
                else if (j->hc == 1 && !hadws) j->hc = 2;
                else j->hc = 0;
            } else if (c == '>' && j->hc == 2 && !hadws) {
                /* "-->" at the start of a line is a comment: hands off */
                *o++ = c;
                j->st = JS_VERBATIM;
                continue;
            } else {
                j->hc = 0;
            }
            *o++ = c;
            j->prev = c;
            continue;
        }

        case JS_SLASH:
            if (c == '/') { j->st = JS_LC; p++; continue; }
            if (c == '*') { j->st = JS_BC_START; j->cnl = j->cu = 0; p++; continue; }
            {
                int re = j->last == JT_NONE || j->last == JT_OPEN
                         || j->last == JT_CBRACE || j->last == JT_CPAREN_CTRL
                         || (j->last == JT_WORD && js_kw(j) == 1);

                o = js_sep(j, '/', o);
                j->ls = 0;
                j->gap = 1;
                j->hc = 0;
                *o++ = '/';
                j->prev = '/';
                if (re) {
                    j->st = JS_RE;
                } else {
                    j->st = JS_CODE;
                    j->last = JT_OPEN;
                }
            }
            continue; /* reprocess c */

        /*
         * U+00A0, U+1680, U+2000 to U+200A, U+2028, U+2029, U+202F, U+205F,
         * U+3000 and U+FEFF are whitespace, all other characters outside
         * ASCII belong to a name. Both are kept as they are; the difference
         * matters for what follows ("return", U+00A0, a regex).
         */
        case JS_UNI2:
            if (c < 0x80) { js_uni(j, 0, j->uni); continue; }   /* not UTF-8 */
            *o++ = c; p++;
            if ((j->uni == 0xe1 && c == 0x9a) || (j->uni == 0xe2 && (c == 0x80 || c == 0x81))
                || (j->uni == 0xe3 && c == 0x80) || (j->uni == 0xef && c == 0xbb))
            {
                if (j->uni == 0xe2) j->uni = c;
                j->st = JS_UNI3;
                continue;
            }
            js_uni(j, j->uni == 0xc2 && c == 0xa0, c);
            continue;
        case JS_UNI3:
            if (c < 0x80) { js_uni(j, 0, j->uni); continue; }
            *o++ = c; p++;
            js_uni(j, j->uni == 0x80 ? c <= 0x8a || c == 0xa8 || c == 0xa9 || c == 0xaf
                          : j->uni == 0x81 ? c == 0x9f
                          : j->uni == 0xef ? c == 0xbf : c == 0x80, c);
            if (j->prev == ' ' && j->uni == 0x80 && (c == 0xa8 || c == 0xa9)) j->ls = 1;
            continue;

        case JS_DOT:
            /* on a new line: "a\n.b" goes on, "a\n.5" is a new statement */
            if ((T[c] & T_DIGIT) && j->last != JT_NONE && j->last != JT_OPEN) {
                *o++ = '\n';
                j->ws = 0;
            }
            o = js_sep(j, '.', o);
            j->ls = 0;
            j->gap = 1;
            j->hc = 0;
            *o++ = '.';
            j->prev = '.';
            j->last = JT_OPEN;
            j->st = JS_CODE;
            continue; /* reprocess c */

        case JS_LC:
            while (p < end && (c = *p) != '\n' && c != '\r' && c != 0xe2) p++;
            if (p == end) return o;
            if (c == 0xe2) { j->st = JS_LC_E2; p++; continue; }
            j->st = JS_CODE; /* the newline itself is handled as code */
            continue;
        case JS_LC_E2:
            if (c == 0x80) { j->st = JS_LC_E280; p++; } else j->st = JS_LC;
            continue;
        case JS_LC_E280:
            if (c == 0xa8 || c == 0xa9) {
                j->st = JS_CODE; j->ws = 2; j->ls = 1; p++;
            } else {
                j->st = JS_LC;
            }
            continue;

        case JS_BC_START:
            if (c == '!' && j->keep_bang) {
                o = js_sep(j, '/', o);
                j->gap = 1;
                *o++ = '/'; *o++ = '*';
                j->st = JS_BCK;
            } else {
                j->st = JS_BC;
            }
            continue;
        case JS_BC:
            while (p < end && (c = *p) != '*') {
                if (c == '\n' || c == '\r') j->cnl = 1;
                /* U+2028 and U+2029 are line ends, too */
                if (c == 0xe2) j->cu = 1;
                else if (j->cu == 1 && c == 0x80) j->cu = 2;
                else if (j->cu) { if (j->cu == 2 && (c | 1) == 0xa9) j->cnl = 1; j->cu = 0; }
                p++;
            }
            if (p == end) return o;
            j->cu = 0;
            j->st = JS_BC_STAR; p++;
            continue;
        case JS_BC_STAR:
            if (c == '/') {
                j->st = JS_CODE;
                if (j->cnl) { j->ws = 2; j->ls = 1; }
                else if (!j->ws) j->ws = 1;
                p++;
            } else if (c != '*') {
                j->st = JS_BC;
            } else {
                p++;
            }
            continue;
        case JS_BCK:
            while (p < end && (c = *p) != '*') { *o++ = c; p++; }
            if (p == end) return o;
            *o++ = c; p++; j->st = JS_BCK_STAR;
            continue;
        case JS_BCK_STAR:
            if (c == '/') {
                *o++ = c; p++;
                j->st = JS_CODE; j->prev = '/'; j->ws = 2; j->ls = 1;
                if (j->last == JT_NONE) j->last = JT_OPEN;
            } else if (c != '*') {
                j->st = JS_BCK;
            } else {
                *o++ = c; p++;
            }
            continue;

        case JS_KEY:   /* "name": in an object literal, held until the ':' */
            while (!j->kq && p < end && ((c = *p) == '$' || c == '_' || (T[c] & T_ALPHA)
                                         || (j->klen && (T[c] & T_DIGIT)))
                   && j->klen < JS_KEY_MAX)
            {
                j->key[j->klen++] = c;
                p++;
            }
            if (p == end) return o;
            c = *p;
            if (!j->kq && j->klen && c == j->q) { j->kq = 1; p++; continue; }
            if (j->kq && c == ':') {
                memcpy(o, j->key, j->klen);
                o += j->klen;
                j->st = JS_CODE; j->last = JT_STR; j->prev = o[-1];
                continue;
            }
            if (!j->kq && j->hold && room(&j->hold->b, &j->hold->cap, j->klen)) {
                memcpy(j->hold->b, j->key, j->klen);
                j->hold->len = j->klen;
                j->st = JS_HOLD;
                continue;
            }
            o = js_key_flush(j, o);
            continue;

        case JS_HOLD: {
            js_hold       *h = j->hold;
            const uint8_t *e = js_str_end(p, end, j->q, &h->esc);
            size_t         n = (size_t) (e - p);
            int            done = e < end && *e == j->q;

            if (h->len + n > JS_HOLD_MAX || (e < end && !done)) {
                o = js_hold_flush(j, o);
                continue;
            }
            if (!done || h->len) {
                if (!room(&h->b, &h->cap, h->len + n)) {
                    o = js_hold_flush(j, o);
                    continue;
                }
                memcpy(h->b + h->len, p, n);
                h->len += n;
                if (!done) return o;
                o = js_str_put(h->b, h->b + h->len, &j->esc, o);
                h->len = 0;
            } else {
                o = js_str_put(p, e, &j->esc, o);
            }
            p = e + 1;
            j->st = JS_CODE; j->last = JT_STR; j->prev = o[-1];
            continue;
        }

        case JS_STR:
            if (!j->esc.held) {
                size_t n = span_copy(o, p, (size_t) (end - p), j->q == '"' ? &SET_DQ : &SET_SQ);

                o += n; p += n;
                esc_note(&j->esc, o, n);
                if (p == end) return o;
                c = *p;
            }
            if (j->esc.held || c == '\\') {
                p = esc_run(&j->esc, p, end, &o);
                if (!j->esc.held && j->esc.prev == '\r') j->st = JS_STR_ESC_CR;
                continue;
            }
            if (c == '\f') { *o++ = j->esc.prev = c; p++; continue; }
            if (c == j->q) {
                *o++ = c; p++;
                j->st = JS_CODE; j->last = JT_STR; j->prev = c;
                continue;
            }
            j->st = JS_VERBATIM; /* unterminated string: not valid JS */
            continue;
        case JS_STR_ESC_CR:
            if (c == '\n') { *o++ = c; p++; }
            j->esc.prev = '\n';
            j->st = JS_STR;
            continue;

        case JS_TPL:
            {
                size_t n = span_copy(o, p, (size_t) (end - p), &SET_TPL);

                o += n; p += n;
            }
            if (p == end) return o;
            *o++ = c = *p++;
            if (c == '\\') j->st = JS_TPL_ESC;
            else if (c == '$') j->st = JS_TPL_DOLLAR;
            else {
                j->tdepth--;
                j->st = JS_CODE; j->last = JT_STR; j->prev = '`';
            }
            continue;
        case JS_TPL_ESC:
            *o++ = c; p++; j->st = JS_TPL;
            continue;
        case JS_TPL_DOLLAR:
            if (c == '{') {
                *o++ = c; p++;
                j->st = JS_CODE; j->last = JT_OPEN; j->prev = '{';
                j->ws = 0;
            } else {
                j->st = JS_TPL;
            }
            continue;

        case JS_RE:
            while (p < end && (c = *p) != '/' && c != '\\' && c != '['
                   && c != '\n' && c != '\r')
            {
                *o++ = c; p++;
            }
            if (p == end) return o;
            if (c == '\n' || c == '\r') { j->st = JS_VERBATIM; continue; }
            *o++ = c; p++;
            if (c == '\\') j->st = JS_RE_ESC;
            else if (c == '[') j->st = JS_RE_CLASS;
            else { j->st = JS_CODE; j->last = JT_REGEX; j->prev = '/'; }
            continue;
        case JS_RE_ESC:
            if (c == '\n' || c == '\r') { j->st = JS_VERBATIM; continue; }
            *o++ = c; p++; j->st = JS_RE;
            continue;
        case JS_RE_CLASS:
            while (p < end && (c = *p) != ']' && c != '\\' && c != '\n' && c != '\r') {
                *o++ = c; p++;
            }
            if (p == end) return o;
            if (c == '\n' || c == '\r') { j->st = JS_VERBATIM; continue; }
            *o++ = c; p++;
            j->st = (c == '\\') ? JS_RE_CLASS_ESC : JS_RE;
            continue;
        case JS_RE_CLASS_ESC:
            if (c == '\n' || c == '\r') { j->st = JS_VERBATIM; continue; }
            *o++ = c; p++; j->st = JS_RE_CLASS;
            continue;
        }
    }
    return o;
}

static uint8_t *
js_finish(jsmin *j, uint8_t *o)
{
    if (j->st == JS_SLASH) {
        o = js_sep(j, '/', o);
        *o++ = '/';
    } else if (j->st == JS_DOT) {
        o = js_sep(j, '.', o);
        *o++ = '.';
    } else if (j->st == JS_BC_START || j->st == JS_BC || j->st == JS_BC_STAR) {
        /* a comment without an end is an error, and has to stay one */
        *o++ = '/'; *o++ = '*';
    }
    return esc_flush(&j->esc, js_key_flush(j, js_hold_flush(j, o)));
}

/* ------------------------------------------------------------------ */
/* CSS lexer                                                           */

#define CB_WS_L  0x01  /* whitespace after it means nothing */
#define CB_WS_R  0x02  /* whitespace before it means nothing */
#define CB_CMT_L 0x04  /* never joins the byte after it to one token */
#define CB_CMT_R 0x08  /* never joins the byte before it to one token */
#define CB_COMB  0x10  /* > and ~, which need no whitespace on either side */

static uint8_t CSSB[256];

static void
css_tables_init(void)
{
    const char *p;

    CSSB[0] = CB_WS_L | CB_CMT_L;  /* prev is 0 at the start */
    for (p = "{};,:("; *p; p++) CSSB[(uint8_t) *p] |= CB_WS_L;
    for (p = "{};,)!"; *p; p++) CSSB[(uint8_t) *p] |= CB_WS_R;
    for (p = "{};,:()[]>"; *p; p++) CSSB[(uint8_t) *p] |= CB_CMT_L;
    for (p = "{};,:)[]"; *p; p++) CSSB[(uint8_t) *p] |= CB_CMT_R;
    CSSB['>'] |= CB_COMB;
    CSSB['~'] |= CB_COMB;
}

/* does whitespace between p and c mean nothing? */
INLINE int
css_ws_gone(uint8_t p, uint8_t c)
{
    unsigned l = CSSB[p], r = CSSB[c];

    if (((l | r) & CB_COMB) && c != '=' && p != '-') return 1;   /* no new "~=" or "-->" */
    return ((l & CB_WS_L) | (r & CB_WS_R)) != 0;
}

enum {
    CS_CODE, CS_VERBATIM, CS_SLASH, CS_CSTART, CS_COMMENT, CS_COMMENT_STAR,
    CS_KEEP, CS_KEEP_STAR, CS_STR, CS_STR_ESC, CS_URL_START, CS_URL, CS_URL_ESC,
    CS_ESC, CS_HEX
};

typedef struct {
    uint8_t st, prev, ws, semi, cmt, q, u, keep_bang, hex;
    uint8_t esc;   /* the byte really written last, if it was an escaped one */
    uint8_t hexend; /* that was a hex escape, and whitespace would still belong to it */
} cssmin;

static void
css_init(cssmin *c, int keep_bang)
{
    memset(c, 0, sizeof(*c));
    c->keep_bang = (uint8_t) keep_bang;
}

/* how many letters of "url" stand in front of the next byte, now that c is written */
INLINE uint8_t
css_url(uint8_t u, uint8_t c)
{
    c = LOW[c];
    return c == 'u' ? 1 : c == 'r' && u == 1 ? 2 : c == 'l' && u == 2 ? 3 : 0;
}

static uint8_t *
css_tok(cssmin *s, uint8_t c, uint8_t *o)
{
    if (s->semi) {
        s->semi = s->hexend = 0;
        if (c != '}') { *o++ = ';'; s->prev = ';'; }
        s->ws = 0;
    }
    if (s->cmt) {
        s->cmt = 0;
        /*
         * A comment can be all that keeps two tokens apart: "and" + "(" would
         * be a function, "5" + "%" a percentage, "<" + "/" + a name an end
         * tag. It only goes where one of the neighbours never joins anything.
         */
        if (s->ws ? s->hexend : (s->esc || !(CSSB[s->prev] & CB_CMT_L)) && !(CSSB[c] & CB_CMT_R)) {
            *o++ = '/'; *o++ = '*'; *o++ = '*'; *o++ = '/';
        }
    }
    if (s->ws) {
        uint8_t p = s->prev;

        s->ws = 0;
        if (!css_ws_gone(p, c)) *o++ = ' ';
    }
    s->hexend = 0;
    return o;
}

static uint8_t *
css_feed(cssmin *s, const uint8_t *p, const uint8_t *end, uint8_t *o)
{
    while (p < end) {
        uint8_t c = *p;

        switch (s->st) {
        case CS_VERBATIM:
            memmove(o, p, (size_t) (end - p));   /* may run in place */
            return o + (end - p);

        case CS_CODE:
            /*
             * With nothing pending, everything up to the next byte that needs
             * a decision is copied in one go. ';' and a single space need
             * none if the byte after them shows that they stay.
             */
            if (!(s->semi | s->cmt | s->ws)) {
                const uint8_t *p0 = p;
                size_t         n;

                for (;;) {
                    n = span_copy(o, p, (size_t) (end - p), &SET_CSS);
                    o += n; p += n;
                    if (end - p < 2 || SET_CSS.lut[p[1]]) break;
                    if (*p == ';') {
                        if (p[1] == '}') break;
                    } else if (*p != ' ' || css_ws_gone(p > p0 ? o[-1] : s->prev, p[1])) {
                        break;
                    }
                    *o++ = *p++;
                }
                if (p > p0) {
                    /* "url" in front of what comes next? n bytes since a break */
                    size_t  whole = (size_t) (p - p0), k = n < 3 ? n : 3;
                    uint8_t u = (n == whole && n < 3) ? s->u : 0;

                    for (; k; k--) {
                        u = css_url(u, o[-(ptrdiff_t) k]);
                    }
                    s->u = u;
                    s->prev = o[-1];
                    s->esc = s->hexend = 0;
                    continue;
                }
            }
            if (ISWS(c)) { s->ws = 1; s->u = 0; p++; continue; }
            if (c == '/') { s->st = CS_SLASH; s->u = 0; p++; continue; }
            if (c == ';') { s->semi = 1; s->ws = 0; s->cmt = 0; s->u = 0; p++; continue; }
            o = css_tok(s, c, o);
            *o++ = c; p++;
            s->prev = c;
            s->esc = 0;
            if (c == '"' || c == '\'') { s->q = c; s->st = CS_STR; s->u = 0; continue; }
            if (c == '\\') { s->st = CS_ESC; s->u = 0; continue; }
            if (c == '(') {
                if (s->u == 3) s->st = CS_URL_START;
                s->u = 0;
                continue;
            }
            s->u = css_url(s->u, c);
            continue;

        case CS_ESC:
            /* an escaped char is part of an identifier, whatever it is */
            *o++ = c; p++;
            s->prev = 'a';
            s->esc = c;
            if (ISHEX(c)) {
                s->st = CS_HEX;
                s->hex = 1;
            } else {
                s->st = CS_CODE;
            }
            continue;
        case CS_HEX:
            if (s->hex < 6 && ISHEX(c))
            {
                *o++ = c; p++; s->hex++;
                continue;
            }
            /* one whitespace char ends a hex escape and belongs to it */
            if (ISWS(c)) { *o++ = c; p++; }
            else s->hexend = 1;
            s->st = CS_CODE;
            continue;

        case CS_SLASH:
            if (c == '*') { s->st = CS_CSTART; p++; continue; }
            o = css_tok(s, '/', o);
            *o++ = '/'; s->prev = '/'; s->u = 0;
            s->st = CS_CODE;
            continue;
        case CS_CSTART:
            if (c == '!' && s->keep_bang) {
                o = css_tok(s, '/', o);
                *o++ = '/'; *o++ = '*';
                s->st = CS_KEEP;
            } else {
                s->st = CS_COMMENT;
            }
            continue;
        case CS_COMMENT:
            {
                const uint8_t *q = memchr(p, '*', (size_t) (end - p));

                if (!q) return o;
                p = q + 1;
                s->st = CS_COMMENT_STAR;
            }
            continue;
        case CS_COMMENT_STAR:
            if (c == '/') { s->st = CS_CODE; s->cmt = 1; p++; }
            else if (c == '*') p++;
            else s->st = CS_COMMENT;
            continue;
        case CS_KEEP:
            while (p < end && (c = *p) != '*') { *o++ = c; p++; }
            if (p == end) return o;
            *o++ = c; p++; s->st = CS_KEEP_STAR;
            continue;
        case CS_KEEP_STAR:
            if (c == '/') { *o++ = c; p++; s->st = CS_CODE; s->prev = '/'; }
            else if (c == '*') { *o++ = c; p++; }
            else s->st = CS_KEEP;
            continue;

        case CS_STR:
            {
                size_t n = span_copy(o, p, (size_t) (end - p), s->q == '"' ? &SET_DQ : &SET_SQ);

                o += n; p += n;
            }
            if (p == end) return o;
            c = *p;
            if (c == '\\') { *o++ = c; p++; s->st = CS_STR_ESC; continue; }
            if (c == s->q) { *o++ = c; p++; s->prev = c; s->st = CS_CODE; continue; }
            s->st = CS_VERBATIM; /* bad string */
            continue;
        case CS_STR_ESC:
            *o++ = c; p++; s->st = CS_STR;
            continue;

        case CS_URL_START:
            if (ISWS(c)) { p++; continue; }
            s->st = (c == '"' || c == '\'') ? CS_CODE : CS_URL;
            continue;
        case CS_URL:
            while (p < end && (c = *p) != ')' && c != '\\') { *o++ = c; p++; }
            if (p == end) return o;
            *o++ = c; p++;
            if (c == '\\') s->st = CS_URL_ESC;
            else { s->prev = ')'; s->st = CS_CODE; }
            continue;
        case CS_URL_ESC:
            *o++ = c; p++; s->st = CS_URL;
            continue;
        }
    }
    return o;
}

static uint8_t *
css_finish(cssmin *s, uint8_t *o, int is_attr)
{
    if (s->st == CS_SLASH) { o = css_tok(s, '/', o); *o++ = '/'; }
    if (s->semi && !is_attr && s->st == CS_CODE) *o++ = ';';
    return o;
}

/* ------------------------------------------------------------------ */
/* stream state                                                        */

#define FLICK_STACK 256

enum { M_DATA, M_RAW, M_COMMENT, M_COPY_GT, M_CDATA, M_VTAG, M_PLAIN };
enum { K_START, K_END, K_TEXT, K_WS, K_COMMENT, K_EOF };
/* R_SCRIPT: collects a script for flick_js.c, then goes on like R_JS */
enum { R_VERB, R_SCRIPT, R_JS, R_CSS, R_JSON, R_TITLE };
enum { CK_SMALL, CK_TAG };

/* a set of element ids; bit 0 says that one of them is a special element */
typedef struct { uint64_t b[2]; } idset;

#define PEND_MAX   24
#define PEND_BYTES 200  /* with a held tag and a space this stays inside FLICK_SLACK */
enum {
    F_TAGNAME, F_BEFORE_NAME, F_ATTR_NAME, F_AFTER_NAME, F_BEFORE_VALUE,
    F_DQ, F_SQ, F_UNQ
};
enum { CM_START, CM_STARTDASH, CM_BODY };

struct flick {
    flick_cfg  cfg;
    uint32_t f;            /* effective flags (0 inside a flickschusterei:off region) */
    uint8_t  wsmode, cmode;
    uint8_t  mode;
    uint8_t  passthru, bof, off;
    uint8_t  ws_pending, ws_nl, at_boundary, ignorable_ws;
    /*
     * lt: the output ends in text that must not touch the text after it,
     * a literal '<' or an unfinished character reference. A token removed
     * right there would join the two into a tag or a different character.
     * lt_prev is the value the last resolve() found.
     */
    uint8_t  lt, lt_prev;
    uint8_t  held_end, held_start;
    /* end tags the next end tag may make unnecessary, innermost first */
    uint8_t  pend[PEND_MAX], npend, pend_bytes, no_hold;
    /*
     * What the parser still has open inside an element although we are done
     * with it: elements whose end tags were dropped or omitted in there.
     * One set per waiting tag, one for the held tag, one for the tag that
     * the current resolve() omitted, one for what the last settle dropped.
     */
    idset    pend_in[PEND_MAX], held_in, omit_in, settle_in;
    /*
     * Whitespace in front of a waiting tag shares its fate: written with it,
     * or handed on to the tag that closes in its place. 0, ' ' or '\n'.
     */
    uint8_t  pend_ws[PEND_MAX], pend_next, ws_keep, settle_ws;
    uint8_t  last_kind, last_id;
    uint8_t  stack_broken, pop_over;
    uint8_t  fmt_lost;     /* see st_lost() */
    uint8_t  ckind, fs, fs_end;
    uint8_t  vt_end, vt_id, vt_last;
    uint16_t vt_key;
    uint8_t  ckeep, cst, cd, cb;
    uint8_t  raw_kind, raw_id, raw_esc, raw_script, title_started;
    uint8_t  json_str;     /* inside a string */
    str_esc  json_esc;
    uint8_t  nisland;
    /*
     * svg_ok: the parser is inside an <svg> that holds nothing but SVG_NAMES,
     * each closed by its own end tag. Anything else could have thrown it back
     * into HTML, where "<path/>" is a start tag; then we keep our hands off.
     */
    uint8_t  svg_ok, svg_text, nsvg;
    uint8_t  svg_open[16];
    /* a start tag that still lacks its '>'; 2: a '/' needs a space before it */
    uint8_t  half;
    uint16_t p_open;       /* at least as many as there are <p> on the stack */
    uint16_t sp;
    uint32_t pre_depth, foreign_depth;
    uint32_t island[4];
    uint8_t *carry;
    size_t   clen, ccap;
    jsmin    js;
    js_hold  hold;
    uint8_t *script;       /* R_SCRIPT: what has come so far */
    size_t   script_len, script_cap;
    uint8_t  script_how;   /* for flick_js_rewrite() */
    cssmin   css;
    uint16_t stack[FLICK_STACK];
};

void
flick_cfg_default(flick_cfg *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->max_tag = FLICK_MAX_TAG;
    cfg->max_script = FLICK_MAX_SCRIPT;
    flick_cfg_level(cfg, FLICK_LEVEL_SAFE);
}

void
flick_cfg_level(flick_cfg *cfg, int level)
{
    cfg->flags = 0;
#define X(id, f, lv) if (lv && level >= lv) cfg->flags |= f;
    FLICK_FEATURES(X)
#undef X
    cfg->whitespace = level == FLICK_LEVEL_NONE ? FLICK_WS_OFF
                    : level == FLICK_LEVEL_MAX ? FLICK_WS_AGGRESSIVE : FLICK_WS_COLLAPSE;
    cfg->comments = level == FLICK_LEVEL_NONE ? FLICK_COMMENTS_KEEP : FLICK_COMMENTS_SAFE;
}

flick *
flick_create(const flick_cfg *cfg)
{
    flick *s;

    flick_global_init();
    s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    if (cfg) s->cfg = *cfg; else flick_cfg_default(&s->cfg);
    if (s->cfg.max_tag < 256) s->cfg.max_tag = 256;
    s->f = s->cfg.flags;
    s->wsmode = s->cfg.whitespace;
    s->cmode = s->cfg.comments;
    s->at_boundary = 1;
    s->ignorable_ws = 1;
    s->bof = 1;
    return s;
}

void
flick_destroy(flick *s)
{
    if (!s) return;
    free(s->carry);
    free(s->hold.b);
    free(s->script);
    free(s);
}

size_t
flick_bound(const flick *s, size_t n)
{
    return n + s->clen + s->hold.len + s->script_len + FLICK_SLACK;
}

int
flick_degraded(const flick *s)
{
    return s->passthru;
}

/* ------------------------------------------------------------------ */
/* open element stack (best effort, only ever used to *permit* things) */

#define ST_TOP(s) ((s)->sp ? (s)->stack[(s)->sp - 1] : 0)

static void
st_push(flick *s, uint16_t k)
{
    if (s->sp < FLICK_STACK) s->stack[s->sp++] = k;
    else s->stack_broken = 1;
}

static int is_stopper(unsigned k);

/*
 * A formatting element that is closed by something else stays on the parser's
 * list, and the next text brings it back, even text that is only whitespace.
 * Where such whitespace goes, a start tag like <script> or <title> finds no
 * element around it. So from here on whitespace is collapsed and no more.
 */
static void
st_lost(flick *s, unsigned from)
{
    unsigned j, i;

    for (j = from; j < s->sp; j++) {
        for (i = 0; i < sizeof(FMT_KEYS) / sizeof(FMT_KEYS[0]); i++) {
            if (s->stack[j] != FMT_KEYS[i]) continue;
            s->fmt_lost = 1;
            if (s->wsmode == FLICK_WS_AGGRESSIVE) s->wsmode = FLICK_WS_COLLAPSE;
        }
    }
}

NOINLINE int
st_pop_far(flick *s, uint16_t k)
{
    unsigned i;

    for (i = s->sp; i-- > 0; ) {
        if (s->stack[i] == k) {
            /* did it close something a following <li> would stop at? */
            unsigned j;

            s->pop_over = 0;
            for (j = i + 1; j < s->sp; j++)
                if (is_stopper(s->stack[j])) s->pop_over = 1;
            st_lost(s, i + 1);
            s->sp = (uint16_t) i;
            return 1;
        }
    }
    return 0;
}

INLINE int
st_pop_to(flick *s, uint16_t k)
{
    if (LIKELY(ST_TOP(s) == k && s->sp)) {
        s->sp--;
        s->pop_over = 0;
        return 1;
    }
    return st_pop_far(s, k);
}

INLINE void
st_pop_if(flick *s, int a, int b)
{
    uint16_t t = ST_TOP(s);

    if (t && (t == a || t == b)) s->sp--;
}

/*
 * A start tag that closes an open <p> does so even with formatting or unknown
 * elements still open inside it, and takes those along. If we went on
 * believing in that <p>, we would drop its </p>, for which the parser, finding
 * nothing to close, makes an empty element.
 */
NOINLINE int
close_p_far(flick *s)
{
    unsigned i;

    if (s->nisland) return 0;
    for (i = s->sp; i-- > 0; ) {
        switch (s->stack[i]) {
        case E_p:
            st_lost(s, i + 1);
            s->sp = (uint16_t) i;
            s->p_open--;
            return 1;
        case E_button: case E_td: case E_th: case E_caption: case E_table:
        case E_object: case E_applet: case E_marquee: case E_template: case E_html:
            return 0;  /* the parser looks no further either */
        }
    }
    s->p_open = 0;
    return 0;
}

/* 1 if there was one to close */
INLINE int
close_p(flick *s)
{
    if (!s->p_open) return 0;
    if (UNLIKELY(ST_TOP(s) != E_p)) return close_p_far(s);
    s->sp--;
    s->p_open--;
    return 1;
}

/* ------------------------------------------------------------------ */
/* pending-token resolution                                            */

static uint8_t *
emit_end_tag(uint8_t *o, int id)
{
    *o++ = '<'; *o++ = '/';
    o = name_put(o, EL_KEY[id], EL[id].len);
    *o++ = '>';
    return o;
}

static void
idset_add(idset *a, int id)
{
    a->b[id >> 6] |= (uint64_t) 1 << (id & 63);
    if (!(EL[id].fl & EF_ORD)) a->b[0] |= 1;
}

static void
idset_or(idset *a, const idset *b)
{
    a->b[0] |= b->b[0];
    a->b[1] |= b->b[1];
}

/* would the end tag of c stop at something in the set before it gets to c? */
static int
idset_blocks(const idset *a, int c)
{
    int h;

    if (!(EL[c].fl & EF_LPOP)) return (int) (a->b[0] & 1);
    if (c >= E_h1 && c <= E_h6) {
        for (h = E_h1; h <= E_h6; h++)
            if (a->b[h >> 6] >> (h & 63) & 1) return 1;
        return 0;
    }
    return (int) (a->b[c >> 6] >> (c & 63) & 1);
}

/* no room: the innermost waiting tag is written after all, which is always right */
COLD uint8_t *
pend_shift(flick *s, uint8_t *o)
{
    int n = --s->npend;

    if (s->pend_ws[0] && !(EL[s->pend[0]].fl & EF_BLOCK)) *o++ = s->pend_ws[0];
    o = emit_end_tag(o, s->pend[0]);
    s->pend_bytes = (uint8_t) (s->pend_bytes - EL[s->pend[0]].len - 4);
    memmove(s->pend, s->pend + 1, (size_t) n);
    memmove(s->pend_ws, s->pend_ws + 1, (size_t) n);
    memmove(s->pend_in, s->pend_in + 1, (size_t) n * sizeof(s->pend_in[0]));
    return o;
}

/* would the end tag of c close an open e above it just as well? */
static int
pend_closes(int c, int e)
{
    unsigned cf = EL[c].fl, ef = EL[e].fl;

    if (c == e) return 0;                    /* it would close the inner one only */
    if (cf & EF_LPOP) {
        /* </h2> closes whichever heading is innermost */
        if (c >= E_h1 && c <= E_h6 && e >= E_h1 && e <= E_h6) return 0;
        return 1;
    }
    /* any other end tag gives up at the first special element on its way */
    return (cf & EF_ORD) && (ef & EF_ORD);
}

/*
 * An <li>, <dd> or <dt> start tag closes the open item of its kind, but it
 * stops looking for one at the first special element other than address,
 * div and p. Such an element must not be left open inside an item whose own
 * end tag is omitted.
 */
static int
is_stopper(unsigned k)
{
    if (k == 0 || k >= E_count) return 0;       /* unknown names are ordinary */
    if (EL[k].fl & EF_ORD) return 0;
    switch (k) {
    case E_a: case E_datalist: case E_ruby: case E_rp: case E_rt:
    case E_address: case E_div: case E_p:
        return 0;
    }
    return 1;
}

/*
 * The lenient end-tag rule. "</span></div>" needs no "</span>": the parser's
 * rule for "</div>" pops every element above the div, whatever it is. End
 * tags of that kind wait in s->pend until it is known what follows them:
 *   - at the end of the document all of them go;
 *   - before an end tag that closes them anyway they go. That closer is the
 *     tag that is really written next, and its element is their parent (top
 *     of our stack), so a run like "</b></section></a>" is judged as a whole;
 *   - before anything else they are written out, because the next token
 *     would land inside their elements otherwise.
 * A tag that has to stay becomes the closer for the ones before it.
 */
static uint8_t *
pend_settle(flick *s, int closer, uint8_t *o)
{
    uint8_t keep[PEND_MAX];
    int     i, first = closer;

    memset(&s->settle_in, 0, sizeof(s->settle_in));
    for (i = s->npend; i-- > 0; ) {
        int e = s->pend[i];

        keep[i] = !(closer && pend_closes(closer, e)
                    && !idset_blocks(&s->pend_in[i], closer));
        if (keep[i]) {
            closer = e;
            first = 0;
        } else if (closer == first) {
            /* still open inside the closer, should that one be omitted too */
            idset_add(&s->settle_in, e);
            idset_or(&s->settle_in, &s->pend_in[i]);
            if (is_stopper((unsigned) e)
                && (first == E_li || first == E_dd || first == E_dt))
                s->no_hold = 1;
        }
    }
    s->settle_ws = 0;
    for (i = 0; i < s->npend; i++) {
        if (s->pend_ws[i]) s->settle_ws = s->pend_ws[i];
        if (keep[i]) {
            /* in front of a block's end tag it is not rendered */
            if (s->settle_ws && !(EL[s->pend[i]].fl & EF_BLOCK)) *o++ = s->settle_ws;
            s->settle_ws = 0;
            o = emit_end_tag(o, s->pend[i]);
        }
    }
    s->npend = 0;
    s->pend_bytes = 0;
    return o;
}

/* "</body>" and "</html>" close nothing: the end tags that wait go on waiting */
static int
closes_nothing(const flick *s, int id)
{
    return (id == E_body || id == E_html) && (s->f & FLICK_F_END_TAGS) && !s->stack_broken && !s->lt_prev;
}

/* what resolve() does about them; an end tag that may close them decides itself */
static uint8_t *
pend_resolve(flick *s, int kind, int id, int textish, uint8_t *o)
{
    if (!textish) {
        if (kind == K_EOF) {
            s->npend = 0;
            s->pend_bytes = 0;
            return o;
        }
        if (kind == K_END && !s->stack_broken) {
            /*
             * "</body>" and "</html>" close nothing. They are held back
             * themselves, so the decision can wait for what comes after.
             */
            if (closes_nothing(s, id)) return o;
            if (id && ST_TOP(s) == id) return o;   /* end_tag() settles it */
        }
    }
    return pend_settle(s, 0, o);   /* nothing follows that closes them */
}

/*
 * Called before every token that reaches the output. Decides what happens to
 * a held optional tag and to pending whitespace, now that the next token is
 * known.
 */
NOINLINE uint8_t *
resolve_pending(flick *s, int kind, int id, unsigned fl, uint8_t *o)
{
    int emit_ws = 0, textish;

    if (s->ws_pending && s->pend_next && !s->lt_prev) {
        s->ws_pending = 0;
        s->ws_keep = s->ws_nl ? '\n' : ' ';
    }
    s->pend_next = 0;
    if (s->ws_pending) {
        s->ws_pending = 0;
        emit_ws = s->lt_prev
                  || !(s->wsmode == FLICK_WS_AGGRESSIVE
                    && (kind == K_EOF
                        || ((kind == K_START || kind == K_END) && (fl & EF_BLOCK))));
    }
    if (!(kind == K_COMMENT || (kind == K_START && id == E_html)))
        s->ignorable_ws = 0;

    textish = emit_ws || kind == K_TEXT || kind == K_WS || kind == K_COMMENT;

    s->no_hold = 0;
    memset(&s->omit_in, 0, sizeof(s->omit_in));
    if (s->npend) o = pend_resolve(s, kind, id, textish, o);

    if (s->held_end) {
        int      h = s->held_end, omit = 0;
        uint16_t top = ST_TOP(s);
        int      st = (kind == K_START) ? id : 0;
        int      endp = (kind == K_END && id && top == id);

        s->held_end = 0;
        if (kind == K_EOF && !textish) {
            omit = 1; /* the end of the document closes everything */
        } else if (!textish) {
            switch (h) {
            case E_li:
                omit = st == E_li || (endp && (fl & EF_IMPL));
                break;
            case E_dt:
                omit = st == E_dt || st == E_dd;
                break;
            case E_dd:
                omit = st == E_dt || st == E_dd || (endp && (fl & EF_IMPL));
                break;
            case E_p:
                /* not before a table: without a doctype it stays in the <p> */
                omit = (kind == K_START && (fl & EF_PCLOSE) && id != E_table)
                       || (endp && (fl & EF_IMPL));
                break;
            case E_rt: case E_rp:
                omit = st == E_rt || st == E_rp || (endp && id == E_ruby);
                break;
            case E_optgroup:
                omit = st == E_optgroup || (endp && id == E_select);
                break;
            case E_option:
                omit = st == E_option || st == E_optgroup
                       || (endp && (id == E_select || id == E_datalist
                                    || id == E_optgroup));
                break;
            case E_colgroup:
                omit = st == E_thead || st == E_tbody || st == E_tfoot
                       || st == E_tr || (endp && id == E_table);
                break;
            case E_caption:
                omit = st == E_colgroup || st == E_col || st == E_thead
                       || st == E_tbody || st == E_tfoot || st == E_tr
                       || (endp && id == E_table);
                break;
            case E_thead:
                omit = st == E_tbody || st == E_tfoot;
                break;
            case E_tbody:
                omit = st == E_tbody || st == E_tfoot || (endp && id == E_table);
                break;
            case E_tfoot:
                omit = endp && id == E_table;
                break;
            case E_tr:
                omit = st == E_tr
                       || (endp && (id == E_tbody || id == E_thead
                                    || id == E_tfoot || id == E_table));
                break;
            case E_td: case E_th:
                omit = st == E_td || st == E_th || (endp && id == E_tr);
                break;
            case E_head:
                /* with scripting, a <noscript> behind </head> opens the body and
                   one before it does not; a <link> in between changes nothing */
                omit = (kind == K_START && !(fl & EF_HEAD))
                       || (kind == K_END && (id == E_body || id == E_html))
                       || kind == K_EOF;
                break;
            case E_body:
                omit = kind == K_EOF || (kind == K_END && id == E_html);
                break;
            case E_html:
                omit = kind == K_EOF;
                break;
            }
        }
        if (!omit) {
            o = emit_end_tag(o, h);
        } else if (kind == K_END) {
            s->omit_in = s->held_in;
            idset_add(&s->omit_in, h);
        }
        memset(&s->held_in, 0, sizeof(s->held_in));
    }

    if (s->held_start) {
        int h = s->held_start, omit = 0;

        s->held_start = 0;
        switch (h) {
        case E_html:
            /* a doctype counts as a comment here: behind <html> it is ignored,
               and whitespace that is kept may still have one behind it */
            omit = kind != K_COMMENT && kind != K_WS;
            break;
        /*
         * A stray end tag is ignored by the parser and leaves it where it
         * was, so what follows would still land on the wrong side.
         */
        case E_head:
            omit = !textish && !(kind == K_END && id != E_head);
            break;
        case E_body:
            omit = !emit_ws && kind != K_COMMENT && kind != K_WS
                   && !(kind == K_START && (fl & EF_HEAD))
                   && !(kind == K_END && id != E_body && id != E_html);
            break;
        case E_tbody:
            omit = !textish && kind == K_START && id == E_tr;
            break;
        }
        if (!omit) {
            *o++ = '<';
            o = name_put(o, EL_KEY[h], EL[h].len);
            *o++ = '>';
        }
    }

    if (emit_ws)
        *o++ = s->ws_nl ? '\n' : ' ';
    s->ws_nl = 0;
    return o;
}

INLINE uint8_t *
resolve(flick *s, int kind, int id, unsigned fl, uint8_t *o)
{
    if (UNLIKELY(s->half)) { *o++ = '>'; s->half = 0; }
    s->lt_prev = s->lt;
    s->lt = 0;
    s->ws_keep = 0;
    if (s->ws_pending | s->held_end | s->held_start | s->npend)
        return resolve_pending(s, kind, id, fl, o);
    /* nothing is waiting for this token */
    if (!(kind == K_COMMENT || (kind == K_START && id == E_html))) s->ignorable_ws = 0;
    s->pend_next = 0;
    s->no_hold = 0;
    s->ws_nl = 0;
    memset(&s->omit_in, 0, sizeof(s->omit_in));
    return o;
}

#define NEEDS_RESOLVE(s) \
    ((s)->ws_pending | (s)->held_end | (s)->held_start | (s)->ignorable_ws \
     | (s)->npend)

/* ------------------------------------------------------------------ */
/* tags                                                                */

/*
 * Resumable search for the '>' that ends a tag. Mirrors the tokenizer's
 * attribute states so that quotes only count where the parser honours them.
 */
static const uint8_t *
tag_find_end(flick *s, const uint8_t *p, const uint8_t *end)
{
    uint8_t st = s->fs;

    while (p < end) {
        uint8_t c = *p;

        switch (st) {
        case F_TAGNAME:
            if (c == '>') goto done;
            if (ISWS(c) || c == '/') st = F_BEFORE_NAME;
            p++;
            break;
        case F_BEFORE_NAME:
            if (c == '>') goto done;
            if (!(ISWS(c) || c == '/')) st = F_ATTR_NAME;
            p++;
            break;
        case F_ATTR_NAME:
            if (c == '>') goto done;
            if (ISWS(c)) st = F_AFTER_NAME;
            else if (c == '/') st = F_BEFORE_NAME;
            else if (c == '=') st = F_BEFORE_VALUE;
            p++;
            break;
        case F_AFTER_NAME:
            if (c == '>') goto done;
            if (c == '=') st = F_BEFORE_VALUE;
            else if (c == '/') st = F_BEFORE_NAME;
            else if (!ISWS(c)) st = F_ATTR_NAME;
            p++;
            break;
        case F_BEFORE_VALUE:
            if (c == '>') goto done;
            if (c == '"') st = F_DQ;
            else if (c == '\'') st = F_SQ;
            else if (!ISWS(c)) st = F_UNQ;
            p++;
            break;
        case F_DQ:
            p = memchr(p, '"', (size_t) (end - p));
            if (!p) { s->fs = st; return NULL; }
            st = F_BEFORE_NAME;
            p++;
            break;
        case F_SQ:
            p = memchr(p, '\'', (size_t) (end - p));
            if (!p) { s->fs = st; return NULL; }
            st = F_BEFORE_NAME;
            p++;
            break;
        case F_UNQ:
            if (c == '>') goto done;
            if (ISWS(c)) st = F_BEFORE_NAME;
            p++;
            break;
        }
    }
    s->fs = st;
    return NULL;

done:
    s->fs_end = st;
    s->fs = F_TAGNAME;
    return p + 1;
}

#define MAX_ATTRS 48

enum { A_PLAIN, A_CLASS, A_STYLE, A_ON, A_TYPE, A_LANG, A_BOOL, A_XMLNS, A_D, A_POINTS, A_OWN };
enum { ST_JS, ST_MODULE, ST_JSMIME, ST_JSON, ST_OTHER };

typedef struct {
    const uint8_t *n0, *n1, *v0, *v1;
    name16         k;      /* the name; all zero if longer than 16 bytes */
    uint64_t       rank;   /* sorts like the first eight bytes of the name */
    unsigned       cls;    /* the classes of a quoted value */
    uint8_t        quote, has_val, kind, drop;
} attr_t;

static const char *const BOOL_ATTRS[] = {
    "allowfullscreen", "async", "autofocus", "autoplay", "checked", "controls",
    "default", "defer", "disabled", "formnovalidate", "hidden", "inert", "ismap",
    "itemscope", "loop", "multiple", "muted", "nomodule", "novalidate", "open",
    "playsinline", "readonly", "required", "reversed", "selected", NULL
};

/*
 * What may stand in an <svg> that we rewrite. Shapes and containers come first:
 * whitespace next to them is never rendered. Longer names than a name16 holds
 * are not possible here.
 */
#define SVG_ELEMENTS(X) \
    X(path) X(polygon) X(polyline) X(circle) X(rect) X(line) X(ellipse) X(g) \
    X(defs) X(stop) X(use) X(symbol) X(lineargradient) X(radialgradient) \
    X(clippath) X(mask) X(pattern) X(marker) X(image) X(filter) \
    X(fegaussianblur) X(feoffset) X(feblend) X(feflood) X(fecolormatrix) \
    X(fecomposite) X(femerge) X(femergenode) X(animate) X(animatetransform) \
    X(animatemotion) X(set) X(svg) X(text) X(tspan) X(textpath) X(a) \
    X(title) X(desc)
enum {
    SVG_NONE,
#define X(n) SVG_##n,
    SVG_ELEMENTS(X)
#undef X
};
static const char *const SVG_NAMES[] = {
#define X(n) #n,
    SVG_ELEMENTS(X)
#undef X
    NULL
};

static int
ci_eq(const uint8_t *a, size_t n, const char *lit)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (LOW[a[i]] != (uint8_t) lit[i]) return 0;
    }
    return lit[n] == '\0';
}

INLINE int
attr_kind(name16 k, const uint8_t *n, size_t len)
{
    int v;

    if (len > 16) return (LOW[n[0]] == 'o' && LOW[n[1]] == 'n') ? A_ON : A_PLAIN;
    v = kw_find(KW_ATTR, KW_ATTR_BITS, k);
    if (v) return v - 1;
    /* event handlers; "open" is in the table as a boolean attribute */
    return (len > 2 && (k.k0 & 0xffff) == ('o' | ('n' << 8))) ? A_ON : A_PLAIN;
}

INLINE uint64_t
bswap64(uint64_t x)
{
#if defined(__GNUC__)
    return __builtin_bswap64(x);
#else
    uint64_t r = 0;
    int      i;

    for (i = 0; i < 8; i++) { r = r << 8 | (x & 0xff); x >>= 8; }
    return r;
#endif
}

/* values that are different on every element */
static const char *const OWN_ATTRS[] = {
    "alt", "content", "href", "id", "src", "srcset", "title", NULL
};

static void
kw_tables_init(void)
{
    const char *const *b;
    int                i;

    for (i = 1; i < E_count; i++) {
        const uint8_t *n = (const uint8_t *) EL[i].name;

        kw_add(KW_EL, KW_EL_BITS, EL[i].name, i);
        EL_KEY[i] = name_load(n, EL[i].len, n + EL[i].len);
    }
    kw_add(KW_ATTR, KW_ATTR_BITS, "type", A_TYPE + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "class", A_CLASS + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "style", A_STYLE + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "language", A_LANG + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "xmlns", A_XMLNS + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "xmlns:xlink", A_XMLNS + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "d", A_D + 1);
    kw_add(KW_ATTR, KW_ATTR_BITS, "points", A_POINTS + 1);
    for (b = SVG_NAMES, i = 1; *b; b++, i++) kw_add(KW_SVG, KW_SVG_BITS, *b, i);
    for (b = OWN_ATTRS; *b; b++) kw_add(KW_ATTR, KW_ATTR_BITS, *b, A_OWN + 1);
    for (b = BOOL_ATTRS; *b; b++) kw_add(KW_ATTR, KW_ATTR_BITS, *b, A_BOOL + 1);
}

static void
trim(const uint8_t **a, const uint8_t **b)
{
    while (*a < *b && ISWS(**a)) (*a)++;
    while (*b > *a && ISWS((*b)[-1])) (*b)--;
}

static int
script_type(const uint8_t *v0, const uint8_t *v1)
{
    size_t n;

    trim(&v0, &v1);
    n = (size_t) (v1 - v0);
    if (n == 0) return ST_JS;
    if (ci_eq(v0, n, "text/javascript") || ci_eq(v0, n, "application/javascript"))
        return ST_JSMIME;
    if (ci_eq(v0, n, "module")) return ST_MODULE;
    if (ci_eq(v0, n, "text/ecmascript")
        || ci_eq(v0, n, "application/ecmascript")
        || ci_eq(v0, n, "application/x-javascript")
        || ci_eq(v0, n, "text/jscript") || ci_eq(v0, n, "text/livescript")
        || ci_eq(v0, n, "text/x-javascript"))
        return ST_JS;
    if (ci_eq(v0, n, "application/json") || ci_eq(v0, n, "application/ld+json")
        || ci_eq(v0, n, "importmap") || ci_eq(v0, n, "speculationrules"))
        return ST_JSON;
    return ST_OTHER;
}

/*
 * The order that compresses best: "<div class=" comes up all the time, the
 * other names follow by the alphabet, and values that never repeat go last,
 * where they do not part what does. -1,700 bytes against the alphabet alone
 * after gzip on the corpus, and as much after brotli.
 */
static int
name_cmp(const attr_t *a, const attr_t *b)
{
    int ga = a->kind == A_CLASS ? 0 : a->kind == A_OWN ? 2 : 1;
    int gb = b->kind == A_CLASS ? 0 : b->kind == A_OWN ? 2 : 1;
    size_t la = (size_t) (a->n1 - a->n0), lb = (size_t) (b->n1 - b->n0);
    size_t i, m = la < lb ? la : lb;

    if (ga != gb) return ga - gb;
    if (la <= 16 && lb <= 16 && a->rank != b->rank) return a->rank < b->rank ? -1 : 1;
    for (i = 0; i < m; i++) {
        int d = (int) LOW[a->n0[i]] - (int) LOW[b->n0[i]];

        if (d) return d;
    }
    return (la > lb) - (la < lb);
}

/* trim and collapse whitespace, optionally sort the tokens; returns length */
NOINLINE size_t
class_value(const uint8_t *v, size_t len, uint8_t *dst, int sort)
{
    const uint8_t *end = v + len, *tok[32];
    uint16_t       tl[32];
    unsigned       n = 0, i, j;
    uint8_t       *o = dst;

    if (sort) {
        const uint8_t *p = v;

        for (;;) {
            const uint8_t *t;

            while (p < end && ISWS(*p)) p++;
            if (p == end) break;
            t = p;
            while (p < end && !ISWS(*p)) p++;
            if (n == 32 || p - t > 0xffff) { sort = 0; break; }
            tok[n] = t;
            tl[n++] = (uint16_t) (p - t);
        }
    }
    if (sort) {
        for (i = 1; i < n; i++) {
            const uint8_t *t = tok[i];
            uint16_t       l = tl[i];

            for (j = i; j > 0; j--) {
                size_t m = l < tl[j - 1] ? l : tl[j - 1];
                int    c = memcmp(t, tok[j - 1], m);

                if (c > 0 || (c == 0 && l >= tl[j - 1])) break;
                tok[j] = tok[j - 1];
                tl[j] = tl[j - 1];
            }
            tok[j] = t;
            tl[j] = l;
        }
        /* dst may overlap the source, so assemble on the side first */
        {
            uint8_t tmp[512], *w = tmp;

            if (len > sizeof(tmp)) goto plain;
            for (i = 0; i < n; i++) {
                if (i) *w++ = ' ';
                memcpy(w, tok[i], tl[i]);
                w += tl[i];
            }
            memcpy(dst, tmp, (size_t) (w - tmp));
            return (size_t) (w - tmp);
        }
    }

plain:
    /* nothing to collapse: single spaces only, none at either end */
    if (len && !ISWS(v[0]) && flick_dsp.text_copy(dst, v, len) == len) return len;
    {
        const uint8_t *p = v;
        int            pend = 0;

        for (; p < end; p++) {
            if (ISWS(*p)) { pend = (o != dst); continue; }
            if (pend) { *o++ = ' '; pend = 0; }
            *o++ = *p;
        }
    }
    return (size_t) (o - dst);
}

NOINLINE void
raw_enter(flick *s, int id, int stype, int css_ok)
{
    s->raw_id = (uint8_t) id;
    s->raw_esc = 0;
    s->raw_script = 0;
    s->raw_kind = R_VERB;
    s->mode = M_RAW;

    if (s->foreign_depth) return;
    switch (id) {
    case E_plaintext:
        s->mode = M_PLAIN;
        break;
    case E_script:
        s->raw_script = 1;
        if (stype <= ST_JSMIME && (s->f & FLICK_F_JS)) {
            s->raw_kind = R_JS;
            if (s->f & (FLICK_F_JS_RENAME | FLICK_F_JS_SYNTAX)) {
                s->raw_kind = R_SCRIPT;
                s->script_len = 0;
                s->script_how = (uint8_t) ((stype == ST_MODULE ? FLICK_JS_MODULE : 0)
                                           | (s->f & FLICK_F_JS_RENAME ? FLICK_JS_RENAME : 0)
                                           | (s->f & FLICK_F_JS_SYNTAX ? FLICK_JS_SYNTAX : 0));
            }
            js_init(&s->js, s->f);
            if (s->f & FLICK_F_JS_QUOTES) s->js.hold = &s->hold;
        } else if (stype == ST_JSON && (s->f & FLICK_F_JSON)) {
            s->raw_kind = R_JSON;
            s->json_str = 0;
            s->json_esc.on = (s->f & FLICK_F_JS_REWRITE) != 0;
        }
        break;
    case E_style:
        if (css_ok && (s->f & FLICK_F_CSS)) {
            s->raw_kind = R_CSS;
            css_init(&s->css, (s->f & FLICK_F_KEEP_BANG) != 0);
        }
        break;
    case E_title:
        if (s->wsmode != FLICK_WS_OFF) {
            s->raw_kind = R_TITLE;
            s->title_started = 0;
            s->ws_pending = 0;
        }
        break;
    }
}

/* everything a start tag does to the stream state once it is known whole */
INLINE void
start_effects(flick *s, int id, unsigned fl, uint16_t key, int self_close,
              int stype, int css_ok)
{
    /*
     * <pre> inside <svg> throws the parser back into HTML, unless it stands
     * in <desc>, <title> or a MathML text element. We cannot tell which, so
     * the rest of the document keeps its whitespace, and everything up to
     * the end of the foreign element stays as untouched as foreign content.
     */
    if (s->foreign_depth && (fl & EF_PRE)) {
        s->pre_depth++;
        s->stack_broken = 1;
    }
    if (s->foreign_depth) {
        if (!self_close) {
            if (fl & EF_FOREIGN) {
                s->foreign_depth++;
            } else if (id == E_foreignobject && s->nisland < 4) {
                s->island[s->nisland++] = s->foreign_depth;
                s->foreign_depth = 0;
            } else if (fl & EF_RAW) {
                raw_enter(s, id, ST_OTHER, 0);
            }
        }
        s->at_boundary = 0;
        s->last_kind = K_START;
        s->last_id = 0;
        return;
    }

    /* mimic the parser's implicit closes so the stack does not go stale */
    if (fl & EF_PCLOSE) close_p(s);
    switch (id) {
    case E_li: close_p(s); st_pop_if(s, E_li, E_li); break;
    case E_dd: case E_dt: close_p(s); st_pop_if(s, E_dd, E_dt); break;
    case E_option: st_pop_if(s, E_option, E_option); break;
    case E_optgroup:
        st_pop_if(s, E_option, E_option);
        st_pop_if(s, E_optgroup, E_optgroup);
        break;
    case E_tr: st_pop_if(s, E_td, E_th); st_pop_if(s, E_tr, E_tr); break;
    case E_td: case E_th: st_pop_if(s, E_td, E_th); break;
    case E_tbody: case E_thead: case E_tfoot:
        st_pop_if(s, E_td, E_th);
        st_pop_if(s, E_tr, E_tr);
        st_pop_if(s, E_tbody, E_thead);
        st_pop_if(s, E_tfoot, E_tfoot);
        break;
    case E_rt: case E_rp: st_pop_if(s, E_rt, E_rp); break;
    case E_body: st_pop_if(s, E_head, E_head); break;
    }

    if (fl & EF_FOREIGN) {
        if (!self_close) s->foreign_depth = 1;
    } else if (fl & EF_RAW) {
        raw_enter(s, id, stype, css_ok);
    } else if (!(fl & EF_VOID)) {
        st_push(s, key);
        s->p_open = (uint16_t) (s->p_open + (id == E_p && !s->stack_broken));
        if (fl & EF_PRE) s->pre_depth++;
    }

    /* a button stands in the line, but its content is a box of its own */
    if ((fl & EF_BLOCK) || id == E_button) s->at_boundary = 1;
    else if (!(fl & EF_TRANSP)) s->at_boundary = 0;
}

/*
 * In text only '<' and '&' mean anything, so a reference to '>' or to a
 * quote can be the character itself. These are the ones rewritten.
 */
static const struct { const char *s; uint8_t len, c; } TEXT_REFS[] = {
    { "&gt;", 4, '>' }, { "&quot;", 6, '"' }, { "&#39;", 5, '\'' },
    { "&apos;", 6, '\'' }, { "&#34;", 5, '"' }, { "&#x27;", 6, '\'' },
    { "&#x22;", 6, '"' }, { "&#X27;", 6, '\'' }, { "&#X22;", 6, '"' },
};
#define N_TEXT_REFS (sizeof(TEXT_REFS) / sizeof(TEXT_REFS[0]))

/* the one at p, or N_TEXT_REFS */
static size_t
text_ref(const uint8_t *p, const uint8_t *e)
{
    size_t i;

    if (e - p < 4 || !(p[1] == 'g' || p[1] == 'q' || p[1] == '#' || p[1] == 'a')) return N_TEXT_REFS;
    for (i = 0; i < N_TEXT_REFS; i++)
        if ((size_t) (e - p) >= TEXT_REFS[i].len && !memcmp(p, TEXT_REFS[i].s, TEXT_REFS[i].len)) break;
    return i;
}

/* what decode_refs() came across */
#define REF_OTHER 1  /* decoded the quote that the value is not wrapped in */
#define REF_WRAP  2  /* left one alone because it is the quote around the value */

/*
 * Copy an attribute value that will stand in the given quotes, and write
 * references as the character itself where they say nothing more:
 *   - always the one of the two quotes that is not around the value;
 *   - with `all` set also &gt;, and &amp; where the text after it cannot
 *     be read as a reference again. That is the case before "name=", which is
 *     what a query string looks like, and before anything that is neither a
 *     letter, a digit nor '#'.
 * &lt; always stays. With scripting on, <noscript> is raw text to the parser,
 * and "&lt;/noscript&gt;" in an attribute inside it would become its end.
 * Works in place. Returns the new length.
 */
NOINLINE size_t
decode_refs(const uint8_t *v, size_t n, int quote, int all, uint8_t *d, int *seen)
{
    const uint8_t *e = v + n;
    uint8_t       *d0 = d;

    *seen = 0;
    for (;;) {
        size_t  r = 0, left, i;
        uint8_t c = 0;

        while (v < e && *v != '&') *d++ = *v++;
        if (v == e) return (size_t) (d - d0);
        left = (size_t) (e - v) - 1;
        if ((i = text_ref(v, e)) < N_TEXT_REFS && (all || TEXT_REFS[i].c != '>')) {
            r = TEXT_REFS[i].len;
            c = TEXT_REFS[i].c;
        } else if (left >= 4 && !memcmp(v + 1, "amp;", 4)) {
            const uint8_t *t = v + 5;

            if (all) {
                while (t < e && (T[*t] & (T_ALPHA | T_DIGIT))) t++;
                if (t == v + 5 ? (t == e || *t != '#') : (t < e && *t == '=')) r = 5;
            }
            c = '&';
        }
        if (c == quote) {
            *seen |= REF_WRAP;
            r = 0;
        } else if (r && (c == '"' || c == '\'')) {
            *seen |= REF_OTHER;
        }
        if (r) { *d++ = c; v += r; }
        else *d++ = *v++;
    }
}

/*
 * With scripting on, <noscript> is raw text to the parser. "</noscript" in an
 * attribute inside it does no harm as long as a quote or a reference follows;
 * a space, '/' or '>' would make it the end tag. Such a tag is left as it is.
 */
NOINLINE int
has_noscript_end(const uint8_t *v, size_t n)
{
    const uint8_t *e = v + n;

    while ((v = memchr(v, '<', (size_t) (e - v))) != NULL) {
        v++;
        if (e - v >= 9 && ci_eq(v, 9, "/noscript")) return 1;
    }
    return 0;
}

/* the number of a tag inside an <svg> we follow, 0 for any other */
static int
svg_tag(flick *s, name16 key, int is_end)
{
    int n;

    if (!s->svg_ok) return 0;
    n = kw_find(KW_SVG, KW_SVG_BITS, key);
    if (is_end) {
        if (n && s->nsvg && s->svg_open[s->nsvg - 1] == n) {
            s->nsvg--;
            s->svg_text = 0;
            return n;
        }
    } else if (n && !s->svg_text) {
        return n;   /* the contents of <title> and <desc> are HTML */
    }
    s->svg_ok = 0;
    return 0;
}

static void
svg_push(flick *s, int n)
{
    if (s->nsvg == sizeof(s->svg_open)) { s->svg_ok = 0; return; }
    s->svg_open[s->nsvg++] = (uint8_t) n;
    s->svg_text = n >= SVG_title;
}

/*
 * Path data and lists of points with the same numbers in fewer bytes: "0.50"
 * is ".5", a separator goes where the next number cannot run into the last,
 * and a command that repeats the one before goes too. No number changes its
 * value. Returns the new length, or 0 if this is not flawless path data.
 * A comma separates where the attribute has no quotes.
 */
NOINLINE size_t
svg_numbers(const uint8_t *v, size_t len, uint8_t *dst, int points, uint8_t sep)
{
    const uint8_t *p = v, *end = v + len;
    uint8_t       *o = dst;
    uint8_t        cmd = points ? 'L' : 0, implied = 0;
    unsigned       n = 0, want = points ? 1 : 0, sets = 1;
    int            glue = 0;   /* 0: nothing before, 1: "12", 2: "1.5", 3: a flag */
    int            gap;        /* there was a separator in front of this token */
    int            comma = 0, any = 0;   /* any: a number since the command */

    for (;;) {
        const uint8_t *i0, *i1, *f0, *f1;
        uint8_t        c;
        int            neg, digits;

        gap = 0;
        while (p < end && (ISWS(*p) || *p == ',')) {
            if (*p == ',') {
                if (comma || !any) return 0;
                comma = 1;
            }
            gap = 1;
            p++;
        }
        if (p == end) break;
        c = *p;
        if (T[c] & T_ALPHA) {
            uint8_t l = LOW[c];

            if (points || comma || n || !sets || (!cmd && l != 'm')) return 0;
            switch (l) {
            case 'm': case 'l': case 't': want = 2; break;
            case 'h': case 'v': want = 1; break;
            case 's': case 'q': want = 4; break;
            case 'c': want = 6; break;
            case 'a': want = 7; break;
            case 'z': want = 0; break;
            default: return 0;
            }
            p++;
            if (c != implied || l == 'm' || l == 'z') { *o++ = c; glue = 0; }
            cmd = c;
            implied = c == 'M' ? 'L' : c == 'm' ? 'l' : c;
            sets = l == 'z';
            any = 0;
            continue;
        }
        if (!want) return 0;
        comma = 0;
        any = 1;
        if (want == 7 && (n == 3 || n == 4)) {
            /* The flags of an arc are one digit each and need no separator.
               "0 0 1" stays anyway: it is everywhere, so it compresses better
               than "0 01", and copies of the icon in a script look the same. */
            if (c != '0' && c != '1') return 0;
            if (n == 3 || gap) *o++ = sep;
            *o++ = c;
            p++;
            n++;
            glue = 3;
            continue;
        }

        neg = c == '-';
        if (neg || c == '+') p++;
        i0 = p;
        while (p < end && (T[*p] & T_DIGIT)) p++;
        i1 = f0 = f1 = p;
        digits = i1 > i0;
        if (p < end && *p == '.') {
            f0 = ++p;
            while (p < end && (T[*p] & T_DIGIT)) p++;
            f1 = p;
            /* "1." is an error to some parsers */
            if (f1 == f0) return 0;
            digits = 1;
        }
        if (!digits) return 0;
        if (p < end && (*p == 'e' || *p == 'E')) return 0;   /* nobody writes that */
        while (i0 < i1 && *i0 == '0') i0++;
        while (f1 > f0 && f1[-1] == '0') f1--;
        if (i0 == i1 && f0 == f1) {
            if (glue == 3 ? gap : glue) *o++ = sep;
            *o++ = '0';
            glue = 1;
        } else {
            /* what is left of the number is one piece of the input */
            *o = neg ? '-' : sep;
            o += neg || (glue == 3 ? gap : glue && (i0 < i1 || glue == 1));
            glue = f0 < f1 ? 2 : 1;
            o = put(o, i0, (size_t) ((f0 < f1 ? f1 : i1) - i0), end);
        }
        if (++n == want) { n = 0; sets = 1; }
    }
    if (n || !sets || comma || !cmd) return 0;
    return (size_t) (o - dst);
}

static const uint8_t *
start_tag(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po)
{
    const uint8_t *q = p + 1, *name = q;
    attr_t         at[MAX_ATTRS];
    uint8_t        order[MAX_ATTRS];
    name16         key;
    unsigned       nat = 0, i, fl, tf;
    int            self_close = 0, overflow = 0, tight = 0, after_quoted = 0;
    int            id, foreign, stype = ST_JS, css_ok = 1, raw, lower, svg = 0, last_unq = 0;
    size_t         nlen;
    uint8_t       *o, *t0;

    /* phase 1: tokenize, no side effects */
    while (q < end && !(T[*q] & T_NAMEEND)) q++;
    if (UNLIKELY(q == end)) { s->fs = F_TAGNAME; return NULL; }
    nlen = (size_t) (q - name);

    for (;;) {
        const uint8_t *r;
        attr_t        *a;
        int            sep = 0;

        while (q < end && ISWS(*q)) { q++; sep = 1; }
        if (UNLIKELY(q == end)) { s->fs = F_BEFORE_NAME; return NULL; }
        if (*q == '>') { q++; break; }
        if (*q == '/') {
            if (UNLIKELY(q + 1 == end)) { s->fs = F_BEFORE_NAME; return NULL; }
            if (q[1] == '>') { self_close = 1; q += 2; break; }
            q++;
            after_quoted = 0;
            continue;
        }
        if (after_quoted && !sep) tight = 1;
        after_quoted = 0;

        a = (nat < MAX_ATTRS) ? &at[nat] : &at[MAX_ATTRS - 1];
        if (nat < MAX_ATTRS) nat++; else overflow = 1;
        if (*q == '=') overflow = 1;   /* "x =y" would turn into x="y" */
        a->n0 = q++;
        while (q < end && !(T[*q] & T_ATTREND)) q++;
        if (UNLIKELY(q == end)) { s->fs = F_ATTR_NAME; return NULL; }
        a->n1 = q;
        a->cls = 0;
        a->has_val = 0;
        a->quote = 0;
        a->drop = 0;
        a->v0 = a->v1 = q;

        r = q;
        while (r < end && ISWS(*r)) r++;
        if (UNLIKELY(r == end)) { s->fs = F_AFTER_NAME; return NULL; }
        if (UNLIKELY(*r != '=')) continue;
        r++;
        while (r < end && ISWS(*r)) r++;
        if (UNLIKELY(r == end)) { s->fs = F_BEFORE_VALUE; return NULL; }
        a->has_val = 1;
        if (LIKELY(*r == '"' || *r == '\'')) {
            a->quote = *r;
            a->v0 = r + 1;
            a->v1 = a->v0 + flick_dsp.attr_span(a->v0, (size_t) (end - a->v0),
                                                &CLS_ATTR, *r, &a->cls);
            if (UNLIKELY(a->v1 == end)) { s->fs = (*r == '"') ? F_DQ : F_SQ; return NULL; }
            q = a->v1 + 1;
            after_quoted = 1;
        } else if (*r == '>') {
            a->v0 = a->v1 = r;
            q = r;
        } else {
            a->v0 = r;
            while (r < end && !(CLS_ATTR.lut[*r] & C_ENDS)) a->cls |= CLS_ATTR.lut[*r++];
            if (UNLIKELY(r == end)) { s->fs = F_UNQ; return NULL; }
            a->v1 = r;
            q = r;
        }
    }

    /* phase 2: the tag is complete */
    foreign = s->foreign_depth > 0;
    key = name_load(name, nlen, end);
    id = el_lookup(key);
    fl = EL[id].fl;
    tf = s->f;
    raw = overflow || !(tf & TAG_FEATURES);
    lower = !foreign && !(fl & EF_FOREIGN) && (tf & FLICK_F_LOWERCASE);

    /* an overlong tag is opaque: nothing before it may depend on what it is */
    if (foreign) svg = svg_tag(s, key, 0);
    if (UNLIKELY((size_t) (q - p) > s->cfg.max_tag)) {
        overflow = 1;
        svg = 0;
        o = resolve(s, K_TEXT, 0, 0, *po);
    } else {
        o = foreign ? resolve(s, K_START, 0, svg && svg <= SVG_svg ? EF_BLOCK : 0, *po)
                    : resolve(s, K_START, id, fl, *po);
    }
    t0 = o;

    /* the attributes of a tag that stays as it is matter only here */
    if (raw && id != E_script && id != E_style) goto verbatim;

    /* classify attributes; some decide the fate of the element's content */
    for (i = 0; i < nat; i++) {
        attr_t *a = &at[i];

        order[i] = (uint8_t) i;
        a->k = name_load(a->n0, (size_t) (a->n1 - a->n0), end);
        a->rank = bswap64(a->k.k0);
        a->kind = (uint8_t) attr_kind(a->k, a->n0, (size_t) (a->n1 - a->n0));
        if (UNLIKELY(a->cls & C_LT) && has_noscript_end(a->v0, (size_t) (a->v1 - a->v0))) raw = 1;
        if (a->kind == A_XMLNS) {
            size_t n = (size_t) (a->v1 - a->v0);

            a->drop = id == E_svg && (tf & FLICK_F_SVG_XMLNS)
                      && (a->n1 - a->n0 == 5 ? n == 26 && !memcmp(a->v0, "http://www.w3.org/2000/svg", 26)
                                             : n == 28 && !memcmp(a->v0, "http://www.w3.org/1999/xlink", 28));
        }
        if (foreign || !a->has_val) continue;
        if (a->kind == A_TYPE) {
            const uint8_t *v0 = a->v0, *v1 = a->v1;

            if (id == E_script) {
                stype = script_type(v0, v1);
                if (stype == ST_JSMIME && (tf & FLICK_F_ATTR_DEFAULT)) a->drop = 1;
            } else if (id == E_style || id == E_link) {
                trim(&v0, &v1);
                if (ci_eq(v0, (size_t) (v1 - v0), "text/css")) {
                    if (tf & FLICK_F_ATTR_DEFAULT) a->drop = 1;
                } else if (v1 > v0 && id == E_style) {
                    css_ok = 0;
                }
            }
        } else if (a->kind == A_LANG && id == E_script) {
            const uint8_t *v0 = a->v0, *v1 = a->v1;

            trim(&v0, &v1);
            if (ci_eq(v0, (size_t) (v1 - v0), "javascript")
                && (tf & FLICK_F_ATTR_DEFAULT))
                a->drop = 1;
        }
    }
    if (overflow) { raw = 1; stype = ST_OTHER; css_ok = 0; }

    if (UNLIKELY(raw)) {
    verbatim:
        memcpy(o, p, (size_t) (q - p));
        o += q - p;
        goto effects;
    }

    if ((tf & FLICK_F_SORT_ATTRS) && !tight && (!foreign || svg) && nat > 1) {
        unsigned j;

        for (i = 1; i < nat; i++) {
            uint8_t x = order[i];

            for (j = i; j > 0 && name_cmp(&at[order[j - 1]], &at[x]) > 0; j--)
                order[j] = order[j - 1];
            order[j] = x;
        }
    }

    *o++ = '<';
    o = lower ? put_lower(o, name, nlen, key) : put(o, name, nlen, end);

    {
        int need_sp = 1;

        for (i = 0; i < nat; i++) {
            attr_t        *a = &at[order[i]];
            size_t         an = (size_t) (a->n1 - a->n0);
            const uint8_t *v = a->v0;
            size_t         vlen = (size_t) (a->v1 - a->v0);
            int            moved = 0, stale = 0, safe;
            uint8_t        quote = a->quote;
            unsigned       cls = a->cls;

            if (UNLIKELY(a->drop)) continue;
            if (need_sp || !tight) *o++ = ' ';
            o = lower ? put_lower(o, a->n0, an, a->k) : put(o, a->n0, an, end);
            last_unq = 0;
            need_sp = 1;
            if (!a->has_val) continue;

            /*
             * "a &quot;b&quot;" becomes 'a "b"'. This comes first, so that a
             * style or event attribute is minified in the same pass; the
             * minifiers below then work in place, which they can because
             * they never write past the byte they have just read.
             */
            if (quote && vlen >= 4 && (cls & C_AMP)
                && (tf & (FLICK_F_ATTR_ENTITIES | FLICK_F_ENTITIES)))
            {
                int     all = (tf & FLICK_F_ENTITIES) != 0, seen = 0;
                uint8_t other = (quote == '"') ? '\'' : '"';
                size_t  nl = vlen;

                /* wrapped in the other quote, unless that is in there already */
                if ((tf & FLICK_F_ATTR_ENTITIES) && !(cls & (quote == '"' ? C_SQ : C_DQ))) {
                    nl = decode_refs(v, vlen, other, all, o + 2, &seen);
                    v = o + 2;
                    moved = 1;
                    if (seen & REF_OTHER) quote = other;
                }
                /* it stays as it was; its references to `other` can go then */
                if (all && quote != other && (!moved || (seen & REF_WRAP))) {
                    nl = decode_refs(v, nl, quote, all, o + 2, &seen);
                    v = o + 2;
                    moved = 1;
                }
                if (nl < vlen) {
                    vlen = nl;
                    flick_dsp.attr_span(v, vlen, &CLS_ATTR, quote, &cls);
                }
            }

            if ((!foreign || svg) && vlen) {
                switch (a->kind) {
                case A_D: case A_POINTS:
                    if ((tf & FLICK_F_SVG_PATH) && !moved
                        && (a->kind == A_D ? svg == SVG_path : svg > SVG_path && svg <= SVG_polyline))
                    {
                        size_t vl = svg_numbers(v, vlen, o + 2, a->kind == A_POINTS, quote ? ' ' : ',');

                        /* Pages often carry their icons a second time, in a script
                           or as JSON. A path that hardly shrinks is worth more as
                           an exact copy: 500 bytes on the corpus, after brotli. */
                        if (vl && vl + vlen / 50 < vlen) {
                            v = o + 2;
                            vlen = vl;
                            moved = stale = 1;
                        }
                    }
                    break;
                case A_CLASS:
                    if ((cls & C_WS) && (tf & (FLICK_F_ATTR_CLASS | FLICK_F_SORT_CLASS))) {
                        size_t vl = vlen;

                        vlen = class_value(v, vlen, o + 2,
                                           (tf & FLICK_F_SORT_CLASS) != 0);
                        v = o + 2;
                        moved = 1;
                        /* only spaces are left, if anything */
                        cls &= ~C_WS;
                        if (vlen == vl || memchr(v, ' ', vlen)) cls |= 0x08;
                    }
                    break;
                case A_STYLE:
                    if ((tf & FLICK_F_ATTR_CSS) && !(cls & C_AMP)) {
                        cssmin   c;
                        uint8_t *e;

                        css_init(&c, 0);
                        e = css_feed(&c, v, v + vlen, o + 2);
                        e = css_finish(&c, e, 1);
                        v = o + 2;
                        vlen = (size_t) (e - v);
                        moved = stale = 1;
                    }
                    break;
                case A_ON:
                    if ((tf & FLICK_F_ATTR_JS) && !(cls & C_AMP)) {
                        jsmin    j;
                        uint8_t *e;

                        js_init(&j, s->f & ~FLICK_F_KEEP_BANG);
                        e = js_feed(&j, v, v + vlen, o + 2);
                        e = js_finish(&j, e);
                        v = o + 2;
                        vlen = (size_t) (e - v);
                        moved = stale = 1;
                    }
                    break;
                }
            }

            if (vlen == 0) {
                if (a->quote && !(tf & FLICK_F_ATTR_EMPTY)) {
                    *o++ = '='; *o++ = a->quote; *o++ = a->quote;
                    need_sp = 0;
                }
                continue;
            }
            if (a->kind == A_BOOL && (tf & FLICK_F_ATTR_BOOL) && !foreign
                && vlen == an && !moved)
            {
                name16 x = name_load(v, vlen, end);

                if (x.k0 == a->k.k0 && x.k1 == a->k.k1) continue;
            }

            safe = !a->quote;
            if (!safe && (tf & FLICK_F_ATTR_QUOTES)) {
                if (stale) flick_dsp.attr_span(v, vlen, &CLS_ATTR, quote, &cls);
                /* the parser only minds whitespace, '>' and a leading quote */
                safe = (tf & FLICK_F_LENIENT)
                       ? !(cls & C_ENDS) && v[0] != '"' && v[0] != '\''
                       : !(cls & C_UNSAFE);
            }
            if (safe) {
                *o++ = '=';
                if (moved) { memmove(o, v, vlen); o += vlen; }
                else o = put(o, v, vlen, end);
                last_unq = 1;
            } else {
                o[0] = '=';
                o[1] = quote;
                if (!moved) put(o + 2, v, vlen, end);
                o[2 + vlen] = quote;
                o += vlen + 3;
                need_sp = 0;
            }
        }

        if (self_close && (foreign || !(tf & FLICK_F_SELF_CLOSE))) {
            if (last_unq) *o++ = ' ';
            *o++ = '/';
        }
        *o++ = '>';
    }

    /* reordering can cost a separator; a tag must never grow */
    if (UNLIKELY((size_t) (o - t0) > (size_t) (q - p))) {
        o = t0;
        memcpy(o, p, (size_t) (q - p));
        o += q - p;
    } else if (svg && svg < SVG_svg && !self_close && (tf & FLICK_F_SVG_CLOSE)) {
        /* the '>' waits: with the end tag right behind it, "/>" says it all */
        o--;
        s->half = (uint8_t) (1 + last_unq);
    }

effects:
    start_effects(s, id, fl,
                  name_key(id, key),
                  self_close, stype, css_ok);

    if (foreign) {
        if (overflow) s->svg_ok = 0;
        if (svg && svg <= SVG_svg) s->at_boundary = 1;
        if (svg && !self_close) svg_push(s, svg);
    } else if (id == E_svg && !self_close) {
        s->svg_ok = !overflow;
        s->nsvg = 0;
        svg_push(s, SVG_svg);
        if (!overflow) s->at_boundary = 1;
    }

    if (!foreign) {
        /* optional start tags without attributes wait for the next token */
        if (nat == 0 && !raw && (tf & FLICK_F_START_TAGS) && !s->stack_broken
            && !s->lt_prev
            && (id == E_html || id == E_head || id == E_body
                || (id == E_tbody
                    && ((s->last_kind == K_START && s->last_id == E_table)
                        || (s->last_kind == K_END
                            && (s->last_id == E_caption
                                || s->last_id == E_colgroup))))))
        {
            o = t0;
            s->held_start = (uint8_t) id;
        }
        s->last_kind = K_START;
        s->last_id = (uint8_t) id;
    }

    *po = o;
    return q;
}

/* what an end tag does to the open element stack; 1 if it closed something */
INLINE int
end_pop(flick *s, int id, unsigned fl, uint16_t key)
{
    int matched;

    /* a </p> inside a <button> does not reach the <p> around it */
    if (id == E_p && !s->nisland) return close_p(s);
    matched = st_pop_to(s, key);
    if (id == E_p && matched) s->p_open--;
    if (matched && (fl & EF_PRE) && s->pre_depth) s->pre_depth--;
    if (id == E_foreignobject && s->nisland)
        s->foreign_depth = s->island[--s->nisland];
    return matched;
}

INLINE void
end_mark(flick *s, int id, unsigned fl)
{
    if (fl & EF_BLOCK) s->at_boundary = 1;
    else if (!(fl & EF_TRANSP)) s->at_boundary = 0;
    s->last_kind = K_END;
    s->last_id = (uint8_t) id;
}

/* the counterpart of start_effects(), for the rare ways through end_tag() */
static void
end_effects(flick *s, int id, unsigned fl, uint16_t key)
{
    if (s->foreign_depth) {
        if (fl & EF_FOREIGN) s->foreign_depth--;
        s->at_boundary = 0;
        s->last_kind = K_END;
        s->last_id = 0;
    } else {
        end_pop(s, id, fl, key);
        end_mark(s, id, fl);
    }
}

static const uint8_t *
end_tag(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po)
{
    const uint8_t *q = p + 2, *name = q, *e;
    name16         key;
    uint8_t       *o = *po;
    size_t         nlen;
    int            id, matched, top, wait;
    unsigned       fl, inner;

    while (q < end && !(T[*q] & T_NAMEEND)) q++;
    if (UNLIKELY(q == end)) { s->fs = F_TAGNAME; return NULL; }
    nlen = (size_t) (q - name);
    s->fs = F_TAGNAME;
    e = LIKELY(*q == '>') ? q + 1 : tag_find_end(s, q, end);
    if (!e) return NULL;

    key = name_load(name, nlen, end);
    id = el_lookup(key);
    fl = EL[id].fl;

    if (UNLIKELY((size_t) (e - p) > s->cfg.max_tag)) {
        o = resolve(s, K_TEXT, 0, 0, o);
        memcpy(o, p, (size_t) (e - p));
        o += e - p;
        end_effects(s, id, fl, name_key(id, key));
        s->svg_ok = 0;
        *po = o;
        return e;
    }

    if (UNLIKELY(s->foreign_depth)) {
        int svg = svg_tag(s, key, 1), shape = svg && svg <= SVG_svg, half = 0;

        if (svg && s->half && !s->ws_pending) {
            half = s->half;
            s->half = 0;
        }
        o = resolve(s, K_END, 0, shape ? EF_BLOCK : 0, o);
        if (half) {
            if (half == 2) *o++ = ' ';
            *o++ = '/';
        } else {
            *o++ = '<'; *o++ = '/';
            o = put(o, name, nlen, end);
        }
        *o++ = '>';
        end_effects(s, id, fl, 0);
        s->at_boundary = shape && s->foreign_depth;
        *po = o;
        return e;
    }

    top = id && !s->stack_broken && ST_TOP(s) == id;
    wait = (s->f & FLICK_F_LENIENT) && top && (fl & (EF_ORD | EF_LDROP))
           && !((fl & EF_OMIT) && (s->f & FLICK_F_END_TAGS))
           && ((s->f & FLICK_F_LOWERCASE) || !memcmp(name, EL[id].name, nlen));
    s->pend_next = wait && s->wsmode == FLICK_WS_AGGRESSIVE
                   && !s->held_end && !s->held_start;
    /* the content of a button is a box of its own */
    inner = top && id == E_button ? EF_BLOCK : fl & EF_BLOCK;
    o = resolve(s, K_END, id, fl | inner, o);
    matched = end_pop(s, id, fl, name_key(id, key));

    if (UNLIKELY(!(s->f & TAG_FEATURES))) {
        memcpy(o, p, (size_t) (e - p));
        end_mark(s, id, fl);
        *po = o + (e - p);
        return e;
    }
    if (wait) {
        /* wait and see whether the next end tag makes this one unnecessary */
        while (s->npend == PEND_MAX || (s->npend && s->pend_bytes + nlen + 4 > PEND_BYTES))
            o = pend_shift(s, o);
        s->pend_ws[s->npend] = s->ws_keep;
        s->pend_in[s->npend] = s->omit_in;
        s->pend[s->npend++] = (uint8_t) id;
        s->pend_bytes = (uint8_t) (s->pend_bytes + nlen + 4);
        end_mark(s, id, fl);
        *po = o;
        return e;
    }

    /*
     * This tag is written or held: the waiting ones are judged against it.
     * Not so for </body> and </html>, where resolve() left them waiting.
     */
    memset(&s->settle_in, 0, sizeof(s->settle_in));
    if (s->npend && !closes_nothing(s, id)) {
        o = pend_settle(s, (top && (fl & (EF_LPOP | EF_ORD))) ? id : 0, o);
        /* whitespace that stood before a dropped tag now stands before this one */
        if (s->settle_ws && !inner) *o++ = s->settle_ws;
    }

    if (!s->no_hold && (fl & EF_OMIT) && (s->f & FLICK_F_END_TAGS) && !s->stack_broken
               && !s->lt_prev
               /* "<li><pre></li><li>": without the end tag the second item
                  would land inside the pre */
               && !(s->pop_over && (id == E_li || id == E_dd || id == E_dt))
               && (matched || id == E_head || id == E_body || id == E_html))
    {
        s->held_end = (uint8_t) id;
        s->held_in = s->settle_in;
        idset_or(&s->held_in, &s->omit_in);
    } else {
        *o++ = '<'; *o++ = '/';
        o = ((s->f & FLICK_F_LOWERCASE) && id != E_foreignobject)
            ? put_lower(o, name, nlen, key) : put(o, name, nlen, end);
        *o++ = '>';
    }

    end_mark(s, id, fl);
    *po = o;
    return e;
}

/*
 * A tag longer than max_tag is never buffered: what has been collected is
 * passed on as it is and the rest follows in M_VTAG. Its effects on the
 * stream state are applied once its end is seen.
 */
COLD uint8_t *
vtag_begin(flick *s, uint8_t *o)
{
    const uint8_t *c = s->carry, *name, *q, *end = c + s->clen;
    name16         key;
    int            is_end = (c[1] == '/'), id;

    name = c + (is_end ? 2 : 1);
    q = name;
    while (q < end && !(T[*q] & T_NAMEEND)) q++;
    key = name_load(name, (size_t) (q - name), end);
    id = el_lookup(key);

    o = resolve(s, K_TEXT, 0, 0, o);
    memcpy(o, c, s->clen);
    o += s->clen;
    s->vt_last = c[s->clen - 1];
    s->clen = 0;
    s->vt_end = (uint8_t) is_end;
    s->vt_id = (uint8_t) id;
    s->vt_key = name_key(id, key);
    s->mode = M_VTAG;
    return o;
}

COLD void
vtag_finish(flick *s, int self_close)
{
    int      id = s->vt_id;
    unsigned fl = EL[id].fl;

    s->mode = M_DATA;
    s->svg_ok = 0;
    if (s->vt_end) {
        end_effects(s, id, fl, s->vt_key);
    } else {
        int foreign = s->foreign_depth > 0;

        start_effects(s, id, fl, s->vt_key, self_close, ST_OTHER, 0);
        if (!foreign) {
            s->last_kind = K_START;
            s->last_id = (uint8_t) id;
        }
    }
}

/* ------------------------------------------------------------------ */
/* raw text                                                            */

/* the script goes on as a stream, starting with what was collected */
static uint8_t *
script_flush(flick *s, uint8_t *o)
{
    if (s->raw_kind != R_SCRIPT) return o;
    s->raw_kind = R_JS;
    o = js_feed(&s->js, s->script, s->script + s->script_len, o);
    s->script_len = 0;
    return o;
}

/* 0 if it does not fit */
static int
script_add(flick *s, const uint8_t *p, size_t n)
{
    size_t len = s->script_len + n;

    if (len > s->cfg.max_script || !room(&s->script, &s->script_cap, len)) return 0;
    memcpy(s->script + s->script_len, p, n);
    s->script_len = len;
    return 1;
}

/* the script is complete */
static uint8_t *
script_end(flick *s, uint8_t *o)
{
    size_t   n;
    uint8_t *b = flick_js_rewrite(s->script, s->script_len, s->script_how, &n);

    if (!b) return script_flush(s, o);
    s->raw_kind = R_JS;
    s->script_len = 0;
    if (s->script_cap > 65536) {   /* not until the end of a slow response */
        free(s->script);
        s->script = NULL;
        s->script_cap = 0;
    }
    o = js_feed(&s->js, b, b + n, o);
    free(b);
    return o;
}

static uint8_t *
raw_emit(flick *s, const uint8_t *p, const uint8_t *end, uint8_t *o)
{
    switch (s->raw_kind) {
    case R_SCRIPT:
        if (script_add(s, p, (size_t) (end - p))) return o;
        o = script_flush(s, o);
        /* fall through */
    case R_JS:
        return js_feed(&s->js, p, end, o);
    case R_CSS:
        return css_feed(&s->css, p, end, o);
    case R_JSON:
        while (p < end) {
            uint8_t c = *p;

            if (s->json_str && !s->json_esc.held) {
                size_t n = flick_dsp.copy_until(o, p, (size_t) (end - p), &SET_JSON);

                o += n; p += n;
                esc_note(&s->json_esc, o, n);
                if (p == end) break;
                c = *p;
            }
            if (s->json_str && (s->json_esc.held || c == '\\')) {
                p = esc_run(&s->json_esc, p, end, &o);
                continue;
            }
            if (c == '"') {
                s->json_str = !s->json_str;
                s->json_esc.prev = c;
            } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                p++;
                continue;
            } else if (c == '<') {
                /* no JSON: hands off, or "< /script" becomes an end tag */
                s->raw_kind = R_VERB;
                break;
            }
            *o++ = c;
            p++;
        }
        break;
    case R_TITLE:
        for (; p < end; p++) {
            if (ISWS(*p)) { s->ws_pending = s->title_started; continue; }
            if (s->ws_pending) { *o++ = ' '; s->ws_pending = 0; }
            *o++ = *p;
            s->title_started = 1;
        }
        return o;
    }
    memcpy(o, p, (size_t) (end - p));
    return o + (end - p);
}

static uint8_t *
raw_finish(flick *s, uint8_t *o)
{
    if (s->raw_kind == R_SCRIPT) o = script_end(s, o);
    switch (s->raw_kind) {
    case R_JS: o = js_finish(&s->js, o); break;
    case R_CSS: o = css_finish(&s->css, o, 0); break;
    case R_JSON: o = esc_flush(&s->json_esc, o); break;
    case R_TITLE: s->ws_pending = 0; break;
    }
    s->raw_kind = R_VERB;
    return o;
}

/* 0 mismatch, 1 match, 2 input ended inside a possible match */
static int
pm(const uint8_t *p, size_t avail, const char *lit, size_t n)
{
    size_t i, m = avail < n ? avail : n;

    for (i = 0; i < m; i++) {
        if (LOW[p[i]] != (uint8_t) lit[i]) return 0;
    }
    return avail < n ? 2 : 1;
}

static const uint8_t *
raw_run(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po, int final,
        int *need)
{
    uint8_t    *o = *po;
    const char *nm = EL[s->raw_id].name;
    size_t      L = EL[s->raw_id].len;

    while (p < end) {
        const uint8_t *q;
        size_t         avail;
        int            r;

        if (!s->raw_esc) {
            q = memchr(p, '<', (size_t) (end - p));
            /* only "</" and "<!" can mean something here */
            while (q && q + 1 < end && q[1] != '/' && !(q[1] == '!' && s->raw_script))
                q = memchr(q + 1, '<', (size_t) (end - q) - 1);
        } else {
            for (q = p; q < end && *q != '<' && *q != '-'; q++) { }
            if (q == end) q = NULL;
        }
        if (!q) { o = raw_emit(s, p, end, o); p = end; break; }
        if (q > p) { o = raw_emit(s, p, q, o); p = q; }
        avail = (size_t) (end - p);

        if (*p == '-') {
            if (avail < 3 && !final && (avail == 1 || p[1] == '-')) {
                *need = 1;
                break;
            }
            if (avail >= 3 && p[1] == '-' && p[2] == '>') {
                s->raw_esc = 0;
                o = raw_emit(s, p, p + 3, o);
                p += 3;
            } else {
                o = raw_emit(s, p, p + 1, o);
                p++;
            }
            continue;
        }

        if (avail < 2) {
            if (!final) { *need = 1; break; }
        } else if (p[1] == '/') {
            r = pm(p + 2, avail - 2, nm, L);
            if (r == 1) {
                if (avail < L + 3) r = 2;
                else if (!(T[p[L + 2]] & T_NAMEEND)) r = 0;
            }
            if (r == 2 && !final) { *need = 1; break; }
            if (r == 1) {
                if (s->raw_esc == 2) {
                    s->raw_esc = 1;
                } else {
                    o = raw_finish(s, o);
                    s->mode = M_DATA;
                    break;
                }
            }
        } else if (s->raw_script) {
            if (s->raw_esc == 0) {
                r = pm(p + 1, avail - 1, "!--", 3);
                if (r == 2 && !final) { *need = 1; break; }
                if (r == 1) {
                    /* script data escaped: from here on nothing may change */
                    s->raw_esc = 1;
                    o = script_flush(s, o);
                    if (s->raw_kind == R_JS) o = js_go_verbatim(&s->js, o);
                    else { o = esc_flush(&s->json_esc, o); s->raw_kind = R_VERB; }
                }
            } else if (s->raw_esc == 1) {
                r = pm(p + 1, avail - 1, "script", 6);
                if (r == 1) {
                    if (avail < 8) r = 2;
                    else if (!(T[p[7]] & T_NAMEEND)) r = 0;
                }
                if (r == 2 && !final) { *need = 1; break; }
                if (r == 1) s->raw_esc = 2;
            }
        }
        o = raw_emit(s, p, p + 1, o);
        p++;
    }
    *po = o;
    return p;
}

/* ------------------------------------------------------------------ */
/* comments                                                            */

#define COMMENT_WINDOW FLICK_KEEP_LEN

static const uint8_t *
comment_open(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po, int final)
{
    const uint8_t *c = p + 4, *k;
    size_t         avail = (size_t) (end - c), win, i;
    int            keep = 0, ctl = 0, lt = s->lt;
    uint8_t       *o = *po;

    if (avail < COMMENT_WINDOW && !final) return NULL;
    win = avail < COMMENT_WINDOW ? avail : COMMENT_WINDOW;

    if (s->cfg.flags & FLICK_F_CONTROL) {
        for (k = c; k < c + win && ISWS(*k); k++) { }
        if ((size_t) (c + win - k) >= 19 && !memcmp(k, "flickschusterei:off", 19)) ctl = 1;
        else if ((size_t) (c + win - k) >= 18 && !memcmp(k, "flickschusterei:on", 18)
                 && (k + 18 == c + win || !(T[k[18]] & T_CSSID)))
            ctl = 2;
    }

    if (ctl) {
        o = resolve(s, K_COMMENT, 0, 0, o);
        if (ctl == 1) {
            s->off = 1;
            s->f = 0;
            s->wsmode = FLICK_WS_OFF;
            s->cmode = FLICK_COMMENTS_KEEP;
        } else {
            s->off = 0;
            s->f = s->cfg.flags;
            s->wsmode = s->fmt_lost && s->cfg.whitespace == FLICK_WS_AGGRESSIVE ? FLICK_WS_COLLAPSE : s->cfg.whitespace;
            s->cmode = s->cfg.comments;
        }
        keep = lt;
    } else if (lt || s->cmode == FLICK_COMMENTS_KEEP) {
        keep = 1;
    } else {
        for (i = 0; i < s->cfg.nkeep && !keep; i++) {
            size_t n = s->cfg.keep_len[i];

            if (n && n <= win && !memcmp(c, s->cfg.keep[i], n)) keep = 1;
        }
        if (!keep && s->cmode == FLICK_COMMENTS_SAFE) {
            /*
             * Prose comments start with a space. Markers written by
             * frameworks for hydration ("<!--$-->", "<!---->", "<!--[-->",
             * "<!-- -->", "<!-- ko -->") do not, or are blank.
             */
            for (k = c; k < c + win && ISWS(*k); k++) { }
            if (k == c) keep = 1;
            else if (k == c + win) keep = win < COMMENT_WINDOW;
            else keep = *k == '-' || ((size_t) (c + win - k) >= 3
                                      && ((k[0] == 'k' && k[1] == 'o' && ISWS(k[2])) || !memcmp(k, "/ko", 3)));
        }
    }

    s->mode = M_COMMENT;
    s->ckeep = (uint8_t) keep;
    s->cst = CM_START;
    s->cd = 0;
    s->cb = 0;
    if (keep) {
        o = resolve(s, K_COMMENT, 0, 0, o);
        memcpy(o, "<!--", 4);
        o += 4;
        s->last_kind = K_COMMENT;
    }
    *po = o;
    return c;
}

static const uint8_t *
comment_run(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po)
{
    uint8_t *o = *po;
    int      keep = s->ckeep;

    while (p < end) {
        uint8_t c = *p;

        if (s->cst == CM_BODY && s->cd == 0 && c != '-') {
            const uint8_t *q = memchr(p, '-', (size_t) (end - p));

            if (!q) q = end;
            if (keep) { memcpy(o, p, (size_t) (q - p)); o += q - p; }
            p = q;
            s->cb = 0;
            continue;
        }
        p++;
        if (keep) *o++ = c;
        switch (s->cst) {
        case CM_START:
            if (c == '>') goto done;
            if (c == '-') { s->cst = CM_STARTDASH; break; }
            s->cst = CM_BODY;
            break;
        case CM_STARTDASH:
            if (c == '>') goto done;
            s->cst = CM_BODY;
            if (c == '-') s->cd = 2;
            break;
        default:
            if (c == '-') {
                if (s->cb) { s->cd = 1; s->cb = 0; }
                else if (s->cd < 2) s->cd++;
            } else if (c == '>' && s->cd == 2) {
                goto done;
            } else if (c == '!' && s->cd == 2 && !s->cb) {
                s->cb = 1;
            } else {
                s->cd = 0;
                s->cb = 0;
            }
        }
    }
    *po = o;
    return p;

done:
    s->mode = M_DATA;
    *po = o;
    return p;
}

/* ------------------------------------------------------------------ */
/* text                                                                */

/*
 * Does the text written in [o0, o) end inside something like "&am" or "&#3"?
 * A run that is all letters and digits continues whatever came before it.
 */
static void
text_tail(flick *s, const uint8_t *o0, const uint8_t *o)
{
    while (o > o0 && ((T[o[-1]] & (T_ALPHA | T_DIGIT)) || o[-1] == '#')) o--;
    if (o > o0) s->lt = (o[-1] == '&');
}

/* rewrite them in what was just written to [b, o); returns the new end */
static uint8_t *
text_refs(uint8_t *b, uint8_t *o)
{
    uint8_t *a = memchr(b, '&', (size_t) (o - b)), *d, *n;
    size_t   i;

    if (!a) return o;
    for (d = a; a < o; ) {
        /* a is at an ampersand */
        i = text_ref(a, o);
        if (i < N_TEXT_REFS) {
            *d++ = TEXT_REFS[i].c;
            a += TEXT_REFS[i].len;
        } else {
            *d++ = *a++;
        }
        n = memchr(a, '&', (size_t) (o - a));
        if (!n) n = o;
        memmove(d, a, (size_t) (n - a));
        d += n - a;
        a = n;
    }
    return d;
}

/*
 * The input ends here, but not the document. How many of the last bytes are
 * the beginning of one of those references? They have to wait for the rest,
 * or the output would depend on where the chunks happen to end.
 */
static size_t
text_ref_tail(const uint8_t *p0, const uint8_t *end)
{
    size_t k, i;

    for (k = 1; k <= 5 && k <= (size_t) (end - p0); k++) {
        uint8_t c = *(end - k);

        if (c == '&') {
            for (i = 0; i < N_TEXT_REFS; i++)
                if (k < TEXT_REFS[i].len && !memcmp(end - k, TEXT_REFS[i].s, k)) return k;
            return 0;
        }
        if (!((T[c] & (T_ALPHA | T_DIGIT)) || c == '#')) return 0;
    }
    return 0;
}

static const uint8_t *
text_run(flick *s, const uint8_t *p, const uint8_t *end, uint8_t **po, int final)
{
    uint8_t       *o = *po, *o0;
    const uint8_t *p0 = p;
    unsigned       amp = 0;

    if (UNLIKELY(s->half)) { *o++ = '>'; s->half = 0; }
    o0 = o;

    if (s->wsmode == FLICK_WS_OFF || s->pre_depth) {
        if (NEEDS_RESOLVE(s)) o = resolve(s, ISWS(*p) ? K_WS : K_TEXT, 0, 0, o);
        for (;;) {
            size_t n = flick_dsp.copy_until(o, p, (size_t) (end - p), &SET_TEXT);

            o += n;
            p += n;
            if (p == end || *p == '<') break;
            amp = 1;
            *o++ = *p++;
        }
        s->at_boundary = 0;
        s->last_kind = K_TEXT;
        goto refs;
    }

    for (;;) {
        if (ISWS(*p)) {
            size_t  n = 1;
            uint8_t nl;

            /* nearly always a single space */
            while (p + n < end && ISWS(p[n])) n++;
            nl = (s->f & FLICK_F_KEEP_NEWLINES) && memchr(p, '\n', n);
            p += n;
            if (!s->ignorable_ws
                && !(s->wsmode == FLICK_WS_AGGRESSIVE && s->at_boundary))
            {
                s->ws_pending = 1;
                s->ws_nl |= nl;
            }
            if (p == end || *p == '<') break;
        }
        if (s->held_end | s->held_start | s->ignorable_ws | s->ws_nl | s->npend) {
            o = resolve(s, K_TEXT, 0, 0, o);
        } else if (s->ws_pending) {
            s->ws_pending = 0;
            *o++ = ' ';
        }
        /*
         * From here on a single space between two words is copied as it is,
         * so the stretch up to the next real decision goes out in one piece.
         * An ampersand interrupts it only to be noticed.
         */
        do {
            size_t n;

            amp |= *p == '&';
            *o++ = *p++;
            n = flick_dsp.text_copy(o, p, (size_t) (end - p));
            o += n;
            p += n;
        } while (p < end && *p == '&');
        s->at_boundary = 0;
        s->last_kind = K_TEXT;
        if (p == end || *p == '<') break;
    }

refs:
    if (!(amp | s->lt)) { *po = o; return p; }   /* no reference in sight */
    if (s->f & FLICK_F_ENTITIES) {
        if (p == end && !final) {
            size_t k = text_ref_tail(p0, end);

            p -= k;
            o -= k;
        }
        o = text_refs(o0, o);
    }
    text_tail(s, o0, o);
    *po = o;
    return p;
}

/* ------------------------------------------------------------------ */
/* driver                                                              */

/*
 * Consume as much of [buf, buf+len) as possible. Returns the number of bytes
 * consumed; anything left is an incomplete token (s->ckind says which kind).
 * With final set everything is consumed.
 */
static size_t
run(flick *s, const uint8_t *buf, size_t len, uint8_t **po, int final)
{
    const uint8_t *p = buf, *end = buf + len, *r;
    uint8_t       *o = *po;
    size_t         avail;

    if (s->bof) {
        if (len < 3 && !final && len > 0 && buf[0] == 0xef) {
            s->ckind = CK_SMALL;
            return 0;
        }
        s->bof = 0;
        if (len >= 3 && buf[0] == 0xef && buf[1] == 0xbb && buf[2] == 0xbf) {
            memcpy(o, buf, 3);
            o += 3;
            p += 3;
        }
    }

    while (p < end) {
        switch (s->mode) {

        case M_DATA:
            if (*p != '<') {
                p = text_run(s, p, end, &o, final);
                if (p < end && *p != '<') goto small;   /* half a reference */
                break;
            }
            avail = (size_t) (end - p);
            if (avail < 2) {
                if (!final) goto small;
                goto literal;
            }
            if (ISALPHA(p[1])) {
                r = start_tag(s, p, end, &o);
                if (!r) goto tag_incomplete;
                p = r;
                break;
            }
            if (p[1] == '/') {
                if (avail < 3) {
                    if (!final) goto small;
                    goto bogus;
                }
                if (ISALPHA(p[2])) {
                    r = end_tag(s, p, end, &o);
                    if (!r) goto tag_incomplete;
                    p = r;
                    break;
                }
                /* "</>" is nothing to the parser and is dropped */
                if (p[2] == '>' && !s->lt && !s->off) { p += 3; break; }
                goto bogus;
            }
            if (p[1] == '!') {
                if (avail < 4 && !final) goto small;
                if (avail >= 4 && p[2] == '-' && p[3] == '-') {
                    r = comment_open(s, p, end, &o, final);
                    if (!r) goto small;
                    p = r;
                    break;
                }
                if (s->foreign_depth) {
                    size_t m = avail - 2 < 7 ? avail - 2 : 7;

                    if (!memcmp(p + 2, "[CDATA[", m)) {
                        if (m < 7 && !final) goto small;
                        if (m == 7) {
                            o = resolve(s, K_TEXT, 0, 0, o);
                            s->at_boundary = 0;
                            s->last_kind = K_TEXT;
                            s->mode = M_CDATA;
                            s->cd = 0;
                            break;
                        }
                    }
                } else if (s->f & FLICK_F_LOWERCASE) {
                    int m = pm(p + 2, avail - 2, "doctype", 7);

                    if (m == 2 && !final) goto small;
                    if (m == 1) {
                        o = resolve(s, K_COMMENT, 0, 0, o);
                        s->last_kind = K_COMMENT;
                        s->mode = M_COPY_GT;
                        memcpy(o, "<!doctype", 9);
                        o += 9;
                        p += 9;
                        break;
                    }
                }
                goto bogus;
            }
            if (p[1] == '?') goto bogus;

        literal:
            o = resolve(s, K_TEXT, 0, 0, o);
            *o++ = '<';
            p++;
            s->lt = 1;
            s->at_boundary = 0;
            s->last_kind = K_TEXT;
            break;

        bogus:
            o = resolve(s, K_COMMENT, 0, 0, o);
            s->last_kind = K_COMMENT;
            s->mode = M_COPY_GT;
            break;

        tag_incomplete:
            if (!final) { s->ckind = CK_TAG; goto out; }
            /* EOF inside a tag: the parser drops it, we just hand it over */
            o = resolve(s, K_TEXT, 0, 0, o);
            memcpy(o, p, (size_t) (end - p));
            o += end - p;
            p = end;
            break;

        small:
            s->ckind = CK_SMALL;
            goto out;

        case M_RAW:
            {
                int need = 0;

                p = raw_run(s, p, end, &o, final, &need);
                if (need) { s->ckind = CK_SMALL; goto out; }
            }
            break;

        case M_COMMENT:
            p = comment_run(s, p, end, &o);
            break;

        case M_COPY_GT:
            r = memchr(p, '>', (size_t) (end - p));
            if (r) { r++; s->mode = M_DATA; } else r = end;
            memcpy(o, p, (size_t) (r - p));
            o += r - p;
            p = r;
            break;

        case M_CDATA:
            while (p < end) {
                uint8_t c = *p++;

                *o++ = c;
                if (c == ']') { if (s->cd < 2) s->cd++; }
                else if (c == '>' && s->cd == 2) { s->mode = M_DATA; break; }
                else s->cd = 0;
            }
            break;

        case M_VTAG:
            r = tag_find_end(s, p, end);
            if (r) {
                uint8_t before = (r - p >= 2) ? r[-2] : s->vt_last;

                vtag_finish(s, before == '/' && s->fs_end == F_BEFORE_NAME);
            } else {
                r = end;
                s->vt_last = end[-1];
            }
            memcpy(o, p, (size_t) (r - p));
            o += r - p;
            p = r;
            break;

        default: /* M_PLAIN */
            memcpy(o, p, (size_t) (end - p));
            o += end - p;
            p = end;
        }
    }

out:
    *po = o;
    return (size_t) (p - buf);
}

static int
carry_add(flick *s, const uint8_t *p, size_t n)
{
    if (!room(&s->carry, &s->ccap, s->clen + n)) return 0;
    memmove(s->carry + s->clen, p, n);
    s->clen += n;
    return 1;
}

size_t
flick_feed(flick *s, const uint8_t *in, size_t n, uint8_t *out)
{
    const uint8_t *p = in, *end = in + n;
    uint8_t       *o = out;
    size_t         used, take, cl;

    if (s->passthru) goto pass;

    while (s->clen && p < end) {
        if (s->ckind == CK_TAG) {
            const uint8_t *k;

            if (s->clen > s->cfg.max_tag) {
                o = vtag_begin(s, o);
                break;
            }
            k = tag_find_end(s, p, end);
            take = (size_t) ((k ? k : end) - p);
            if (!k && s->clen + take > s->cfg.max_tag) {
                /* too long and still open: the rest is copied in M_VTAG */
                size_t fit = s->cfg.max_tag + 1 - s->clen;

                if (!carry_add(s, p, fit)) goto oom;
                p += fit;
                s->fs = F_TAGNAME;
                /* from the name on: the '/' of an end tag does not end one */
                tag_find_end(s, s->carry + (s->carry[1] == '/' ? 2 : 1), s->carry + s->clen);
                o = vtag_begin(s, o);
                break;
            }
            if (!carry_add(s, p, take)) goto oom;
            p += take;
            if (!k) return (size_t) (o - out);
        } else {
            take = (size_t) (end - p) < 64 ? (size_t) (end - p) : 64;
            if (!carry_add(s, p, take)) goto oom;
            p += take;
        }
        cl = s->clen;
        s->clen = 0;
        used = run(s, s->carry, cl, &o, 0);
        if (used < cl) {
            memmove(s->carry, s->carry + used, cl - used);
            s->clen = cl - used;
        }
    }

    if (p < end) {
        used = run(s, p, (size_t) (end - p), &o, 0);
        p += used;
        if (p < end && !carry_add(s, p, (size_t) (end - p))) goto oom;
    }
    return (size_t) (o - out);

oom:
    o = resolve(s, K_TEXT, 0, 0, o);
    s->passthru = 1;
    memcpy(o, s->carry, s->clen);
    o += s->clen;
    s->clen = 0;

pass:
    memcpy(o, p, (size_t) (end - p));
    return (size_t) (o - out) + (size_t) (end - p);
}

size_t
flick_finish(flick *s, uint8_t *out)
{
    uint8_t *o = out;

    if (s->passthru) return 0;
    if (s->clen) {
        size_t cl = s->clen;

        s->clen = 0;
        run(s, s->carry, cl, &o, 1);
    }
    if (s->mode == M_RAW) o = raw_finish(s, o);
    o = resolve(s, K_EOF, 0, 0, o);
    return (size_t) (o - out);
}
