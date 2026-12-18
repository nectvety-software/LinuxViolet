/* Dynamic component registry for the QEAF native API.
 *
 * Header-only C11 port of the Rust `dynamic_components.rs` source shipped in
 * the same .vqe package, itself a port of DynamicComponents-AI2
 * (<https://github.com/ysfchn/DynamicComponents-AI2>, MIT) from the Android
 * App Inventor runtime to a `no_std` widget model.
 *
 * Kept from the original: the ID registry (create/remove/change/replace/
 * generate/used/last), property get/set by name with metadata defaults,
 * function invoke with a polled event queue, parent/order/move semantics, and
 * JSON schema templates (`metadata-version: 1`, `keys`, `{param}`
 * substitution, nested `components`).
 *
 * Replaced: Android views, Java reflection, Yail types and the UI thread.
 * Components are plain data in fixed slots; metadata is static tables; the
 * app supplies a qeaf_dyn_renderer_t to draw on the QEAF canvas.
 */
#ifndef VQEAF_QEAF_DYNAMIC_COMPONENTS_H
#define VQEAF_QEAF_DYNAMIC_COMPONENTS_H

#include <stdint.h>
#include <stddef.h>

#define QEAF_DYN_MAX_COMPONENTS 32
#define QEAF_DYN_MAX_ID 32
#define QEAF_DYN_MAX_TEXT 64
#define QEAF_DYN_MAX_NAME 24
#define QEAF_DYN_MAX_OVERRIDES 8
#define QEAF_DYN_MAX_EVENTS 16
#define QEAF_DYN_MAX_SCHEMA_PARAMS 16
#define QEAF_DYN_JSON_NODES 256

#define QEAF_DYN_VERSION 11u
#define QEAF_DYN_VERSION_NAME "2.3.1-port"

/* ---------------------------------------------------------------- errors */

typedef enum {
    QEAF_DYN_ERR_INVALID_COMPONENT = 1,
    QEAF_DYN_ERR_DUPLICATE_ID,
    QEAF_DYN_ERR_MISSING_ID,
    QEAF_DYN_ERR_ID_TAKEN,
    QEAF_DYN_ERR_INVALID_PARENT,
    QEAF_DYN_ERR_INVALID_PROPERTY,
    QEAF_DYN_ERR_INVALID_VALUE,
    QEAF_DYN_ERR_NO_SPACE,
    QEAF_DYN_ERR_OVERFLOW,
    QEAF_DYN_ERR_SCHEMA_VERSION,
    QEAF_DYN_ERR_SCHEMA_PARAM_COUNT,
    QEAF_DYN_ERR_SCHEMA_EMPTY,
    QEAF_DYN_ERR_JSON
} qeaf_dyn_error_t;

/* ------------------------------------------------------------------ text */

typedef struct {
    char bytes[QEAF_DYN_MAX_TEXT];
    uint8_t len;
} qeaf_dyn_text_t;

typedef struct {
    char bytes[QEAF_DYN_MAX_ID];
    uint8_t len;
} qeaf_dyn_id_t;

typedef struct {
    int32_t x, y, w, h;
} qeaf_dyn_rect_t;

static inline size_t qeaf_dyn_strlen(const char *text)
{
    size_t length = 0;
    if(text == NULL) return 0;
    while(text[length] != '\0') length++;
    return length;
}

static inline int qeaf_dyn_char_eq(char a, char b)
{
    if(a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if(b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    return a == b;
}

static inline int qeaf_dyn_streq_ci(const char *a, const char *b)
{
    while(*a != '\0' && *b != '\0') {
        if(!qeaf_dyn_char_eq(*a, *b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static inline int qeaf_dyn_range_eq(const char *a, const char *b, size_t length)
{
    size_t i;
    for(i = 0; i < length; i++) {
        if(a[i] == '\0' || !qeaf_dyn_char_eq(a[i], b[i])) return 0;
    }
    return a[length] == '\0';
}

static inline qeaf_dyn_text_t qeaf_dyn_text(const char *value)
{
    qeaf_dyn_text_t text;
    size_t length = value != NULL ? qeaf_dyn_strlen(value) : 0;
    size_t i;
    text.len = 0;
    if(value == NULL) return text;
    if(length > QEAF_DYN_MAX_TEXT - 1) length = QEAF_DYN_MAX_TEXT - 1;
    for(i = 0; i < length; i++) text.bytes[i] = value[i];
    text.bytes[length] = '\0';
    text.len = (uint8_t)length;
    return text;
}

static inline qeaf_dyn_id_t qeaf_dyn_id_len(const char *value, size_t length)
{
    qeaf_dyn_id_t id;
    size_t i;
    if(length > QEAF_DYN_MAX_ID - 1) length = QEAF_DYN_MAX_ID - 1;
    for(i = 0; i < length; i++) id.bytes[i] = value[i];
    id.bytes[length] = '\0';
    id.len = (uint8_t)length;
    return id;
}

static inline const char *qeaf_dyn_strstr_ci(const char *haystack, const char *needle)
{
    size_t n = qeaf_dyn_strlen(needle);
    if(n == 0) return haystack;
    while(*haystack != '\0') {
        size_t i = 0;
        while(i < n && haystack[i] != '\0' && qeaf_dyn_char_eq(haystack[i], needle[i])) i++;
        if(i == n) return haystack;
        haystack++;
    }
    return NULL;
}

static inline const char *qeaf_dyn_text_str(const qeaf_dyn_text_t *text)
{
    return text->bytes;
}

static inline int qeaf_dyn_text_eq_ci(const qeaf_dyn_text_t *text, const char *value)
{
    return qeaf_dyn_streq_ci(text->bytes, value);
}

static inline qeaf_dyn_id_t qeaf_dyn_id(const char *value)
{
    qeaf_dyn_id_t id;
    size_t length = value != NULL ? qeaf_dyn_strlen(value) : 0;
    size_t i;
    id.len = 0;
    if(value == NULL) return id;
    if(length > QEAF_DYN_MAX_ID - 1) length = QEAF_DYN_MAX_ID - 1;
    for(i = 0; i < length; i++) id.bytes[i] = value[i];
    id.bytes[length] = '\0';
    id.len = (uint8_t)length;
    return id;
}

static inline int qeaf_dyn_id_eq(const qeaf_dyn_id_t *a, const qeaf_dyn_id_t *b)
{
    uint8_t i;
    if(a->len != b->len) return 0;
    for(i = 0; i < a->len; i++) if(a->bytes[i] != b->bytes[i]) return 0;
    return 1;
}

static inline int qeaf_dyn_id_matches(const qeaf_dyn_id_t *id, const char *value)
{
    return qeaf_dyn_streq_ci(id->bytes, value);
}

static inline int qeaf_dyn_id_empty(const qeaf_dyn_id_t *id)
{
    return id->len == 0;
}

/* ---------------------------------------------------------------- values */

typedef enum {
    QEAF_DYN_VALUE_TEXT = 0,
    QEAF_DYN_VALUE_COLOUR,
    QEAF_DYN_VALUE_INT,
    QEAF_DYN_VALUE_BOOL
} qeaf_dyn_value_kind_t;

typedef struct {
    uint8_t kind;
    int32_t number;
    uint16_t colour;
    uint8_t boolean;
    qeaf_dyn_text_t text;
} qeaf_dyn_value_t;

static inline qeaf_dyn_value_t qeaf_dyn_value_int(int32_t value)
{
    qeaf_dyn_value_t out;
    out.kind = QEAF_DYN_VALUE_INT; out.number = value; out.colour = 0;
    out.boolean = 0; out.text = qeaf_dyn_text("");
    return out;
}

static inline qeaf_dyn_value_t qeaf_dyn_value_bool(int value)
{
    qeaf_dyn_value_t out;
    out.kind = QEAF_DYN_VALUE_BOOL; out.number = 0; out.colour = 0;
    out.boolean = value ? 1 : 0; out.text = qeaf_dyn_text("");
    return out;
}

static inline qeaf_dyn_value_t qeaf_dyn_value_colour(uint16_t value)
{
    qeaf_dyn_value_t out;
    out.kind = QEAF_DYN_VALUE_COLOUR; out.number = 0; out.colour = value;
    out.boolean = 0; out.text = qeaf_dyn_text("");
    return out;
}

static inline qeaf_dyn_value_t qeaf_dyn_value_text(const char *value)
{
    qeaf_dyn_value_t out;
    out.kind = QEAF_DYN_VALUE_TEXT; out.number = 0; out.colour = 0;
    out.boolean = 0; out.text = qeaf_dyn_text(value);
    return out;
}

static inline int32_t qeaf_dyn_value_as_int(const qeaf_dyn_value_t *value)
{
    if(value->kind == QEAF_DYN_VALUE_INT) return value->number;
    if(value->kind == QEAF_DYN_VALUE_BOOL) return value->boolean;
    if(value->kind == QEAF_DYN_VALUE_COLOUR) return value->colour;
    {
        int32_t number = 0;
        int negative = 0;
        uint8_t i;
        for(i = 0; i < value->text.len; i++) {
            char c = value->text.bytes[i];
            if(i == 0 && c == '-') negative = 1;
            else if(c >= '0' && c <= '9') number = number * 10 + (c - '0');
        }
        return negative ? -number : number;
    }
}

static inline int qeaf_dyn_value_as_bool(const qeaf_dyn_value_t *value)
{
    if(value->kind == QEAF_DYN_VALUE_BOOL) return value->boolean;
    if(value->kind == QEAF_DYN_VALUE_INT) return value->number != 0;
    if(value->kind == QEAF_DYN_VALUE_COLOUR) return value->colour != 0;
    return qeaf_dyn_text_eq_ci(&value->text, "true") || qeaf_dyn_streq_ci(value->text.bytes, "1");
}

/* Parses #RRGGBB, #RGB or a decimal RGB565. */
static inline int qeaf_dyn_parse_colour(const char *text, uint16_t *out)
{
    uint32_t value = 0;
    size_t length = qeaf_dyn_strlen(text);
    if(length > 0 && text[0] == '#') {
        uint32_t r = 0, g = 0, b = 0;
        size_t i;
        if(length != 4 && length != 7) return 0;
        for(i = 1; i < length; i++) {
            char c = text[i];
            uint32_t digit;
            if(c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
            else if(c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
            else if(c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
            else return 0;
            if(length == 7) {
                size_t channel = (i - 1) / 2;
                uint32_t shifted = (channel == 0) ? (digit << 4) : digit;
                if(channel == 0) r = (r & 0xF) | shifted;
                else if(channel == 1) g = (g & 0xF) | shifted;
                else b = (b & 0xF) | shifted;
            } else {
                uint32_t expanded = digit * 255 / 15;
                if(i == 1) r = expanded;
                else if(i == 2) g = expanded;
                else b = expanded;
            }
        }
        *out = (uint16_t)(((r * 31 / 255) << 11) | ((g * 63 / 255) << 5) | (b * 31 / 255));
        return 1;
    }
    if(length == 0) return 0;
    for(size_t i = 0; i < length; i++) {
        if(text[i] < '0' || text[i] > '9') return 0;
        value = value * 10 + (uint32_t)(text[i] - '0');
    }
    if(value > 65535) return 0;
    *out = (uint16_t)value;
    return 1;
}

/* Parses text into the requested kind. */
static inline int qeaf_dyn_value_parse(uint8_t kind, const char *text, qeaf_dyn_value_t *out)
{
    switch(kind) {
    case QEAF_DYN_VALUE_TEXT: *out = qeaf_dyn_value_text(text); return 1;
    case QEAF_DYN_VALUE_BOOL:
        if(qeaf_dyn_streq_ci(text, "true") || qeaf_dyn_streq_ci(text, "1")) {
            *out = qeaf_dyn_value_bool(1); return 1;
        }
        if(qeaf_dyn_streq_ci(text, "false") || qeaf_dyn_streq_ci(text, "0")) {
            *out = qeaf_dyn_value_bool(0); return 1;
        }
        return 0;
    case QEAF_DYN_VALUE_INT: {
        int32_t number = 0; int negative = 0; size_t i;
        if(text[0] == '\0') return 0;
        for(i = 0; text[i] != '\0'; i++) {
            char c = text[i];
            if(i == 0 && c == '-') negative = 1;
            else if(c >= '0' && c <= '9') number = number * 10 + (c - '0');
            else return 0;
        }
        *out = qeaf_dyn_value_int(negative ? -number : number);
        return 1;
    }
    case QEAF_DYN_VALUE_COLOUR: {
        uint16_t colour;
        if(!qeaf_dyn_parse_colour(text, &colour)) return 0;
        *out = qeaf_dyn_value_colour(colour);
        return 1;
    }
    }
    return 0;
}

/* Coerces a value to `kind` (the AI2 invoke argument conversion). */
static inline int qeaf_dyn_coerce(uint8_t kind, const qeaf_dyn_value_t *value, qeaf_dyn_value_t *out)
{
    if(value->kind == kind) { *out = *value; return 1; }
    switch(kind) {
    case QEAF_DYN_VALUE_TEXT:
        if(value->kind == QEAF_DYN_VALUE_TEXT) return (*out = *value, 1);
        if(value->kind == QEAF_DYN_VALUE_INT) {
            char buffer[12]; int32_t n = value->number; int count = 0; int negative = n < 0;
            char digits[12];
            if(n == 0) { digits[count++] = '0'; }
            if(negative) n = -n;
            while(n > 0) { digits[count++] = (char)('0' + n % 10); n /= 10; }
            int pos = 0;
            if(negative) buffer[pos++] = '-';
            while(count > 0) buffer[pos++] = digits[--count];
            buffer[pos] = '\0';
            *out = qeaf_dyn_value_text(buffer);
            return 1;
        }
        *out = qeaf_dyn_value_text(qeaf_dyn_value_as_bool(value) ? "true" : "false");
        return 1;
    case QEAF_DYN_VALUE_INT: *out = qeaf_dyn_value_int(qeaf_dyn_value_as_int(value)); return 1;
    case QEAF_DYN_VALUE_BOOL: *out = qeaf_dyn_value_bool(qeaf_dyn_value_as_bool(value)); return 1;
    case QEAF_DYN_VALUE_COLOUR:
        if(value->kind == QEAF_DYN_VALUE_INT) { *out = qeaf_dyn_value_colour((uint16_t)value->number); return 1; }
        if(value->kind == QEAF_DYN_VALUE_TEXT) { uint16_t colour; if(!qeaf_dyn_parse_colour(value->text.bytes, &colour)) return 0; *out = qeaf_dyn_value_colour(colour); return 1; }
        if(value->kind == QEAF_DYN_VALUE_BOOL) { *out = qeaf_dyn_value_colour((uint16_t)value->boolean); return 1; }
        return 0;
    }
    return 0;
}

/* -------------------------------------------------------------- metadata */

typedef enum {
    QEAF_DYN_BUTTON = 0,
    QEAF_DYN_LABEL,
    QEAF_DYN_CARD,
    QEAF_DYN_CHECKBOX,
    QEAF_DYN_SLIDER,
    QEAF_DYN_TEXTBOX,
    QEAF_DYN_ROW,
    QEAF_DYN_COLUMN,
    QEAF_DYN_KIND_COUNT
} qeaf_dyn_kind_t;

typedef struct {
    const char *name;
    uint8_t kind;
    qeaf_dyn_value_t default_value;
    uint8_t designer_only;
    const char *description;
} qeaf_dyn_property_meta_t;

typedef struct {
    const char *name;
    const char *description;
} qeaf_dyn_function_meta_t;

typedef struct {
    const char *name;
    const char *description;
} qeaf_dyn_event_meta_t;

typedef struct {
    const char *type_name;
    const char *description;
    uint32_t version;
    uint8_t non_visible;
    const qeaf_dyn_property_meta_t *properties;
    uint8_t property_count;
    const qeaf_dyn_function_meta_t *functions;
    uint8_t function_count;
    const qeaf_dyn_event_meta_t *events;
    uint8_t event_count;
} qeaf_dyn_component_meta_t;

static inline qeaf_dyn_kind_t qeaf_dyn_kind_from_name(const char *name);

static inline const qeaf_dyn_component_meta_t *qeaf_dyn_meta(qeaf_dyn_kind_t kind);

static inline int qeaf_dyn_kind_is_arrangement(qeaf_dyn_kind_t kind)
{
    return kind == QEAF_DYN_ROW || kind == QEAF_DYN_COLUMN;
}

static inline int32_t qeaf_dyn_preferred_height(qeaf_dyn_kind_t kind)
{
    switch(kind) {
    case QEAF_DYN_BUTTON: return 72;
    case QEAF_DYN_LABEL: return 40;
    case QEAF_DYN_CARD: return 96;
    case QEAF_DYN_CHECKBOX: return 56;
    case QEAF_DYN_SLIDER: return 56;
    case QEAF_DYN_TEXTBOX: return 64;
    case QEAF_DYN_ROW:
    case QEAF_DYN_COLUMN: return 0;
    default: return 0;
    }
}

/* --------------------------------------------------------------- widget */

typedef struct {
    qeaf_dyn_text_t name;
    qeaf_dyn_value_t value;
} qeaf_dyn_override_t;

typedef struct {
    uint8_t kind;
    uint8_t used;
    qeaf_dyn_id_t id;
    qeaf_dyn_id_t parent;
    qeaf_dyn_rect_t rect;
    qeaf_dyn_override_t overrides[QEAF_DYN_MAX_OVERRIDES];
    uint8_t override_count;
} qeaf_dyn_widget_t;

static inline void qeaf_dyn_widget_init(qeaf_dyn_widget_t *widget, qeaf_dyn_kind_t kind,
                                        qeaf_dyn_id_t id, qeaf_dyn_id_t parent)
{
    uint8_t i;
    widget->kind = (uint8_t)kind;
    widget->used = 1;
    widget->id = id;
    widget->parent = parent;
    widget->rect.x = 0; widget->rect.y = 0; widget->rect.w = 0; widget->rect.h = 0;
    widget->override_count = 0;
    for(i = 0; i < QEAF_DYN_MAX_OVERRIDES; i++) {
        widget->overrides[i].name = qeaf_dyn_text("");
        widget->overrides[i].value = qeaf_dyn_value_int(0);
    }
}

static inline int qeaf_dyn_widget_find_override(const qeaf_dyn_widget_t *widget, const char *name)
{
    uint8_t i;
    for(i = 0; i < widget->override_count; i++) {
        if(qeaf_dyn_text_eq_ci(&widget->overrides[i].name, name)) return (int)i;
    }
    return -1;
}

/* Property value by name: override, else metadata default. */
static inline int qeaf_dyn_widget_get(const qeaf_dyn_widget_t *widget, const char *name,
                                      qeaf_dyn_value_t *out)
{
    const qeaf_dyn_component_meta_t *meta = qeaf_dyn_meta((qeaf_dyn_kind_t)widget->kind);
    int index = qeaf_dyn_widget_find_override(widget, name);
    uint8_t i;
    if(index >= 0) { *out = widget->overrides[index].value; return 1; }
    for(i = 0; i < meta->property_count; i++) {
        if(qeaf_dyn_streq_ci(meta->properties[i].name, name)) {
            *out = meta->properties[i].default_value;
            return 1;
        }
    }
    return 0;
}

static inline int qeaf_dyn_widget_set(qeaf_dyn_widget_t *widget, const char *name,
                                      const qeaf_dyn_value_t *value)
{
    const qeaf_dyn_component_meta_t *meta = qeaf_dyn_meta((qeaf_dyn_kind_t)widget->kind);
    const qeaf_dyn_property_meta_t *property = NULL;
    qeaf_dyn_value_t coerced;
    int index;
    uint8_t i;
    for(i = 0; i < meta->property_count; i++) {
        if(qeaf_dyn_streq_ci(meta->properties[i].name, name)) {
            property = &meta->properties[i];
            break;
        }
    }
    if(property == NULL) return QEAF_DYN_ERR_INVALID_PROPERTY;
    if(!qeaf_dyn_coerce(property->kind, value, &coerced)) return QEAF_DYN_ERR_INVALID_VALUE;
    index = qeaf_dyn_widget_find_override(widget, name);
    if(index >= 0) { widget->overrides[index].value = coerced; return 0; }
    if(widget->override_count >= QEAF_DYN_MAX_OVERRIDES) return QEAF_DYN_ERR_NO_SPACE;
    widget->overrides[widget->override_count].name = qeaf_dyn_text(name);
    widget->overrides[widget->override_count].value = coerced;
    widget->override_count++;
    return 0;
}

/* --------------------------------------------------------------- events */

typedef enum {
    QEAF_DYN_EVENT_COMPONENT_BUILT = 0,
    QEAF_DYN_EVENT_SCHEMA_CREATED,
    QEAF_DYN_EVENT_WIDGET_EVENT,
    QEAF_DYN_EVENT_PROPERTY_CHANGED
} qeaf_dyn_event_kind_t;

typedef struct {
    uint8_t kind;
    qeaf_dyn_id_t id;
    qeaf_dyn_text_t name;
    uint8_t parameter_count;
} qeaf_dyn_event_t;

/* -------------------------------------------------------------- renderer */

/* Drawing adapter supplied by the app (QEAF canvas, VQGraphies, test mock). */
typedef struct {
    void *user;
    void (*rect)(void *user, qeaf_dyn_rect_t rect, int32_t radius, uint16_t colour);
    void (*text)(void *user, int32_t x, int32_t y, const char *text, uint32_t size,
                 int bold, uint16_t fg, uint16_t bg);
    int32_t (*text_width)(void *user, const char *text, uint32_t size);
} qeaf_dyn_renderer_t;

/* -------------------------------------------------------------- registry */

typedef struct {
    qeaf_dyn_widget_t slots[QEAF_DYN_MAX_COMPONENTS];
    qeaf_dyn_id_t last_used_id;
    uint32_t id_counter;
    qeaf_dyn_event_t events[QEAF_DYN_MAX_EVENTS];
    uint8_t event_head;
    uint8_t event_tail;
    qeaf_dyn_rect_t screen;
    qeaf_dyn_widget_t ephemeral;
    uint8_t has_ephemeral;
} qeaf_dyn_registry_t;

static inline void qeaf_dyn_init(qeaf_dyn_registry_t *registry)
{
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) registry->slots[i].used = 0;
    registry->last_used_id = qeaf_dyn_id("");
    registry->id_counter = 0;
    for(i = 0; i < QEAF_DYN_MAX_EVENTS; i++) registry->events[i].kind = 0xFF;
    registry->event_head = 0;
    registry->event_tail = 0;
    registry->screen.x = 0; registry->screen.y = 0; registry->screen.w = 720; registry->screen.h = 1560;
    registry->has_ephemeral = 0;
}

static inline void qeaf_dyn_set_screen(qeaf_dyn_registry_t *registry, qeaf_dyn_rect_t rect)
{
    registry->screen = rect;
}

static inline void qeaf_dyn_push_event(qeaf_dyn_registry_t *registry, qeaf_dyn_event_t event)
{
    uint8_t next = (uint8_t)((registry->event_head + 1) % QEAF_DYN_MAX_EVENTS);
    if(next == registry->event_tail)
        registry->event_tail = (uint8_t)((registry->event_tail + 1) % QEAF_DYN_MAX_EVENTS);
    registry->events[registry->event_head] = event;
    registry->event_head = next;
}

static inline int qeaf_dyn_next_event(qeaf_dyn_registry_t *registry, qeaf_dyn_event_t *out)
{
    if(registry->event_tail == registry->event_head) return 0;
    *out = registry->events[registry->event_tail];
    registry->event_tail = (uint8_t)((registry->event_tail + 1) % QEAF_DYN_MAX_EVENTS);
    return 1;
}

static inline int qeaf_dyn_find(const qeaf_dyn_registry_t *registry, const char *id)
{
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(registry->slots[i].used && qeaf_dyn_id_matches(&registry->slots[i].id, id))
            return (int)i;
    }
    return -1;
}

static inline int qeaf_dyn_free_slot(const qeaf_dyn_registry_t *registry)
{
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(!registry->slots[i].used) return (int)i;
    }
    return -1;
}

static inline qeaf_dyn_widget_t *qeaf_dyn_get(qeaf_dyn_registry_t *registry, const char *id)
{
    int index = qeaf_dyn_find(registry, id);
    return index >= 0 ? &registry->slots[index] : NULL;
}

static inline const qeaf_dyn_widget_t *qeaf_dyn_get_const(const qeaf_dyn_registry_t *registry, const char *id)
{
    int index = qeaf_dyn_find(registry, id);
    return index >= 0 ? &registry->slots[index] : NULL;
}

static inline const char *qeaf_dyn_get_id(const qeaf_dyn_registry_t *registry, uint8_t index)
{
    if(index >= QEAF_DYN_MAX_COMPONENTS || !registry->slots[index].used) return "";
    return registry->slots[index].id.bytes;
}

static inline const char *qeaf_dyn_last_used_id(const qeaf_dyn_registry_t *registry)
{
    return registry->last_used_id.bytes;
}

static inline int qeaf_dyn_is_dynamic(const qeaf_dyn_registry_t *registry, const char *id)
{
    return qeaf_dyn_find(registry, id) >= 0;
}

/* Creates a component under `parent` (NULL = screen root). */
static inline int qeaf_dyn_create(qeaf_dyn_registry_t *registry, const char *parent,
                                  const char *type_name, const char *id)
{
    qeaf_dyn_kind_t kind;
    qeaf_dyn_id_t parent_id;
    int slot;
    qeaf_dyn_event_t event;
    if(type_name == NULL || id == NULL || id[0] == '\0') return QEAF_DYN_ERR_MISSING_ID;
    kind = qeaf_dyn_kind_from_name(type_name);
    if(kind == QEAF_DYN_KIND_COUNT) return QEAF_DYN_ERR_INVALID_COMPONENT;
    if(qeaf_dyn_find(registry, id) >= 0) return QEAF_DYN_ERR_DUPLICATE_ID;
    if(parent != NULL) {
        int parent_index = qeaf_dyn_find(registry, parent);
        if(parent_index < 0 || !qeaf_dyn_kind_is_arrangement((qeaf_dyn_kind_t)registry->slots[parent_index].kind))
            return QEAF_DYN_ERR_INVALID_PARENT;
        parent_id = registry->slots[parent_index].id;
    } else {
        parent_id = qeaf_dyn_id("");
    }
    slot = qeaf_dyn_free_slot(registry);
    if(slot < 0) return QEAF_DYN_ERR_NO_SPACE;
    qeaf_dyn_widget_init(&registry->slots[slot], kind, qeaf_dyn_id(id), parent_id);
    registry->last_used_id = qeaf_dyn_id(id);
    event.kind = QEAF_DYN_EVENT_COMPONENT_BUILT;
    event.id = qeaf_dyn_id(id);
    event.name = qeaf_dyn_text(type_name);
    event.parameter_count = 0;
    qeaf_dyn_push_event(registry, event);
    return 0;
}

/* Deterministic unique ID (`dc-<hex>`). */
static inline qeaf_dyn_id_t qeaf_dyn_generate_id(qeaf_dyn_registry_t *registry)
{
    for(;;) {
        char buffer[16];
        uint32_t value;
        int count = 0;
        int pos = 0;
        registry->id_counter++;
        value = registry->id_counter;
        buffer[pos++] = 'd';
        buffer[pos++] = 'c';
        buffer[pos++] = '-';
        {
            char digits[8];
            do {
                digits[count++] = "0123456789abcdef"[value % 16];
                value /= 16;
            } while(value > 0);
            while(count > 0) buffer[pos++] = digits[--count];
        }
        buffer[pos] = '\0';
        if(qeaf_dyn_find(registry, buffer) < 0) return qeaf_dyn_id(buffer);
    }
}

/* Creates with an auto-generated ID when `id` is empty. */
static inline int qeaf_dyn_create_sync(qeaf_dyn_registry_t *registry, const char *parent,
                                       const char *type_name, const char *id,
                                       qeaf_dyn_id_t *actual)
{
    qeaf_dyn_id_t generated;
    if(id == NULL || id[0] == '\0') {
        generated = qeaf_dyn_generate_id(registry);
        *actual = generated;
        return qeaf_dyn_create(registry, parent, type_name, generated.bytes);
    }
    *actual = qeaf_dyn_id(id);
    return qeaf_dyn_create(registry, parent, type_name, id);
}

/* Creates into the single ephemeral slot (drawable, not registered by ID). */
static inline int qeaf_dyn_create_ephemeral(qeaf_dyn_registry_t *registry, const char *parent,
                                            const char *type_name)
{
    qeaf_dyn_kind_t kind = qeaf_dyn_kind_from_name(type_name);
    qeaf_dyn_id_t parent_id;
    if(kind == QEAF_DYN_KIND_COUNT) return QEAF_DYN_ERR_INVALID_COMPONENT;
    if(parent != NULL) {
        int parent_index = qeaf_dyn_find(registry, parent);
        if(parent_index < 0 || !qeaf_dyn_kind_is_arrangement((qeaf_dyn_kind_t)registry->slots[parent_index].kind))
            return QEAF_DYN_ERR_INVALID_PARENT;
        parent_id = registry->slots[parent_index].id;
    } else {
        parent_id = qeaf_dyn_id("");
    }
    qeaf_dyn_widget_init(&registry->ephemeral, kind, qeaf_dyn_id(""), parent_id);
    registry->has_ephemeral = 1;
    return 0;
}

/* The original's ChangeId: substring replacement across every ID. */
static inline int qeaf_dyn_change_id(qeaf_dyn_registry_t *registry, const char *id, const char *new_id)
{
    uint8_t i;
    size_t id_len = qeaf_dyn_strlen(id);
    if(qeaf_dyn_find(registry, id) < 0 || qeaf_dyn_find(registry, new_id) >= 0)
        return QEAF_DYN_ERR_ID_TAKEN;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        char buffer[QEAF_DYN_MAX_ID * 2];
        size_t length = 0;
        const char *rest;
        if(!registry->slots[i].used) continue;
        rest = registry->slots[i].id.bytes;
        if(qeaf_dyn_strstr_ci(rest, id) == NULL) continue;
        while(1) {
            const char *hit = qeaf_dyn_strstr_ci(rest, id);
            if(hit == NULL) break;
            while(rest < hit && length < sizeof(buffer)) buffer[length++] = *rest++;
            for(size_t k = 0; k < qeaf_dyn_strlen(new_id) && length < sizeof(buffer); k++)
                buffer[length++] = new_id[k];
            rest += id_len;
        }
        while(*rest != '\0' && length < sizeof(buffer)) buffer[length++] = *rest++;
        registry->slots[i].id = qeaf_dyn_id_len(buffer, length);
    }
    return 0;
}

/* Exact ID replacement (the original's ReplaceId). */
static inline int qeaf_dyn_replace_id(qeaf_dyn_registry_t *registry, const char *id, const char *new_id)
{
    int index = qeaf_dyn_find(registry, id);
    if(index < 0 || qeaf_dyn_find(registry, new_id) >= 0) return QEAF_DYN_ERR_ID_TAKEN;
    registry->slots[index].id = qeaf_dyn_id(new_id);
    return 0;
}

static inline void qeaf_dyn_remove(qeaf_dyn_registry_t *registry, const char *id)
{
    int index = qeaf_dyn_find(registry, id);
    if(index >= 0) registry->slots[index].used = 0;
}

static inline void qeaf_dyn_remove_component(qeaf_dyn_registry_t *registry, const char *id)
{
    qeaf_dyn_remove(registry, id);
    if(registry->has_ephemeral && qeaf_dyn_id_matches(&registry->ephemeral.id, id))
        registry->has_ephemeral = 0;
}

/* Moves a component under another arrangement. */
static inline int qeaf_dyn_move_to(qeaf_dyn_registry_t *registry, const char *arrangement, const char *id)
{
    int parent_index = qeaf_dyn_find(registry, arrangement);
    int index = qeaf_dyn_find(registry, id);
    if(parent_index < 0 || index < 0) return QEAF_DYN_ERR_INVALID_PARENT;
    if(!qeaf_dyn_kind_is_arrangement((qeaf_dyn_kind_t)registry->slots[parent_index].kind))
        return QEAF_DYN_ERR_INVALID_PARENT;
    registry->slots[index].parent = registry->slots[parent_index].id;
    return 0;
}

/* 1-based order among siblings (0 when unparented). */
static inline int32_t qeaf_dyn_get_order(const qeaf_dyn_registry_t *registry, const char *id)
{
    int index = qeaf_dyn_find(registry, id);
    int32_t order = 0;
    uint8_t i;
    if(index < 0 || qeaf_dyn_id_empty(&registry->slots[index].parent)) return 0;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(registry->slots[i].used &&
           qeaf_dyn_id_eq(&registry->slots[i].parent, &registry->slots[index].parent)) {
            order++;
            if(i == (uint8_t)index) break;
        }
    }
    return order;
}

/* Moves a component to a 1-based sibling position (0 = end). */
static inline int qeaf_dyn_set_order(qeaf_dyn_registry_t *registry, const char *id, int32_t position)
{
    int index = qeaf_dyn_find(registry, id);
    uint8_t list[QEAF_DYN_MAX_COMPONENTS];
    uint8_t count = 0;
    uint8_t current = 0;
    uint8_t want;
    uint8_t i;
    if(index < 0) return QEAF_DYN_ERR_MISSING_ID;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(registry->slots[i].used &&
           qeaf_dyn_id_eq(&registry->slots[i].parent, &registry->slots[index].parent)) {
            list[count++] = i;
        }
    }
    if(count == 0) return 0;
    for(i = 0; i < count; i++) if(list[i] == (uint8_t)index) current = i;
    want = (position <= 0) ? (uint8_t)(count - 1)
                          : (uint8_t)((position - 1) < (count - 1) ? (position - 1) : (count - 1));
    if(want > current) {
        for(i = current; i < want; i++) {
            qeaf_dyn_widget_t temp = registry->slots[list[i]];
            registry->slots[list[i]] = registry->slots[list[i + 1]];
            registry->slots[list[i + 1]] = temp;
        }
    } else if(want < current) {
        for(i = current; i > want; i--) {
            qeaf_dyn_widget_t temp = registry->slots[list[i]];
            registry->slots[list[i]] = registry->slots[list[i - 1]];
            registry->slots[list[i - 1]] = temp;
        }
    }
    return 0;
}

static inline int qeaf_dyn_get_property(qeaf_dyn_registry_t *registry, const char *id,
                                        const char *name, qeaf_dyn_value_t *out)
{
    const qeaf_dyn_widget_t *widget = qeaf_dyn_get_const(registry, id);
    if(widget == NULL) return 0;
    return qeaf_dyn_widget_get(widget, name, out);
}

static inline int qeaf_dyn_set_property(qeaf_dyn_registry_t *registry, const char *id,
                                        const char *name, const qeaf_dyn_value_t *value)
{
    qeaf_dyn_widget_t *widget = qeaf_dyn_get(registry, id);
    qeaf_dyn_event_t event;
    int rc;
    if(widget == NULL) return QEAF_DYN_ERR_MISSING_ID;
    rc = qeaf_dyn_widget_set(widget, name, value);
    if(rc != 0) return rc;
    event.kind = QEAF_DYN_EVENT_PROPERTY_CHANGED;
    event.id = qeaf_dyn_id(id);
    event.name = qeaf_dyn_text(name);
    event.parameter_count = 0;
    qeaf_dyn_push_event(registry, event);
    return 0;
}

/* Invokes a metadata function; results go through `out`. */
static inline int qeaf_dyn_invoke(qeaf_dyn_registry_t *registry, const char *id,
                                  const char *name, const qeaf_dyn_value_t *args,
                                  uint8_t arg_count, qeaf_dyn_value_t *out)
{
    qeaf_dyn_widget_t *widget = qeaf_dyn_get(registry, id);
    const qeaf_dyn_component_meta_t *meta;
    qeaf_dyn_event_t event;
    uint8_t i;
    int supported = 0;
    if(widget == NULL) return QEAF_DYN_ERR_MISSING_ID;
    meta = qeaf_dyn_meta((qeaf_dyn_kind_t)widget->kind);
    for(i = 0; i < meta->function_count; i++) {
        if(qeaf_dyn_streq_ci(meta->functions[i].name, name)) { supported = 1; break; }
    }
    if(!supported) return QEAF_DYN_ERR_INVALID_PROPERTY;
    event.id = widget->id;
    event.parameter_count = 0;
    if(qeaf_dyn_streq_ci(name, "PerformClick")) {
        event.kind = QEAF_DYN_EVENT_WIDGET_EVENT;
        event.name = qeaf_dyn_text("Clicked");
        qeaf_dyn_push_event(registry, event);
        *out = qeaf_dyn_value_bool(1);
        return 0;
    }
    if(qeaf_dyn_streq_ci(name, "Toggle")) {
        qeaf_dyn_value_t checked;
        qeaf_dyn_widget_get(widget, "Checked", &checked);
        *out = qeaf_dyn_value_bool(!qeaf_dyn_value_as_bool(&checked));
        qeaf_dyn_widget_set(widget, "Checked", out);
        event.kind = QEAF_DYN_EVENT_WIDGET_EVENT;
        event.name = qeaf_dyn_text("Changed");
        qeaf_dyn_push_event(registry, event);
        return 0;
    }
    if(qeaf_dyn_streq_ci(name, "SetValue")) {
        qeaf_dyn_value_t value = arg_count > 0 ? args[0] : qeaf_dyn_value_int(0);
        qeaf_dyn_value_t coerced = qeaf_dyn_value_int(qeaf_dyn_value_as_int(&value));
        qeaf_dyn_widget_set(widget, "Value", &coerced);
        *out = coerced;
        event.kind = QEAF_DYN_EVENT_WIDGET_EVENT;
        event.name = qeaf_dyn_text("PositionChanged");
        qeaf_dyn_push_event(registry, event);
        return 0;
    }
    if(qeaf_dyn_streq_ci(name, "Clear")) {
        qeaf_dyn_value_t empty = qeaf_dyn_value_text("");
        qeaf_dyn_widget_set(widget, "Text", &empty);
        *out = empty;
        event.kind = QEAF_DYN_EVENT_WIDGET_EVENT;
        event.name = qeaf_dyn_text("TextChanged");
        qeaf_dyn_push_event(registry, event);
        return 0;
    }
    return QEAF_DYN_ERR_INVALID_PROPERTY;
}

/* ---------------------------------------------------------------- layout */

static inline int32_t qeaf_dyn_children_count(const qeaf_dyn_registry_t *registry, qeaf_dyn_id_t parent)
{
    int32_t count = 0;
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(registry->slots[i].used && qeaf_dyn_id_eq(&registry->slots[i].parent, &parent)) count++;
    }
    return count;
}

static inline void qeaf_dyn_layout_parent(qeaf_dyn_registry_t *registry, qeaf_dyn_id_t parent,
                                          qeaf_dyn_rect_t area, int vertical)
{
    int32_t margin = 12;
    int32_t cursor = area.y + margin;
    int32_t x_cursor = area.x + margin;
    int32_t inner_w = area.w - margin * 2;
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        qeaf_dyn_kind_t kind;
        int32_t height;
        qeaf_dyn_rect_t rect;
        qeaf_dyn_id_t id;
        if(!registry->slots[i].used || !qeaf_dyn_id_eq(&registry->slots[i].parent, &parent)) continue;
        kind = (qeaf_dyn_kind_t)registry->slots[i].kind;
        height = qeaf_dyn_preferred_height(kind);
        if(qeaf_dyn_kind_is_arrangement(kind)) {
            qeaf_dyn_value_t gap_value;
            int32_t gap = 8;
            int32_t children = qeaf_dyn_children_count(registry, registry->slots[i].id);
            if(qeaf_dyn_widget_get(&registry->slots[i], "Gap", &gap_value))
                gap = qeaf_dyn_value_as_int(&gap_value);
            height = children * (56 + gap) + margin * 2;
        }
        if(vertical) {
            rect.x = area.x + margin; rect.y = cursor; rect.w = inner_w; rect.h = height;
            cursor += height + 8;
        } else {
            rect.x = x_cursor; rect.y = area.y + margin; rect.w = inner_w / 2; rect.h = height;
            x_cursor += inner_w / 2 + 8;
        }
        registry->slots[i].rect = rect;
        id = registry->slots[i].id;
        qeaf_dyn_layout_parent(registry, id, rect, kind != QEAF_DYN_ROW);
    }
}

static inline void qeaf_dyn_layout(qeaf_dyn_registry_t *registry)
{
    qeaf_dyn_layout_parent(registry, qeaf_dyn_id(""), registry->screen, 1);
}

/* ------------------------------------------------------------------ draw */

static inline void qeaf_dyn_draw_widget(const qeaf_dyn_widget_t *widget,
                                        const qeaf_dyn_renderer_t *renderer)
{
    qeaf_dyn_value_t value;
    uint16_t background = 0xFFFF;
    uint16_t text_colour = 0x0000;
    int32_t font = 24;
    int32_t radius = 8;
    qeaf_dyn_text_t text = qeaf_dyn_text("");
    if(qeaf_dyn_widget_get(widget, "Visible", &value) && !qeaf_dyn_value_as_bool(&value)) return;
    if(qeaf_dyn_widget_get(widget, "BackgroundColor", &value) && value.kind == QEAF_DYN_VALUE_COLOUR)
        background = value.colour;
    if(qeaf_dyn_widget_get(widget, "TextColor", &value) && value.kind == QEAF_DYN_VALUE_COLOUR)
        text_colour = value.colour;
    if(qeaf_dyn_widget_get(widget, "FontSize", &value)) font = qeaf_dyn_value_as_int(&value);
    if(font < 8) font = 8;
    if(qeaf_dyn_widget_get(widget, "CornerRadius", &value)) radius = qeaf_dyn_value_as_int(&value);
    if(qeaf_dyn_widget_get(widget, "Text", &value)) text = value.text;
    switch((qeaf_dyn_kind_t)widget->kind) {
    case QEAF_DYN_BUTTON: {
        int32_t width;
        renderer->rect(renderer->user, widget->rect, radius, background);
        width = renderer->text_width(renderer->user, text.bytes, (uint32_t)font);
        renderer->text(renderer->user, widget->rect.x + (widget->rect.w - width) / 2,
                       widget->rect.y + (widget->rect.h - font) / 2,
                       text.bytes, (uint32_t)font, 1, text_colour, background);
        break;
    }
    case QEAF_DYN_LABEL:
        renderer->text(renderer->user, widget->rect.x, widget->rect.y, text.bytes,
                       (uint32_t)font, 0, text_colour, background);
        break;
    case QEAF_DYN_CARD:
        renderer->rect(renderer->user, widget->rect, radius, background);
        break;
    case QEAF_DYN_CHECKBOX: {
        qeaf_dyn_rect_t box = { widget->rect.x, widget->rect.y + 8, 32, 32 };
        renderer->rect(renderer->user, box, 6, background);
        if(qeaf_dyn_widget_get(widget, "Checked", &value) && qeaf_dyn_value_as_bool(&value)) {
            qeaf_dyn_rect_t inner = { box.x + 8, box.y + 8, 16, 16 };
            renderer->rect(renderer->user, inner, 4, text_colour);
        }
        renderer->text(renderer->user, widget->rect.x + 44, widget->rect.y + 8, text.bytes,
                       (uint32_t)font, 0, text_colour, background);
        break;
    }
    case QEAF_DYN_SLIDER: {
        qeaf_dyn_rect_t track = { widget->rect.x, widget->rect.y + 24, widget->rect.w, 8 };
        int32_t minimum = 0, maximum = 100, current = 0, span, knob;
        renderer->rect(renderer->user, track, 4, background);
        if(qeaf_dyn_widget_get(widget, "MinValue", &value)) minimum = qeaf_dyn_value_as_int(&value);
        if(qeaf_dyn_widget_get(widget, "MaxValue", &value)) maximum = qeaf_dyn_value_as_int(&value);
        if(qeaf_dyn_widget_get(widget, "Value", &value)) current = qeaf_dyn_value_as_int(&value);
        span = maximum > minimum ? maximum - minimum : 1;
        if(current < minimum) current = minimum;
        if(current > maximum) current = maximum;
        knob = track.x + (track.w - 24) * (current - minimum) / span;
        renderer->rect(renderer->user, (qeaf_dyn_rect_t){ knob, widget->rect.y + 16, 24, 24 },
                       12, text_colour);
        break;
    }
    case QEAF_DYN_TEXTBOX: {
        qeaf_dyn_value_t hint;
        renderer->rect(renderer->user, widget->rect, radius, background);
        if(text.len == 0 && qeaf_dyn_widget_get(widget, "Hint", &hint)) text = hint.text;
        renderer->text(renderer->user, widget->rect.x + 12,
                       widget->rect.y + (widget->rect.h - font) / 2, text.bytes,
                       (uint32_t)font, 0, text_colour, background);
        break;
    }
    case QEAF_DYN_ROW:
    case QEAF_DYN_COLUMN:
    default:
        break;
    }
}

static inline void qeaf_dyn_draw_parent(const qeaf_dyn_registry_t *registry, qeaf_dyn_id_t parent,
                                        const qeaf_dyn_renderer_t *renderer)
{
    uint8_t i;
    for(i = 0; i < QEAF_DYN_MAX_COMPONENTS; i++) {
        if(!registry->slots[i].used || !qeaf_dyn_id_eq(&registry->slots[i].parent, &parent)) continue;
        qeaf_dyn_draw_widget(&registry->slots[i], renderer);
        if(qeaf_dyn_kind_is_arrangement((qeaf_dyn_kind_t)registry->slots[i].kind))
            qeaf_dyn_draw_parent(registry, registry->slots[i].id, renderer);
    }
}

static inline void qeaf_dyn_draw(const qeaf_dyn_registry_t *registry,
                                 const qeaf_dyn_renderer_t *renderer)
{
    if(renderer == NULL || renderer->rect == NULL) return;
    qeaf_dyn_draw_parent(registry, qeaf_dyn_id(""), renderer);
}

/* --------------------------------------------------------------- json */

typedef enum {
    QEAF_DYN_JSON_NULL = 0,
    QEAF_DYN_JSON_BOOL,
    QEAF_DYN_JSON_NUMBER,
    QEAF_DYN_JSON_STRING,
    QEAF_DYN_JSON_ARRAY,
    QEAF_DYN_JSON_OBJECT
} qeaf_dyn_json_kind_t;

typedef struct {
    uint8_t kind;
    uint16_t key_start, key_len;
    uint16_t text_start, text_len;
    int32_t number;
    uint8_t boolean;
    int16_t first;
    int16_t next;
} qeaf_dyn_json_node_t;

typedef struct {
    const char *src;
    uint32_t length;
    qeaf_dyn_json_node_t nodes[QEAF_DYN_JSON_NODES];
    uint16_t count;
    uint16_t root;
} qeaf_dyn_json_t;

static inline void qeaf_dyn_json_skip(const qeaf_dyn_json_t *json, uint32_t *pos)
{
    while(*pos < json->length) {
        char c = json->src[*pos];
        if(c == ' ' || c == '\t' || c == '\r' || c == '\n') (*pos)++;
        else break;
    }
}

static inline int16_t qeaf_dyn_json_new(qeaf_dyn_json_t *json, uint8_t kind)
{
    uint16_t index;
    if(json->count >= QEAF_DYN_JSON_NODES) return -1;
    index = json->count++;
    json->nodes[index].kind = kind;
    json->nodes[index].key_start = 0;
    json->nodes[index].key_len = 0;
    json->nodes[index].text_start = 0;
    json->nodes[index].text_len = 0;
    json->nodes[index].number = 0;
    json->nodes[index].boolean = 0;
    json->nodes[index].first = -1;
    json->nodes[index].next = -1;
    return (int16_t)index;
}

static inline void qeaf_dyn_json_link(qeaf_dyn_json_t *json, uint16_t parent, uint16_t child)
{
    if(json->nodes[parent].first < 0) {
        json->nodes[parent].first = (int16_t)child;
        return;
    }
    {
        uint16_t last = (uint16_t)json->nodes[parent].first;
        while(json->nodes[last].next >= 0) last = (uint16_t)json->nodes[last].next;
        json->nodes[last].next = (int16_t)child;
    }
}

static inline int16_t qeaf_dyn_json_parse_value(qeaf_dyn_json_t *json, uint32_t *pos);

static inline int16_t qeaf_dyn_json_parse_string(qeaf_dyn_json_t *json, uint32_t *pos,
                                                  uint16_t *start, uint16_t *len)
{
    uint32_t begin;
    if(*pos >= json->length || json->src[*pos] != '"') return -1;
    (*pos)++;
    begin = *pos;
    while(*pos < json->length) {
        char c = json->src[*pos];
        if(c == '"') {
            *start = (uint16_t)begin;
            *len = (uint16_t)(*pos - begin);
            (*pos)++;
            return 0;
        }
        if(c == '\\') return -1;
        (*pos)++;
    }
    return -1;
}

static inline int16_t qeaf_dyn_json_parse_value(qeaf_dyn_json_t *json, uint32_t *pos)
{
    int16_t node;
    qeaf_dyn_json_skip(json, pos);
    if(*pos >= json->length) return -1;
    {
        char c = json->src[*pos];
        if(c == '{' || c == '[') {
            int object = c == '{';
            (*pos)++;
            node = qeaf_dyn_json_new(json, object ? QEAF_DYN_JSON_OBJECT : QEAF_DYN_JSON_ARRAY);
            if(node < 0) return -1;
            for(;;) {
                qeaf_dyn_json_skip(json, pos);
                if(*pos >= json->length) return -1;
                {
                    char next = json->src[*pos];
                    if((object && next == '}') || (!object && next == ']')) {
                        (*pos)++;
                        return node;
                    }
                }
                if(object) {
                    uint16_t key_start, key_len;
                    int16_t child;
                    if(qeaf_dyn_json_parse_string(json, pos, &key_start, &key_len) != 0) return -1;
                    qeaf_dyn_json_skip(json, pos);
                    if(*pos >= json->length || json->src[*pos] != ':') return -1;
                    (*pos)++;
                    child = qeaf_dyn_json_parse_value(json, pos);
                    if(child < 0) return -1;
                    json->nodes[child].key_start = key_start;
                    json->nodes[child].key_len = key_len;
                    qeaf_dyn_json_link(json, (uint16_t)node, (uint16_t)child);
                } else {
                    int16_t child = qeaf_dyn_json_parse_value(json, pos);
                    if(child < 0) return -1;
                    qeaf_dyn_json_link(json, (uint16_t)node, (uint16_t)child);
                }
                qeaf_dyn_json_skip(json, pos);
                if(*pos < json->length && json->src[*pos] == ',') (*pos)++;
            }
        }
        if(c == '"') {
            uint16_t start, len;
            if(qeaf_dyn_json_parse_string(json, pos, &start, &len) != 0) return -1;
            node = qeaf_dyn_json_new(json, QEAF_DYN_JSON_STRING);
            if(node < 0) return -1;
            json->nodes[node].text_start = start;
            json->nodes[node].text_len = len;
            return node;
        }
        if(c == 't' || c == 'f') {
            const char *literal = c == 't' ? "true" : "false";
            uint32_t n = 0;
            while(literal[n] != '\0') {
                if(*pos + n >= json->length || json->src[*pos + n] != literal[n]) return -1;
                n++;
            }
            *pos += n;
            node = qeaf_dyn_json_new(json, QEAF_DYN_JSON_BOOL);
            if(node < 0) return -1;
            json->nodes[node].boolean = c == 't' ? 1 : 0;
            return node;
        }
        if(c == 'n') {
            if(*pos + 4 > json->length || json->src[*pos] != 'n' || json->src[*pos + 1] != 'u' ||
               json->src[*pos + 2] != 'l' || json->src[*pos + 3] != 'l') return -1;
            *pos += 4;
            return qeaf_dyn_json_new(json, QEAF_DYN_JSON_NULL);
        }
        if(c == '-' || (c >= '0' && c <= '9')) {
            uint32_t begin = *pos;
            int32_t value = 0;
            int negative = 0;
            if(c == '-') { negative = 1; (*pos)++; }
            while(*pos < json->length && json->src[*pos] >= '0' && json->src[*pos] <= '9') {
                value = value * 10 + (json->src[*pos] - '0');
                (*pos)++;
            }
            node = qeaf_dyn_json_new(json, QEAF_DYN_JSON_NUMBER);
            if(node < 0) return -1;
            json->nodes[node].number = negative ? -value : value;
            json->nodes[node].text_start = (uint16_t)begin;
            json->nodes[node].text_len = (uint16_t)(*pos - begin);
            return node;
        }
    }
    return -1;
}

static inline int qeaf_dyn_json_parse(qeaf_dyn_json_t *json, const char *src)
{
    uint32_t pos = 0;
    json->src = src;
    json->length = (uint32_t)qeaf_dyn_strlen(src);
    json->count = 0;
    json->root = 0;
    {
        int16_t root = qeaf_dyn_json_parse_value(json, &pos);
        if(root < 0) return QEAF_DYN_ERR_JSON;
        json->root = (uint16_t)root;
    }
    return 0;
}

static inline const char *qeaf_dyn_json_key(const qeaf_dyn_json_t *json, uint16_t node)
{
    return json->src + json->nodes[node].key_start;
}

static inline int qeaf_dyn_json_key_is(const qeaf_dyn_json_t *json, uint16_t node, const char *key)
{
    return qeaf_dyn_range_eq(key, json->src + json->nodes[node].key_start, json->nodes[node].key_len);
}

static inline uint16_t qeaf_dyn_json_member(const qeaf_dyn_json_t *json, uint16_t node, const char *key)
{
    int16_t child;
    if(json->nodes[node].kind != QEAF_DYN_JSON_OBJECT) return 0xFFFF;
    child = json->nodes[node].first;
    while(child >= 0) {
        if(qeaf_dyn_json_key_is(json, (uint16_t)child, key)) return (uint16_t)child;
        child = json->nodes[child].next;
    }
    return 0xFFFF;
}

/* Text for string/number/bool members; NULL otherwise. */
static inline int qeaf_dyn_json_value_text(const qeaf_dyn_json_t *json, uint16_t node,
                                            const char **text, uint16_t *length)
{
    const qeaf_dyn_json_node_t *n = &json->nodes[node];
    if(n->kind == QEAF_DYN_JSON_STRING || n->kind == QEAF_DYN_JSON_NUMBER) {
        *text = json->src + n->text_start;
        *length = n->text_len;
        return 1;
    }
    if(n->kind == QEAF_DYN_JSON_BOOL) {
        *text = n->boolean ? "true" : "false";
        *length = (uint16_t)(n->boolean ? 4 : 5);
        return 1;
    }
    return 0;
}

/* Replaces {key} placeholders into out. */
static inline int qeaf_dyn_substitute(const char *text, uint32_t text_len,
                                       const char *const *keys, uint16_t key_count,
                                       const char *const *params,
                                       char *out, uint32_t cap, uint32_t *out_len)
{
    uint32_t pos = 0;
    uint32_t len = 0;
    while(pos < text_len) {
        const char *open = NULL;
        uint32_t open_pos = 0;
        uint32_t i;
        for(i = pos; i < text_len; i++) {
            if(text[i] == '{') { open = text + i; open_pos = i; break; }
        }
        if(open == NULL) {
            for(i = pos; i < text_len; i++) { if(len >= cap) return QEAF_DYN_ERR_OVERFLOW; out[len++] = text[i]; }
            break;
        }
        for(i = pos; i < open_pos; i++) { if(len >= cap) return QEAF_DYN_ERR_OVERFLOW; out[len++] = text[i]; }
        {
            uint32_t close_pos = open_pos;
            while(close_pos < text_len && text[close_pos] != '}') close_pos++;
            if(close_pos >= text_len) {
                for(i = open_pos; i < text_len; i++) { if(len >= cap) return QEAF_DYN_ERR_OVERFLOW; out[len++] = text[i]; }
                break;
            }
            {
                uint32_t key_len = close_pos - open_pos - 1;
                int replaced = 0;
                for(i = 0; i < key_count; i++) {
                    if(qeaf_dyn_strlen(keys[i]) == key_len) {
                        uint32_t k;
                        int same = 1;
                        for(k = 0; k < key_len; k++) if(keys[i][k] != text[open_pos + 1 + k]) same = 0;
                        if(same) {
                            const char *value = params[i];
                            while(*value != '\0') { if(len >= cap) return QEAF_DYN_ERR_OVERFLOW; out[len++] = *value++; }
                            replaced = 1;
                            break;
                        }
                    }
                }
                if(!replaced) {
                    for(i = open_pos; i <= close_pos; i++) { if(len >= cap) return QEAF_DYN_ERR_OVERFLOW; out[len++] = text[i]; }
                }
            }
            pos = close_pos + 1;
        }
    }
    *out_len = len;
    return 0;
}

/* Applies a JSON template (the original Schema block). */
static inline int qeaf_dyn_schema_component(qeaf_dyn_registry_t *registry, const qeaf_dyn_json_t *json,
                                             uint16_t node, qeaf_dyn_id_t parent,
                                             const char *const *keys, uint16_t key_count,
                                             const char *const *params, uint32_t *created);

static inline int qeaf_dyn_schema(qeaf_dyn_registry_t *registry, const char *template,
                                   const char *const *params, uint16_t param_count,
                                   uint32_t *created)
{
    qeaf_dyn_json_t json;
    uint16_t version_node;
    uint16_t components;
    uint16_t node;
    uint16_t key_count = 0;
    const char *key_list[QEAF_DYN_MAX_SCHEMA_PARAMS];
    char name_buffer[QEAF_DYN_MAX_TEXT];
    uint32_t name_len = 0;
    uint32_t count = 0;
    int rc = qeaf_dyn_json_parse(&json, template);
    if(rc != 0) return rc;
    version_node = qeaf_dyn_json_member(&json, json.root, "metadata-version");
    if(version_node == 0xFFFF) return QEAF_DYN_ERR_SCHEMA_VERSION;
    if(json.nodes[version_node].kind == QEAF_DYN_JSON_NUMBER) {
        if(json.nodes[version_node].number != 1) return QEAF_DYN_ERR_SCHEMA_VERSION;
    } else if(json.nodes[version_node].kind == QEAF_DYN_JSON_STRING) {
        const qeaf_dyn_json_node_t *n = &json.nodes[version_node];
        if(n->text_len != 1 || json.src[n->text_start] != '1') return QEAF_DYN_ERR_SCHEMA_VERSION;
    } else {
        return QEAF_DYN_ERR_SCHEMA_VERSION;
    }
    {
        uint16_t name_node = qeaf_dyn_json_member(&json, json.root, "name");
        if(name_node != 0xFFFF) {
            const char *text;
            uint16_t length;
            if(qeaf_dyn_json_value_text(&json, name_node, &text, &length)) {
                if(length >= sizeof(name_buffer)) length = sizeof(name_buffer) - 1;
                for(uint16_t i = 0; i < length; i++) name_buffer[i] = text[i];
                name_len = length;
            }
        }
    }
    node = qeaf_dyn_json_member(&json, json.root, "keys");
    if(node != 0xFFFF) {
        int16_t child = json.nodes[node].first;
        while(child >= 0) {
            const qeaf_dyn_json_node_t *n = &json.nodes[child];
            if(n->kind != QEAF_DYN_JSON_STRING) return QEAF_DYN_ERR_JSON;
            if(key_count >= QEAF_DYN_MAX_SCHEMA_PARAMS) return QEAF_DYN_ERR_OVERFLOW;
            {
                char key_storage[QEAF_DYN_MAX_SCHEMA_PARAMS][QEAF_DYN_MAX_NAME];
                if(n->text_len >= QEAF_DYN_MAX_NAME) return QEAF_DYN_ERR_OVERFLOW;
                for(uint16_t i = 0; i < n->text_len; i++) key_storage[key_count][i] = json.src[n->text_start + i];
                key_storage[key_count][n->text_len] = '\0';
                key_list[key_count] = key_storage[key_count];
            }
            key_count++;
            child = json.nodes[child].next;
        }
    }
    if(key_count != param_count) return QEAF_DYN_ERR_SCHEMA_PARAM_COUNT;
    components = qeaf_dyn_json_member(&json, json.root, "components");
    if(components == 0xFFFF) return QEAF_DYN_ERR_SCHEMA_EMPTY;
    node = (uint16_t)json.nodes[components].first;
    while(node != 0xFFFF) {
        rc = qeaf_dyn_schema_component(registry, &json, node, qeaf_dyn_id(""),
                                        key_list, key_count, params, &count);
        if(rc != 0) return rc;
        node = (uint16_t)json.nodes[node].next;
    }
    if(count == 0) return QEAF_DYN_ERR_SCHEMA_EMPTY;
    {
        qeaf_dyn_event_t event;
        event.kind = QEAF_DYN_EVENT_SCHEMA_CREATED;
        event.id = qeaf_dyn_id("");
        name_buffer[name_len] = '\0';
        event.name = qeaf_dyn_text(name_buffer);
        event.parameter_count = (uint8_t)param_count;
        qeaf_dyn_push_event(registry, event);
    }
    *created = count;
    return 0;
}

static inline int qeaf_dyn_schema_component(qeaf_dyn_registry_t *registry, const qeaf_dyn_json_t *json,
                                             uint16_t node, qeaf_dyn_id_t parent,
                                             const char *const *keys, uint16_t key_count,
                                             const char *const *params, uint32_t *created)
{
    uint16_t id_node = qeaf_dyn_json_member(json, node, "id");
    uint16_t type_node = qeaf_dyn_json_member(json, node, "type");
    char id_buffer[QEAF_DYN_MAX_ID];
    char type_buffer[QEAF_DYN_MAX_ID];
    uint32_t id_len = 0;
    uint32_t type_len = 0;
    int rc;
    if(id_node == 0xFFFF || type_node == 0xFFFF) return QEAF_DYN_ERR_JSON;
    {
        const char *text;
        uint16_t length;
        if(!qeaf_dyn_json_value_text(json, id_node, &text, &length)) return QEAF_DYN_ERR_JSON;
        rc = qeaf_dyn_substitute(text, length, keys, key_count, params, id_buffer, sizeof(id_buffer) - 1, &id_len);
        if(rc != 0) return rc;
        id_buffer[id_len] = '\0';
        if(!qeaf_dyn_json_value_text(json, type_node, &text, &length)) return QEAF_DYN_ERR_JSON;
        rc = qeaf_dyn_substitute(text, length, keys, key_count, params, type_buffer, sizeof(type_buffer) - 1, &type_len);
        if(rc != 0) return rc;
        type_buffer[type_len] = '\0';
    }
    {
        const char *parent_str = qeaf_dyn_id_empty(&parent) ? NULL : parent.bytes;
        rc = qeaf_dyn_create(registry, parent_str, type_buffer, id_buffer);
        if(rc != 0) return rc;
    }
    (*created)++;
    {
        uint16_t properties = qeaf_dyn_json_member(json, node, "properties");
        if(properties != 0xFFFF) {
            int16_t child = json->nodes[properties].first;
            while(child >= 0) {
                const char *key = qeaf_dyn_json_key(json, (uint16_t)child);
                uint16_t key_len = json->nodes[child].key_len;
                char name_buffer[QEAF_DYN_MAX_NAME];
                uint32_t name_len = 0;
                const char *text;
                uint16_t text_len;
                qeaf_dyn_widget_t *widget;
                qeaf_dyn_value_t value;
                uint8_t kind = QEAF_DYN_VALUE_TEXT;
                rc = qeaf_dyn_substitute(key, key_len, keys, key_count, params,
                                          name_buffer, sizeof(name_buffer) - 1, &name_len);
                if(rc != 0) return rc;
                name_buffer[name_len] = '\0';
                widget = qeaf_dyn_get(registry, id_buffer);
                if(widget != NULL) {
                    const qeaf_dyn_component_meta_t *meta = qeaf_dyn_meta((qeaf_dyn_kind_t)widget->kind);
                    uint8_t p;
                    for(p = 0; p < meta->property_count; p++) {
                        if(qeaf_dyn_streq_ci(meta->properties[p].name, name_buffer)) {
                            kind = meta->properties[p].kind;
                            break;
                        }
                    }
                    if(p == meta->property_count) return QEAF_DYN_ERR_INVALID_PROPERTY;
                }
                if(!qeaf_dyn_json_value_text(json, (uint16_t)child, &text, &text_len))
                    return QEAF_DYN_ERR_JSON;
                {
                    char value_buffer[QEAF_DYN_MAX_TEXT];
                    uint32_t value_len = 0;
                    rc = qeaf_dyn_substitute(text, text_len, keys, key_count, params,
                                              value_buffer, sizeof(value_buffer) - 1, &value_len);
                    if(rc != 0) return rc;
                    value_buffer[value_len] = '\0';
                    if(!qeaf_dyn_value_parse(kind, value_buffer, &value))
                        return QEAF_DYN_ERR_INVALID_VALUE;
                }
                rc = qeaf_dyn_set_property(registry, id_buffer, name_buffer, &value);
                if(rc != 0) return rc;
                child = json->nodes[child].next;
            }
        }
    }
    {
        uint16_t children = qeaf_dyn_json_member(json, node, "components");
        if(children != 0xFFFF) {
            int16_t child = json->nodes[children].first;
            while(child >= 0) {
                rc = qeaf_dyn_schema_component(registry, json, (uint16_t)child,
                                                qeaf_dyn_id(id_buffer), keys, key_count,
                                                params, created);
                if(rc != 0) return rc;
                child = json->nodes[child].next;
            }
        }
    }
    return 0;
}

// ------------------------------------------------------------ metadata tables

#define QEAF_DYN_DEFAULT_INT(v)    { QEAF_DYN_VALUE_INT, (v), 0, 0, { "", 0 } }
#define QEAF_DYN_DEFAULT_BOOL(v)   { QEAF_DYN_VALUE_BOOL, 0, 0, (v), { "", 0 } }
#define QEAF_DYN_DEFAULT_COLOUR(v) { QEAF_DYN_VALUE_COLOUR, 0, (v), 0, { "", 0 } }
#define QEAF_DYN_DEFAULT_TEXT(s)   { QEAF_DYN_VALUE_TEXT, 0, 0, 0, { (s), 0 } }

static const qeaf_dyn_property_meta_t qeaf_dyn_button_properties[] = {
    { "Text", QEAF_DYN_VALUE_TEXT, QEAF_DYN_DEFAULT_TEXT(""), 0, "Button caption" },
    { "TextColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0x2104), 0, "Caption colour" },
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0x0590), 0, "Fill colour" },
    { "FontSize", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(24), 0, "Text size in px" },
    { "CornerRadius", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(999), 0, "Corner radius" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
    { "Enabled", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it accepts input" },
};
static const qeaf_dyn_function_meta_t qeaf_dyn_button_functions[] = {
    { "PerformClick", "Fires the Clicked event" },
};
static const qeaf_dyn_event_meta_t qeaf_dyn_button_events[] = {
    { "Clicked", "Button was clicked" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_label_properties[] = {
    { "Text", QEAF_DYN_VALUE_TEXT, QEAF_DYN_DEFAULT_TEXT(""), 0, "Label caption" },
    { "TextColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0x2104), 0, "Text colour" },
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0xFFFF), 0, "Background colour" },
    { "FontSize", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(24), 0, "Text size in px" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_card_properties[] = {
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0xFFFF), 0, "Fill colour" },
    { "CornerRadius", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(16), 0, "Corner radius" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
    { "Elevation", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(1), 0, "Shadow level 0..3" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_checkbox_properties[] = {
    { "Text", QEAF_DYN_VALUE_TEXT, QEAF_DYN_DEFAULT_TEXT(""), 0, "Checkbox caption" },
    { "Checked", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(0), 0, "Checked state" },
    { "TextColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0x2104), 0, "Text colour" },
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0xFFFF), 0, "Box colour" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
};
static const qeaf_dyn_function_meta_t qeaf_dyn_checkbox_functions[] = {
    { "Toggle", "Flips Checked" },
};
static const qeaf_dyn_event_meta_t qeaf_dyn_checkbox_events[] = {
    { "Changed", "Checked changed" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_slider_properties[] = {
    { "Value", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(0), 0, "Current value" },
    { "MinValue", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(0), 0, "Minimum" },
    { "MaxValue", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(100), 0, "Maximum" },
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0xDEDB), 0, "Track colour" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
};
static const qeaf_dyn_function_meta_t qeaf_dyn_slider_functions[] = {
    { "SetValue", "Sets Value (one int argument)" },
};
static const qeaf_dyn_event_meta_t qeaf_dyn_slider_events[] = {
    { "PositionChanged", "Value changed" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_textbox_properties[] = {
    { "Text", QEAF_DYN_VALUE_TEXT, QEAF_DYN_DEFAULT_TEXT(""), 0, "Contents" },
    { "Hint", QEAF_DYN_VALUE_TEXT, QEAF_DYN_DEFAULT_TEXT(""), 0, "Placeholder" },
    { "TextColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0x2104), 0, "Text colour" },
    { "BackgroundColor", QEAF_DYN_VALUE_COLOUR, QEAF_DYN_DEFAULT_COLOUR(0xFFFF), 0, "Field colour" },
    { "CornerRadius", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(8), 0, "Corner radius" },
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether it is drawn" },
};
static const qeaf_dyn_function_meta_t qeaf_dyn_textbox_functions[] = {
    { "Clear", "Empties Text" },
};
static const qeaf_dyn_event_meta_t qeaf_dyn_textbox_events[] = {
    { "TextChanged", "Text changed" },
};

static const qeaf_dyn_property_meta_t qeaf_dyn_arrangement_properties[] = {
    { "Visible", QEAF_DYN_VALUE_BOOL, QEAF_DYN_DEFAULT_BOOL(1), 0, "Whether children are drawn" },
    { "Gap", QEAF_DYN_VALUE_INT, QEAF_DYN_DEFAULT_INT(8), 0, "Space between children" },
};

static const qeaf_dyn_component_meta_t qeaf_dyn_metas[QEAF_DYN_KIND_COUNT] = {
    { "Button", "A tappable button", 1, 0,
      qeaf_dyn_button_properties, 7, qeaf_dyn_button_functions, 1, qeaf_dyn_button_events, 1 },
    { "Label", "A text label", 1, 0,
      qeaf_dyn_label_properties, 5, NULL, 0, NULL, 0 },
    { "Card", "A rounded surface that groups children", 1, 0,
      qeaf_dyn_card_properties, 4, NULL, 0, NULL, 0 },
    { "Checkbox", "A boolean checkbox with a caption", 1, 0,
      qeaf_dyn_checkbox_properties, 5, qeaf_dyn_checkbox_functions, 1, qeaf_dyn_checkbox_events, 1 },
    { "Slider", "An integer slider", 1, 0,
      qeaf_dyn_slider_properties, 5, qeaf_dyn_slider_functions, 1, qeaf_dyn_slider_events, 1 },
    { "TextBox", "A single-line text field", 1, 0,
      qeaf_dyn_textbox_properties, 6, qeaf_dyn_textbox_functions, 1, qeaf_dyn_textbox_events, 1 },
    { "Row", "Horizontal arrangement", 1, 0,
      qeaf_dyn_arrangement_properties, 2, NULL, 0, NULL, 0 },
    { "Column", "Vertical arrangement", 1, 0,
      qeaf_dyn_arrangement_properties, 2, NULL, 0, NULL, 0 },
};

static inline const qeaf_dyn_component_meta_t *qeaf_dyn_meta(qeaf_dyn_kind_t kind)
{
    if((int)kind < 0 || kind >= QEAF_DYN_KIND_COUNT) return &qeaf_dyn_metas[QEAF_DYN_LABEL];
    return &qeaf_dyn_metas[kind];
}

static inline qeaf_dyn_kind_t qeaf_dyn_kind_from_name(const char *name)
{
    uint8_t i;
    if(name == NULL) return QEAF_DYN_KIND_COUNT;
    for(i = 0; i < QEAF_DYN_KIND_COUNT; i++) {
        if(qeaf_dyn_streq_ci(name, qeaf_dyn_metas[i].type_name)) return (qeaf_dyn_kind_t)i;
    }
    return QEAF_DYN_KIND_COUNT;
}

#endif /* VQEAF_QEAF_DYNAMIC_COMPONENTS_H */
