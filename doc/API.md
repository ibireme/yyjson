API {#api}
===

This document contains all the API usage and examples for the yyjson library.


# API Design

## API prefix

All public functions and structs are prefixed with `yyjson_`, and all constants are prefixed with `YYJSON_`.


## API for DOM and streaming

The library provides two ways to work with JSON:

| | DOM | Streaming |
|--|-----|-----------|
| Read | `yyjson_read*` | `yyjson_sr_*` |
| Write / build | `yyjson_write*` | `yyjson_sw_*` |
| Memory | Grows with document size | Can stay constant as the document grows |
| Access | Random access after parsing | Forward-only, one pass |

Use the DOM API when you need random access or need to modify the document.<br/>
Use the streaming API to read selected values in one pass or write JSON without building a document. See "Streaming JSON" for details.

## API for DOM data

The library has 2 types of data structures: immutable and mutable:

|          | Immutable  | Mutable        |
|----------|------------|----------------|
| Document | yyjson_doc | yyjson_mut_doc |
| Value    | yyjson_val | yyjson_mut_val |

When reading a JSON, yyjson returns immutable documents and values.<br/>
When building a JSON, yyjson creates mutable documents and values.<br/>
The document holds the memory for all its JSON values and strings.<br/>

For most immutable APIs, you can just add a `mut` after `yyjson_` to get the mutable version, for example:
```c
char *yyjson_write(yyjson_doc *doc, ...);
char *yyjson_mut_write(yyjson_mut_doc *doc, ...);

bool yyjson_is_str(const yyjson_val *val);
bool yyjson_mut_is_str(const yyjson_mut_val *val);
```

The library also provides some functions to convert values between immutable and mutable:<br/>

```c
// doc -> mut_doc
yyjson_mut_doc *yyjson_doc_mut_copy(const yyjson_doc *doc, ...);
// val -> mut_val
yyjson_mut_val *yyjson_val_mut_copy(const yyjson_val *val, ...);

// mut_doc -> doc
yyjson_doc *yyjson_mut_doc_imut_copy(const yyjson_mut_doc *doc, ...);
// mut_val -> val
yyjson_doc *yyjson_mut_val_imut_copy(const yyjson_mut_val *val, ...);
```

## API for DOM string
The library supports strings with or without null-terminator (`\0`).<br/>
When you need to use a string without a null-terminator or when you explicitly know the length of the string, you can use the function that ends with `n`, for example:
```c
// null-terminator is required
bool yyjson_equals_str(const yyjson_val *val, const char *str);
// null-terminator is optional
bool yyjson_equals_strn(const yyjson_val *val, const char *str, size_t len);
```

When creating JSON, yyjson treats strings as constants for better performance. However, if your string will be modified, you should use a function with a `cpy` to copy the string to the document, for example:
```c
// reference only, null-terminated is required
yyjson_mut_val *yyjson_mut_str(yyjson_mut_doc *doc, const char *str);
// reference only, null-terminator is optional
yyjson_mut_val *yyjson_mut_strn(yyjson_mut_doc *doc, const char *str, size_t len);

// copied, null-terminated is required
yyjson_mut_val *yyjson_mut_strcpy(yyjson_mut_doc *doc, const char *str);
// copied, null-terminator is optional
yyjson_mut_val *yyjson_mut_strncpy(yyjson_mut_doc *doc, const char *str, size_t len);
```



---------------

# Reading JSON
The library provides 5 functions for reading JSON.<br/>
Each function accepts an input of UTF-8 data or a file,<br/>
returns a document if successful or `NULL` if it fails.

## Read JSON from string
The `dat` should be a UTF-8 string, null-terminator is not required.<br/>
The `len` is the byte length of `dat`.<br/>
The `flg` is reader flag, pass 0 if you don't need it, see `reader flag` for details.<br/>
Returns `NULL` if `dat` is NULL or `len` is 0.

```c
yyjson_doc *yyjson_read(const char *dat,
                        size_t len,
                        yyjson_read_flag flg);
```
Sample code:

```c
const char *str = "[1,2,3,4]";
yyjson_doc *doc = yyjson_read(str, strlen(str), 0);
if (doc) {...}
yyjson_doc_free(doc);
```

## Read JSON from file

The `path` is the JSON file path. This should be a null-terminated string using the system's native encoding.<br/>
The `flg` is reader flag, pass 0 if you don't need it, see `reader flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>
Returns `NULL` if `path` is NULL or invalid.

```c
yyjson_doc *yyjson_read_file(const char *path,
                             yyjson_read_flag flg,
                             const yyjson_alc *alc,
                             yyjson_read_err *err);
```

Sample code:

```c
yyjson_doc *doc = yyjson_read_file("/tmp/test.json", 0, NULL, NULL);
if (doc) {...}
yyjson_doc_free(doc);
```

## Read JSON from file pointer

The `fp` is file pointer. The data will be read from the current position of the FILE to the end.<br/>
The `flg` is reader flag, pass 0 if you don't need it, see `reader flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>
Returns `NULL` if `fp` is NULL or invalid.

```c
yyjson_doc *yyjson_read_fp(FILE *fp,
                           yyjson_read_flag flg,
                           const yyjson_alc *alc,
                           yyjson_read_err *err);
```

Sample code:

```c
FILE *fp = fdopen(fd, "rb"); // POSIX file descriptor (fd)
yyjson_doc *doc = yyjson_read_fp(fp, 0, NULL, NULL);
if (fp) fclose(fp);
if (doc) {...}
yyjson_doc_free(doc);
```

## Read JSON with options
The `dat` should be a UTF-8 string, you can pass a const string if you don't use `YYJSON_READ_INSITU` flag.<br/>
The `len` is the `dat`'s length in bytes.<br/>
The `flg` is reader flag, pass 0 if you don't need it, see `reader flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>

```c
yyjson_doc *yyjson_read_opts(char *dat,
                             size_t len,
                             yyjson_read_flag flg,
                             const yyjson_alc *alc,
                             yyjson_read_err *err);
```

Sample code:

```c
const char *dat = your_file.bytes;
size_t len = your_file.size;

yyjson_read_flag flg = YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_INF_AND_NAN;
yyjson_doc *doc = yyjson_read_opts((char *)dat, len, flg, NULL, NULL);

if (doc) {...}

yyjson_doc_free(doc);
```

## Read JSON incrementally

Reading a very large JSON document can freeze the program for a short while. If
this is not acceptable, incremental reading can be used.

Incremental reading is recommended only for large documents and only when the
program needs to be responsive. Incremental reading is slightly slower than
`yyjson_read()` and `yyjson_read_opts()`.

Note: The incremental JSON reader only supports standard JSON.
Flags for non-standard features (e.g. comments, trailing commas) are ignored.

To read a large JSON document incrementally:

1. Call `yyjson_incr_new()` to create the state for incremental reading.
2. Call `yyjson_incr_read()` repeatedly.
3. Call `yyjson_incr_free()` to free the state.

### Create the state for incremental reading

The `buf` should be a UTF-8 string, null-terminator is not required.
You can pass a const string if you don't use the `YYJSON_READ_INSITU` flag.
In this case, cast it to `char *` when calling `yyjson_incr_new()`; the input is copied and is not modified.<br/>
The `buf_len` is the length of `buf` in bytes.
The `flg` is reader flag. Pass 0 if you don't need it. See reader flag for details.
The `alc` is memory allocator, pass NULL if you don't need it. See `memory allocator` for details.<br/>

The function returns a new state, or NULL if memory allocation fails.

```c
yyjson_incr_state *yyjson_incr_new(char *buf, size_t buf_len, yyjson_read_flag flg, const yyjson_alc *alc);
```

### Perform incremental read

Performs incremental read of up to `len` bytes.

The `state` for incremental reading is created using `yyjson_incr_new()`.<br/>
The `len` is the maximum number of bytes to read, counting from the start of the JSON data.<br/>
The `err` is a pointer to receive the error information. Required.<br/>

The function returns a document object when the reading is complete and NULL otherwise.
If `err->code` is set to `YYJSON_READ_ERROR_MORE`, it indicates that parsing is not yet complete.
Then, increase `len` by some kilobytes and call this function again.
Continue increasing `len` until `len == buf_len` (the total length of the input buffer) or until an error other than `YYJSON_READ_ERROR_MORE` is returned.

Note: Parsing in very small increments is not efficient.
An increment of several kilobytes or megabytes is recommended.

```c
yyjson_doc *yyjson_incr_read(yyjson_incr_state *state, size_t len, yyjson_read_err *err);
```

### Free the state used for incremental reading

Free the `state` created by `yyjson_incr_new()`.

```c
void yyjson_incr_free(yyjson_incr_state *state);
```

### Sample code

```c
const char *dat = your_file.bytes;
size_t len = your_file.size;

yyjson_read_flag flg = YYJSON_READ_NOFLAG;
yyjson_incr_state *state = yyjson_incr_new((char *)dat, len, flg, NULL);
yyjson_doc *doc;
yyjson_read_err err;
size_t read_so_far = 0;
do {
    read_so_far += 100000;
    if (read_so_far > len)
        read_so_far = len;
    doc = yyjson_incr_read(state, read_so_far, &err);
    if (err.code != YYJSON_READ_ERROR_MORE)
        break;
} while (read_so_far < len);
yyjson_incr_free(state);

if (doc != NULL) { ... }

yyjson_doc_free(doc);
```

## Reader error handling

When reading JSON fails, and you need error information, you can pass a `yyjson_read_err` pointer to the `yyjson_read_xxx()` functions to receive the error details.

Sample code:
```c
char *dat = ...;
size_t dat_len = ...;
yyjson_read_err err;
yyjson_doc *doc = yyjson_read_opts(dat, dat_len, 0, NULL, &err);

if (!doc) {
    printf("read error: %s, code: %u at byte position: %lu\n",
            err.msg, err.code, err.pos);
    // printed:
    // read error: trailing comma is not allowed, code: 7, at byte position: 40
}

yyjson_doc_free(doc);
```

The `pos` in the error information indicates the byte position where the error occurred. If you need the line and column number of the error, you can use the `yyjson_locate_pos()` function. Note that `line` and `column` start from 1, while `character` starts from 0. All values are calculated based on Unicode characters to ensure compatibility with various text editors.

Sample code:
```c
char *dat = ...;
size_t dat_len = ...;
yyjson_read_err err = ...;

size_t line, col, chr;
if (yyjson_locate_pos(dat, dat_len, err.pos, &line, &col, &chr)) {
    printf("error at line: %lu, column: %lu, character index: %lu\n",
           line, col, chr);
    // printed:
    // error at line: 3, column: 5, character index: 32
}
```

The complete list of error codes (`yyjson_read_code`):

| Code | Name | Description |
|------|------|-------------|
| 0 | `YYJSON_READ_SUCCESS` | Success, no error. |
| 1 | `YYJSON_READ_ERROR_INVALID_PARAMETER` | Invalid parameter, such as NULL input string or 0 input length. |
| 2 | `YYJSON_READ_ERROR_MEMORY_ALLOCATION` | Memory allocation failure. |
| 3 | `YYJSON_READ_ERROR_EMPTY_CONTENT` | Input JSON string is empty. |
| 4 | `YYJSON_READ_ERROR_UNEXPECTED_CONTENT` | Unexpected content after document end, such as `[123]abc`. |
| 5 | `YYJSON_READ_ERROR_UNEXPECTED_END` | Unexpected end of input; the parsed part is valid, such as `[123`. |
| 6 | `YYJSON_READ_ERROR_UNEXPECTED_CHARACTER` | Unexpected character inside the document, such as `[abc]`. |
| 7 | `YYJSON_READ_ERROR_JSON_STRUCTURE` | Invalid JSON structure, such as `[1,]`. |
| 8 | `YYJSON_READ_ERROR_INVALID_COMMENT` | Invalid comment (deprecated, mapped to `UNEXPECTED_END`). |
| 9 | `YYJSON_READ_ERROR_INVALID_NUMBER` | Invalid number, such as `123.e12` or `000`. |
| 10 | `YYJSON_READ_ERROR_INVALID_STRING` | Invalid string, such as an invalid escape sequence. |
| 11 | `YYJSON_READ_ERROR_LITERAL` | Invalid JSON literal, such as `truu`. |
| 12 | `YYJSON_READ_ERROR_FILE_OPEN` | Failed to open a file. |
| 13 | `YYJSON_READ_ERROR_FILE_READ` | Failed to read a file. |
| 14 | `YYJSON_READ_ERROR_MORE` | Incomplete input during incremental parsing; state is preserved for continuation. |
| 15 | `YYJSON_READ_ERROR_DEPTH` | Nesting depth exceeded the reader's effective limit. |
| 16 | `YYJSON_READ_ERROR_VALUE_LENGTH` | A value is longer than the limit of `yyjson_sr_opts.max_val_len`. |
| 17 | `YYJSON_READ_ERROR_BUFFER_LIMIT` | The streaming reader buffer is too small (a fixed pool is used up). |
| 18 | `YYJSON_READ_ERROR_STREAMING_IO` | A streaming input callback or file read failed. |

## Reader flag
The library provides a set of flags for JSON reader.<br/>

You can use a single flag, or combine multiple flags with bitwise `|` operator.<br/>

Non-standard flags (such as `YYJSON_READ_JSON5`) have no performance impact when reading standard JSON input.

### **YYJSON_READ_NOFLAG = 0**

This is the default flag for JSON reader (RFC-8259 or ECMA-404 compliant):

- Read positive integer as `uint64_t`.
- Read negative integer as `int64_t`.
- Read floating-point number as `double` with correct rounding.
- Read integer which cannot fit in `uint64_t` or `int64_t` as `double`.
- Report error if double number is infinity.
- Report error if string contains invalid UTF-8 character or BOM.
- Report error on trailing commas, comments, `Inf` and `NaN` literals.

### **YYJSON_READ_INSITU**
Read the input data in-situ.<br/>

This option allows the reader to modify and use the input data to store string values, which can slightly improve reading speed. The caller must keep the input data until the document is freed. The input data and at least `YYJSON_PADDING_SIZE` bytes after it must be writable. The input length does not include the padding.

Sample code:

```c
size_t dat_len = ...;
char *buf = malloc(dat_len + YYJSON_PADDING_SIZE); // reserve input padding
read_from_socket(buf, ...);
memset(buf + dat_len, 0, YYJSON_PADDING_SIZE); // set zero padding after data

yyjson_doc *doc = yyjson_read_opts(buf, dat_len, YYJSON_READ_INSITU, NULL, NULL);
if (doc) {...}
yyjson_doc_free(doc);
free(buf); // the input data should be freed after the document.
```

### **YYJSON_READ_STOP_WHEN_DONE**
Stop parsing when reaching the end of a JSON document instead of issuing an error if there's additional content after it.<br/>

This option is useful for parsing small pieces of JSON within larger data, such as [NDJSON](https://en.wikipedia.org/wiki/JSON_streaming).<br/>

Sample code:

```c
// Single file with multiple JSON, such as:
// [1,2,3] [4,5,6] {"a":"b"}

size_t file_size = ...;
char *dat = malloc(file_size + YYJSON_PADDING_SIZE);
your_read_file(dat, file);
memset(dat + file_size, 0, YYJSON_PADDING_SIZE); // add padding

char *hdr = dat;
char *end = dat + file_size;
yyjson_read_flag flg = YYJSON_READ_INSITU | YYJSON_READ_STOP_WHEN_DONE;

while (true) {
    yyjson_doc *doc = yyjson_read_opts(hdr, end - hdr, flg, NULL, NULL);
    if (!doc) break;
    your_doc_process(doc);
    hdr += yyjson_doc_get_read_size(doc); // move to next position
    yyjson_doc_free(doc);
}
free(dat);
```

### **YYJSON_READ_ALLOW_TRAILING_COMMAS**
Allow a single trailing comma at the end of an object or array (non-standard), for example:

```
{
    "a": 1,
    "b": 2,
}

[
    "a",
    "b",
]
```

### **YYJSON_READ_ALLOW_COMMENTS**
Allow C-style single-line and multi-line comments (non-standard), for example:

```
{
    "name": "Harry", // single-line comment
    "id": /* multi-line comment */ 123
}
```

### **YYJSON_READ_ALLOW_INF_AND_NAN**
Allow nan/inf number or case-insensitive literal (non-standard), for example:

```
{
    "large": 123e999,
    "nan1": NaN,
    "nan2": nan,
    "inf1": Inf,
    "inf2": -Infinity
}
```

### **YYJSON_READ_NUMBER_AS_RAW**
Read all numbers as raw strings without parsing.

This flag is useful if you want to handle number parsing yourself.
You can use the following functions to extract raw strings:
```c
bool yyjson_is_raw(const yyjson_val *val);
const char *yyjson_get_raw(const yyjson_val *val);
size_t yyjson_get_len(const yyjson_val *val);
```

### **YYJSON_READ_BIGNUM_AS_RAW**
Read big numbers as raw strings.

This flag is useful if you want to parse these big numbers yourself.
These big numbers include integers that cannot be represented by `int64_t` and `uint64_t`, and floating-point numbers that cannot be represented by finite `double`.

Note that this flag will be overridden by `YYJSON_READ_NUMBER_AS_RAW` flag.

### **YYJSON_READ_ALLOW_INVALID_UNICODE**
Allow reading invalid unicode when parsing string values (non-standard),
for example:
```
"\x80xyz"
"\xF0\x81\x81\x81"
```
This flag permits invalid characters to appear in the string values, but it still reports errors for invalid escape sequences. It does not impact the performance of correctly encoded strings.

***Warning***: when using this option, be aware that strings within JSON values may contain incorrect encoding, so you need to handle these strings carefully to avoid security risks.

### **YYJSON_READ_ALLOW_BOM**
Allow UTF-8 BOM and skip it before parsing if any (non-standard).

### **YYJSON_READ_ALLOW_EXT_NUMBER**
Allow extended number formats (non-standard):
- Hexadecimal numbers, such as `0x7B`.
- Numbers with leading or trailing decimal point, such as `.123`, `123.`.
- Numbers with a leading plus sign, such as `+123`.

### **YYJSON_READ_ALLOW_EXT_ESCAPE**
Allow extended escape sequences in strings (non-standard):
- Additional escapes: `\a`, `\e`, `\v`, ``\'``, `\?`, `\0`.
- Hex escapes: `\xNN`, such as `\x7B`.
- Line continuation: backslash followed by line terminator sequences.
- Unknown escape: if backslash is followed by an unsupported character,
    the backslash will be removed and the character will be kept as-is.
    However, `\1`-`\9` will still trigger an error.

### **YYJSON_READ_ALLOW_EXT_WHITESPACE**
Allow extended whitespace characters (non-standard):
- Vertical tab `\v` and form feed `\f`.
- Line separator `\u2028` and paragraph separator `\u2029`.
- Non-breaking space `\xA0`.
- Byte order mark: `\uFEFF`.
- Other Unicode characters in the Zs (Separator, space) category.

### **YYJSON_READ_ALLOW_SINGLE_QUOTED_STR**
Allow strings enclosed in single quotes (non-standard), such as ``'ab'``.

### **YYJSON_READ_ALLOW_UNQUOTED_KEY**
Allow object keys without quotes (non-standard), such as `{a:1,b:2}`.
This extends the ECMAScript IdentifierName rule by allowing any
non-whitespace character with code point above `U+007F`.

### **YYJSON_READ_ALLOW_UNESCAPED_CTRL**
Allow unescaped control characters `U+0000` to `U+001F` in strings,
except for LF and CR (non-standard).

### **YYJSON_READ_JSON5**
Allow JSON5 format, see: https://json5.org.

This flag supports all JSON5 features with some additional extensions:
- Accepts more escape sequences than JSON5 (e.g. `\a`, `\e`).
- Unquoted keys are not limited to ECMAScript IdentifierName.
- Allow case-insensitive `NaN`, `Inf` and `Infinity` literals.

For example:
```json
{
    /* JSON5 example */
    id: 123,
    name: 'Harry',
    color: 0x66CCFF,
    min: .001,
    max: Inf,
    data: '\x00\xAA\xFF',
}
```

---------------
# Writing JSON
The library provides 5 sets of functions for writing JSON.<br/>
Each function accepts an input of JSON document or root value, and returns a UTF-8 string or file.

## Write JSON to string
The `doc/val` is the JSON document or root value. If it is NULL, returns NULL.<br/>
The `flg` is writer flag, pass 0 if you don't need it, see `writer flag` for details.<br/>
The `len` is a pointer to receive output length (not including the
    null-terminator), pass NULL if you don't need it.<br/>
This function returns a new JSON string, or NULL if an error occurs.<br/>
The string is encoded as UTF-8 with a null-terminator. <br/>
You should use `free()` or `alc->free()` to release it when it's no longer needed.

```c
// doc -> str
char *yyjson_write(const yyjson_doc *doc, yyjson_write_flag flg, size_t *len);
// mut_doc -> str
char *yyjson_mut_write(const yyjson_mut_doc *doc, yyjson_write_flag flg, size_t *len);
// val -> str
char *yyjson_val_write(const yyjson_val *val, yyjson_write_flag flg, size_t *len);
// mut_val -> str
char *yyjson_mut_val_write(const yyjson_mut_val *val, yyjson_write_flag flg, size_t *len);
```

Sample code 1:

```c
yyjson_doc *doc = yyjson_read("[1,2,3]", 7, 0);
char *json = yyjson_write(doc, YYJSON_WRITE_PRETTY, NULL);
printf("%s\n", json);
free(json);
```

Sample code 2:
```c
yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
yyjson_mut_val *arr = yyjson_mut_arr(doc);
yyjson_mut_doc_set_root(doc, arr);
yyjson_mut_arr_add_int(doc, arr, 1);
yyjson_mut_arr_add_int(doc, arr, 2);
yyjson_mut_arr_add_int(doc, arr, 3);

char *json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, NULL);
printf("%s\n", json);
free(json);
```

## Write JSON to file
The `path` is the output JSON file path. This should be a null-terminated string using the system's native encoding. If `path` is NULL or invalid, returns false. If the file is not empty, its content is discarded.<br/>
The `doc/val` is the JSON document or root value. If it is NULL, returns false.<br/>
The `flg` is writer flag, pass 0 if you don't need it, see `writer flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>
This function returns true on success, or false if an error occurs.<br/>

```c
// doc -> file
bool yyjson_write_file(const char *path, const yyjson_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// mut_doc -> file
bool yyjson_mut_write_file(const char *path, const yyjson_mut_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// val -> file
bool yyjson_val_write_file(const char *path, const yyjson_val *val, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// mut_val -> file
bool yyjson_mut_val_write_file(const char *path, const yyjson_mut_val *val, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
```

Sample code:

```c
yyjson_doc *doc = yyjson_read_file("/tmp/test.json", 0, NULL, NULL);
bool suc = yyjson_write_file("tmp/test.json", doc, YYJSON_WRITE_PRETTY, NULL, NULL);
if (suc) printf("OK");
```

## Write JSON to file pointer
The `fp` is the output file pointer. The data will be written to the current position of the file.<br/>
If `fp` is NULL or invalid, returns false.<br/>
The `doc/val` is the JSON document or root value. If it is NULL, returns false.<br/>
The `flg` is writer flag, pass 0 if you don't need it, see `writer flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>
This function returns true on success, or false if an error occurs.<br/>

```c
// doc -> file
bool yyjson_write_fp(FILE *fp, const yyjson_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// mut_doc -> file
bool yyjson_mut_write_fp(FILE *fp, const yyjson_mut_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// val -> file
bool yyjson_val_write_fp(FILE *fp, const yyjson_val *val, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
// mut_val -> file
bool yyjson_mut_val_write_fp(FILE *fp, const yyjson_mut_val *val, yyjson_write_flag flg, const yyjson_alc *alc, yyjson_write_err *err);
```

Sample code:

```c
FILE *fp = fdopen(fd, "wb"); // POSIX file descriptor (fd)
bool suc = yyjson_write_fp(fp, doc, YYJSON_WRITE_PRETTY, NULL, NULL);
if (fp) fclose(fp);
if (suc) printf("OK");
```

## Write JSON to buffer
The `buf` is the output buffer. If `buf` is NULL, returns 0.<br/>
The `buf_len` is the buffer length. If `buf_len` is too small, returns 0.<br/>
The `doc/val` is the JSON document or root value. If it is NULL, returns 0.<br/>
The `flg` is writer flag, pass 0 if you don't need it, see `writer flag` for details.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>
This function returns the number of bytes written (excluding the null terminator), or 0 on failure.<br/>

This function does not allocate memory, but the buffer must be larger than the final JSON size to allow temporary space.

 The extra space is needed temporarily for each value while it is written, and is reused for later values:
 - Number: `40`
 - String: `16 + (str_len * 6)`
 - Other values: `16`
 - Nesting depth: `16 * max_json_depth`

```c
// doc -> buffer
size_t yyjson_write_buf(char *buf, size_t buf_len, const yyjson_doc *doc, yyjson_write_flag flg, yyjson_write_err *err);
// mut_doc -> buffer
size_t yyjson_mut_write_buf(char *buf, size_t buf_len, const yyjson_mut_doc *doc, yyjson_write_flag flg, yyjson_write_err *err);
// val -> buffer
size_t yyjson_val_write_buf(char *buf, size_t buf_len, const yyjson_val *val, yyjson_write_flag flg, yyjson_write_err *err);
// mut_val -> buffer
size_t yyjson_mut_val_write_buf(char *buf, size_t buf_len, const yyjson_mut_val *val, yyjson_write_flag flg, yyjson_write_err *err);
```

Sample code:

```c
char buf[512];
size_t len = yyjson_write_buf(buf, sizeof(buf), doc, YYJSON_WRITE_PRETTY, NULL);
if (len > 0) printf("OK, output:\n%s\n", buf);
```


## Write JSON with options
The `doc/val` is the JSON document or root value. If it is NULL, returns NULL.<br/>
The `flg` is writer flag, pass 0 if you don't need it, see `writer flag` for details.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `memory allocator` for details.<br/>
The `len` is a pointer to receive output length (not including the
    null-terminator), pass NULL if you don't need it.<br/>
The `err` is a pointer to receive error message, pass NULL if you don't need it.<br/>

This function returns a new JSON string, or NULL if an error occurs.<br/>
The string is encoded as UTF-8 with a null-terminator. <br/>
You should use free() or alc->free() to release it when it's no longer needed.

```c
char *yyjson_write_opts(const yyjson_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, size_t *len, yyjson_write_err *err);

char *yyjson_mut_write_opts(const yyjson_mut_doc *doc, yyjson_write_flag flg, const yyjson_alc *alc, size_t *len, yyjson_write_err *err);

char *yyjson_val_write_opts(const yyjson_val *val, yyjson_write_flag flg, const yyjson_alc *alc, size_t *len, yyjson_write_err *err);

char *yyjson_mut_val_write_opts(const yyjson_mut_val *val, yyjson_write_flag flg, const yyjson_alc *alc, size_t *len, yyjson_write_err *err);
```

Sample code:

```c
yyjson_doc *doc = ...;

// init an allocator with stack memory
char buf[64 * 1024];
yyjson_alc alc;
yyjson_alc_pool_init(&alc, buf, sizeof(buf));

// write
size_t len;
yyjson_write_err err;
char *json = yyjson_write_opts(doc, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ESCAPE_UNICODE, &alc, &len, &err);

// get result
if (json) {
    printf("suc: %lu\n%s\n", len, json);
} else {
    printf("err: %u msg:%s\n", err.code, err.msg);
}
alc.free(alc.ctx, json);
```

The complete list of error codes (`yyjson_write_code`):

| Code | Name | Description |
|------|------|-------------|
| 0 | `YYJSON_WRITE_SUCCESS` | Success, no error. |
| 1 | `YYJSON_WRITE_ERROR_INVALID_PARAMETER` | Invalid parameter, such as NULL document. |
| 2 | `YYJSON_WRITE_ERROR_MEMORY_ALLOCATION` | Memory allocation failure. |
| 3 | `YYJSON_WRITE_ERROR_INVALID_VALUE_TYPE` | Invalid value type in JSON document. |
| 4 | `YYJSON_WRITE_ERROR_NAN_OR_INF` | NaN or Infinity number occurs. |
| 5 | `YYJSON_WRITE_ERROR_FILE_OPEN` | Failed to open a file. |
| 6 | `YYJSON_WRITE_ERROR_FILE_WRITE` | Failed to write a file. |
| 7 | `YYJSON_WRITE_ERROR_INVALID_STRING` | Invalid unicode in string. |
| 8 | `YYJSON_WRITE_ERROR_DEPTH` | Nesting depth exceeded the writer's effective limit. |
| 9 | `YYJSON_WRITE_ERROR_BUFFER_LIMIT` | The streaming writer's memory buffer is full, or its pool is too small. |
| 10 | `YYJSON_WRITE_ERROR_STREAMING_IO` | A streaming output callback reported an error. |


## Writer flag
The library provides a set of flags for JSON writer.<br/>
You can use a single flag, or combine multiple flags with bitwise `|` operator.

### **YYJSON_WRITE_NOFLAG = 0**
This is the default flag for JSON writer:

- Writes JSON in minified format.
- Reports an error on encountering `inf` or `nan` number.
- Reports an error on encountering invalid UTF-8 strings.
- Does not escape unicode or slashes.

### **YYJSON_WRITE_PRETTY**
Writes JSON with a pretty format using a 4-space indent.

### **YYJSON_WRITE_PRETTY_TWO_SPACES**
Writes JSON with a pretty format using a 2-space indent.
This flag will override `YYJSON_WRITE_PRETTY` flag.

### **YYJSON_WRITE_PRETTY_TABS**
Writes JSON with a pretty format using one tab per nesting level.
This flag will override `YYJSON_WRITE_PRETTY` and
`YYJSON_WRITE_PRETTY_TWO_SPACES` flags.

### **YYJSON_WRITE_ESCAPE_UNICODE**
Escape unicode as `\uXXXX`, making the output ASCII-only, for example:

```json
["Alizée, 😊"]
["Aliz\\u00E9e, \\uD83D\\uDE0A"]
```

### **YYJSON_WRITE_LOWERCASE_HEX**
Use lowercase hex digits in `\uXXXX` escape sequences instead of the default uppercase.
This applies to escaped control characters such as `\u001f`, and also to non-ASCII characters when `YYJSON_WRITE_ESCAPE_UNICODE` is set.

### **YYJSON_WRITE_TRAILING_COMMAS**
Writes a comma after the last element of each non-empty array and object.
This works with both minified and pretty output, for example:

```js
{"a":[1,2,],"b":{},}
```

```js
{
    "a": [
        1,
        2,
    ],
    "b": {},
}
```

Note that this output is **NOT** standard JSON and may be rejected by other JSON libraries.
It can be read back with `YYJSON_READ_ALLOW_TRAILING_COMMAS`.

### **YYJSON_WRITE_ESCAPE_SLASHES**
Escapes the forward slash character `/` as `\/`, for example:

```json
["https://github.com"]
["https:\/\/github.com"]
```

### **YYJSON_WRITE_ALLOW_INF_AND_NAN**
Writes inf/nan numbers as `Infinity` and `NaN` literals instead of reporting errors.<br/>

Note that this output is **NOT** standard JSON and may be rejected by other JSON libraries, for example:

```js
{"not_a_number":NaN,"large_number":Infinity}
```

### **YYJSON_WRITE_INF_AND_NAN_AS_NULL**
Writes inf/nan numbers as `null` literals instead of reporting errors.<br/>
This flag will override `YYJSON_WRITE_ALLOW_INF_AND_NAN` flag, for example:

```js
{"not_a_number":null,"large_number":null}
```

### **YYJSON_WRITE_ALLOW_INVALID_UNICODE**
Allows invalid unicode when encoding string values.

Invalid characters within string values will be copied byte by byte. If `YYJSON_WRITE_ESCAPE_UNICODE` flag is also set, invalid characters will be escaped as `\uFFFD` (replacement character).

This flag does not affect the performance of correctly encoded strings.

### **YYJSON_WRITE_NEWLINE_AT_END**
Adds a newline character `\n` at the end of the JSON.
This can be helpful for text editors or NDJSON.

### **YYJSON_WRITE_FP_TO_FLOAT**
Write floating-point numbers using single-precision (float).
This casts `double` to `float` before serialization.
This will produce shorter output, but may lose some precision.
This flag is ignored if `YYJSON_WRITE_FP_TO_FIXED(prec)` is also used.

### **YYJSON_WRITE_FP_TO_FIXED(prec)**
Write floating-point number using fixed-point notation.
This is similar to ECMAScript `Number.prototype.toFixed(prec)`,
but with trailing zeros removed. The `prec` ranges from 1 to 15.
This will produce shorter output but may lose some precision.



---------------
# Accessing JSON Document

## JSON Document

You can access the content of a document with the following functions:
```c
// Get the root value of this JSON document.
yyjson_val *yyjson_doc_get_root(const yyjson_doc *doc);

// Get how many bytes are read when parsing JSON.
// e.g. "[1,2,3]" returns 7.
size_t yyjson_doc_get_read_size(const yyjson_doc *doc);

// Get total value count in this JSON document.
// e.g. "[1,2,3]" returns 4 (1 array and 3 numbers).
size_t yyjson_doc_get_val_count(const yyjson_doc *doc);
```

A document holds all the memory for its internal values and strings. When you no longer need it, you should release the document and free up all the memory:
```c
// Free the document; if NULL is passed in, do nothing.
void yyjson_doc_free(yyjson_doc *doc);
```

## JSON Value

Each JSON Value has a type and subtype, as specified in the table:

| Type             | Subtype              |                         |
| ---------------- | -------------------- | ----------------------- |
| YYJSON_TYPE_NONE |                      | Invalid value           |
| YYJSON_TYPE_RAW  |                      | Raw string              |
| YYJSON_TYPE_NULL |                      | `null` literal          |
| YYJSON_TYPE_BOOL | YYJSON_SUBTYPE_FALSE | `false` literal         |
| YYJSON_TYPE_BOOL | YYJSON_SUBTYPE_TRUE  | `true` literal          |
| YYJSON_TYPE_NUM  | YYJSON_SUBTYPE_UINT  | `uint64_t` number       |
| YYJSON_TYPE_NUM  | YYJSON_SUBTYPE_SINT  | `int64_t` number        |
| YYJSON_TYPE_NUM  | YYJSON_SUBTYPE_REAL  | `double` number         |
| YYJSON_TYPE_STR  |                      | String value            |
| YYJSON_TYPE_STR  | YYJSON_SUBTYPE_NOESC | String value, no-escape |
| YYJSON_TYPE_ARR  |                      | Array value             |
| YYJSON_TYPE_OBJ  |                      | Object value            |

- `YYJSON_TYPE_NONE` means invalid value, it does not appear when the JSON is successfully parsed.
- `YYJSON_TYPE_RAW` only appears when the corresponding flag `YYJSON_READ_XXX_AS_RAW` is used.
- `YYJSON_SUBTYPE_NOESC` is used to optimize the writing speed of strings that do not need to be escaped. This subtype is used internally, and the user does not need to handle it.

The following functions can be used to determine the type of JSON value.

```c
// Returns the type and subtype of a JSON value.
// Returns 0 if `val` is NULL.
yyjson_type yyjson_get_type(const yyjson_val *val);
yyjson_subtype yyjson_get_subtype(const yyjson_val *val);

// Returns value's tag, see `Data Structures` doc for details.
uint8_t yyjson_get_tag(const yyjson_val *val);

// returns type description, such as:
// "null", "string", "array", "object", "true", "false",
// "uint", "sint", "real", "unknown"
const char *yyjson_get_type_desc(const yyjson_val *val);

// Returns true if the JSON value is specified type.
// Returns false if `val` is NULL or type does not match.
bool yyjson_is_null(const yyjson_val *val);  // null
bool yyjson_is_true(const yyjson_val *val);  // true
bool yyjson_is_false(const yyjson_val *val); // false
bool yyjson_is_bool(const yyjson_val *val);  // true/false
bool yyjson_is_uint(const yyjson_val *val);  // uint64_t
bool yyjson_is_sint(const yyjson_val *val);  // int64_t
bool yyjson_is_int(const yyjson_val *val);   // uint64_t/int64_t
bool yyjson_is_real(const yyjson_val *val);  // double
bool yyjson_is_num(const yyjson_val *val);   // uint64_t/int64_t/double
bool yyjson_is_str(const yyjson_val *val);   // string
bool yyjson_is_arr(const yyjson_val *val);   // array
bool yyjson_is_obj(const yyjson_val *val);   // object
bool yyjson_is_ctn(const yyjson_val *val);   // array/object
bool yyjson_is_raw(const yyjson_val *val);   // raw string
```

The following functions can be used to get the contents of the JSON value.

```c
// Returns the raw string, or NULL if `val` is not raw type.
const char *yyjson_get_raw(const yyjson_val *val);

// Returns bool value, or false if `val` is not bool type.
bool yyjson_get_bool(const yyjson_val *val);

// Returns uint64_t value (cast), or 0 if `val` is not uint/sint type.
uint64_t yyjson_get_uint(const yyjson_val *val);

// Returns int64_t value (cast), or 0 if `val` is not uint/sint type.
int64_t yyjson_get_sint(const yyjson_val *val);

// Returns int value (cast, may overflow), or 0 if `val` is not uint/sint type.
int yyjson_get_int(const yyjson_val *val);

// Returns double value, or 0 if `val` is not real type.
double yyjson_get_real(const yyjson_val *val);

// Returns double value (cast), or 0 if `val` is not uint/sint/real type.
double yyjson_get_num(const yyjson_val *val);

// Returns the string value, or NULL if `val` is not string type.
const char *yyjson_get_str(const yyjson_val *val);

// Returns the content length for raw/string/array/object values.
// Returns 0 if `val` is NULL. The return value is unspecified for other types.
size_t yyjson_get_len(const yyjson_val *val);

// Returns whether the value is equal to a string.
// Returns false if `val` is NULL or is not string.
bool yyjson_equals_str(const yyjson_val *val, const char *str);
bool yyjson_equals_strn(const yyjson_val *val, const char *str, size_t len);

// Returns whether two JSON values are equal (deep compare).
// Returns false if `lhs` or `rhs` is NULL.
// Note: result may be inaccurate if an object has duplicate keys.
// Warning: this function is recursive and may cause a stack overflow
//          if the object/array nesting level is too deep.
bool yyjson_equals(const yyjson_val *lhs, const yyjson_val *rhs);
bool yyjson_mut_equals(const yyjson_mut_val *lhs, const yyjson_mut_val *rhs);
```


The following functions can be used to modify the content of a JSON value.<br/>

Warning: For immutable documents, these functions will break the `immutable` convention, you should use this set of APIs with caution (e.g. make sure the document is only accessed in a single thread).

```c
// Set the value to new type and content.
// Returns false if `val` is NULL or is object or array.
bool yyjson_set_raw(yyjson_val *val, const char *raw, size_t len);
bool yyjson_set_null(yyjson_val *val);
bool yyjson_set_bool(yyjson_val *val, bool num);
bool yyjson_set_uint(yyjson_val *val, uint64_t num);
bool yyjson_set_sint(yyjson_val *val, int64_t num);
bool yyjson_set_int(yyjson_val *val, int64_t num);
bool yyjson_set_float(yyjson_val *val, float num);
bool yyjson_set_double(yyjson_val *val, double num);
bool yyjson_set_real(yyjson_val *val, double num);

// The string is not copied, should be held by caller.
bool yyjson_set_str(yyjson_val *val, const char *str);
bool yyjson_set_strn(yyjson_val *val, const char *str, size_t len);

// Mutable version (`yyjson_mut_set_*`).
// Returns false if `val` is NULL.
// Should not be used on an existing object or array.
bool yyjson_mut_set_raw(yyjson_mut_val *val, const char *raw, size_t len);
bool yyjson_mut_set_null(yyjson_mut_val *val);
bool yyjson_mut_set_bool(yyjson_mut_val *val, bool num);
bool yyjson_mut_set_uint(yyjson_mut_val *val, uint64_t num);
bool yyjson_mut_set_sint(yyjson_mut_val *val, int64_t num);
bool yyjson_mut_set_int(yyjson_mut_val *val, int64_t num);
bool yyjson_mut_set_float(yyjson_mut_val *val, float num);
bool yyjson_mut_set_double(yyjson_mut_val *val, double num);
bool yyjson_mut_set_real(yyjson_mut_val *val, double num);

// The string is not copied, should be held by caller.
bool yyjson_mut_set_str(yyjson_mut_val *val, const char *str);
bool yyjson_mut_set_strn(yyjson_mut_val *val, const char *str, size_t len);

// The string is copied into `doc` and held by it.
// Returns false on error. The value is unchanged on failure.
bool yyjson_mut_set_strcpy(yyjson_mut_val *val, const char *str, yyjson_mut_doc *doc);
bool yyjson_mut_set_strncpy(yyjson_mut_val *val, const char *str, size_t len, yyjson_mut_doc *doc);
```


## JSON Array

The following functions can be used to access a JSON array.<br/>

Note that accessing elements by index may take a linear search time. Therefore, if you need to iterate through an array, it is recommended to use the iterator API.

```c
// Returns the number of elements in this array.
// Returns 0 if `arr` is NULL or is not an array.
size_t yyjson_arr_size(const yyjson_val *arr);

// Returns the element at the specified position (linear search time).
// Returns NULL if `arr` is NULL, is not an array, or `idx` is out of bounds.
yyjson_val *yyjson_arr_get(const yyjson_val *arr, size_t idx);

// Returns the first element of this array (constant time).
// Returns NULL if `arr` is NULL, is not an array, or is empty.
yyjson_val *yyjson_arr_get_first(const yyjson_val *arr);

// Returns the last element of this array (linear search time).
// Returns NULL if `arr` is NULL, is not an array, or is empty.
yyjson_val *yyjson_arr_get_last(const yyjson_val *arr);
```

## JSON Array Iterator
There are two ways to traverse an array:<br/>

Sample code 1 (iterator API):
```c
yyjson_val *arr; // the array to be traversed

yyjson_val *val;
yyjson_arr_iter iter = yyjson_arr_iter_with(arr);
while ((val = yyjson_arr_iter_next(&iter))) {
    your_func(val);
}
```

Sample code 2 (foreach macro):
```c
yyjson_val *arr; // the array to be traversed

size_t idx, max;
yyjson_val *val;
yyjson_arr_foreach(arr, idx, max, val) {
    your_func(idx, val);
}
```
<br/>

There's also a mutable version of the API to traverse a mutable array:<br/>

Sample code 1 (mutable iterator API):
```c
yyjson_mut_val *arr; // the array to be traversed

yyjson_mut_val *val;
yyjson_mut_arr_iter iter = yyjson_mut_arr_iter_with(arr);
while ((val = yyjson_mut_arr_iter_next(&iter))) {
    if (your_val_is_unused(val)) {
        // you can remove current value inside iteration
        yyjson_mut_arr_iter_remove(&iter);
    }
}
```

Sample code 2 (mutable foreach macro):
```c
yyjson_mut_val *arr; // the array to be traversed

size_t idx, max;
yyjson_mut_val *val;
yyjson_mut_arr_foreach(arr, idx, max, val) {
    your_func(idx, val);
}
```


## JSON Object
The following functions can be used to access a JSON object.<br/>

Note that accessing elements by key may take a linear search time. Therefore, if you need to iterate through an object, it is recommended to use the iterator API.


```c
// Returns the number of key-value pairs in this object.
// Returns 0 if `obj` is NULL or is not an object.
size_t yyjson_obj_size(const yyjson_val *obj);

// Returns the value to which the specified key is mapped.
// Returns NULL if this object contains no mapping for the key.
yyjson_val *yyjson_obj_get(const yyjson_val *obj, const char *key);
yyjson_val *yyjson_obj_getn(const yyjson_val *obj, const char *key, size_t key_len);

// If the order of the object's keys is known at compile-time,
// you can use this method to avoid searching the entire object.
// e.g. { "x":1, "y":2, "z":3 }
yyjson_val *obj = ...;
yyjson_obj_iter iter = yyjson_obj_iter_with(obj);

yyjson_val *x = yyjson_obj_iter_get(&iter, "x");
yyjson_val *z = yyjson_obj_iter_get(&iter, "z");
```

## JSON Object Iterator
There are two ways to traverse an object:<br/>

Sample code 1 (iterator API):
```c
yyjson_val *obj; // the object to be traversed

yyjson_val *key, *val;
yyjson_obj_iter iter = yyjson_obj_iter_with(obj);
while ((key = yyjson_obj_iter_next(&iter))) {
    val = yyjson_obj_iter_get_val(key);
    your_func(key, val);
}
```

Sample code 2 (foreach macro):
```c
yyjson_val *obj; // this is your object

size_t idx, max;
yyjson_val *key, *val;
yyjson_obj_foreach(obj, idx, max, key, val) {
    your_func(key, val);
}
```
<br/>

There's also a mutable version of the API to traverse a mutable object:<br/>

Sample code 1 (mutable iterator API):
```c
yyjson_mut_val *obj; // the object to be traversed

yyjson_mut_val *key, *val;
yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(obj);
while ((key = yyjson_mut_obj_iter_next(&iter))) {
    val = yyjson_mut_obj_iter_get_val(key);
    if (your_key_is_unused(key)) {
        // you can remove current kv pair inside iteration
        yyjson_mut_obj_iter_remove(&iter);
    }
}
```

Sample code 2 (mutable foreach macro):
```c
yyjson_mut_val *obj; // the object to be traversed

size_t idx, max;
yyjson_mut_val *key, *val;
yyjson_mut_obj_foreach(obj, idx, max, key, val) {
    your_func(key, val);
}
```


---------------
# Creating JSON Document
The `yyjson_mut_doc` and related APIs are used to build JSON documents. <br/>

Please note that `yyjson_mut_doc` uses a **memory pool** to hold all strings and values. The pool can only be created, grown, or freed in its entirety. Therefore, `yyjson_mut_doc` is more suitable for write-once than mutation of an existing document.<br/>

JSON objects and arrays are composed of linked lists, so each `yyjson_mut_val` can only be added to one object or array.

Sample code:

```c
// Build this JSON:
//     {
//        "page": 123,
//        "names": [ "Harry", "Ron", "Hermione" ]
//     }

// Create a mutable document.
yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);

// Create an object, the value's memory is held by doc.
yyjson_mut_val *root = yyjson_mut_obj(doc);

// Create key and value, add to the root object.
yyjson_mut_val *key = yyjson_mut_str(doc, "page");
yyjson_mut_val *num = yyjson_mut_int(doc, 123);
yyjson_mut_obj_add(root, key, num);

// Create 3 string values, add to the array object.
yyjson_mut_val *names = yyjson_mut_arr(doc);
yyjson_mut_val *name1 = yyjson_mut_str(doc, "Harry");
yyjson_mut_val *name2 = yyjson_mut_str(doc, "Ron");
yyjson_mut_val *name3 = yyjson_mut_str(doc, "Hermione");
yyjson_mut_arr_append(names, name1);
yyjson_mut_arr_append(names, name2);
yyjson_mut_arr_append(names, name3);
yyjson_mut_obj_add(root, yyjson_mut_str(doc, "names"), names);

// ❌ Wrong! the value is already added to another container.
yyjson_mut_obj_add(root, key, name1);

// Set the document's root value.
yyjson_mut_doc_set_root(doc, root);

// Write to JSON string
const char *json = yyjson_mut_write(doc, 0, NULL);

// Free the memory of doc and all values created from this doc.
yyjson_mut_doc_free(doc);
```


## Mutable Document

The following functions are used to create, modify, copy, and destroy a JSON document.<br/>

```c
// Creates and returns a new mutable JSON document.
// Returns NULL on error (e.g. memory allocation failure).
// If `alc` is NULL, the default allocator will be used.
yyjson_mut_doc *yyjson_mut_doc_new(const yyjson_alc *alc);

// Delete the JSON document, free the memory of this doc
// and all values created from this doc
void yyjson_mut_doc_free(yyjson_mut_doc *doc);

// Set the internal memory pool size (string length and value count).
// It can be used to reserve memory for the next string and value creation.
bool yyjson_mut_doc_set_str_pool_size(yyjson_mut_doc *doc, size_t len);
bool yyjson_mut_doc_set_val_pool_size(yyjson_mut_doc *doc, size_t count);

// Get or set the root value of this JSON document.
yyjson_mut_val *yyjson_mut_doc_get_root(yyjson_mut_doc *doc);
void yyjson_mut_doc_set_root(yyjson_mut_doc *doc, yyjson_mut_val *root);

// Copies and returns a new mutable document/value from input.
// Returns NULL on error (e.g. memory allocation failure).

// doc -> mut_doc
yyjson_mut_doc *yyjson_doc_mut_copy(const yyjson_doc *doc, const yyjson_alc *alc);
// val -> mut_val
yyjson_mut_val *yyjson_val_mut_copy(yyjson_mut_doc *doc, const yyjson_val *val);
// mut_doc -> mut_doc
yyjson_mut_doc *yyjson_mut_doc_mut_copy(const yyjson_mut_doc *doc, const yyjson_alc *alc);
// mut_val -> mut_val
yyjson_mut_val *yyjson_mut_val_mut_copy(yyjson_mut_doc *doc, const yyjson_mut_val *val);
// mut_doc -> doc
yyjson_doc *yyjson_mut_doc_imut_copy(const yyjson_mut_doc *doc, const yyjson_alc *alc);
// mut_val -> doc
yyjson_doc *yyjson_mut_val_imut_copy(const yyjson_mut_val *val, const yyjson_alc *alc);
```

## JSON Value Creation
The following functions are used to create mutable JSON value,
the value's memory is held by the document.<br/>

```c
// Creates and returns a new value, returns NULL on error.
yyjson_mut_val *yyjson_mut_null(yyjson_mut_doc *doc);
yyjson_mut_val *yyjson_mut_true(yyjson_mut_doc *doc);
yyjson_mut_val *yyjson_mut_false(yyjson_mut_doc *doc);
yyjson_mut_val *yyjson_mut_bool(yyjson_mut_doc *doc, bool val);
yyjson_mut_val *yyjson_mut_uint(yyjson_mut_doc *doc, uint64_t num);
yyjson_mut_val *yyjson_mut_sint(yyjson_mut_doc *doc, int64_t num);
yyjson_mut_val *yyjson_mut_int(yyjson_mut_doc *doc, int64_t num);
yyjson_mut_val *yyjson_mut_float(yyjson_mut_doc *doc, float num);
yyjson_mut_val *yyjson_mut_double(yyjson_mut_doc *doc, double num);
yyjson_mut_val *yyjson_mut_real(yyjson_mut_doc *doc, double num);

// Creates a string value, the input string is NOT copied.
yyjson_mut_val *yyjson_mut_str(yyjson_mut_doc *doc, const char *str);
yyjson_mut_val *yyjson_mut_strn(yyjson_mut_doc *doc, const char *str, size_t len);

// Creates a string value, the input string is copied and held by the document.
yyjson_mut_val *yyjson_mut_strcpy(yyjson_mut_doc *doc, const char *str);
yyjson_mut_val *yyjson_mut_strncpy(yyjson_mut_doc *doc, const char *str, size_t len);
```


## JSON Array Creation
The following functions are used to create mutable JSON array.<br/>

```c
// Creates and returns an empty mutable array, returns NULL on error.
yyjson_mut_val *yyjson_mut_arr(yyjson_mut_doc *doc);

// Creates and returns a mutable array with a C array.
yyjson_mut_val *yyjson_mut_arr_with_bool(yyjson_mut_doc *doc, bool *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_sint(yyjson_mut_doc *doc, int64_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_uint(yyjson_mut_doc *doc, uint64_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_real(yyjson_mut_doc *doc, double *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_sint8(yyjson_mut_doc *doc, int8_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_sint16(yyjson_mut_doc *doc, int16_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_sint32(yyjson_mut_doc *doc, int32_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_sint64(yyjson_mut_doc *doc, int64_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_uint8(yyjson_mut_doc *doc, uint8_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_uint16(yyjson_mut_doc *doc, uint16_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_uint32(yyjson_mut_doc *doc, uint32_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_uint64(yyjson_mut_doc *doc, uint64_t *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_float(yyjson_mut_doc *doc, float *vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_double(yyjson_mut_doc *doc, double *vals, size_t count);
// sample code:
int32_t vals[3] = {-1, 0, 1};
yyjson_mut_val *arr = yyjson_mut_arr_with_sint32(doc, vals, 3);

// Creates and returns a mutable array with strings,
// the strings should be encoded as UTF-8.
yyjson_mut_val *yyjson_mut_arr_with_str(yyjson_mut_doc *doc, const char **vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_strn(yyjson_mut_doc *doc, const char **vals, const size_t *lens, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_strcpy(yyjson_mut_doc *doc, const char **vals, size_t count);
yyjson_mut_val *yyjson_mut_arr_with_strncpy(yyjson_mut_doc *doc, const char **vals, const size_t *lens, size_t count);
// sample code:
const char *strs[3] = {"Jan", "Feb", "Mar"};
yyjson_mut_val *arr = yyjson_mut_arr_with_str(doc, strs, 3);
```

## JSON Array Modification

The following functions are used to modify the contents of a JSON array.<br/>

```c
// Inserts a value into an array at a given index.
// Returns false on error (e.g. out of bounds).
// Note that this function takes a linear search time.
bool yyjson_mut_arr_insert(yyjson_mut_val *arr, yyjson_mut_val *val, size_t idx);

// Inserts a val at the end of the array, returns false on error.
bool yyjson_mut_arr_append(yyjson_mut_val *arr, yyjson_mut_val *val);

// Inserts a val at the head of the array, returns false on error.
bool yyjson_mut_arr_prepend(yyjson_mut_val *arr, yyjson_mut_val *val);

// Replaces a value at index and returns old value, returns NULL on error.
// Note that this function takes a linear search time.
yyjson_mut_val *yyjson_mut_arr_replace(yyjson_mut_val *arr, size_t idx, yyjson_mut_val *val);

// Removes and returns a value at index, returns NULL on error.
// Note that this function takes a linear search time.
yyjson_mut_val *yyjson_mut_arr_remove(yyjson_mut_val *arr, size_t idx);

// Removes and returns the first value in this array, returns NULL on error.
yyjson_mut_val *yyjson_mut_arr_remove_first(yyjson_mut_val *arr);

// Removes and returns the last value in this array, returns NULL on error.
yyjson_mut_val *yyjson_mut_arr_remove_last(yyjson_mut_val *arr);

// Removes all values within a specified range in the array.
// Note that this function takes a linear search time.
bool yyjson_mut_arr_remove_range(yyjson_mut_val *arr, size_t idx, size_t len);

// Removes all values in this array.
bool yyjson_mut_arr_clear(yyjson_mut_val *arr);

// Convenience API:
// Adds a value at the end of this array, returns false on error.
bool yyjson_mut_arr_add_val(yyjson_mut_val *arr, yyjson_mut_val *val);
bool yyjson_mut_arr_add_null(yyjson_mut_doc *doc, yyjson_mut_val *arr);
bool yyjson_mut_arr_add_true(yyjson_mut_doc *doc, yyjson_mut_val *arr);
bool yyjson_mut_arr_add_false(yyjson_mut_doc *doc, yyjson_mut_val *arr);
bool yyjson_mut_arr_add_bool(yyjson_mut_doc *doc, yyjson_mut_val *arr, bool val);
bool yyjson_mut_arr_add_uint(yyjson_mut_doc *doc, yyjson_mut_val *arr, uint64_t num);
bool yyjson_mut_arr_add_sint(yyjson_mut_doc *doc, yyjson_mut_val *arr, int64_t num);
bool yyjson_mut_arr_add_int(yyjson_mut_doc *doc, yyjson_mut_val *arr, int64_t num);
bool yyjson_mut_arr_add_float(yyjson_mut_doc *doc, yyjson_mut_val *arr, float num);
bool yyjson_mut_arr_add_double(yyjson_mut_doc *doc, yyjson_mut_val *arr, double num);
bool yyjson_mut_arr_add_real(yyjson_mut_doc *doc, yyjson_mut_val *arr, double num);
bool yyjson_mut_arr_add_str(yyjson_mut_doc *doc, yyjson_mut_val *arr, const char *str);
bool yyjson_mut_arr_add_strn(yyjson_mut_doc *doc, yyjson_mut_val *arr, const char *str, size_t len);
bool yyjson_mut_arr_add_strcpy(yyjson_mut_doc *doc, yyjson_mut_val *arr, const char *str);
bool yyjson_mut_arr_add_strncpy(yyjson_mut_doc *doc, yyjson_mut_val *arr, const char *str, size_t len);

// Convenience API:
// Creates and adds a new array at the end of the array.
// Returns the new array, or NULL on error.
yyjson_mut_val *yyjson_mut_arr_add_arr(yyjson_mut_doc *doc, yyjson_mut_val *arr);

// Convenience API:
// Creates and adds a new object at the end of the array.
// Returns the new object, or NULL on error.
yyjson_mut_val *yyjson_mut_arr_add_obj(yyjson_mut_doc *doc, yyjson_mut_val *arr);
```

## JSON Object Creation
The following functions are used to create mutable JSON object.<br/>

```c
// Creates and returns a mutable object, returns NULL on error.
yyjson_mut_val *yyjson_mut_obj(yyjson_mut_doc *doc);

// Creates and returns a mutable object with keys and values,
// returns NULL on error. The keys and values are NOT copied.
// The strings should be encoded as UTF-8 with null-terminator.
yyjson_mut_val *yyjson_mut_obj_with_str(yyjson_mut_doc *doc,
                                        const char **keys,
                                        const char **vals,
                                        size_t count);
// sample code:
const char *keys[] = {"name", "type", "id"};
const char *vals[] = {"Harry", "student", "123456"};
yyjson_mut_obj_with_str(doc, keys, vals, 3);

// Creates and returns a mutable object with key-value pairs,
// returns NULL on error. The keys and values are NOT copied.
// The strings should be encoded as UTF-8 with null-terminator.
yyjson_mut_val *yyjson_mut_obj_with_kv(yyjson_mut_doc *doc,
                                       const char **kv_pairs,
                                       size_t pair_count);
// sample code:
const char *pairs[] = {"name", "Harry", "type", "student", "id", "123456"};
yyjson_mut_obj_with_kv(doc, pairs, 3);
```

## JSON Object Modification
The following functions are used to modify the contents of a JSON object.<br/>

```c
// Adds a key-value pair at the end of the object.
// The key must be a string value.
// This function allows duplicate keys in one object.
bool yyjson_mut_obj_add(yyjson_mut_val *obj, yyjson_mut_val *key, yyjson_mut_val *val);

// Adds a key-value pair to the object.
// The key must be a string value.
// This function may remove all key-value pairs for the given key before adding.
// Note that this function takes a linear search time.
bool yyjson_mut_obj_put(yyjson_mut_val *obj, yyjson_mut_val *key, yyjson_mut_val *val);

// Removes a key-value pair from the object with a given key.
// Note that this function takes a linear search time.
bool yyjson_mut_obj_remove(yyjson_mut_val *obj, yyjson_mut_val *key);

// Removes all key-value pairs in this object.
bool yyjson_mut_obj_clear(yyjson_mut_val *obj);

// Convenience API:
// Adds a key-value pair at the end of the object. The key is not copied.
// Note that these functions allow duplicate keys in one object.
bool yyjson_mut_obj_add_null(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key);
bool yyjson_mut_obj_add_true(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key);
bool yyjson_mut_obj_add_false(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key);
bool yyjson_mut_obj_add_bool(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, bool val);
bool yyjson_mut_obj_add_uint(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, uint64_t val);
bool yyjson_mut_obj_add_sint(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int64_t val);
bool yyjson_mut_obj_add_int(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int64_t val);
bool yyjson_mut_obj_add_float(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, float val);
bool yyjson_mut_obj_add_double(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, double val);
bool yyjson_mut_obj_add_real(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, double val);
bool yyjson_mut_obj_add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *val);
bool yyjson_mut_obj_add_strn(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *val, size_t len);
bool yyjson_mut_obj_add_strcpy(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *val);
bool yyjson_mut_obj_add_strncpy(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *val, size_t len);
yyjson_mut_val *yyjson_mut_obj_add_arr(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *_key);
yyjson_mut_val *yyjson_mut_obj_add_obj(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *_key);

// Convenience API:
// Removes all key-value pairs for the given key.
// Note that this function takes a linear search time.
bool yyjson_mut_obj_remove_str(yyjson_mut_val *obj, const char *key);
bool yyjson_mut_obj_remove_strn(yyjson_mut_val *obj, const char *key, size_t len);

// Convenience API:
// Replaces all matching keys with the new key.
// Returns true if at least one key was renamed.
// This function takes a linear search time.
yyjson_api_inline bool yyjson_mut_obj_rename_key(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *new_key);
yyjson_api_inline bool yyjson_mut_obj_rename_keyn(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, size_t len, const char *new_key, size_t new_len);
```


---------------
# JSON Pointer and Patch

## JSON Pointer
The library supports querying JSON values using `JSON Pointer` ([RFC 6901](https://tools.ietf.org/html/rfc6901)).

```c
// `JSON pointer` is a null-terminated string.
yyjson_val *yyjson_ptr_get(const yyjson_val *val, const char *ptr);
yyjson_val *yyjson_doc_ptr_get(const yyjson_doc *doc, const char *ptr);
yyjson_mut_val *yyjson_mut_ptr_get(const yyjson_mut_val *val, const char *ptr);
yyjson_mut_val *yyjson_mut_doc_ptr_get(const yyjson_mut_doc *doc, const char *ptr);

// `JSON pointer` with string length, allow NUL (Unicode U+0000) characters inside.
yyjson_val *yyjson_ptr_getn(const yyjson_val *val, const char *ptr, size_t len);
yyjson_val *yyjson_doc_ptr_getn(const yyjson_doc *doc, const char *ptr, size_t len);
yyjson_mut_val *yyjson_mut_ptr_getn(const yyjson_mut_val *val, const char *ptr, size_t len);
yyjson_mut_val *yyjson_mut_doc_ptr_getn(const yyjson_mut_doc *doc, const char *ptr, size_t len);

// `JSON pointer` with string length, context and error information.
yyjson_val *yyjson_ptr_getx(const yyjson_val *val, const char *ptr, size_t len, yyjson_ptr_err *err);
yyjson_val *yyjson_doc_ptr_getx(const yyjson_doc *doc, const char *ptr, size_t len, yyjson_ptr_err *err);
yyjson_mut_val *yyjson_mut_ptr_getx(const yyjson_mut_val *val, const char *ptr, size_t len, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);
yyjson_mut_val *yyjson_mut_doc_ptr_getx(const yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);
```

For example, given the JSON document:
```json
{
    "size" : 3,
    "users" : [
        {"id": 1, "name": "Harry"},
        {"id": 2, "name": "Ron"},
        {"id": 3, "name": "Hermione"}
    ]
}
```
The following JSON strings evaluate to the accompanying values:

|Pointer|Matched Value|
|:--|:--|
| `""` | `the whole document` |
| `"/size"`| `3` |
| `"/users/0"` | `{"id": 1, "name": "Harry"}` |
| `"/users/1/name"` | `"Ron"` |
| `"/no_match"` | NULL |
| `"no_slash"` | NULL |
| `"/"` | NULL (match to empty key: root[""]) |

```c
yyjson_doc *doc = ...;
yyjson_val *val = yyjson_doc_ptr_get(doc, "/users/1/name");
printf("%s\n", yyjson_get_str(val)); // Ron

yyjson_ptr_err err;
yyjson_val *val2 = yyjson_doc_ptr_getx(doc, "/", 1, &err);
if (!val2) printf("err %d: %s\n", err.code, err.msg); // err 3: cannot be resolved
```

The library also supports modifying JSON values using `JSON Pointer`.
```c
// Add or insert a new value.
bool yyjson_mut_ptr_add(yyjson_mut_val *val, const char *ptr, yyjson_mut_val *new_val, yyjson_mut_doc *doc);
bool yyjson_mut_ptr_addn(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_mut_doc *doc);
bool yyjson_mut_ptr_addx(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_mut_doc *doc, bool create_parent, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

bool yyjson_mut_doc_ptr_add(yyjson_mut_doc *doc, const char *ptr, yyjson_mut_val *new_val);
bool yyjson_mut_doc_ptr_addn(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val);
bool yyjson_mut_doc_ptr_addx(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val, bool create_parent, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

// Set a new value (add if it doesn't exist, replace if it does).
bool yyjson_mut_ptr_set(yyjson_mut_val *val, const char *ptr, yyjson_mut_val *new_val, yyjson_mut_doc *doc);
bool yyjson_mut_ptr_setn(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_mut_doc *doc);
bool yyjson_mut_ptr_setx(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_mut_doc *doc, bool create_parent, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

bool yyjson_mut_doc_ptr_set(yyjson_mut_doc *doc, const char *ptr, yyjson_mut_val *new_val);
bool yyjson_mut_doc_ptr_setn(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val);
bool yyjson_mut_doc_ptr_setx(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val, bool create_parent, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

// Replace an existing value.
yyjson_mut_val *yyjson_mut_ptr_replace(yyjson_mut_val *val, const char *ptr, yyjson_mut_val *new_val);
yyjson_mut_val *yyjson_mut_ptr_replacen(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val);
yyjson_mut_val *yyjson_mut_ptr_replacex(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

yyjson_mut_val *yyjson_mut_doc_ptr_replace(yyjson_mut_doc *doc, const char *ptr, yyjson_mut_val *new_val);
yyjson_mut_val *yyjson_mut_doc_ptr_replacen(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val);
yyjson_mut_val *yyjson_mut_doc_ptr_replacex(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_mut_val *new_val, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

// Remove an existing value.
yyjson_mut_val *yyjson_mut_ptr_remove(yyjson_mut_val *val, const char *ptr);
yyjson_mut_val *yyjson_mut_ptr_removen(yyjson_mut_val *val, const char *ptr, size_t len);
yyjson_mut_val *yyjson_mut_ptr_removex(yyjson_mut_val *val, const char *ptr, size_t len, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);

yyjson_mut_val *yyjson_mut_doc_ptr_remove(yyjson_mut_doc *doc, const char *ptr);
yyjson_mut_val *yyjson_mut_doc_ptr_removen(yyjson_mut_doc *doc, const char *ptr, size_t len);
yyjson_mut_val *yyjson_mut_doc_ptr_removex(yyjson_mut_doc *doc, const char *ptr, size_t len, yyjson_ptr_ctx *ctx, yyjson_ptr_err *err);
```

For example:
```c
yyjson_mut_doc *doc = ...;
// doc: {"a":0,"b":[1,2,3]}

yyjson_mut_doc_ptr_set(doc, "/a", yyjson_mut_int(doc, 9));
// now: {"a":9,"b":[1,2,3]}

yyjson_mut_doc_ptr_add(doc, "/b/-", yyjson_mut_int(doc, 4));
// now: {"a":9,"b":[1,2,3,4]}

yyjson_mut_doc_ptr_remove(doc, "/b");
// now: {"a":9}
```

All the above functions ending with `x` can be used to get the result context `ctx`, and the error message `err`. For example:
```c
// doc: {"a":0,"b":[null,2,3]}
yyjson_mut_doc *doc = ...;

// get error code and message
yyjson_ptr_err err;
yyjson_mut_doc_ptr_setx(doc, "/b/99", 4, yyjson_mut_int(doc, 99), true, NULL, &err);
if (err.code) printf("err: %s\n", err.msg); // err: cannot resolve

// get target value's context
// perform some operations without reparsing the JSON Pointer
yyjson_mut_val *val = yyjson_mut_doc_ptr_getx(doc, "/b/0", 4, &ctx, &err);
if (yyjson_mut_is_null(val)) yyjson_ptr_ctx_remove(&ctx);
// now: {"a":0,"b":[2,3]}
```



## JSON Patch
The library supports JSON Patch (RFC 6902).
Specification and example: <https://tools.ietf.org/html/rfc6902>

Note that `copy` adds the existing value again, so the result can be deeper
and larger than the input. The deep-copy is recursive and may overflow the
stack if the object level is too deep.
```c
// Creates and returns a patched JSON value.
// Returns NULL if the patch could not be applied.
yyjson_mut_val *yyjson_patch(yyjson_mut_doc *doc,
                             const yyjson_val *orig,
                             const yyjson_val *patch,
                             yyjson_patch_err *err);

yyjson_mut_val *yyjson_mut_patch(yyjson_mut_doc *doc,
                                 const yyjson_mut_val *orig,
                                 const yyjson_mut_val *patch,
                                 yyjson_patch_err *err);
```


## JSON Merge Patch
The library supports JSON Merge Patch (RFC 7386).
Specification and example: <https://tools.ietf.org/html/rfc7386>

Note that duplicate keys are kept. A repeated key copies that member again.
Key lookup is linear, so merging two large objects is slow.
```c
// Creates and returns a merge-patched JSON value.
// Returns NULL if the patch could not be applied.
yyjson_mut_val *yyjson_merge_patch(yyjson_mut_doc *doc,
                                   const yyjson_val *orig,
                                   const yyjson_val *patch);

yyjson_mut_val *yyjson_mut_merge_patch(yyjson_mut_doc *doc,
                                       const yyjson_mut_val *orig,
                                       const yyjson_mut_val *patch);
```



---------------
# Streaming JSON

The streaming API reads and writes JSON one value at a time, without building a document.<br/>
You can skip the values you don't need, or write JSON directly to a buffer, file or callback.

It is well suited for large files, NDJSON, and one-pass data extraction.<br/>
Only standard JSON is supported (JSON5 is not supported).


## Quick start

Read an object from a JSON string. This works even if the keys are in a different order or there are extra fields:

```c
const char *json = "{\"title\":\"Up\",\"year\":2009,\"rating\":8.3}";
yyjson_sv key, title;
int64_t year = 0;
double rating = 0;

yyjson_sr sr;
yyjson_sr_init_mem(&sr, (char *)json, strlen(json), NULL, NULL);
yyjson_sr_obj_begin(&sr);
while (yyjson_sr_obj_next(&sr, &key)) {
    if (yyjson_sv_equals_str(key, "title")) {
        title = yyjson_sr_read_str(&sr);
        // use or copy the string before the next read call
        if (title.ptr) printf("title: %s\n", title.ptr);
    } else if (yyjson_sv_equals_str(key, "year")) {
        year = yyjson_sr_read_sint(&sr);
    } else if (yyjson_sv_equals_str(key, "rating")) {
        rating = yyjson_sr_read_real(&sr);
    }
    // unread values will be skipped on the next obj_next()
}
yyjson_sr_obj_end(&sr);

if (yyjson_sr_finish(&sr)) {
    // no error
    printf("year: %d, rating: %.1f\n", (int)year, rating);
}
yyjson_sr_free(&sr);
```

Write an object to a dynamic memory buffer:

```c
yyjson_sw sw;
yyjson_sw_init_dyn(&sw, 0, NULL, NULL);
yyjson_sw_obj_begin(&sw);
yyjson_sw_obj_write_str(&sw, "title", "Up");
yyjson_sw_obj_write_sint(&sw, "year", 2009);
yyjson_sw_obj_write_real(&sw, "rating", 8.3);
yyjson_sw_obj_end(&sw);

if (yyjson_sw_finish(&sw)) {
    // {"title":"Up","year":2009,"rating":8.3}
    printf("%s\n", yyjson_sw_data(&sw, NULL));
}
yyjson_sw_free(&sw);
```

In the examples above, you only need to check the return value of `finish()`. The reader and writer keep the first error, even if initialization fails.


## Streaming reader

After initialization, the reader points to the root value. You can read the current value or enter an array or object with `arr_begin()` or `obj_begin()`.<br/>
Use `arr_next()` or `obj_next()` to move to the next element or member, or `obj_find()` to search forward for a key. If you haven't read the current value, these functions will skip it.

If initialization fails, the reader is left in an error state. Later calls will safely fail and keep the first error, so you can check `yyjson_sr_finish()` at the end instead of checking `init` right away.

### Initialize a reader from memory

The `src` should be a UTF-8 string, null-terminator is not required. Keep it valid until reading is finished.<br/>
By default `src` is not modified, so you can cast a `const char *` to `char *`. If `YYJSON_READ_INSITU` is set, `src` and `YYJSON_PADDING_SIZE` bytes after it must be writable.<br/>
The `len` is the byte length of `src`, not including padding.<br/>
The `opts` is reader options, pass NULL if you don't need it.<br/>
The `alc` is memory allocator, pass NULL if you don't need it, see `Streaming memory` for details.<br/>
Returns true on success, or false if an error occurs.

```c
bool yyjson_sr_init_mem(yyjson_sr *sr, char *src, size_t len,
                        const yyjson_sr_opts *opts, const yyjson_alc *alc);
```

### Initialize a reader from file pointer

The `fp` is the input file pointer. Reading starts from the current position of the file, and the file is not closed.<br/>
The `opts` and `alc` can be NULL to use the defaults.<br/>
Returns true on success, or false if an error occurs.

When reading from a pipe, `fread()` may wait for more data. For a pipe or socket, use `yyjson_sr_init_cb()` with a callback that returns as soon as data is available.

```c
bool yyjson_sr_init_fp(yyjson_sr *sr, FILE *fp,
                       const yyjson_sr_opts *opts, const yyjson_alc *alc);
```

Sample code:

```c
FILE *fp = fopen("/tmp/test.json", "rb");
yyjson_sr sr;
yyjson_sr_init_fp(&sr, fp, NULL, NULL);
// read JSON values from &sr ...
if (!yyjson_sr_finish(&sr)) {
    // handle read error
}
yyjson_sr_free(&sr);
if (fp) fclose(fp);
```

### Initialize a reader from callback

The `read` is a callback function used to fill the input buffer. It should write up to `cap` bytes into `dst` and return the number of bytes written. Return `0` at the end of input, or `(size_t)-1` if an error occurs.<br/>
The `ctx` is a user pointer passed to the callback.<br/>
The `opts` and `alc` can be NULL to use the defaults.<br/>
Returns true on success, or false if an error occurs.

```c
typedef size_t (*yyjson_sr_read_cb)(void *ctx, void *dst, size_t cap);

bool yyjson_sr_init_cb(yyjson_sr *sr, yyjson_sr_read_cb read, void *ctx,
                       const yyjson_sr_opts *opts, const yyjson_alc *alc);
```

Sample code:

```c
static size_t input_read(void *ctx, void *dst, size_t cap) {
    FILE *fp = (FILE *)ctx;
    size_t n = fread(dst, 1, cap, fp);
    if (n < cap && ferror(fp)) return (size_t)-1;
    return n;
}

yyjson_sr sr;
yyjson_sr_init_cb(&sr, input_read, stdin, NULL, NULL);
// read JSON values from &sr ...
if (!yyjson_sr_finish(&sr)) {
    // handle read error
}
yyjson_sr_free(&sr);
```

### Free the reader

Call `yyjson_sr_free()` to release the memory used by the reader when it is no longer needed. It is safe to call this after initialization fails, or to call it more than once. You should free the reader before initializing it again.

```c
void yyjson_sr_free(yyjson_sr *sr);
```

### Read arrays and objects

The following functions are used to read arrays and objects:

```c
// Begin reading an array or object.
bool yyjson_sr_arr_begin(yyjson_sr *sr);
bool yyjson_sr_obj_begin(yyjson_sr *sr);

// Move to the next element or member.
// Returns false when the container ends or if an error occurs.
// The `key` is unescaped and null-terminated.
bool yyjson_sr_arr_next(yyjson_sr *sr);
bool yyjson_sr_obj_next(yyjson_sr *sr, yyjson_sv *key);

// End reading an array or object. Any unread content will be skipped.
bool yyjson_sr_arr_end(yyjson_sr *sr);
bool yyjson_sr_obj_end(yyjson_sr *sr);

// Check the type of the current value from its first byte without consuming it.
// Returns YYJSON_TYPE_NONE if there is no value or on error.
// An invalid first byte also returns YYJSON_TYPE_NONE without setting an error.
yyjson_type yyjson_sr_peek_type(yyjson_sr *sr);
```

After calling `arr_begin()` or `obj_begin()`, loop with `arr_next()` or `obj_next()` until it returns false, then call `arr_end()` or `obj_end()`. You can use `yyjson_sr_has_err()` to check whether the loop ended normally or failed with an error.<br/>
If you do not read the current value, the next `next()` or `end()` call will skip it automatically.

Sample code 1 (sum an array):

```c
int64_t sum = 0;
yyjson_sr_arr_begin(&sr);
while (yyjson_sr_arr_next(&sr)) {
    sum += yyjson_sr_read_sint(&sr);
}
yyjson_sr_arr_end(&sr);
```

Sample code 2 (array with mixed types):

```c
yyjson_sr_arr_begin(&sr);
while (yyjson_sr_arr_next(&sr)) {
    switch (yyjson_sr_peek_type(&sr)) {
        case YYJSON_TYPE_STR: handle_str(yyjson_sr_read_str(&sr)); break;
        case YYJSON_TYPE_NUM: handle_num(yyjson_sr_read_real(&sr)); break;
        default: yyjson_sr_skip_val(&sr); break;
    }
}
yyjson_sr_arr_end(&sr);
```

### Read values

Strings and raw JSON text are returned as a `yyjson_sv` string view:

```c
typedef struct yyjson_sv {
    const char *ptr;
    size_t len;
} yyjson_sv;

yyjson_sv yyjson_sv_make(const char *str, size_t len);
bool yyjson_sv_equals(yyjson_sv a, yyjson_sv b);
bool yyjson_sv_equals_str(yyjson_sv sv, const char *str);
bool yyjson_sv_equals_strn(yyjson_sv sv, const char *str, size_t len);
```

The following functions read or skip the current value. On error, they return `0`, `false`, `{NULL, 0}`, or a `yyjson_val` with type `YYJSON_TYPE_NONE`:

```c
yyjson_sv yyjson_sr_read_str(yyjson_sr *sr);
uint64_t yyjson_sr_read_uint(yyjson_sr *sr);
int64_t yyjson_sr_read_sint(yyjson_sr *sr);
double yyjson_sr_read_real(yyjson_sr *sr);
bool yyjson_sr_read_bool(yyjson_sr *sr);
bool yyjson_sr_read_null(yyjson_sr *sr);

// Read a number or scalar into a DOM `yyjson_val`.
// You can inspect it with `yyjson_get_xxx()` and `yyjson_is_xxx()`.
yyjson_val yyjson_sr_read_num(yyjson_sr *sr);
yyjson_val yyjson_sr_read_scalar(yyjson_sr *sr);

// Read the current value as raw JSON text without parsing it.
yyjson_sv yyjson_sr_read_raw(yyjson_sr *sr);

// Skip the current value of any size and depth without extra memory.
bool yyjson_sr_skip_val(yyjson_sr *sr);
```

- `yyjson_sr_read_uint()` and `yyjson_sr_read_sint()` only accept integers in range, without a fraction or exponent (such as `1e2`). `yyjson_sr_read_uint()` does not accept a minus sign, even for `-0`.
- `yyjson_sr_read_real()` accepts both integers and floating-point numbers. Overflow to infinity will report an error.
- `yyjson_sr_read_bool()` returns `false` both for JSON `false` and on error. Check `yyjson_sr_has_err()` if you need to distinguish them.
- `yyjson_sr_read_scalar()` accepts any value except an array or object. Both `yyjson_sr_read_num()` and `yyjson_sr_read_scalar()` support `YYJSON_READ_NUMBER_AS_RAW` and `YYJSON_READ_BIGNUM_AS_RAW`.

Note: String and raw data returned by the reader, including the data in a `yyjson_val`, are valid until the reader advances or is freed. For example, use or copy the key returned by `obj_next()` before reading its value. Strings and keys are null-terminated, while raw data may not be null-terminated.

### Find object members

Choose the method that fits your JSON structure:

| Case | Recommended API |
|------|-----------------|
| Unknown key order or optional fields | `yyjson_sr_obj_next()` |
| Known key order and required fields | `yyjson_sr_obj_find()` or `yyjson_sr_obj_read_xxx()` |
| Large stream, complex random access per object | `yyjson_sr_read_raw()` with `yyjson_read_opts()` |

```c
// Find a member by key in the remaining members of the object.
// Returns false without setting an error if the key is not found.
bool yyjson_sr_obj_find(yyjson_sr *sr, const char *key);
bool yyjson_sr_obj_findn(yyjson_sr *sr, const char *key, size_t key_len);

// Find a required member in document order and read its value.
// Reports an error if the key is missing or the type does not match.
yyjson_sv yyjson_sr_obj_read_str(yyjson_sr *sr, const char *key);
uint64_t yyjson_sr_obj_read_uint(yyjson_sr *sr, const char *key);
int64_t yyjson_sr_obj_read_sint(yyjson_sr *sr, const char *key);
double yyjson_sr_obj_read_real(yyjson_sr *sr, const char *key);
bool yyjson_sr_obj_read_bool(yyjson_sr *sr, const char *key);
bool yyjson_sr_obj_read_null(yyjson_sr *sr, const char *key);
```

Both `obj_find()` and `obj_read_xxx()` only search forward and skip non-matching values. Use `obj_findn()` for keys that contain null bytes or are not null-terminated. If a key is not found, `obj_find()` moves to the end of the object. Therefore, do not call `obj_find()` multiple times to check several optional fields, because one missing field will skip everything after it. Use `yyjson_sr_obj_next()` in that case.

Sample code 1 (known key order):

```c
yyjson_sr_obj_begin(&sr);
yyjson_sv title = yyjson_sr_obj_read_str(&sr, "title");
if (title.ptr) printf("title: %s\n", title.ptr);
int64_t year = yyjson_sr_obj_read_sint(&sr, "year");
double rating = yyjson_sr_obj_read_real(&sr, "rating");
yyjson_sr_obj_end(&sr);
```

Sample code 2 (stream a large array and parse each object with DOM):

```c
char pool[8192];
yyjson_sr_arr_begin(&sr);
while (yyjson_sr_arr_next(&sr)) {
    // Read one object as raw JSON and parse it using a stack pool.
    yyjson_sv raw = yyjson_sr_read_raw(&sr);
    yyjson_alc alc;
    yyjson_alc_pool_init(&alc, pool, sizeof(pool));
    yyjson_doc *doc = yyjson_read_opts((char *)raw.ptr, raw.len, 0, &alc, NULL);
    if (doc) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        const char *title = yyjson_get_str(yyjson_obj_get(root, "title"));
        if (title) printf("title: %s\n", title);
        yyjson_doc_free(doc);
    }
}
yyjson_sr_arr_end(&sr);
```

### Read NDJSON and finish

```c
bool yyjson_sr_doc_next(yyjson_sr *sr);
bool yyjson_sr_finish(yyjson_sr *sr);
```

| Use case | `doc_next()` | `finish()` | Notes |
|----------|--------------|------------|-------|
| Single document | Not needed | Call at the end | Empty input is an error. Skips an unread root and checks that only whitespace remains. |
| NDJSON or multiple documents | Call in a `while` loop | Call after the loop | Empty input succeeds. Separate numbers with whitespace. |
| Stop reading early | Optional | Not needed | Just call `yyjson_sr_free()`. |

You can read the first document directly or call `doc_next()` to get it. If you call `doc_next()` again without reading the current document, the reader skips it. All containers must be closed before calling `doc_next()` or `finish()`.

Note: Skipped values are not fully validated, see `Streaming limitations`.

Sample code (NDJSON):

```c
const char *ndjson = "{\"a\":1}\n{\"a\":2}\n{\"a\":3}\n";
yyjson_sr sr;
yyjson_sr_init_mem(&sr, (char *)ndjson, strlen(ndjson), NULL, NULL);
while (yyjson_sr_doc_next(&sr)) {
    yyjson_sr_obj_begin(&sr);
    printf("a: %d\n", (int)yyjson_sr_obj_read_sint(&sr, "a"));
    yyjson_sr_obj_end(&sr);
}
if (!yyjson_sr_finish(&sr)) {
    // handle read error
}
yyjson_sr_free(&sr);
```

### Streaming reader options

```c
typedef struct yyjson_sr_opts {
    yyjson_read_flag flg;
    size_t max_depth;
    size_t max_val_len;
    size_t win_size;
} yyjson_sr_opts;
```

Pass NULL to use the default options. The options are copied at initialization.

- `flg`: Reader flags combined with `|`, or 0 for no flags. Supported flags are `YYJSON_READ_INSITU` for `init_mem()`, `YYJSON_READ_NUMBER_AS_RAW`, `YYJSON_READ_BIGNUM_AS_RAW`, and `YYJSON_READ_ALLOW_INVALID_UNICODE`. Other flags are ignored. Use `yyjson_sr_doc_next()` instead of `YYJSON_READ_STOP_WHEN_DONE`.
- `max_depth`: Max nesting depth, 0 means no limit. If `YYJSON_READER_DEPTH_LIMIT` is set, the smaller limit is used. Skipped containers are not counted.
- `max_val_len`: Max length of a single value in bytes, 0 means no limit. Strings and keys are counted after unescaping, while `yyjson_sr_read_raw()` counts the whole value in its original form. Skipped values are not counted, but keys visited during object search are checked.
- `win_size`: Max number of bytes requested from each read callback or copied from memory at a time. 0 uses the default, which is currently 16 KiB. Ignored for in-situ memory input. A value can span multiple reads.

Sample code:

```c
yyjson_sr_opts opts = {0};
opts.max_depth = 64;
opts.max_val_len = 1024 * 1024;
opts.win_size = 64 * 1024;

yyjson_sr sr;
yyjson_sr_init_fp(&sr, fp, &opts, NULL);
...
yyjson_sr_free(&sr);
```

### Streaming reader error handling

```c
// Returns true if an error has occurred.
bool yyjson_sr_has_err(const yyjson_sr *sr);

// Get the error details, returns YYJSON_READ_SUCCESS if there is no error.
yyjson_read_code yyjson_sr_get_err(const yyjson_sr *sr, yyjson_read_err *err);

// Returns the byte offset from the start of the input.
uint64_t yyjson_sr_pos(const yyjson_sr *sr);

// Returns the number of currently open arrays and objects.
size_t yyjson_sr_depth(const yyjson_sr *sr);

// Returns YYJSON_TYPE_ARR or YYJSON_TYPE_OBJ for the innermost open container,
// or YYJSON_TYPE_NONE outside a container or on error.
yyjson_type yyjson_sr_ctn_type(const yyjson_sr *sr);
```

The reader keeps the first error, and later read calls will fail until the reader is initialized again. Normal negative results such as `next()` at the end of a container, `find()` not found, `doc_next()` at EOF, or `peek_type()` with no value are not errors.

The reader uses the same `yyjson_read_err` as the DOM reader, see `Reader error handling` under `Reading JSON` for the full error code list. `YYJSON_READ_ERROR_VALUE_LENGTH`, `YYJSON_READ_ERROR_BUFFER_LIMIT`, and `YYJSON_READ_ERROR_STREAMING_IO` are only used by the streaming reader. `YYJSON_READ_ERROR_DEPTH` is also reported when `max_depth` is exceeded, and `yyjson_sr_obj_read_*()` reports `YYJSON_READ_ERROR_UNEXPECTED_CONTENT` when a required key is missing. On 32-bit platforms, use `yyjson_sr_pos()` for offsets larger than `SIZE_MAX`.

Sample code:

```c
if (!yyjson_sr_finish(&sr)) {
    yyjson_read_err err;
    yyjson_sr_get_err(&sr, &err);
    printf("read error: %s, code: %u at byte position: %llu\n",
           err.msg, err.code, (unsigned long long)yyjson_sr_pos(&sr));
}
```


## Streaming writer

The writer outputs arrays and objects with `arr_begin()` / `arr_end()` and `obj_begin()` / `obj_end()`, and writes values with `write_xxx()` or `obj_write_xxx()`. Commas, colons, and indents are written automatically.

If initialization fails, the writer is left in an error state. Later calls will safely fail and keep the first error, so you can check `yyjson_sw_finish()` at the end instead of checking `init` right away.

### Initialize a writer to dynamic memory

The `init_cap` is the initial buffer capacity in bytes, including the null-terminator. Pass 0 to use the default.<br/>
The `opts` and `alc` can be NULL to use the defaults.<br/>
Returns true on success, or false if an error occurs.

The buffer grows as needed, except when using a pool (see `Streaming memory`).<br/>
After `yyjson_sw_finish()` succeeds, `yyjson_sw_data()` returns the null-terminated JSON string. The string is valid until you free the writer or take ownership of the buffer with `yyjson_sw_take()`.<br/>
The `len` is a pointer to receive the output length in bytes (excluding the null-terminator), pass NULL if you don't need it.<br/>
Use `free()` or `alc->free()` to release the buffer returned by `yyjson_sw_take()`.

```c
bool yyjson_sw_init_dyn(yyjson_sw *sw, size_t init_cap,
                        const yyjson_sw_opts *opts, const yyjson_alc *alc);

const char *yyjson_sw_data(const yyjson_sw *sw, size_t *len);
char *yyjson_sw_take(yyjson_sw *sw, size_t *len);
```

Sample code (take ownership of the output string):

```c
yyjson_sw sw;
yyjson_sw_init_dyn(&sw, 0, NULL, NULL);
yyjson_sw_obj_begin(&sw);
yyjson_sw_obj_write_str(&sw, "status", "ok");
yyjson_sw_obj_end(&sw);
size_t len;
char *json = yyjson_sw_finish(&sw) ? yyjson_sw_take(&sw, &len) : NULL;
yyjson_sw_free(&sw);
if (json) {
    printf("%s\n", json);
    free(json);
}
```

### Initialize a writer to a fixed buffer

The `buf` is the output buffer, and `cap` is its capacity in bytes.<br/>
The `opts` is writer options, pass NULL if you don't need it.<br/>
Returns true on success, or false if an error occurs.

This function does not allocate memory. The output and the container stack share `buf`, so `cap` must be at least the output length plus 1 byte for the null-terminator. If the buffer is too small, the writer reports `YYJSON_WRITE_ERROR_BUFFER_LIMIT`.<br/>
When `yyjson_sw_finish()` succeeds, `buf` is null-terminated. Use `yyjson_sw_len()` to get the length, excluding the null-terminator.

```c
bool yyjson_sw_init_buf(yyjson_sw *sw, void *buf, size_t cap,
                        const yyjson_sw_opts *opts);
```

Sample code:

```c
char buf[256];
yyjson_sw sw;
yyjson_sw_init_buf(&sw, buf, sizeof(buf), NULL);
yyjson_sw_obj_begin(&sw);
yyjson_sw_obj_write_str(&sw, "status", "ok");
yyjson_sw_obj_end(&sw);
if (yyjson_sw_finish(&sw)) {
    printf("%s\n", buf);
}
```

### Initialize a writer to file pointer

The `fp` is the output file pointer. Data is written from the current position of the file, and the file is not closed. Check `fflush()` or `fclose()` after `yyjson_sw_finish()` to catch stdio write errors.<br/>
The `opts` and `alc` can be NULL to use the defaults.<br/>
Returns true on success, or false if an error occurs.

```c
bool yyjson_sw_init_fp(yyjson_sw *sw, FILE *fp,
                       const yyjson_sw_opts *opts, const yyjson_alc *alc);
```

Sample code:

```c
FILE *fp = fopen("/tmp/out.json", "wb");
yyjson_sw sw;
yyjson_sw_init_fp(&sw, fp, NULL, NULL);
yyjson_sw_obj_begin(&sw);
yyjson_sw_obj_write_str(&sw, "status", "ok");
yyjson_sw_obj_end(&sw);
bool ok = yyjson_sw_finish(&sw);
yyjson_sw_free(&sw);
if (fp && fclose(fp) != 0) ok = false;
if (!ok) {
    // handle write error
}
```

### Initialize a writer to callback

The `write` is a callback function to receive output bytes. The writer buffers output and passes at most `win_size` bytes per call. The callback should return true if all `len` bytes were written.<br/>
The `ctx` is a user pointer passed to the callback.<br/>
The `opts` and `alc` can be NULL to use the defaults.<br/>
Returns true on success, or false if an error occurs.

```c
typedef bool (*yyjson_sw_write_cb)(void *ctx, const void *src, size_t len);

bool yyjson_sw_init_cb(yyjson_sw *sw, yyjson_sw_write_cb write, void *ctx,
                       const yyjson_sw_opts *opts, const yyjson_alc *alc);
```

Sample code:

```c
static bool output_write(void *ctx, const void *src, size_t len) {
    return fwrite(src, 1, len, (FILE *)ctx) == len;
}

yyjson_sw sw;
yyjson_sw_init_cb(&sw, output_write, stdout, NULL, NULL);
yyjson_sw_arr_begin(&sw);
for (size_t i = 0; i < count; i++) {
    yyjson_sw_write_uint(&sw, values[i]);
}
yyjson_sw_arr_end(&sw);
if (!yyjson_sw_finish(&sw)) {
    // handle write error
}
yyjson_sw_free(&sw);
```

### Free the writer

Call `yyjson_sw_free()` to release the memory used by the writer. It is safe to call this after initialization fails, or to call it more than once. You should free the writer before initializing it again.<br/>
This function does not free a buffer taken with `yyjson_sw_take()`. For `yyjson_sw_init_buf()`, this call is optional and `buf` is not freed.

```c
void yyjson_sw_free(yyjson_sw *sw);
```

### Write values

Keys and strings should be null-terminated UTF-8 strings. To pass a string with its length, use a function ending with `n`. For a key with an explicit length, use `yyjson_sw_write_keyn()` followed by a value.<br/>
Invalid UTF-8 in a key or string reports `YYJSON_WRITE_ERROR_INVALID_STRING` unless `YYJSON_WRITE_ALLOW_INVALID_UNICODE` is set.

```c
// Containers
bool yyjson_sw_arr_begin(yyjson_sw *sw);
bool yyjson_sw_arr_end(yyjson_sw *sw);
bool yyjson_sw_obj_begin(yyjson_sw *sw);
bool yyjson_sw_obj_end(yyjson_sw *sw);

// Write an object key. Exactly one value must follow.
bool yyjson_sw_write_key(yyjson_sw *sw, const char *key);
bool yyjson_sw_write_keyn(yyjson_sw *sw, const char *key, size_t len);

// Write values
bool yyjson_sw_write_str(yyjson_sw *sw, const char *str);
bool yyjson_sw_write_strn(yyjson_sw *sw, const char *str, size_t len);
bool yyjson_sw_write_uint(yyjson_sw *sw, uint64_t val);
bool yyjson_sw_write_sint(yyjson_sw *sw, int64_t val);
bool yyjson_sw_write_real(yyjson_sw *sw, double val);
bool yyjson_sw_write_bool(yyjson_sw *sw, bool val);
bool yyjson_sw_write_null(yyjson_sw *sw);

// Write a number or scalar from a `yyjson_val` (from `sr_read_*` or DOM).
bool yyjson_sw_write_num(yyjson_sw *sw, const yyjson_val *num);
bool yyjson_sw_write_scalar(yyjson_sw *sw, const yyjson_val *val);

// Write one complete raw JSON value as it is, without validation or escaping.
bool yyjson_sw_write_raw(yyjson_sw *sw, const char *raw);
bool yyjson_sw_write_rawn(yyjson_sw *sw, const char *raw, size_t len);

// Write an object key and a scalar value in one call.
bool yyjson_sw_obj_write_str(yyjson_sw *sw, const char *key, const char *str);
// The `len` is the byte length of `str`. The `key` should be null-terminated.
bool yyjson_sw_obj_write_strn(yyjson_sw *sw, const char *key,
                              const char *str, size_t len);
bool yyjson_sw_obj_write_uint(yyjson_sw *sw, const char *key, uint64_t val);
bool yyjson_sw_obj_write_sint(yyjson_sw *sw, const char *key, int64_t val);
bool yyjson_sw_obj_write_real(yyjson_sw *sw, const char *key, double val);
bool yyjson_sw_obj_write_bool(yyjson_sw *sw, const char *key, bool val);
bool yyjson_sw_obj_write_null(yyjson_sw *sw, const char *key);
```

Calling a function in the wrong place, such as writing a value without a key inside an object or writing a second root without `doc_end()`, reports `YYJSON_WRITE_ERROR_INVALID_PARAMETER`.<br/>
`yyjson_sw_write_num()` accepts uint, sint, real and RAW numbers. RAW must contain one complete JSON number and is written without validation.<br/>
`yyjson_sw_write_scalar()` accepts null, boolean, number, string and RAW values.

Sample code (nested object and array):

```c
yyjson_sw_obj_begin(&sw);
yyjson_sw_obj_write_str(&sw, "name", "alice");
yyjson_sw_obj_write_bool(&sw, "active", true);
yyjson_sw_write_key(&sw, "scores");
yyjson_sw_arr_begin(&sw);
yyjson_sw_write_uint(&sw, 95);
yyjson_sw_write_uint(&sw, 88);
yyjson_sw_arr_end(&sw);
yyjson_sw_obj_end(&sw);
// {"name":"alice","active":true,"scores":[95,88]}
```

### Write NDJSON, flush and finish

```c
bool yyjson_sw_flush(yyjson_sw *sw);
bool yyjson_sw_doc_end(yyjson_sw *sw);
bool yyjson_sw_finish(yyjson_sw *sw);
```

| Use case | `doc_end()` | `flush()` | `finish()` |
|----------|-------------|-----------|------------|
| Single document | Not needed | Optional | Call at the end |
| NDJSON batch | Call after each root | Optional | Call after the last `doc_end()` |
| Live stream, line by line | Call after each root | Call after each `doc_end()` | Call at the end |
| Output may be empty | - | - | Initialize the writer on the first document. Calling `finish()` with no output is an error. |

- For NDJSON, use compact format without pretty flags. `yyjson_sw_doc_end()` writes a newline and allows another root value to be written.
- `yyjson_sw_flush()` sends buffered data to the callback. It does nothing when writing to memory. To flush a file, call `fflush(fp)` after `yyjson_sw_flush()`.
- Once you have written at least one value, always call `yyjson_sw_finish()` so any remaining buffered bytes are flushed and write errors are checked. If `YYJSON_WRITE_NEWLINE_AT_END` is set, `finish()` adds a newline only if `doc_end()` has not already written one. No more writes are allowed after `finish()`.

Sample code (NDJSON):

```c
yyjson_sw sw;
yyjson_sw_init_fp(&sw, stdout, NULL, NULL);
for (size_t i = 1; i <= 3; i++) {
    yyjson_sw_obj_begin(&sw);
    yyjson_sw_obj_write_uint(&sw, "a", i);
    yyjson_sw_obj_end(&sw);
    yyjson_sw_doc_end(&sw);
}
if (!yyjson_sw_finish(&sw)) {
    // handle write error
}
yyjson_sw_free(&sw);
// {"a":1}\n{"a":2}\n{"a":3}\n
```

### Streaming writer options

```c
typedef struct yyjson_sw_opts {
    yyjson_write_flag flg;
    size_t max_depth;
    size_t win_size;
} yyjson_sw_opts;
```

Pass NULL to use the default options. The options are copied at initialization.

- `flg`: Writer flags combined with `|`, or 0 for no flags. `YYJSON_WRITE_ALLOW_INF_AND_NAN` and `YYJSON_WRITE_TRAILING_COMMAS` are ignored. NaN and Infinity report an error unless `YYJSON_WRITE_INF_AND_NAN_AS_NULL` is set.
- `max_depth`: Max nesting depth, 0 means no limit. If `YYJSON_WRITER_DEPTH_LIMIT` is set, the smaller limit is used.
- `win_size`: Max number of bytes passed to each write callback. 0 uses the default, which is currently 16 KiB. Ignored by `yyjson_sw_init_dyn()` and `yyjson_sw_init_buf()`. A value can span multiple callbacks.

### Streaming writer error handling

```c
// Returns true if an error has occurred.
bool yyjson_sw_has_err(const yyjson_sw *sw);

// Get the error details, returns YYJSON_WRITE_SUCCESS if there is no error.
yyjson_write_code yyjson_sw_get_err(const yyjson_sw *sw, yyjson_write_err *err);

// Returns the total number of bytes written, including buffered data
// and excluding the null-terminator.
uint64_t yyjson_sw_len(const yyjson_sw *sw);

// Returns the number of currently open arrays and objects.
size_t yyjson_sw_depth(const yyjson_sw *sw);

// Returns YYJSON_TYPE_ARR or YYJSON_TYPE_OBJ for the innermost open container,
// or YYJSON_TYPE_NONE outside a container or on error.
yyjson_type yyjson_sw_ctn_type(const yyjson_sw *sw);
```

The writer keeps the first error, and later write calls will fail until the writer is initialized again. Error codes share `yyjson_write_err`, see `Write JSON with options` under `Writing JSON` for the full list. `YYJSON_WRITE_ERROR_BUFFER_LIMIT` and `YYJSON_WRITE_ERROR_STREAMING_IO` are only used by the streaming writer. `YYJSON_WRITE_ERROR_DEPTH` is also reported when `max_depth` is exceeded.


## Streaming memory

By default, the reader and writer grow the internal buffer as needed. `win_size` only limits the number of bytes passed to each callback or copied from memory at a time. With `yyjson_sw_init_buf()`, no memory is allocated.

If you want to use fixed memory, create a fresh pool allocator with `yyjson_alc_pool_init()` and pass it to each reader or writer. It will use the pool without growing:

```c
// Calculate the pool size for a reader.
size_t reader_pool_size = YYJSON_SR_POOL_SIZE(val_len, depth);

// Calculate the pool size for a writer with a callback or file.
size_t writer_pool_size = YYJSON_SW_POOL_SIZE(win_size, depth);
```

- For a reader, pass the max length of a value or key to read and the max nesting depth. Strings and keys use decoded length, while numbers and raw values use raw text length. When searching for `"id"`, the reader can skip values of any size, but each key it checks must fit in the pool. For in-situ memory input, only the stack needs space, so you can use `YYJSON_SR_POOL_SIZE(0, depth)`.
- For a writer with a callback or file, pass the output window size and the max nesting depth. Longer values are written in chunks. With `yyjson_sw_init_dyn()`, the writer uses the largest free block in the pool and ignores `init_cap`, so the full output and container stack must fit in it.
- These macros only calculate the pool size, and the sum must fit in `size_t`. Use `max_depth` and `max_val_len` to set limits. Setting a larger `win_size` or `max_val_len` does not enlarge a fixed pool.

Sample code (reader with fixed pool):

```c
enum { max_val_len = 1024, max_depth = 8 };
char buf[YYJSON_SR_POOL_SIZE(max_val_len, max_depth)];

yyjson_alc alc;
yyjson_alc_pool_init(&alc, buf, sizeof(buf));

yyjson_sr_opts opts = {0};
opts.max_val_len = max_val_len;
opts.max_depth = max_depth;

yyjson_sr sr;
yyjson_sr_init_cb(&sr, input_read, stdin, &opts, &alc);
...
yyjson_sr_free(&sr);
```

Sample code (writer with fixed pool):

```c
enum { win_size = 4096, max_depth = 8 };
char buf[YYJSON_SW_POOL_SIZE(win_size, max_depth)];

yyjson_alc alc;
yyjson_alc_pool_init(&alc, buf, sizeof(buf));

yyjson_sw_opts opts = {0};
opts.win_size = win_size;
opts.max_depth = max_depth;

yyjson_sw sw;
yyjson_sw_init_cb(&sw, output_write, stdout, &opts, &alc);
...
yyjson_sw_free(&sw);
```


## Transform a stream

You can use a reader and a writer together to filter or convert JSON without building a DOM. A `yyjson_val` returned by `yyjson_sr_read_scalar()` can be passed directly to `yyjson_sw_write_scalar()`. The example below copies selected scalar members from an object:

```c
yyjson_sr sr;
yyjson_sw sw;
yyjson_sv key;
yyjson_val val;

yyjson_sr_init_cb(&sr, input_read, stdin, NULL, NULL);
yyjson_sw_init_cb(&sw, output_write, stdout, NULL, NULL);

yyjson_sr_obj_begin(&sr);
yyjson_sw_obj_begin(&sw);
while (yyjson_sr_obj_next(&sr, &key)) {
    if (!key_is_wanted(key)) continue; // unread value is skipped automatically
    yyjson_sw_write_keyn(&sw, key.ptr, key.len);
    val = yyjson_sr_read_scalar(&sr);
    yyjson_sw_write_scalar(&sw, &val);
}
yyjson_sr_obj_end(&sr);
yyjson_sw_obj_end(&sw);

if (!yyjson_sr_finish(&sr)) {
    // handle read error
}
if (!yyjson_sw_finish(&sw)) {
    // handle write error
}
yyjson_sr_free(&sr);
yyjson_sw_free(&sw);
```

See `test/test_json_sax.c` for a full recursive example that handles nested JSON up to its depth limit.


## Streaming limitations

- Skipped values are not fully validated. Even mismatched brackets inside a skipped value may not be detected by `yyjson_sr_finish()`. To validate the whole document, read every key and value without using `yyjson_sr_read_raw()`, loop until `next()` returns false in each container, and check `finish()`. You can also use `yyjson_read()`.
- `yyjson_sr_read_raw()` returns a view of the JSON text without validating it. The writer copies raw JSON and RAW values without validation or escaping.
- The reader works in one pass and cannot go back.
- If a file write or write callback fails, bytes that were already written cannot be rolled back.
- A reader or writer is not thread-safe. Do not call back into it from its own callback, and do not use it after `free()` until it is initialized again.



---------------
# Number Processing

## Number reader
The library has a built-in high-performance number reader,<br/>
it will read numbers according to these rules by default:<br/>

* Positive integers are read as `uint64_t`. If an overflow occurs, it is converted to `double`.
* Negative integers are read as `int64_t`. If an overflow occurs, it is converted to `double`.
* Floating-point numbers are read as `double` with correct rounding.
* If a `double` number overflows (reaches infinity), an error is reported.
* If a number does not conform to the [JSON](https://www.json.org) standard, an error is reported.

There are 3 flags that can be used to adjust the number parsing strategy:

- `YYJSON_READ_ALLOW_INF_AND_NAN`: read nan/inf number or literal as `double` (non-standard).
- `YYJSON_READ_NUMBER_AS_RAW`: read all numbers as raw strings without parsing.
- `YYJSON_READ_BIGNUM_AS_RAW`: read big numbers (overflow or infinity) as raw strings without parsing.

See the `Reader flag` section for more details.

## Number writer
The library has a built-in high-performance number writer,<br/>
it will write numbers according to these rules by default:<br/>

* Positive integers are written without a sign.
* Negative integers are written with a negative sign.
* Floating-point numbers are written using the [ECMAScript format](https://www.ecma-international.org/ecma-262/11.0/index.html#sec-numeric-types-number-tostring), with the following modifications:
    * If the number is `Infinity` or `NaN`, an error is reported.
    * The negative sign of `-0.0` is preserved to maintain input information.
    * The positive sign in the exponent part is removed.
* The floating-point number writer will generate the shortest correctly rounded decimal representation.

There are several flags that can be used to adjust the number writing strategy:

- `YYJSON_WRITE_ALLOW_INF_AND_NAN` writes inf/nan numbers as `Infinity` and `NaN` literals without error (non-standard).
- `YYJSON_WRITE_INF_AND_NAN_AS_NULL` writes inf/nan numbers as `null` literal.
- `YYJSON_WRITE_FP_TO_FLOAT` writes real numbers as `float` instead of `double`.
- `YYJSON_WRITE_FP_TO_FIXED(prec)` writes real numbers using fixed-point notation.

See the `Writer flag` section for more details.

There are also some helper functions to control the output format of individual values:
- `yyjson_set_fp_to_float(yyjson_val *val, bool flt)` and `yyjson_mut_set_fp_to_float(yyjson_mut_val *val, bool flt)` write this real number with `float` or `double` precision.
- `yyjson_set_fp_to_fixed(yyjson_val *val, int prec)` and `yyjson_mut_set_fp_to_fixed(yyjson_mut_val *val, int prec)` write this real number using fixed-point notation, the prec should be in the range of 1 to 15.

## Number conversion function

There are also two utility functions that provide direct access to the library's internal number conversion logic.
They are intended for standalone use and typically do not allocate memory.
```c
// parse a number from string
const char *yyjson_read_number(const char *dat,
                               yyjson_val *val,
                               yyjson_read_flag flg,
                               const yyjson_alc *alc,
                               yyjson_read_err *err);
// write a number to string
char *yyjson_write_number(const yyjson_val *val, char *buf);
```



# Text Processing

## Character Encoding
By default, this library supports UTF-8 encoding without a BOM, as specified in [RFC 8259](https://datatracker.ietf.org/doc/html/rfc8259#section-8.1):

> JSON text exchanged between systems that are not part of a closed ecosystem MUST be encoded using UTF-8.
> Implementations MUST NOT add a byte order mark (U+FEFF) to the beginning of a networked-transmitted JSON text.

This library performs strict UTF-8 encoding validation on input strings by default. If an invalid character is encountered, an error will be reported.

To allow a BOM, use the `YYJSON_READ_ALLOW_BOM` or `YYJSON_READ_ALLOW_EXT_WHITESPACE` flags.

To allow invalid Unicode encoding, use the `YYJSON_READ_ALLOW_INVALID_UNICODE` and `YYJSON_WRITE_ALLOW_INVALID_UNICODE` flags. **Note:** Enabling these flags may result in yyjson producing values that contain invalid characters, which could be processed by other code and potentially introduce security risks.

To mark a string as not requiring escaping during JSON writing, use `yyjson_set_str_noesc(yyjson_val *val, bool noesc)` or `yyjson_mut_set_str_noesc(yyjson_mut_val *val, bool noesc)`.  This can improve string-writing performance and preserve the original string bytes.

## NUL Character
This library supports the `NUL` character (also known as the `null terminator`, or Unicode `U+0000`, ASCII `\0`) inside strings.

When reading JSON, `\u0000` will be unescaped to `NUL` character. If a string contains the `NUL` character, the length obtained with `strlen()` will be inaccurate, and you should use `yyjson_get_len()` to get the actual length.

When building JSON, the input string is treated as null-terminated by default. If you need to pass in a string that contains the `NUL` character, you should use the API with the `n` suffix and provide the actual length of the string.

For example:
```c
// null-terminated string
yyjson_mut_str(doc, str);
yyjson_obj_get(obj, str);

// any string, with or without null terminator
yyjson_mut_strn(doc, str, len);
yyjson_obj_getn(obj, str, len);

// C++ string
std::string sstr = ...;
yyjson_obj_getn(obj, sstr.data(), sstr.length());
```



# Memory Allocator
The library does not directly call libc's memory allocation functions (malloc/realloc/free). Instead, when memory allocation is required, yyjson's API takes a parameter named `alc` that allows the caller to pass in an allocator. If the `alc` is NULL, yyjson will use the default memory allocator, which is a simple wrapper of libc's functions.

Using a custom memory allocator allows you to have more control over memory allocation, here are a few examples:


## Single allocator for multiple JSON
If you need to parse multiple small JSON one by one, you can use a single allocator to avoid multiple memory allocations.

Sample code:
```c
// max data size for single JSON
size_t max_json_size = 64 * 1024;
// calculate the max memory usage for a single JSON
size_t buf_size = yyjson_read_max_memory_usage(max_json_size, 0);
// create a buffer for allocator
void *buf = malloc(buf_size);
// set up the allocator with buffer
yyjson_alc alc;
yyjson_alc_pool_init(&alc, buf, buf_size);

// read multiple JSON using one allocator
for (int i = 0; i < your_json_file_count; i++) {
    const char *your_json_file_path = ...;
    yyjson_doc *doc = yyjson_read_file(your_json_file_path, 0, &alc, NULL);
    ...
    yyjson_doc_free(doc);
}

// free the buffer
free(buf);
```

If you are not sure about the amount of memory required to process JSON, you can use the dynamic allocator.
```c
// create a dynamic allocator
yyjson_alc *alc = yyjson_alc_dyn_new();

// read multiple JSON using one allocator
for (int i = 0; i < your_json_file_count; i++) {
    const char *your_json_file_path = ...;
    yyjson_doc *doc = yyjson_read_file(your_json_file_path, 0, alc, NULL);
    ...
    yyjson_doc_free(doc);
}

// free the allocator
yyjson_alc_dyn_free(alc);
```



## Stack memory allocator
If the JSON is small enough, you can use stack memory to read or write it.

Sample code:
```c
char buf[128 * 1024]; // stack buffer
yyjson_alc alc;
yyjson_alc_pool_init(&alc, buf, sizeof(buf));

yyjson_doc *doc = yyjson_read_opts(dat, len, 0, &alc, NULL);
...
yyjson_doc_free(doc); // this is optional, as the memory is on stack
```

## Fixed memory for streaming JSON
The streaming reader and writer also take an `alc`. With a pool allocator, they use a fixed amount of memory and never allocate again, see `Streaming memory`.

## Use a third-party allocator library
You can use a third-party high-performance memory allocator for yyjson, such as [jemalloc](https://github.com/jemalloc/jemalloc), [tcmalloc](https://github.com/google/tcmalloc), [mimalloc](https://github.com/microsoft/mimalloc). You can also refer to the following code to implement your own allocator.

Sample code:
```c
// Use https://github.com/microsoft/mimalloc

#include <mimalloc.h>

// same as malloc(size)
static void *priv_malloc(void *ctx, size_t size) {
    return mi_malloc(size);
}

// same as realloc(ptr, size)
// `old_size` is the size of the originally allocated memory
static void *priv_realloc(void *ctx, void *ptr, size_t old_size, size_t size) {
    return mi_realloc(ptr, size);
}

// same as free(ptr)
static void priv_free(void *ctx, void *ptr) {
    mi_free(ptr);
}

// the allocator object
static const yyjson_alc PRIV_ALC = {
    priv_malloc,
    priv_realloc,
    priv_free,
    NULL // `ctx` which will be passed into the functions above
};

// Read with custom allocator
yyjson_doc *doc = yyjson_read_opts(dat, len, 0, &PRIV_ALC, NULL);
...
yyjson_doc_free(doc);

// Write with custom allocator
yyjson_alc *alc = &PRIV_ALC;
char *json = yyjson_write_opts(doc, 0, alc, NULL, NULL);
...
alc->free(alc->ctx, json);

```



# Stack and Memory Growth
Most functions in the library use fixed-size stack memory. This includes functions for JSON reading and writing, as well as JSON Pointer handling.

A few functions use recursion and may cause a stack overflow if the nesting level is too deep. These functions are marked with the following warning in the header file:
> @warning
> This function is recursive and may cause a stack overflow
> if the object level is too deep.

A few operations can also make the result much larger than the input:

- Pretty writing (`YYJSON_WRITE_PRETTY`, `YYJSON_WRITE_PRETTY_TWO_SPACES`, or `YYJSON_WRITE_PRETTY_TABS`) repeats the indent on every nested level. A small but deeply nested document can become very large.
- JSON Patch `copy` adds an existing value again, so the result can be much larger than the patch.
- JSON Merge Patch keeps duplicate keys. A repeated key copies that member again.



# Null Check
The library's public APIs perform a `null check` for every input parameter to prevent crashes.

For example, when reading a JSON, you don't need to perform null checks or type checks on each value:
```c
yyjson_doc *doc = yyjson_read(NULL, 0, 0); // doc is NULL
yyjson_val *val = yyjson_doc_get_root(doc); // val is NULL
const char *str = yyjson_get_str(val); // str is NULL
if (!str) printf("err!");
yyjson_doc_free(doc); // do nothing
```

However, if you are certain that a value is non-null and matches the expected type, you can use the `unsafe` prefix API to avoid the null check.

For example, when iterating over an array or object, the value and key must be non-null:
```c
size_t idx, max;
yyjson_val *key, *val;
yyjson_obj_foreach(obj, idx, max, key, val) {
    // this is a valid JSON, so the key must be a valid string
    if (unsafe_yyjson_equals_str(key, "id") &&
        unsafe_yyjson_is_uint(val) &&
        unsafe_yyjson_get_uint(val) == 1234) {
        ...
    }
}
```



# Thread Safety
The library does not use global variables. Therefore, if you can ensure that the input parameters of a function are thread-safe, then the function calls are also thread-safe.<br/>

In general, `yyjson_doc` and `yyjson_val` are immutable and thread-safe, while `yyjson_mut_doc` and `yyjson_mut_val` are mutable and not thread-safe.



# Locale Independence
The library is designed to be locale-independent.

However, there are certain conditions that you should be aware of:

1. You use libc's `setlocale()` function to change the locale.
2. Your environment does not adhere to the IEEE 754 floating-point standard (e.g. some IBM mainframes), or you explicitly set `YYJSON_DISABLE_FAST_FP_CONV` during build, in which case yyjson will use `strtod()` to parse floating-point numbers.

If **both** of these conditions are met, it is recommended to avoid calling `setlocale()` while another thread is parsing JSON. Otherwise, an error may be returned during JSON floating-point number parsing.
