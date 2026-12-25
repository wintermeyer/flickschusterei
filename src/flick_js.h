/* Flickschusterei - rewrites a whole script. See flick_js.c */
#ifndef FLICK_JS_H
#define FLICK_JS_H

#include <stddef.h>
#include <stdint.h>

enum {
    FLICK_JS_MODULE = 1,   /* <script type=module> */
    FLICK_JS_RENAME = 2,   /* shorter names for local variables */
    FLICK_JS_SYNTAX = 4    /* "{a;}" -> "a", true -> !0, and the like */
};

/*
 * Returns the rewritten script in a buffer from malloc(), always
 * shorter than the original, or NULL if it should stay as it is.
 */
uint8_t *flick_js_rewrite(const uint8_t *s, size_t n, int what, size_t *out_n);

#endif
