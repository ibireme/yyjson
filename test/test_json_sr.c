// This file is used to test the streaming JSON reader.

#include "yyjson.h"
#include "yy_test_utils.h"
#include "goo_double_conv.h"

#if !YYJSON_DISABLE_STREAMING && !YYJSON_DISABLE_READER



/*==============================================================================
 * MARK: - Helper
 *============================================================================*/

// Reference double parser, matching test_number.c.
static f64 f64_read_ref(const char *str) {
#if GOO_HAS_IEEE_754 && !YYJSON_DISABLE_FAST_FP_CONV
    int len = (int)strlen(str);
    return goo_strtod(str, len, &len);
#else
    return strtod(str, NULL);
#endif
}

// Growable byte buffer.
typedef struct {
    char *dat;
    usize len;
    usize cap;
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

// Returns a malloc-ed copy of `dat` followed by `pad` zero bytes.
static char *dup_pad(const void *dat, usize len, usize pad) {
    char *buf = (char *)malloc(len + pad ? len + pad : 1);
    yy_assert(buf != NULL);
    if (len) memcpy(buf, dat, len);
    memset(buf + len, 0, pad);
    return buf;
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

#if YYJSON_READER_DEPTH_LIMIT
#   define SR_DEPTH_OK(n) ((usize)(n) <= (usize)YYJSON_READER_DEPTH_LIMIT)
#else
#   define SR_DEPTH_OK(n) 1
#endif

// Input modes for the streaming reader.
typedef enum {
    SRC_INSITU, // memory, in-situ
    SRC_MEM,    // memory, copied
    SRC_CB,     // callback
} src_kind;

typedef struct {
    src_kind kind;
    usize chunk; // callback step, 0 for full read
} src_mode;

// All input modes must produce the same result.
static const src_mode src_modes[] = {
    { SRC_INSITU, 0 },
    { SRC_MEM, 0 },
    { SRC_CB, 0 },
    { SRC_CB, 1 },
    { SRC_CB, 2 },
    { SRC_CB, 3 },
    { SRC_CB, 7 },
    { SRC_CB, 64 },
};

#define each_mode(m) \
    for (const src_mode *m = src_modes; \
         m < src_modes + yy_nelems(src_modes); m++)

// Reader with an exact-sized input buffer (plus padding for in-situ) so any
// over-read is caught by sanitizers.
typedef struct {
    yyjson_sr sr;
    char *dat;
    usize len;
    usize pos; // callback read position
    usize chunk;
} sr_reader;

static usize rd_read(void *ctx, void *dst, usize cap) {
    sr_reader *r = (sr_reader *)ctx;
    usize n = r->len - r->pos;
    if (r->chunk && n > r->chunk) n = r->chunk;
    if (n > cap) n = cap;
    if (n) memcpy(dst, r->dat + r->pos, n);
    r->pos += n;
    return n;
}

static bool rd_open(sr_reader *r, src_mode m, const void *json, usize len,
                    const yyjson_sr_opts *opts, const yyjson_alc *alc) {
    yyjson_sr_opts opt = {0};
    usize pad = m.kind == SRC_INSITU ? YYJSON_PADDING_SIZE : 0;
    memset(r, 0, sizeof(*r));
    r->dat = dup_pad(json, len, pad);
    r->len = len;
    r->chunk = m.chunk;
    if (opts) opt = *opts;
    if (m.kind == SRC_CB) {
        return yyjson_sr_init_cb(&r->sr, rd_read, r, &opt, alc);
    }
    if (m.kind == SRC_INSITU) opt.flg |= YYJSON_READ_INSITU;
    return yyjson_sr_init_mem(&r->sr, r->dat, len, &opt, alc);
}

static void rd_close(sr_reader *r) {
    yyjson_sr_free(&r->sr);
    free(r->dat);
    r->dat = NULL;
}

// Opens a null-terminated `json` and expects init to succeed.
static void rd_start_opts(sr_reader *r, src_mode m, const char *json,
                          const yyjson_sr_opts *opts) {
    yy_assert(rd_open(r, m, json, strlen(json), opts, NULL));
}

static void rd_start(sr_reader *r, src_mode m, const char *json) {
    yy_assert(rd_open(r, m, json, strlen(json), NULL, NULL));
}

static void expect_err(yyjson_sr *sr, yyjson_read_code code) {
    yyjson_read_err err;
    yy_assert(yyjson_sr_has_err(sr));
    yy_assertf(yyjson_sr_get_err(sr, &err) == code, "error %d (%s), expect %d",
               (int)err.code, err.msg ? err.msg : "?", (int)code);
    yy_assert(err.code == code && err.msg != NULL);
    yy_assert(err.pos == yyjson_sr_get_pos(sr));
}

static void expect_ok(yyjson_sr *sr) {
    yyjson_read_err err;
    yy_assert(!yyjson_sr_has_err(sr));
    yy_assert(yyjson_sr_get_err(sr, &err) == YYJSON_READ_SUCCESS);
    yy_assert(err.code == YYJSON_READ_SUCCESS && err.msg == NULL);
}

// Reads a string, expects its bytes, and the null terminator.
static void expect_strn(yyjson_sr *sr, const char *str, usize len) {
    yyjson_sv sv = yyjson_sr_read_str(sr);
    yy_assert(sv.ptr != NULL && sv.len == len);
    yy_assert(!len || !memcmp(sv.ptr, str, len));
    yy_assert(sv.ptr[len] == '\0');
}

static void expect_str(yyjson_sr *sr, const char *str) {
    expect_strn(sr, str, strlen(str));
}

// Expects the next object member to have this key.
static void expect_key(yyjson_sr *sr, const char *key) {
    yyjson_sv sv = yyjson_sv_make(NULL, 0);
    yy_assert(yyjson_sr_obj_next(sr, &sv));
    yy_assert(yyjson_sv_equals_str(sv, key));
    yy_assert(sv.ptr[sv.len] == '\0');
}

// Renders the current value in a compact text form, for comparison:
//   uint/sint "12" "-3", real "0.5" "2.0", raw "<12>", string "\"..\""
//   with `\` as `\\` and bytes outside 0x20~0x7E as `\xHH`.
static void dump_str(test_sink *out, yyjson_sv sv) {
    static const char hex[] = "0123456789ABCDEF";
    usize i;
    yy_assert(sv.ptr != NULL);
    sink_puts(out, "\"");
    for (i = 0; i < sv.len; i++) {
        u8 c = (u8)sv.ptr[i];
        if (c == '\\') {
            sink_puts(out, "\\\\");
        } else if (c >= 0x20 && c < 0x7F) {
            sink_put(out, &c, 1);
        } else {
            char esc[4] = { '\\', 'x', hex[c >> 4], hex[c & 15] };
            sink_put(out, esc, 4);
        }
    }
    sink_puts(out, "\"");
}

static bool dump_val(yyjson_sr *sr, test_sink *out) {
    char tmp[64];
    yyjson_sv sv;
    yyjson_val val;
    bool first = true;

    switch (yyjson_sr_peek_type(sr)) {
    case YYJSON_TYPE_ARR:
        if (!yyjson_sr_arr_begin(sr)) return false;
        sink_puts(out, "[");
        while (yyjson_sr_arr_next(sr)) {
            if (!first) sink_puts(out, ",");
            first = false;
            if (!dump_val(sr, out)) return false;
        }
        if (!yyjson_sr_arr_end(sr)) return false;
        sink_puts(out, "]");
        return true;

    case YYJSON_TYPE_OBJ:
        if (!yyjson_sr_obj_begin(sr)) return false;
        sink_puts(out, "{");
        while (yyjson_sr_obj_next(sr, &sv)) {
            if (!first) sink_puts(out, ",");
            first = false;
            yy_assert(sv.ptr && sv.ptr[sv.len] == '\0');
            dump_str(out, sv);
            sink_puts(out, ":");
            if (!dump_val(sr, out)) return false;
        }
        if (!yyjson_sr_obj_end(sr)) return false;
        sink_puts(out, "}");
        return true;

    case YYJSON_TYPE_STR:
        sv = yyjson_sr_read_str(sr);
        if (!sv.ptr) return false;
        yy_assert(sv.ptr[sv.len] == '\0');
        dump_str(out, sv);
        return true;

    default:
        val = yyjson_sr_read_scalar(sr);
        if (yyjson_is_null(&val)) {
            sink_puts(out, "null");
        } else if (yyjson_is_bool(&val)) {
            sink_puts(out, yyjson_get_bool(&val) ? "true" : "false");
        } else if (yyjson_is_uint(&val)) {
            snprintf(tmp, sizeof(tmp), "%llu",
                     (unsigned long long)yyjson_get_uint(&val));
            sink_puts(out, tmp);
        } else if (yyjson_is_sint(&val)) {
            snprintf(tmp, sizeof(tmp), "%lld",
                     (long long)yyjson_get_sint(&val));
            sink_puts(out, tmp);
        } else if (yyjson_is_real(&val)) {
            f64 n = yyjson_get_real(&val);
            if (n == 0.5) sink_puts(out, "0.5");
            else if (n == 2.0) sink_puts(out, "2.0");
            else if (n == -0.5) sink_puts(out, "-0.5");
            else if (n == 0.0) sink_puts(out, "0.0");
            else return false;
        } else if (yyjson_is_raw(&val)) {
            sink_puts(out, "<");
            sink_put(out, yyjson_get_raw(&val), yyjson_get_len(&val));
            sink_puts(out, ">");
        } else {
            return false;
        }
        return !yyjson_sr_has_err(sr);
    }
}

// Dumps a whole document. Returns false if it cannot be read.
static bool dump_doc(yyjson_sr *sr, test_sink *out) {
    return dump_val(sr, out) && yyjson_sr_finish(sr);
}

// Returns the container nesting depth of a JSON byte span.
static usize json_depth_n(const char *json, usize len) {
    usize i, cur = 0, max = 0;
    bool in_str = false, esc = false;
    for (i = 0; i < len; i++) {
        char c = json[i];
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
        } else if (c == '"') {
            in_str = true;
        } else if (c == '[' || c == '{') {
            if (++cur > max) max = cur;
        } else if (c == ']' || c == '}') {
            if (cur) cur--;
        }
    }
    return max;
}

// Expects that `json` dumps to `dump` in every mode.
static void check_dump_flg(const char *json, yyjson_read_flag flg,
                           const char *dump) {
    usize len = strlen(json);
    bool ok = SR_DEPTH_OK(json_depth_n(json, len));
    each_mode(m) {
        sr_reader r;
        test_sink out = {0};
        yy_assert(rd_open(&r, *m, json, len,
                  &(yyjson_sr_opts){ flg, 0, 0, 0 }, NULL));
        if (ok) {
            yy_assertf(dump_doc(&r.sr, &out), "should pass: %s", json);
            yy_assertf(!strcmp(out.dat, dump), "got %s, expect %s",
                       out.dat, dump);
        } else {
            yy_assertf(!dump_doc(&r.sr, &out), "should fail depth: %s", json);
            expect_err(&r.sr, YYJSON_READ_ERROR_DEPTH);
        }
        sink_free(&out);
        rd_close(&r);
    }
}

static void check_dump(const char *json, const char *dump) {
    check_dump_flg(json, 0, dump);
}

// Expects that reading all of `json` fails, in every mode, with the same
// error code and position. A `code` of 0 accepts any error code.
static void check_bad_n(const char *json, usize len, yyjson_read_flag flg,
                        yyjson_read_code code) {
    usize pos = 0;
    yyjson_read_code first = 0;
    bool allow_depth = !SR_DEPTH_OK(json_depth_n(json, len));
    each_mode(m) {
        sr_reader r;
        test_sink out = {0};
        yyjson_read_err err;
        yy_assert(rd_open(&r, *m, json, len, &(yyjson_sr_opts){ flg, 0, 0, 0 }, NULL));
        yy_assertf(!dump_doc(&r.sr, &out), "should fail: %s", json);
        yy_assertf(yyjson_sr_get_err(&r.sr, &err) != YYJSON_READ_SUCCESS,
                   "no error code: %s", json);
        if (m == src_modes) {
            first = err.code;
            pos = err.pos;
        }
        yy_assertf(!code || err.code == code ||
                   (allow_depth && err.code == YYJSON_READ_ERROR_DEPTH),
                   "%s: code %d, expect %d", json, (int)err.code, (int)code);
        yy_assertf(err.code == first && err.pos == pos,
                   "%s: mode %d differs: code %d pos %zu, first %d %zu", json,
                   (int)(m - src_modes), (int)err.code, (usize)err.pos,
                   (int)first, pos);
        yy_assert(yyjson_sr_get_pos(&r.sr) == pos);
        sink_free(&out);
        rd_close(&r);
    }
}

static void check_bad_flg(const char *json, yyjson_read_flag flg,
                          yyjson_read_code code) {
    check_bad_n(json, strlen(json), flg, code);
}

static void check_bad(const char *json, yyjson_read_code code) {
    check_bad_n(json, strlen(json), 0, code);
}



/*==============================================================================
 * MARK: - Init
 *============================================================================*/

// Calls every API on a reader that cannot work: NULL, a failed init, or one
// with a sticky error. All of them fail and return the default value.
static void expect_dead(yyjson_sr *sr) {
    yyjson_sv sv = yyjson_sv_make("x", 1);
    yyjson_val val;
    yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
    yy_assert(!yyjson_sr_arr_begin(sr));
    yy_assert(!yyjson_sr_arr_next(sr));
    yy_assert(!yyjson_sr_arr_end(sr));
    yy_assert(!yyjson_sr_obj_begin(sr));
    yy_assert(!yyjson_sr_obj_next(sr, &sv));
    yy_assert(!yyjson_sr_obj_find(sr, "a"));
    yy_assert(!yyjson_sr_obj_findn(sr, "a", 1));
    yy_assert(!yyjson_sr_obj_end(sr));
    sv = yyjson_sr_read_str(sr);
    yy_assert(!sv.ptr && !sv.len);
    sv = yyjson_sr_read_raw(sr);
    yy_assert(!sv.ptr && !sv.len);
    sv = yyjson_sr_obj_read_str(sr, "a");
    yy_assert(!sv.ptr && !sv.len);
    yy_assert(!yyjson_sr_read_uint(sr));
    yy_assert(!yyjson_sr_read_sint(sr));
    yy_assert(yyjson_sr_read_real(sr) == 0.0);
    yy_assert(!yyjson_sr_read_bool(sr));
    yy_assert(!yyjson_sr_read_null(sr));
    val = yyjson_sr_read_num(sr);
    yy_assert(yyjson_get_type(&val) == YYJSON_TYPE_NONE);
    val = yyjson_sr_read_scalar(sr);
    yy_assert(yyjson_get_type(&val) == YYJSON_TYPE_NONE);
    yy_assert(!yyjson_sr_skip_val(sr));
    yy_assert(!yyjson_sr_obj_read_uint(sr, "a"));
    yy_assert(!yyjson_sr_obj_read_sint(sr, "a"));
    yy_assert(yyjson_sr_obj_read_real(sr, "a") == 0.0);
    yy_assert(!yyjson_sr_obj_read_bool(sr, "a"));
    yy_assert(!yyjson_sr_obj_read_null(sr, "a"));
    yy_assert(!yyjson_sr_finish(sr));
    yy_assert(!yyjson_sr_doc_next(sr));
}

static void test_sr_init(void) {
    yyjson_sr sr = {0};
    char buf[16] = "0";

    // NULL handle
    yy_assert(!yyjson_sr_init_mem(NULL, buf, 1, NULL, NULL));
    yy_assert(!yyjson_sr_init_cb(NULL, rd_read, NULL, NULL, NULL));
    expect_dead(NULL);
    yy_assert(yyjson_sr_has_err(NULL));
    yy_assert(yyjson_sr_get_err(NULL, NULL) ==
              YYJSON_READ_ERROR_INVALID_PARAMETER);
    {
        yyjson_read_err err = {0};
        yy_assert(yyjson_sr_get_err(NULL, &err) ==
                  YYJSON_READ_ERROR_INVALID_PARAMETER);
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_PARAMETER);
        yy_assert(err.msg != NULL && err.pos == 0);
    }
    yy_assert(yyjson_sr_get_pos(NULL) == 0);
    yy_assert(yyjson_sr_get_ctn_type(NULL) == YYJSON_TYPE_NONE);
    yy_assert(yyjson_sr_get_depth(NULL) == 0);
    yyjson_sr_free(NULL);

    // bad arguments leave a handle that fails, and can be freed
    yy_assert(!yyjson_sr_init_mem(&sr, NULL, 0, NULL, NULL));
    expect_err(&sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    expect_dead(&sr);
    yyjson_sr_free(&sr);
    yy_assert(!yyjson_sr_init_mem(&sr, buf, SIZE_MAX, NULL, NULL));
    expect_err(&sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    expect_dead(&sr);
    yyjson_sr_free(&sr);
    yy_assert(!yyjson_sr_init_cb(&sr, NULL, NULL, NULL, NULL));
    expect_err(&sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    expect_dead(&sr);
    yyjson_sr_free(&sr);
    yyjson_sr_free(&sr);

    // a single document cannot be empty
    yy_assert(yyjson_sr_init_mem(&sr, buf, 0, NULL, NULL));
    expect_ok(&sr);
    yy_assert(!yyjson_sr_finish(&sr));
    expect_err(&sr, YYJSON_READ_ERROR_EMPTY_CONTENT);
    yyjson_sr_free(&sr);

    // a callback may have no context, and returns EOF at once
    yy_assert(yyjson_sr_init_cb(&sr, rd_read, NULL, NULL, NULL));
    yyjson_sr_free(&sr);
}

// Reusing a reader after free resets all state across input modes.
static void test_sr_reuse(void) {
    static const char json[] = "{\"k\":1}";
    yyjson_sr sr = {0};
    src_mode modes[3] = { src_modes[0], src_modes[1], src_modes[3] };
    sr_reader r;
    test_sink out = {0};
    usize i, j;

    for (i = 0; i < 2; i++) {
        for (j = 0; j < 3; j++) {
            yy_assert(rd_open(&r, modes[j], json, sizeof(json) - 1, NULL, NULL));
            yy_assert(dump_doc(&r.sr, &out));
            yy_assert(!strcmp(out.dat, "{\"k\":1}"));
            sink_free(&out);
            rd_close(&r);
        }
    }

    // freed handle rejects further calls
    yy_assert(yyjson_sr_init_mem(&sr, (char *)json, sizeof(json) - 1, NULL, NULL));
    yy_assert(yyjson_sr_obj_begin(&sr));
    yyjson_sr_free(&sr);
    yy_assert(yyjson_sr_has_err(&sr));
    yy_assert(yyjson_sr_get_err(&sr, NULL) == YYJSON_READ_ERROR_INVALID_PARAMETER);
    yy_assert(yyjson_sr_peek_type(&sr) == YYJSON_TYPE_NONE);
    yy_assert(!yyjson_sr_skip_val(&sr));
    yy_assert(!yyjson_sr_finish(&sr));
    yyjson_sr_free(&sr);

    // re-init after an error starts clean
    yy_assert(!yyjson_sr_init_cb(&sr, NULL, NULL, NULL, NULL));
    yyjson_sr_free(&sr);
    yy_assert(yyjson_sr_init_mem(&sr, (char *)json, sizeof(json) - 1, NULL, NULL));
    expect_ok(&sr);
    yy_assert(yyjson_sr_obj_begin(&sr));
    yyjson_sr_free(&sr);
}



/*==============================================================================
 * MARK: - Value
 *============================================================================*/

static void test_sr_values(void) {
    static const struct { const char *json, *dump; } cases[] = {
        // literals
        { "null", "null" },
        { "true", "true" },
        { "false", "false" },
        { " \t\r\ntrue \n", "true" },
        // integers, and numbers that are not
        { "0", "0" },
        { "42", "42" },
        { "-42", "-42" },
        { "18446744073709551615", "18446744073709551615" },
        { "-9223372036854775808", "-9223372036854775808" },
        { "0.5", "0.5" },
        { "2.0", "2.0" },
        { "-0.5", "-0.5" },
        { "0.0", "0.0" },
        // strings
        { "\"\"", "\"\"" },
        { "\"abc\"", "\"abc\"" },
        { "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"",
          "\"\"\\\\/\\x08\\x0C\\x0A\\x0D\\x09\"" },
        { "\"\\u0041\\u00e9\\u20ac\\uD83D\\ude00\"",
          "\"A\\xC3\\xA9\\xE2\\x82\\xAC\\xF0\\x9F\\x98\\x80\"" },
        { "\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\"",
          "\"\\xC3\\xA9\\xE2\\x82\\xAC\\xF0\\x9F\\x98\\x80\"" },
        { "\"\\u0000\\u001f\\u007f\"", "\"\\x00\\x1F\\x7F\"" },
        // containers
        { "[]", "[]" },
        { "{}", "{}" },
        { "[[]]", "[[]]" },
        { "[[],{},[[]]]", "[[],{},[[]]]" },
        { " [ 1 , 2 ] ", "[1,2]" },
        { "[1,[2,[3,[4,[5]]]]]", "[1,[2,[3,[4,[5]]]]]" },
        { "{\"a\":{\"b\":{\"c\":{}}}}", "{\"a\":{\"b\":{\"c\":{}}}}" },
        { "{\"a\":1,\"b\":[true,null],\"c\":{\"d\":\"e\"}}",
          "{\"a\":1,\"b\":[true,null],\"c\":{\"d\":\"e\"}}" },
        { "{\"a\":1,\"a\":2}", "{\"a\":1,\"a\":2}" },
        { "{\"\":0}", "{\"\":0}" },
        { "{\"\\u0041\\n\":\"\\ud83d\\ude00\"}",
          "{\"A\\x0A\":\"\\xF0\\x9F\\x98\\x80\"}" },
        { " {\t\"k\"\n:\r[ ]\n}\n", "{\"k\":[]}" },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        check_dump(cases[i].json, cases[i].dump);
    }
}

// A number is read as uint, sint or real, as the type allows.
typedef struct {
    const char *text;
    bool u_ok, s_ok, r_ok;
    u64 u;
    i64 s;
} num_case;

static const num_case num_cases[] = {
    { "0",                      1, 1, 1, 0, 0 },
    { "-0",                     0, 1, 1, 0, 0 },
    { "7",                      1, 1, 1, 7, 7 },
    { "-7",                     0, 1, 1, 0, -7 },
    { "18446744073709551615",   1, 0, 0, UINT64_MAX, 0 },
    { "9223372036854775807",    1, 1, 0, INT64_MAX, INT64_MAX },
    { "9223372036854775808",    1, 0, 0, (u64)INT64_MAX + 1, 0 },
    { "-9223372036854775808",   0, 1, 0, 0, INT64_MIN },
    { "0.5",                    0, 0, 1, 0, 0 },
    { "2.0",                    0, 0, 1, 0, 0 },
    { "-0.5",                   0, 0, 1, 0, 0 },
    { "0.0",                    0, 0, 1, 0, 0 },
    { "-0.0000",                0, 0, 1, 0, 0 },
    { "0.0001",                 0, 0, 1, 0, 0 },
    { "0.002877",               0, 0, 1, 0, 0 },
    { "-0.736512",              0, 0, 1, 0, 0 },
    { "99999.9999",             0, 0, 1, 0, 0 },
    { "100000.0001",            0, 0, 1, 0, 0 },
    { "0.12345678",             0, 0, 1, 0, 0 },
    { "0.123456789",            0, 0, 1, 0, 0 },
    { "0.1234567891",           0, 0, 1, 0, 0 },
    { "-9.987654",              0, 0, 1, 0, 0 },
    { "0.123456789012345",      0, 0, 1, 0, 0 },
    { "0.1234567890123456",     0, 0, 1, 0, 0 },
    { "0.1234567890123472525",  0, 0, 1, 0, 0 },
    { "0.9999999999999999999",  0, 0, 1, 0, 0 },
    { "-987.6543210123456789",  0, 0, 1, 0, 0 },
    { "99999999999.9999",       0, 0, 1, 0, 0 },
    { "123456789012.3456",      0, 0, 1, 0, 0 },
    { "0.18446744073709551616", 0, 0, 1, 0, 0 },
    { "1.2345e-2",              0, 0, 1, 0, 0 },
    { "1e999",                  0, 0, 0, 0, 0 },
    { "-1e999",                 0, 0, 0, 0, 0 },
};

static void test_sr_numbers(void) {
    usize i;
    for (i = 0; i < yy_nelems(num_cases); i++) {
        const num_case *c = &num_cases[i];
        // alone, ended by EOF, then inside an array, ended by ","
        usize form, type;
        for (form = 0; form < 2; form++) {
            char json[64];
            snprintf(json, sizeof(json), form ? "[  %s,0]" : "%s", c->text);
            for (type = 0; type < 3; type++) {
                bool ok = type == 0 ? c->u_ok : type == 1 ? c->s_ok : c->r_ok;
                // big integers are checked as integers, not as doubles
                if (type == 2 && !c->r_ok && (c->u_ok || c->s_ok)) continue;
                each_mode(m) {
                    sr_reader r;
                    yyjson_sr *sr = &r.sr;
                    rd_start(&r, *m, json);
                    if (form) {
                        yy_assert(yyjson_sr_arr_begin(sr));
                        yy_assert(yyjson_sr_arr_next(sr));
                    }
                    if (type == 0) {
                        yy_assert(yyjson_sr_read_uint(sr) == (ok ? c->u : 0));
                    } else if (type == 1) {
                        yy_assert(yyjson_sr_read_sint(sr) == (ok ? c->s : 0));
                    } else {
                        f64 val = yyjson_sr_read_real(sr);
                        // integer -0 becomes +0.0; decimal -0.0 keeps its sign
                        f64 exp = !ok ? 0.0 :
                                  (c->s_ok && c->s == 0) ? 0.0 :
                                  f64_read_ref(c->text);
                        yy_assert(val == exp);
                        if (ok && val == 0.0) {
                            yy_assert(!memcmp(&val, &exp, sizeof(val)));
                        }
                    }
                    if (ok) {
                        expect_ok(sr);
                        if (form) {
                            yy_assert(yyjson_sr_arr_next(sr));
                            yy_assert(yyjson_sr_read_uint(sr) == 0);
                            yy_assert(!yyjson_sr_arr_next(sr));
                            yy_assert(yyjson_sr_arr_end(sr));
                        }
                        yy_assert(yyjson_sr_finish(sr));
                    } else {
                        expect_err(sr, YYJSON_READ_ERROR_INVALID_NUMBER);
                        yy_assert(yyjson_sr_get_pos(sr) == (form ? 3 : 0));
                    }
                    rd_close(&r);
                }
            }
        }
    }
}

// Each number kind reads as a standalone value.
static void test_sr_num_val(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_val v;
        rd_start(&r, *m, "[1,-1,0.5,2.0,\"s\",true,null]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_num(sr);
        yy_assert(yyjson_is_uint(&v) && yyjson_get_uint(&v) == 1);
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_num(sr);
        yy_assert(yyjson_is_sint(&v) && yyjson_get_sint(&v) == -1);
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_num(sr);
        yy_assert(yyjson_is_real(&v) && yyjson_get_real(&v) == 0.5);
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_num(sr);
        yy_assert(yyjson_is_real(&v) && yyjson_get_real(&v) == 2.0);
        // read_num takes numbers only, read_scalar takes all but containers
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_scalar(sr);
        yy_assert(yyjson_is_str(&v) && yyjson_equals_str(&v, "s"));
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_scalar(sr);
        yy_assert(yyjson_is_true(&v));
        yy_assert(yyjson_sr_arr_next(sr));
        v = yyjson_sr_read_num(sr);
        yy_assert(yyjson_get_type(&v) == YYJSON_TYPE_NONE);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
    }
}

static void test_sr_literals(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        rd_start(&r, *m, "[true,false,null,true]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_bool(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(!yyjson_sr_read_bool(sr));
        expect_ok(sr);
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_null(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_bool(sr));
        yy_assert(!yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // the wrong literal type is an error, not just false
        rd_start(&r, *m, "[true,null]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(!yyjson_sr_read_null(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
        rd_start(&r, *m, "[null,true]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(!yyjson_sr_read_bool(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
        rd_start(&r, *m, "[\"hi\"]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(!yyjson_sr_read_bool(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        // literal ended by EOF
        rd_start(&r, *m, "false");
        yy_assert(!yyjson_sr_read_bool(sr));
        expect_ok(sr);
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
}

// Raw values return the source slice without full validation.
static void test_sr_raw(void) {
    static const struct { const char *json, *raw; } cases[] = {
        { "123", "123" },
        { "-0.5", "-0.5" },
        { "\"a\\n\"", "\"a\\n\"" },
        { "true", "true" },
        { "null", "null" },
        { "[]", "[]" },
        { "{}", "{}" },
        { "[1, [2, \"]\"], {\"a\": \"}\\\"\"}]",
          "[1, [2, \"]\"], {\"a\": \"}\\\"\"}]" },
        { "  {\"k\" : [ ]}  ", "{\"k\" : [ ]}" },
        // not validated
        { "[1 2 x]", "[1 2 x]" },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            yyjson_sv sv;
            rd_start(&r, *m, cases[i].json);
            sv = yyjson_sr_read_raw(sr);
            yy_assert(sv.ptr && sv.len == strlen(cases[i].raw));
            yy_assert(!memcmp(sv.ptr, cases[i].raw, sv.len));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);
        }
    }
    // inside containers, mixed with typed reads
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv sv;
        rd_start(&r, *m, "{\"a\":[1,{}],\"b\":2}");
        yy_assert(yyjson_sr_obj_begin(sr));
        expect_key(sr, "a");
        sv = yyjson_sr_read_raw(sr);
        yy_assert(sv.len == 6 && !memcmp(sv.ptr, "[1,{}]", 6));
        expect_key(sr, "b");
        yy_assert(yyjson_sr_read_uint(sr) == 2);
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
    check_bad("[1,", YYJSON_READ_ERROR_UNEXPECTED_END);
}



/*==============================================================================
 * MARK: - String
 *============================================================================*/

static void test_sr_strings(void) {
    // a long string cut at every place by the small chunks, with an escape
    // after every 7 bytes (5 bytes in, 1 byte out, and a 4-byte emoji)
    enum { count = 600 };
    static const char unit[] = "abcdef\\n\\ud83d\\ude00ghijk\\u00e9lmnop\\\\";
    static const char want[] = "abcdef\n\xf0\x9f\x98\x80ghijk\xc3\xa9lmnop\\";
    usize ulen = sizeof(unit) - 1, wlen = sizeof(want) - 1, i;
    char *json = (char *)malloc(count * ulen + 8);
    char *dec = (char *)malloc(count * wlen + 1);
    usize len = 0;
    yy_assert(json && dec);
    json[len++] = '[';
    json[len++] = '"';
    for (i = 0; i < count; i++) {
        memcpy(json + len, unit, ulen);
        len += ulen;
        memcpy(dec + i * wlen, want, wlen);
    }
    json[len++] = '"';
    json[len++] = ']';
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yy_assert(rd_open(&r, *m, json, len, NULL, NULL));
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        expect_strn(sr, dec, count * wlen);
        yy_assert(!yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
    // the same as an object key
    len = 0;
    json[len++] = '{';
    json[len++] = '"';
    for (i = 0; i < count; i++) {
        memcpy(json + len, unit, ulen);
        len += ulen;
    }
    memcpy(json + len, "\":0}", 4);
    len += 4;
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv key;
        yy_assert(rd_open(&r, *m, json, len, NULL, NULL));
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(key.len == count * wlen && !memcmp(key.ptr, dec, key.len));
        yy_assert(key.ptr[key.len] == '\0');
        yy_assert(yyjson_sr_read_uint(sr) == 0);
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
    free(json);
    free(dec);
}

static void test_sr_str_edge(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv sv, key;

        // an empty string and key are not NULL
        rd_start(&r, *m, "{\"\":\"\"}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(key.ptr && key.len == 0 && key.ptr[0] == '\0');
        sv = yyjson_sr_read_str(sr);
        yy_assert(sv.ptr && sv.len == 0 && sv.ptr[0] == '\0');
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // an embedded NUL counts in the length
        rd_start(&r, *m, "\"a\\u0000b\"");
        expect_strn(sr, "a\0b", 3);
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // cross the ASCII scan boundary and both ends of the fast UTF-8 range
        rd_start(&r, *m, "\"0123456789abcdef\xe3\xbf\xbf\xe4\x80\x80"
                         "\xeb\xbf\xbf\xec\x80\x80\"");
        expect_strn(sr, "0123456789abcdef\xe3\xbf\xbf\xe4\x80\x80"
                        "\xeb\xbf\xbf\xec\x80\x80", 28);
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // raw 4-byte UTF-8 copied after in-place unescaping
        rd_start(&r, *m, "\"\\n\xf0\x9f\x98\x80\"");
        expect_strn(sr, "\n\xf0\x9f\x98\x80", 5);
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // a key is valid until its value is read
        rd_start(&r, *m, "{\"k1\":\"v1\",\"k2\\n\":2}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(yyjson_sv_equals_str(key, "k1"));
        yy_assert(yyjson_sv_equals_str(yyjson_sr_read_str(sr), "v1"));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(yyjson_sv_equals_str(key, "k2\n"));
        yy_assert(yyjson_sr_read_uint(sr) == 2);
        yy_assert(!yyjson_sr_obj_next(sr, &key));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
}

// Bad strings, as a value and as a key.
static void test_sr_str_bad(void) {
    static const char *strs[] = {
        "\\q", "\\x41", "\\u12", "\\u12G4", "\\u00zz", "\\ud800", "\\udc00",
        "\\ud800x", "\\ud800\\u0041", "\\ud800\\ud800", "\\udc00\\ud800",
        "a\nb", "a\tb", "\x01", "\x1f",
    };
    usize i;
    for (i = 0; i < yy_nelems(strs); i++) {
        char json[64];
        snprintf(json, sizeof(json), "[\"%s\"]", strs[i]);
        check_bad(json, YYJSON_READ_ERROR_INVALID_STRING);
        snprintf(json, sizeof(json), "{\"%s\":0}", strs[i]);
        check_bad(json, YYJSON_READ_ERROR_INVALID_STRING);
    }
    // cut by EOF
    check_bad("[\"abc", YYJSON_READ_ERROR_UNEXPECTED_END);
    check_bad("{\"abc", YYJSON_READ_ERROR_UNEXPECTED_END);
    check_bad("\"\\", YYJSON_READ_ERROR_UNEXPECTED_END);
    check_bad("\"\\u12", 0);
    check_bad("\"\\ud83d\\ude", 0);
    // stray quote ends the string early
    check_bad("[\"a\"b\"]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
}

// Lone surrogates and invalid escapes match DOM reader error messages.
static void test_sr_surrogate(void) {
    static const struct { const char *json, *msg; } cases[] = {
        { "\"\\ud800\"", "no low surrogate in string" },
        { "\"\\ud800x\"", "no low surrogate in string" },
        { "\"\\udc00\"", "unexpected low surrogate in string" },
        { "\"\\ud800\\u0041\"", "invalid low surrogate in string" },
        { "\"a\\q\"", "invalid escape sequence in string" },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            yyjson_read_err err;
            rd_start(&r, *m, cases[i].json);
            yy_assert(!yyjson_sr_read_str(sr).ptr);
            yy_assert(yyjson_sr_get_err(sr, &err) ==
                      YYJSON_READ_ERROR_INVALID_STRING);
            yy_assertf(!strcmp(err.msg, cases[i].msg), "%s", err.msg);
            rd_close(&r);
        }
    }
}

// Invalid UTF-8 is rejected in a string or key, even if a short chunk cuts
// a sequence in half.
static void test_sr_utf8_bad(void) {
#if !YYJSON_DISABLE_UTF8_VALIDATION
    static const char *seqs[] = {
        "\xe0\x80\x80",     // overlong
        "\xc0\x80",         // overlong
        "\xed\xa0\x80",     // surrogate
        "\xf4\x90\x80\x80", // above U+10FFFF
        "\xe6\x97",         // truncated
        "\x80",             // continuation
        "\xff",             // never valid
        "\xe4\x80\x80\xed\xa0\x80",
        "\xe4\x80\x80\xe0\x80\x80",
        "\xe4\xbf\xc0\xeb\x80\x80",
        "\xe4\x80\x80\xeb\x7f\x80",
        "\xe4\x80\x80\xeb\x80\xff",
    };
    usize i;
    for (i = 0; i < yy_nelems(seqs); i++) {
        char json[32];
        snprintf(json, sizeof(json), "[\"a%sb\"]", seqs[i]);
        check_bad(json, YYJSON_READ_ERROR_INVALID_STRING);
        snprintf(json, sizeof(json), "{\"a%sb\":1}", seqs[i]);
        check_bad(json, YYJSON_READ_ERROR_INVALID_STRING);
        snprintf(json, sizeof(json), "[\"\\u0041%s\"]", seqs[i]);
        check_bad(json, YYJSON_READ_ERROR_INVALID_STRING);
    }
    // report source offset even after decoding escapes and refill
    each_mode(m) {
        const char json[] = "{\"\\u0061\xe4\xb8\xad\xff\":0}";
        sr_reader r;
        yyjson_sv key;
        rd_start(&r, *m, json);
        yy_assert(yyjson_sr_obj_begin(&r.sr));
        yy_assert(!yyjson_sr_obj_next(&r.sr, &key));
        expect_err(&r.sr, YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(yyjson_sr_get_pos(&r.sr) == 11 && r.sr.err.pos == 11);
        rd_close(&r);
    }
#endif
}



/*==============================================================================
 * MARK: - Flag
 *============================================================================*/

// These flags are ignored by the streaming reader.
#define SR_IGNORED_FLAGS ( \
    YYJSON_READ_STOP_WHEN_DONE | YYJSON_READ_ALLOW_TRAILING_COMMAS | \
    YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_INF_AND_NAN | \
    YYJSON_READ_ALLOW_BOM | YYJSON_READ_ALLOW_EXT_NUMBER | \
    YYJSON_READ_ALLOW_EXT_ESCAPE | YYJSON_READ_ALLOW_EXT_WHITESPACE | \
    YYJSON_READ_ALLOW_SINGLE_QUOTED_STR | YYJSON_READ_ALLOW_UNQUOTED_KEY | \
    YYJSON_READ_ALLOW_UNESCAPED_CTRL)

static void test_sr_flags(void) {
    static const char big[] = "[0,-1,0.5,2.0,18446744073709551615,1e999]";
    // raw numbers keep their source text
    check_dump_flg(big, YYJSON_READ_NUMBER_AS_RAW,
                   "[<0>,<-1>,<0.5>,<2.0>,<18446744073709551615>,<1e999>]");
    // only a number that is not a finite double stays raw
    check_dump_flg(big, YYJSON_READ_BIGNUM_AS_RAW,
                   "[0,-1,0.5,2.0,18446744073709551615,<1e999>]");
    // the number flag overrides the big number flag
    check_dump_flg(big, YYJSON_READ_NUMBER_AS_RAW | YYJSON_READ_BIGNUM_AS_RAW,
                   "[<0>,<-1>,<0.5>,<2.0>,<18446744073709551615>,<1e999>]");
    // only read_num and read_scalar see the flags, typed reads do not
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yy_assert(rd_open(&r, *m, "[7,0.5,\"s\"]", 11,
                  &(yyjson_sr_opts){ YYJSON_READ_NUMBER_AS_RAW, 0, 0, 0 }, NULL));
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 7);
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_real(sr) == 0.5);
        yy_assert(yyjson_sr_arr_next(sr));
        expect_str(sr, "s");
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
}

// Unsupported DOM flags are ignored; non-standard syntax is still rejected.
static void test_sr_flags_ignored(void) {
    static const char *bad[] = {
        "[1,]", "{\"a\":1,}", "[1/*c*/]", "[1//c\n]", "[NaN]", "[Infinity]",
        "[-Infinity]", "[.5]", "[+1]", "[0x1F]", "[1.]", "['a']", "{a:1}",
        "[\"\\x41\"]", "[\"\\'\"]", "[\v1]", "\xef\xbb\xbf[]",
        "[\"a\tb\"]", "[1] 2", "[1]]", "{'a':1}",
    };
    usize i;
    for (i = 0; i < yy_nelems(bad); i++) {
        check_bad_flg(bad[i], SR_IGNORED_FLAGS, 0);
        check_bad(bad[i], 0);
    }
    check_bad_flg("\xef\xbb\xbf[]", SR_IGNORED_FLAGS,
                  YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    check_dump_flg("[1,\"a\"]", SR_IGNORED_FLAGS, "[1,\"a\"]");
}

// With ALLOW_INVALID_UNICODE, invalid UTF-8 and raw control bytes are kept
// across copy-free, escaped, and object-search paths.
static void test_sr_utf8_allow(void) {
#if !YYJSON_DISABLE_NON_STANDARD
    static const char *seqs[] = {
        "\xe0\x80\x80", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80",
        "\xe6\x97", "\x80", "\xff",
    };
    usize i;
    for (i = 0; i < yy_nelems(seqs); i++) {
        char json[64], json2[64], json3[64];
        snprintf(json, sizeof(json), "[\"a%sb\"]", seqs[i]);
        snprintf(json2, sizeof(json2), "{\"\\u0041%s\":\"\\u0042%s\"}",
                 seqs[i], seqs[i]);
        snprintf(json3, sizeof(json3), "{\"%s\":0,\"a\":1}", seqs[i]);
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            yyjson_sv sv, key;
            yy_assert(rd_open(&r, *m, json, strlen(json),
                      &(yyjson_sr_opts){ YYJSON_READ_ALLOW_INVALID_UNICODE,
                                         0, 0, 0 }, NULL));
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            sv = yyjson_sr_read_str(sr);
            yy_assert(sv.len == strlen(seqs[i]) + 2);
            yy_assert(!memcmp(sv.ptr + 1, seqs[i], strlen(seqs[i])));
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);

            // key and value with escapes
            yy_assert(rd_open(&r, *m, json2, strlen(json2),
                      &(yyjson_sr_opts){ YYJSON_READ_ALLOW_INVALID_UNICODE,
                                         0, 0, 0 }, NULL));
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_next(sr, &key));
            yy_assert(key.len == strlen(seqs[i]) + 1 && key.ptr[0] == 'A');
            yy_assert(!memcmp(key.ptr + 1, seqs[i], strlen(seqs[i])));
            sv = yyjson_sr_read_str(sr);
            yy_assert(sv.len == strlen(seqs[i]) + 1 && sv.ptr[0] == 'B');
            yy_assert(!memcmp(sv.ptr + 1, seqs[i], strlen(seqs[i])));
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);

            // searches also allow invalid UTF-8 in skipped keys
            yy_assert(rd_open(&r, *m, json3, strlen(json3),
                      &(yyjson_sr_opts){ YYJSON_READ_ALLOW_INVALID_UNICODE,
                                         0, 0, 0 }, NULL));
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 1);
            yy_assert(yyjson_sr_obj_end(sr) && yyjson_sr_finish(sr));
            rd_close(&r);
        }
    }
    // valid input is unchanged by the flag
    check_dump_flg("[\"\xe4\xb8\xad\"]", YYJSON_READ_ALLOW_INVALID_UNICODE,
                   "[\"\\xE4\\xB8\\xAD\"]");

    // raw control characters (0x00..0x1F) are also accepted, matching DOM
    {
        static const u8 ctrls[] = { 0x00, 0x01, '\t', '\n', 0x1F };
        yyjson_sr_opts inv_opts = { YYJSON_READ_ALLOW_INVALID_UNICODE, 0, 0, 0 };
        for (i = 0; i < yy_nelems(ctrls); i++) {
            char c = (char)ctrls[i];
            char jval[7] = { '[', '"', 'a', c, 'b', '"', ']' };
            char jesc[17] = {
                '{', '"', '\\', 'u', '0', '0', '4', '1', c, '"', ':',
                '"', '\\', 'n', c, '"', '}'
            };
            char jobj[15] = {
                '{', '"', 'k', c, '2', '"', ':', '1', ',', '"', 'a', '"',
                ':', '2', '}'
            };
            char exp_val[3] = { 'a', c, 'b' };
            char exp_key[2] = { 'A', c };
            char exp_esc[2] = { '\n', c };
            char kbuf[3] = { 'k', c, '2' };

            each_mode(m) {
                sr_reader r;
                yyjson_sr *sr = &r.sr;
                yyjson_sv key;

                // rejected without the flag
                yy_assert(rd_open(&r, *m, jval, sizeof(jval), NULL, NULL));
                yy_assert(yyjson_sr_arr_begin(sr) && yyjson_sr_arr_next(sr));
                yy_assert(!yyjson_sr_read_str(sr).ptr);
                expect_err(sr, YYJSON_READ_ERROR_INVALID_STRING);
                rd_close(&r);

                // allowed in string value
                yy_assert(rd_open(&r, *m, jval, sizeof(jval), &inv_opts, NULL));
                yy_assert(yyjson_sr_arr_begin(sr) && yyjson_sr_arr_next(sr));
                expect_strn(sr, exp_val, sizeof(exp_val));
                yy_assert(yyjson_sr_arr_end(sr) && yyjson_sr_finish(sr));
                rd_close(&r);

                // allowed after escape (compacted in place) in key and value
                yy_assert(rd_open(&r, *m, jesc, sizeof(jesc), &inv_opts, NULL));
                yy_assert(yyjson_sr_obj_begin(sr) &&
                          yyjson_sr_obj_next(sr, &key));
                yy_assert(key.ptr && key.len == sizeof(exp_key) &&
                          !memcmp(key.ptr, exp_key, sizeof(exp_key)) &&
                          key.ptr[key.len] == '\0');
                expect_strn(sr, exp_esc, sizeof(exp_esc));
                yy_assert(yyjson_sr_obj_end(sr) && yyjson_sr_finish(sr));
                rd_close(&r);

                // obj_findn finds key with raw control byte and skips past it
                yy_assert(rd_open(&r, *m, jobj, sizeof(jobj), &inv_opts, NULL));
                yy_assert(yyjson_sr_obj_begin(sr));
                yy_assert(yyjson_sr_obj_findn(sr, kbuf, sizeof(kbuf)));
                yy_assert(yyjson_sr_read_uint(sr) == 1);
                yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 2);
                yy_assert(yyjson_sr_obj_end(sr) && yyjson_sr_finish(sr));
                rd_close(&r);

                yy_assert(rd_open(&r, *m, jobj, sizeof(jobj), &inv_opts, NULL));
                yy_assert(yyjson_sr_obj_begin(sr));
                yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 2);
                yy_assert(yyjson_sr_obj_end(sr) && yyjson_sr_finish(sr));
                rd_close(&r);
            }

            // max_val_len counts raw control bytes (limit hit at ctrl or after)
            {
                usize lim;
                for (lim = 1; lim <= 2; lim++) {
                    yyjson_sr_opts lim_opts = {
                        YYJSON_READ_ALLOW_INVALID_UNICODE, 0, lim, 0
                    };
                    each_mode(m) {
                        sr_reader r;
                        yyjson_sr *sr = &r.sr;
                        yy_assert(rd_open(&r, *m, jval, sizeof(jval),
                                          &lim_opts, NULL));
                        yy_assert(yyjson_sr_arr_begin(sr) &&
                                  yyjson_sr_arr_next(sr));
                        yy_assert(!yyjson_sr_read_str(sr).ptr);
                        expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
                        yy_assert(yyjson_sr_get_pos(sr) == 1);
                        rd_close(&r);
                    }
                }
            }
        }
    }
#endif
}



/*==============================================================================
 * MARK: - Navigation
 *============================================================================*/

static void test_sr_peek(void) {
    static const struct { const char *json; yyjson_type type; } cases[] = {
        { "{", YYJSON_TYPE_OBJ },
        { "[", YYJSON_TYPE_ARR },
        { "\"", YYJSON_TYPE_STR },
        { "0", YYJSON_TYPE_NUM },
        { "9", YYJSON_TYPE_NUM },
        { "-", YYJSON_TYPE_NUM },
        { "true", YYJSON_TYPE_BOOL },
        { "false", YYJSON_TYPE_BOOL },
        { "null", YYJSON_TYPE_NULL },
        // the value is not validated
        { "-x", YYJSON_TYPE_NUM },
        { "tx", YYJSON_TYPE_BOOL },
        { "fx", YYJSON_TYPE_BOOL },
        { "nul", YYJSON_TYPE_NULL },
        // cannot start a value
        { ",", YYJSON_TYPE_NONE },
        { "]", YYJSON_TYPE_NONE },
        { "}", YYJSON_TYPE_NONE },
        { ":", YYJSON_TYPE_NONE },
        { "x", YYJSON_TYPE_NONE },
        { "'", YYJSON_TYPE_NONE },
        { "+1", YYJSON_TYPE_NONE },
        { ".5", YYJSON_TYPE_NONE },
        { "T", YYJSON_TYPE_NONE },
        { "", YYJSON_TYPE_NONE },
        { "   ", YYJSON_TYPE_NONE },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        char json[64];
        // leading whitespace
        snprintf(json, sizeof(json), " \n\t  %s", cases[i].json);
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            rd_start(&r, *m, json);
            yy_assert(yyjson_sr_peek_type(sr) == cases[i].type);
            yy_assert(yyjson_sr_peek_type(sr) == cases[i].type);
            expect_ok(sr);
            rd_close(&r);
        }
    }
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        // peek only reports the current value
        rd_start(&r, *m, "[ 1 , \"s\" ]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NUM);
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_STR);
        expect_str(sr, "s");
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
        expect_ok(sr);
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // after an error
        rd_start(&r, *m, "[1]");
        yy_assert(!yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
        rd_close(&r);
    }
}

#define SAMPLE "{\"a\":1,\"b\":\"two\",\"c\":[3,{\"c\":4}],\"d\":{\"e\":5}," \
               "\"f\":-6,\"g\":0.5,\"h\":true,\"i\":null,\"j\":\"x\"}"

static void test_sr_find(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv sv;

        // forward, with members skipped on the way
        if (SR_DEPTH_OK(3)) {
            rd_start(&r, *m, SAMPLE);
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_find(sr, "a"));
            yy_assert(yyjson_sr_read_uint(sr) == 1);
            yy_assert(yyjson_sr_obj_find(sr, "c"));
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_read_uint(sr) == 3);
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_find(sr, "c"));
            yy_assert(yyjson_sr_read_uint(sr) == 4);
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_obj_find(sr, "d"));
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_find(sr, "e"));
            yy_assert(yyjson_sr_read_uint(sr) == 5);
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_obj_find(sr, "g"));
            yy_assert(yyjson_sr_read_real(sr) == 0.5);
            yy_assert(yyjson_sr_obj_find(sr, "j"));
            expect_str(sr, "x");
            yy_assert(!yyjson_sr_obj_next(sr, &sv));
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            expect_ok(sr);
            rd_close(&r);
        }

        // a member behind the cursor is a miss, not an error, and later
        // finds miss too, as the cursor is at the end of the object
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_find(sr, "b"));
        expect_str(sr, "two");
        yy_assert(!yyjson_sr_obj_find(sr, "a"));
        expect_ok(sr);
        yy_assert(!yyjson_sr_obj_find(sr, "j"));
        yy_assert(!yyjson_sr_obj_next(sr, &sv));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        expect_ok(sr);
        rd_close(&r);

        // the key is matched by length: a prefix or a NUL does not match
        rd_start(&r, *m, "{\"ab\":1,\"a\\u0000b\":2,\"a\":3,\"\":4}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_findn(sr, "abxx", 2));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_obj_findn(sr, "a\0b", 3));
        yy_assert(yyjson_sr_read_uint(sr) == 2);
        yy_assert(yyjson_sr_obj_find(sr, "a"));
        yy_assert(yyjson_sr_read_uint(sr) == 3);
        yy_assert(!yyjson_sr_obj_findn(sr, NULL, 0));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
        rd_start(&r, *m, "{\"a\\u0000b\":2,\"a\":3,\"\":4}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_find(sr, "a"));
        yy_assert(yyjson_sr_read_uint(sr) == 3);
        yy_assert(yyjson_sr_obj_findn(sr, "", 0));
        yy_assert(yyjson_sr_read_uint(sr) == 4);
        rd_close(&r);

        // keys are compared after unescape
        rd_start(&r, *m, "{\"\\u0061\\u0062\":1,\"c\\n\\ud83d\\ude00\":2,\"d\":3}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_find(sr, "ab"));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_obj_find(sr, "c\n\xf0\x9f\x98\x80"));
        yy_assert(yyjson_sr_read_uint(sr) == 2);
        yy_assert(yyjson_sr_obj_read_uint(sr, "d") == 3);
        rd_close(&r);

        // a duplicated key: the first one after the cursor
        rd_start(&r, *m, "{\"a\":1,\"a\":2,\"a\":3}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_find(sr, "a"));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_obj_find(sr, "a"));
        yy_assert(yyjson_sr_read_uint(sr) == 2);
        yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 3);
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
}

// The fast paths of find and obj_read: keys of a word or more, keys that need a
// closer look, and every layout around the colon, with the data in pieces of
// any size.
static void test_sr_find_fast(void) {
    static const char *members[] = {
        "\"abcdefg\": 1",
        "\"abcdefgh\" : 2",
        "\"abcdefghi\"  :  3",
        "\"abcdefghijklmnop\"\n:\t4",
        "\"abcdefghijklmnopq\":5",
        "\"ab\\\"cdefghijk\":6",
        "\"abcdefgh\\\\ijk\":7",
        "\"abcdefg\\nhij\":8",
        "\"ab\\u00e9cdefghijk\":9",
        "\"ab\303\251cdefghijk\":10",
        "\"whitespace_nl\": \n11",
        "\"whitespace_tab\": \t12",
        "\"whitespace_cr\": \r13",
        "\"whitespace_mix\": \n\t 14",
        "\"tail\":  15",
    };
    static const char *keys[] = {
        "abcdefg", "abcdefgh", "abcdefghi", "abcdefghijklmnop",
        "abcdefghijklmnopq", "ab\"cdefghijk", "abcdefgh\\ijk",
        "abcdefg\nhij", "ab\303\251cdefghijk", "ab\303\251cdefghijk",
        "whitespace_nl", "whitespace_tab", "whitespace_cr",
        "whitespace_mix", "tail",
    };
    test_sink json = {0};
    usize i, chunk;
    sink_puts(&json, "{");
    for (i = 0; i < yy_nelems(members); i++) {
        if (i) sink_puts(&json, i % 2 ? "," : " , ");
        sink_puts(&json, members[i]);
    }
    sink_puts(&json, "}");

    for (chunk = 0; chunk <= json.len + 1; chunk++) {
        src_mode mode = { chunk ? SRC_CB : SRC_MEM, chunk };
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yy_assert(rd_open(&r, mode, json.dat, json.len, NULL, NULL));
        yy_assert(yyjson_sr_obj_begin(sr));
        if (chunk % 2) {
            yy_assert(yyjson_sr_obj_read_uint(sr, "tail") == yy_nelems(keys));
        } else {
            yy_assert(yyjson_sr_obj_find(sr, "tail"));
            yy_assert(yyjson_sr_read_uint(sr) == yy_nelems(keys));
        }
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        expect_ok(sr);
        rd_close(&r);

        yy_assert(rd_open(&r, mode, json.dat, json.len, NULL, NULL));
        yy_assert(yyjson_sr_obj_begin(sr));
        for (i = 0; i < yy_nelems(keys); i++) {
            if (i % 2) {
                yy_assert(yyjson_sr_obj_read_uint(sr, keys[i]) == i + 1);
            } else {
                yy_assert(yyjson_sr_obj_find(sr, keys[i]));
                yy_assert(yyjson_sr_read_uint(sr) == i + 1);
            }
        }
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        expect_ok(sr);
        rd_close(&r);
    }
    sink_free(&json);
}

// Required-member helpers find and read a value in one call.
static void test_sr_obj_read(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv sv;

        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 1);
        sv = yyjson_sr_obj_read_str(sr, "b");
        yy_assert(yyjson_sv_equals_str(sv, "two"));
        yy_assert(yyjson_sr_obj_read_sint(sr, "f") == -6);
        yy_assert(yyjson_sr_obj_read_real(sr, "g") == 0.5);
        yy_assert(yyjson_sr_obj_read_bool(sr, "h"));
        yy_assert(yyjson_sr_obj_read_null(sr, "i"));
        expect_ok(sr);
        sv = yyjson_sr_obj_read_str(sr, "j");
        yy_assert(yyjson_sv_equals_str(sv, "x"));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // real values with varied whitespace and key lengths
        rd_start(&r, *m, "{\n            \"x\": 0.012345,\"y\" \t: -1.2304}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_real(sr, "x") == f64_read_ref("0.012345"));
        yy_assert(yyjson_sr_obj_read_real(sr, "y") == f64_read_ref("-1.2304"));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "{\"abcde\":0.736512,\"abcdef\": 1000000000}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_real(sr, "abcde") ==
                  f64_read_ref("0.736512"));
        yy_assert(yyjson_sr_obj_read_real(sr, "abcdef") == 1000000000.0);
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // a missing member, or one already passed, is an error
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_sint(sr, "f") == -6);
        yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 0);
        expect_err(sr, YYJSON_READ_ERROR_KEY_NOT_FOUND);
        expect_dead(sr);
        expect_err(sr, YYJSON_READ_ERROR_KEY_NOT_FOUND);
        rd_close(&r);

        // a member of the wrong type is an error
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_uint(sr, "b") == 0);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_read_bool(sr, "a"));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_read_null(sr, "a"));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
        rd_start(&r, *m, SAMPLE);
        yy_assert(yyjson_sr_obj_begin(sr));
        sv = yyjson_sr_obj_read_str(sr, "a");
        yy_assert(!sv.ptr && !sv.len);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        // NULL key, and not inside an object
        rd_start(&r, *m, "{}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_find(sr, NULL));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
        rd_start(&r, *m, "{}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_read_uint(sr, NULL));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
        rd_start(&r, *m, "{}");
        yy_assert(yyjson_sr_obj_begin(sr));
        sv = yyjson_sr_obj_read_str(sr, NULL);
        yy_assert(!sv.ptr);
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
        rd_start(&r, *m, "[1]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_obj_read_uint(sr, "a"));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
        rd_start(&r, *m, "{}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_next(sr, NULL));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
    }
}

// Every key passed by a search is checked, like the keys that are read.
static void test_sr_find_bad(void) {
    const struct { const char *json, *key; yyjson_read_code code; } cases[] = {
        { "{\"bad\nkey\":1}", "bad\nkey", YYJSON_READ_ERROR_INVALID_STRING },
        { "{\"bad\nkey\":0,\"a\":7}", "a", YYJSON_READ_ERROR_INVALID_STRING },
        { "{\"\\q\":1,\"a\":2}", "a", YYJSON_READ_ERROR_INVALID_STRING },
        { "{\"a\"b\":1}", "a\"b", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1,b:2}", "c", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1 \"b\":2}", "c", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":,\"b\":2}", "c", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":}", "c", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
#if !YYJSON_DISABLE_UTF8_VALIDATION
        { "{\"\xc0\":1}", "\xc0", YYJSON_READ_ERROR_INVALID_STRING },
        { "{\"\xc0\":0,\"a\":7}", "a", YYJSON_READ_ERROR_INVALID_STRING },
#endif
    };
    usize i, fused;
    for (i = 0; i < yy_nelems(cases); i++) {
        for (fused = 0; fused < 2; fused++) {
            each_mode(m) {
                sr_reader r;
                yyjson_sr *sr = &r.sr;
                rd_start(&r, *m, cases[i].json);
                yy_assert(yyjson_sr_obj_begin(sr));
                if (fused) (void)yyjson_sr_obj_read_uint(sr, cases[i].key);
                else (void)yyjson_sr_obj_find(sr, cases[i].key);
                expect_err(sr, cases[i].code);
                rd_close(&r);
            }
        }
    }
}

// Unmatched members are skipped without full value validation.
static void test_sr_find_skip(void) {
    static const char *junk[] = {
        "[\"\\q\\z\",01,+5,tru,-,\"a\nb\"]",
        "{\"\\ud800\":lol,\"x\":9x9}",
        "[{]]", "{\"a\" 1 \"b\":2,}", "[[}}", "[1 2]", "[1,]", "{\"a\":1,}",
        "\"\\\\\"", "\"\\\"]\"", "[\"]\",\"[\",\"}\"]",
    };
    usize i;
    for (i = 0; i < yy_nelems(junk); i++) {
        char json[256];
        snprintf(json, sizeof(json), "{\"skip\":%s,\"good\":7}", junk[i]);
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            rd_start(&r, *m, json);
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_find(sr, "good"));
            yy_assert(yyjson_sr_read_uint(sr) == 7);
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            expect_ok(sr);
            rd_close(&r);
        }
    }
}

#undef SAMPLE



/*==============================================================================
 * MARK: - State
 *============================================================================*/

static void expect_no_val(yyjson_sr *sr) {
    yyjson_read_err err;
    expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    yyjson_sr_get_err(sr, &err);
    yy_assert(!strcmp(err.msg, "no current value"));
}

// Calls one of the functions that consume the current value.
static void consume(yyjson_sr *sr, usize which) {
    switch (which) {
    case 0: yyjson_sr_read_uint(sr); break;
    case 1: yyjson_sr_read_sint(sr); break;
    case 2: yyjson_sr_read_real(sr); break;
    case 3: yyjson_sr_read_str(sr); break;
    case 4: yyjson_sr_read_bool(sr); break;
    case 5: yyjson_sr_read_null(sr); break;
    case 6: yyjson_sr_read_raw(sr); break;
    case 7: yyjson_sr_read_num(sr); break;
    case 8: yyjson_sr_read_scalar(sr); break;
    case 9: yyjson_sr_skip_val(sr); break;
    case 10: yyjson_sr_arr_begin(sr); break;
    default: yyjson_sr_obj_begin(sr); break;
    }
}

// Exactly one call consumes the current value. After that, or where there is
// none yet, the consuming calls are errors.
static void test_sr_current(void) {
    usize which;
    for (which = 0; which < 12; which++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;

            // a value was read
            rd_start(&r, *m, "[1,2]");
            yy_assert(yyjson_sr_arr_begin(sr));
            consume(sr, which);
            expect_no_val(sr);
            rd_close(&r);

            // the root was consumed
            rd_start(&r, *m, "[1,2]");
            yy_assert(yyjson_sr_skip_val(sr));
            consume(sr, which);
            expect_no_val(sr);
            rd_close(&r);

            // a member value was consumed
            rd_start(&r, *m, "{\"a\":1}");
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_obj_find(sr, "a"));
            yy_assert(yyjson_sr_read_uint(sr) == 1);
            consume(sr, which);
            expect_no_val(sr);
            rd_close(&r);
        }
    }
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        // consumed twice
        rd_start(&r, *m, "1");
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_read_uint(sr) == 0);
        expect_no_val(sr);
        rd_close(&r);
        // a closed container leaves no current value
        if (SR_DEPTH_OK(2)) {
            rd_start(&r, *m, "[[1],2]");
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(!yyjson_sr_skip_val(sr));
            expect_no_val(sr);
            rd_close(&r);
        }
    }
}

// Nothing to read: the end of the input is an error, and so is a closer or a
// separator, they are not a value.
static void test_sr_empty(void) {
    static const char *ends[] = { "", "  \n " };
    static const char *delims[] = { "]", ",", "}" };
    usize i, which;
    for (which = 0; which < 12; which++) {
        each_mode(m) {
            sr_reader r;
            for (i = 0; i < yy_nelems(ends); i++) {
                rd_start(&r, *m, ends[i]);
                consume(&r.sr, which);
                expect_err(&r.sr, YYJSON_READ_ERROR_UNEXPECTED_END);
                rd_close(&r);
            }
            for (i = 0; i < yy_nelems(delims); i++) {
                rd_start(&r, *m, delims[i]);
                consume(&r.sr, which);
                expect_err(&r.sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
                rd_close(&r);
            }
        }
    }
}

// Container calls disallowed in the current state fail with INVALID_PARAMETER.
static void test_sr_misuse(void) {
    usize which;
    for (which = 0; which < 6; which++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            yyjson_sv key;
            // first four are outside any container; the rest are in the
            // wrong kind of container
            rd_start(&r, *m, which < 4 ? "1" : which == 4 ? "{\"a\":1}" : "[1]");
            if (which == 4) yy_assert(yyjson_sr_obj_begin(sr));
            if (which == 5) yy_assert(yyjson_sr_arr_begin(sr));
            switch (which) {
            case 0: case 4: yy_assert(!yyjson_sr_arr_next(sr)); break;
            case 1: case 5: yy_assert(!yyjson_sr_obj_next(sr, &key)); break;
            case 2: yy_assert(!yyjson_sr_arr_end(sr)); break;
            default: yy_assert(!yyjson_sr_obj_end(sr)); break;
            }
            expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
            rd_close(&r);
        }
    }
}

// An unconsumed value is skipped when the reader moves on.
static void test_sr_move_on(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv key;

        // arr_next
        rd_start(&r, *m, "[11,[22,{\"x\":[]}],\"s\",33]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 33);
        yy_assert(!yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // obj_next, obj_find, and the required-member helpers
        rd_start(&r, *m, "{\"a\":\"x\",\"b\":{\"c\":1},\"d\":2,\"e\":3,\"f\":[4]}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        yy_assert(yyjson_sv_equals_str(key, "b"));
        yy_assert(yyjson_sr_obj_find(sr, "d"));
        yy_assert(yyjson_sr_obj_read_uint(sr, "e") == 3);
        yy_assert(yyjson_sr_obj_find(sr, "f"));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // arr_end and obj_end skip the rest, with the current value
        rd_start(&r, *m, "[1,[2,{\"a\":[3]}],4]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
        rd_start(&r, *m, "{\"a\":[1,2],\"b\":{\"c\":[]}}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
        if (SR_DEPTH_OK(2)) {
            rd_start(&r, *m, "[[1,[2]],[3]]");
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);
        }

        // finish and doc_next skip an unconsumed root
        rd_start(&r, *m, "[1,[2]]");
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
        rd_start(&r, *m, "[1] {\"a\":2} 3");
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 3);
        yy_assert(!yyjson_sr_doc_next(sr));
        expect_ok(sr);
        rd_close(&r);
    }
}

// The offset is where the next byte to read is: at the start of a value
// after next(), and after a value once it is read.
static void test_sr_pos(void) {
    enum { count = 40, stride = 16 };
    char json[count * stride + 8];
    usize len = 0, i;

    json[len++] = '[';
    for (i = 0; i < count; i++) {
        memcpy(json + len, "\"cccccccccccc\"", 14);
        len += 14;
        if (i + 1 < count) {
            memcpy(json + len, ", ", 2);
            len += 2;
        }
    }
    json[len++] = ']';
    json[len] = '\0';

    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yy_assert(rd_open(&r, *m, json, len, NULL, NULL));
        yy_assert(yyjson_sr_get_pos(sr) == 0);
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_get_pos(sr) == 1);
        for (i = 0; i < count; i++) {
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_get_pos(sr) == 1 + i * stride);
            yy_assert(yyjson_sr_read_str(sr).len == 12);
            yy_assert(yyjson_sr_get_pos(sr) == 1 + i * stride + 14);
        }
        yy_assert(!yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        yy_assert(yyjson_sr_get_pos(sr) == len);
        rd_close(&r);
    }

    // an error is at the offset of the bad byte, for all kinds of input
    i = (count - 1) * stride + 1;
    json[i] = '#';
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_read_err err;
        yy_assert(rd_open(&r, *m, json, len, NULL, NULL));
        yy_assert(yyjson_sr_arr_begin(sr));
        while (yyjson_sr_arr_next(sr)) {
            if (!yyjson_sr_read_str(sr).ptr) break;
        }
        yy_assert(yyjson_sr_get_err(sr, &err) != YYJSON_READ_SUCCESS);
        yy_assert(err.pos == i);
        yy_assert(yyjson_sr_get_pos(sr) == i);
        rd_close(&r);
    }
}

static void test_sr_depth(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv key;

        // the depth is the number of open containers, a current value that is
        // not entered yet does not count
        if (SR_DEPTH_OK(3)) {
            rd_start(&r, *m, "{\"a\":[1,[2]],\"b\":{}}");
            yy_assert(yyjson_sr_get_depth(sr) == 0);
            yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_NONE);
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_peek_type(sr) == YYJSON_TYPE_NONE);
            yy_assert(yyjson_sr_get_depth(sr) == 1);
            yy_assert(yyjson_sr_obj_find(sr, "a"));
            yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_OBJ);
            yy_assert(yyjson_sr_get_depth(sr) == 1);
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 2);
            yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_ARR);
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_read_uint(sr) == 1);
            yy_assert(yyjson_sr_get_depth(sr) == 2);
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 3);
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 2);
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 1);
            yy_assert(yyjson_sr_obj_next(sr, &key));
            yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_OBJ);
            yy_assert(yyjson_sr_obj_begin(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 2);
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 1);
            yy_assert(yyjson_sr_obj_end(sr));
            yy_assert(yyjson_sr_get_depth(sr) == 0);
            yy_assert(yyjson_sr_finish(sr));
            yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_NONE);
            yy_assert(yyjson_sr_get_depth(sr) == 0);
            rd_close(&r);
        }

        // container reads that fail do not change it
        rd_start(&r, *m, "[[1]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(!yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_NONE);
        yy_assert(yyjson_sr_get_depth(sr) == 1);
        rd_close(&r);
    }
}

// Several documents in one input: NDJSON, or concatenated.
static void test_sr_docs(void) {
    static const char joined[] = "true{}5e-1-3null4false\"x\"[]";
    static const char *joined_roots[] = {
        "true", "{}", "5e-1", "-3", "null", "4", "false", "\"x\"", "[]"
    };
    static const struct { const char *json, *dumps; } cases[] = {
        { "1\n2\n3\n", "1|2|3" },
        { "{\"a\":1}\n{\"a\":2}\n", "{\"a\":1}|{\"a\":2}" },
        { "[1][2]\"s\"true null\t7", "[1]|[2]|\"s\"|true|null|7" },
        { joined, "true|{}|0.5|-3|null|4|false|\"x\"|[]" },
        { "  [ ]  {}  ", "[]|{}" },
        { "42", "42" },
        { "", "" },
        { " \r\n\t ", "" },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            test_sink out = {0};
            yy_assert(rd_open(&r, *m, cases[i].json, strlen(cases[i].json), NULL, NULL));
            while (yyjson_sr_doc_next(sr)) {
                if (out.len) sink_puts(&out, "|");
                yy_assert(dump_val(sr, &out));
            }
            expect_ok(sr);
            yy_assertf(!strcmp(out.dat ? out.dat : "", cases[i].dumps),
                       "got %s, expect %s", out.dat, cases[i].dumps);
            yy_assert(!yyjson_sr_doc_next(sr));
            yy_assert(yyjson_sr_finish(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);
            sink_free(&out);
        }
    }
    // bare roots can touch the next value, both auto-skipped and read raw
    each_mode(m) {
        usize raw, n;
        for (raw = 0; raw < 2; raw++) {
            sr_reader r;
            rd_start(&r, *m, joined);
            for (n = 0; n < yy_nelems(joined_roots); n++) {
                yy_assert(yyjson_sr_doc_next(&r.sr));
                if (raw) {
                    yyjson_sv sv = yyjson_sr_read_raw(&r.sr);
                    yy_assert(yyjson_sv_equals_str(sv, joined_roots[n]));
                }
            }
            yy_assert(!yyjson_sr_doc_next(&r.sr));
            expect_ok(&r.sr);
            rd_close(&r);
        }
    }
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;

        // doc_next is optional for the first root, skips the unread, and
        // repeats at the end
        rd_start(&r, *m, "[1,2] [3] 4");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 4);
        yy_assert(!yyjson_sr_doc_next(sr));
        yy_assert(!yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);

        // with one document, finish says what is wrong with the rest
        rd_start(&r, *m, "[1] 2");
        yy_assert(!yyjson_sr_finish(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CONTENT);
        rd_close(&r);
        rd_start(&r, *m, "  ");
        yy_assert(!yyjson_sr_finish(sr));
        expect_err(sr, YYJSON_READ_ERROR_EMPTY_CONTENT);
        rd_close(&r);

        // inside a container, there is no next document
        rd_start(&r, *m, "[1] [2]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_doc_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);

        // the next document may be broken, it shows when it is read
        rd_start(&r, *m, "1 x 3");
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_doc_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 0);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
    }
}



/*==============================================================================
 * MARK: - Skip
 *============================================================================*/

// Skip only tracks strings and bracket nesting, without validating contents.
static void test_sr_skip(void) {
    static const char *relaxed[] = {
        "[[}}", "[1 2]", "[1,]", "{\"a\" 1}", "{\"a\":1 \"b\":2}", "{\"a\":1,}",
        "{\"a\":[1,2}}", "[01,+5,tru,-]", "[\"a\nb\"]",
        "[1,\"s\",true,null,{},[],{\"a\":[1,{\"b\":\"}]\\\"\"}]},[[[[1],2],3],4]]",
    };
    usize i;
    for (i = 0; i < yy_nelems(relaxed); i++) {
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            rd_start(&r, *m, relaxed[i]);
            yy_assert(yyjson_sr_skip_val(sr));
            yy_assert(yyjson_sr_finish(sr));
            expect_ok(sr);
            rd_close(&r);
        }
    }
    // strings end only at an unescaped quote
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        rd_start(&r, *m, "[\"\\\\\",\"\\\"]\",\"]\",\"[\",\"}\",\"{\",\"\\u005d\",1]");
        yy_assert(yyjson_sr_arr_begin(sr));
        for (i = 0; i < 7; i++) {
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_skip_val(sr));
        }
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(yyjson_sr_arr_end(sr));
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
    // truncated input and extra closers are still caught
    check_bad("[[]", YYJSON_READ_ERROR_UNEXPECTED_END);
    check_bad("[]]", YYJSON_READ_ERROR_UNEXPECTED_CONTENT);
    check_bad("{\"a\":[1,2", YYJSON_READ_ERROR_UNEXPECTED_END);
    check_bad("[\"abc", YYJSON_READ_ERROR_UNEXPECTED_END);

    // wrong closer fails when closing or skipping the rest of a container
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        rd_start(&r, *m, "[}");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_obj_end(sr));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);

        rd_start(&r, *m, "[1,2}");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_arr_end(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(yyjson_sr_get_pos(sr) == r.len - 1);
        rd_close(&r);

        rd_start(&r, *m, "{\"a\":[1],\"b\":2]");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_end(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(yyjson_sr_get_pos(sr) == r.len - 1);
        rd_close(&r);
    }
}

// Embedded NUL bytes are treated as ordinary bytes while skipping.
static void test_sr_skip_nul(void) {
    static const char c1[] = "[[1,\0,2],5]";
    static const char c2[] = "[{\"a\":[\0]},5]";
    static const char c3[] = "[[[\"x\"]\0],5]";
    static const char c4[] = "[\"\0\",5]";
    static const char c5[] = "[\"x\0y\",5]";
    static const char c6[] = "[[\"\0\"],5]";
    static const struct { const char *dat; usize len; } cases[] = {
        { c1, sizeof(c1) - 1 }, { c2, sizeof(c2) - 1 }, { c3, sizeof(c3) - 1 },
        { c4, sizeof(c4) - 1 }, { c5, sizeof(c5) - 1 }, { c6, sizeof(c6) - 1 },
    };
    usize i, explicit_skip;
    for (i = 0; i < yy_nelems(cases); i++) {
        for (explicit_skip = 0; explicit_skip < 2; explicit_skip++) {
            each_mode(m) {
                sr_reader r;
                yyjson_sr *sr = &r.sr;
                yy_assert(rd_open(&r, *m, cases[i].dat, cases[i].len,
                                  NULL, NULL));
                yy_assert(yyjson_sr_arr_begin(sr));
                yy_assert(yyjson_sr_arr_next(sr));
                if (explicit_skip) yy_assert(yyjson_sr_skip_val(sr));
                yy_assert(yyjson_sr_arr_next(sr));
                yy_assert(yyjson_sr_read_uint(sr) == 5);
                yy_assert(yyjson_sr_arr_end(sr));
                yy_assert(yyjson_sr_finish(sr));
                expect_ok(sr);
                rd_close(&r);
            }
        }
    }
    // keys and values that are actually read still reject raw NUL bytes
    check_bad_n("{\"a\0:1,\"c\":2}", 13, 0, YYJSON_READ_ERROR_INVALID_STRING);
    check_bad_n("[1,\0]", 5, 0, 0);
    check_bad_n("1\0", 2, 0, 0);
    check_bad_n("\"a\0b\"", 5, 0, YYJSON_READ_ERROR_INVALID_STRING);
}

// Slide escaped quotes, backslash runs, and brackets across every offset
// of a scan block and callback window.
static void test_sr_skip_blocks(void) {
    static const char suffix[] =
        "\\\"}]|[\\\\\\\"{]\\\"\\\\\",[{},[\"[}\"]],\"\\\\\",{}],42]";
    usize i;
    for (i = 0; i < 64 + 136; i++) {
        char json[192];
        if (i < 64) {
            memcpy(json, "[[\"", 3);
            memset(json + 3, 'a', i);
            memcpy(json + 3 + i, suffix, sizeof(suffix));
        } else {
            // odd and even backslash runs straddling word or window boundaries
            usize n = i - 64;
            memcpy(json, "[\"", 2);
            memset(json + 2, 'a', n);
            memset(json + 2 + n, '\\', 3);
            json[5 + n] = '"';
            memset(json + 6 + n, '\\', 4);
            memcpy(json + 10 + n, "\",42]", 6);
        }
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            rd_start(&r, *m, json);
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_skip_val(sr));
            yy_assert(yyjson_sr_get_pos(sr) == strlen(json) - 4);
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_read_uint(sr) == 42);
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);
        }
    }
    // backslash ends both the first 32-byte block and the first callback chunk
    {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        src_mode mode = { SRC_CB, 34 };
        rd_start(&r, mode, "[[\"012345678901234567890123456789\\\"]\"],42]");
        yy_assert(yyjson_sr_arr_begin(sr) && yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_skip_val(sr));
        yy_assert(yyjson_sr_arr_next(sr) && yyjson_sr_read_uint(sr) == 42);
        yy_assert(yyjson_sr_arr_end(sr) && yyjson_sr_finish(sr));
        rd_close(&r);
    }
    // single inner closing bracket at every byte offset of a 32-byte block
    for (i = 0; i < 32; i++) {
        char json[96];
        usize n = 3;
        memcpy(json, "[[0", n);
        memset(json + n, ' ', i);
        n += i;
        memcpy(json + n, "],7]", 4);
        n += 4;
        memset(json + n, ' ', 40);
        n += 40;
        json[n] = '\0';
        each_mode(m) {
            sr_reader r;
            yyjson_sr *sr = &r.sr;
            rd_start(&r, *m, json);
            yy_assert(yyjson_sr_arr_begin(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_skip_val(sr));
            yy_assert(yyjson_sr_arr_next(sr));
            yy_assert(yyjson_sr_read_uint(sr) == 7);
            yy_assert(yyjson_sr_arr_end(sr));
            yy_assert(yyjson_sr_finish(sr));
            rd_close(&r);
        }
    }
}

// Skipping does not use stack memory or enforce max_depth.
static void test_sr_skip_deep(void) {
    enum { depth = 100000 };
    char *json = (char *)malloc(depth * 2 + 8);
    usize len = depth * 2;
    yy_assert(json != NULL);
    memset(json, '[', depth);
    memset(json + depth, ']', depth);
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yy_assert(rd_open(&r, *m, json, len, &(yyjson_sr_opts){ 0, 1, 0, 0 },
                          NULL));
        yy_assert(yyjson_sr_skip_val(sr));
        yy_assert(yyjson_sr_finish(sr));
        yy_assert(yyjson_sr_get_pos(sr) == len);
        rd_close(&r);
    }
    // resume skip_depth across the 32-bit boundary without a multi-GB input
    {
        sr_reader r;
        rd_start(&r, src_modes[0], "[[");
        yy_assert(!yyjson_impl_sr_skip_ctn_win(&r.sr, r.sr.cur, UINT32_MAX));
        yy_assert(r.sr.skip_depth == (u64)UINT32_MAX + 2);
        rd_close(&r);
    }
    free(json);
}



/*==============================================================================
 * MARK: - Error
 *============================================================================*/

static void test_sr_errors(void) {
    const struct { const char *json; yyjson_read_code code; } cases[] = {
        // unexpected end of input
        { "", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "   ", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "[", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "[1", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "[1,", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "[1,2", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "[[1]", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{\"a\"", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{\"a\":", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{\"a\":1", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{\"a\":1,", YYJSON_READ_ERROR_UNEXPECTED_END },
        { "{\"a\":[1,{\"b\":2}", YYJSON_READ_ERROR_UNEXPECTED_END },
        // unexpected character
        { "x", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { ",", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { ":", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "'a'", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[,1]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[1,]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[1,,2]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[1 2]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[1}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{,}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{1:2}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{a:1}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{'a':1}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\"}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\" 1}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1,}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1,,}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":1 \"b\":2}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "{\"a\":[}", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[+1]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[.5]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[NaN]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[Infinity]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "[/*c*/1]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        { "\xef\xbb\xbf[]", YYJSON_READ_ERROR_UNEXPECTED_CHARACTER },
        // invalid numbers
        { "[01]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[-01]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[00]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1.]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[-]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[--1]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1e]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1e+]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[0x10]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1//c\n]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1.5.5]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[123abc]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[1e999]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[-1e999]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "[-Infinity]", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "-", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "1.", YYJSON_READ_ERROR_INVALID_NUMBER },
        { "123abc", YYJSON_READ_ERROR_INVALID_NUMBER },
        // invalid literals
        { "[tru]", YYJSON_READ_ERROR_LITERAL },
        { "[fals]", YYJSON_READ_ERROR_LITERAL },
        { "[nul]", YYJSON_READ_ERROR_LITERAL },
        { "[nan]", YYJSON_READ_ERROR_LITERAL },
        { "[truex]", YYJSON_READ_ERROR_LITERAL },
        { "[falsee]", YYJSON_READ_ERROR_LITERAL },
        { "[nulll]", YYJSON_READ_ERROR_LITERAL },
        { "[tRue]", YYJSON_READ_ERROR_LITERAL },
        { "tru", YYJSON_READ_ERROR_LITERAL },
        { "nul", YYJSON_READ_ERROR_LITERAL },
        // trailing content after document
        { "1 2", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "\"a\" 1", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "[] x", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "{}{", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "[1]]", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "[1],", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
        { "null null", YYJSON_READ_ERROR_UNEXPECTED_CONTENT },
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        check_bad(cases[i].json, cases[i].code);
        check_bad_flg(cases[i].json, SR_IGNORED_FLAGS, cases[i].code);
    }
}

// Missing values inside containers fail immediately in next/find/obj_read,
// even if the caller never reads the value.
static void test_sr_missing_val(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv key;

        rd_start(&r, *m, "[1,}");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(!yyjson_sr_arr_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_arr_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "[,]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_arr_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_arr_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "[1, , 2]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(!yyjson_sr_arr_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_arr_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "[}]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_arr_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        rd_start(&r, *m, "{\"a\":}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_next(sr, &key));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_obj_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "{\"a\":,\"b\":1}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_next(sr, &key));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_obj_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "{\"a\": }");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_find(sr, "a"));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(!yyjson_sr_obj_end(sr));
        yy_assert(!yyjson_sr_finish(sr));
        rd_close(&r);

        rd_start(&r, *m, "{\"a\":}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 0);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        // invalid value lead bytes fail immediately in next/skip/raw/finish
        rd_start(&r, *m, "xyz");
        yy_assert(!yyjson_sr_finish(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        rd_start(&r, *m, "@");
        yy_assert(!yyjson_sr_skip_val(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        rd_start(&r, *m, "+1");
        yy_assert(yyjson_sr_read_raw(sr).ptr == NULL);
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        rd_start(&r, *m, "[xyz]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_arr_next(sr));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);

        rd_start(&r, *m, "{\"a\":xyz}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_next(sr, &key));
        expect_err(sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        rd_close(&r);
    }
}

// Errors are sticky: subsequent calls fail without changing the first error.
static void test_sr_sticky(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_read_err err1, err2;
        yyjson_sv key;
        u64 pos;

        rd_start(&r, *m, "[1,x]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_read_uint(sr) == 1);
        yy_assert(!yyjson_sr_arr_next(sr));
        yy_assert(yyjson_sr_get_err(sr, &err1) ==
                  YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        pos = yyjson_sr_get_pos(sr);
        yy_assert(pos == err1.pos && pos == 3);
        expect_dead(sr);
        yy_assert(yyjson_sr_get_err(sr, &err2) == err1.code);
        yy_assert(err2.msg == err1.msg && err2.pos == err1.pos);
        yy_assert(yyjson_sr_get_pos(sr) == pos);
        yy_assert(yyjson_sr_has_err(sr));
        rd_close(&r);

        // status queries do not invalidate a view
        rd_start(&r, *m, "{\"key\":\"value\"}");
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(yyjson_sr_obj_next(sr, &key));
        (void)yyjson_sr_has_err(sr);
        (void)yyjson_sr_get_err(sr, &err1);
        (void)yyjson_sr_get_pos(sr);
        (void)yyjson_sr_get_depth(sr);
        yy_assert(yyjson_sv_equals(key, yyjson_sv_make("key", 3)));
        yy_assert(!yyjson_sv_equals(key, yyjson_sv_make("keys", 4)));
        yy_assert(!yyjson_sv_equals(yyjson_sv_make("", 0),
                                    yyjson_sv_make(NULL, 0)));
        yy_assert(yyjson_sv_equals(yyjson_sv_make("a\0b", 3),
                                   yyjson_sv_make("a\0b", 3)));
        yy_assert(!yyjson_sv_equals(yyjson_sv_make("a\0b", 3),
                                    yyjson_sv_make("a\0c", 3)));
        expect_str(sr, "value");
        rd_close(&r);

        // an unclosed container cannot be finished, or go to a next document
        rd_start(&r, *m, "[1]");
        yy_assert(yyjson_sr_arr_begin(sr));
        yy_assert(!yyjson_sr_finish(sr));
        expect_err(sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
        rd_close(&r);
    }
}

// The input source for the I/O errors: gives `cut` bytes in steps of 5, then
// EOF, or a read error.
typedef struct {
    const char *dat;
    usize cut, pos;
    bool fail;
} sr_io;

static usize io_read(void *ctx, void *dst, usize cap) {
    sr_io *io = (sr_io *)ctx;
    usize n = io->cut - io->pos;
    if (!n) return io->fail ? (usize)-1 : 0;
    if (n > 5) n = 5;
    if (n > cap) n = cap;
    memcpy(dst, io->dat + io->pos, n);
    io->pos += n;
    return n;
}

static usize io_overreport(void *ctx, void *dst, usize cap) {
    (void)ctx;
    (void)dst;
    return cap + 1;
}

static void test_sr_io(void) {
    static const char json[] = "{\"a\":[1,\"two\",{\"b\":null}],\"c\":true}";
    static const char dump[] = "{\"a\":[1,\"two\",{\"b\":null}],\"c\":true}";
    usize len = sizeof(json) - 1, cut, fail;
    {
        yyjson_sr sr;
        yy_assert(yyjson_sr_init_cb(&sr, io_overreport, NULL, NULL, NULL));
        yy_assert(!yyjson_sr_finish(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_STREAMING_IO);
        yyjson_sr_free(&sr);
    }
    // STREAMING_IO reports the stream offset reached before the failed read
    {
        static const char *data[] = {
            "tr", "false", "\"xy\\u00", "1.23", "      \"x\\n\\u00"
        };
        usize i, win, op;
        for (win = 1; win <= 8; win++) {
            yyjson_sr_opts opts = { 0, 0, 0, win };
            for (i = 0; i < yy_nelems(data); i++) {
                for (op = 0; op < 3; op++) {
                    sr_io io = { data[i], strlen(data[i]), 0, true };
                    yyjson_sr sr;
                    yyjson_read_err err;
                    yy_assert(yyjson_sr_init_cb(&sr, io_read, &io,
                                                &opts, NULL));
                    if (op == 0) (void)yyjson_sr_read_scalar(&sr);
                    if (op == 1) (void)yyjson_sr_skip_val(&sr);
                    if (op == 2) (void)yyjson_sr_read_raw(&sr);
                    yy_assert(yyjson_sr_get_err(&sr, &err) ==
                              YYJSON_READ_ERROR_STREAMING_IO);
                    yy_assert(err.pos == io.cut &&
                              yyjson_sr_get_pos(&sr) == io.cut);
                    yyjson_sr_free(&sr);
                }
            }
        }
    }
    // an error before the first document is not the end of input
    {
        yyjson_sr sr;
        sr_io io = { " \n", 2, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, NULL, NULL));
        yy_assert(!yyjson_sr_doc_next(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_STREAMING_IO);
        yy_assert(!yyjson_sr_finish(&sr));
        yyjson_sr_free(&sr);
    }
    // a bad literal, bad escape, or oversized literal needs no more input
    {
        yyjson_sr sr;
        yyjson_sr_opts opts;
        sr_io io = { "tx", 2, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, NULL, NULL));
        yy_assert(!yyjson_sr_read_bool(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_LITERAL);
        yyjson_sr_free(&sr);
        io = (sr_io){ "1", 1, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, NULL, NULL));
        yy_assert(!yyjson_sr_read_null(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yyjson_sr_free(&sr);
        {
            static const char *bad_esc[] = {
                "[\"\\ud800\"]", "[\"\\uZ\"]", "[\"\\u00\"]",
                "[\"\\ud800\\uZ\"]",
            };
            usize i;
            for (i = 0; i < yy_nelems(bad_esc); i++) {
                io = (sr_io){ bad_esc[i], strlen(bad_esc[i]), 0, true };
                yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, NULL, NULL));
                yy_assert(yyjson_sr_arr_begin(&sr));
                yy_assert(yyjson_sr_arr_next(&sr));
                yy_assert(!yyjson_sr_read_str(&sr).ptr);
                expect_err(&sr, YYJSON_READ_ERROR_INVALID_STRING);
                yy_assert(yyjson_sr_get_pos(&sr) == 2);
                yyjson_sr_free(&sr);
            }
        }
        opts = (yyjson_sr_opts){ 0, 0, 3, 0 };
        io = (sr_io){ "true", 4, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, &opts, NULL));
        yy_assert(!yyjson_sr_read_bool(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_VALUE_LENGTH);
        yyjson_sr_free(&sr);
        io = (sr_io){ "null", 4, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, &opts, NULL));
        yy_assert(!yyjson_sr_read_null(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_VALUE_LENGTH);
        yyjson_sr_free(&sr);
        opts.max_val_len = 4;
        io = (sr_io){ "false", 5, 0, true };
        yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, &opts, NULL));
        yy_assert(!yyjson_sr_read_bool(&sr));
        expect_err(&sr, YYJSON_READ_ERROR_VALUE_LENGTH);
        yyjson_sr_free(&sr);
    }
    if (!SR_DEPTH_OK(3)) return;
    for (cut = 0; cut <= len; cut++) {
        for (fail = 0; fail < 2; fail++) {
            yyjson_sr sr = {0};
            test_sink out = {0};
            yyjson_read_code code;
            sr_io io = { json, cut, 0, fail != 0 };
            yy_assert(yyjson_sr_init_cb(&sr, io_read, &io, NULL, NULL));
            if (dump_doc(&sr, &out)) {
                yy_assert(cut == len && !strcmp(out.dat, dump));
                expect_ok(&sr);
            } else {
                code = yyjson_sr_get_err(&sr, NULL);
                if (fail) {
                    yy_assert(code == YYJSON_READ_ERROR_STREAMING_IO);
                } else {
                    // the end is in a string, or a literal that is cut short
                    yy_assert(code == YYJSON_READ_ERROR_UNEXPECTED_END ||
                              code == YYJSON_READ_ERROR_LITERAL);
                    yy_assert(cut < len);
                }
                expect_dead(&sr);
            }
            yyjson_sr_free(&sr);
            sink_free(&out);
        }
    }
}



/*==============================================================================
 * MARK: - Limit
 *============================================================================*/

// Enters `depth` arrays, one in the other, then leaves them.
static bool nest_arr(yyjson_sr *sr, usize depth) {
    usize i;
    for (i = 0; i < depth; i++) {
        if (i && !yyjson_sr_arr_next(sr)) return false;
        if (!yyjson_sr_arr_begin(sr)) return false;
    }
    for (i = 0; i < depth; i++) {
        if (!yyjson_sr_arr_end(sr)) return false;
    }
    return true;
}

// The same with objects, `{"a":{"a":...}}`.
static bool nest_obj(yyjson_sr *sr, usize depth) {
    yyjson_sv key;
    usize i;
    for (i = 0; i < depth; i++) {
        if (i && !yyjson_sr_obj_next(sr, &key)) return false;
        if (!yyjson_sr_obj_begin(sr)) return false;
    }
    for (i = 0; i < depth; i++) {
        if (!yyjson_sr_obj_end(sr)) return false;
    }
    return true;
}

// Makes `depth` nested arrays, or objects `{"a":{"a":..{}}}` with an empty
// innermost one.
static usize nest_make(char *buf, bool obj, usize depth) {
    usize len = 0, i;
    for (i = 0; i < depth; i++) {
        if (obj && i + 1 < depth) {
            memcpy(buf + len, "{\"a\":", 5);
            len += 5;
        } else {
            buf[len++] = obj ? '{' : '[';
        }
    }
    for (i = 0; i < depth; i++) buf[len++] = obj ? '}' : ']';
    return len;
}

static void test_sr_max_depth(void) {
    usize obj, lim, depth;
    for (obj = 0; obj < 2; obj++) {
        for (lim = 1; lim <= 4; lim++) {
            usize eff = lim;
#if YYJSON_READER_DEPTH_LIMIT
            if (eff > (usize)YYJSON_READER_DEPTH_LIMIT) {
                eff = (usize)YYJSON_READER_DEPTH_LIMIT;
            }
#endif
            for (depth = 1; depth <= 6; depth++) {
                char json[64];
                usize len = nest_make(json, obj != 0, depth);
                each_mode(m) {
                    sr_reader r;
                    yyjson_sr *sr = &r.sr;
                    bool ok;
                    yy_assert(rd_open(&r, *m, json, len,
                              &(yyjson_sr_opts){ 0, lim, 0, 0 }, NULL));
                    ok = obj ? nest_obj(sr, depth) : nest_arr(sr, depth);
                    if (depth <= eff) {
                        yy_assert(ok && yyjson_sr_finish(sr));
                        expect_ok(sr);
                    } else {
                        yy_assert(!ok);
                        expect_err(sr, YYJSON_READ_ERROR_DEPTH);
                        yy_assert(yyjson_sr_get_depth(sr) == eff);
                    }
                    rd_close(&r);
                }
            }
        }
    }
}

static void test_sr_options(void) {
    yyjson_sr sr;
    yyjson_sr_opts opts = {0};
    char json[] = "[0]";
    yy_assert(yyjson_sr_init_mem(&sr, json, sizeof(json) - 1, &opts, NULL));
    yy_assert(sr.max_val_len == SIZE_MAX && sr.win_size == 16384);
    yy_assert(sr.max_depth == (YYJSON_READER_DEPTH_LIMIT ?
                               YYJSON_READER_DEPTH_LIMIT : SIZE_MAX));
    yy_assert(yyjson_sr_arr_begin(&sr) && yyjson_sr_arr_end(&sr));
    yy_assert(yyjson_sr_finish(&sr));
    yyjson_sr_free(&sr);

    opts.max_depth = SIZE_MAX;
    opts.max_val_len = SIZE_MAX;
    yy_assert(yyjson_sr_init_mem(&sr, json, sizeof(json) - 1, &opts, NULL));
    yy_assert(sr.max_depth == (YYJSON_READER_DEPTH_LIMIT ?
                               YYJSON_READER_DEPTH_LIMIT : SIZE_MAX));
    yyjson_sr_free(&sr);
#if YYJSON_READER_DEPTH_LIMIT
    opts.max_depth = (usize)YYJSON_READER_DEPTH_LIMIT + 1;
    yy_assert(yyjson_sr_init_mem(&sr, json, sizeof(json) - 1, &opts, NULL));
    yy_assert(sr.max_depth == (usize)YYJSON_READER_DEPTH_LIMIT);
    yyjson_sr_free(&sr);
#endif
    opts.max_depth = 0;
    opts.win_size = SIZE_MAX;
    yy_assert(!yyjson_sr_init_mem(&sr, json, sizeof(json) - 1, &opts, NULL));
    expect_err(&sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    yyjson_sr_free(&sr);

#if !YYJSON_READER_DEPTH_LIMIT || YYJSON_READER_DEPTH_LIMIT >= 5000
    // default and SIZE_MAX allow deep input as far as memory permits
    {
        enum { depth = 5000 };
        char *deep = (char *)malloc(depth * 2);
        usize i;
        yy_assert(deep != NULL);
        yy_assert(nest_make(deep, false, depth) == depth * 2);
        for (i = 0; i < 2; i++) {
            each_mode(m) {
                sr_reader r;
                opts = (yyjson_sr_opts){ 0, i ? SIZE_MAX : 0, 0, 0 };
                yy_assert(rd_open(&r, *m, deep, depth * 2, &opts, NULL));
                yy_assert(nest_arr(&r.sr, depth));
                yy_assert(yyjson_sr_finish(&r.sr));
                rd_close(&r);
            }
        }
        free(deep);
    }
#endif
}

// A value read, or looked at by a search, must not be longer than the limit.
typedef struct {
    const char *json;
    usize len; // limit that just fits
    int kind;
} len_case;

static bool len_read(yyjson_sr *sr, int kind) {
    switch (kind) {
    case 0: return yyjson_sr_read_str(sr).ptr != NULL;
    case 1: yyjson_sr_read_uint(sr); break;
    case 2: yyjson_sr_read_sint(sr); break;
    case 3: yyjson_sr_read_real(sr); break;
    case 4: yyjson_sr_read_num(sr); break;
    case 5: yyjson_sr_read_bool(sr); break;
    case 6: yyjson_sr_read_null(sr); break;
    case 7: return yyjson_sr_read_raw(sr).ptr != NULL;
    default: yyjson_sr_read_scalar(sr); break;
    }
    return !yyjson_sr_has_err(sr);
}

static void test_sr_max_val_len(void) {
    static const len_case cases[] = {
        { "\"abcde\"", 5, 0 },
        { "\"a\\u0000\\uD83D\\uDE00\"", 6, 0 },     // decoded size
        { "\"\\u0061b\"", 2, 0 },
        { "12345", 5, 1 },
        { "-12345", 6, 2 },
        { "0.50", 4, 3 },
        { "12345", 5, 4 },
        { "true", 4, 5 },
        { "false", 5, 5 },
        { "null", 4, 6 },
        { "\"\\u0061\"", 8, 7 },                    // source size
        { "[1, [2]]", 8, 7 },
        { "\"abcde\"", 5, 8 },
        { "12345", 5, 8 },
    };
    usize i, delta, lead;
    for (i = 0; i < yy_nelems(cases); i++) {
        for (delta = 0; delta < 3; delta++) {
            for (lead = 0; lead < 2; lead++) {
                char json[64];
                snprintf(json, sizeof(json), "%s%s ", lead ? "  \n " : "",
                         cases[i].json);
                each_mode(m) {
                    sr_reader r;
                    yyjson_sr *sr = &r.sr;
                    // test max_val_len boundary
                    usize lim = cases[i].len + delta - 1;
                    rd_start_opts(&r, *m, json, &(yyjson_sr_opts){ 0, 0, lim, 0 });
                    if (delta == 0) {
                        yy_assert(!len_read(sr, cases[i].kind));
                        expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
                        yy_assert(yyjson_sr_get_pos(sr) == (lead ? 4 : 0));
                    } else {
                        yy_assert(len_read(sr, cases[i].kind));
                        yy_assert(yyjson_sr_finish(sr));
                    }
                    rd_close(&r);
                }
            }
        }
    }
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sr_opts opts = { 0, 0, 3, 0 };
        // the length limit is checked before conversion
        rd_start_opts(&r, *m, "[1e999]", &opts);
        yy_assert(yyjson_sr_arr_begin(sr) && yyjson_sr_arr_next(sr));
        yyjson_sr_read_num(sr);
        expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
        yy_assert(yyjson_sr_get_pos(sr) == 1);
        rd_close(&r);
        opts.max_val_len = 5;
        rd_start_opts(&r, *m, "1e999", &opts);
        yyjson_sr_read_num(sr);
        expect_err(sr, YYJSON_READ_ERROR_INVALID_NUMBER);
        rd_close(&r);
        // the next document does not count
        opts.flg = YYJSON_READ_NUMBER_AS_RAW;
        opts.max_val_len = 1;
        rd_start_opts(&r, *m, "1 2", &opts);
        for (i = 0; i < 2; i++) {
            yyjson_val num;
            yy_assert(yyjson_sr_doc_next(sr));
            num = yyjson_sr_read_num(sr);
            yy_assert(yyjson_is_raw(&num) && yyjson_get_len(&num) == 1);
        }
        yy_assert(yyjson_sr_finish(sr));
        rd_close(&r);
    }
}

// Test max_val_len on inspected keys and skipped values.
static void test_sr_max_val_len_obj(void) {
    each_mode(m) {
        sr_reader r;
        yyjson_sr *sr = &r.sr;
        yyjson_sv key;
        usize lim;

        // numbers and keys that a required-member read passes
        for (lim = 3; lim <= 5; lim++) {
            rd_start_opts(&r, *m, "{\"abcd\":1,\"a\":12345}",
                      &(yyjson_sr_opts){ 0, 0, lim, 0 });
            yy_assert(yyjson_sr_obj_begin(sr));
            if (lim == 5) {
                yy_assert(yyjson_sr_obj_read_uint(sr, "a") == 12345);
                yy_assert(yyjson_sr_obj_end(sr));
            } else {
                yy_assert(!yyjson_sr_obj_read_uint(sr, "a"));
                expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
                yy_assert(yyjson_sr_get_pos(sr) == (lim == 3 ? 1 : 14));
            }
            rd_close(&r);
        }

        // a long key, passed by a search, or read
        rd_start_opts(&r, *m, "{\"longkey\":0,\"b\":1}",
                  &(yyjson_sr_opts){ 0, 0, 3, 0 });
        yy_assert(yyjson_sr_obj_begin(sr));
        yy_assert(!yyjson_sr_obj_find(sr, "b"));
        expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
        rd_close(&r);
        for (lim = 6; lim <= 7; lim++) {
            rd_start_opts(&r, *m, "{\"longkey\":0,\"b\":1}",
                      &(yyjson_sr_opts){ 0, 0, lim, 0 });
            yy_assert(yyjson_sr_obj_begin(sr));
            if (lim == 7) {
                expect_key(sr, "longkey");
                yy_assert(yyjson_sr_read_uint(sr) == 0);
                expect_key(sr, "b");
            } else {
                yy_assert(!yyjson_sr_obj_next(sr, &key));
                expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
            }
            rd_close(&r);
        }

        // a decoded key, and a skipped value of any size or depth
        for (lim = 4; lim <= 5; lim++) {
            rd_start_opts(&r, *m, "{\"a\":[[[\"oversized\"]]],\"\\u0062\":12345}",
                      &(yyjson_sr_opts){ 0, 1, lim, 0 });
            yy_assert(yyjson_sr_obj_begin(sr));
            if (lim == 5) {
                yy_assert(yyjson_sr_obj_read_uint(sr, "b") == 12345);
                yy_assert(yyjson_sr_obj_end(sr) && yyjson_sr_finish(sr));
            } else {
                yy_assert(!yyjson_sr_obj_read_uint(sr, "b"));
                expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
            }
            rd_close(&r);
        }
    }
}

// Length limit also applies to values much longer than the window.
static void test_sr_max_val_len_long(void) {
    enum { n = 4096 };
    char json[n * 6 + 16];
    usize kind, i;
    for (kind = 0; kind < 3; kind++) {
        usize len = 0, vlen = n, bound;
        if (kind != 2) {
            json[len++] = '"';
            for (i = 0; i < n; i++) {
                memcpy(json + len, "\\u0061", 6);
                len += 6;
            }
            json[len++] = '"';
            if (kind == 1) vlen = len; // raw is counted in source bytes
        } else {
            json[len++] = '0';
            json[len++] = '.';
            memset(json + len, '1', n - 2);
            len = n;
        }
        json[len++] = ' ';
        for (bound = 0; bound < 2; bound++) {
            each_mode(m) {
                sr_reader r;
                yyjson_sr *sr = &r.sr;
                yy_assert(rd_open(&r, *m, json, len,
                          &(yyjson_sr_opts){ 0, 0, vlen - 1 + bound, 0 }, NULL));
                if (kind == 0) yyjson_sr_read_str(sr);
                else if (kind == 1) yyjson_sr_read_raw(sr);
                else yyjson_sr_read_num(sr);
                if (bound) {
                    yy_assert(yyjson_sr_finish(sr));
                } else {
                    expect_err(sr, YYJSON_READ_ERROR_VALUE_LENGTH);
                    yy_assert(yyjson_sr_get_pos(sr) == 0);
                }
                rd_close(&r);
            }
        }
    }
}

// The input source that records the largest read it was asked for.
typedef struct {
    const char *dat;
    usize len, pos, max_cap, calls;
} sr_win;

static usize win_read(void *ctx, void *dst, usize cap) {
    sr_win *w = (sr_win *)ctx;
    usize n = w->len - w->pos;
    w->calls++;
    if (cap > w->max_cap) w->max_cap = cap;
    if (n > cap) n = cap;
    memcpy(dst, w->dat + w->pos, n);
    w->pos += n;
    return n;
}

// Reads an array of count numbers 0..count-1, and checks their sum.
static void win_check(yyjson_sr *sr, usize count) {
    u64 sum = 0, i;
    yy_assert(yyjson_sr_arr_begin(sr));
    while (yyjson_sr_arr_next(sr)) sum += yyjson_sr_read_uint(sr);
    yy_assert(yyjson_sr_arr_end(sr));
    yy_assert(yyjson_sr_finish(sr));
    for (i = 0; i < count; i++) sum -= i;
    yy_assert(sum == 0);
}

static void test_sr_win_size(void) {
    static const usize wins[] = { 1, 7, 100, 4096, 70000, 300000 };
    enum { count = 30000 };
    char *json = (char *)malloc(count * 8 + YYJSON_PADDING_SIZE);
    char *copy, pool[65536];
    usize len = 0, i, w;
    yyjson_alc alc;
    yyjson_sr sr = {0};
    sr_win feed;

    yy_assert(json != NULL);
    json[len++] = '[';
    for (i = 0; i < count; i++) {
        len += (usize)snprintf(json + len, 16, i ? ",%u" : "%u", (unsigned)i);
    }
    json[len++] = ']';
    memset(json + len, 0, YYJSON_PADDING_SIZE);

    for (w = 0; w < yy_nelems(wins); w++) {
        // check the maximum read size
        feed = (sr_win){ json, len, 0, 0, 0 };
        yy_assert(yyjson_sr_init_cb(&sr, win_read, &feed,
                  &(yyjson_sr_opts){ 0, 0, 0, wins[w] }, NULL));
        win_check(&sr, count);
        yy_assert(feed.max_cap == wins[w]);
        yyjson_sr_free(&sr);

        // memory input is copied in the same steps
        yy_assert(yyjson_sr_init_mem(&sr, json, len,
                  &(yyjson_sr_opts){ 0, 0, 0, wins[w] }, NULL));
        win_check(&sr, count);
        yyjson_sr_free(&sr);

        // a pool does not grow, so the window is only an upper bound
        feed = (sr_win){ json, len, 0, 0, 0 };
        yy_assert(yyjson_alc_pool_init(&alc, pool, sizeof(pool)));
        yy_assert(yyjson_sr_init_cb(&sr, win_read, &feed,
                  &(yyjson_sr_opts){ 0, 0, 0, wins[w] }, &alc));
        win_check(&sr, count);
        yy_assert(feed.max_cap <= wins[w] && feed.max_cap <= sizeof(pool));
        yyjson_sr_free(&sr);
    }

    // a value longer than the window is read in several steps
    feed = (sr_win){
        "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"", 42, 0, 0, 0
    };
    yy_assert(yyjson_sr_init_cb(&sr, win_read, &feed,
              &(yyjson_sr_opts){ 0, 0, 0, 7 }, NULL));
    expect_strn(&sr, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 40);
    yy_assert(feed.max_cap == 7);
    yy_assert(yyjson_sr_finish(&sr));
    yyjson_sr_free(&sr);

    // in-situ input has no reads, the window is accepted and ignored
    copy = dup_pad(json, len, YYJSON_PADDING_SIZE);
    yy_assert(yyjson_sr_init_mem(&sr, copy, len,
              &(yyjson_sr_opts){ YYJSON_READ_INSITU, 0, 0, 5 }, NULL));
    win_check(&sr, count);
    yyjson_sr_free(&sr);
    free(copy);

    // requested window is allocated once at init
    {
        test_alc ctx;
        yyjson_sr_opts opts = {0};
        opts.win_size = (usize)1 << 20;
        test_alc_init(&alc, &ctx, NULL, 1, SIZE_MAX);
        feed = (sr_win){ json, len, 0, 0, 0 };
        yy_assert(yyjson_sr_init_cb(&sr, win_read, &feed, &opts, &alc));
        yy_assert(ctx.calls == 1);
        win_check(&sr, count);
        yyjson_sr_free(&sr);
        test_alc_init(&alc, &ctx, NULL, 1, 1024);
        yy_assert(!yyjson_sr_init_cb(&sr, win_read, &feed, &opts, &alc));
        expect_err(&sr, YYJSON_READ_ERROR_MEMORY_ALLOCATION);
        yyjson_sr_free(&sr);

        // small memory input does not allocate a full default window
        test_alc_init(&alc, &ctx, NULL, 1, 1024);
        yy_assert(yyjson_sr_init_mem(&sr, (char *)"[1,2]", 5, NULL, &alc));
        yy_assert(ctx.calls == 1);
        yy_assert(yyjson_sr_arr_begin(&sr));
        yy_assert(yyjson_sr_arr_next(&sr) && yyjson_sr_read_uint(&sr) == 1);
        yy_assert(yyjson_sr_arr_next(&sr) && yyjson_sr_read_uint(&sr) == 2);
        yy_assert(yyjson_sr_arr_end(&sr) && yyjson_sr_finish(&sr));
        yyjson_sr_free(&sr);
    }

#if !YYJSON_READER_DEPTH_LIMIT
    // deep nesting grows the buffer instead of starving callback reads
    {
        enum { win = 512, depth = win + YYJSON_SR_POOL_SIZE_MIN - 2 };
        enum { pad = 4096 };
        yyjson_sr_opts opts = { 0, 0, 0, win };
        char deep[depth * 2 + pad + 1];
        memset(deep, '[', depth);
        memset(deep + depth, ' ', pad);
        deep[depth + pad] = '1';
        memset(deep + depth + pad + 1, ']', depth);
        feed = (sr_win){ deep, sizeof(deep), 0, 0, 0 };
        yy_assert(yyjson_sr_init_cb(&sr, win_read, &feed, &opts, NULL));
        for (i = 0; i < depth; i++) {
            yy_assert(yyjson_sr_arr_begin(&sr));
            yy_assert(yyjson_sr_arr_next(&sr));
        }
        yy_assert(yyjson_sr_read_uint(&sr) == 1);
        for (i = 0; i < depth; i++) {
            yy_assert(!yyjson_sr_arr_next(&sr));
            yy_assert(yyjson_sr_arr_end(&sr));
        }
        yy_assert(yyjson_sr_finish(&sr));
        yy_assert(feed.calls < 16);
        yyjson_sr_free(&sr);
    }
#endif
    free(json);
}



/*==============================================================================
 * MARK: - Pool
 *============================================================================*/

// Document walk record for comparing reads across modes.
typedef struct {
    u64 hash;       // of every key, string, and scalar
    usize count;    // values and keys
    usize max_len;  // longest string, key, or raw scalar
    usize max_depth;
} sr_walk;

static void walk_mix(sr_walk *w, const void *src, usize len) {
    const u8 *p = (const u8 *)src;
    while (len--) w->hash = (w->hash ^ *p++) * UINT64_C(1099511628211);
    w->hash = (w->hash ^ 0xFF) * UINT64_C(1099511628211);
}

static void walk_sv(sr_walk *w, yyjson_sv sv) {
    walk_mix(w, sv.ptr, sv.len);
    if (sv.len > w->max_len) w->max_len = sv.len;
    w->count++;
}

// Reads a whole document with no recursion, `raw` reads the scalars as raw.
// Returns false on a read error, `w` is still valid for what was read.
static bool walk_doc(yyjson_sr *sr, sr_walk *w, bool raw) {
    u8 *stack = NULL;
    usize depth = 0, cap = 0;
    bool ok = false;
    yyjson_sv sv;

    while (true) {
        // a value
        switch (yyjson_sr_peek_type(sr)) {
        case YYJSON_TYPE_ARR:
        case YYJSON_TYPE_OBJ: {
            bool obj = yyjson_sr_peek_type(sr) == YYJSON_TYPE_OBJ;
            if (!(obj ? yyjson_sr_obj_begin(sr) : yyjson_sr_arr_begin(sr))) {
                goto done;
            }
            if (depth == cap) {
                cap = cap ? cap * 2 : 64;
                stack = (u8 *)realloc(stack, cap);
                yy_assert(stack != NULL);
            }
            stack[depth++] = obj;
            if (depth > w->max_depth) w->max_depth = depth;
            w->count++;
            break;
        }
        case YYJSON_TYPE_STR:
            sv = yyjson_sr_read_str(sr);
            if (!sv.ptr) goto done;
            walk_sv(w, sv);
            break;
        default:
            if (raw) {
                sv = yyjson_sr_read_raw(sr);
                if (!sv.ptr) goto done;
                walk_sv(w, sv);
            } else {
                yyjson_val val = yyjson_sr_read_scalar(sr);
                u64 bits = 0;
                if (yyjson_sr_has_err(sr)) goto done;
                if (yyjson_is_real(&val)) {
                    f64 num = yyjson_get_real(&val);
                    memcpy(&bits, &num, sizeof(bits));
                } else if (yyjson_is_bool(&val)) {
                    bits = yyjson_get_bool(&val) ? 1 : 0;
                } else if (!yyjson_is_null(&val)) {
                    bits = yyjson_get_uint(&val);
                }
                walk_mix(w, &bits, sizeof(bits));
                w->count++;
            }
            break;
        }

        // the next value, closing the containers that are done
        while (true) {
            if (!depth) {
                ok = yyjson_sr_finish(sr);
                goto done;
            }
            if (stack[depth - 1]) {
                if (yyjson_sr_obj_next(sr, &sv)) {
                    walk_sv(w, sv);
                    break;
                }
                if (!yyjson_sr_obj_end(sr)) goto done;
            } else {
                if (yyjson_sr_arr_next(sr)) break;
                if (!yyjson_sr_arr_end(sr)) goto done;
            }
            depth--;
        }
    }
done:
    free(stack);
    return ok;
}

// Reads `json` with the largest value and depth it has, in a pool that has
// exactly the guaranteed size. The limits are set to the same values or not.
static void pool_check(const char *json, usize len, src_mode m, usize off,
                       bool limits, const sr_walk *ref) {
    sr_reader r;
    test_pool pool;
    sr_walk w = {0};
    usize val_len = ref->max_len ? ref->max_len : 1;
    yyjson_read_err err = {0};
    yyjson_sr_opts opts = {0};

    pool_init(&pool, YYJSON_SR_POOL_SIZE(val_len, ref->max_depth), off);
    if (limits) {
        opts.max_depth = ref->max_depth;
        opts.max_val_len = val_len;
    }
    yy_assert(rd_open(&r, m, json, len, &opts, &pool.alc));
    if (!walk_doc(&r.sr, &w, false)) {
        yyjson_sr_get_err(&r.sr, &err);
        yy_assertf(0, "pool read failed: %s, pos %zu, kind %d chunk %zu "
                   "off %zu limits %d", err.msg, (usize)err.pos, (int)m.kind,
                   m.chunk, off, (int)limits);
    }
    yy_assert(w.hash == ref->hash && w.count == ref->count);
    yy_assert(yyjson_sr_get_pos(&r.sr) == len);
    rd_close(&r);
    pool_free(&pool);
}

// The input sources used with the pools: the window is the largest read.
static const src_mode pool_modes[] = {
    { SRC_INSITU, 0 },
    { SRC_MEM, 0 },
    { SRC_CB, 0 },
    { SRC_CB, 1 },
    { SRC_CB, 7 },
    { SRC_CB, 17 },
    { SRC_CB, 4096 },
};

// Measures `json` with an ordinary read, then reads it in the exact pools.
// A raw read measures the length of numbers and literals too.
static void pool_sweep(const char *json, usize len, usize offs) {
    sr_walk ref = {0}, raw = {0};
    sr_reader r;
    usize off, i;

    if (!SR_DEPTH_OK(json_depth_n(json, len))) return;
    yy_assert(rd_open(&r, src_modes[1], json, len, NULL, NULL));
    yy_assert(walk_doc(&r.sr, &ref, false));
    rd_close(&r);
    yy_assert(rd_open(&r, src_modes[1], json, len, NULL, NULL));
    yy_assert(walk_doc(&r.sr, &raw, true));
    rd_close(&r);
    yy_assert(ref.count == raw.count && ref.max_depth == raw.max_depth);
    ref.max_len = raw.max_len;

    for (i = 0; i < yy_nelems(pool_modes); i++) {
        for (off = 0; off < offs; off++) {
            pool_check(json, len, pool_modes[i], off, false, &ref);
            pool_check(json, len, pool_modes[i], off, true, &ref);
        }
    }
}

// Sweep whitespace lengths between tokens across refill boundaries.
static void test_sr_pool_space(void) {
    static const char tpl[] =
        "{~\"k1\"~:~[~1~,~-0.5~,~\"s\\n\"~,~true~,~null~]~,~\"k2\"~:~{~"
        "\"x\"~:~\"\\u00e9\\ud83d\\ude00abcdefghij\"~}~}";
    char *json = (char *)malloc(sizeof(tpl) + 40 * 300);
    usize k, len, i;
    yy_assert(json != NULL);
    for (k = 0; k <= 300; k++) {
        for (len = 0, i = 0; tpl[i]; i++) {
            if (tpl[i] == '~') {
                memset(json + len, k & 1 ? '\n' : ' ', k);
                len += k;
            } else {
                json[len++] = tpl[i];
            }
        }
        pool_sweep(json, len, k % 7 ? 1 : 3);
    }
    free(json);
}

// One long token surrounded by varying whitespace alignments across the window.
static void test_sr_pool_token(void) {
    static const usize sizes[] = { 1, 40, 150 };
    usize kind, i, pre;
    for (kind = 0; kind < 6; kind++) {
        for (i = 0; i < yy_nelems(sizes); i++) {
            for (pre = 0; pre <= 320; pre += (pre < 40 ? 1 : 7)) {
                char *json = (char *)malloc(sizes[i] * 6 + pre * 2 + 40);
                usize len = 0, n;
                yy_assert(json != NULL);
                json[len++] = kind < 4 ? '[' : '{';
                memset(json + len, ' ', pre);
                len += pre;
                if (kind != 2 && kind != 3) json[len++] = '"';
                for (n = 0; n < sizes[i]; n++) {
                    switch (kind) {
                    case 0: json[len++] = 'a'; break;
                    case 1: memcpy(json + len, "\\u00e9", 6); len += 6; break;
                    case 2: json[len++] = n ? (char)('0' + n % 10) : '1'; break;
                    case 3: json[len++] = n ? (n == 1 ? '.' : '5') : '0'; break;
                    case 4: json[len++] = 'k'; break;
                    default: memcpy(json + len, "\\n", 2); len += 2; break;
                    }
                }
                if (kind != 2 && kind != 3) json[len++] = '"';
                if (kind >= 4) {
                    json[len++] = ':';
                    memset(json + len, ' ', pre / 3);
                    len += pre / 3;
                    json[len++] = '1';
                    json[len++] = '}';
                } else {
                    memset(json + len, ' ', pre / 3);
                    len += pre / 3;
                    json[len++] = ']';
                }
                pool_sweep(json, len, 1 + pre % 4);
                free(json);
            }
        }
    }
}

// Deep nesting with a long value in the middle, behind the spaces that move
// the opening brackets and the value over the end of the window.
static void test_sr_pool_deep(void) {
    static const usize depths[] = { 1, 255, 257, 1030 };
    static const usize vals[] = { 1, 100, 300 };
    usize d, v, pre;
    for (d = 0; d < yy_nelems(depths); d++) {
        if (!SR_DEPTH_OK(depths[d])) continue;
        for (v = 0; v < yy_nelems(vals); v++) {
            for (pre = 0; pre < 40; pre++) {
                usize depth = depths[d], vlen = vals[v];
                usize size = YYJSON_SR_POOL_SIZE(vlen, depth);
                usize gap = size - 20 + pre, len = 0;
                char *json = (char *)malloc(depth * 2 + vlen + gap * 2 + 8);
                yy_assert(json != NULL);
                memset(json, ' ', gap);
                len += gap;
                memset(json + len, '[', depth);
                len += depth;
                json[len++] = '"';
                memset(json + len, 'a', vlen);
                len += vlen;
                json[len++] = '"';
                memset(json + len, ' ', gap);
                len += gap;
                memset(json + len, ']', depth);
                len += depth;
                pool_sweep(json, len, 1);
                free(json);
            }
        }
    }
}

// A pool that is too small, or just the minimum: the read either works, or
// stops at the pool limit. Past the compile-time depth limit it stops for
// depth instead. No other error, and no write out of the pool.
static void test_sr_pool_limit(void) {
    static const char *toks[] = { "true", "false", "null", "12345", "\"abc\"" };
    usize t, depth, ok = 0, bad = 0;
    for (t = 0; t < yy_nelems(toks); t++) {
        for (depth = 0; depth < 400; depth += 3) {
            const char *tok = toks[t];
            usize tlen = strlen(tok), len = 0;
            char *json = (char *)malloc(depth * 2 + tlen);
            yy_assert(json != NULL);
            memset(json, '[', depth);
            len = depth;
            memcpy(json + len, tok, tlen);
            len += tlen;
            memset(json + len, ']', depth);
            len += depth;
            each_mode(m) {
                sr_reader r;
                test_pool pool;
                sr_walk w = {0};
                pool_init(&pool, YYJSON_SR_POOL_SIZE_MIN, ok % 16);
                yy_assert(rd_open(&r, *m, json, len, NULL, &pool.alc));
                if (walk_doc(&r.sr, &w, false)) {
                    ok++;
                    yy_assert(w.max_depth == depth);
                } else {
                    bad++;
                    expect_err(&r.sr, SR_DEPTH_OK(depth) ?
                               YYJSON_READ_ERROR_BUFFER_LIMIT :
                               YYJSON_READ_ERROR_DEPTH);
                }
                rd_close(&r);
                pool_free(&pool);
            }
            free(json);
        }
    }
    yy_assert(ok > 0 && bad > 0);
}

// A value too long for the pool is a pool limit error, unless it is in-situ.
static void test_sr_pool_small(void) {
    char *json = (char *)malloc(20000);
    usize len = 0;
    yy_assert(json != NULL);
    json[len++] = '"';
    memset(json + len, 'a', 15000);
    len += 15000;
    json[len++] = '"';
    each_mode(m) {
        sr_reader r;
        test_pool pool;
        pool_init(&pool, 4096, 0);
        yy_assert(rd_open(&r, *m, json, len, NULL, &pool.alc));
        if (m->kind == SRC_INSITU) { // the string stays in the input
            expect_strn(&r.sr, json + 1, 15000);
            yy_assert(yyjson_sr_finish(&r.sr));
        } else {
            yy_assert(yyjson_sr_read_str(&r.sr).ptr == NULL);
            expect_err(&r.sr, YYJSON_READ_ERROR_BUFFER_LIMIT);
        }
        rd_close(&r);
        pool_free(&pool);
    }
    free(json);
}



/*==============================================================================
 * MARK: - Allocator
 *============================================================================*/

// A deep or a long value makes one buffer that is not much larger than it
// needs: a byte per level, and the copied string. The buffer doubles.
static void test_sr_alloc_budget(void) {
    enum { depth = 20000, str = 40000 };
    usize i;

    for (i = 0; i < 3; i++) {
        // 0: only the depth, 1: and a string, 2: only the string
        usize n = i == 2 ? 0 : depth, s = i ? str : 0, len = n;
        char *json;
        if (!SR_DEPTH_OK(n)) continue;
        json = (char *)malloc(n * 2 + s + 8);
        yy_assert(json != NULL);
        memset(json, '[', n);
        json[len++] = '"';
        memset(json + len, 'x', s);
        len += s;
        json[len++] = '"';
        memset(json + len, ']', n);
        len += n;

        each_mode(m) {
            sr_reader r;
            test_alc ctx;
            yyjson_alc alc;
            sr_walk w = {0};
            usize budget = i ? 131072 : 65536;
            if (m->kind == SRC_CB) budget *= 2;
            test_alc_init(&alc, &ctx, NULL, SIZE_MAX, budget);
            yy_assert(rd_open(&r, *m, json, len, &(yyjson_sr_opts){ 0, n, 0, 0 }, &alc));
            yy_assertf(walk_doc(&r.sr, &w, false), "mode %d, case %d",
                       (int)(m - src_modes), (int)i);
            yy_assert(w.max_depth == n && w.max_len == s);
            rd_close(&r);
        }
        free(json);
    }
}

// Allocation failure at any point fails cleanly with MEMORY_ALLOCATION.
static void test_sr_alloc_fail(void) {
    enum { depth = 3000, str = 40000 };
    char *json;
    usize len = 0, left, fails = 0;
    sr_walk ref = {0};
    if (!SR_DEPTH_OK(depth)) return;
    json = (char *)malloc(depth * 2 + str + 8);
    yy_assert(json != NULL);
    memset(json, '[', depth);
    len = depth;
    json[len++] = '"';
    memset(json + len, 'b', str);
    len += str;
    json[len++] = '"';
    memset(json + len, ']', depth);
    len += depth;
    {
        sr_reader r;
        yy_assert(rd_open(&r, src_modes[1], json, len, NULL, NULL));
        yy_assert(walk_doc(&r.sr, &ref, false));
        rd_close(&r);
    }

    each_mode(m) {
        bool done = false;
        for (left = 0; !done; left++) {
            sr_reader r;
            test_alc ctx;
            yyjson_alc alc;
            sr_walk w = {0};
            test_alc_init(&alc, &ctx, NULL, left, SIZE_MAX);
            if (!rd_open(&r, *m, json, len, NULL, &alc)) {
                yy_assert(yyjson_sr_get_err(&r.sr, NULL) ==
                          YYJSON_READ_ERROR_MEMORY_ALLOCATION);
                fails++;
            } else if (!walk_doc(&r.sr, &w, false)) {
                yy_assert(yyjson_sr_get_err(&r.sr, NULL) ==
                          YYJSON_READ_ERROR_MEMORY_ALLOCATION);
                yy_assert(ctx.left == 0);
                fails++;
            } else {
                yy_assert(w.hash == ref.hash && w.count == ref.count);
                done = true;
            }
            rd_close(&r);
            yy_assert(left < 100);
        }
    }
    yy_assert(fails > 0);
    free(json);
}

// A pool wrapped in a custom allocator is treated as a growable allocator.
static void test_sr_alloc_wrapped(void) {
    enum { depth = 20000 };
    yyjson_alc pool, alc;
    test_alc ctx;
    char *mem, *json;
    sr_reader r;
    sr_walk w = {0};
    if (!SR_DEPTH_OK(depth)) return;
    mem = (char *)malloc(1 << 20);
    json = (char *)malloc(depth * 2);
    yy_assert(mem && json);
    yy_assert(yyjson_alc_pool_init(&pool, mem, 1 << 20));
    test_alc_init(&alc, &ctx, &pool, SIZE_MAX, SIZE_MAX);
    yy_assert(nest_make(json, false, depth) == depth * 2);
    yy_assert(rd_open(&r, src_modes[1], json, depth * 2,
              &(yyjson_sr_opts){ 0, depth, 0, 0 }, &alc));
    yy_assert(walk_doc(&r.sr, &w, false) && w.max_depth == depth);
    yy_assert(ctx.calls > 1);
    rd_close(&r);
    free(json);
    free(mem);
}



/*==============================================================================
 * MARK: - File
 *============================================================================*/

static void test_sr_fp(void) {
#if !YYJSON_FREESTANDING && !YYJSON_DISABLE_FILE
    static const char json[] =
        "{\"a\":[1,\"two\",{\"b\":null}],\"c\":true,\"d\":0.5}";
    static const usize wins[] = { 0, 1, 7, 100 };
    const char *tmp_file_path = "__yyjson_test_sr__.json";
    yyjson_sr sr = {0};
    usize i;

    // NULL handle or FILE
    yy_assert(!yyjson_sr_init_fp(&sr, NULL, NULL, NULL));
    expect_err(&sr, YYJSON_READ_ERROR_INVALID_PARAMETER);
    yy_assert(!yyjson_sr_init_fp(NULL, stdin, NULL, NULL));

    // reads start at the current file position across all window sizes
    for (i = 0; i < yy_nelems(wins); i++) {
        usize pre;
        for (pre = 0; pre < 2; pre++) {
            const char *prefix = pre ? "xxx\n" : "";
            usize pre_len = strlen(prefix);
            FILE *fp = yy_file_open(tmp_file_path, "w+b");
            test_sink out = {0};
            yy_assert(fp != NULL);
            yy_assert(fwrite(prefix, 1, pre_len, fp) == pre_len);
            yy_assert(fwrite(json, 1, sizeof(json) - 1, fp) == sizeof(json) - 1);
            yy_assert(fseek(fp, (long)pre_len, SEEK_SET) == 0);
            yy_assert(yyjson_sr_init_fp(&sr, fp,
                      &(yyjson_sr_opts){ 0, 0, 0, wins[i] }, NULL));
            yy_assert(yyjson_sr_get_pos(&sr) == 0);
            yy_assert(yyjson_sr_obj_begin(&sr));
            yy_assert(yyjson_sr_obj_find(&sr, "a"));
            if (SR_DEPTH_OK(2)) {
                yy_assert(yyjson_sr_arr_begin(&sr));
                yy_assert(yyjson_sr_arr_end(&sr));
            } else {
                yy_assert(yyjson_sr_skip_val(&sr));
            }
            yy_assert(yyjson_sr_obj_find(&sr, "c"));
            yy_assert(yyjson_sr_read_bool(&sr));
            yy_assert(yyjson_sr_obj_find(&sr, "d"));
            yy_assert(yyjson_sr_read_real(&sr) == 0.5);
            yy_assert(yyjson_sr_obj_end(&sr));
            yy_assert(yyjson_sr_finish(&sr));
            yy_assert(yyjson_sr_get_pos(&sr) == sizeof(json) - 1);
            yyjson_sr_free(&sr);

            // seek back and dump the full document
            if (SR_DEPTH_OK(3)) {
                yy_assert(fseek(fp, (long)pre_len, SEEK_SET) == 0);
                yy_assert(yyjson_sr_init_fp(&sr, fp, NULL, NULL));
                yy_assert(dump_doc(&sr, &out));
                yy_assert(strstr(out.dat, "\"two\"") != NULL);
                sink_free(&out);
                yyjson_sr_free(&sr);
            }
            fclose(fp);
        }
    }
    yy_file_delete(tmp_file_path);
#endif
}



/*==============================================================================
 * MARK: - Entry
 *============================================================================*/

yy_test_case(test_json_sr) {
    test_sr_init();
    test_sr_reuse();
    test_sr_values();
    test_sr_numbers();
    test_sr_num_val();
    test_sr_literals();
    test_sr_raw();
    test_sr_strings();
    test_sr_str_edge();
    test_sr_str_bad();
    test_sr_surrogate();
    test_sr_utf8_bad();
    test_sr_flags();
    test_sr_flags_ignored();
    test_sr_utf8_allow();
    test_sr_peek();
    test_sr_find();
    test_sr_find_fast();
    test_sr_obj_read();
    test_sr_find_bad();
    test_sr_find_skip();
    test_sr_current();
    test_sr_empty();
    test_sr_misuse();
    test_sr_move_on();
    test_sr_pos();
    test_sr_depth();
    test_sr_docs();
    test_sr_skip();
    test_sr_skip_nul();
    test_sr_skip_blocks();
    test_sr_skip_deep();
    test_sr_errors();
    test_sr_missing_val();
    test_sr_sticky();
    test_sr_io();
    test_sr_max_depth();
    test_sr_options();
    test_sr_max_val_len();
    test_sr_max_val_len_obj();
    test_sr_max_val_len_long();
    test_sr_win_size();
    test_sr_pool_space();
    test_sr_pool_token();
    test_sr_pool_deep();
    test_sr_pool_limit();
    test_sr_pool_small();
    test_sr_alloc_budget();
    test_sr_alloc_fail();
    test_sr_alloc_wrapped();
    test_sr_fp();
}

#else
yy_test_case(test_json_sr) {}
#endif
