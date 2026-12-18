/* qeaf_json.h - header-only JSON parser and writer helpers for QEAPP apps.
 *
 * Freestanding by design: no libc, no malloc, no floating point. The caller
 * provides the node pool (qeaf_json_doc.nodes/capacity), so parsing never
 * allocates. Strings are kept as spans into the source text and decoded on
 * demand (including \uXXXX escapes with surrogate pairs).
 *
 *     qeaf_json_value nodes[64];
 *     qeaf_json_doc doc = { nodes, 64, 0 };
 *     qeaf_json_error err;
 *     if(qeaf_json_parse(&doc, text, text_len, &err) != 0) { ... }
 *     int root = qeaf_json_root(&doc);
 *     int name = qeaf_json_object_get(&doc, text, root, "name");
 *     char value[64];
 *     qeaf_json_string(&doc, text, name, value, sizeof(value));
 *
 * Node indexes are plain ints: 0 is the root, negative means "none".
 */
#ifndef QEAF_JSON_H
#define QEAF_JSON_H

#include <stdint.h>
#include <stddef.h>

#define QEAF_JSON_MAX_DEPTH 32

typedef enum {
    QEAF_JSON_NULL = 0,
    QEAF_JSON_BOOL,
    QEAF_JSON_NUMBER,
    QEAF_JSON_STRING,
    QEAF_JSON_ARRAY,
    QEAF_JSON_OBJECT
} qeaf_json_type;

#define QEAF_JSON_FLAG_TRUE 0x1u
#define QEAF_JSON_FLAG_ESCAPED 0x2u

typedef struct {
    uint32_t start;     /* value span in the source (string: inside quotes) */
    uint32_t end;
    uint32_t key_start; /* object member key span (inside quotes) */
    uint32_t key_end;
    int32_t child;      /* first child (arrays/objects), -1 = none */
    int32_t next;       /* next sibling, -1 = none */
    uint8_t type;       /* qeaf_json_type */
    uint8_t flags;
} qeaf_json_value;

typedef struct {
    qeaf_json_value *nodes;
    uint32_t capacity;
    uint32_t count;
} qeaf_json_doc;

typedef struct {
    uint32_t position;
    uint32_t line;
    uint32_t column;
    const char *message;
} qeaf_json_error;

/* ---- parser -------------------------------------------------------------- */

typedef struct {
    const char *text;
    size_t len;
    size_t pos;
    qeaf_json_doc *doc;
    qeaf_json_error *error;
    int depth;
} qeaf_json_parser;

static inline int qeaf_json_fail(qeaf_json_parser *p, const char *message)
{
    if(p->error != NULL) {
        uint32_t line = 1;
        uint32_t column = 1;
        for(size_t i = 0; i < p->pos && i < p->len; i++) {
            if(p->text[i] == '\n') {
                line++;
                column = 1;
            } else {
                column++;
            }
        }
        p->error->position = (uint32_t)p->pos;
        p->error->line = line;
        p->error->column = column;
        p->error->message = message;
    }
    return -1;
}

static inline void qeaf_json_skip_ws(qeaf_json_parser *p)
{
    while(p->pos < p->len) {
        char c = p->text[p->pos];
        if(c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        p->pos++;
    }
}

static inline int qeaf_json_new_node(qeaf_json_parser *p, uint8_t type)
{
    qeaf_json_doc *doc = p->doc;
    if(doc->count >= doc->capacity) {
        qeaf_json_fail(p, "node pool is full");
        return -1;
    }
    qeaf_json_value *node = &doc->nodes[doc->count];
    node->start = 0;
    node->end = 0;
    node->key_start = 0;
    node->key_end = 0;
    node->child = -1;
    node->next = -1;
    node->type = type;
    node->flags = 0;
    return (int)doc->count++;
}

/* Parses a string starting at the opening quote. Fills the span inside the
 * quotes and the escaped flag. */
static inline int qeaf_json_parse_string(qeaf_json_parser *p, uint32_t *start,
                                         uint32_t *end, uint8_t *flags)
{
    if(p->pos >= p->len || p->text[p->pos] != '"')
        return qeaf_json_fail(p, "expected a string");
    p->pos++;
    *start = (uint32_t)p->pos;
    *flags = 0;
    while(p->pos < p->len) {
        unsigned char c = (unsigned char)p->text[p->pos];
        if(c == '"') {
            *end = (uint32_t)p->pos;
            p->pos++;
            return 0;
        }
        if(c < 0x20u)
            return qeaf_json_fail(p, "control character in string");
        if(c == '\\') {
            *flags |= QEAF_JSON_FLAG_ESCAPED;
            p->pos++;
            if(p->pos >= p->len)
                return qeaf_json_fail(p, "unterminated escape");
            char e = p->text[p->pos];
            if(e == 'u') {
                for(int i = 1; i <= 4; i++) {
                    if(p->pos + (size_t)i >= p->len ||
                       !((p->text[p->pos + i] >= '0' && p->text[p->pos + i] <= '9') ||
                         (p->text[p->pos + i] >= 'a' && p->text[p->pos + i] <= 'f') ||
                         (p->text[p->pos + i] >= 'A' && p->text[p->pos + i] <= 'F')))
                        return qeaf_json_fail(p, "bad \\u escape");
                }
                p->pos += 4;
            } else if(e != '"' && e != '\\' && e != '/' && e != 'b' && e != 'f' &&
                      e != 'n' && e != 'r' && e != 't') {
                return qeaf_json_fail(p, "unknown escape");
            }
            p->pos++;
            continue;
        }
        p->pos++;
    }
    return qeaf_json_fail(p, "unterminated string");
}

static inline int qeaf_json_parse_number(qeaf_json_parser *p, uint32_t *start,
                                        uint32_t *end)
{
    size_t pos = p->pos;
    if(pos < p->len && p->text[pos] == '-') pos++;
    if(pos >= p->len) return qeaf_json_fail(p, "bad number");
    if(p->text[pos] == '0') {
        pos++;
    } else if(p->text[pos] >= '1' && p->text[pos] <= '9') {
        while(pos < p->len && p->text[pos] >= '0' && p->text[pos] <= '9') pos++;
    } else {
        return qeaf_json_fail(p, "bad number");
    }
    if(pos < p->len && p->text[pos] == '.') {
        pos++;
        size_t digits = pos;
        while(pos < p->len && p->text[pos] >= '0' && p->text[pos] <= '9') pos++;
        if(pos == digits) return qeaf_json_fail(p, "bad number fraction");
    }
    if(pos < p->len && (p->text[pos] == 'e' || p->text[pos] == 'E')) {
        pos++;
        if(pos < p->len && (p->text[pos] == '+' || p->text[pos] == '-')) pos++;
        size_t digits = pos;
        while(pos < p->len && p->text[pos] >= '0' && p->text[pos] <= '9') pos++;
        if(pos == digits) return qeaf_json_fail(p, "bad number exponent");
    }
    *start = (uint32_t)p->pos;
    *end = (uint32_t)pos;
    p->pos = pos;
    return 0;
}

static inline int qeaf_json_parse_literal(qeaf_json_parser *p, const char *word)
{
    size_t n = 0;
    while(word[n] != '\0') n++;
    if(p->pos + n > p->len) return qeaf_json_fail(p, "bad literal");
    for(size_t i = 0; i < n; i++) {
        if(p->text[p->pos + i] != word[i])
            return qeaf_json_fail(p, "bad literal");
    }
    p->pos += n;
    return 0;
}

static inline int qeaf_json_parse_value(qeaf_json_parser *p);

/* Parses the members of an object or the items of an array. `closing` is the
 * expected terminator; `object` selects key parsing. */
static inline int qeaf_json_parse_children(qeaf_json_parser *p, int parent,
                                           char closing, int object)
{
    p->pos++; /* opening bracket */
    qeaf_json_skip_ws(p);
    if(p->pos < p->len && p->text[p->pos] == closing) {
        p->pos++;
        return 0;
    }
    int last = -1;
    while(1) {
        qeaf_json_skip_ws(p);
        if(p->pos >= p->len)
            return qeaf_json_fail(p, "unterminated container");
        uint32_t key_start = 0;
        uint32_t key_end = 0;
        uint8_t key_flags = 0;
        if(object) {
            if(qeaf_json_parse_string(p, &key_start, &key_end, &key_flags) != 0)
                return -1;
            qeaf_json_skip_ws(p);
            if(p->pos >= p->len || p->text[p->pos] != ':')
                return qeaf_json_fail(p, "expected ':'");
            p->pos++;
            qeaf_json_skip_ws(p);
        }
        int child = qeaf_json_parse_value(p);
        if(child < 0) return -1;
        if(object) {
            p->doc->nodes[child].key_start = key_start;
            p->doc->nodes[child].key_end = key_end;
        }
        if(last < 0) p->doc->nodes[parent].child = child;
        else p->doc->nodes[last].next = child;
        last = child;
        qeaf_json_skip_ws(p);
        if(p->pos >= p->len)
            return qeaf_json_fail(p, "unterminated container");
        if(p->text[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if(p->text[p->pos] == closing) {
            p->pos++;
            return 0;
        }
        return qeaf_json_fail(p, "expected ',' or closing bracket");
    }
}

static inline int qeaf_json_parse_value(qeaf_json_parser *p)
{
    qeaf_json_skip_ws(p);
    if(p->pos >= p->len) return qeaf_json_fail(p, "unexpected end of input");
    char c = p->text[p->pos];

    if(c == '{' || c == '[') {
        if(p->depth >= QEAF_JSON_MAX_DEPTH)
            return qeaf_json_fail(p, "nesting too deep");
        int node = qeaf_json_new_node(p, c == '{' ? QEAF_JSON_OBJECT
                                                  : QEAF_JSON_ARRAY);
        if(node < 0) return -1;
        p->depth++;
        int rc = qeaf_json_parse_children(p, node, c == '{' ? '}' : ']',
                                          c == '{');
        p->depth--;
        if(rc != 0) return -1;
        return node;
    }
    if(c == '"') {
        int node = qeaf_json_new_node(p, QEAF_JSON_STRING);
        if(node < 0) return -1;
        uint8_t flags = 0;
        if(qeaf_json_parse_string(p, &p->doc->nodes[node].start,
                                  &p->doc->nodes[node].end, &flags) != 0)
            return -1;
        p->doc->nodes[node].flags = flags;
        return node;
    }
    if(c == 't' || c == 'f') {
        int node = qeaf_json_new_node(p, QEAF_JSON_BOOL);
        if(node < 0) return -1;
        if(qeaf_json_parse_literal(p, c == 't' ? "true" : "false") != 0)
            return -1;
        if(c == 't') p->doc->nodes[node].flags |= QEAF_JSON_FLAG_TRUE;
        return node;
    }
    if(c == 'n') {
        int node = qeaf_json_new_node(p, QEAF_JSON_NULL);
        if(node < 0) return -1;
        if(qeaf_json_parse_literal(p, "null") != 0) return -1;
        return node;
    }
    if(c == '-' || (c >= '0' && c <= '9')) {
        int node = qeaf_json_new_node(p, QEAF_JSON_NUMBER);
        if(node < 0) return -1;
        if(qeaf_json_parse_number(p, &p->doc->nodes[node].start,
                                  &p->doc->nodes[node].end) != 0)
            return -1;
        return node;
    }
    return qeaf_json_fail(p, "unexpected character");
}

/* Parses `text` into `doc`. Returns 0 on success, -1 on error (see `error`).
 * The document holds spans into `text`: keep the text alive while reading it. */
static inline int qeaf_json_parse(qeaf_json_doc *doc, const char *text,
                                  size_t len, qeaf_json_error *error)
{
    if(error != NULL) {
        error->position = 0;
        error->line = 0;
        error->column = 0;
        error->message = "";
    }
    if(doc == NULL || text == NULL || doc->nodes == NULL || doc->capacity == 0)
        return -1;
    doc->count = 0;
    qeaf_json_parser parser;
    parser.text = text;
    parser.len = len;
    parser.pos = 0;
    parser.doc = doc;
    parser.error = error;
    parser.depth = 0;
    if(qeaf_json_parse_value(&parser) != 0) return -1;
    qeaf_json_skip_ws(&parser);
    if(parser.pos != parser.len) {
        qeaf_json_fail(&parser, "trailing characters");
        return -1;
    }
    return 0;
}

/* ---- reading ------------------------------------------------------------- */

static inline const qeaf_json_value *qeaf_json_at(const qeaf_json_doc *doc,
                                                  int index)
{
    if(doc == NULL || index < 0 || (uint32_t)index >= doc->count) return NULL;
    return &doc->nodes[index];
}

static inline int qeaf_json_root(const qeaf_json_doc *doc)
{
    return doc != NULL && doc->count > 0 ? 0 : -1;
}

static inline int qeaf_json_type_of(const qeaf_json_doc *doc, int index)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    return node != NULL ? (int)node->type : -1;
}

static inline int qeaf_json_child(const qeaf_json_doc *doc, int index)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    return node != NULL ? node->child : -1;
}

static inline int qeaf_json_next(const qeaf_json_doc *doc, int index)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    return node != NULL ? node->next : -1;
}

static inline int qeaf_json_bool(const qeaf_json_doc *doc, int index)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    return node != NULL && node->type == QEAF_JSON_BOOL &&
           (node->flags & QEAF_JSON_FLAG_TRUE) != 0;
}

static inline int qeaf_json_span_equals(const char *text, uint32_t start,
                                        uint32_t end, const char *want)
{
    uint32_t i = start;
    while(i < end && *want != '\0') {
        if(text[i] != *want) return 0;
        i++;
        want++;
    }
    return i == end && *want == '\0';
}

/* First object member whose (raw) key equals `key`, or -1. Keys containing
 * escapes must be decoded first; plain keys match directly. */
static inline int qeaf_json_object_get(const qeaf_json_doc *doc,
                                       const char *text, int index,
                                       const char *key)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_OBJECT || key == NULL) return -1;
    for(int child = node->child; child >= 0; child = doc->nodes[child].next) {
        const qeaf_json_value *member = &doc->nodes[child];
        if(qeaf_json_span_equals(text, member->key_start, member->key_end, key))
            return child;
    }
    return -1;
}

static inline int qeaf_json_array_size(const qeaf_json_doc *doc, int index)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_ARRAY) return 0;
    int count = 0;
    for(int child = node->child; child >= 0; child = doc->nodes[child].next)
        count++;
    return count;
}

static inline int qeaf_json_array_at(const qeaf_json_doc *doc, int index,
                                     int slot)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_ARRAY || slot < 0) return -1;
    int child = node->child;
    for(int i = 0; i < slot && child >= 0; i++) child = doc->nodes[child].next;
    return child;
}

static inline int qeaf_json_hex4(const char *text, uint32_t pos,
                                uint32_t end, uint32_t *out)
{
    if(pos + 4 > end) return -1;
    uint32_t value = 0;
    for(int i = 0; i < 4; i++) {
        char c = text[pos + (uint32_t)i];
        uint32_t digit;
        if(c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
        else if(c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
        else if(c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
        else return -1;
        value = (value << 4) | digit;
    }
    *out = value;
    return 0;
}

static inline int qeaf_json_put_utf8(char *out, size_t cap, size_t *used,
                                    uint32_t cp)
{
    char bytes[4];
    size_t n = 0;
    if(cp < 0x80) {
        bytes[n++] = (char)cp;
    } else if(cp < 0x800) {
        bytes[n++] = (char)(0xC0 | (cp >> 6));
        bytes[n++] = (char)(0x80 | (cp & 0x3F));
    } else if(cp < 0x10000) {
        bytes[n++] = (char)(0xE0 | (cp >> 12));
        bytes[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        bytes[n++] = (char)(0xF0 | (cp >> 18));
        bytes[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[n++] = (char)(0x80 | (cp & 0x3F));
    }
    if(*used + n >= cap) return -1;
    for(size_t i = 0; i < n; i++) out[(*used)++] = bytes[i];
    return 0;
}

/* Decodes a string span into `out` (NUL terminated). Returns the length, or
 * -1 when the buffer is too small or the span is not a string. */
static inline int qeaf_json_decode(const char *text, uint32_t start,
                                   uint32_t end, char *out, size_t cap)
{
    if(text == NULL || out == NULL || cap == 0) return -1;
    size_t used = 0;
    uint32_t i = start;
    while(i < end) {
        char c = text[i++];
        if(c != '\\') {
            if(used + 1 >= cap) return -1;
            out[used++] = c;
            continue;
        }
        if(i >= end) return -1;
        char e = text[i++];
        char decoded;
        if(e == 'b') decoded = '\b';
        else if(e == 'f') decoded = '\f';
        else if(e == 'n') decoded = '\n';
        else if(e == 'r') decoded = '\r';
        else if(e == 't') decoded = '\t';
        else if(e == 'u') {
            uint32_t cp = 0;
            if(qeaf_json_hex4(text, i, end, &cp) != 0) return -1;
            i += 4;
            if(cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= end &&
               text[i] == '\\' && text[i + 1] == 'u') {
                uint32_t low = 0;
                if(qeaf_json_hex4(text, i + 2, end, &low) == 0 &&
                   low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                }
            }
            if(qeaf_json_put_utf8(out, cap, &used, cp) != 0) return -1;
            continue;
        } else {
            decoded = e;
        }
        if(used + 1 >= cap) return -1;
        out[used++] = decoded;
    }
    out[used] = '\0';
    return (int)used;
}

static inline int qeaf_json_string(const qeaf_json_doc *doc, const char *text,
                                   int index, char *out, size_t cap)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_STRING) return -1;
    return qeaf_json_decode(text, node->start, node->end, out, cap);
}

static inline int qeaf_json_key(const qeaf_json_doc *doc, const char *text,
                                int index, char *out, size_t cap)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL) return -1;
    return qeaf_json_decode(text, node->key_start, node->key_end, out, cap);
}

/* Raw number text (as written in the source), NUL terminated. */
static inline int qeaf_json_number_text(const qeaf_json_doc *doc,
                                        const char *text, int index,
                                        char *out, size_t cap)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_NUMBER) return -1;
    uint32_t len = node->end - node->start;
    if((size_t)len + 1 > cap) return -1;
    for(uint32_t i = 0; i < len; i++) out[i] = text[node->start + i];
    out[len] = '\0';
    return (int)len;
}

/* Integer value of a number node (no fraction/exponent), or -1 on overflow. */
static inline int qeaf_json_i32(const qeaf_json_doc *doc, const char *text,
                                int index, int32_t *out)
{
    const qeaf_json_value *node = qeaf_json_at(doc, index);
    if(node == NULL || node->type != QEAF_JSON_NUMBER || out == NULL) return -1;
    uint32_t i = node->start;
    int negative = 0;
    if(i < node->end && text[i] == '-') {
        negative = 1;
        i++;
    }
    int64_t value = 0;
    for(; i < node->end; i++) {
        char c = text[i];
        if(c < '0' || c > '9') return -1;
        value = value * 10 + (c - '0');
        if(value > 2147483648LL) return -1;
    }
    if(negative) value = -value;
    if(value > 2147483647LL || value < -2147483648LL) return -1;
    *out = (int32_t)value;
    return 0;
}

/* ---- writing ------------------------------------------------------------- */

typedef struct {
    char *out;
    size_t cap;
    size_t len;
    int overflow;
} qeaf_json_writer;

static inline void qeaf_json_writer_init(qeaf_json_writer *w, char *out,
                                         size_t cap)
{
    w->out = out;
    w->cap = cap;
    w->len = 0;
    w->overflow = 0;
    if(cap > 0) out[0] = '\0';
}

static inline void qeaf_json_write_char(qeaf_json_writer *w, char c)
{
    if(w->len + 1 >= w->cap) {
        w->overflow = 1;
        return;
    }
    w->out[w->len++] = c;
    w->out[w->len] = '\0';
}

static inline void qeaf_json_write_raw(qeaf_json_writer *w, const char *s)
{
    while(s != NULL && *s != '\0') qeaf_json_write_char(w, *s++);
}

static inline void qeaf_json_write_int(qeaf_json_writer *w, int32_t value)
{
    char digits[12];
    int n = 0;
    uint32_t v;
    if(value < 0) {
        qeaf_json_write_char(w, '-');
        v = (uint32_t)(-(int64_t)value);
    } else {
        v = (uint32_t)value;
    }
    if(v == 0) {
        qeaf_json_write_char(w, '0');
        return;
    }
    while(v > 0 && n < 12) {
        digits[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while(n > 0) qeaf_json_write_char(w, digits[--n]);
}

/* Writes the escaped content of `s` without the surrounding quotes. */
static inline void qeaf_json_write_escaped(qeaf_json_writer *w, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    while(s != NULL && *s != '\0') {
        unsigned char c = (unsigned char)*s++;
        if(c == '"' || c == '\\') {
            qeaf_json_write_char(w, '\\');
            qeaf_json_write_char(w, (char)c);
        } else if(c == '\n') {
            qeaf_json_write_char(w, '\\');
            qeaf_json_write_char(w, 'n');
        } else if(c == '\r') {
            qeaf_json_write_char(w, '\\');
            qeaf_json_write_char(w, 'r');
        } else if(c == '\t') {
            qeaf_json_write_char(w, '\\');
            qeaf_json_write_char(w, 't');
        } else if(c < 0x20u) {
            qeaf_json_write_char(w, '\\');
            qeaf_json_write_char(w, 'u');
            qeaf_json_write_char(w, '0');
            qeaf_json_write_char(w, '0');
            qeaf_json_write_char(w, hex[(c >> 4) & 0xF]);
            qeaf_json_write_char(w, hex[c & 0xF]);
        } else {
            qeaf_json_write_char(w, (char)c);
        }
    }
}

static inline void qeaf_json_write_string(qeaf_json_writer *w, const char *s)
{
    qeaf_json_write_char(w, '"');
    qeaf_json_write_escaped(w, s);
    qeaf_json_write_char(w, '"');
}

static inline void qeaf_json_write_key(qeaf_json_writer *w, const char *key)
{
    qeaf_json_write_string(w, key);
    qeaf_json_write_char(w, ':');
}

static inline int qeaf_json_writer_ok(const qeaf_json_writer *w)
{
    return w->overflow == 0;
}

static inline size_t qeaf_json_writer_length(const qeaf_json_writer *w)
{
    return w->len;
}

#endif /* QEAF_JSON_H */
