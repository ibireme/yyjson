// This file is used to test the streaming JSON reader and writer together.

#include "yyjson.h"
#include "yy_test_utils.h"

#if !YYJSON_DISABLE_STREAMING && !YYJSON_DISABLE_READER && !YYJSON_DISABLE_WRITER



/*==============================================================================
 * MARK: - Helper
 *============================================================================*/

// Growable byte buffer, also used as the write callback context.
typedef struct {
    char *dat;
    usize len;
    usize cap;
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
    if (len > s->max_chunk) s->max_chunk = len;
    sink_put(s, src, len);
    return true;
}

// Input modes: in-situ memory, copied memory, or callback with `chunk` bytes
// per read (0 for full read).
typedef enum { SRC_INSITU, SRC_MEM, SRC_CB } src_kind;

typedef struct {
    src_kind kind;
    usize chunk;
} src_mode;

static const src_mode src_modes[] = {
    { SRC_INSITU, 0 },
    { SRC_MEM, 0 },
    { SRC_CB, 0 },
    { SRC_CB, 1 },
    { SRC_CB, 7 },
};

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

static void rd_open(sr_reader *r, src_mode m, const char *json, usize len,
                    yyjson_read_flag flg) {
    yyjson_sr_opts opts = { flg, 0, 0, 0 };
    usize pad = m.kind == SRC_INSITU ? YYJSON_PADDING_SIZE : 0;
    memset(r, 0, sizeof(*r));
    r->dat = (char *)malloc(len + pad ? len + pad : 1);
    yy_assert(r->dat != NULL);
    if (len) memcpy(r->dat, json, len);
    if (pad) memset(r->dat + len, 0, pad);
    r->len = len;
    r->chunk = m.chunk;
    if (m.kind == SRC_CB) {
        yy_assert(yyjson_sr_init_cb(&r->sr, rd_read, r, &opts, NULL));
    } else {
        if (m.kind == SRC_INSITU) opts.flg |= YYJSON_READ_INSITU;
        yy_assert(yyjson_sr_init_mem(&r->sr, r->dat, len, &opts, NULL));
    }
}

static void rd_close(sr_reader *r) {
    yyjson_sr_free(&r->sr);
    free(r->dat);
}

// Output modes: memory buffer, or callback with window size `win` (0 for default).
typedef enum { DST_BUF, DST_DYN, DST_CB } dst_kind;

typedef struct {
    dst_kind kind;
    usize win;
} dst_mode;

static const dst_mode dst_modes[] = {
    { DST_BUF, 0 },
    { DST_DYN, 0 },
    { DST_DYN, 7 },
    { DST_CB, 0 },
    { DST_CB, 5 },
    { DST_CB, 16 },
};

// Writer with its output buffer or callback sink.
typedef struct {
    yyjson_sw sw;
    test_sink out;
    char *mem;
    dst_mode mode;
} sw_writer;

static void wr_open(sw_writer *w, dst_mode m, yyjson_write_flag flg, usize cap) {
    yyjson_sw_opts opts = { flg, 0, m.kind == DST_CB ? m.win : 0 };
    memset(w, 0, sizeof(*w));
    w->mode = m;
    if (m.kind == DST_BUF) {
        w->mem = (char *)malloc(cap);
        yy_assert(w->mem != NULL);
        yy_assert(yyjson_sw_init_buf(&w->sw, w->mem, cap, &opts));
    } else if (m.kind == DST_DYN) {
        yy_assert(yyjson_sw_init_dyn(&w->sw, m.win, &opts, NULL));
    } else {
        yy_assert(yyjson_sw_init_cb(&w->sw, sink_write, &w->out, &opts, NULL));
    }
}

static void wr_close(sw_writer *w) {
    yyjson_sw_free(&w->sw);
    sink_free(&w->out);
    free(w->mem);
}

// Returns the finished output buffer and length.
static const char *wr_text(sw_writer *w, usize *len) {
    if (w->mode.kind == DST_BUF || w->mode.kind == DST_DYN) {
        const char *dat = yyjson_sw_get_data(&w->sw, len);
        yy_assert(dat != NULL && *len == yyjson_sw_get_len(&w->sw));
        return dat;
    }
    yy_assert(w->out.len == yyjson_sw_get_len(&w->sw));
    *len = w->out.len;
    return w->out.dat ? w->out.dat : "";
}

// Copies one value from `sr` to `sw` iteratively. Returns false on any error.
static bool copy_val(yyjson_sr *sr, yyjson_sw *sw) {
    usize depth = yyjson_sr_get_depth(sr);
    yyjson_sv sv;
    yyjson_val val;

    for (;;) {
        yyjson_type type = yyjson_sr_peek_type(sr);
        if (type == YYJSON_TYPE_ARR) {
            if (!yyjson_sr_arr_begin(sr)) return false;
            if (!yyjson_sw_arr_begin(sw)) return false;
        } else if (type == YYJSON_TYPE_OBJ) {
            if (!yyjson_sr_obj_begin(sr)) return false;
            if (!yyjson_sw_obj_begin(sw)) return false;
        } else if (type == YYJSON_TYPE_STR) {
            sv = yyjson_sr_read_str(sr);
            if (!sv.ptr) return false;
            if (!yyjson_sw_write_strn(sw, sv.ptr, sv.len)) return false;
        } else if (type == YYJSON_TYPE_NUM) {
            val = yyjson_sr_read_num(sr);
            if (yyjson_sr_has_err(sr)) return false;
            if (!yyjson_sw_write_num(sw, &val)) return false;
        } else {
            val = yyjson_sr_read_scalar(sr);
            if (yyjson_sr_has_err(sr)) return false;
            if (!yyjson_sw_write_scalar(sw, &val)) return false;
        }

        while (yyjson_sr_get_depth(sr) > depth) {
            if (yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_OBJ) {
                if (yyjson_sr_obj_next(sr, &sv)) {
                    if (!yyjson_sw_write_keyn(sw, sv.ptr, sv.len)) return false;
                    break;
                }
                if (!yyjson_sr_obj_end(sr)) return false;
                if (!yyjson_sw_obj_end(sw)) return false;
            } else {
                if (yyjson_sr_arr_next(sr)) break;
                if (!yyjson_sr_arr_end(sr)) return false;
                if (!yyjson_sw_arr_end(sw)) return false;
            }
        }
        if (yyjson_sr_get_depth(sr) == depth) return true;
    }
}

// Copies all documents in NDJSON or concatenated JSON.
static bool copy_docs(yyjson_sr *sr, yyjson_sw *sw) {
    while (yyjson_sr_doc_next(sr)) {
        if (!copy_val(sr, sw) || !yyjson_sw_doc_end(sw)) return false;
    }
    return yyjson_sr_finish(sr) && yyjson_sw_finish(sw);
}

// Checks that streaming transcode matches DOM read + write.
// If `full` is true, tests every input/output pair; otherwise pairs by `pair`.
static void check_trans(const char *json, usize len, yyjson_read_flag rflg,
                        yyjson_write_flag wflg, bool full, usize pair) {
    yyjson_doc *doc = yyjson_read_opts((char *)(void *)json, len, rflg,
                                       NULL, NULL);
    char *ref = doc ? yyjson_write(doc, wflg, NULL) : NULL;
    usize ref_len = ref ? strlen(ref) : 0;
    usize cap = (ref ? ref_len : len) * 2 + 64;
    usize si, di;

    for (si = 0; si < yy_nelems(src_modes); si++) {
        for (di = 0; di < yy_nelems(dst_modes); di++) {
            sr_reader r;
            sw_writer w;
            bool ok;
            if (!full && di != (si + pair) % yy_nelems(dst_modes)) continue;
            rd_open(&r, src_modes[si], json, len, rflg);
            wr_open(&w, dst_modes[di], wflg, cap);
            ok = copy_val(&r.sr, &w.sw) && yyjson_sr_finish(&r.sr) &&
                 yyjson_sw_finish(&w.sw);
            yy_assertf(ok == (ref != NULL),
                       "src %zu, dst %zu: %s, DOM %s: %.80s", si, di,
                       ok ? "accepted" : "rejected", ref ? "accepts" : "rejects",
                       json);
            if (ok) {
                usize got_len;
                const char *got = wr_text(&w, &got_len);
                yy_assertf(got_len == ref_len && !memcmp(got, ref, ref_len),
                           "src %zu, dst %zu: got [%.80s], expect [%.80s]",
                           si, di, got, ref);
                // callback chunk must not exceed the window size
                if (w.mode.kind == DST_CB) {
                    yy_assert(w.out.max_chunk <=
                              (w.mode.win ? w.mode.win : 16384));
                }
            }
            wr_close(&w);
            rd_close(&r);
        }
    }
    free(ref);
    yyjson_doc_free(doc);
}

static void check_trans_str(const char *json, yyjson_read_flag rflg,
                            yyjson_write_flag wflg) {
    check_trans(json, strlen(json), rflg, wflg, true, 0);
}

static const char *corpus_dirs[] = {
    "test_checker", "test_encoding", "test_parsing", "test_roundtrip",
    "test_transform", "test_yyjson",
};



/*==============================================================================
 * MARK: - Flag
 *============================================================================*/

// Test reader and writer flag combinations.
static void test_trans_flags(void) {
    const struct {
        const char *json;
        yyjson_read_flag rflg;
        yyjson_write_flag wflg;
    } cases[] = {
        // raw numbers vs parsed numbers
        { "[1,0.50,2.0,-0]", YYJSON_READ_NUMBER_AS_RAW, 0 },
        { "[1,0.50,2.0,-0]", 0, 0 },
        { "[1,0.50,1e999]", YYJSON_READ_BIGNUM_AS_RAW, 0 },
        { "{\"a\":[2.0,2]}", YYJSON_READ_NUMBER_AS_RAW, YYJSON_WRITE_PRETTY },
#if !YYJSON_DISABLE_UTF8_VALIDATION
        // invalid UTF-8: rejected or passed through
        { "\"a\xff\xfe\"", 0, YYJSON_WRITE_ALLOW_INVALID_UNICODE },
        { "\"a\xff\xfe\"", YYJSON_READ_ALLOW_INVALID_UNICODE,
          YYJSON_WRITE_ALLOW_INVALID_UNICODE },
        { "{\"\xff\":\"\xc0\"}", YYJSON_READ_ALLOW_INVALID_UNICODE,
          YYJSON_WRITE_ALLOW_INVALID_UNICODE | YYJSON_WRITE_ESCAPE_UNICODE },
        { "[\"\xe4\xb8\"]", YYJSON_READ_ALLOW_INVALID_UNICODE,
          YYJSON_WRITE_ALLOW_INVALID_UNICODE },
#endif
    };
    usize i;
    for (i = 0; i < yy_nelems(cases); i++) {
        check_trans_str(cases[i].json, cases[i].rflg, cases[i].wflg);
    }
}



/*==============================================================================
 * MARK: - Docs
 *============================================================================*/

// Builds `count` documents separated by spaces or newlines, and their minified
// NDJSON reference output.
static void docs_make(test_sink *src, test_sink *expect, usize count) {
    static const struct { const char *json; usize depth; } items[] = {
        { "null", 0 }, { "[]", 1 }, { "{}", 1 }, { "2.0", 0 },
        { "\"text\"", 0 }, { "[1,2,3]", 1 }, { "[[],{}]", 2 },
        { "{\"a\":{\"b\":[true,false]}}", 3 },
        { "{\"k\":\"\\u00e9\\ud83d\\ude00\"}", 1 },
    };
    usize i, limit = SIZE_MAX;
#if YYJSON_READER_DEPTH_LIMIT
    if ((usize)YYJSON_READER_DEPTH_LIMIT < limit) {
        limit = (usize)YYJSON_READER_DEPTH_LIMIT;
    }
#endif
#if YYJSON_WRITER_DEPTH_LIMIT
    if ((usize)YYJSON_WRITER_DEPTH_LIMIT < limit) {
        limit = (usize)YYJSON_WRITER_DEPTH_LIMIT;
    }
#endif
    for (i = 0; i < count; i++) {
        const char *item;
        yyjson_doc *doc;
        char *min;
        if (items[i % yy_nelems(items)].depth > limit) continue;
        item = items[i % yy_nelems(items)].json;
        doc = yyjson_read(item, strlen(item), 0);
        min = doc ? yyjson_write(doc, YYJSON_WRITE_NEWLINE_AT_END, NULL) : NULL;
        yy_assert(min != NULL);
        if (src->len) sink_puts(src, i % 3 ? "\n" : " ");
        sink_puts(src, item);
        sink_puts(expect, min);
        free(min);
        yyjson_doc_free(doc);
    }
}

// Transcode multiple documents (NDJSON and concatenated JSON).
static void test_trans_docs(void) {
    test_sink src = {0}, expect = {0};
    usize si, di;
    docs_make(&src, &expect, 60);
    for (si = 0; si < yy_nelems(src_modes); si++) {
        for (di = 0; di < yy_nelems(dst_modes); di++) {
            sr_reader r;
            sw_writer w;
            usize len;
            const char *got;
            rd_open(&r, src_modes[si], src.dat, src.len, 0);
            wr_open(&w, dst_modes[di], 0, expect.len * 2);
            yy_assert(copy_docs(&r.sr, &w.sw));
            got = wr_text(&w, &len);
            yy_assert(len == expect.len && !memcmp(got, expect.dat, len));
            wr_close(&w);
            rd_close(&r);
        }
    }
    sink_free(&src);
    sink_free(&expect);
}

// Transcode from FILE to FILE.
static void test_trans_fp(void) {
#if !YYJSON_FREESTANDING && !YYJSON_DISABLE_FILE
    const char *in_path = "__yyjson_test_trans_in__.json";
    const char *out_path = "__yyjson_test_trans_out__.json";
    test_sink src = {0}, expect = {0};
    yyjson_sr sr = {0};
    yyjson_sw sw = {0};
    FILE *in = yy_file_open(in_path, "w+b");
    FILE *out = yy_file_open(out_path, "w+b");
    char *buf;
    usize len;

    yy_assert(in != NULL && out != NULL);
    docs_make(&src, &expect, 400);
    yy_assert(fwrite(src.dat, 1, src.len, in) == src.len);
    yy_assert(fflush(in) == 0 && fseek(in, 0, SEEK_SET) == 0);

    yy_assert(yyjson_sr_init_fp(&sr, in, NULL, NULL));
    yy_assert(yyjson_sw_init_fp(&sw, out, NULL, NULL));
    yy_assert(copy_docs(&sr, &sw));
    yy_assert(yyjson_sw_get_len(&sw) == expect.len);
    yyjson_sr_free(&sr);
    yyjson_sw_free(&sw);

    buf = (char *)malloc(expect.len + 1);
    yy_assert(buf != NULL);
    yy_assert(fflush(out) == 0 && fseek(out, 0, SEEK_SET) == 0);
    len = fread(buf, 1, expect.len + 1, out);
    yy_assert(len == expect.len && !memcmp(buf, expect.dat, len));
    free(buf);
    fclose(in);
    fclose(out);
    yy_file_delete(in_path);
    yy_file_delete(out_path);
    sink_free(&src);
    sink_free(&expect);
#endif
}



/*==============================================================================
 * MARK: - Corpus
 *============================================================================*/

// Returns whether a corpus file must be accepted based on its name.
static bool corpus_must_pass(usize dir, const char *name) {
    switch (dir) {
    case 0: return yy_str_has_prefix(name, "pass");
    case 1: return !strcmp(name, "utf8.json");
    case 2: return yy_str_has_prefix(name, "y_");
    case 3: return true;
    case 4: return !yy_str_contains(name, "invalid");
    default: return !strchr(name, '(');
    }
}

// Reads a file that must pass unless rejected by a compile-time depth limit.
static yyjson_doc *read_must_pass(const char *path, char *dat, usize len) {
    yyjson_read_err rerr;
    yyjson_write_err werr;
    yyjson_doc *doc = yyjson_read_opts(dat, len, 0, NULL, &rerr);
    char *out;
    if (!doc) {
#if YYJSON_READER_DEPTH_LIMIT
        yy_assertf(rerr.code == YYJSON_READ_ERROR_DEPTH,
                   "valid file is rejected: %s", path);
#else
        yy_assertf(doc != NULL, "valid file is rejected: %s", path);
#endif
        return NULL;
    }
    out = yyjson_write_opts(doc, 0, NULL, NULL, &werr);
    if (!out) {
#if YYJSON_WRITER_DEPTH_LIMIT
        yy_assertf(werr.code == YYJSON_WRITE_ERROR_DEPTH,
                   "valid file is rejected: %s", path);
#else
        yy_assertf(out != NULL, "valid file is rejected: %s", path);
#endif
    }
    free(out);
    return doc;
}

// Transcode all corpus files with various write flags and compare with DOM.
static void test_trans_corpus(void) {
    const yyjson_write_flag wflags[] = {
        0,
        YYJSON_WRITE_PRETTY,
        YYJSON_WRITE_PRETTY_TWO_SPACES,
        YYJSON_WRITE_ESCAPE_UNICODE | YYJSON_WRITE_LOWERCASE_HEX,
        YYJSON_WRITE_ESCAPE_SLASHES | YYJSON_WRITE_NEWLINE_AT_END,
    };
    char dir[YY_MAX_PATH], path[YY_MAX_PATH];
    usize d, tested = 0, valid = 0, other = 0;

    for (d = 0; d < yy_nelems(corpus_dirs); d++) {
        int i, count;
        char **names;
        yy_path_combine(dir, YYJSON_TEST_DATA_PATH, "data", "json",
                        corpus_dirs[d], NULL);
        names = yy_dir_read(dir, &count);
        yy_assertf(names && count, "failed to read corpus: %s", dir);
        for (i = 0; i < count; i++) {
            const char *name = names[i];
            yyjson_doc *doc;
            u8 *dat = NULL;
            usize len = 0, f;
            bool must;
            if (*name == '.' || !yy_str_has_suffix(name, ".json")) continue;
            must = corpus_must_pass(d, name);
            yy_path_combine(path, dir, name, NULL);
            yy_assertf(yy_file_read(path, &dat, &len), "failed to read: %s",
                       path);
            if (must) {
                doc = read_must_pass(path, (char *)(void *)dat, len);
            } else {
                doc = yyjson_read((const char *)dat, len, 0);
            }
            // without UTF-8 validation, DOM accepts some invalid files that
            // the streaming writer rejects
            if (must || !YYJSON_DISABLE_UTF8_VALIDATION) {
                for (f = 0; f < (doc ? yy_nelems(wflags) : 1); f++) {
                    check_trans((const char *)dat, len, 0, wflags[f], false,
                                tested + f);
                }
            }
            if (doc) valid++;
            else other++;
            yyjson_doc_free(doc);
            free(dat);
            tested++;
        }
        yy_dir_free(names);
    }
    yy_assert(tested != 0 && valid != 0 && other != 0);
}



/*==============================================================================
 * MARK: - Validate
 *============================================================================*/

// Reads every key and scalar without skipping any value.
static bool sr_validate_val(yyjson_sr *sr) {
    yyjson_sv key;
    for (;;) {
        yyjson_type type = yyjson_sr_peek_type(sr);
        if (type == YYJSON_TYPE_ARR) {
            if (!yyjson_sr_arr_begin(sr)) return false;
        } else if (type == YYJSON_TYPE_OBJ) {
            if (!yyjson_sr_obj_begin(sr)) return false;
        } else {
            (void)yyjson_sr_read_scalar(sr);
            if (yyjson_sr_has_err(sr)) return false;
        }
        while (yyjson_sr_get_depth(sr)) {
            if (yyjson_sr_get_ctn_type(sr) == YYJSON_TYPE_ARR) {
                if (yyjson_sr_arr_next(sr)) break;
                if (!yyjson_sr_arr_end(sr)) return false;
            } else {
                if (yyjson_sr_obj_next(sr, &key)) break;
                if (!yyjson_sr_obj_end(sr)) return false;
            }
        }
        if (!yyjson_sr_get_depth(sr)) return true;
    }
}

// Validates standard JSON strictly, matching yyjson_read_opts() with flag 0.
static bool sr_validate(char *dat, usize len, const yyjson_alc *alc,
                        yyjson_read_err *err) {
    yyjson_sr sr;
    yyjson_read_err tmp;
    bool ok;
    if (!err) err = &tmp;
    memset(err, 0, sizeof(*err));
    if (!yyjson_sr_init_mem(&sr, dat, len, NULL, alc)) {
        yyjson_sr_get_err(&sr, err);
        yyjson_sr_free(&sr);
        return false;
    }
    ok = sr_validate_val(&sr);
    if (ok) ok = yyjson_sr_finish(&sr);
    if (!ok) yyjson_sr_get_err(&sr, err);
    yyjson_sr_free(&sr);
    return ok;
}

static void test_trans_validate(void) {
    char dir[YY_MAX_PATH], path[YY_MAX_PATH];
    usize d, tested = 0, passed = 0;

    for (d = 0; d < yy_nelems(corpus_dirs); d++) {
        int n, count;
        char **names;
        yy_path_combine(dir, YYJSON_TEST_DATA_PATH, "data", "json",
                        corpus_dirs[d], NULL);
        names = yy_dir_read(dir, &count);
        yy_assertf(names && count, "failed to read corpus: %s", dir);
        for (n = 0; n < count; n++) {
            const char *name = names[n];
            u8 *dat = NULL;
            usize len = 0;
            yyjson_doc *doc;
            bool dom_ok, sr_ok;
            if (*name == '.' || !yy_str_has_suffix(name, ".json")) continue;
            yy_path_combine(path, dir, name, NULL);
            yy_assertf(yy_file_read(path, &dat, &len), "failed to read: %s",
                       path);
#if YYJSON_DISABLE_UTF8_VALIDATION
            // invalid UTF-8 is not required to match the DOM reader
            if (!yy_str_is_utf8((const char *)dat, len)) {
                free(dat);
                continue;
            }
#endif
            doc = yyjson_read((const char *)dat, len, 0);
            dom_ok = doc != NULL;
            sr_ok = sr_validate((char *)(void *)dat, len, NULL, NULL);
            yy_assertf(dom_ok == sr_ok,
                       "validate mismatch: %s (dom %d, sr %d)",
                       path, (int)dom_ok, (int)sr_ok);
            // skipping a valid document must always succeed
            if (dom_ok) {
                usize i;
                for (i = 0; i < yy_nelems(src_modes); i++) {
                    sr_reader r;
                    rd_open(&r, src_modes[i], (const char *)dat, len, 0);
                    yy_assertf(yyjson_sr_skip_val(&r.sr) &&
                               yyjson_sr_finish(&r.sr),
                               "failed to skip: %s (src %zu)", path, i);
                    rd_close(&r);
                }
            }
            yyjson_doc_free(doc);
            free(dat);
            if (sr_ok) passed++;
            tested++;
        }
        yy_dir_free(names);
    }
    yy_assert(tested != 0 && passed != 0 && passed < tested);
}



/*==============================================================================
 * MARK: - Entry
 *============================================================================*/

yy_test_case(test_json_trans) {
    test_trans_flags();
    test_trans_docs();
    test_trans_fp();
    test_trans_corpus();
    test_trans_validate();
}

#else
yy_test_case(test_json_trans) {}
#endif
