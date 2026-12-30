// This file is used to test the streaming JSON writer.

#include "yyjson.h"
#include "yy_test_utils.h"

#if !YYJSON_DISABLE_STREAMING && !YYJSON_DISABLE_WRITER



/*==============================================================================
 * MARK: - Helper
 *============================================================================*/

// Growable byte buffer, also used as the write callback context.
typedef struct {
    char *dat;
    usize len;
    usize cap;
    usize calls;     // write callbacks seen
    usize max_chunk; // longest chunk seen
} test_sink;

static void sink_put(test_sink *s, const void *src, usize len) {
    if (s->len + len + 1 > s->cap) {
        usize cap = s->cap ? s->cap : 64;
        while (cap < s->len + len + 1) cap *= 2;
        s->dat = (char *)realloc(s->dat, cap);
        yy_assert(s->dat != NULL);
        s->cap = cap;
    }
    if (len) memcpy(s->dat + s->len, src, len);
    s->len += len;
    s->dat[s->len] = '\0';
}

static void sink_puts(test_sink *s, const char *str) {
    sink_put(s, str, strlen(str));
}

static void sink_free(test_sink *s) {
    free(s->dat);
    memset(s, 0, sizeof(*s));
}

static bool sink_write(void *ctx, const void *src, usize len) {
    test_sink *s = (test_sink *)ctx;
    s->calls++;
    if (len > s->max_chunk) s->max_chunk = len;
    sink_put(s, src, len);
    return true;
}

// Write callback that fails after `left` calls, or always if `ctx` is NULL.
typedef struct {
    usize left;
} sw_fail;

static bool fail_write(void *ctx, const void *src, usize len) {
    sw_fail *f = (sw_fail *)ctx;
    (void)src;
    (void)len;
    if (!f || !f->left) return false;
    f->left--;
    return true;
}

// Allocator that counts calls and fails after `left` calls or when a request
// exceeds `budget`. May wrap another allocator.
typedef struct {
    yyjson_alc *inner; // NULL for libc
    usize left;
    usize budget;
    usize calls;
} test_alc;

static void *test_alc_malloc(void *ctx, usize size) {
    test_alc *t = (test_alc *)ctx;
    t->calls++;
    if (!t->left || size > t->budget) return NULL;
    t->left--;
    return t->inner ? t->inner->malloc(t->inner->ctx, size) : malloc(size);
}

static void *test_alc_realloc(void *ctx, void *ptr, usize old, usize size) {
    test_alc *t = (test_alc *)ctx;
    t->calls++;
    if (!t->left || size > t->budget) return NULL;
    t->left--;
    return t->inner ? t->inner->realloc(t->inner->ctx, ptr, old, size) :
                      realloc(ptr, size);
}

static void test_alc_free(void *ctx, void *ptr) {
    test_alc *t = (test_alc *)ctx;
    if (t->inner) t->inner->free(t->inner->ctx, ptr);
    else free(ptr);
}

static void test_alc_init(yyjson_alc *alc, test_alc *ctx, yyjson_alc *inner,
                          usize left, usize budget) {
    ctx->inner = inner;
    ctx->left = left;
    ctx->budget = budget;
    ctx->calls = 0;
    alc->malloc = test_alc_malloc;
    alc->realloc = test_alc_realloc;
    alc->free = test_alc_free;
    alc->ctx = ctx;
}

// Pool buffer placed `off` bytes past an aligned base address.
typedef struct {
    char *mem;
    yyjson_alc alc;
} test_pool;

static void pool_init(test_pool *p, usize size, usize off) {
    p->mem = (char *)malloc(size + 16);
    yy_assert(p->mem != NULL);
    yy_assert(yyjson_alc_pool_init(&p->alc, p->mem + off, size));
}

static void pool_free(test_pool *p) {
    free(p->mem);
}

#if YYJSON_WRITER_DEPTH_LIMIT
#   define SW_DEPTH_OK(n) ((usize)(n) <= (usize)YYJSON_WRITER_DEPTH_LIMIT)
#else
#   define SW_DEPTH_OK(n) 1
#endif

// Output modes for the streaming writer.
typedef enum {
    DST_BUF,  // fixed buffer
    DST_DYN,  // dynamic memory buffer
    DST_CB,   // callback
    DST_POOL, // callback with a fixed pool
} dst_kind;

typedef struct {
    dst_kind kind;
    usize win; // callback window size or dyn init_cap, 0 for default
} dst_mode;

// All output modes must produce the same result.
static const dst_mode dst_modes[] = {
    { DST_BUF, 0 },
    { DST_DYN, 0 },
    { DST_DYN, 1 },
    { DST_DYN, 7 },
    { DST_CB, 0 },
    { DST_CB, 5 },
    { DST_CB, 6 },
    { DST_CB, 16 },
    { DST_CB, 128 },
    { DST_POOL, 0 },
    { DST_POOL, 7 },
};

#define each_dst(m) \
    for (const dst_mode *m = dst_modes; \
         m < dst_modes + yy_nelems(dst_modes); m++)

// Writer with its output buffer or callback sink.
typedef struct {
    yyjson_sw sw;
    test_sink out;
    char *mem;
    test_pool pool;
    usize pool_size;
    dst_mode mode;
} sw_writer;

// Opens a writer. `cap` is the exact fixed buffer size; `depth` is the depth
// reserved when initializing a fixed pool.
static void wr_open(sw_writer *w, dst_mode m, const yyjson_sw_opts *opts, usize cap,
                    usize depth) {
    yyjson_sw_opts opt = {0};
    if (opts) opt = *opts;
    if (m.kind != DST_DYN && m.win) opt.win_size = m.win;
    memset(w, 0, sizeof(*w));
    w->mode = m;
    if (m.kind == DST_BUF) {
        w->mem = (char *)malloc(cap);
        yy_assert(w->mem != NULL);
        memset(w->mem, 0xCC, cap);
        yy_assert(yyjson_sw_init_buf(&w->sw, w->mem, cap, &opt));
        return;
    }
    if (m.kind == DST_DYN) {
        yy_assert(yyjson_sw_init_dyn(&w->sw, m.win, &opt, NULL));
        return;
    }
    if (m.kind == DST_POOL) {
        usize win = m.win ? m.win : 128;
        w->pool_size = YYJSON_SW_POOL_SIZE(win, depth);
        pool_init(&w->pool, w->pool_size, (win + depth) % 16);
    }
    yy_assert(yyjson_sw_init_cb(&w->sw, sink_write, &w->out, &opt,
                                m.kind == DST_POOL ? &w->pool.alc : NULL));
}

static void wr_close(sw_writer *w) {
    yyjson_sw_free(&w->sw);
    sink_free(&w->out);
    free(w->mem);
    if (w->pool.mem) pool_free(&w->pool);
}

// Returns the finished output buffer and length.
static const char *wr_text(sw_writer *w, usize *len) {
    if (w->mode.kind == DST_BUF || w->mode.kind == DST_DYN) {
        usize dlen = (usize)-1;
        const char *dat = yyjson_sw_get_data(&w->sw, &dlen);
        yy_assert(dat != NULL && dlen == yyjson_sw_get_len(&w->sw));
        if (w->mode.kind == DST_BUF) yy_assert(dat == w->mem);
        *len = dlen;
        return dat;
    }
    yy_assert(yyjson_sw_get_data(&w->sw, NULL) == NULL);
    yy_assert(w->out.len == yyjson_sw_get_len(&w->sw));
    *len = w->out.len;
    return w->out.dat ? w->out.dat : "";
}

// Checks the finished output and verifies callback chunks stay within window.
static void wr_expect(sw_writer *w, const char *expect) {
    usize len = strlen(expect), got_len;
    const char *got = wr_text(w, &got_len);
    yy_assertf(got_len == len && !memcmp(got, expect, len),
               "mode %d/%zu: got [%.*s], expect [%s]", (int)w->mode.kind,
               w->mode.win, (int)got_len, got, expect);
    if (w->mode.kind == DST_BUF || w->mode.kind == DST_DYN) {
        yy_assert(got[got_len] == '\0');
    } else if (w->mode.kind == DST_CB) {
        yy_assert(w->out.max_chunk <= (w->mode.win ? w->mode.win : 16384));
    } else if (w->mode.kind == DST_POOL) {
        yy_assert(w->out.max_chunk <=
                  (w->mode.win ? w->mode.win : w->pool_size));
    }
}

static void expect_sw_err(yyjson_sw *sw, yyjson_write_code code) {
    yyjson_write_err err;
    yy_assert(yyjson_sw_has_err(sw));
    yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_NONE);
    yy_assertf(yyjson_sw_get_err(sw, &err) == code, "error %d (%s), expect %d",
               (int)err.code, err.msg ? err.msg : "?", (int)code);
    yy_assert(err.code == code && err.msg != NULL);
}

static void expect_sw_ok(yyjson_sw *sw) {
    yyjson_write_err err;
    yy_assert(!yyjson_sw_has_err(sw));
    yy_assert(yyjson_sw_get_err(sw, &err) == YYJSON_WRITE_SUCCESS);
    yy_assert(err.code == YYJSON_WRITE_SUCCESS && err.msg == NULL);
}

// Checks that `w` failed with `code`, then closes it.
static void wr_bad(sw_writer *w, yyjson_write_code code) {
    expect_sw_err(&w->sw, code);
    wr_close(w);
}

// Checks that `call` fails after `pre` succeeds in every output mode.
// A `code` of 0 accepts any error code. `sw` is the writer handle.
#define expect_fail(code, pre, call) do { \
    each_dst(m_) { \
        sw_writer w_; \
        yyjson_sw *sw = &w_.sw; \
        wr_open(&w_, *m_, NULL, 64, 2); \
        yy_assert(pre); \
        yy_assert(!(call)); \
        if (code) expect_sw_err(sw, code); \
        else yy_assert(yyjson_sw_has_err(sw)); \
        wr_close(&w_); \
    } \
} while (0)

// Writer script that emits one JSON document. Returns false on error.
typedef bool (*sw_script)(yyjson_sw *sw);

// Runs `fn` in every output mode and checks that the output matches `expect`.
static void wr_check(sw_script fn, yyjson_write_flag flg, usize depth,
                     const char *expect) {
    each_dst(m) {
        sw_writer w;
        wr_open(&w, *m, &(yyjson_sw_opts){ flg, 0, 0 },
                strlen(expect) + depth + 8, depth);
        if (SW_DEPTH_OK(depth)) {
            yy_assert(fn(&w.sw));
            yy_assert(yyjson_sw_finish(&w.sw));
            yy_assert(!yyjson_sw_has_err(&w.sw));
            wr_expect(&w, expect);
        } else {
            yy_assert(!fn(&w.sw));
            expect_sw_err(&w.sw, YYJSON_WRITE_ERROR_DEPTH);
        }
        wr_close(&w);
    }
}

// Document scripts.

static bool sw_basic(yyjson_sw *sw) {
    return yyjson_sw_obj_begin(sw) &&
           yyjson_sw_write_key(sw, "name") &&
           yyjson_sw_write_str(sw, "Mash") &&
           yyjson_sw_write_key(sw, "values") &&
           yyjson_sw_arr_begin(sw) &&
           yyjson_sw_write_uint(sw, UINT64_MAX) &&
           yyjson_sw_write_sint(sw, INT64_MIN) &&
           yyjson_sw_write_real(sw, 0.5) &&
           yyjson_sw_write_bool(sw, true) &&
           yyjson_sw_write_null(sw) &&
           yyjson_sw_write_raw(sw, "123") &&
           yyjson_sw_arr_end(sw) &&
           yyjson_sw_write_key(sw, "escaped") &&
           yyjson_sw_write_str(sw, "a\n\"b\\c") &&
           yyjson_sw_write_key(sw, "empty") &&
           yyjson_sw_obj_begin(sw) && yyjson_sw_obj_end(sw) &&
           yyjson_sw_write_key(sw, "list") &&
           yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw) &&
           yyjson_sw_obj_end(sw);
}

static bool sw_nums(yyjson_sw *sw) {
    // exact binary fractions produce the same text in fast and slow FP paths
    static const f64 reals[] = { 0.0, -0.0, 0.5, 2.0, -0.5 };
    usize i;
    if (!yyjson_sw_arr_begin(sw) ||
        !yyjson_sw_write_uint(sw, 0) || !yyjson_sw_write_uint(sw, 1) ||
        !yyjson_sw_write_uint(sw, UINT64_MAX) ||
        !yyjson_sw_write_sint(sw, -1) || !yyjson_sw_write_sint(sw, INT64_MIN) ||
        !yyjson_sw_write_sint(sw, INT64_MAX)) return false;
    for (i = 0; i < yy_nelems(reals); i++) {
        if (!yyjson_sw_write_real(sw, reals[i])) return false;
    }
    return yyjson_sw_arr_end(sw);
}

static bool sw_fp_fmt(yyjson_sw *sw) {
    // exact binary fractions so fixed(2) and float rounding match all FP paths
    return yyjson_sw_arr_begin(sw) &&
           yyjson_sw_write_real(sw, 0.1875) &&
           yyjson_sw_write_real(sw, 1.0 + 1.0 / 33554432.0) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_strs(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) &&
           yyjson_sw_write_str(sw, "") &&
           yyjson_sw_write_str(sw, "a\"b\\c\n\r\t\b\f/") &&
           yyjson_sw_write_strn(sw, "\x01\x1f\x7f", 3) &&
           yyjson_sw_write_str(sw, "\xe4\xb8\xad\xf0\x9f\x98\x80\xc2\xa2") &&
           yyjson_sw_write_strn(sw, "a\0b", 3) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_keys(yyjson_sw *sw) {
    return yyjson_sw_obj_begin(sw) &&
           yyjson_sw_write_key(sw, "") && yyjson_sw_write_null(sw) &&
           yyjson_sw_write_key(sw, "a\"\\\n/") && yyjson_sw_write_null(sw) &&
           yyjson_sw_write_keyn(sw, "k\0l", 3) && yyjson_sw_write_null(sw) &&
           yyjson_sw_write_key(sw, "\xe4\xb8\xad") && yyjson_sw_write_null(sw) &&
           yyjson_sw_obj_end(sw);
}

static bool sw_nan(yyjson_sw *sw) {
    yyjson_val num;
    unsafe_yyjson_set_real(&num, INFINITY);
    return yyjson_sw_arr_begin(sw) &&
           yyjson_sw_write_real(sw, -INFINITY) &&
           yyjson_sw_write_real(sw, NAN) &&
           yyjson_sw_write_num(sw, &num) &&
           yyjson_sw_write_real(sw, 0.5) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_nest(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) &&
           yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw) &&
           yyjson_sw_obj_begin(sw) && yyjson_sw_obj_end(sw) &&
           yyjson_sw_arr_begin(sw) && yyjson_sw_arr_begin(sw) &&
           yyjson_sw_arr_end(sw) && yyjson_sw_arr_end(sw) &&
           yyjson_sw_obj_begin(sw) &&
           yyjson_sw_write_key(sw, "a") && yyjson_sw_obj_begin(sw) &&
           yyjson_sw_obj_end(sw) &&
           yyjson_sw_obj_end(sw) &&
           yyjson_sw_arr_end(sw);
}

static const char BASIC[] =
    "{\"name\":\"Mash\",\"values\":[18446744073709551615,"
    "-9223372036854775808,0.5,true,null,123],"
    "\"escaped\":\"a\\n\\\"b\\\\c\",\"empty\":{},\"list\":[]}";
static const char BASIC_PRETTY4[] =
    "{\n"
    "    \"name\": \"Mash\",\n"
    "    \"values\": [\n"
    "        18446744073709551615,\n"
    "        -9223372036854775808,\n"
    "        0.5,\n"
    "        true,\n"
    "        null,\n"
    "        123\n"
    "    ],\n"
    "    \"escaped\": \"a\\n\\\"b\\\\c\",\n"
    "    \"empty\": {},\n"
    "    \"list\": []\n"
    "}";
static const char BASIC_PRETTY2[] =
    "{\n"
    "  \"name\": \"Mash\",\n"
    "  \"values\": [\n"
    "    18446744073709551615,\n"
    "    -9223372036854775808,\n"
    "    0.5,\n"
    "    true,\n"
    "    null,\n"
    "    123\n"
    "  ],\n"
    "  \"escaped\": \"a\\n\\\"b\\\\c\",\n"
    "  \"empty\": {},\n"
    "  \"list\": []\n"
    "}";
static const char BASIC_PRETTY_TAB[] =
    "{\n"
    "\t\"name\": \"Mash\",\n"
    "\t\"values\": [\n"
    "\t\t18446744073709551615,\n"
    "\t\t-9223372036854775808,\n"
    "\t\t0.5,\n"
    "\t\ttrue,\n"
    "\t\tnull,\n"
    "\t\t123\n"
    "\t],\n"
    "\t\"escaped\": \"a\\n\\\"b\\\\c\",\n"
    "\t\"empty\": {},\n"
    "\t\"list\": []\n"
    "}";
static const char NUMS[] =
    "[0,1,18446744073709551615,-1,-9223372036854775808,9223372036854775807,"
    "0.0,-0.0,0.5,2.0,-0.5]";



/*==============================================================================
 * MARK: - Basic
 *============================================================================*/

static void test_sw_init(void) {
    char buf[64];
    yyjson_sw sw = {0};
    yyjson_val val = {0};

    // NULL handle
    yy_assert(!yyjson_sw_init_dyn(NULL, 0, NULL, NULL));
    yy_assert(!yyjson_sw_init_buf(NULL, buf, sizeof(buf), NULL));
    yy_assert(!yyjson_sw_init_cb(NULL, sink_write, NULL, NULL, NULL));
    yy_assert(yyjson_sw_has_err(NULL));
    yy_assert(yyjson_sw_get_err(NULL, NULL) ==
              YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    {
        yyjson_write_err err = {0};
        yy_assert(yyjson_sw_get_err(NULL, &err) ==
                  YYJSON_WRITE_ERROR_INVALID_PARAMETER);
        yy_assert(err.code == YYJSON_WRITE_ERROR_INVALID_PARAMETER);
        yy_assert(err.msg != NULL);
    }
    yy_assert(yyjson_sw_get_ctn_type(NULL) == YYJSON_TYPE_NONE);
    yy_assert(yyjson_sw_get_len(NULL) == 0 && yyjson_sw_get_depth(NULL) == 0);
    {
        usize len = 99;
        yy_assert(yyjson_sw_get_data(NULL, &len) == NULL && len == 0);
        len = 99;
        yy_assert(yyjson_sw_take(NULL, &len) == NULL && len == 0);
        yy_assert(yyjson_sw_get_data(NULL, NULL) == NULL);
        yy_assert(yyjson_sw_take(NULL, NULL) == NULL);
    }
    yy_assert(!yyjson_sw_arr_begin(NULL) && !yyjson_sw_arr_end(NULL));
    yy_assert(!yyjson_sw_obj_begin(NULL) && !yyjson_sw_obj_end(NULL));
    yy_assert(!yyjson_sw_write_key(NULL, "a"));
    yy_assert(!yyjson_sw_write_keyn(NULL, "a", 1));
    yy_assert(!yyjson_sw_write_str(NULL, "a"));
    yy_assert(!yyjson_sw_write_strn(NULL, "a", 1));
    yy_assert(!yyjson_sw_write_uint(NULL, 0));
    yy_assert(!yyjson_sw_write_sint(NULL, 0));
    yy_assert(!yyjson_sw_write_real(NULL, 0.0));
    yy_assert(!yyjson_sw_write_bool(NULL, false));
    yy_assert(!yyjson_sw_write_null(NULL));
    yy_assert(!yyjson_sw_write_num(NULL, &val));
    yy_assert(!yyjson_sw_write_scalar(NULL, &val));
    yy_assert(!yyjson_sw_write_raw(NULL, "1"));
    yy_assert(!yyjson_sw_write_rawn(NULL, "1", 1));
    yy_assert(!yyjson_sw_flush(NULL) && !yyjson_sw_finish(NULL));
    yy_assert(!yyjson_sw_doc_end(NULL));
    yyjson_sw_free(NULL);

    // invalid output arguments
    yy_assert(!yyjson_sw_init_dyn(&sw, SIZE_MAX, NULL, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yy_assert(!yyjson_sw_init_buf(&sw, NULL, 8, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yy_assert(!yyjson_sw_init_buf(&sw, buf, 0, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yy_assert(!yyjson_sw_init_cb(&sw, NULL, NULL, NULL, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yyjson_sw_free(&sw);

    // callback context is optional
    yy_assert(yyjson_sw_init_cb(&sw, fail_write, NULL, NULL, NULL));
    expect_sw_ok(&sw);
    yy_assert(yyjson_sw_write_null(&sw));
    yy_assert(!yyjson_sw_finish(&sw));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_STREAMING_IO);
    yyjson_sw_free(&sw);
}

// Reusing a writer after free resets all state across output modes.
static void test_sw_reuse(void) {
    static const char expect[] = "{\"v\":1}\nnull";
    usize from, to, state, round;
    for (from = 0; from < 4; from++) {
        for (to = 0; to < 4; to++) {
            for (state = 0; state < 3; state++) {
                yyjson_sw sw = {0};
                char buf[128];
                test_pool pool[2] = {{0}, {0}};
                test_sink out[2] = {{0}, {0}};
                for (round = 0; round < 2; round++) {
                    usize mode = round ? to : from;
                    yyjson_sw_opts opts = { round ? 0 : YYJSON_WRITE_PRETTY,
                                            round ? 0 : 1, 128 };
                    if (mode == 0) {
                        yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), &opts));
                    } else if (mode == 1) {
                        yy_assert(yyjson_sw_init_dyn(&sw, 0, &opts, NULL));
                    } else {
                        if (mode == 3) {
                            pool_init(&pool[round],
                                      YYJSON_SW_POOL_SIZE(128, 8), 0);
                        }
                        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out[round],
                                  &opts, mode == 3 ? &pool[round].alc : NULL));
                    }
                    if (!round) {
                        yy_assert(yyjson_sw_arr_begin(&sw));
                        yy_assert(yyjson_sw_write_null(&sw));
                        if (state == 1) {
                            yy_assert(yyjson_sw_arr_end(&sw));
                            yy_assert(yyjson_sw_finish(&sw));
                        } else if (state == 2) {
                            yy_assert(!yyjson_sw_write_key(&sw, "bad"));
                        }
                    } else {
                        usize len;
                        const char *got;
                        yy_assert(yyjson_sw_obj_begin(&sw));
                        yy_assert(yyjson_sw_write_key(&sw, "v"));
                        yy_assert(yyjson_sw_write_uint(&sw, 1));
                        yy_assert(yyjson_sw_obj_end(&sw));
                        yy_assert(yyjson_sw_doc_end(&sw));
                        yy_assert(yyjson_sw_write_null(&sw));
                        yy_assert(yyjson_sw_finish(&sw));
                        len = (usize)yyjson_sw_get_len(&sw);
                        yy_assert(len == sizeof(expect) - 1);
                        got = mode <= 1 ? yyjson_sw_get_data(&sw, NULL)
                                        : out[round].dat;
                        yy_assert(got != NULL && !memcmp(got, expect, len));
                        yy_assert(!yyjson_sw_write_null(&sw));
                        expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
                    }
                    yyjson_sw_free(&sw);
                    yy_assert(yyjson_sw_has_err(&sw));
                    yy_assert(yyjson_sw_get_err(&sw, NULL) != YYJSON_WRITE_SUCCESS);
                    yy_assert(yyjson_sw_get_data(&sw, NULL) == NULL);
                    yy_assert(yyjson_sw_take(&sw, NULL) == NULL);
                    yy_assert(!yyjson_sw_write_null(&sw));
                    yy_assert(!yyjson_sw_finish(&sw));
                    yyjson_sw_free(&sw);
                }
                sink_free(&out[0]);
                sink_free(&out[1]);
                if (pool[0].mem) pool_free(&pool[0]);
                if (pool[1].mem) pool_free(&pool[1]);
            }
        }
    }
}

static void test_sw_values(void) {
    wr_check(sw_basic, 0, 2, BASIC);
    wr_check(sw_nums, 0, 1, NUMS);
    wr_check(sw_strs, 0, 1,
             "[\"\",\"a\\\"b\\\\c\\n\\r\\t\\b\\f/\",\"\\u0001\\u001F\x7f\","
             "\"\xe4\xb8\xad\xf0\x9f\x98\x80\xc2\xa2\",\"a\\u0000b\"]");
    wr_check(sw_keys, 0, 1,
             "{\"\":null,\"a\\\"\\\\\\n/\":null,\"k\\u0000l\":null,"
             "\"\xe4\xb8\xad\":null}");
    wr_check(sw_nest, 0, 3, "[[],{},[[]],{\"a\":{}}]");
}

// Object convenience helpers match `write_key` + `write_*` across all modes.
static void test_sw_obj_write(void) {
    const yyjson_write_flag flgs[] = {
        0,
        YYJSON_WRITE_PRETTY,
        YYJSON_WRITE_PRETTY_TWO_SPACES,
        YYJSON_WRITE_PRETTY_TABS,
        YYJSON_WRITE_ESCAPE_SLASHES,
        YYJSON_WRITE_ESCAPE_UNICODE,
        YYJSON_WRITE_INF_AND_NAN_AS_NULL,
        YYJSON_WRITE_PRETTY | YYJSON_WRITE_ESCAPE_SLASHES |
        YYJSON_WRITE_ESCAPE_UNICODE | YYJSON_WRITE_INF_AND_NAN_AS_NULL,
    };
    char long_k[300], long_v[300];
    usize f;
    memset(long_k, 'k', sizeof(long_k) - 1);
    long_k[sizeof(long_k) - 1] = '\0';
    memset(long_v, 'v', sizeof(long_v) - 1);
    long_v[sizeof(long_v) - 1] = '\0';

    // compare obj_write_* with write_key + write_* across modes and flags
    for (f = 0; f < yy_nelems(flgs); f++) {
        yyjson_sw_opts opts = { flgs[f], 0, 0 };
        bool allow_nan = (flgs[f] & YYJSON_WRITE_INF_AND_NAN_AS_NULL) != 0;
        each_dst(m) {
            sw_writer a, b;
            usize la = 0, lb = 0;
            const char *ta, *tb;
            wr_open(&a, *m, &opts, 2048, 0);
            wr_open(&b, *m, &opts, 2048, 0);

            yy_assert(yyjson_sw_obj_begin(&a.sw));
            yy_assert(yyjson_sw_obj_write_str(&a.sw, "s1", "plain"));
            yy_assert(yyjson_sw_obj_write_str(&a.sw, "s2",
                      "a\"b\\c\n/\xe4\xb8\xad"));
            yy_assert(yyjson_sw_obj_write_strn(&a.sw, "s3", "x\0y", 3));
            yy_assert(yyjson_sw_obj_write_str(&a.sw, "k\"\\/\n", "val"));
            yy_assert(yyjson_sw_obj_write_str(&a.sw, "\xe4\xb8\xad",
                      "\xf0\x9f\x98\x80"));
            yy_assert(yyjson_sw_obj_write_str(&a.sw, long_k, long_v));
            yy_assert(yyjson_sw_obj_write_uint(&a.sw, "u0", 0));
            yy_assert(yyjson_sw_obj_write_uint(&a.sw, "umax", UINT64_MAX));
            yy_assert(yyjson_sw_obj_write_sint(&a.sw, "sneg", -42));
            yy_assert(yyjson_sw_obj_write_sint(&a.sw, "smin", INT64_MIN));
            yy_assert(yyjson_sw_obj_write_real(&a.sw, "r", -12.5));
            if (allow_nan) {
                yy_assert(yyjson_sw_obj_write_real(&a.sw, "nan", NAN));
                yy_assert(yyjson_sw_obj_write_real(&a.sw, "inf", INFINITY));
            }
            yy_assert(yyjson_sw_obj_write_bool(&a.sw, "bt", true));
            yy_assert(yyjson_sw_obj_write_bool(&a.sw, "bf", false));
            yy_assert(yyjson_sw_obj_write_null(&a.sw, "n"));
            yy_assert(yyjson_sw_obj_end(&a.sw));
            yy_assert(yyjson_sw_finish(&a.sw));

            yy_assert(yyjson_sw_obj_begin(&b.sw));
            yy_assert(yyjson_sw_write_key(&b.sw, "s1") &&
                      yyjson_sw_write_str(&b.sw, "plain"));
            yy_assert(yyjson_sw_write_key(&b.sw, "s2") &&
                      yyjson_sw_write_str(&b.sw, "a\"b\\c\n/\xe4\xb8\xad"));
            yy_assert(yyjson_sw_write_key(&b.sw, "s3") &&
                      yyjson_sw_write_strn(&b.sw, "x\0y", 3));
            yy_assert(yyjson_sw_write_key(&b.sw, "k\"\\/\n") &&
                      yyjson_sw_write_str(&b.sw, "val"));
            yy_assert(yyjson_sw_write_key(&b.sw, "\xe4\xb8\xad") &&
                      yyjson_sw_write_str(&b.sw, "\xf0\x9f\x98\x80"));
            yy_assert(yyjson_sw_write_key(&b.sw, long_k) &&
                      yyjson_sw_write_str(&b.sw, long_v));
            yy_assert(yyjson_sw_write_key(&b.sw, "u0") &&
                      yyjson_sw_write_uint(&b.sw, 0));
            yy_assert(yyjson_sw_write_key(&b.sw, "umax") &&
                      yyjson_sw_write_uint(&b.sw, UINT64_MAX));
            yy_assert(yyjson_sw_write_key(&b.sw, "sneg") &&
                      yyjson_sw_write_sint(&b.sw, -42));
            yy_assert(yyjson_sw_write_key(&b.sw, "smin") &&
                      yyjson_sw_write_sint(&b.sw, INT64_MIN));
            yy_assert(yyjson_sw_write_key(&b.sw, "r") &&
                      yyjson_sw_write_real(&b.sw, -12.5));
            if (allow_nan) {
                yy_assert(yyjson_sw_write_key(&b.sw, "nan") &&
                          yyjson_sw_write_real(&b.sw, NAN));
                yy_assert(yyjson_sw_write_key(&b.sw, "inf") &&
                          yyjson_sw_write_real(&b.sw, INFINITY));
            }
            yy_assert(yyjson_sw_write_key(&b.sw, "bt") &&
                      yyjson_sw_write_bool(&b.sw, true));
            yy_assert(yyjson_sw_write_key(&b.sw, "bf") &&
                      yyjson_sw_write_bool(&b.sw, false));
            yy_assert(yyjson_sw_write_key(&b.sw, "n") &&
                      yyjson_sw_write_null(&b.sw));
            yy_assert(yyjson_sw_obj_end(&b.sw));
            yy_assert(yyjson_sw_finish(&b.sw));

            ta = wr_text(&a, &la);
            tb = wr_text(&b, &lb);
            yy_assert(la == lb && memcmp(ta, tb, la) == 0);
            wr_close(&a);
            wr_close(&b);
        }
    }

    // NULL arguments
    yy_assert(!yyjson_sw_obj_write_str(NULL, "k", "v"));
    yy_assert(!yyjson_sw_obj_write_strn(NULL, "k", "v", 1));
    yy_assert(!yyjson_sw_obj_write_uint(NULL, "k", 1));
    yy_assert(!yyjson_sw_obj_write_sint(NULL, "k", -1));
    yy_assert(!yyjson_sw_obj_write_real(NULL, "k", 1.5));
    yy_assert(!yyjson_sw_obj_write_bool(NULL, "k", true));
    yy_assert(!yyjson_sw_obj_write_null(NULL, "k"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_str(sw, NULL, "v"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_str(sw, "k", NULL));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_strn(sw, "k", NULL, 1));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_uint(sw, NULL, 1));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_sint(sw, NULL, -1));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_real(sw, NULL, 1.0));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_bool(sw, NULL, true));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_null(sw, NULL));

    // invalid states (outside object, after key, after finish)
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_obj_write_uint(sw, "k", 1));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_arr_begin(sw), yyjson_sw_obj_write_str(sw, "k", "v"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a"),
                yyjson_sw_obj_write_bool(sw, "k", true));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw) && yyjson_sw_finish(sw),
                yyjson_sw_obj_write_null(sw, "k"));

    // NaN/Inf and invalid UTF-8 errors
    expect_fail(YYJSON_WRITE_ERROR_NAN_OR_INF,
                yyjson_sw_obj_begin(sw), yyjson_sw_obj_write_real(sw, "r", NAN));
    expect_fail(YYJSON_WRITE_ERROR_NAN_OR_INF,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_real(sw, "r", INFINITY));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_STRING,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_str(sw, "k", "abc\xFF"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_STRING,
                yyjson_sw_obj_begin(sw),
                yyjson_sw_obj_write_str(sw, "k\xFF", "abc"));
}

// Single-value root documents.
static bool sw_root(yyjson_sw *sw, usize kind) {
    switch (kind) {
    case 0: return yyjson_sw_write_null(sw);
    case 1: return yyjson_sw_write_bool(sw, true);
    case 2: return yyjson_sw_write_bool(sw, false);
    case 3: return yyjson_sw_write_uint(sw, 42);
    case 4: return yyjson_sw_write_sint(sw, -42);
    case 5: return yyjson_sw_write_real(sw, 0.5);
    case 6: return yyjson_sw_write_str(sw, "s");
    case 7: return yyjson_sw_write_raw(sw, "[1, 2]");
    case 8: return yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw);
    default: return yyjson_sw_obj_begin(sw) && yyjson_sw_obj_end(sw);
    }
}

static void test_sw_root(void) {
    static const char *expects[] = {
        "null", "true", "false", "42", "-42", "0.5", "\"s\"", "[1, 2]", "[]",
        "{}",
    };
    usize i;
    each_dst(m) {
        for (i = 0; i < yy_nelems(expects); i++) {
            sw_writer w;
            wr_open(&w, *m, NULL, 32, 1);
            yy_assert(sw_root(&w.sw, i));
            yy_assert(yyjson_sw_finish(&w.sw));
            wr_expect(&w, expects[i]);
            wr_close(&w);
        }
    }
}

// Raw values are copied unchanged with an explicit length.
static void test_sw_raw(void) {
    static const char raw[] = "{\"a\" : [1,\n2] ,\"\xff\":\t0}";
    each_dst(m) {
        sw_writer w;
        yyjson_sw *sw;
        wr_open(&w, *m, NULL, 128, 2);
        sw = &w.sw;
        yy_assert(yyjson_sw_arr_begin(sw));
        yy_assert(yyjson_sw_write_rawn(sw, raw, sizeof(raw) - 1));
        yy_assert(yyjson_sw_write_rawn(sw, "12345", 3));
        yy_assert(yyjson_sw_write_rawn(sw, "n", 1));
        yy_assert(yyjson_sw_arr_end(sw));
        yy_assert(yyjson_sw_finish(sw));
        {
            char expect[64];
            snprintf(expect, sizeof(expect), "[%s,123,n]", raw);
            wr_expect(&w, expect);
        }
        wr_close(&w);
    }

    // short raw values are buffered in the window instead of flushing each one
    {
        test_sink out = {0};
        yyjson_sw sw = {0};
        char dat[200];
        usize i;
        memset(dat, '1', sizeof(dat));
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, NULL));
        yy_assert(yyjson_sw_arr_begin(&sw));
        for (i = 0; i < 100; i++) {
            yy_assert(yyjson_sw_write_rawn(&sw, dat, sizeof(dat)));
        }
        yy_assert(yyjson_sw_arr_end(&sw) && yyjson_sw_finish(&sw));
        yy_assert(out.calls < 5);
        yyjson_sw_free(&sw);
        sink_free(&out);
    }
}

static void test_sw_flags(void) {
    typedef struct {
        sw_script fn;
        yyjson_write_flag flg;
        usize depth;
        const char *expect;
    } flag_case;
    const flag_case cases[] = {
        { sw_basic, 0, 2, BASIC },
        { sw_basic, YYJSON_WRITE_PRETTY, 2, BASIC_PRETTY4 },
        { sw_basic, YYJSON_WRITE_PRETTY_TWO_SPACES, 2, BASIC_PRETTY2 },
        { sw_basic, YYJSON_WRITE_PRETTY | YYJSON_WRITE_PRETTY_TWO_SPACES,
          2, BASIC_PRETTY2 },
        { sw_basic, YYJSON_WRITE_PRETTY_TABS, 2, BASIC_PRETTY_TAB },
        { sw_basic, YYJSON_WRITE_PRETTY | YYJSON_WRITE_PRETTY_TABS,
          2, BASIC_PRETTY_TAB },
        { sw_basic, YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_PRETTY_TABS,
          2, BASIC_PRETTY_TAB },
        { sw_basic, YYJSON_WRITE_PRETTY | YYJSON_WRITE_PRETTY_TWO_SPACES |
          YYJSON_WRITE_PRETTY_TABS, 2, BASIC_PRETTY_TAB },
        { sw_nest, YYJSON_WRITE_PRETTY, 3,
          "[\n    [],\n    {},\n    [\n        []\n    ],\n    {\n"
          "        \"a\": {}\n    }\n]" },
        { sw_nest, YYJSON_WRITE_PRETTY_TWO_SPACES, 3,
          "[\n  [],\n  {},\n  [\n    []\n  ],\n  {\n    \"a\": {}\n  }\n]" },
        { sw_nest, YYJSON_WRITE_PRETTY_TABS, 3,
          "[\n\t[],\n\t{},\n\t[\n\t\t[]\n\t],\n\t{\n\t\t\"a\": {}\n\t}\n]" },
        { sw_nums, YYJSON_WRITE_FP_TO_FIXED(2), 1,
          "[0,1,18446744073709551615,-1,-9223372036854775808,"
          "9223372036854775807,0.0,-0.0,0.5,2.0,-0.5]" },
        { sw_fp_fmt, YYJSON_WRITE_FP_TO_FIXED(2), 1, "[0.19,1.0]" },
        { sw_fp_fmt, YYJSON_WRITE_FP_TO_FLOAT, 1, "[0.1875,1.0]" },
        { sw_basic, YYJSON_WRITE_TRAILING_COMMAS, 2, BASIC },
        { sw_strs, YYJSON_WRITE_ESCAPE_UNICODE, 1,
          "[\"\",\"a\\\"b\\\\c\\n\\r\\t\\b\\f/\",\"\\u0001\\u001F\x7f\","
          "\"\\u4E2D\\uD83D\\uDE00\\u00A2\",\"a\\u0000b\"]" },
        { sw_strs, YYJSON_WRITE_ESCAPE_UNICODE | YYJSON_WRITE_LOWERCASE_HEX, 1,
          "[\"\",\"a\\\"b\\\\c\\n\\r\\t\\b\\f/\",\"\\u0001\\u001f\x7f\","
          "\"\\u4e2d\\ud83d\\ude00\\u00a2\",\"a\\u0000b\"]" },
        { sw_strs, YYJSON_WRITE_ESCAPE_SLASHES, 1,
          "[\"\",\"a\\\"b\\\\c\\n\\r\\t\\b\\f\\/\",\"\\u0001\\u001F\x7f\","
          "\"\xe4\xb8\xad\xf0\x9f\x98\x80\xc2\xa2\",\"a\\u0000b\"]" },
        { sw_keys, YYJSON_WRITE_ESCAPE_UNICODE | YYJSON_WRITE_ESCAPE_SLASHES, 1,
          "{\"\":null,\"a\\\"\\\\\\n\\/\":null,\"k\\u0000l\":null,"
          "\"\\u4E2D\":null}" },
        { sw_nan, YYJSON_WRITE_INF_AND_NAN_AS_NULL, 1, "[null,null,null,0.5]" },
        { sw_nan, YYJSON_WRITE_INF_AND_NAN_AS_NULL |
          YYJSON_WRITE_ALLOW_INF_AND_NAN, 1, "[null,null,null,0.5]" },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        wr_check(cases[i].fn, cases[i].flg, cases[i].depth, cases[i].expect);
    }

    // trailing newline after the document
    {
        char pretty[sizeof(BASIC_PRETTY4) + 1], compact[sizeof(BASIC) + 1];
        snprintf(pretty, sizeof(pretty), "%s\n", BASIC_PRETTY4);
        snprintf(compact, sizeof(compact), "%s\n", BASIC);
        wr_check(sw_basic, YYJSON_WRITE_NEWLINE_AT_END, 2, compact);
        wr_check(sw_basic, YYJSON_WRITE_NEWLINE_AT_END | YYJSON_WRITE_PRETTY,
                 2, pretty);
    }
}

// Invalid UTF-8 is rejected unless explicitly allowed.
static void test_sw_utf8(void) {
#if !YYJSON_DISABLE_NON_STANDARD && !YYJSON_DISABLE_UTF8_VALIDATION
    static const char bad[] = "a\xc0\xaf" "b";
    static const char copied[] = "{\"a\xc0\xaf" "b\":\"a\xc0\xaf" "b\"}";
    static const char escaped[] = "\"a\\uFFFD\\uFFFDb\"";
    each_dst(m) {
        sw_writer w;
        yyjson_write_flag allow = YYJSON_WRITE_ALLOW_INVALID_UNICODE;

        wr_open(&w, *m, NULL, 64, 1);
        yy_assert(!yyjson_sw_write_str(&w.sw, bad));
        expect_sw_err(&w.sw, YYJSON_WRITE_ERROR_INVALID_STRING);
        wr_close(&w);

        wr_open(&w, *m, NULL, 64, 1);
        yy_assert(yyjson_sw_obj_begin(&w.sw));
        yy_assert(!yyjson_sw_write_key(&w.sw, bad));
        expect_sw_err(&w.sw, YYJSON_WRITE_ERROR_INVALID_STRING);
        wr_close(&w);

        // bytes are copied as-is
        wr_open(&w, *m, &(yyjson_sw_opts){ allow, 0, 0 }, 64, 1);
        yy_assert(yyjson_sw_obj_begin(&w.sw));
        yy_assert(yyjson_sw_write_key(&w.sw, bad));
        yy_assert(yyjson_sw_write_str(&w.sw, bad));
        yy_assert(yyjson_sw_obj_end(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        wr_expect(&w, copied);
        wr_close(&w);

        // when escaped, each invalid byte becomes U+FFFD
        wr_open(&w, *m, &(yyjson_sw_opts){ allow | YYJSON_WRITE_ESCAPE_UNICODE, 0, 0 },
                  64, 1);
        yy_assert(yyjson_sw_write_str(&w.sw, bad));
        yy_assert(yyjson_sw_finish(&w.sw));
        wr_expect(&w, escaped);
        wr_close(&w);
    }
#endif
}

// Multiple documents in one stream (NDJSON).
static void test_sw_docs(void) {
    each_dst(m) {
        sw_writer w;
        yyjson_sw *sw;

        wr_open(&w, *m, NULL, 64, 1);
        sw = &w.sw;
        yy_assert(yyjson_sw_write_uint(sw, 1));
        yy_assert(yyjson_sw_doc_end(sw));
        yy_assert(yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw));
        yy_assert(yyjson_sw_doc_end(sw));
        yy_assert(yyjson_sw_write_uint(sw, 2));
        yy_assert(yyjson_sw_finish(sw));
        wr_expect(&w, "1\n[]\n2");
        wr_close(&w);

        wr_open(&w, *m, &(yyjson_sw_opts){ YYJSON_WRITE_NEWLINE_AT_END, 0, 0 }, 64, 1);
        sw = &w.sw;
        yy_assert(yyjson_sw_write_null(sw));
        yy_assert(yyjson_sw_doc_end(sw));
        yy_assert(yyjson_sw_write_bool(sw, true));
        yy_assert(yyjson_sw_finish(sw));
        wr_expect(&w, "null\ntrue\n");
        wr_close(&w);

        // the last document already has its newline
        wr_open(&w, *m, &(yyjson_sw_opts){ YYJSON_WRITE_NEWLINE_AT_END, 0, 0 }, 6, 1);
        sw = &w.sw;
        yy_assert(yyjson_sw_write_null(sw));
        yy_assert(yyjson_sw_doc_end(sw));
        yy_assert(yyjson_sw_finish(sw));
        yy_assert(yyjson_sw_finish(sw));
        wr_expect(&w, "null\n");
        wr_close(&w);

        // every document is pretty
        wr_open(&w, *m, &(yyjson_sw_opts){ YYJSON_WRITE_PRETTY_TWO_SPACES, 0, 0 }, 64,
                  2);
        sw = &w.sw;
        yy_assert(yyjson_sw_arr_begin(sw) && yyjson_sw_write_uint(sw, 1));
        yy_assert(yyjson_sw_arr_end(sw));
        yy_assert(yyjson_sw_doc_end(sw));
        yy_assert(yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a"));
        yy_assert(yyjson_sw_write_null(sw) && yyjson_sw_obj_end(sw));
        yy_assert(yyjson_sw_finish(sw));
        wr_expect(&w, "[\n  1\n]\n{\n  \"a\": null\n}");
        wr_close(&w);
    }
}

// 4000-byte strings and keys match DOM writer output and validation.
static void test_sw_str_bound(void) {
    const yyjson_write_flag flags[] = {
        0,
        YYJSON_WRITE_ESCAPE_UNICODE,
        YYJSON_WRITE_ESCAPE_SLASHES,
        YYJSON_WRITE_ALLOW_INVALID_UNICODE,
        YYJSON_WRITE_ALLOW_INVALID_UNICODE | YYJSON_WRITE_ESCAPE_UNICODE |
        YYJSON_WRITE_LOWERCASE_HEX,
    };
    static const u8 pattern[] = {
        'a', '\n', '/', '\t', 0xE4, 0xB8, 0xAD, 0xF0, 0x9F, 0x98, 0x80,
        0xE0, 'a', 0xC2, 0xA2, 0x80, 0x80, 0x80, 0x80,
    };
    char src[4000];
    usize kind, f, i, key;
    for (kind = 0; kind < 8; kind++) {
        for (i = 0; i < sizeof(src); i++) {
            src[i] = kind == 0 ? '\x80' :
                     kind == 1 ? (char)pattern[i % sizeof(pattern)] :
                     kind == 2 ? (char)pattern[i % 11] :
                     kind == 3 ? (char)i : 'a';
        }
        if (kind >= 6) {
            // repeated 3-byte sequences crossing output window boundaries
            for (i = 1; i + 6 <= sizeof(src); i += 6) {
                memcpy(src + i, "\xe4\x80\x80\xeb\xbf\xbf", 6);
            }
            if (kind == 7) src[1023] = '\xff';
        } else if (kind >= 4) {
            // escapes at varying offsets across word and window boundaries
            const char escapes[] = "\n\t\r\b\f\"\\/";
            usize step = kind == 4 ? 67 : 1;
            for (i = 0; i < sizeof(src); i += step) {
                src[i] = escapes[(i / step) % (sizeof(escapes) - 1)];
            }
            // switch to the general encoder and back
            memcpy(src + 1023, "\x01\xE4\xB8\xAD", 4);
        }
        for (f = 0; f < yy_nelems(flags); f++) {
            yyjson_val val;
            usize len = 0;
            char *ref;
            unsafe_yyjson_set_strn(&val, src, sizeof(src));
            ref = yyjson_val_write(&val, flags[f], &len);
            if (kind == 6 && !flags[f]) {
                yy_assert(ref && len == sizeof(src) + 2);
                yy_assert(!memcmp(ref + 1, src, sizeof(src)));
            }
            for (key = 0; key < 2; key++) {
                test_sink expect = {0};
                usize cap = ref ? len + (key ? 8 : 1) : sizeof(src) * 6 + 16;
                if (ref) {
                    yy_assert(len <= sizeof(src) * 6 + 2);
                    if (key) sink_puts(&expect, "{");
                    sink_put(&expect, ref, len);
                    if (key) sink_puts(&expect, ":null}");
                }
                each_dst(m) {
                    sw_writer w;
                    bool ok;
                    wr_open(&w, *m, &(yyjson_sw_opts){ flags[f], 0, 0 }, cap, key);
                    if (key) yy_assert(yyjson_sw_obj_begin(&w.sw));
                    ok = key ? yyjson_sw_write_keyn(&w.sw, src, sizeof(src)) :
                               yyjson_sw_write_strn(&w.sw, src, sizeof(src));
                    yy_assert(ok == (ref != NULL));
                    if (ok) {
                        if (key) {
                            yy_assert(yyjson_sw_write_null(&w.sw));
                            yy_assert(yyjson_sw_obj_end(&w.sw));
                        }
                        yy_assert(yyjson_sw_finish(&w.sw));
                        wr_expect(&w, expect.dat);
                    } else {
                        expect_sw_err(&w.sw, YYJSON_WRITE_ERROR_INVALID_STRING);
                    }
                    wr_close(&w);
                }
                sink_free(&expect);
            }
            free(ref);
        }
    }
}



/*==============================================================================
 * MARK: - Error
 *============================================================================*/

static void test_sw_args(void) {
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_key(sw, NULL));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_keyn(sw, NULL, 0));
    expect_fail(0, yyjson_sw_obj_begin(sw),
                yyjson_sw_write_keyn(sw, "x", SIZE_MAX));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_str(sw, NULL));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_strn(sw, NULL, 0));
    expect_fail(0, true, yyjson_sw_write_strn(sw, "x", SIZE_MAX));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_raw(sw, NULL));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_rawn(sw, "", 0));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_scalar(sw, NULL));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_num(sw, NULL));
}

// Numbers may be typed or raw; other scalars fail `write_num`, and containers
// fail `write_scalar`.
static void test_sw_val_type(void) {
    char raw_num[] = { '1', '2', '3' };
    yyjson_val raw = {0}, str = {0}, arr = {0}, obj = {0}, num = {0}, odd = {0};
    yy_assert(yyjson_set_raw(&raw, raw_num, sizeof(raw_num)));
    yy_assert(yyjson_set_str(&str, "s"));
    unsafe_yyjson_set_arr(&arr, 0);
    unsafe_yyjson_set_obj(&obj, 0);
    yy_assert(yyjson_set_uint(&num, 7));
    odd.tag = (u64)YYJSON_TYPE_NUM | (3 << 3); // not uint, sint or real

    expect_fail(YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE,
                true, yyjson_sw_write_num(sw, &odd));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE,
                true, yyjson_sw_write_num(sw, &str));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE,
                true, yyjson_sw_write_num(sw, &arr));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE,
                true, yyjson_sw_write_scalar(sw, &arr));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE,
                true, yyjson_sw_write_scalar(sw, &obj));

    // scalars and unchanged raw values
    each_dst(m) {
        sw_writer w;
        wr_open(&w, *m, NULL, 64, 2);
        yy_assert(yyjson_sw_arr_begin(&w.sw));
        yy_assert(yyjson_sw_write_scalar(&w.sw, &raw));
        yy_assert(yyjson_sw_write_scalar(&w.sw, &str));
        yy_assert(yyjson_sw_write_scalar(&w.sw, &num));
        yy_assert(yyjson_sw_write_num(&w.sw, &num));
        yy_assert(yyjson_sw_write_num(&w.sw, &raw));
        yy_assert(yyjson_sw_arr_end(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        wr_expect(&w, "[123,\"s\",7,7,123]");
        wr_close(&w);
    }
}

// Calls disallowed in the current writer state fail with INVALID_PARAMETER.
static void test_sw_state(void) {
    // key outside an object
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_write_key(sw, "a"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_arr_begin(sw), yyjson_sw_write_key(sw, "a"));

    // value in an object without a key
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_null(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_str(sw, "a"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_uint(sw, 1));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_write_raw(sw, "1"));
    if (SW_DEPTH_OK(2)) {
        expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                    yyjson_sw_obj_begin(sw), yyjson_sw_arr_begin(sw));
        expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                    yyjson_sw_obj_begin(sw), yyjson_sw_obj_begin(sw));
    }

    // two keys in a row, or closing an object right after a key
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a"),
                yyjson_sw_write_key(sw, "b"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a"),
                yyjson_sw_obj_end(sw));

    // mismatched or unmatched container close
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_arr_begin(sw), yyjson_sw_obj_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw), yyjson_sw_arr_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_arr_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_obj_end(sw));

    // second root value without doc_end
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw), yyjson_sw_write_null(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw), yyjson_sw_arr_begin(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw), yyjson_sw_write_key(sw, "a"));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw), yyjson_sw_write_str(sw, "a"));

    // doc_end without a complete root
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_doc_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_arr_begin(sw), yyjson_sw_doc_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw) && yyjson_sw_finish(sw),
                yyjson_sw_doc_end(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw) && yyjson_sw_doc_end(sw),
                yyjson_sw_doc_end(sw));

    // premature finish
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                true, yyjson_sw_finish(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_arr_begin(sw), yyjson_sw_finish(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a"),
                yyjson_sw_finish(sw));
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER,
                yyjson_sw_write_null(sw) && yyjson_sw_doc_end(sw) &&
                yyjson_sw_arr_begin(sw),
                yyjson_sw_finish(sw));

    // writes after finish fail; repeating finish is a no-op
#define after_finish(call) \
    expect_fail(YYJSON_WRITE_ERROR_INVALID_PARAMETER, \
                yyjson_sw_write_null(sw) && yyjson_sw_finish(sw), call)
    after_finish(yyjson_sw_write_str(sw, "a"));
    after_finish(yyjson_sw_write_strn(sw, "a", 1));
    after_finish(yyjson_sw_write_uint(sw, 1));
    after_finish(yyjson_sw_write_real(sw, 0.5));
    after_finish(yyjson_sw_write_raw(sw, "1"));
    after_finish(yyjson_sw_write_key(sw, "a"));
    after_finish(yyjson_sw_arr_begin(sw));
    after_finish(yyjson_sw_obj_begin(sw));
#undef after_finish
    each_dst(m) {
        sw_writer w;
        wr_open(&w, *m, &(yyjson_sw_opts){ YYJSON_WRITE_NEWLINE_AT_END, 0, 0 },
                64, 2);
        yy_assert(yyjson_sw_write_null(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        yy_assert(yyjson_sw_get_len(&w.sw) == 5);
        yy_assert(!yyjson_sw_write_null(&w.sw));
        wr_bad(&w, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    }
}

static void test_sw_nan(void) {
    f64 bad[5];
    usize i;
    bad[0] = INFINITY;
    bad[1] = -INFINITY;
    bad[2] = NAN;
    bad[3] = -NAN;
    bad[4] = HUGE_VAL;
    each_dst(m) {
        for (i = 0; i < yy_nelems(bad); i++) {
            sw_writer w;
            yyjson_val num;
            yyjson_write_flag flg[] = {
                0, YYJSON_WRITE_ALLOW_INF_AND_NAN, YYJSON_WRITE_ESCAPE_UNICODE,
            };
            usize f;
            for (f = 0; f < yy_nelems(flg); f++) {
                // streaming writer never writes NaN/Inf literals
                wr_open(&w, *m, &(yyjson_sw_opts){ flg[f], 0, 0 }, 64, 1);
                yy_assert(yyjson_sw_arr_begin(&w.sw));
                yy_assert(!yyjson_sw_write_real(&w.sw, bad[i]));
                wr_bad(&w, YYJSON_WRITE_ERROR_NAN_OR_INF);

                unsafe_yyjson_set_real(&num, bad[i]);
                wr_open(&w, *m, &(yyjson_sw_opts){ flg[f], 0, 0 }, 64, 1);
                yy_assert(!yyjson_sw_write_num(&w.sw, &num));
                wr_bad(&w, YYJSON_WRITE_ERROR_NAN_OR_INF);
                wr_open(&w, *m, &(yyjson_sw_opts){ flg[f], 0, 0 }, 64, 1);
                yy_assert(!yyjson_sw_write_scalar(&w.sw, &num));
                wr_bad(&w, YYJSON_WRITE_ERROR_NAN_OR_INF);
            }
        }
    }
}

// Errors are sticky: subsequent calls fail without changing the first error.
static void test_sw_sticky(void) {
    each_dst(m) {
        sw_writer w;
        yyjson_sw *sw;
        yyjson_write_err err1, err2;
        yyjson_val num = {0};
        u64 len;

        wr_open(&w, *m, NULL, 64, 4);
        sw = &w.sw;
        yy_assert(yyjson_sw_obj_begin(sw));
        yy_assert(yyjson_sw_write_key(sw, "k"));
        yy_assert(yyjson_sw_write_uint(sw, 1));
        yy_assert(!yyjson_sw_write_key(sw, NULL));
        expect_sw_err(sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
        yy_assert(yyjson_sw_get_err(sw, &err1) ==
                  YYJSON_WRITE_ERROR_INVALID_PARAMETER);
        len = yyjson_sw_get_len(sw);

        // a valid call fails, and an invalid one does not replace the error
        yy_assert(yyjson_set_uint(&num, 2));
        yy_assert(!yyjson_sw_write_key(sw, "a"));
        yy_assert(!yyjson_sw_write_uint(sw, 1));
        yy_assert(!yyjson_sw_write_sint(sw, -1));
        yy_assert(!yyjson_sw_write_real(sw, NAN));
        yy_assert(!yyjson_sw_write_num(sw, &num));
        yy_assert(!yyjson_sw_write_scalar(sw, &num));
        yy_assert(!yyjson_sw_write_str(sw, "x"));
        yy_assert(!yyjson_sw_write_raw(sw, "1"));
        yy_assert(!yyjson_sw_write_bool(sw, true));
        yy_assert(!yyjson_sw_write_null(sw));
        yy_assert(!yyjson_sw_arr_begin(sw));
        yy_assert(!yyjson_sw_obj_begin(sw));
        yy_assert(!yyjson_sw_arr_end(sw));
        yy_assert(!yyjson_sw_obj_end(sw));
        yy_assert(!yyjson_sw_doc_end(sw));
        yy_assert(!yyjson_sw_flush(sw));
        yy_assert(!yyjson_sw_finish(sw));
        yy_assert(yyjson_sw_get_err(sw, &err2) == err1.code);
        yy_assert(err2.code == err1.code && err2.msg == err1.msg);
        yy_assert(yyjson_sw_get_len(sw) == len && yyjson_sw_get_depth(sw) == 1);
        wr_close(&w);
    }
}



/*==============================================================================
 * MARK: - Depth
 *============================================================================*/

static void test_sw_depth(void) {
    if (!SW_DEPTH_OK(3)) return;
    each_dst(m) {
        sw_writer w;
        yyjson_sw *sw;
        wr_open(&w, *m, NULL, 64, 3);
        sw = &w.sw;
        yy_assert(yyjson_sw_get_depth(sw) == 0);
        yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_NONE);
        yy_assert(yyjson_sw_obj_begin(sw) && yyjson_sw_get_depth(sw) == 1);
        yy_assert(yyjson_sw_write_key(sw, "a") && yyjson_sw_get_depth(sw) == 1);
        yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_OBJ);
        yy_assert(yyjson_sw_arr_begin(sw) && yyjson_sw_get_depth(sw) == 2);
        yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_ARR);
        yy_assert(yyjson_sw_write_null(sw) && yyjson_sw_get_depth(sw) == 2);
        yy_assert(yyjson_sw_arr_begin(sw) && yyjson_sw_get_depth(sw) == 3);
        yy_assert(yyjson_sw_arr_end(sw) && yyjson_sw_get_depth(sw) == 2);
        yy_assert(yyjson_sw_arr_end(sw) && yyjson_sw_get_depth(sw) == 1);
        yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_OBJ);
        yy_assert(yyjson_sw_write_key(sw, "b"));
        yy_assert(yyjson_sw_obj_begin(sw) && yyjson_sw_obj_end(sw));
        yy_assert(yyjson_sw_get_depth(sw) == 1);
        yy_assert(yyjson_sw_obj_end(sw) && yyjson_sw_get_depth(sw) == 0);
        yy_assert(yyjson_sw_get_ctn_type(sw) == YYJSON_TYPE_NONE);
        yy_assert(yyjson_sw_finish(sw) && yyjson_sw_get_depth(sw) == 0);
        wr_close(&w);
    }
}

static void test_sw_max_depth(void) {
    usize obj, lim, depth;
    for (obj = 0; obj < 2; obj++) {
        for (lim = 1; lim <= 4; lim++) {
            usize eff = lim;
#if YYJSON_WRITER_DEPTH_LIMIT
            if (eff > (usize)YYJSON_WRITER_DEPTH_LIMIT) {
                eff = (usize)YYJSON_WRITER_DEPTH_LIMIT;
            }
#endif
            for (depth = 1; depth <= 6; depth++) {
                each_dst(m) {
                    sw_writer w;
                    yyjson_sw *sw;
                    usize i;
                    bool ok = true;
                    wr_open(&w, *m, &(yyjson_sw_opts){ 0, lim, 0 }, 128, 6);
                    sw = &w.sw;
                    for (i = 0; i < depth && ok; i++) {
                        if (i && obj) ok = yyjson_sw_write_key(sw, "a");
                        ok = ok && (obj ? yyjson_sw_obj_begin(sw) :
                                          yyjson_sw_arr_begin(sw));
                    }
                    if (depth <= eff) {
                        yy_assert(ok);
                        expect_sw_ok(sw);
                        wr_close(&w);
                    } else {
                        yy_assert(!ok);
                        yy_assert(yyjson_sw_get_depth(sw) == eff);
                        wr_bad(&w, YYJSON_WRITE_ERROR_DEPTH);
                    }
                }
            }
        }
    }
}

// Deep nesting exceeding the buffer or callback window size.
static void test_sw_deep(void) {
    enum { depth = 20000 };
    char *expect;
    if (!SW_DEPTH_OK(depth)) return;
    expect = (char *)malloc(depth * 2 + 8);
    yy_assert(expect != NULL);
    memset(expect, '[', depth);
    memcpy(expect + depth, "null", 4);
    memset(expect + depth + 4, ']', depth);
    expect[depth * 2 + 4] = '\0';

    each_dst(m) {
        sw_writer w;
        usize i;
        wr_open(&w, *m, &(yyjson_sw_opts){ 0, depth, 0 }, depth * 2 + 8, depth);
        for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_begin(&w.sw));
        yy_assert(yyjson_sw_get_depth(&w.sw) == depth);
        yy_assert(yyjson_sw_write_null(&w.sw));
        for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_end(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        wr_expect(&w, expect);
        wr_close(&w);
    }
    free(expect);
}

// Deep pretty-printed indentation exceeding the writer's indent chunk size.
// Keeps depth one level below the compile-time limit so DOM can build `expect`.
static void test_sw_deep_pretty(void) {
    usize steps = 69; // root array, then an object and an array each step
    usize depth, f;
    const yyjson_write_flag flags[] = {
        YYJSON_WRITE_PRETTY,
        YYJSON_WRITE_PRETTY_TWO_SPACES,
        YYJSON_WRITE_PRETTY_TABS,
    };
#if YYJSON_WRITER_DEPTH_LIMIT
    if ((usize)YYJSON_WRITER_DEPTH_LIMIT < 2) return;
    if (1 + 2 * steps >= (usize)YYJSON_WRITER_DEPTH_LIMIT) {
        steps = ((usize)YYJSON_WRITER_DEPTH_LIMIT - 2) / 2;
    }
#endif
    depth = 1 + 2 * steps;
    for (f = 0; f < yy_nelems(flags); f++) {
        yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *root = yyjson_mut_arr(doc), *cur = root;
        char *expect;
        usize i;
        yyjson_mut_doc_set_root(doc, root);
        for (i = 0; i < steps; i++) {
            yyjson_mut_val *obj = yyjson_mut_obj(doc);
            yyjson_mut_val *arr = yyjson_mut_arr(doc);
            yy_assert(yyjson_mut_arr_add_str(doc, cur, "s"));
            yy_assert(yyjson_mut_arr_append(cur, obj));
            yy_assert(yyjson_mut_obj_add_val(doc, obj, "k", arr));
            cur = arr;
        }
        expect = yyjson_mut_write(doc, flags[f], NULL);
        yy_assert(expect != NULL);

        each_dst(m) {
            sw_writer w;
            wr_open(&w, *m, &(yyjson_sw_opts){ flags[f], 0, 0 },
                      strlen(expect) + 2 * depth, depth);
            for (i = 0; i < steps; i++) {
                yy_assert(yyjson_sw_arr_begin(&w.sw));
                yy_assert(yyjson_sw_write_str(&w.sw, "s"));
                yy_assert(yyjson_sw_obj_begin(&w.sw));
                yy_assert(yyjson_sw_write_key(&w.sw, "k"));
            }
            yy_assert(yyjson_sw_arr_begin(&w.sw));
            for (i = 0; i < steps; i++) {
                yy_assert(yyjson_sw_arr_end(&w.sw));
                yy_assert(yyjson_sw_obj_end(&w.sw));
            }
            yy_assert(yyjson_sw_arr_end(&w.sw));
            yy_assert(yyjson_sw_finish(&w.sw));
            wr_expect(&w, expect);
            wr_close(&w);
        }
        free(expect);
        yyjson_mut_doc_free(doc);
    }
}



/*==============================================================================
 * MARK: - Memory
 *============================================================================*/

// Each document fits in a buffer of its output size plus one byte.
typedef struct {
    sw_script fn;
    yyjson_write_flag flg;
    usize depth;
    const char *expect;
} fit_case;

static bool sw_null(yyjson_sw *sw) {
    return yyjson_sw_write_null(sw);
}

static bool sw_line(yyjson_sw *sw) {
    return yyjson_sw_write_null(sw) && yyjson_sw_doc_end(sw);
}

static bool sw_empty(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw);
}

static bool sw_one(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) && yyjson_sw_write_null(sw) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_comma(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) && yyjson_sw_write_uint(sw, 1) &&
           yyjson_sw_arr_begin(sw) && yyjson_sw_arr_end(sw) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_member(yyjson_sw *sw) {
    return yyjson_sw_obj_begin(sw) && yyjson_sw_write_key(sw, "a") &&
           yyjson_sw_write_uint(sw, 1) && yyjson_sw_obj_end(sw);
}

static bool sw_triple(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) && yyjson_sw_arr_begin(sw) &&
           yyjson_sw_arr_begin(sw) && yyjson_sw_write_null(sw) &&
           yyjson_sw_arr_end(sw) && yyjson_sw_arr_end(sw) &&
           yyjson_sw_arr_end(sw);
}

static bool sw_two_strs(yyjson_sw *sw) {
    return yyjson_sw_arr_begin(sw) && yyjson_sw_write_str(sw, "1234567890") &&
           yyjson_sw_write_str(sw, "a\n") && yyjson_sw_arr_end(sw);
}

static bool sw_long_str(yyjson_sw *sw) {
    static const char str[] =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaa";
    return yyjson_sw_write_str(sw, str);
}

static bool sw_escapes(yyjson_sw *sw) {
    return yyjson_sw_write_str(sw, "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n");
}

static void test_sw_fit(void) {
    const fit_case cases[] = {
        { sw_null, 0, 0, "null" },
        { sw_empty, 0, 1, "[]" },
        { sw_one, 0, 1, "[null]" },
        { sw_comma, 0, 2, "[1,[]]" },
        { sw_member, 0, 1, "{\"a\":1}" },
        { sw_triple, 0, 3, "[[[null]]]" },
        { sw_two_strs, 0, 1, "[\"1234567890\",\"a\\n\"]" },
        { sw_long_str, 0, 0,
          "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
          "aaaaaaaaaaaaaaa\"" },
        { sw_escapes, 0, 0,
          "\"\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n\"" },
        { sw_one, YYJSON_WRITE_PRETTY, 1, "[\n    null\n]" },
        { sw_one, YYJSON_WRITE_PRETTY_TWO_SPACES, 1, "[\n  null\n]" },
        { sw_one, YYJSON_WRITE_PRETTY_TABS, 1, "[\n\tnull\n]" },
        { sw_one, YYJSON_WRITE_NEWLINE_AT_END, 1, "[null]\n" },
        { sw_null, YYJSON_WRITE_NEWLINE_AT_END, 0, "null\n" },
        { sw_line, 0, 0, "null\n" },
        { sw_line, YYJSON_WRITE_NEWLINE_AT_END, 0, "null\n" },
    };
    usize i, cap;
    for (i = 0; i < yy_nelems(cases); i++) {
        usize len = strlen(cases[i].expect);
        if (!SW_DEPTH_OK(cases[i].depth)) continue;
        for (cap = len; cap <= len + 3; cap++) {
            sw_writer w;
            bool ok;
            wr_open(&w, dst_modes[0], &(yyjson_sw_opts){ cases[i].flg, 0, 0 }, cap, 0);
            ok = cases[i].fn(&w.sw) && yyjson_sw_finish(&w.sw);
            if (cap < len + 1) {
                yy_assert(!ok);
                wr_bad(&w, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
            } else {
                yy_assert(ok);
                wr_expect(&w, cases[i].expect);
                wr_close(&w);
            }
        }
    }
    // 1-byte buffer only has room for the null-terminator
    {
        yyjson_sw sw;
        char buf[1] = { 0x5A };
        yy_assert(yyjson_sw_init_buf(&sw, buf, 1, NULL));
        yy_assert(!yyjson_sw_write_uint(&sw, 0));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
        yyjson_sw_free(&sw);
    }
}



/*==============================================================================
 * MARK: - Callback
 *============================================================================*/

// Flush sends buffered bytes without changing total output length.
static void test_sw_flush(void) {
    test_sink out = {0};
    yyjson_sw sw = {0};
    char buf[64];
    usize calls;

    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, NULL));
    yy_assert(yyjson_sw_obj_begin(&sw));
    yy_assert(yyjson_sw_write_key(&sw, "a"));
    yy_assert(yyjson_sw_write_uint(&sw, 1));
    // `{"a":1` is in the window, nothing is pushed yet
    yy_assert(out.calls == 0 && yyjson_sw_get_len(&sw) == 6);
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(out.calls == 1 && out.len == 6 && yyjson_sw_get_len(&sw) == 6);

    // nothing to push, no call with zero bytes
    calls = out.calls;
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(out.calls == calls && yyjson_sw_get_len(&sw) == 6);

    // the document goes on
    yy_assert(yyjson_sw_write_key(&sw, "b"));
    if (SW_DEPTH_OK(2)) {
        yy_assert(yyjson_sw_arr_begin(&sw));
        yy_assert(yyjson_sw_write_str(&sw, "x"));
        yy_assert(yyjson_sw_flush(&sw));
        yy_assert(yyjson_sw_write_str(&sw, "y"));
        yy_assert(yyjson_sw_arr_end(&sw));
    } else {
        yy_assert(yyjson_sw_write_str(&sw, "x"));
        yy_assert(yyjson_sw_flush(&sw));
        yy_assert(yyjson_sw_write_key(&sw, "c"));
        yy_assert(yyjson_sw_write_str(&sw, "y"));
    }
    yy_assert(yyjson_sw_obj_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.len == yyjson_sw_get_len(&sw));
    yy_assert(!strcmp(out.dat, SW_DEPTH_OK(2) ?
                      "{\"a\":1,\"b\":[\"x\",\"y\"]}" :
                      "{\"a\":1,\"b\":\"x\",\"c\":\"y\"}"));
    yyjson_sw_free(&sw);
    sink_free(&out);

    // a small document is pushed once, by the finish
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, NULL));
    yy_assert(yyjson_sw_arr_begin(&sw) && yyjson_sw_arr_end(&sw));
    yy_assert(out.calls == 0);
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.calls == 1 && out.len == 2);
    yyjson_sw_free(&sw);
    sink_free(&out);

    // flush each line as it is written
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, NULL));
    yy_assert(yyjson_sw_write_uint(&sw, 1));
    yy_assert(yyjson_sw_doc_end(&sw));
    yy_assert(out.calls == 0);
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(!strcmp(out.dat, "1\n"));
    yy_assert(yyjson_sw_write_uint(&sw, 2));
    yy_assert(yyjson_sw_doc_end(&sw));
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(!strcmp(out.dat, "1\n2\n"));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.calls == 2);
    yyjson_sw_free(&sw);
    sink_free(&out);

    // memory writers have nowhere to push to
    yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), NULL));
    yy_assert(yyjson_sw_arr_begin(&sw));
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(yyjson_sw_get_len(&sw) == 1);
    yy_assert(yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(yyjson_sw_get_len(&sw) == 2 && !memcmp(buf, "[]", 3));
    yyjson_sw_free(&sw);

    yy_assert(yyjson_sw_init_dyn(&sw, 0, NULL, NULL));
    yy_assert(yyjson_sw_arr_begin(&sw));
    yy_assert(yyjson_sw_flush(&sw));
    yy_assert(yyjson_sw_get_len(&sw) == 1);
    yy_assert(yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    {
        usize len = 0;
        const char *dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat != NULL && len == 2 && !memcmp(dat, "[]", 3));
    }
    yyjson_sw_free(&sw);
}

// Builds `n` repeats of a test string along with its expected escaped output.
static void str_make(test_sink *src, test_sink *ref, usize kind, usize n, bool esc) {
    static const char *units[] = {
        "x", "a\n\t\"\\", "A\xe4\xb8\xad\xf0\x9f\x98\x80",
    };
    static const char *refs[2][3] = {
        { "x", "a\\n\\t\\\"\\\\", "A\xe4\xb8\xad\xf0\x9f\x98\x80" },
        { "x", "a\\n\\t\\\"\\\\", "A\\u4E2D\\uD83D\\uDE00" },
    };
    usize i;
    for (i = 0; i < n; i++) {
        sink_puts(src, units[kind]);
        sink_puts(ref, refs[esc][kind]);
    }
}

// Strings, keys, and raw values much longer than the window write in chunks.
static void test_sw_long(void) {
    static const usize counts[] = { 0, 1, 2, 3, 10, 31, 64, 129, 500, 2000 };
    usize kind, i, f;
    for (kind = 0; kind < 3; kind++) {
        for (i = 0; i < yy_nelems(counts); i++) {
            for (f = 0; f < 2; f++) {
                test_sink src = {0}, ref = {0}, expect = {0};
                yyjson_write_flag flg = f ? YYJSON_WRITE_ESCAPE_UNICODE : 0;
                str_make(&src, &ref, kind, counts[i], f != 0);
                if (!src.dat) sink_puts(&src, "");
                if (!ref.dat) sink_puts(&ref, "");

                // a string
                sink_puts(&expect, "\"");
                sink_puts(&expect, ref.dat);
                sink_puts(&expect, "\"");
                each_dst(m) {
                    sw_writer w;
                    wr_open(&w, *m, &(yyjson_sw_opts){ flg, 0, 0 }, expect.len + 1, 0);
                    yy_assert(yyjson_sw_write_strn(&w.sw, src.dat, src.len));
                    yy_assert(yyjson_sw_finish(&w.sw));
                    wr_expect(&w, expect.dat);
                    wr_close(&w);
                }

                // a key
                expect.len = 0;
                sink_puts(&expect, "{\"");
                sink_puts(&expect, ref.dat);
                sink_puts(&expect, "\":0}");
                each_dst(m) {
                    sw_writer w;
                    wr_open(&w, *m, &(yyjson_sw_opts){ flg, 0, 0 }, expect.len + 1, 1);
                    yy_assert(yyjson_sw_obj_begin(&w.sw));
                    yy_assert(yyjson_sw_write_keyn(&w.sw, src.dat, src.len));
                    yy_assert(yyjson_sw_write_uint(&w.sw, 0));
                    yy_assert(yyjson_sw_obj_end(&w.sw));
                    yy_assert(yyjson_sw_finish(&w.sw));
                    wr_expect(&w, expect.dat);
                    wr_close(&w);
                }

                // a raw value is not escaped
                if (f == 0 && src.len) {
                    expect.len = 0;
                    sink_puts(&expect, "[");
                    sink_puts(&expect, src.dat);
                    sink_puts(&expect, "]");
                    each_dst(m) {
                        sw_writer w;
                        wr_open(&w, *m, NULL, expect.len + 1, 1);
                        yy_assert(yyjson_sw_arr_begin(&w.sw));
                        yy_assert(yyjson_sw_write_rawn(&w.sw, src.dat, src.len));
                        yy_assert(yyjson_sw_arr_end(&w.sw));
                        yy_assert(yyjson_sw_finish(&w.sw));
                        wr_expect(&w, expect.dat);
                        wr_close(&w);
                    }
                }
                sink_free(&src);
                sink_free(&ref);
                sink_free(&expect);
            }
        }
    }
}

// Long plain ASCII prefix followed by a late escape or UTF-8 sequence.
static void test_sw_late_escape(void) {
    static const usize prefixes[] = { 255, 256, 257, 288, 1024, 4095, 4096 };
    static const char *tails[] = {
        "", "\"", "\n", "\\", "/", "\x01", "\xe4\xb8\xad", "\"tail\\",
    };
    const yyjson_write_flag flgs[] = {
        0, YYJSON_WRITE_ESCAPE_SLASHES, YYJSON_WRITE_ESCAPE_UNICODE,
    };
    usize i, t, f;

    for (i = 0; i < yy_nelems(prefixes); i++) {
        for (t = 0; t < yy_nelems(tails); t++) {
            usize plen = prefixes[i];
            usize tlen = strlen(tails[t]);
            usize len = plen + tlen;
            char *buf = (char *)malloc(len + 1);
            yyjson_val val;
            yy_assert(buf != NULL);
            memset(buf, 'a', plen);
            memcpy(buf + plen, tails[t], tlen + 1);
            unsafe_yyjson_set_strn(&val, buf, len);

            for (f = 0; f < yy_nelems(flgs); f++) {
                usize ref_len = 0;
                char *ref = yyjson_val_write(&val, flgs[f], &ref_len);
                yy_assert(ref != NULL);

                each_dst(m) {
                    sw_writer w;
                    wr_open(&w, *m, &(yyjson_sw_opts){ flgs[f], 0, 0 },
                            ref_len + 1, 0);
                    yy_assert(yyjson_sw_write_strn(&w.sw, buf, len));
                    yy_assert(yyjson_sw_finish(&w.sw));
                    wr_expect(&w, ref);
                    wr_close(&w);
                }

                // exact memory boundary: ref_len fails, ref_len + 1 fits
                {
                    char *mem = (char *)malloc(ref_len + 1);
                    yyjson_sw sw;
                    yyjson_sw_opts opts = { flgs[f], 0, 0 };
                    yy_assert(mem != NULL);
                    yy_assert(yyjson_sw_init_buf(&sw, mem, ref_len, &opts));
                    yy_assert(!yyjson_sw_write_strn(&sw, buf, len) ||
                              !yyjson_sw_finish(&sw));
                    expect_sw_err(&sw, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
                    yyjson_sw_free(&sw);
                    free(mem);
                }

                free(ref);
            }
            free(buf);
        }
    }

#if !YYJSON_DISABLE_UTF8_VALIDATION
    // invalid UTF-8 after a long plain prefix
    {
        usize plen = 1024;
        char *buf = (char *)malloc(plen + 2);
        yy_assert(buf != NULL);
        memset(buf, 'a', plen);
        buf[plen] = '\xff';
        buf[plen + 1] = 'b';

        each_dst(m) {
            sw_writer w;
            wr_open(&w, *m, NULL, plen + 64, 0);
            yy_assert(!yyjson_sw_write_strn(&w.sw, buf, plen + 2));
            wr_bad(&w, YYJSON_WRITE_ERROR_INVALID_STRING);
        }

#if !YYJSON_DISABLE_NON_STANDARD
        {
            yyjson_val val;
            usize ref_len = 0;
            char *ref;
            unsafe_yyjson_set_strn(&val, buf, plen + 2);
            ref = yyjson_val_write(&val, YYJSON_WRITE_ALLOW_INVALID_UNICODE,
                                   &ref_len);
            yy_assert(ref != NULL);
            each_dst(m) {
                sw_writer w;
                wr_open(&w, *m,
                        &(yyjson_sw_opts){ YYJSON_WRITE_ALLOW_INVALID_UNICODE,
                                           0, 0 },
                        ref_len + 1, 0);
                yy_assert(yyjson_sw_write_strn(&w.sw, buf, plen + 2));
                yy_assert(yyjson_sw_finish(&w.sw));
                wr_expect(&w, ref);
                wr_close(&w);
            }
            free(ref);
        }
#endif
        free(buf);
    }
#endif

    // callback failure while writing the long plain prefix
    for (i = 0; i <= 2; i++) {
        char src[257];
        yyjson_sw sw;
        yyjson_sw_opts opt = { 0, 0, 16 };
        sw_fail fail = { i };
        memset(src, 'a', 256);
        src[256] = '\n';
        yy_assert(yyjson_sw_init_cb(&sw, fail_write, &fail, &opt, NULL));
        yy_assert(!yyjson_sw_write_strn(&sw, src, sizeof(src)));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_STREAMING_IO);
        yy_assert(!yyjson_sw_finish(&sw));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_STREAMING_IO);
        yyjson_sw_free(&sw);
    }
}

// Chunks never exceed `win_size`, and larger windows make fewer calls.
static void test_sw_win_size(void) {
    static const usize wins[] = { 1, 2, 3, 4, 5, 6, 7, 100, 128, 4096, 16384, 70000 };
    test_sink src = {0}, ref = {0}, expect = {0};
    usize i, prev = (usize)-1;
    str_make(&src, &ref, 1, 1000, false);
    sink_puts(&expect, "[\"");
    sink_puts(&expect, ref.dat);
    sink_puts(&expect, "\",1,2,3,4,5,6,7,8,9]");

    for (i = 0; i < yy_nelems(wins); i++) {
        test_sink out = {0};
        yyjson_sw sw = {0};
        usize k;
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
                  &(yyjson_sw_opts){ 0, 0, wins[i] }, NULL));
        yy_assert(yyjson_sw_arr_begin(&sw));
        yy_assert(yyjson_sw_write_strn(&sw, src.dat, src.len));
        for (k = 1; k < 10; k++) yy_assert(yyjson_sw_write_uint(&sw, k));
        yy_assert(yyjson_sw_arr_end(&sw));
        yy_assert(yyjson_sw_finish(&sw));
        yy_assert(out.len == expect.len && !memcmp(out.dat, expect.dat, out.len));
        yy_assert(out.max_chunk <= wins[i]);
        yy_assert(out.calls <= prev);
        prev = out.calls;
        yyjson_sw_free(&sw);
        sink_free(&out);
    }
    yy_assert(prev == 1);

    // direct writes to the callback can fill the full window
    for (i = 0; i < 2; i++) {
        sw_writer w;
        dst_mode m = { i ? DST_POOL : DST_CB, 8 };
        wr_open(&w, m, NULL, 0, 1);
        yy_assert(yyjson_sw_arr_begin(&w.sw));
        yy_assert(yyjson_sw_write_str(&w.sw, "0123456789abcdef"));
        yy_assert(w.out.max_chunk > 0 && w.out.max_chunk <= m.win);
        w.out.max_chunk = 0;
        yy_assert(yyjson_sw_write_raw(&w.sw, "1234567890"));
        yy_assert(w.out.max_chunk == m.win);
        yy_assert(yyjson_sw_arr_end(&w.sw));
        yy_assert(yyjson_sw_finish(&w.sw));
        wr_expect(&w, "[\"0123456789abcdef\",1234567890]");
        wr_close(&w);
    }

#if !YYJSON_WRITER_DEPTH_LIMIT
    // deep nesting grows the buffer instead of flushing tiny chunks
    {
        enum { win = 512, depth = win - 4 };
        yyjson_sw_opts opts = { 0, 0, win };
        test_sink out = {0};
        yyjson_sw sw = {0};
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, &opts, NULL));
        for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_begin(&sw));
        for (i = 0; i < 1024; i++) yy_assert(yyjson_sw_write_uint(&sw, 123));
        for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_end(&sw));
        yy_assert(yyjson_sw_finish(&sw));
        yy_assert(out.calls < 16);
        yyjson_sw_free(&sw);
        sink_free(&out);
    }
#endif

    sink_free(&src);
    sink_free(&ref);
    sink_free(&expect);
}

// Options are applied before allocating the output buffer.
static void test_sw_options(void) {
    test_sink out = {0};
    yyjson_sw sw;
    yyjson_sw_opts opts = {0};
    test_pool pool;
    test_alc ctx;
    yyjson_alc alc;
    char buf[64];

    yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), &opts));
    yy_assert(sw.max_depth == (YYJSON_WRITER_DEPTH_LIMIT ?
                               YYJSON_WRITER_DEPTH_LIMIT : SIZE_MAX));
    yy_assert(yyjson_sw_write_null(&sw) && yyjson_sw_finish(&sw));
    yyjson_sw_free(&sw);
    opts.max_depth = SIZE_MAX;
    yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), &opts));
    yy_assert(sw.max_depth == (YYJSON_WRITER_DEPTH_LIMIT ?
                               YYJSON_WRITER_DEPTH_LIMIT : SIZE_MAX));
    yyjson_sw_free(&sw);
#if YYJSON_WRITER_DEPTH_LIMIT
    opts.max_depth = (usize)YYJSON_WRITER_DEPTH_LIMIT + 1;
    yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), &opts));
    yy_assert(sw.max_depth == (usize)YYJSON_WRITER_DEPTH_LIMIT);
    yyjson_sw_free(&sw);
#endif
    opts.max_depth = 0;
    opts.win_size = 1;
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, &opts, NULL));
    yy_assert(yyjson_sw_arr_begin(&sw) &&
              yyjson_sw_write_bool(&sw, false) &&
              yyjson_sw_write_null(&sw) &&
              yyjson_sw_arr_end(&sw) &&
              yyjson_sw_finish(&sw));
    yy_assert(out.len == 12 && !memcmp(out.dat, "[false,null]", 12));
    yyjson_sw_free(&sw);
    sink_free(&out);

    opts.win_size = (usize)1 << 20;
    test_alc_init(&alc, &ctx, NULL, 1, SIZE_MAX);
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, &opts, &alc));
    yy_assert(ctx.calls == 1);
    yy_assert(yyjson_sw_arr_begin(&sw) && yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yyjson_sw_free(&sw);
    sink_free(&out);
    test_alc_init(&alc, &ctx, NULL, 1, 1024);
    yy_assert(!yyjson_sw_init_cb(&sw, sink_write, &out, &opts, &alc));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_MEMORY_ALLOCATION);
    yyjson_sw_free(&sw);

    opts.win_size = SIZE_MAX;
    yy_assert(!yyjson_sw_init_cb(&sw, sink_write, &out, &opts, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yyjson_sw_free(&sw);
    yy_assert(!yyjson_sw_init_buf(&sw, buf, SIZE_MAX, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yyjson_sw_free(&sw);
    yy_assert(!yyjson_sw_init_dyn(&sw, SIZE_MAX, NULL, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yyjson_sw_free(&sw);

    // with a pool, win_size acts as an upper bound
    pool_init(&pool, 1024, 0);
    opts.win_size = 4096;
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, &opts, &pool.alc));
    yy_assert(yyjson_sw_arr_begin(&sw) && yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.len == 2);
    yyjson_sw_free(&sw);
    pool_free(&pool);
    sink_free(&out);
}



/*==============================================================================
 * MARK: - I/O
 *============================================================================*/

// Document mixing buffered writes and direct callback writes.
static bool sw_big(yyjson_sw *sw) {
    static const char raw[] =
        "{\"r\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,"
        "25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47]}";
    char str[300];
    usize i;
    memset(str, 'x', sizeof(str));
    str[10] = '\n';
    if (!yyjson_sw_arr_begin(sw)) return false;
    for (i = 0; i < 20; i++) {
        if (!yyjson_sw_write_strn(sw, str, sizeof(str)) ||
            !yyjson_sw_write_rawn(sw, raw, sizeof(raw) - 1) ||
            !yyjson_sw_write_uint(sw, i) ||
            (SW_DEPTH_OK(2) &&
             (!yyjson_sw_arr_begin(sw) || !yyjson_sw_arr_end(sw)))) return false;
    }
    return yyjson_sw_arr_end(sw);
}

// Callback failure at any point sets STREAMING_IO and stops further writes.
static void test_sw_io(void) {
    static const usize wins[] = { 0, 5, 64 };
    usize w, done_calls = 0;
    for (w = 0; w < yy_nelems(wins); w++) {
        bool done = false;
        usize left;
        for (left = 0; !done; left++) {
            yyjson_sw sw = {0};
            sw_fail fail = { left };
            yy_assert(yyjson_sw_init_cb(&sw, fail_write, &fail,
                      &(yyjson_sw_opts){ 0, 0, wins[w] }, NULL));
            if (sw_big(&sw) && yyjson_sw_finish(&sw)) {
                expect_sw_ok(&sw);
                done = true;
                done_calls = left;
            } else {
                expect_sw_err(&sw, YYJSON_WRITE_ERROR_STREAMING_IO);
                yy_assert(!yyjson_sw_flush(&sw));
                yy_assert(!yyjson_sw_finish(&sw));
                yy_assert(fail.left == 0);
            }
            yyjson_sw_free(&sw);
            yy_assert(left < 10000);
        }
    }
    yy_assert(done_calls > 0);

    // the first push works, the second does not
    {
        yyjson_sw sw = {0};
        sw_fail fail = { 1 };
        yy_assert(yyjson_sw_init_cb(&sw, fail_write, &fail, NULL, NULL));
        yy_assert(yyjson_sw_write_null(&sw));
        yy_assert(yyjson_sw_flush(&sw));
        yy_assert(yyjson_sw_doc_end(&sw));
        yy_assert(yyjson_sw_write_null(&sw));
        yy_assert(!yyjson_sw_finish(&sw));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_STREAMING_IO);
        yyjson_sw_free(&sw);
    }
}



/*==============================================================================
 * MARK: - Pool
 *============================================================================*/

// Minimum pool size handles small documents through a small window.
static void test_sw_pool_min(void) {
    static const usize wins[] = { 0, 1, 5, 31 };
    static const char *expects[] = {
        "[false,null,-9223372036854775808,0.5,\"a\\n\",[]]",
        "[\n    false,\n    null,\n    -9223372036854775808,\n"
        "    0.5,\n    \"a\\n\",\n    []\n]",
    };
    const yyjson_write_flag flags[] = { 0, YYJSON_WRITE_PRETTY };
    usize off, w, f;
    yy_assert(YYJSON_SW_POOL_SIZE(0, 0) == YYJSON_SW_POOL_SIZE_MIN);
    if (!SW_DEPTH_OK(2)) return;
    for (off = 0; off < 16; off++) {
        for (w = 0; w < yy_nelems(wins); w++) {
            for (f = 0; f < yy_nelems(flags); f++) {
                test_pool pool;
                test_sink out = {0};
                yyjson_sw sw = {0};
                pool_init(&pool, YYJSON_SW_POOL_SIZE_MIN, off);
                yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
                          &(yyjson_sw_opts){ flags[f], 0, wins[w] }, &pool.alc));
                yy_assert(yyjson_sw_arr_begin(&sw));
                yy_assert(yyjson_sw_write_bool(&sw, false));
                yy_assert(yyjson_sw_write_null(&sw));
                yy_assert(yyjson_sw_write_sint(&sw, INT64_MIN));
                yy_assert(yyjson_sw_write_real(&sw, 0.5));
                yy_assert(yyjson_sw_write_str(&sw, "a\n"));
                yy_assert(yyjson_sw_arr_begin(&sw));
                yy_assert(yyjson_sw_arr_end(&sw));
                yy_assert(yyjson_sw_arr_end(&sw));
                yy_assert(yyjson_sw_finish(&sw));
                yy_assert(!strcmp(out.dat, expects[f]));
                if (wins[w]) yy_assert(out.max_chunk <= wins[w]);
                yyjson_sw_free(&sw);
                sink_free(&out);
                pool_free(&pool);
            }
        }
    }
}

// `YYJSON_SW_POOL_SIZE` fits any requested depth and window with a long string.
static void test_sw_pool_guarantee(void) {
    static const usize depths[] = { 0, 1, 257, 1025 };
    static const usize wins[] = { 0, 5, 7, 127, 128, 1024, 16384 };
    char src[4096];
    usize d, w, i;
    memset(src, '\n', sizeof(src));
    for (d = 0; d < yy_nelems(depths); d++) {
        usize depth = depths[d];
        if (!SW_DEPTH_OK(depth)) continue;
        for (w = 0; w < yy_nelems(wins); w++) {
            usize size = YYJSON_SW_POOL_SIZE(wins[w], depth);
            usize len = depth * 2 + sizeof(src) * 2 + 2;
            test_pool pool;
            test_sink out = {0};
            yyjson_sw sw = {0};
            pool_init(&pool, size, w * 5 % 16);
            yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
                      &(yyjson_sw_opts){ 0, depth, wins[w] }, &pool.alc));
            for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_begin(&sw));
            yy_assert(yyjson_sw_write_strn(&sw, src, sizeof(src)));
            for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_end(&sw));
            yy_assert(yyjson_sw_finish(&sw));
            yy_assert(out.max_chunk <= (wins[w] ? wins[w] : size));
            yy_assert(out.len == len);
            for (i = 0; i < depth; i++) {
                yy_assert(out.dat[i] == '[' && out.dat[len - 1 - i] == ']');
            }
            yy_assert(out.dat[depth] == '"' && out.dat[len - depth - 1] == '"');
            for (i = 0; i < sizeof(src); i++) {
                yy_assert(!memcmp(out.dat + depth + 1 + i * 2, "\\n", 2));
            }
            yyjson_sw_free(&sw);
            sink_free(&out);
            pool_free(&pool);
        }
    }
}

// Exceeding pool capacity for deep nesting fails cleanly with BUFFER_LIMIT.
static void test_sw_pool_limit(void) {
    static const usize depths[] = { 512, 2048 };
    usize d, i;
    for (d = 0; d < yy_nelems(depths); d++) {
        usize depth = depths[d];
        test_pool pool;
        test_sink out = {0};
        yyjson_sw sw = {0};
        bool ok = true;
        if (!SW_DEPTH_OK(depth)) continue;
        pool_init(&pool, YYJSON_SW_POOL_SIZE_MIN, d);
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
                  &(yyjson_sw_opts){ 0, depth, 0 }, &pool.alc));
        for (i = 0; i < depth && ok; i++) ok = yyjson_sw_arr_begin(&sw);
        yy_assert(!ok);
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
        yy_assert(!yyjson_sw_write_null(&sw) && !yyjson_sw_finish(&sw));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
        yyjson_sw_free(&sw);
        sink_free(&out);
        pool_free(&pool);
    }
}

// A pool wrapped in a custom allocator is treated as a growable allocator.
static void test_sw_pool_wrapped(void) {
    enum { depth = 20000 };
    yyjson_alc pool, alc;
    test_alc ctx;
    test_sink out = {0};
    yyjson_sw sw = {0};
    char *mem;
    usize i;
    if (!SW_DEPTH_OK(depth)) return;
    mem = (char *)malloc(1 << 20);
    yy_assert(mem != NULL);
    yy_assert(yyjson_alc_pool_init(&pool, mem, 1 << 20));
    test_alc_init(&alc, &ctx, &pool, SIZE_MAX, SIZE_MAX);
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
              &(yyjson_sw_opts){ 0, depth, 0 }, &alc));
    for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_begin(&sw));
    for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.len == depth * 2 && ctx.calls > 1);
    yyjson_sw_free(&sw);
    sink_free(&out);
    free(mem);
}

// Default window stays capped at 16 KiB even with a larger pool.
static void test_sw_pool_win(void) {
    usize raw;
    for (raw = 0; raw < 2; raw++) {
        test_pool pool;
        test_sink out = {0};
        yyjson_sw sw = {0};
        char *src = (char *)malloc(40000);
        yy_assert(src != NULL);
        memset(src, 'a', 40000);
        pool_init(&pool, 65536, 0);
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, &pool.alc));
        yy_assert(raw ? yyjson_sw_write_rawn(&sw, src, 40000) :
                        yyjson_sw_write_strn(&sw, src, 40000));
        yy_assert(yyjson_sw_finish(&sw));
        yy_assert(out.max_chunk <= 16384);
        yy_assert(out.len == 40000 + (raw ? 0 : 2));
        yy_assert(!memcmp(out.dat + (raw ? 0 : 1), src, 40000));
        yyjson_sw_free(&sw);
        sink_free(&out);
        pool_free(&pool);
        free(src);
    }
}



/*==============================================================================
 * MARK: - Allocator
 *============================================================================*/

// Allocation failure at any point fails cleanly with MEMORY_ALLOCATION.
static void test_sw_alloc_fail(void) {
    enum { depth = 20000 };
    usize left, fails = 0, i;
    bool done = false;
    if (!SW_DEPTH_OK(depth)) return;
    for (left = 0; !done; left++) {
        test_sink out = {0};
        yyjson_sw sw = {0};
        test_alc ctx;
        yyjson_alc alc;
        bool ok;
        test_alc_init(&alc, &ctx, NULL, left, SIZE_MAX);
        ok = yyjson_sw_init_cb(&sw, sink_write, &out, &(yyjson_sw_opts){ 0, depth, 0 },
                  &alc);
        if (ok) {
            for (i = 0; i < depth && ok; i++) ok = yyjson_sw_arr_begin(&sw);
            for (i = 0; i < depth && ok; i++) ok = yyjson_sw_arr_end(&sw);
            ok = ok && yyjson_sw_finish(&sw);
        }
        if (!ok) {
            expect_sw_err(&sw, YYJSON_WRITE_ERROR_MEMORY_ALLOCATION);
            fails++;
        } else {
            yy_assert(out.len == depth * 2);
            done = true;
        }
        yyjson_sw_free(&sw);
        sink_free(&out);
        yy_assert(left < 100);
    }
    yy_assert(fails > 0);
}

// Output buffer stays within a bounded memory budget for deep documents.
static void test_sw_alloc_budget(void) {
    enum { depth = 20000 };
    test_sink out = {0};
    yyjson_sw sw = {0};
    test_alc ctx;
    yyjson_alc alc;
    usize i;
    if (!SW_DEPTH_OK(depth)) return;
    test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 65536 + 16384);
    yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out,
              &(yyjson_sw_opts){ 0, depth, 0 }, &alc));
    for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_begin(&sw));
    yy_assert(yyjson_sw_write_null(&sw));
    for (i = 0; i < depth; i++) yy_assert(yyjson_sw_arr_end(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(out.len == depth * 2 + 4);
    yyjson_sw_free(&sw);
    sink_free(&out);
}



/*==============================================================================
 * MARK: - File
 *============================================================================*/

static void test_sw_fp(void) {
#if !YYJSON_FREESTANDING && !YYJSON_DISABLE_FILE
    const char *tmp_file_path = "__yyjson_test_sw__.json";
    const char *expect = SW_DEPTH_OK(2) ? BASIC : NUMS;
    yyjson_sw sw = {0};
    FILE *fp;
    char buf[256];
    usize len;

    // NULL handle or FILE
    yy_assert(!yyjson_sw_init_fp(&sw, NULL, NULL, NULL));
    expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
    yyjson_sw_free(&sw);
    yy_assert(!yyjson_sw_init_fp(NULL, stdout, NULL, NULL));

    // writes start at the current file position
    fp = yy_file_open(tmp_file_path, "w+b");
    yy_assert(fp != NULL);
    yy_assert(fwrite("// ", 1, 3, fp) == 3);
    yy_assert(yyjson_sw_init_fp(&sw, fp,
              &(yyjson_sw_opts){ YYJSON_WRITE_NEWLINE_AT_END, 0, 0 }, NULL));
    yy_assert(SW_DEPTH_OK(2) ? sw_basic(&sw) : sw_nums(&sw));
    yy_assert(yyjson_sw_finish(&sw));
    yy_assert(yyjson_sw_get_len(&sw) == strlen(expect) + 1);
    yyjson_sw_free(&sw);
    yy_assert(fflush(fp) == 0 && fseek(fp, 0, SEEK_SET) == 0);
    len = fread(buf, 1, sizeof(buf), fp);
    yy_assert(len == 3 + strlen(expect) + 1);
    yy_assert(!memcmp(buf, "// ", 3) && !memcmp(buf + 3, expect, len - 4));
    yy_assert(buf[len - 1] == '\n');
    fclose(fp);
    yy_file_delete(tmp_file_path);
#endif
}



/*==============================================================================
 * MARK: - Dynamic Memory
 *============================================================================*/

// Test dynamic memory output (init_cap, get_data/take, growth, pool, OOM).
static void test_sw_dyn(void) {
    static const usize caps[] = { 0, 1, 2, 7, 64, 512, 4096 };
    usize i;

    // data() and take() lifecycle across initial capacities
    for (i = 0; i < yy_nelems(caps); i++) {
        yyjson_sw sw = {0};
        usize len = 99;
        const char *dat;
        char *str;
        yy_assert(yyjson_sw_init_dyn(&sw, caps[i], NULL, NULL));
        // unavailable before finish, and does not pollute error state
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
        len = 99;
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        expect_sw_ok(&sw);

        yy_assert(SW_DEPTH_OK(2) ? sw_basic(&sw) : sw_nums(&sw));
        yy_assert(yyjson_sw_get_data(&sw, NULL) == NULL);
        yy_assert(yyjson_sw_take(&sw, NULL) == NULL);
        expect_sw_ok(&sw);

        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat != NULL && len == yyjson_sw_get_len(&sw));
        yy_assert(dat[len] == '\0' &&
                  !strcmp(dat, SW_DEPTH_OK(2) ? BASIC : NUMS));
        yy_assert(yyjson_sw_get_data(&sw, NULL) == dat);

        str = yyjson_sw_take(&sw, &len);
        yy_assert(str == dat && len == strlen(SW_DEPTH_OK(2) ? BASIC : NUMS));
        yy_assert(str[len] == '\0');
        // after take: len stays valid, finish stays idempotent, data/take NULL
        yy_assert(yyjson_sw_get_len(&sw) == len);
        expect_sw_ok(&sw);
        yy_assert(yyjson_sw_finish(&sw));
        len = 99;
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
        len = 99;
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        expect_sw_ok(&sw);
        // free after take does not free the transferred buffer
        yyjson_sw_free(&sw);
        yy_assert(!strcmp(str, SW_DEPTH_OK(2) ? BASIC : NUMS));
        free(str);
    }

    // data() works with init_buf, take() returns NULL without setting error
    {
        char buf[64];
        yyjson_sw sw = {0};
        usize len = 99;
        const char *dat;
        yy_assert(yyjson_sw_init_buf(&sw, buf, sizeof(buf), NULL));
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        yy_assert(yyjson_sw_write_str(&sw, "hello"));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat == buf && len == 7 && !memcmp(dat, "\"hello\"", 8));
        len = 99;
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        expect_sw_ok(&sw);
        yy_assert(yyjson_sw_get_data(&sw, &len) == buf && len == 7);
        yyjson_sw_free(&sw);
        len = 99;
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
    }

    // callback/fp modes return NULL for data() and take() without setting error
    {
        test_sink out = {0};
        yyjson_sw sw = {0};
        usize len = 99;
        yy_assert(yyjson_sw_init_cb(&sw, sink_write, &out, NULL, NULL));
        yy_assert(yyjson_sw_write_null(&sw) && yyjson_sw_finish(&sw));
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
        len = 99;
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        expect_sw_ok(&sw);
        yyjson_sw_free(&sw);
        sink_free(&out);
    }

    // error state returns NULL for data() and take()
    {
        yyjson_sw sw = {0};
        usize len = 99;
        yy_assert(yyjson_sw_init_dyn(&sw, 0, NULL, NULL));
        yy_assert(!yyjson_sw_finish(&sw));
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_INVALID_PARAMETER);
        yy_assert(yyjson_sw_get_data(&sw, &len) == NULL && len == 0);
        len = 99;
        yy_assert(yyjson_sw_take(&sw, &len) == NULL && len == 0);
        yyjson_sw_free(&sw);
    }

    // large raw/string write grows in one shot with a custom allocator
    {
        yyjson_sw sw = {0};
        test_alc ctx;
        yyjson_alc alc;
        char *src = (char *)malloc(65536);
        char *out;
        usize len = 0;
        yy_assert(src != NULL);
        memset(src, 'a', 65536);
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, SIZE_MAX);
        yy_assert(yyjson_sw_init_dyn(&sw, 64, NULL, &alc));
        yy_assert(yyjson_sw_write_strn(&sw, src, 65536));
        yy_assert(yyjson_sw_finish(&sw));
        // initial malloc + single realloc for the 64 KiB body (+ maybe 1 for quote)
        yy_assert(ctx.calls <= 3);
        out = yyjson_sw_take(&sw, &len);
        yy_assert(out != NULL && len == 65538 && out[0] == '"' &&
                  out[len - 1] == '"' && out[len] == '\0' &&
                  !memcmp(out + 1, src, 65536));
        yyjson_sw_free(&sw);
        alc.free(alc.ctx, out);
        free(src);
    }

    // large ASCII string under tight budget succeeds via missing-bytes fallback
    {
        yyjson_sw sw = {0};
        test_alc ctx;
        yyjson_alc alc;
        char prefix[507];
        char *src = (char *)malloc(65536);
        usize len = 0;
        const char *dat;
        yy_assert(src != NULL);
        memset(prefix, 'p', sizeof(prefix));
        memset(src, 'a', 65536);
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 70000);
        yy_assert(yyjson_sw_init_dyn(&sw, 512, NULL, &alc));
        yy_assert(yyjson_sw_write_strn(&sw, prefix, sizeof(prefix)));
        yy_assert(yyjson_sw_doc_end(&sw));
        yy_assert(yyjson_sw_write_strn(&sw, src, 65536));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat != NULL && len == 510 + 65538 && dat[len] == '\0');
        yy_assert(!memcmp(dat + 511, src, 65536));
        yyjson_sw_free(&sw);

        // both strings fit in a 2 KiB buffer without overshooting power-of-2
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 2048);
        yy_assert(yyjson_sw_init_dyn(&sw, 512, NULL, &alc));
        yy_assert(yyjson_sw_arr_begin(&sw));
        yy_assert(yyjson_sw_write_strn(&sw, src, 512));
        yy_assert(yyjson_sw_write_strn(&sw, src, 600));
        yy_assert(yyjson_sw_arr_end(&sw));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat && len == 1119 && dat[len] == '\0');
        yyjson_sw_free(&sw);

        // allocation fits the string when doubling exceeds the budget
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 800);
        yy_assert(yyjson_sw_init_dyn(&sw, 512, NULL, &alc));
        yy_assert(yyjson_sw_write_strn(&sw, src, 600));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat && len == 602 && !memcmp(dat + 1, src, 600));
        yyjson_sw_free(&sw);

        // escapes exceed initial estimate and doubling exceeds budget (1.5x retry)
        for (i = 7; i < 65536; i += 8) src[i] = '\n';
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 131072);
        yy_assert(yyjson_sw_init_dyn(&sw, 512, NULL, &alc));
        yy_assert(yyjson_sw_write_strn(&sw, src, 65536));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat && len == 73730 && dat[len] == '\0');
        yy_assert(ctx.calls < 16);
        yyjson_sw_free(&sw);
        free(src);
    }

    // reserve space for the colon when growing for a long key
    {
        yyjson_sw sw;
        test_alc ctx;
        yyjson_alc alc;
        char key[1040], val[63];
        const char *dat;
        usize len;
        memset(key, 'k', sizeof(key));
        memset(val, 'x', sizeof(val));
        test_alc_init(&alc, &ctx, NULL, SIZE_MAX, 1200);
        yy_assert(yyjson_sw_init_dyn(&sw, 512, NULL, &alc));
        yy_assert(yyjson_sw_obj_begin(&sw));
        yy_assert(yyjson_sw_write_keyn(&sw, key, sizeof(key)));
        yy_assert(yyjson_sw_write_strn(&sw, val, sizeof(val)));
        yy_assert(yyjson_sw_obj_end(&sw));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat && len == 1110 && dat[len] == '\0');
        yy_assert(!memcmp(dat + 2, key, sizeof(key)));
        yy_assert(!memcmp(dat + 5 + sizeof(key), val, sizeof(val)));
        yyjson_sw_free(&sw);
    }

    // small strings that fit do not trigger unnecessary realloc
    {
        yyjson_sw sw = {0};
        test_alc ctx;
        yyjson_alc alc;
        usize k;
        test_alc_init(&alc, &ctx, NULL, 1, SIZE_MAX);
        yy_assert(yyjson_sw_init_dyn(&sw, 256, NULL, &alc));
        for (k = 0; k < 24; k++) {
            yy_assert(yyjson_sw_write_str(&sw, "hello\n"));
            yy_assert(yyjson_sw_doc_end(&sw));
        }
        yy_assert(yyjson_sw_finish(&sw));
        yy_assert(ctx.calls == 1);
        yy_assert(yyjson_sw_get_len(&sw) == 240);
        yyjson_sw_free(&sw);
    }

    // fixed pool with init_dyn: works up to capacity, reports BUFFER_LIMIT when full
    {
        test_pool pool;
        yyjson_sw sw = {0};
        usize len = 0;
        const char *dat;
        char *taken;
        pool_init(&pool, 256, 0);
        yy_assert(yyjson_sw_init_dyn(&sw, 0, NULL, &pool.alc));
        yy_assert(yyjson_sw_arr_begin(&sw));
        yy_assert(yyjson_sw_write_str(&sw, "ok"));
        yy_assert(yyjson_sw_arr_end(&sw));
        yy_assert(yyjson_sw_finish(&sw));
        dat = yyjson_sw_get_data(&sw, &len);
        yy_assert(dat != NULL && len == 6 && !memcmp(dat, "[\"ok\"]", 7));
        taken = yyjson_sw_take(&sw, &len);
        yy_assert(taken == dat && len == 6);
        yyjson_sw_free(&sw);
        pool.alc.free(pool.alc.ctx, taken);
        pool_free(&pool);

        // overflow pool fails cleanly with BUFFER_LIMIT
        pool_init(&pool, 256, 0);
        yy_assert(yyjson_sw_init_dyn(&sw, 0, NULL, &pool.alc));
        yy_assert(yyjson_sw_arr_begin(&sw));
        {
            char big[512];
            memset(big, 'x', sizeof(big));
            yy_assert(!yyjson_sw_write_strn(&sw, big, sizeof(big)));
        }
        expect_sw_err(&sw, YYJSON_WRITE_ERROR_BUFFER_LIMIT);
        yy_assert(yyjson_sw_get_data(&sw, NULL) == NULL);
        yy_assert(yyjson_sw_take(&sw, NULL) == NULL);
        yyjson_sw_free(&sw);
        pool_free(&pool);
    }

    // OOM at init and during growth fails cleanly with MEMORY_ALLOCATION
    {
        enum { depth = 500 };
        usize left, fails = 0;
        bool done = false;
        if (SW_DEPTH_OK(depth)) {
            for (left = 0; !done; left++) {
                yyjson_sw sw = {0};
                test_alc ctx;
                yyjson_alc alc;
                bool ok;
                test_alc_init(&alc, &ctx, NULL, left, SIZE_MAX);
                ok = yyjson_sw_init_dyn(&sw, 1, NULL, &alc);
                if (ok) {
                    usize d;
                    for (d = 0; d < depth && ok; d++) {
                        ok = yyjson_sw_arr_begin(&sw);
                    }
                    ok = ok && yyjson_sw_write_str(&sw, "deep");
                    for (d = 0; d < depth && ok; d++) {
                        ok = yyjson_sw_arr_end(&sw);
                    }
                    ok = ok && yyjson_sw_finish(&sw);
                }
                if (!ok) {
                    expect_sw_err(&sw, YYJSON_WRITE_ERROR_MEMORY_ALLOCATION);
                    yy_assert(yyjson_sw_get_data(&sw, NULL) == NULL);
                    yy_assert(yyjson_sw_take(&sw, NULL) == NULL);
                    fails++;
                } else {
                    usize len = 0;
                    const char *dat = yyjson_sw_get_data(&sw, &len);
                    yy_assert(dat != NULL && len == depth * 2 + 6);
                    yy_assert(dat[0] == '[' && dat[len - 1] == ']' &&
                              dat[len] == '\0');
                    done = true;
                }
                yyjson_sw_free(&sw);
                yy_assert(left < 50);
            }
            yy_assert(fails > 0);
        }
    }
}



/*==============================================================================
 * MARK: - Entry
 *============================================================================*/

yy_test_case(test_json_sw) {
    test_sw_init();
    test_sw_reuse();
    test_sw_dyn();
    test_sw_values();
    test_sw_obj_write();
    test_sw_root();
    test_sw_raw();
    test_sw_flags();
    test_sw_utf8();
    test_sw_docs();
    test_sw_str_bound();
    test_sw_args();
    test_sw_val_type();
    test_sw_state();
    test_sw_nan();
    test_sw_sticky();
    test_sw_depth();
    test_sw_max_depth();
    test_sw_deep();
    test_sw_deep_pretty();
    test_sw_fit();
    test_sw_flush();
    test_sw_long();
    test_sw_late_escape();
    test_sw_win_size();
    test_sw_options();
    test_sw_io();
    test_sw_pool_min();
    test_sw_pool_guarantee();
    test_sw_pool_limit();
    test_sw_pool_wrapped();
    test_sw_pool_win();
    test_sw_alloc_fail();
    test_sw_alloc_budget();
    test_sw_fp();
}

#else
yy_test_case(test_json_sw) {}
#endif
