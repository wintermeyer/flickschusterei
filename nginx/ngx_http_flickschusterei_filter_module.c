/*
 * ngx_http_flickschusterei_filter_module - minifies HTML responses on the fly.
 *
 * A thin shell around the streaming core in ../src/flick.c: every in-memory
 * buffer of the response body is fed through flick_feed() into one output
 * buffer of flick_bound() bytes. Only an unfinished tag is held back, and a
 * script where js_rename or js_syntax is on, so flushes and slow upstreams
 * keep streaming.
 */
#include <ngx_config.h>
#include <ngx_core.h>
#include <ngx_http.h>

#include "flick.h"

enum {
#define X(id, f, lv) FLICKSCHUSTEREI_FEAT_##id,
    FLICK_FEATURES(X)
#undef X
    FLICKSCHUSTEREI_NFEAT
};

static const uint32_t  ngx_http_flickschusterei_feature_bits[FLICKSCHUSTEREI_NFEAT] = {
#define X(id, f, lv) f,
    FLICK_FEATURES(X)
#undef X
};


typedef struct {
    ngx_flag_t                 enable;
    ngx_uint_t                 level;
    ngx_uint_t                 whitespace;
    ngx_uint_t                 comments;
    size_t                     max_tag;
    size_t                     max_script;
    ngx_flag_t                 feat[FLICKSCHUSTEREI_NFEAT];
    ngx_array_t               *keep;        /* of ngx_str_t */
    ngx_http_complex_value_t  *bypass;
    ngx_hash_t                 types;
    ngx_array_t               *types_keys;
    flick_cfg                    cfg;
} ngx_http_flickschusterei_conf_t;


typedef struct {
    flick          *s;
    ngx_chain_t  *free;
    ngx_chain_t  *busy;
    off_t         in;
    off_t         out;
    uint64_t      ns;          /* spent in the minifier */
    unsigned      done:1;
} ngx_http_flickschusterei_ctx_t;


static ngx_int_t ngx_http_flickschusterei_header_filter(ngx_http_request_t *r);
static ngx_int_t ngx_http_flickschusterei_body_filter(ngx_http_request_t *r,
    ngx_chain_t *in);
static void *ngx_http_flickschusterei_create_conf(ngx_conf_t *cf);
static char *ngx_http_flickschusterei_merge_conf(ngx_conf_t *cf, void *parent,
    void *child);
static ngx_int_t ngx_http_flickschusterei_add_variables(ngx_conf_t *cf);
static ngx_int_t ngx_http_flickschusterei_init(ngx_conf_t *cf);
static char *ngx_http_flickschusterei_keep(ngx_conf_t *cf, ngx_command_t *cmd,
    void *conf);


#define X(name, v) { ngx_string(#name), v },
static ngx_conf_enum_t  ngx_http_flickschusterei_level[] = {
    FLICK_LEVELS(X)
    { ngx_null_string, 0 }
};

static ngx_conf_enum_t  ngx_http_flickschusterei_whitespace[] = {
    FLICK_WS_MODES(X)
    { ngx_null_string, 0 }
};

static ngx_conf_enum_t  ngx_http_flickschusterei_comments[] = {
    FLICK_COMMENT_MODES(X)
    { ngx_null_string, 0 }
};
#undef X

#define FLICKSCHUSTEREI_CTX                                                        \
    NGX_HTTP_MAIN_CONF|NGX_HTTP_SRV_CONF|NGX_HTTP_LOC_CONF|NGX_HTTP_LIF_CONF

static ngx_command_t  ngx_http_flickschusterei_commands[] = {

    { ngx_string("flickschusterei"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_FLAG,
      ngx_conf_set_flag_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, enable),
      NULL },

    { ngx_string("flickschusterei_types"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_1MORE,
      ngx_http_types_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, types_keys),
      &ngx_http_html_default_types[0] },

    { ngx_string("flickschusterei_level"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_conf_set_enum_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, level),
      &ngx_http_flickschusterei_level },

    { ngx_string("flickschusterei_whitespace"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_conf_set_enum_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, whitespace),
      &ngx_http_flickschusterei_whitespace },

    { ngx_string("flickschusterei_comments"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_conf_set_enum_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, comments),
      &ngx_http_flickschusterei_comments },

    { ngx_string("flickschusterei_keep_comment"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_1MORE,
      ngx_http_flickschusterei_keep,
      NGX_HTTP_LOC_CONF_OFFSET,
      0,
      NULL },

    { ngx_string("flickschusterei_max_tag_size"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_conf_set_size_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, max_tag),
      NULL },

    { ngx_string("flickschusterei_max_script_size"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_conf_set_size_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, max_script),
      NULL },

    { ngx_string("flickschusterei_bypass"),
      FLICKSCHUSTEREI_CTX|NGX_CONF_TAKE1,
      ngx_http_set_complex_value_slot,
      NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(ngx_http_flickschusterei_conf_t, bypass),
      NULL },

#define X(id, f, lv)                                                          \
    { ngx_string("flickschusterei_" #id),                                          \
      FLICKSCHUSTEREI_CTX|NGX_CONF_FLAG,                                           \
      ngx_conf_set_flag_slot,                                                 \
      NGX_HTTP_LOC_CONF_OFFSET,                                               \
      offsetof(ngx_http_flickschusterei_conf_t, feat)                              \
          + FLICKSCHUSTEREI_FEAT_##id * sizeof(ngx_flag_t),                        \
      NULL },
    FLICK_FEATURES(X)
#undef X

      ngx_null_command
};


static ngx_http_module_t  ngx_http_flickschusterei_filter_module_ctx = {
    ngx_http_flickschusterei_add_variables,     /* preconfiguration */
    ngx_http_flickschusterei_init,              /* postconfiguration */

    NULL,                                  /* create main configuration */
    NULL,                                  /* init main configuration */

    NULL,                                  /* create server configuration */
    NULL,                                  /* merge server configuration */

    ngx_http_flickschusterei_create_conf,       /* create location configuration */
    ngx_http_flickschusterei_merge_conf         /* merge location configuration */
};


ngx_module_t  ngx_http_flickschusterei_filter_module = {
    NGX_MODULE_V1,
    &ngx_http_flickschusterei_filter_module_ctx, /* module context */
    ngx_http_flickschusterei_commands,          /* module directives */
    NGX_HTTP_MODULE,                       /* module type */
    NULL,                                  /* init master */
    NULL,                                  /* init module */
    NULL,                                  /* init process */
    NULL,                                  /* init thread */
    NULL,                                  /* exit thread */
    NULL,                                  /* exit process */
    NULL,                                  /* exit master */
    NGX_MODULE_V1_PADDING
};


static ngx_http_output_header_filter_pt  ngx_http_next_header_filter;
static ngx_http_output_body_filter_pt    ngx_http_next_body_filter;


static void
ngx_http_flickschusterei_cleanup(void *data)
{
    ngx_http_flickschusterei_ctx_t  *ctx = data;

    flick_destroy(ctx->s);
    ctx->s = NULL;
}


static ngx_int_t
ngx_http_flickschusterei_header_filter(ngx_http_request_t *r)
{
    ngx_str_t                    val;
    ngx_pool_cleanup_t          *cln;
    ngx_http_flickschusterei_ctx_t   *ctx;
    ngx_http_flickschusterei_conf_t  *conf;

    conf = ngx_http_get_module_loc_conf(r, ngx_http_flickschusterei_filter_module);

    if (!conf->enable
        || r != r->main
        || r->headers_out.status < NGX_HTTP_OK
        || r->headers_out.status == NGX_HTTP_NO_CONTENT
        || r->headers_out.status == NGX_HTTP_NOT_MODIFIED
        || r->headers_out.content_length_n == 0
        || (r->headers_out.content_encoding
            && r->headers_out.content_encoding->value.len)
        || ngx_http_test_content_type(r, &conf->types) == NULL)
    {
        return ngx_http_next_header_filter(r);
    }

    if (conf->bypass) {
        if (ngx_http_complex_value(r, conf->bypass, &val) != NGX_OK) {
            return NGX_ERROR;
        }

        if (val.len && (val.len != 1 || val.data[0] != '0')) {
            return ngx_http_next_header_filter(r);
        }
    }

    /* a HEAD response gets the same headers as the GET it stands for */
    ngx_http_clear_content_length(r);
    ngx_http_clear_accept_ranges(r);
    ngx_http_weak_etag(r);

    if (r->header_only) {
        return ngx_http_next_header_filter(r);
    }

    ctx = ngx_pcalloc(r->pool, sizeof(ngx_http_flickschusterei_ctx_t));
    if (ctx == NULL) {
        return NGX_ERROR;
    }

    cln = ngx_pool_cleanup_add(r->pool, 0);
    if (cln == NULL) {
        return NGX_ERROR;
    }

    ctx->s = flick_create(&conf->cfg);
    if (ctx->s == NULL) {
        return NGX_ERROR;
    }

    cln->handler = ngx_http_flickschusterei_cleanup;
    cln->data = ctx;

    ngx_http_set_ctx(r, ctx, ngx_http_flickschusterei_filter_module);

    r->filter_need_in_memory = 1;
    r->main_filter_need_in_memory = 1;

    return ngx_http_next_header_filter(r);
}


/* a clock for $flickschusterei_time_ms: two reads for each buffer */
static ngx_inline uint64_t
ngx_http_flickschusterei_ns(void)
{
#if (NGX_HAVE_CLOCK_MONOTONIC)
    struct timespec  ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000 + (uint64_t) ts.tv_nsec;
#else
    struct timeval  tv;

    ngx_gettimeofday(&tv);
    return (uint64_t) tv.tv_sec * 1000000000 + (uint64_t) tv.tv_usec * 1000;
#endif
}


/* an output buffer of at least size bytes, recycled from ctx->free if possible */
static ngx_chain_t *
ngx_http_flickschusterei_get_buf(ngx_http_request_t *r,
    ngx_http_flickschusterei_ctx_t *ctx, size_t size)
{
    ngx_buf_t     *b;
    ngx_chain_t   *cl, **ll;

    for (ll = &ctx->free; *ll; ll = &(*ll)->next) {
        cl = *ll;
        b = cl->buf;

        if (b->start && (size_t) (b->end - b->start) >= size) {
            *ll = cl->next;
            cl->next = NULL;
            b->pos = b->start;
            b->last = b->start;
            b->flush = 0;
            b->last_buf = 0;
            b->sync = 0;
            return cl;
        }
    }

    cl = ngx_alloc_chain_link(r->pool);
    if (cl == NULL) {
        return NULL;
    }

    /* the size varies with the split tag at hand; with some room to spare the
       buffer will do for the next call as well */
    cl->buf = ngx_create_temp_buf(r->pool, ngx_align(size + 2048, 4096));
    if (cl->buf == NULL) {
        return NULL;
    }

    cl->buf->tag = (ngx_buf_tag_t) &ngx_http_flickschusterei_filter_module;
    cl->next = NULL;

    return cl;
}


static ngx_int_t
ngx_http_flickschusterei_body_filter(ngx_http_request_t *r, ngx_chain_t *in)
{
    size_t                      size, n;
    uint64_t                    t0;
    ngx_int_t                   rc;
    ngx_buf_t                  *b, *ob;
    ngx_chain_t                *cl, *out, **ll, *nl;
    ngx_http_flickschusterei_ctx_t  *ctx;

    ctx = ngx_http_get_module_ctx(r, ngx_http_flickschusterei_filter_module);

    if (ctx == NULL || ctx->done || ctx->s == NULL) {
        return ngx_http_next_body_filter(r, in);
    }

    out = NULL;
    ll = &out;

    for (cl = in; cl; cl = cl->next) {
        b = cl->buf;

        if (!ngx_buf_in_memory(b) && !ngx_buf_special(b)) {
            /* never expected because of filter_need_in_memory */
            ngx_log_error(NGX_LOG_ALERT, r->connection->log, 0,
                          "flickschusterei: buffer not in memory");
            return NGX_ERROR;
        }

        size = ngx_buf_in_memory(b) ? (size_t) (b->last - b->pos) : 0;

        if (size == 0 && !b->last_buf && !b->flush && !b->sync
            && !b->last_in_chain)
        {
            continue;
        }

        nl = ngx_http_flickschusterei_get_buf(r, ctx,
                 flick_bound(ctx->s, size) + (b->last_buf ? FLICK_SLACK + size : 0));
        if (nl == NULL) {
            return NGX_ERROR;
        }

        ob = nl->buf;
        t0 = ngx_http_flickschusterei_ns();

        if (size) {
            n = flick_feed(ctx->s, b->pos, size, ob->last);
            ob->last += n;
            ctx->in += size;
            b->pos = b->last;
        }

        if (b->last_buf) {
            /* flick_bound(s, 0) after the feed is at most FLICK_SLACK + what was fed */
            ob->last += flick_finish(ctx->s, ob->last);
            ob->last_buf = 1;
            ctx->done = 1;
        }

        ctx->ns += ngx_http_flickschusterei_ns() - t0;
        ctx->out += ob->last - ob->pos;

        ob->flush = b->flush;
        ob->last_in_chain = b->last_in_chain;

        if (ob->last == ob->pos) {
            if (!(ob->last_buf || ob->flush || ob->last_in_chain || b->sync)) {
                nl->next = ctx->free;
                ctx->free = nl;
                continue;
            }

            ob->sync = 1;
            ob->temporary = 0;

        } else {
            ob->temporary = 1;
        }

        *ll = nl;
        ll = &nl->next;

        if (ctx->done) {
            break;
        }
    }

    if (out == NULL && ctx->busy == NULL) {
        return NGX_OK;
    }

    rc = ngx_http_next_body_filter(r, out);

    ngx_chain_update_chains(r->pool, &ctx->free, &ctx->busy, &out,
                            (ngx_buf_tag_t) &ngx_http_flickschusterei_filter_module);

    return rc;
}


static ngx_int_t
ngx_http_flickschusterei_variable(ngx_http_request_t *r,
    ngx_http_variable_value_t *v, uintptr_t data)
{
    off_t                       n;
    uint64_t                    us;
    ngx_http_flickschusterei_ctx_t  *ctx;

    ctx = ngx_http_get_module_ctx(r, ngx_http_flickschusterei_filter_module);

    if (ctx == NULL) {
        v->not_found = 1;
        return NGX_OK;
    }

    v->data = ngx_pnalloc(r->pool, NGX_OFF_T_LEN + 4);
    if (v->data == NULL) {
        return NGX_ERROR;
    }

    switch (data) {
    case 0:
        v->len = ngx_sprintf(v->data, "%O", ctx->in) - v->data;
        break;
    case 1:
        v->len = ngx_sprintf(v->data, "%O", ctx->out) - v->data;
        break;
    case 3:
        /* percent of the bytes that came in, before any compression */
        if (ctx->in == 0) {
            v->not_found = 1;
            return NGX_OK;
        }
        n = (ctx->in - ctx->out) * 1000 / ctx->in;
        v->len = ngx_sprintf(v->data, "%s%O.%O", n < 0 ? "-" : "",
                             ngx_abs(n) / 10, ngx_abs(n) % 10) - v->data;
        break;
    case 4:
        us = ctx->ns / 1000;
        v->len = ngx_sprintf(v->data, "%uL.%03uL", us / 1000, us % 1000) - v->data;
        break;
    default:
        /* like $gzip_ratio: original size divided by the new size */
        if (ctx->out == 0) {
            v->not_found = 1;
            return NGX_OK;
        }
        n = ctx->in * 100 / ctx->out;
        v->len = ngx_sprintf(v->data, "%O.%02O", n / 100, n % 100) - v->data;
    }

    v->valid = 1;
    v->no_cacheable = 1;
    v->not_found = 0;

    return NGX_OK;
}


static ngx_int_t
ngx_http_flickschusterei_add_variables(ngx_conf_t *cf)
{
    ngx_uint_t            i;
    ngx_http_variable_t  *var;

    static ngx_str_t  names[] = {
        ngx_string("flickschusterei_bytes_in"),
        ngx_string("flickschusterei_bytes_out"),
        ngx_string("flickschusterei_ratio"),
        ngx_string("flickschusterei_saved"),
        ngx_string("flickschusterei_time_ms")
    };

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        var = ngx_http_add_variable(cf, &names[i], NGX_HTTP_VAR_NOCACHEABLE);
        if (var == NULL) {
            return NGX_ERROR;
        }

        var->get_handler = ngx_http_flickschusterei_variable;
        var->data = i;
    }

    return NGX_OK;
}


static char *
ngx_http_flickschusterei_keep(ngx_conf_t *cf, ngx_command_t *cmd, void *conf)
{
    ngx_http_flickschusterei_conf_t  *scf = conf;

    ngx_str_t   *value, *s;
    ngx_uint_t   i;

    if (scf->keep == NULL) {
        scf->keep = ngx_array_create(cf->pool, 4, sizeof(ngx_str_t));
        if (scf->keep == NULL) {
            return NGX_CONF_ERROR;
        }
    }

    value = cf->args->elts;

    for (i = 1; i < cf->args->nelts; i++) {
        if (value[i].len == 0 || value[i].len > FLICK_KEEP_LEN) {
            ngx_conf_log_error(NGX_LOG_EMERG, cf, 0,
                               "flickschusterei_keep_comment prefix \"%V\" must be "
                               "1 to %d bytes long", &value[i], FLICK_KEEP_LEN);
            return NGX_CONF_ERROR;
        }

        if (scf->keep->nelts == FLICK_MAX_KEEP) {
            ngx_conf_log_error(NGX_LOG_EMERG, cf, 0,
                               "at most %d flickschusterei_keep_comment prefixes",
                               FLICK_MAX_KEEP);
            return NGX_CONF_ERROR;
        }

        s = ngx_array_push(scf->keep);
        if (s == NULL) {
            return NGX_CONF_ERROR;
        }

        *s = value[i];
    }

    return NGX_CONF_OK;
}


static void *
ngx_http_flickschusterei_create_conf(ngx_conf_t *cf)
{
    ngx_uint_t                   i;
    ngx_http_flickschusterei_conf_t  *conf;

    conf = ngx_pcalloc(cf->pool, sizeof(ngx_http_flickschusterei_conf_t));
    if (conf == NULL) {
        return NULL;
    }

    conf->enable = NGX_CONF_UNSET;
    conf->level = NGX_CONF_UNSET_UINT;
    conf->whitespace = NGX_CONF_UNSET_UINT;
    conf->comments = NGX_CONF_UNSET_UINT;
    conf->max_tag = NGX_CONF_UNSET_SIZE;
    conf->max_script = NGX_CONF_UNSET_SIZE;

    for (i = 0; i < FLICKSCHUSTEREI_NFEAT; i++) {
        conf->feat[i] = NGX_CONF_UNSET;
    }

    return conf;
}


static char *
ngx_http_flickschusterei_merge_conf(ngx_conf_t *cf, void *parent, void *child)
{
    ngx_http_flickschusterei_conf_t  *prev = parent;
    ngx_http_flickschusterei_conf_t  *conf = child;

    ngx_str_t   *s;
    ngx_uint_t   i;

    ngx_conf_merge_value(conf->enable, prev->enable, 0);
    ngx_conf_merge_uint_value(conf->level, prev->level, FLICK_LEVEL_SAFE);
    ngx_conf_merge_size_value(conf->max_tag, prev->max_tag, FLICK_MAX_TAG);
    ngx_conf_merge_size_value(conf->max_script, prev->max_script, FLICK_MAX_SCRIPT);

    if (conf->keep == NULL) {
        conf->keep = prev->keep;
    }

    if (conf->bypass == NULL) {
        conf->bypass = prev->bypass;
    }

    if (ngx_http_merge_types(cf, &conf->types_keys, &conf->types,
                             &prev->types_keys, &prev->types,
                             ngx_http_html_default_types)
        != NGX_OK)
    {
        return NGX_CONF_ERROR;
    }

    flick_cfg_default(&conf->cfg);
    flick_cfg_level(&conf->cfg, (int) conf->level);

    /*
     * What nobody has set stays unset, here and for the locations inside:
     * one of them may choose another level.
     */
    if (conf->whitespace == NGX_CONF_UNSET_UINT) {
        conf->whitespace = prev->whitespace;
    }

    if (conf->whitespace != NGX_CONF_UNSET_UINT) {
        conf->cfg.whitespace = (uint8_t) conf->whitespace;
    }

    if (conf->comments == NGX_CONF_UNSET_UINT) {
        conf->comments = prev->comments;
    }

    if (conf->comments != NGX_CONF_UNSET_UINT) {
        conf->cfg.comments = (uint8_t) conf->comments;
    }

    conf->cfg.max_tag = (uint32_t) ngx_min(conf->max_tag, 0x7fffffff);
    conf->cfg.max_script = (uint32_t) ngx_min(conf->max_script, 0x7fffffff);

    for (i = 0; i < FLICKSCHUSTEREI_NFEAT; i++) {
        if (conf->feat[i] == NGX_CONF_UNSET) {
            conf->feat[i] = prev->feat[i];
        }

        if (conf->feat[i] == NGX_CONF_UNSET) {
            continue;
        }

        if (conf->feat[i]) {
            conf->cfg.flags |= ngx_http_flickschusterei_feature_bits[i];
        } else {
            conf->cfg.flags &= ~ngx_http_flickschusterei_feature_bits[i];
        }
    }

    if (conf->keep) {
        s = conf->keep->elts;

        for (i = 0; i < conf->keep->nelts; i++) {
            conf->cfg.keep[i] = (const char *) s[i].data;
            conf->cfg.keep_len[i] = (uint8_t) s[i].len;
        }

        conf->cfg.nkeep = (uint8_t) conf->keep->nelts;
    }

    return NGX_CONF_OK;
}


static ngx_int_t
ngx_http_flickschusterei_init(ngx_conf_t *cf)
{
    flick_global_init();

    ngx_http_next_header_filter = ngx_http_top_header_filter;
    ngx_http_top_header_filter = ngx_http_flickschusterei_header_filter;

    ngx_http_next_body_filter = ngx_http_top_body_filter;
    ngx_http_top_body_filter = ngx_http_flickschusterei_body_filter;

    return NGX_OK;
}
