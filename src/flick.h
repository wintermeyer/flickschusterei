/*
 * flick - streaming HTML flickschusterei core.
 *
 * A single-pass HTML minifier meant to sit inside a web server's output
 * filter chain. It buffers one tag at most, and one script (cfg.max_script)
 * if js_rename or js_syntax is on. No dependencies beyond libc.
 *
 * Contract: for every call the output is never longer than
 * flick_bound(s, n), so the caller sizes one buffer and the core writes
 * without bounds checks.
 */
#ifndef FLICK_H
#define FLICK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FLICK_VERSION "1.0.0"

/* whitespace modes */
#define FLICK_WS_OFF        0  /* text untouched */
#define FLICK_WS_COLLAPSE   1  /* runs of whitespace become one space */
#define FLICK_WS_AGGRESSIVE 2  /* collapse, and drop whitespace next to block-level tags */

/* comment modes */
#define FLICK_COMMENTS_KEEP 0
#define FLICK_COMMENTS_SAFE 1  /* drop "<!-- prose -->", keep marker-style comments */
#define FLICK_COMMENTS_ALL  2

/*
 * levels: what the settings above and the features below start from
 *   safe      comments and repeated whitespace in text; tags, scripts and
 *             styles stay as they are, byte for byte
 *   standard  whatever leaves valid HTML and the same DOM
 *   max       also whitespace next to blocks, `lenient`, `js_rewrite`, the
 *             other js_* and the svg_* features
 */
#define FLICK_LEVEL_NONE     0
#define FLICK_LEVEL_SAFE     1  /* the default */
#define FLICK_LEVEL_STANDARD 2
#define FLICK_LEVEL_MAX      3

/* the names of these values in directives and options */
#define FLICK_LEVELS(X) X(safe, FLICK_LEVEL_SAFE) X(standard, FLICK_LEVEL_STANDARD) X(max, FLICK_LEVEL_MAX)
#define FLICK_WS_MODES(X) X(off, FLICK_WS_OFF) X(collapse, FLICK_WS_COLLAPSE) X(aggressive, FLICK_WS_AGGRESSIVE)
#define FLICK_COMMENT_MODES(X) X(keep, FLICK_COMMENTS_KEEP) X(safe, FLICK_COMMENTS_SAFE) X(all, FLICK_COMMENTS_ALL)

/* feature flags */
#define FLICK_F_ATTR_QUOTES   0x0001u /* class="a" -> class=a */
#define FLICK_F_ATTR_EMPTY    0x0002u /* alt="" -> alt */
#define FLICK_F_ATTR_BOOL     0x0004u /* disabled="disabled" -> disabled */
#define FLICK_F_ATTR_DEFAULT  0x0008u /* drop type=text/javascript, type=text/css */
#define FLICK_F_ATTR_CLASS    0x0010u /* collapse whitespace inside class="" */
#define FLICK_F_ATTR_CSS      0x0020u /* minify style="" */
#define FLICK_F_ATTR_JS       0x0040u /* minify on*="" handlers */
#define FLICK_F_SELF_CLOSE    0x0080u /* <br /> -> <br> */
#define FLICK_F_END_TAGS      0x0100u /* omit optional end tags */
#define FLICK_F_START_TAGS    0x0200u /* omit optional <html>, <head>, <body>, <tbody> */
#define FLICK_F_CSS           0x0400u /* minify <style> */
#define FLICK_F_JS            0x0800u /* minify <script> */
#define FLICK_F_JSON          0x1000u /* minify JSON <script> blocks */
#define FLICK_F_KEEP_NEWLINES 0x2000u /* collapsed whitespace keeps a newline if it had one */
#define FLICK_F_KEEP_BANG     0x4000u /* keep / *! ... * / comments in CSS and JS */
#define FLICK_F_CONTROL       0x8000u /* honour <!--flickschusterei:off--> / <!--flickschusterei:on--> */

#define FLICK_F_SORT_ATTRS   0x10000u /* attributes in alphabetical order (helps gzip/brotli) */
#define FLICK_F_SORT_CLASS   0x20000u /* class names in alphabetical order */
#define FLICK_F_LOWERCASE    0x40000u /* lower-case tag and attribute names */
#define FLICK_F_ATTR_ENTITIES 0x80000u /* "a &quot;b&quot;" becomes 'a "b"' */

#define FLICK_F_ENTITIES    0x100000u /* &amp; &gt; &quot; &#39; become the character where that is safe */
#define FLICK_F_LENIENT     0x200000u /* lean on the parser's error recovery, see docs/transformations.md */
#define FLICK_F_JS_REWRITE  0x400000u /* {"a":1} -> {a:1} in JS; "\u002F" -> "/", "\u003C" -> "<" in JS and JSON */
#define FLICK_F_SVG_PATH    0x800000u /* shorter numbers in <path d> and <polygon points>, same values */
#define FLICK_F_SVG_XMLNS  0x1000000u /* drop the xmlns of an inline <svg>, which the parser ignores */
#define FLICK_F_SVG_CLOSE  0x2000000u /* <path></path> -> <path/> */
#define FLICK_F_JS_QUOTES  0x4000000u /* 'a' -> "a", "\"b\"" -> '"b"' in JS */
#define FLICK_F_JS_RENAME  0x8000000u /* shorter names for local variables; buffers the script */
#define FLICK_F_JS_SYNTAX  0x10000000u /* "{a;}" -> "a", true -> !0; buffers the script */

/* the names that directives and options are made of, and the lowest level
   that has the feature; 0 if none has it */
#define FLICK_FEATURES(X) \
    X(attr_quotes, FLICK_F_ATTR_QUOTES, FLICK_LEVEL_STANDARD) \
    X(attr_empty, FLICK_F_ATTR_EMPTY, FLICK_LEVEL_STANDARD) \
    X(attr_bool, FLICK_F_ATTR_BOOL, FLICK_LEVEL_STANDARD) \
    X(attr_default, FLICK_F_ATTR_DEFAULT, FLICK_LEVEL_STANDARD) \
    X(attr_class, FLICK_F_ATTR_CLASS, FLICK_LEVEL_STANDARD) \
    X(attr_css, FLICK_F_ATTR_CSS, FLICK_LEVEL_STANDARD) \
    X(attr_js, FLICK_F_ATTR_JS, FLICK_LEVEL_STANDARD) \
    X(self_close, FLICK_F_SELF_CLOSE, FLICK_LEVEL_STANDARD) \
    X(end_tags, FLICK_F_END_TAGS, FLICK_LEVEL_STANDARD) \
    X(start_tags, FLICK_F_START_TAGS, FLICK_LEVEL_STANDARD) \
    X(css, FLICK_F_CSS, FLICK_LEVEL_STANDARD) \
    X(js, FLICK_F_JS, FLICK_LEVEL_STANDARD) \
    X(json, FLICK_F_JSON, FLICK_LEVEL_STANDARD) \
    X(keep_newlines, FLICK_F_KEEP_NEWLINES, 0) \
    X(keep_bang_comments, FLICK_F_KEEP_BANG, 0) \
    X(control_comments, FLICK_F_CONTROL, FLICK_LEVEL_SAFE) \
    X(sort_attrs, FLICK_F_SORT_ATTRS, FLICK_LEVEL_STANDARD) \
    X(sort_class, FLICK_F_SORT_CLASS, 0) \
    X(lowercase, FLICK_F_LOWERCASE, FLICK_LEVEL_STANDARD) \
    X(attr_entities, FLICK_F_ATTR_ENTITIES, FLICK_LEVEL_STANDARD) \
    X(entities, FLICK_F_ENTITIES, FLICK_LEVEL_STANDARD) \
    X(lenient, FLICK_F_LENIENT, FLICK_LEVEL_MAX) \
    X(js_rewrite, FLICK_F_JS_REWRITE, FLICK_LEVEL_MAX) \
    X(svg_path, FLICK_F_SVG_PATH, FLICK_LEVEL_MAX) \
    X(svg_xmlns, FLICK_F_SVG_XMLNS, FLICK_LEVEL_MAX) \
    X(svg_close, FLICK_F_SVG_CLOSE, FLICK_LEVEL_MAX) \
    X(js_quotes, FLICK_F_JS_QUOTES, FLICK_LEVEL_MAX) \
    X(js_rename, FLICK_F_JS_RENAME, FLICK_LEVEL_MAX) \
    X(js_syntax, FLICK_F_JS_SYNTAX, FLICK_LEVEL_MAX)

#define FLICK_MAX_KEEP   8                /* prefixes of comments to keep */
#define FLICK_KEEP_LEN   40               /* and the longest of them */
#define FLICK_MAX_TAG    (256 * 1024)     /* the defaults of max_tag */
#define FLICK_MAX_SCRIPT (1024 * 1024)    /* and of max_script */

typedef struct {
    uint32_t    flags;
    uint8_t     whitespace;
    uint8_t     comments;
    uint32_t    max_tag;                 /* bytes buffered for one tag before it is passed verbatim */
    uint32_t    max_script;              /* longer scripts are neither renamed nor js_syntax'd */
    uint8_t     nkeep;                   /* comment prefixes that are always kept */
    uint8_t     keep_len[FLICK_MAX_KEEP];
    const char *keep[FLICK_MAX_KEEP];      /* not copied, must outlive the stream */
} flick_cfg;

typedef struct flick flick;

void   flick_global_init(void);            /* idempotent; call once at server start */

/*
 * The inner loops exist in C and in assembler (see flick_dsp.h); the best one
 * for the CPU is chosen in flick_global_init(). flick_set_cpu() narrows the
 * choice to the given FLICK_CPU_* flags, 0 meaning plain C. For tests and
 * benchmarks; not thread-safe. Both return the flags now in use.
 */
unsigned flick_cpu(void);
unsigned flick_set_cpu(unsigned flags);
void   flick_cfg_default(flick_cfg *cfg);
/* sets flags, whitespace and comments, and leaves the rest alone */
void   flick_cfg_level(flick_cfg *cfg, int level);

flick   *flick_create(const flick_cfg *cfg);
void   flick_destroy(flick *s);

/* Upper bound of the output of the next flick_feed(s, in, n, out) call;
 * flick_bound(s, 0) is the bound for flick_finish(). */
size_t flick_bound(const flick *s, size_t n);

/* what a call may write beyond the bytes it was fed and the unfinished tag
 * carried over: tags and a space that were waiting for the next token, and up
 * to 16 bytes of scratch behind the output, which short copies store blindly */
#define FLICK_SLACK 288

/* Both return the number of bytes written to out. */
size_t flick_feed(flick *s, const uint8_t *in, size_t n, uint8_t *out);
size_t flick_finish(flick *s, uint8_t *out);

/* 1 once the stream fell back to pass-through (out of memory). */
int    flick_degraded(const flick *s);

#ifdef __cplusplus
}
#endif

#endif
