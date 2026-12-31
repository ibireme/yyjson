// This file is used to test the accuracy of the error codes of
// json_read and json_write.

#include "yyjson.h"
#include "yy_test_utils.h"



#define is_json_space(x) \
    (((u8)x) == ' ' || ((u8)x) == '\r' || ((u8)x) == '\n' || ((u8)x) == '\t')

#define is_alphabet(x) \
    (('a' <= ((u8)x) && ((u8)x) <= 'z') || ('A' <= ((u8)x) && ((u8)x) <= 'Z'))

#if !YYJSON_DISABLE_READER && \
    (!YYJSON_READER_DEPTH_LIMIT || YYJSON_READER_DEPTH_LIMIT >= 2)
typedef struct {
    int malloc_ok;
} oom_alc_ctx;

static void *oom_malloc(void *ctx, size_t size) {
    oom_alc_ctx *c = (oom_alc_ctx *)ctx;
    if (c->malloc_ok <= 0) return NULL;
    c->malloc_ok--;
    return malloc(size);
}

static void *oom_realloc(void *ctx, void *ptr, size_t old_size, size_t size) {
    (void)ctx;
    (void)ptr;
    (void)old_size;
    (void)size;
    return NULL;
}

static void oom_free(void *ctx, void *ptr) {
    (void)ctx;
    free(ptr);
}
#endif



static void test_read_err_code(void) {
#if !YYJSON_DISABLE_READER
    yyjson_read_err err;
    const char *str;
    yyjson_alc alc;
    char buf[1024];
    usize len;



    // -------------------------------------------------------------------------
    // Success, no error.
    str = "[]";
    //     ^
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_SUCCESS);
    yy_assert(err.pos == 0);



    // -------------------------------------------------------------------------
    // Invalid parameter, such as NULL input string or 0 input length.
    str = "";
    //     ^ parameter 'len' is 0
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, 0, 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_PARAMETER);
    yy_assert(err.pos == 0);

    str = NULL;
    //    ^ parameter 'dat' is NULL
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, 0, 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_PARAMETER);
    yy_assert(err.pos == 0);

#if !YYJSON_DISABLE_FILE
    str = NULL;
    //    ^ parameter 'path' is NULL
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_file(str, 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_PARAMETER);
    yy_assert(err.pos == 0);
#endif



    // -------------------------------------------------------------------------
    // Memory allocation failure occurs.
    str = "[]";
    //     ^ memory allocation failed
    yyjson_alc_pool_init(&alc, NULL, 0);
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, &alc, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION);
    yy_assert(err.pos == 0);

    // realloc failure at input end must keep MEMORY_ALLOCATION (minify & pretty)
#if !YYJSON_READER_DEPTH_LIMIT || YYJSON_READER_DEPTH_LIMIT >= 2
    {
        const char *oom_inputs[] = { "[0,[", "[\n 0,[" };
        for (usize i = 0; i < yy_nelems(oom_inputs); i++) {
            oom_alc_ctx oom_ctx = { 2 };
            yyjson_alc oom_alc = { oom_malloc, oom_realloc, oom_free, &oom_ctx };
            str = oom_inputs[i];
            len = strlen(str);
            memset(&err, -1, sizeof(err));
            yy_assert(yyjson_read_opts((char *)str, len, 0, &oom_alc, &err) == NULL);
            yy_assert(err.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION);
            yy_assert(err.pos == len);
        }
#if !YYJSON_DISABLE_INCR_READER
        {
            oom_alc_ctx oom_ctx = { 3 };
            yyjson_alc oom_alc = { oom_malloc, oom_realloc, oom_free, &oom_ctx };
            yyjson_incr_state *state;
            str = "[0,[";
            len = strlen(str);
            state = yyjson_incr_new((char *)str, len, 0, &oom_alc);
            yy_assert(state);
            memset(&err, -1, sizeof(err));
            yy_assert(yyjson_incr_read(state, len, &err) == NULL);
            yy_assert(err.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION);
            yy_assert(err.pos == len);
            yyjson_incr_free(state);
        }
#endif
    }
#endif



    // -------------------------------------------------------------------------
    // Input JSON string is empty.
    str = " ";
    //     ^ input data is empty
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
    yy_assert(err.pos == 0);

    str = "\n\n\r\n";
    //     ^ input data is empty
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
    yy_assert(err.pos == 0);

#if !YYJSON_DISABLE_INCR_READER
    // incremental reader reports the same error for whitespace-only input,
    // once all of the input is available
    str = " \n";
    {
        yyjson_incr_state *state = yyjson_incr_new((char *)str, 2, 0, NULL);
        yy_assert(state);
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_incr_read(state, 1, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_MORE);
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_incr_read(state, 2, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
        yy_assert(err.pos == 0);
        yyjson_incr_free(state);
    }
#endif

#if !YYJSON_FREESTANDING && !YYJSON_DISABLE_FILE
    // file and fp readers report EMPTY_CONTENT for empty files and streams at EOF
    {
        const char *tmp_path = "__yyjson_test_empty_tmp__.json";
        u8 sample[2] = { '[', ']' };
        FILE *fp;
        yy_file_delete(tmp_path);
        fp = yy_file_open(tmp_path, "wb");
        yy_assert(fp != NULL);
        fclose(fp);

        // 0-byte file via yyjson_read_file()
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_file(tmp_path, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
        yy_assert(err.pos == 0);
        yy_assert(err.msg != NULL);

        // 0-byte file via yyjson_read_fp()
        fp = yy_file_open(tmp_path, "rb");
        yy_assert(fp != NULL);
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_fp(fp, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
        yy_assert(err.pos == 0);
        yy_assert(err.msg != NULL);
        fclose(fp);

        // 0-byte file via yyjson_read_fp() with pool allocator and NULL err
        yy_assert(yyjson_alc_pool_init(&alc, buf, sizeof(buf)));
        fp = yy_file_open(tmp_path, "rb");
        yy_assert(fp != NULL);
        yy_assert(yyjson_read_fp(fp, 0, &alc, NULL) == NULL);
        fclose(fp);

        // non-empty file positioned at EOF via yyjson_read_fp()
        yy_assert(yy_file_write(tmp_path, sample, sizeof(sample)));
        fp = yy_file_open(tmp_path, "rb");
        yy_assert(fp != NULL);
        yy_assert(fseek(fp, 0, SEEK_END) == 0);
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_fp(fp, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_EMPTY_CONTENT);
        yy_assert(err.pos == 0);
        fclose(fp);

        // write-only FILE* still reports FILE_READ rather than EMPTY_CONTENT
        fp = yy_file_open(tmp_path, "wb");
        yy_assert(fp != NULL);
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_fp(fp, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_FILE_READ);
        yy_assert(err.pos == 0);
        fclose(fp);

        // NULL FILE* still reports INVALID_PARAMETER
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_fp(NULL, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_PARAMETER);
        yy_assert(err.pos == 0);

        yy_file_delete(tmp_path);
    }
#endif



    // -------------------------------------------------------------------------
    // Unexpected content after document, such as `[1]abc`.
    str = "[1]abc";
    //        ^ unexpected content after document
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CONTENT);
    yy_assert(err.pos == strlen(str) - 3);

    str = "[1],";
    //        ^ unexpected content after document
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CONTENT);
    yy_assert(err.pos == strlen(str) - 1);

#if !YYJSON_DISABLE_NON_STANDARD
    str = "[1],";
    //        ^ unexpected content after document
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                     YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CONTENT);
    yy_assert(err.pos == strlen(str) - 1);
#endif



    // -------------------------------------------------------------------------
    // Unexpected ending, such as `[123`.

    // test truncated single value
    const char *truncated_single_values[] = {
        "-",
        "-1.",
        "123.",
        "123e",
        "123e-",
        "123.1e",
        "123.1e-",
        "t",
        "tr",
        "tru",
        "f",
        "fa",
        "fal",
        "fals",
        "n",
        "nu",
        "nul",
    };
    for (usize i = 0; i < yy_nelems(truncated_single_values); i++) {
        // check unexpected end
        str = truncated_single_values[i];
        len = strlen(str);
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)str, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
        yy_assert(err.pos == len);

        // add a space after invalid json
        memcpy(buf, str, len);
        memcpy(buf + len, " ", 2);
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len + 1, 0, NULL, &err));
        if (is_alphabet(*buf)) {
            yy_assert(err.code == YYJSON_READ_ERROR_LITERAL);
            yy_assert(err.pos == 0);
        } else {
            yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
            yy_assert(err.pos == len);
        }
    }

    // test truncated nan/inf value
    const char *truncated_nan_inf_values[] = {
        "na",
        "-na",
        "in",
        "-in",
        "In",
        "-In",
        "infi",
        "-infi",
        "Infi",
        "-Infi",
        "Infinit",
        "-Infinit",
    };
    for (usize i = 0; i < yy_nelems(truncated_nan_inf_values); i++) {
        // check unexpected end
        str = truncated_nan_inf_values[i];
        len = strlen(str);
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)str, len, 0, NULL, &err));
        yy_assert(err.code);
        yy_assert(err.code != YYJSON_READ_ERROR_UNEXPECTED_END);

#if !YYJSON_DISABLE_NON_STANDARD
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                         YYJSON_READ_ALLOW_INF_AND_NAN, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
        yy_assert(err.pos == len);
#endif
    }

#if !YYJSON_DISABLE_NON_STANDARD
    // Truncated input with individual extensions enabled.
    {
        const struct {
            const char *str;
            yyjson_read_flag flg;
        } cases[] = {
            { "[1]/", YYJSON_READ_ALLOW_COMMENTS },
            { "[.", YYJSON_READ_ALLOW_EXT_NUMBER },
            { "-.", YYJSON_READ_ALLOW_EXT_NUMBER },
            { "\"\\x", YYJSON_READ_ALLOW_EXT_ESCAPE },
            { "{\"a\\x4", YYJSON_READ_ALLOW_EXT_ESCAPE },
            { "[1,\xC2", YYJSON_READ_ALLOW_EXT_WHITESPACE },
            { "[1]\xE2\x80", YYJSON_READ_ALLOW_EXT_WHITESPACE }
        };
        for (usize i = 0; i < yy_nelems(cases); i++) {
            str = cases[i].str;
            len = strlen(str);
            memset(&err, -1, sizeof(err));
            yy_assert(!yyjson_read_opts((char *)str, len, cases[i].flg,
                                        NULL, &err));
            yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
            yy_assert(err.pos == len);
        }
    }
#endif

    // A negative exponent can bring an overflowing number back into range.
    {
        yyjson_doc *doc;
        buf[0] = '[';
        len = 1 + 313;
        memset(buf + 1, '9', len - 1);
        memcpy(buf + len, "e-312]", 7);
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_read_opts(buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
        yy_assert(err.pos == len);
        // The exponent can also be incomplete, e.g. e-3 instead of e-312.
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_read_opts(buf, len + 3, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
        yy_assert(err.pos == len + 3);
        memset(&err, -1, sizeof(err));
        doc = yyjson_read_opts(buf, len + 6, 0, NULL, &err);
        yy_assert(doc);
        yy_assert(yyjson_get_real(yyjson_arr_get_first(doc->root)) == 10.0);
        yyjson_doc_free(doc);

#if !YYJSON_DISABLE_INCR_READER
        yyjson_incr_state *state = yyjson_incr_new(buf, len + 6, 0, NULL);
        yy_assert(state);
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_incr_read(state, len, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_MORE);
        memset(&err, -1, sizeof(err));
        doc = yyjson_incr_read(state, len + 6, &err);
        yy_assert(doc);
        yyjson_doc_free(doc);
        yyjson_incr_free(state);
#endif

        // A nonnegative exponent or a delimiter makes overflow final.
        buf[len + 1] = '0';
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_read_opts(buf, len + 2, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
        yy_assert(err.pos == 1);
        buf[len] = ']';
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_read_opts(buf, len + 1, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
        yy_assert(err.pos == 1);
    }

    // test truncated JSON
    const char *valid_jsons[] = {
        "[0]",
        "[\n  0\n]",
        "[123]",
        "[\n  123\n]",
        "[123e4]",
        "[\n  123e4\n]",
        "[-123.4e-56]",
        "[\n  -123.4e-56\n]",
        "\"Check✅©\\t2020®яблоко////แอปเปิ้ล\\\\\\\\リンゴ|تفاحة|蘋果|사과|\"",
        "\"Check\\u2705\\u00A9\\t2020\\u00AE\\u044F\\u0431\\u043B\\u043E\\u043A\\u043E\\/\\/\\/\\/\\u0E41\\u0E2D\\u0E1B\\u0E40\\u0E1B\\u0E34\\u0E49\\u0E25\\\\\\\\\\u30EA\\u30F3\\u30B4|\\u062A\\u0641\\u0627\\u062D\\u0629|\\u860B\\u679C|\\uC0AC\\uACFC|\\uF8FF\"",
        "[[[{}]]]",
        "[\n  [\n    [\n      {}\n    ]\n  ]\n]",
        "{\"name\":\"Harry\",\"id\":123,\"star\":[1,2,3]}",
        "{\n  \"name\": \"Harry\",\n  \"id\": 123,\n  \"star\": [\n    1,\n    2,\n    3\n  ]\n}",
    };
    for (usize i = 0; i < yy_nelems(valid_jsons); i++) {
        str = valid_jsons[i];
        len = strlen(str);
        for (usize l = 1; l <= len; l++) {
            memset(&err, -1, sizeof(err));
            yyjson_doc_free(yyjson_read_opts((char *)str, l, 0, NULL, &err));
            if (l == len) {
                yy_assert(err.code == YYJSON_READ_SUCCESS);
                yy_assert(err.pos == 0);
            } else {
                yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
                yy_assert(err.pos == l);
            }
        }
    }

    // test with `JSONTestSuite` files
    char dir[YY_MAX_PATH];
    yy_path_combine(dir, YYJSON_TEST_DATA_PATH, "data", "json", "test_parsing", NULL);
    int count;
    char **names = yy_dir_read(dir, &count);
    for (int i = 0; i < count; i++) {
        char *name = names[i];
        char path[YY_MAX_PATH];
        yy_path_combine(path, dir, name, NULL);
        if (!yy_str_has_prefix(name, "y_")) continue;

        // read files, trim spaces, ignore too large files
        u8 *dat;
        if (!yy_file_read(path, &dat, &len)) continue;
        str = (char *)dat;
        while (len && is_json_space(str[0])) { str++; len--; }
        while (len && is_json_space(str[len - 1])) { len--; }
        if (len > 256) len = 0;

        // some numbers are still valid after being truncated
        // but other truncated JSON should report `unexpected end` errors
        for (usize l = 1; l < len; l++) {
            memset(&err, -1, sizeof(err));
            yyjson_doc_free(yyjson_read_opts((char *)str, l, 0, NULL, &err));
            if (err.code == YYJSON_READ_SUCCESS) {
                yy_assert(*str == '-' || ('0' <= *str && *str <= '9'));
            } else {
                yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
                yy_assert(err.pos == l);
            }
        }
        free(dat);
    }
    yy_dir_free(names);

    // Both 'Infinity' and 'Inf' are valid literals here.
#if !YYJSON_DISABLE_NON_STANDARD
    str = "-Infini";
    //        ^ unexpected end of data
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                     YYJSON_READ_ALLOW_INF_AND_NAN, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
    yy_assert(err.pos == strlen(str));
#endif



    // -------------------------------------------------------------------------
    // Unexpected character inside the document, such as `[abc]`.
    str = "[abc]";
    //      ^ unexpected character
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    yy_assert(err.pos == 1);

    str = "inf";
    //     ^ unexpected character
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    yy_assert(err.pos == 0);



    // -------------------------------------------------------------------------
    // Invalid JSON structure, such as `[1,]`.
    str = "[1,]";
    //       ^ trailing comma is not allowed
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_JSON_STRUCTURE);
    yy_assert(err.pos == strlen(str) - 2);



    // -------------------------------------------------------------------------
    // Special case: object member is an array with a trailing comma
    str = "{\"array\":[1,],\"integer\":35}";
    //                  ^ trailing comma is not allowed
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_JSON_STRUCTURE);
    yy_assert(err.pos == strlen(str) - 16);



    // -------------------------------------------------------------------------
    // Invalid comment, such as unclosed multi-line comment.
#if !YYJSON_DISABLE_NON_STANDARD
    // A comma inside a comment is not the trailing comma.
    str = "[1, /* , */ ]";
    memset(&err, -1, sizeof(err));
    yy_assert(!yyjson_read_opts((char *)str, strlen(str),
                                YYJSON_READ_ALLOW_COMMENTS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_JSON_STRUCTURE);
    yy_assert(err.pos == 2);

    str = "{\n  \"k\": 1, // ,\n}";
    memset(&err, -1, sizeof(err));
    yy_assert(!yyjson_read_opts((char *)str, strlen(str),
                                YYJSON_READ_ALLOW_COMMENTS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_JSON_STRUCTURE);
    yy_assert(err.pos == 10);

    str = "[123]/*";
    //          ^ unclosed multiline comment
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                     YYJSON_READ_ALLOW_COMMENTS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
    yy_assert(err.pos == strlen(str));

    str = "[123/*";
    //         ^ unclosed multiline comment
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                     YYJSON_READ_ALLOW_COMMENTS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
    yy_assert(err.pos == strlen(str));

    str = " /*123";
    //      ^ unclosed multiline comment before the root value
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str),
                                     YYJSON_READ_ALLOW_COMMENTS, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
    yy_assert(err.pos == strlen(str));
#endif



    // -------------------------------------------------------------------------
    // Invalid number, such as `123.e12`, `000`.
    str = "123.e12";
    //         ^ no digit after decimal point
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
    yy_assert(err.pos == 4);

    str = "000";
    //     ^ number with leading zero is not allowed
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
    yy_assert(err.pos == 0);

    str = "[01";
    //      ^ number with leading zero is not allowed
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
    yy_assert(err.pos == 1);

    str = "[123.]";
    //          ^ no digit after decimal point
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
    yy_assert(err.pos == 5);

    str = "[1e]";
    memset(&err, -1, sizeof(err));
    yy_assert(!yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER);
    yy_assert(!strcmp(err.msg, "no digit after exponent"));
    yy_assert(err.pos == 3);

#if !YYJSON_DISABLE_NON_STANDARD
    // Extended numbers should report the same error in raw mode.
    {
        const struct {
            const char *str;
            yyjson_read_code code;
            usize pos;
        } cases[] = {
            { "0x",    YYJSON_READ_ERROR_UNEXPECTED_END, 2 },
            { "-0x",   YYJSON_READ_ERROR_UNEXPECTED_END, 3 },
            { "+0x",   YYJSON_READ_ERROR_UNEXPECTED_END, 3 },
            { "0xz",   YYJSON_READ_ERROR_INVALID_NUMBER, 2 },
            { "-.",    YYJSON_READ_ERROR_UNEXPECTED_END, 2 },
            { ".a",    YYJSON_READ_ERROR_INVALID_NUMBER, 1 },
            { "[.-1]", YYJSON_READ_ERROR_INVALID_NUMBER, 2 },
            { ".I",    YYJSON_READ_ERROR_INVALID_NUMBER, 1 },
            { "1e-In", YYJSON_READ_ERROR_INVALID_NUMBER, 3 }
        };
        for (usize i = 0; i < yy_nelems(cases); i++) {
            str = cases[i].str;
            len = strlen(str);
            for (int mask = 0; mask < 4; mask++) {
                yyjson_read_flag flg = YYJSON_READ_ALLOW_EXT_NUMBER;
                if (mask & 1) flg |= YYJSON_READ_NUMBER_AS_RAW;
                if (mask & 2) flg |= YYJSON_READ_ALLOW_INF_AND_NAN;
                memset(&err, -1, sizeof(err));
                yy_assert(!yyjson_read_opts((char *)str, len, flg, NULL, &err));
                yy_assert(err.code == cases[i].code);
                yy_assert(err.pos == cases[i].pos);
            }
        }
    }
#endif



    // -------------------------------------------------------------------------
    // Invalid string, such as invalid escaped character inside a string.
#if !YYJSON_DISABLE_UTF8_VALIDATION

    str = "\"\\uD800\"";
    //              ^ no low surrogate in string
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
    yy_assert(err.pos == 1);

    // lone low surrogate at end is invalid, not truncated
    str = "\"\\uDC00";
    for (len = 5; len <= 7; len++) {
        memset(&err, -1, sizeof(err));
        yy_assert(!yyjson_read_opts((char *)str, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }

    str = "\"\\uDFFF\\uDC0";
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
    yy_assert(err.pos == 1);

    // valid high surrogate at end is still truncated
    str = "\"\\uDBFF";
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
    yy_assert(err.pos == 7);

#if !YYJSON_DISABLE_INCR_READER
    str = "\"\\uDC00\"";
    memset(&err, -1, sizeof(err));
    {
        yyjson_incr_state *state = yyjson_incr_new((char *)str, 8, 0, NULL);
        yy_assert(state);
        yyjson_doc_free(yyjson_incr_read(state, 7, &err));
        yyjson_incr_free(state);
    }
    yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
    yy_assert(err.pos == 1);
#endif

    // invalid 1-byte UTF-8
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0x01;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }
    buf[1] = 0xA0;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }
    buf[1] = 0xFF;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }

    // invalid 2-bytes UTF-8
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xC0;
    buf[2] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }

    // invalid 3-bytes UTF-8
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xE0;
    buf[2] = 0x80;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        if (len == 2) {
            yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
            yy_assert(err.pos == 2);
        } else {
            yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
            yy_assert(err.pos == 1);
        }
    }
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xED;
    buf[2] = 0xA0;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        if (len == 2) {
            yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
            yy_assert(err.pos == 2);
        } else {
            yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
            yy_assert(err.pos == 1);
        }
    }

    // invalid 4-bytes UTF-8
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xF0;
    buf[2] = 0x80;
    buf[3] = 0x80;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        if (len == 2) {
            yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
            yy_assert(err.pos == len);
        } else {
            yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
            yy_assert(err.pos == 1);
        }
    }
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xF4;
    buf[2] = 0xA0;
    buf[3] = 0x80;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        if (len == 2) {
            yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_END);
            yy_assert(err.pos == len);
        } else {
            yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
            yy_assert(err.pos == 1);
        }
    }
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xF5;
    buf[2] = 0x80;
    buf[3] = 0x80;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xF8;
    buf[2] = 0x80;
    buf[3] = 0x80;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }
    memcpy(buf, "\"abcdefgh\"", 10);
    buf[1] = 0xF9;
    buf[2] = 0x80;
    buf[3] = 0xC0;
    buf[3] = 0x80;
    for (len = 2; len < 10; len++) {
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts((char *)buf, len, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_INVALID_STRING);
        yy_assert(err.pos == 1);
    }
#endif



    // -------------------------------------------------------------------------
    // UTF-8 BOM
    buf[0] = 0xEF;
    buf[1] = 0xBB;
    buf[2] = 0xBF;
    memcpy(buf + 3, "abcde", 6);
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)buf, strlen(buf), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    yy_assert(err.pos == 0);

#if !YYJSON_DISABLE_NON_STANDARD
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)buf, strlen(buf), YYJSON_READ_ALLOW_BOM, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    yy_assert(err.pos == 3);
#endif


    // -------------------------------------------------------------------------
    // Invalid JSON literal, such as `truu`.
    str = "[truu]";
    //      ^ invalid literal
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_LITERAL);
    yy_assert(err.pos == 1);

    str = "truu";
    //     ^ invalid literal
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_LITERAL);
    yy_assert(err.pos == 0);

    str = "nan";
    //     ^ invalid literal
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_opts((char *)str, strlen(str), 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_LITERAL);
    yy_assert(err.pos == 0);



#if !YYJSON_DISABLE_FILE
    // -------------------------------------------------------------------------
    // Failed to open a file.
    str = "/yyjson/no_such_file.test";
    //     ^ file opening failed
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_file(str, 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_FILE_OPEN);
    yy_assert(!strcmp(err.msg, "failed to open file"));
    yy_assert(err.pos == 0);

    // Failed to parse a file.
    yy_path_combine(dir, YYJSON_TEST_DATA_PATH, "data", "json", "test_yyjson", "comment_multiline_empty(fail).json", NULL);
    memset(&err, -1, sizeof(err));
    yyjson_doc_free(yyjson_read_file(dir, 0, NULL, &err));
    yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
    yy_assert(err.pos == 0);
#endif

#if YYJSON_READER_DEPTH_LIMIT
    // -------------------------------------------------------------------------
    // Nesting depth exceeded.
    {
        size_t n = (size_t)YYJSON_READER_DEPTH_LIMIT + 1;
        char *json = (char *)malloc(n * 2 + 2);
        size_t i;
        yy_assert(json);
        for (i = 0; i < n; i++) json[i] = '[';
        json[n] = '1';
        for (i = 0; i < n; i++) json[n + 1 + i] = ']';
        json[n * 2 + 1] = '\0';
        memset(&err, -1, sizeof(err));
        yyjson_doc_free(yyjson_read_opts(json, n * 2 + 1, 0, NULL, &err));
        yy_assert(err.code == YYJSON_READ_ERROR_DEPTH);
        yy_assert(err.pos == n - 1);

        // depth exceeded at input end must not be reported as UNEXPECTED_END
        memset(&err, -1, sizeof(err));
        yy_assert(yyjson_read_opts(json, n, 0, NULL, &err) == NULL);
        yy_assert(err.code == YYJSON_READ_ERROR_DEPTH);
        yy_assert(err.pos == n - 1);

        // pretty path at input end
        {
            char *pjson = (char *)malloc(n + 3);
            yy_assert(pjson);
            pjson[0] = '[';
            pjson[1] = '\n';
            pjson[2] = ' ';
            for (i = 1; i < n; i++) pjson[2 + i] = '[';
            memset(&err, -1, sizeof(err));
            yy_assert(yyjson_read_opts(pjson, n + 2, 0, NULL, &err) == NULL);
            yy_assert(err.code == YYJSON_READ_ERROR_DEPTH);
            yy_assert(err.pos == n + 1);
            free(pjson);
        }

#if !YYJSON_DISABLE_INCR_READER
        // incremental reader must report DEPTH immediately (not MORE/UNEXPECTED_END)
        {
            yyjson_incr_state *state = yyjson_incr_new(json, n * 2 + 1, 0, NULL);
            yy_assert(state);
            memset(&err, -1, sizeof(err));
            yy_assert(yyjson_incr_read(state, n, &err) == NULL);
            yy_assert(err.code == YYJSON_READ_ERROR_DEPTH);
            yy_assert(err.pos == n - 1);
            yyjson_incr_free(state);
        }
#endif
        free(json);
    }
#endif

#endif
}



static void test_write_err_code(void) {
#if !YYJSON_DISABLE_WRITER
    yyjson_mut_doc *doc;
    yyjson_mut_val *val;
    yyjson_write_err err;
    char *json;
    yyjson_alc alc;



    // -------------------------------------------------------------------------
    // Success, no error.
    memset(&err, -1, sizeof(err));
    doc = yyjson_mut_doc_new(NULL);
    val = yyjson_mut_int(doc, 123);
    yyjson_mut_doc_set_root(doc, val);
    json = yyjson_mut_write_opts(doc, 0, NULL, NULL, &err);
    yy_assert(strcmp(json, "123") == 0);
    yyjson_mut_doc_free(doc);
    free(json);
    yy_assert(err.code == YYJSON_WRITE_SUCCESS);



    // -------------------------------------------------------------------------
    // Invalid parameter, such as NULL document.
    memset(&err, -1, sizeof(err));
    json = yyjson_mut_write_opts(NULL, 0, NULL, NULL, &err);
    yy_assert(json == NULL);
    yy_assert(err.code == YYJSON_WRITE_ERROR_INVALID_PARAMETER);



    // -------------------------------------------------------------------------
    // Memory allocation failure occurs.
    yyjson_alc_pool_init(&alc, NULL, 0);
    memset(&err, -1, sizeof(err));
    doc = yyjson_mut_doc_new(NULL);
    val = yyjson_mut_int(doc, 123);
    yyjson_mut_doc_set_root(doc, val);
    json = yyjson_mut_write_opts(doc, 0, &alc, NULL, &err);
    yy_assert(json == NULL);
    yyjson_mut_doc_free(doc);
    yy_assert(err.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION);



    // -------------------------------------------------------------------------
    // Invalid value type in JSON document.
    memset(&err, -1, sizeof(err));
    doc = yyjson_mut_doc_new(NULL);
    val = yyjson_mut_int(doc, 123);
    unsafe_yyjson_set_type(val, YYJSON_TYPE_NONE, YYJSON_SUBTYPE_NONE);
    yyjson_mut_doc_set_root(doc, val);
    json = yyjson_mut_write_opts(doc, 0, NULL, NULL, &err);
    yy_assert(json == NULL);
    yyjson_mut_doc_free(doc);
    yy_assert(err.code == YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE);



    // -------------------------------------------------------------------------
    // NaN or Infinity number occurs.
    memset(&err, -1, sizeof(err));
    doc = yyjson_mut_doc_new(NULL);
    val = yyjson_mut_real(doc, INFINITY);
    yyjson_mut_doc_set_root(doc, val);
    json = yyjson_mut_write_opts(doc, 0, NULL, NULL, &err);
    yy_assert(json == NULL);
    yyjson_mut_doc_free(doc);
    yy_assert(err.code == YYJSON_WRITE_ERROR_NAN_OR_INF);



    // -------------------------------------------------------------------------
    // Invalid unicode in string.
    memset(&err, -1, sizeof(err));
    doc = yyjson_mut_doc_new(NULL);
    val = yyjson_mut_strn(doc, "abc\x80", 4);
    yyjson_mut_doc_set_root(doc, val);
    json = yyjson_mut_write_opts(doc, 0, NULL, NULL, &err);
    yy_assert(json == NULL);
    yyjson_mut_doc_free(doc);
    yy_assert(err.code == YYJSON_WRITE_ERROR_INVALID_STRING);

#if YYJSON_WRITER_DEPTH_LIMIT
    // -------------------------------------------------------------------------
    // Nesting depth exceeded.
    {
        int i, depth = YYJSON_WRITER_DEPTH_LIMIT + 1;
        doc = yyjson_mut_doc_new(NULL);
        val = yyjson_mut_int(doc, 1);
        for (i = 0; i < depth; i++) {
            yyjson_mut_val *arr = yyjson_mut_arr(doc);
            yyjson_mut_arr_append(arr, val);
            val = arr;
        }
        yyjson_mut_doc_set_root(doc, val);
        memset(&err, -1, sizeof(err));
        json = yyjson_mut_write_opts(doc, 0, NULL, NULL, &err);
        yy_assert(json == NULL);
        yy_assert(err.code == YYJSON_WRITE_ERROR_DEPTH);
        json = yyjson_mut_write_opts(doc, YYJSON_WRITE_PRETTY, NULL, NULL, &err);
        yy_assert(json == NULL);
        yy_assert(err.code == YYJSON_WRITE_ERROR_DEPTH);
        yyjson_mut_doc_free(doc);
    }
#endif

#endif
}



static void test_locate_pos(void) {
    const char *str;
    size_t len, pos, line, col, chr;

    // -------------------------------------------------------------------------
    // Invalid input.
    yy_assert(!yyjson_locate_pos(NULL, 0, 0, NULL, NULL, NULL));
    yy_assert(!yyjson_locate_pos(NULL, 0, 1, NULL, NULL, NULL));

    line = col = chr = SIZE_MAX;
    yy_assert(!yyjson_locate_pos(NULL, 0, 0, &line, &col, &chr));
    yy_assert(line == 0 && col == 0 && chr == 0);

    line = col = chr = SIZE_MAX;
    yy_assert(!yyjson_locate_pos(NULL, 0, 1, &line, &col, &chr));
    yy_assert(line == 0 && col == 0 && chr == 0);

    yy_assert(!yyjson_locate_pos("abc", 3, 4, NULL, NULL, NULL));

    line = col = chr = SIZE_MAX;
    yy_assert(!yyjson_locate_pos("abc", 3, 4, &line, &col, &chr));
    yy_assert(line == 0 && col == 0 && chr == 0);

    // -------------------------------------------------------------------------
    // Empty.
    yy_assert(yyjson_locate_pos("", 0, 0, &line, &col, &chr));
    yy_assert(line == 1 && col == 1 && chr == 0);

    // -------------------------------------------------------------------------
    // Empty new line.
    yy_assert(yyjson_locate_pos("\n", 1, 0, &line, &col, &chr));
    yy_assert(line == 1 && col == 1 && chr == 0);
    yy_assert(yyjson_locate_pos("\n", 1, 1, &line, &col, &chr));
    yy_assert(line == 2 && col == 1 && chr == 1);
    yy_assert(yyjson_locate_pos("\n\n", 2, 1, &line, &col, &chr));
    yy_assert(line == 2 && col == 1 && chr == 1);
    yy_assert(yyjson_locate_pos("\n\n", 2, 2, &line, &col, &chr));
    yy_assert(line == 3 && col == 1 && chr == 2);

    // -------------------------------------------------------------------------
    // 1 line.
    str = "abc";
    len = strlen(str);
    for (pos = 0; pos <= len; pos++) {
        yy_assert(yyjson_locate_pos(str, len, pos, &line, &col, &chr));
        yy_assert(line == 1 && col == pos + 1 && chr == pos);
    }

    // -------------------------------------------------------------------------
    // 2 lines.
    str = "abc\ndef";
    len = strlen(str);
    for (pos = 0; pos <= len; pos++) {
        yy_assert(yyjson_locate_pos(str, len, pos, &line, &col, &chr));
        if (pos <= 3) {
            yy_assert(line == 1 && col == pos + 1 && chr == pos);
        } else {
            yy_assert(line == 2 && col == pos - 4 + 1 && chr == pos);
        }
    }

    // -------------------------------------------------------------------------
    // 3 lines.
    str = "abc\ndef\nghijklmn";
    len = strlen(str);
    for (pos = 0; pos <= len; pos++) {
        yy_assert(yyjson_locate_pos(str, len, pos, &line, &col, &chr));
        if (pos <= 3) {
            yy_assert(line == 1 && col == pos + 1 && chr == pos);
        } else if (pos <= 7) {
            yy_assert(line == 2 && col == pos - 4 + 1 && chr == pos);
        } else {
            yy_assert(line == 3 && col == pos - 8 + 1 && chr == pos);
        }
    }

    // -------------------------------------------------------------------------
    // Unicode.
    str = "abcé果😀"; // 1-4 byte UTF-8
    len = strlen(str);
    for (pos = 0; pos <= len; pos++) {
        size_t pos_uni = pos;
        if (4 <= pos && pos <= 5) pos_uni = 4;
        if (6 <= pos && pos <= 8) pos_uni = 5;
        if (9 <= pos && pos <= 12) pos_uni = 6;
        yy_assert(yyjson_locate_pos(str, len, pos, &line, &col, &chr));
        yy_assert(line == 1 && col == pos_uni + 1 && chr == pos_uni);
    }
    str = "abcdef"; // invalid UTF-8
    len = strlen(str);
    char buf[7] = { 0 };
    memcpy(buf, str, len + 1);
    buf[1] = 0x80;
    buf[2] = 0xF8;
    for (pos = 0; pos <= len; pos++) {
        yy_assert(yyjson_locate_pos(buf, len, pos, &line, &col, &chr));
        yy_assert(line == 1 && col == pos + 1 && chr == pos);
    }
    // UTF-8 BOM.
    buf[0] = 0xEF;
    buf[1] = 0xBB;
    buf[2] = 0xBF;
    for (pos = 0; pos <= len; pos++) {
        yy_assert(yyjson_locate_pos(buf, len, pos, &line, &col, &chr));
        if (pos < 3) {
            // Don't allow BOM, pos should always be 0.
            yy_assert(line == 1 && col == (pos ? 2 : 1) && chr == (pos ? 1 : 0));
        } else {
            // Allow BOM, don't count BOM as a character.
            size_t pos_uni = pos - 3;
            yy_assert(line == 1 && col == pos_uni + 1 && chr == pos_uni);
        }
    }

    // Invalid / truncated UTF-8 with newlines.
    str = "\xF0\n\n\nx";
    yy_assert(yyjson_locate_pos(str, 5, 5, &line, &col, &chr));
    yy_assert(line == 4 && col == 2 && chr == 5);

    str = "\xF0\x9F\x98\nx";
    yy_assert(yyjson_locate_pos(str, 5, 3, &line, &col, &chr));
    yy_assert(line == 1 && col == 2 && chr == 1);
    yy_assert(yyjson_locate_pos(str, 5, 5, &line, &col, &chr));
    yy_assert(line == 2 && col == 2 && chr == 3);

    str = "\xC0\x80\xC2" "é";
    yy_assert(yyjson_locate_pos(str, 5, 5, &line, &col, &chr));
    yy_assert(line == 1 && col == 5 && chr == 4);

#if !YYJSON_DISABLE_READER && !YYJSON_DISABLE_NON_STANDARD && \
    !YYJSON_DISABLE_UTF8_VALIDATION
    {
        yyjson_read_err err;
        str = "[\"\xF0\"\n\n\n@]";
        len = strlen(str);
        yyjson_doc *doc = yyjson_read_opts((char *)str, len,
                                           YYJSON_READ_ALLOW_INVALID_UNICODE,
                                           NULL, &err);
        yy_assert(doc == NULL && err.pos == 7);
        yy_assert(err.code == YYJSON_READ_ERROR_UNEXPECTED_CHARACTER);
        yy_assert(yyjson_locate_pos(str, len, err.pos, &line, &col, &chr));
        yy_assert(line == 4 && col == 1 && chr == 7);
    }
#endif
}



yy_test_case(test_err_code) {
    test_read_err_code();
    test_write_err_code();
    test_locate_pos();
}
