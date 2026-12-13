/*
 * A small JSON reader and writer for agent settings files.
 *
 * Members keep their order and numbers keep their original text. Whitespace
 * and string escapes are rewritten. Output uses two-space indentation, the
 * format Claude Code itself writes, and non-ASCII text as plain UTF-8.
 */
#ifndef HUSHHUSH_JSON_H
#define HUSHHUSH_JSON_H

#include <stddef.h>

typedef enum { JSON_NULL, JSON_FALSE, JSON_TRUE, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

typedef struct Json {
    JsonType type;
    char *key;           /* member name when the parent is an object */
    char *text;          /* UTF-8 string value, or the number as written */
    struct Json *child;  /* first element or member */
    struct Json *next;   /* next sibling */
} Json;

/* Returns NULL and fills error when text is not valid JSON. */
Json *json_parse(const char *text, size_t length, char *error, size_t error_cap);

/* Returns a heap string ending in a newline. */
char *json_write(const Json *value);

Json *json_new_object(void);
void json_free(Json *value);

/* Member lookups and edits on an object. */
Json *json_get(const Json *object, const char *key);
const char *json_get_string(const Json *object, const char *key);
Json *json_get_or_add_object(Json *object, const char *key);
void json_set_string(Json *object, const char *key, const char *value);
void json_set_literal(Json *object, const char *key, JsonType type); /* null, true or false */
void json_put(Json *object, const char *key, Json *value); /* takes ownership of value */
void json_remove(Json *object, const char *key);
int json_is_empty(const Json *object);

#endif
