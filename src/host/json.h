#ifndef PC98_HOST_JSON_H
#define PC98_HOST_JSON_H

/* Minimal JSON reader/writer for the MCP server.  Numbers are doubles,
   strings are unescaped into heap copies, and objects/arrays are singly
   linked lists - enough for JSON-RPC request handling. */

#include <stddef.h>

enum JsonType {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUM,
    JSON_STR,
    JSON_ARR,
    JSON_OBJ,
};

typedef struct JsonVal {
    enum JsonType type;
    double num;             /* JSON_NUM, and 0/1 for JSON_BOOL */
    char *str;              /* JSON_STR */
    char *key;              /* member name when inside an object */
    struct JsonVal *child;  /* JSON_ARR / JSON_OBJ */
    struct JsonVal *next;   /* sibling */
} JsonVal;

JsonVal *json_parse(const char *text);
void json_free(JsonVal *v);

const JsonVal *json_get(const JsonVal *obj, const char *key);
const char *json_str(const JsonVal *obj, const char *key, const char *fallback);
double json_num(const JsonVal *obj, const char *key, double fallback);

/* Appends `s` to `out` as a quoted, escaped JSON string. */
void json_escape(char **out, size_t *len, size_t *cap, const char *s);
/* Appends raw text, growing the buffer as needed. */
void json_append(char **out, size_t *len, size_t *cap, const char *s);

#endif
