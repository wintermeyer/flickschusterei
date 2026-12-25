/*
 * mod_flickschusterei - minifies HTML responses on the fly (Apache httpd 2.4).
 *
 * The same streaming core as the nginx module (../src/flick.c), wrapped in an
 * output filter. The filter sits just below CONTENT_SET, so it sees the
 * document after mod_include and mod_substitute and before mod_deflate and
 * mod_brotli.
 */
#include "httpd.h"
#include "http_config.h"
#include "http_core.h"
#include "http_log.h"
#include "http_protocol.h"
#include "http_request.h"
#include "util_filter.h"
#include "apr_buckets.h"
#include "apr_lib.h"
#include "apr_strings.h"
#include "apr_tables.h"

#include <stdlib.h>

#include "flick.h"

module AP_MODULE_DECLARE_DATA flickschusterei_module;

#define FLICKSCHUSTEREI_FILTER "FLICKSCHUSTEREI"
#define PIECE 65536   /* a mapped file comes as one bucket of megabytes */

static const struct {
    const char *name;
    apr_uint32_t bit;
} features[] = {
#define X(id, f) { #id, f },
    FLICK_FEATURES(X)
#undef X
    { NULL, 0 }
};

typedef struct {
    int                 enable;      /* -1 unset */
    int                 level;       /* -1 unset */
    int                 whitespace;  /* -1 unset */
    int                 comments;    /* -1 unset */
    apr_uint32_t        on, off;     /* feature bits switched explicitly */
    apr_size_t          max_tag;     /* 0 unset */
    apr_size_t          max_script;  /* plus 1, 0 unset */
    apr_array_header_t *keep;        /* const char * */
    apr_array_header_t *types;       /* const char * */
} flickschusterei_conf;

typedef struct {
    flick                *s;
    apr_bucket_brigade *bb;
} flickschusterei_ctx;

static void *
create_conf(apr_pool_t *p, char *dir)
{
    flickschusterei_conf *c = apr_pcalloc(p, sizeof(*c));

    (void) dir;
    c->enable = c->level = c->whitespace = c->comments = -1;
    return c;
}

static void *
merge_conf(apr_pool_t *p, void *basev, void *addv)
{
    flickschusterei_conf *base = basev, *add = addv, *c = apr_pcalloc(p, sizeof(*c));

    c->enable = add->enable != -1 ? add->enable : base->enable;
    c->level = add->level != -1 ? add->level : base->level;
    c->whitespace = add->whitespace != -1 ? add->whitespace : base->whitespace;
    c->comments = add->comments != -1 ? add->comments : base->comments;
    c->on = (base->on & ~add->off) | add->on;
    c->off = (base->off & ~add->on) | add->off;
    c->max_tag = add->max_tag ? add->max_tag : base->max_tag;
    c->max_script = add->max_script ? add->max_script : base->max_script;
    c->keep = add->keep ? add->keep : base->keep;
    c->types = add->types ? add->types : base->types;
    return c;
}

static void
build_cfg(const flickschusterei_conf *c, flick_cfg *cfg)
{
    int i;

    flick_cfg_default(cfg);
    if (c->level != -1) flick_cfg_level(cfg, c->level);
    cfg->flags = (cfg->flags | c->on) & ~c->off;
    if (c->whitespace != -1) cfg->whitespace = (uint8_t) c->whitespace;
    if (c->comments != -1) cfg->comments = (uint8_t) c->comments;
    if (c->max_tag) cfg->max_tag = (uint32_t) c->max_tag;
    if (c->max_script) cfg->max_script = (uint32_t) (c->max_script - 1);
    if (c->keep) {
        for (i = 0; i < c->keep->nelts && i < FLICK_MAX_KEEP; i++) {
            cfg->keep[i] = APR_ARRAY_IDX(c->keep, i, const char *);
            cfg->keep_len[i] = (uint8_t) strlen(cfg->keep[i]);
        }
        cfg->nkeep = (uint8_t) i;
    }
}

static int
type_matches(const flickschusterei_conf *c, const char *ct)
{
    apr_size_t n;
    int        i;

    if (!ct) return 0;
    for (n = 0; ct[n] && ct[n] != ';' && !apr_isspace(ct[n]); n++) { }
    if (!c->types) return n == 9 && !strncasecmp(ct, "text/html", 9);
    for (i = 0; i < c->types->nelts; i++) {
        const char *t = APR_ARRAY_IDX(c->types, i, const char *);

        if (strlen(t) == n && !strncasecmp(ct, t, n)) return 1;
    }
    return 0;
}

static apr_status_t
destroy_stream(void *data)
{
    flick_destroy(data);
    return APR_SUCCESS;
}

static void
append(flickschusterei_ctx *ctx, ap_filter_t *f, uint8_t *buf, apr_size_t n)
{
    if (n == 0) { free(buf); return; }
    APR_BRIGADE_INSERT_TAIL(ctx->bb,
        apr_bucket_heap_create((const char *) buf, n, free, f->c->bucket_alloc));
}

static apr_status_t
flickschusterei_filter(ap_filter_t *f, apr_bucket_brigade *bb)
{
    request_rec    *r = f->r;
    flickschusterei_ctx *ctx = f->ctx;
    apr_status_t    rv;

    if (APR_BRIGADE_EMPTY(bb)) return APR_SUCCESS;

    if (!ctx) {
        flickschusterei_conf *conf = ap_get_module_config(r->per_dir_config,
                                                     &flickschusterei_module);
        const char      *enc, *etag;
        flick_cfg          cfg;

        enc = apr_table_get(r->headers_out, "Content-Encoding");
        if (!enc) enc = apr_table_get(r->err_headers_out, "Content-Encoding");

        if (r->main || r->status < 200
            || r->status == HTTP_NO_CONTENT || r->status == HTTP_NOT_MODIFIED
            || (enc && *enc && strcasecmp(enc, "identity"))
            || (r->content_encoding && *r->content_encoding)
            || apr_table_get(r->headers_out, "Content-Range")
            || apr_table_get(r->subprocess_env, "no-flickschusterei")
            || !type_matches(conf, r->content_type))
        {
            ap_remove_output_filter(f);
            return ap_pass_brigade(f->next, bb);
        }

        ctx = f->ctx = apr_pcalloc(r->pool, sizeof(*ctx));
        build_cfg(conf, &cfg);
        ctx->s = flick_create(&cfg);
        if (!ctx->s) return APR_ENOMEM;
        apr_pool_cleanup_register(r->pool, ctx->s, destroy_stream,
                                  apr_pool_cleanup_null);
        ctx->bb = apr_brigade_create(r->pool, f->c->bucket_alloc);

        apr_table_unset(r->headers_out, "Content-Length");
        apr_table_unset(r->headers_out, "Content-MD5");
        apr_table_unset(r->headers_out, "Accept-Ranges");
        etag = apr_table_get(r->headers_out, "ETag");
        if (etag && etag[0] == '"') {
            apr_table_setn(r->headers_out, "ETag",
                           apr_pstrcat(r->pool, "W/", etag, NULL));
        }
    }

    while (!APR_BRIGADE_EMPTY(bb)) {
        apr_bucket *e = APR_BRIGADE_FIRST(bb);
        const char *data;
        apr_size_t  len, n;
        uint8_t    *buf;

        if (APR_BUCKET_IS_EOS(e)) {
            buf = malloc(flick_bound(ctx->s, 0));
            if (!buf) return APR_ENOMEM;
            append(ctx, f, buf, flick_finish(ctx->s, buf));
            APR_BUCKET_REMOVE(e);
            APR_BRIGADE_INSERT_TAIL(ctx->bb, e);
            ap_remove_output_filter(f);
            rv = ap_pass_brigade(f->next, ctx->bb);
            apr_brigade_cleanup(ctx->bb);
            return rv;
        }

        if (APR_BUCKET_IS_METADATA(e)) {
            APR_BUCKET_REMOVE(e);
            APR_BRIGADE_INSERT_TAIL(ctx->bb, e);
            if (APR_BUCKET_IS_FLUSH(e)) {
                rv = ap_pass_brigade(f->next, ctx->bb);
                apr_brigade_cleanup(ctx->bb);
                if (rv != APR_SUCCESS) return rv;
            }
            continue;
        }

        rv = apr_bucket_read(e, &data, &len, APR_BLOCK_READ);
        if (rv != APR_SUCCESS) return rv;
        if (len > PIECE && apr_bucket_split(e, PIECE) == APR_SUCCESS) len = PIECE;
        if (len) {
            buf = malloc(flick_bound(ctx->s, len));
            if (!buf) return APR_ENOMEM;
            n = flick_feed(ctx->s, (const uint8_t *) data, len, buf);
            append(ctx, f, buf, n);
        }
        apr_bucket_delete(e);
        if (len == PIECE && !APR_BRIGADE_EMPTY(ctx->bb)) {
            rv = ap_pass_brigade(f->next, ctx->bb);
            apr_brigade_cleanup(ctx->bb);
            if (rv != APR_SUCCESS) return rv;
        }
    }

    if (APR_BRIGADE_EMPTY(ctx->bb)) return APR_SUCCESS;
    rv = ap_pass_brigade(f->next, ctx->bb);
    apr_brigade_cleanup(ctx->bb);
    return rv;
}

static void
insert_filter(request_rec *r)
{
    flickschusterei_conf *conf = ap_get_module_config(r->per_dir_config,
                                                 &flickschusterei_module);

    if (conf->enable == 1) ap_add_output_filter(FLICKSCHUSTEREI_FILTER, NULL, r, r->connection);
}

static const char *
set_enable(cmd_parms *cmd, void *cv, int on)
{
    (void) cmd;
    ((flickschusterei_conf *) cv)->enable = on;
    return NULL;
}

static const char *
set_level(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;

    (void) cmd;
    if (!strcasecmp(v, "safe")) c->level = FLICK_LEVEL_SAFE;
    else if (!strcasecmp(v, "standard")) c->level = FLICK_LEVEL_STANDARD;
    else if (!strcasecmp(v, "max")) c->level = FLICK_LEVEL_MAX;
    else return "FlickschustereiLevel takes safe, standard or max";
    return NULL;
}

static const char *
set_whitespace(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;

    (void) cmd;
    if (!strcasecmp(v, "off")) c->whitespace = FLICK_WS_OFF;
    else if (!strcasecmp(v, "collapse")) c->whitespace = FLICK_WS_COLLAPSE;
    else if (!strcasecmp(v, "aggressive")) c->whitespace = FLICK_WS_AGGRESSIVE;
    else return "FlickschustereiWhitespace takes off, collapse or aggressive";
    return NULL;
}

static const char *
set_comments(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;

    (void) cmd;
    if (!strcasecmp(v, "keep")) c->comments = FLICK_COMMENTS_KEEP;
    else if (!strcasecmp(v, "safe")) c->comments = FLICK_COMMENTS_SAFE;
    else if (!strcasecmp(v, "all")) c->comments = FLICK_COMMENTS_ALL;
    else return "FlickschustereiComments takes keep, safe or all";
    return NULL;
}

static const char *
set_feature(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;
    int              i, on = 1;

    if (*v == '-') { on = 0; v++; }
    else if (*v == '+') v++;
    for (i = 0; features[i].name; i++) {
        if (!strcasecmp(v, features[i].name)) {
            if (on) { c->on |= features[i].bit; c->off &= ~features[i].bit; }
            else { c->off |= features[i].bit; c->on &= ~features[i].bit; }
            return NULL;
        }
    }
    return apr_pstrcat(cmd->pool, "FlickschustereiFeatures: unknown feature ", v, NULL);
}

static const char *
add_keep(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;

    if (!*v || strlen(v) > 32) return "FlickschustereiKeepComment prefixes are 1 to 32 bytes long";
    if (!c->keep) c->keep = apr_array_make(cmd->pool, 4, sizeof(const char *));
    if (c->keep->nelts == FLICK_MAX_KEEP) return "too many FlickschustereiKeepComment prefixes";
    APR_ARRAY_PUSH(c->keep, const char *) = v;
    return NULL;
}

static const char *
add_type(cmd_parms *cmd, void *cv, const char *v)
{
    flickschusterei_conf *c = cv;

    if (!c->types) c->types = apr_array_make(cmd->pool, 4, sizeof(const char *));
    APR_ARRAY_PUSH(c->types, const char *) = v;
    return NULL;
}

static const char *
set_max_tag(cmd_parms *cmd, void *cv, const char *v)
{
    apr_int64_t n = apr_atoi64(v);

    (void) cmd;
    if (n < 256 || n > 0x7fffffff) return "FlickschustereiMaxTagSize is a number of bytes, at least 256";
    ((flickschusterei_conf *) cv)->max_tag = (apr_size_t) n;
    return NULL;
}

static const char *
set_max_script(cmd_parms *cmd, void *cv, const char *v)
{
    apr_int64_t n = apr_atoi64(v);

    (void) cmd;
    if (n < 0 || n > 0x7fffffff || *v < '0' || *v > '9') return "FlickschustereiMaxScriptSize is a number of bytes";
    ((flickschusterei_conf *) cv)->max_script = (apr_size_t) n + 1;
    return NULL;
}

#define CTX (RSRC_CONF | ACCESS_CONF | OR_FILEINFO)

static const command_rec commands[] = {
    AP_INIT_FLAG("Flickschusterei", set_enable, NULL, CTX,
                 "On to minify HTML responses"),
    AP_INIT_TAKE1("FlickschustereiLevel", set_level, NULL, CTX,
                  "safe (default), standard or max"),
    AP_INIT_TAKE1("FlickschustereiWhitespace", set_whitespace, NULL, CTX,
                  "off, collapse or aggressive, instead of what the level says"),
    AP_INIT_TAKE1("FlickschustereiComments", set_comments, NULL, CTX,
                  "keep, safe or all, instead of what the level says"),
    AP_INIT_ITERATE("FlickschustereiFeatures", set_feature, NULL, CTX,
                    "+name or -name for each feature to switch"),
    AP_INIT_ITERATE("FlickschustereiKeepComment", add_keep, NULL, CTX,
                    "comment prefixes that are never removed"),
    AP_INIT_ITERATE("FlickschustereiTypes", add_type, NULL, CTX,
                    "content types to process (default text/html)"),
    AP_INIT_TAKE1("FlickschustereiMaxTagSize", set_max_tag, NULL, CTX,
                  "bytes buffered for a single tag (default 262144)"),
    AP_INIT_TAKE1("FlickschustereiMaxScriptSize", set_max_script, NULL, CTX,
                  "bytes buffered for a script to rewrite (default 1048576)"),
    { NULL, { NULL }, NULL, 0, RAW_ARGS, NULL }
};

static void
register_hooks(apr_pool_t *p)
{
    (void) p;
    flick_global_init();
    ap_register_output_filter(FLICKSCHUSTEREI_FILTER, flickschusterei_filter, NULL,
                              AP_FTYPE_CONTENT_SET - 1);
    ap_hook_insert_filter(insert_filter, NULL, NULL, APR_HOOK_LAST);
}

AP_DECLARE_MODULE(flickschusterei) = {
    STANDARD20_MODULE_STUFF,
    create_conf,
    merge_conf,
    NULL,
    NULL,
    commands,
    register_hooks
#if defined(AP_MODULE_FLAG_NONE)
    , AP_MODULE_FLAG_NONE
#endif
};
