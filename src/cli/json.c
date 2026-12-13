#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ------------------------------------------------------------- reading */

typedef struct {
    const char *at;
    const char *end;
    char *error;
    size_t error_cap;
    int failed;
} Reader;

static void fail(Reader *r, const char *what)
{
    if (!r->failed && r->error_cap > 0)
        snprintf(r->error, r->error_cap, "%s", what);
    r->failed = 1;
}

static void skip_space(Reader *r)
{
    while (r->at < r->end && (*r->at == ' ' || *r->at == '\t' || *r->at == '\n' || *r->at == '\r'))
        r->at++;
}

static Json *new_value(JsonType type)
{
    Json *v = calloc(1, sizeof *v);
    if (v == NULL) {
        fwprintf(stderr, L"out of memory\n");
        exit(1);
    }
    v->type = type;
    return v;
}

static char *copy_range(const char *start, size_t length)
{
    char *s = malloc(length + 1);
    if (s == NULL) {
        fwprintf(stderr, L"out of memory\n");
        exit(1);
    }
    memcpy(s, start, length);
    s[length] = 0;
    return s;
}

static void put_utf8(char **out, unsigned code)
{
    char *o = *out;
    if (code < 0x80) {
        *o++ = (char)code;
    } else if (code < 0x800) {
        *o++ = (char)(0xC0 | code >> 6);
        *o++ = (char)(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        *o++ = (char)(0xE0 | code >> 12);
        *o++ = (char)(0x80 | (code >> 6 & 0x3F));
        *o++ = (char)(0x80 | (code & 0x3F));
    } else {
        *o++ = (char)(0xF0 | code >> 18);
        *o++ = (char)(0x80 | (code >> 12 & 0x3F));
        *o++ = (char)(0x80 | (code >> 6 & 0x3F));
        *o++ = (char)(0x80 | (code & 0x3F));
    }
    *out = o;
}

static int read_hex4(Reader *r, unsigned *code)
{
    *code = 0;
    for (int i = 0; i < 4; i++) {
        char c = r->at < r->end ? *r->at++ : 0;
        unsigned digit = (c >= '0' && c <= '9') ? (unsigned)(c - '0')
                       : (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10)
                       : (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 16;
        if (digit == 16)
            return 0;
        *code = *code << 4 | digit;
    }
    return 1;
}

/* Length of the string body that starts at `at`, up to the closing quote.
 * Decoded text is never longer than its escaped form. */
static size_t escaped_length(const char *at, const char *end)
{
    const char *p = at;
    while (p < end && *p != '"')
        p += (*p == '\\' && p + 1 < end) ? 2 : 1;
    return (size_t)(p - at);
}

static char *read_string(Reader *r)
{
    const char *start = ++r->at;
    char *result = malloc(escaped_length(start, r->end) + 1), *out = result;
    if (result == NULL) {
        fwprintf(stderr, L"out of memory\n");
        exit(1);
    }
    while (r->at < r->end && *r->at != '"') {
        char c = *r->at++;
        if ((unsigned char)c < 0x20) {
            fail(r, "control character inside a string");
            break;
        }
        if (c != '\\') {
            *out++ = c;
            continue;
        }
        char e = r->at < r->end ? *r->at++ : 0;
        unsigned code;
        switch (e) {
        case '"': case '\\': case '/': *out++ = e; break;
        case 'b': *out++ = '\b'; break;
        case 'f': *out++ = '\f'; break;
        case 'n': *out++ = '\n'; break;
        case 'r': *out++ = '\r'; break;
        case 't': *out++ = '\t'; break;
        case 'u':
            if (!read_hex4(r, &code)) {
                fail(r, "bad \\u escape");
                break;
            }
            if (code == 0) {
                /* Strings are kept as C strings, so a zero would cut them short. */
                fail(r, "\\u0000 inside a string is not supported");
                break;
            }
            if (code >= 0xDC00 && code <= 0xDFFF) {
                fail(r, "unpaired surrogate in \\u escape");
                break;
            }
            if (code >= 0xD800 && code < 0xDC00) {
                unsigned low;
                if (r->end - r->at < 6 || r->at[0] != '\\' || r->at[1] != 'u' || (r->at += 2, !read_hex4(r, &low)) ||
                    low < 0xDC00 || low > 0xDFFF) {
                    fail(r, "unpaired surrogate in \\u escape");
                    break;
                }
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            }
            put_utf8(&out, code);
            break;
        default:
            fail(r, "unknown escape in a string");
        }
        if (r->failed)
            break;
    }
    if (!r->failed && r->at >= r->end)
        fail(r, "unterminated string");
    r->at++;
    *out = 0;
    return result;
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static const char *skip_digits(const char *p, const char *end)
{
    while (p < end && is_digit(*p))
        p++;
    return p;
}

/* End of the number that starts at p, as JSON defines numbers, or NULL. */
static const char *scan_number(const char *p, const char *end)
{
    if (p < end && *p == '-')
        p++;
    if (p >= end || !is_digit(*p))
        return NULL;
    p = *p == '0' ? p + 1 : skip_digits(p, end);
    if (p < end && *p == '.') {
        if (++p >= end || !is_digit(*p))
            return NULL;
        p = skip_digits(p, end);
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        if (++p < end && (*p == '+' || *p == '-'))
            p++;
        if (p >= end || !is_digit(*p))
            return NULL;
        p = skip_digits(p, end);
    }
    return p;
}

/* Keeps the number's text as written, so it is written back unchanged. */
static Json *read_number(Reader *r)
{
    const char *end = scan_number(r->at, r->end);
    if (end == NULL) {
        fail(r, "malformed number");
        return NULL;
    }
    Json *v = new_value(JSON_NUMBER);
    v->text = copy_range(r->at, (size_t)(end - r->at));
    r->at = end;
    return v;
}

static Json *read_value(Reader *r, int depth);

static Json *read_container(Reader *r, int depth, JsonType type)
{
    char close = type == JSON_OBJECT ? '}' : ']';
    Json *container = new_value(type), **tail = &container->child;

    r->at++;
    skip_space(r);
    if (r->at < r->end && *r->at == close) {
        r->at++;
        return container;
    }
    while (!r->failed) {
        char *key = NULL;
        if (type == JSON_OBJECT) {
            skip_space(r);
            if (r->at >= r->end || *r->at != '"') {
                fail(r, "expected a member name");
                break;
            }
            key = read_string(r);
            skip_space(r);
            if (r->at >= r->end || *r->at != ':') {
                free(key);
                fail(r, "expected ':' after a member name");
                break;
            }
            r->at++;
        }
        Json *item = read_value(r, depth + 1);
        if (item == NULL) {
            free(key);
            break;
        }
        item->key = key;
        *tail = item;
        tail = &item->next;
        skip_space(r);
        if (r->at < r->end && *r->at == ',') {
            r->at++;
            continue;
        }
        if (r->at < r->end && *r->at == close) {
            r->at++;
            return container;
        }
        fail(r, type == JSON_OBJECT ? "expected ',' or '}'" : "expected ',' or ']'");
    }
    json_free(container);
    return NULL;
}

static int literal(Reader *r, const char *word)
{
    size_t n = strlen(word);
    if ((size_t)(r->end - r->at) < n || memcmp(r->at, word, n) != 0)
        return 0;
    r->at += n;
    return 1;
}

static Json *read_value(Reader *r, int depth)
{
    if (depth > 64) {
        fail(r, "nested too deeply");
        return NULL;
    }
    skip_space(r);
    if (r->at >= r->end) {
        fail(r, "unexpected end of file");
        return NULL;
    }
    char c = *r->at;
    if (c == '{')
        return read_container(r, depth, JSON_OBJECT);
    if (c == '[')
        return read_container(r, depth, JSON_ARRAY);
    if (c == '"') {
        Json *v = new_value(JSON_STRING);
        v->text = read_string(r);
        if (r->failed) {
            json_free(v);
            return NULL;
        }
        return v;
    }
    if (literal(r, "null"))
        return new_value(JSON_NULL);
    if (literal(r, "true"))
        return new_value(JSON_TRUE);
    if (literal(r, "false"))
        return new_value(JSON_FALSE);
    if (c == '-' || is_digit(c))
        return read_number(r);
    fail(r, "unexpected character");
    return NULL;
}

Json *json_parse(const char *text, size_t length, char *error, size_t error_cap)
{
    Reader r = {text, text + length, error, error_cap, 0};
    if (length >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0)
        r.at += 3;
    Json *root = read_value(&r, 0);
    skip_space(&r);
    if (root != NULL && r.at < r.end) {
        fail(&r, "text after the end of the document");
        json_free(root);
        return NULL;
    }
    return root;
}

/* ------------------------------------------------------------- writing */

typedef struct {
    char *data;
    size_t length, capacity;
} Buffer;

static void put(Buffer *b, const char *s, size_t n)
{
    if (b->length + n + 1 > b->capacity) {
        size_t capacity = b->capacity ? b->capacity * 2 : 1024;
        while (capacity < b->length + n + 1)
            capacity *= 2;
        b->data = realloc(b->data, capacity);
        if (b->data == NULL) {
            fwprintf(stderr, L"out of memory\n");
            exit(1);
        }
        b->capacity = capacity;
    }
    memcpy(b->data + b->length, s, n);
    b->length += n;
    b->data[b->length] = 0;
}

static void put_text(Buffer *b, const char *s)
{
    put(b, s, strlen(s));
}

static void put_indent(Buffer *b, int depth)
{
    for (int i = 0; i < depth; i++)
        put(b, "  ", 2);
}

static void put_quoted(Buffer *b, const char *s)
{
    put(b, "\"", 1);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        char escaped[8];
        switch (c) {
        case '"': put(b, "\\\"", 2); break;
        case '\\': put(b, "\\\\", 2); break;
        case '\n': put(b, "\\n", 2); break;
        case '\r': put(b, "\\r", 2); break;
        case '\t': put(b, "\\t", 2); break;
        case '\b': put(b, "\\b", 2); break;
        case '\f': put(b, "\\f", 2); break;
        default:
            if (c < 0x20) {
                snprintf(escaped, sizeof escaped, "\\u%04x", c);
                put_text(b, escaped);
            } else {
                put(b, (const char *)&c, 1);
            }
        }
    }
    put(b, "\"", 1);
}

static void write_value(Buffer *b, const Json *v, int depth)
{
    switch (v->type) {
    case JSON_NULL: put_text(b, "null"); return;
    case JSON_TRUE: put_text(b, "true"); return;
    case JSON_FALSE: put_text(b, "false"); return;
    case JSON_NUMBER: put_text(b, v->text); return;
    case JSON_STRING: put_quoted(b, v->text); return;
    case JSON_ARRAY:
    case JSON_OBJECT:
        break;
    }
    int object = v->type == JSON_OBJECT;
    if (v->child == NULL) {
        put_text(b, object ? "{}" : "[]");
        return;
    }
    put_text(b, object ? "{\n" : "[\n");
    for (const Json *item = v->child; item; item = item->next) {
        put_indent(b, depth + 1);
        if (object) {
            put_quoted(b, item->key);
            put_text(b, ": ");
        }
        write_value(b, item, depth + 1);
        put_text(b, item->next ? ",\n" : "\n");
    }
    put_indent(b, depth);
    put_text(b, object ? "}" : "]");
}

char *json_write(const Json *value)
{
    Buffer b = {0};
    write_value(&b, value, 0);
    put_text(&b, "\n");
    return b.data;
}

/* ------------------------------------------------------------- editing */

Json *json_new_object(void)
{
    return new_value(JSON_OBJECT);
}

void json_free(Json *value)
{
    while (value) {
        Json *next = value->next;
        json_free(value->child);
        free(value->key);
        free(value->text);
        free(value);
        value = next;
    }
}

Json *json_get(const Json *object, const char *key)
{
    if (object == NULL || object->type != JSON_OBJECT)
        return NULL;
    for (Json *item = object->child; item; item = item->next)
        if (strcmp(item->key, key) == 0)
            return item;
    return NULL;
}

const char *json_get_string(const Json *object, const char *key)
{
    Json *item = json_get(object, key);
    return item && item->type == JSON_STRING ? item->text : NULL;
}

static Json *append_member(Json *object, const char *key, Json *value)
{
    Json **tail = &object->child;
    while (*tail)
        tail = &(*tail)->next;
    value->key = copy_range(key, strlen(key));
    *tail = value;
    return value;
}

Json *json_get_or_add_object(Json *object, const char *key)
{
    Json *item = json_get(object, key);
    if (item && item->type == JSON_OBJECT)
        return item;
    if (item)
        return NULL;
    return append_member(object, key, new_value(JSON_OBJECT));
}

static Json *reset_member(Json *object, const char *key, JsonType type)
{
    Json *item = json_get(object, key);
    if (item == NULL)
        return append_member(object, key, new_value(type));
    json_free(item->child);
    item->child = NULL;
    free(item->text);
    item->text = NULL;
    item->type = type;
    return item;
}

void json_set_string(Json *object, const char *key, const char *value)
{
    reset_member(object, key, JSON_STRING)->text = copy_range(value, strlen(value));
}

void json_set_literal(Json *object, const char *key, JsonType type)
{
    reset_member(object, key, type);
}

void json_put(Json *object, const char *key, Json *value)
{
    json_remove(object, key);
    append_member(object, key, value);
}

void json_remove(Json *object, const char *key)
{
    for (Json **link = &object->child; *link; link = &(*link)->next) {
        if (strcmp((*link)->key, key) == 0) {
            Json *item = *link;
            *link = item->next;
            item->next = NULL;
            json_free(item);
            return;
        }
    }
}

int json_is_empty(const Json *object)
{
    return object->child == NULL;
}
