#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define YYJSON_INCR_MAX_INPUT_SIZE 8192

/*----------------------------------------------------------------------------*/

/* Print a message and abort, so that the fuzzer reports the input. */
#define fuzz_assert(expr, msg) do { \
    if (!(expr)) { \
        fprintf(stderr, "incremental read differs: %s\n", msg); \
        abort(); \
    } \
} while (0)

/* The document must be the same as the one from a single yyjson_read(). */
static void compare_doc(yyjson_doc *full, yyjson_doc *incr) {
    size_t full_len = 0, incr_len = 0;
    char *full_str = yyjson_write(full, YYJSON_WRITE_NOFLAG, &full_len);
    char *incr_str = yyjson_write(incr, YYJSON_WRITE_NOFLAG, &incr_len);
    size_t i, count = yyjson_doc_get_val_count(incr);
    yyjson_val *val = yyjson_doc_get_root(incr);
    if (full_str && incr_str) {
        fuzz_assert(full_len == incr_len &&
                    memcmp(full_str, incr_str, full_len) == 0, "value");
    }
    fuzz_assert(yyjson_doc_get_read_size(full) ==
                yyjson_doc_get_read_size(incr), "read size");
    fuzz_assert(yyjson_doc_get_val_count(full) == count, "value count");
    /* raw numbers must be null-terminated, values are stored in a row */
    for (i = 0; i < count; i++, val++) {
        if (yyjson_is_raw(val)) {
            fuzz_assert(yyjson_get_raw(val)[yyjson_get_len(val)] == '\0',
                        "raw terminator");
        }
    }
    free(full_str);
    free(incr_str);
}

/* Read the same input again in chunks, the chunk sizes depend on `seed`. */
static void test_chunks(const uint8_t *data, size_t size,
                        yyjson_read_flag flg, uint32_t seed) {
    yyjson_read_err err;
    yyjson_incr_state *state;
    yyjson_doc *full, *incr = NULL;
    size_t len = 0;
    char *buf = (char *)malloc(size + YYJSON_PADDING_SIZE);
    if (!buf) return;
    memcpy(buf, data, size);

    full = yyjson_read_opts(buf, size, flg & ~YYJSON_READ_INSITU, NULL, NULL);
    state = yyjson_incr_new(buf, size, flg, NULL);
    if (!state) goto done;

    memset(&err, 0, sizeof(err));
    while (!incr && len < size) {
        seed = seed * 1103515245 + 12345;
        len += 1 + (seed >> 16) % ((seed >> 30) ? 4 : 64);
        if (len > size) len = size;
        incr = yyjson_incr_read(state, len, &err);
        if ((flg & YYJSON_READ_INSITU) && len < size) {
            /* unread input must not be changed */
            fuzz_assert(memcmp(buf + len, data + len, size - len) == 0,
                        "unread input");
        }
        if (!incr && err.code != YYJSON_READ_ERROR_MORE) break;
    }

    if (full && incr) {
        compare_doc(full, incr);
    } else if (incr) {
        fuzz_assert(false, "accepted invalid JSON");
    } else if (full) {
        /* a long number may be rejected when it is split, see #334 */
        fuzz_assert(err.code == YYJSON_READ_ERROR_INVALID_NUMBER && len < size,
                    "rejected valid JSON");
    }

done:
    yyjson_doc_free(incr);
    yyjson_incr_free(state);
    yyjson_doc_free(full);
    free(buf);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yyjson_read_flag flg;
    uint32_t seed;

    if (size < 4 || size > YYJSON_INCR_MAX_INPUT_SIZE) return 0;
    flg = data[0] & (YYJSON_READ_INSITU |
                     YYJSON_READ_STOP_WHEN_DONE |
                     YYJSON_READ_NUMBER_AS_RAW |
                     YYJSON_READ_BIGNUM_AS_RAW);
    seed = (uint32_t)data[1] | ((uint32_t)data[2] << 8);
    test_chunks(data + 3, size - 3, flg, seed);
    return 0;
}
