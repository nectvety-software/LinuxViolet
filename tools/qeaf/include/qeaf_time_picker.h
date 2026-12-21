/* qeaf_time_picker.h - "Select time" dialog component.
 *
 * Two presentations of the same model:
 *
 *   dial   12-hour clock face, hour/minute boxes, AM/PM pills, hand and the
 *          selected number in a filled bubble;
 *   wheel  hour and minute columns (prev / current / next) with drag-to-snap,
 *          AM/PM pills and a clock/keyboard toggle.
 *
 * The component owns time maths, layout, hit-testing and painting. Text is
 * drawn with qeaf_fonts.h (outline Inter), never the 8x8 pixel face.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_TIME_PICKER_H
#define VQEAF_QEAF_TIME_PICKER_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_fonts.h"
#include "qeaf_os_services.h"

#define QEAF_TP_HOUR 0
#define QEAF_TP_MINUTE 1

#define QEAF_TP_DIAL 0
#define QEAF_TP_WHEEL 1

/* Hit regions / actions. */
#define QEAF_TP_NONE 0
#define QEAF_TP_HOUR_BOX 1
#define QEAF_TP_MINUTE_BOX 2
#define QEAF_TP_AM 3
#define QEAF_TP_PM 4
#define QEAF_TP_DIAL_NUMBER 5
#define QEAF_TP_KEYBOARD 6
#define QEAF_TP_CANCEL 7
#define QEAF_TP_OK 8
#define QEAF_TP_WHEEL_HOUR 9
#define QEAF_TP_WHEEL_MINUTE 10
#define QEAF_TP_EDIT 11

typedef struct {
    uint16_t surface;
    uint16_t field;
    uint16_t on_surface;
    uint16_t muted;
    uint16_t accent;
    uint16_t accent_soft;
    uint16_t dial;
    uint16_t dial_text;
} qeaf_tp_theme_t;

typedef struct {
    int32_t region;
    int32_t value;   /* dial number 1..12, or wheel row -1/0/1 */
} qeaf_tp_hit_t;

typedef struct {
    int32_t x, y, w, h;
    int32_t hour;      /* 0..23 */
    int32_t minute;    /* 0..59 */
    int32_t mode;      /* QEAF_TP_HOUR / QEAF_TP_MINUTE */
    int32_t keyboard;  /* QEAF_TP_DIAL / QEAF_TP_WHEEL */
    qeaf_tp_theme_t theme;
    qeaf_tp_hit_t press;
    int32_t press_x;
    int32_t press_y;
    int32_t wheel_offset;
    int32_t editing;      /* edit field visible */
    int32_t ime_active;   /* OS keyboard really opened */
    char edit_text[16];
} qeaf_time_picker_t;

typedef struct {
    int32_t pad;
    int32_t header_y;
    int32_t field_y;
    int32_t field_h;
    int32_t hour_x;
    int32_t hour_w;
    int32_t colon_x;
    int32_t minute_x;
    int32_t minute_w;
    int32_t ampm_x;
    int32_t ampm_w;
    int32_t ampm_h;
    int32_t dial_cx;
    int32_t dial_cy;
    int32_t dial_r;
    int32_t number_r;
    int32_t footer_y;
    int32_t wheel_y;
    int32_t wheel_h;
    int32_t wheel_row_h;
} qeaf_tp_layout_t;

/* 12 points of a circle, radius 100, starting at 12 o'clock, clockwise. */
static const int8_t QEAF_TP_RING_X[12] = {
    0, 50, 87, 100, 87, 50, 0, -50, -87, -100, -87, -50
};
static const int8_t QEAF_TP_RING_Y[12] = {
    -100, -87, -50, 0, 50, 87, 100, 87, 50, 0, -50, -87
};

static inline qeaf_tp_theme_t qeaf_tp_theme_soft(void)
{
    qeaf_tp_theme_t theme;
    theme.surface = 0xF7BEu;
    theme.field = 0xFFFFu;
    theme.on_surface = 0x2104u;
    theme.muted = 0x8C71u;
    theme.accent = 0x8AD3u;       /* muted purple */
    theme.accent_soft = 0xD69Fu;
    theme.dial = 0xE73Du;
    theme.dial_text = 0x2104u;
    return theme;
}

static inline qeaf_tp_theme_t qeaf_tp_theme_light(void)
{
    qeaf_tp_theme_t theme;
    theme.surface = 0xFFFFu;
    theme.field = 0xF7BEu;
    theme.on_surface = 0x2104u;
    theme.muted = 0x8C71u;
    theme.accent = 0xD73Du;       /* blue */
    theme.accent_soft = 0xCE9Au;
    theme.dial = 0xE73Du;
    theme.dial_text = 0x2104u;
    return theme;
}

/* ---- small helpers ----------------------------------------------------- */
static inline char *qeaf_tp_put_str(char *p, const char *s)
{
    while(*s != '\0') *p++ = *s++;
    return p;
}

static inline char *qeaf_tp_put_int(char *p, int32_t v)
{
    char digits[12];
    int n = 0;
    uint32_t u;
    if(v < 0) {
        *p++ = '-';
        u = (uint32_t)(-(v + 1)) + 1u;
    } else {
        u = (uint32_t)v;
    }
    if(u == 0u) {
        *p++ = '0';
        return p;
    }
    while(u > 0u && n < 12) {
        digits[n++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    }
    while(n > 0) *p++ = digits[--n];
    return p;
}

static inline void qeaf_tp_two_digits(char *out, int32_t value)
{
    out[0] = (char)('0' + (value / 10) % 10);
    out[1] = (char)('0' + value % 10);
    out[2] = '\0';
}

static inline int qeaf_tp_text_w(const char *s, int32_t size)
{
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, 0xFFFFu, 0x0000u);
    if(s == NULL) return 0;
    return qeaf_fonts_measure(&style, s);
}

static inline void qeaf_tp_text(const qeaf_app_api_v6 *api, int32_t x, int32_t y,
                                const char *s, int32_t size, uint16_t fg,
                                uint16_t bg)
{
    if(api == NULL || s == NULL) return;
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, fg, bg);
    style.fallback = QEAF_FONTS_FALLBACK_FAMILY;
    (void)qeaf_fonts_draw_text(api, x, y, &style, s);
}

static inline void qeaf_tp_text_center(const qeaf_app_api_v6 *api, int32_t cx,
                                       int32_t y, const char *s, int32_t size,
                                       uint16_t fg, uint16_t bg)
{
    qeaf_tp_text(api, cx - qeaf_tp_text_w(s, size) / 2, y, s, size, fg, bg);
}

/* ---- time maths -------------------------------------------------------- */
static inline void qeaf_time_normalize(int32_t *hour, int32_t *minute)
{
    if(hour == NULL || minute == NULL) return;
    int32_t total = *hour * 60 + *minute;
    total %= 24 * 60;
    if(total < 0) total += 24 * 60;
    *hour = total / 60;
    *minute = total % 60;
}

static inline int32_t qeaf_time_hour12(int32_t hour)
{
    int32_t h = hour % 12;
    return h == 0 ? 12 : h;
}

static inline int qeaf_time_is_pm(int32_t hour)
{
    return hour >= 12;
}

/* Point on the unit circle for 0..59 minutes: index 0 is 12 o'clock. Returns
 * x/y in -100..100, interpolating the 12-point table. */
static inline void qeaf_tp_unit(int32_t index, int32_t *x, int32_t *y)
{
    if(index < 0) index = 0;
    index %= 60;
    int32_t sector = index / 5;
    int32_t frac = index % 5;
    int32_t x0 = QEAF_TP_RING_X[sector];
    int32_t y0 = QEAF_TP_RING_Y[sector];
    int32_t x1 = QEAF_TP_RING_X[(sector + 1) % 12];
    int32_t y1 = QEAF_TP_RING_Y[(sector + 1) % 12];
    if(x != NULL) *x = x0 + (x1 - x0) * frac / 5;
    if(y != NULL) *y = y0 + (y1 - y0) * frac / 5;
}

/* Hand position: exact hour number in hour mode, exact minute otherwise. */
static inline int32_t qeaf_tp_hand_index(const qeaf_time_picker_t *picker)
{
    if(picker == NULL) return 0;
    if(picker->mode == QEAF_TP_MINUTE) return picker->minute;
    return (qeaf_time_hour12(picker->hour) % 12) * 5;
}

/* ---- layout ------------------------------------------------------------ */
static inline qeaf_tp_layout_t qeaf_tp_layout(const qeaf_time_picker_t *picker)
{
    qeaf_tp_layout_t l;
    for(size_t i = 0; i < sizeof(l); i++) ((uint8_t *)&l)[i] = 0;
    if(picker == NULL || picker->w <= 0 || picker->h <= 0) return l;
    int32_t w = picker->w;
    int32_t h = picker->h;
    l.pad = w * 30 / 672;
    l.header_y = picker->y + h * 26 / 1000;
    l.field_y = picker->y + h * 86 / 1000;
    l.field_h = h * 128 / 1000;
    l.hour_x = picker->x + l.pad;
    l.hour_w = w * 210 / 672;
    l.colon_x = l.hour_x + l.hour_w + 8;
    l.minute_x = l.colon_x + 40;
    l.minute_w = l.hour_w;
    l.ampm_x = l.minute_x + l.minute_w + 20;
    l.ampm_w = picker->x + w - l.pad - l.ampm_x;
    if(l.ampm_w < 60) l.ampm_w = 60;
    l.ampm_h = l.field_h / 2 - 4;
    l.dial_cx = picker->x + w / 2;
    l.dial_cy = picker->y + h * 560 / 1000;
    l.dial_r = w / 4;
    l.number_r = l.dial_r * 82 / 100;
    l.footer_y = picker->y + h - h * 60 / 1000;
    l.wheel_y = l.field_y + l.field_h + h * 56 / 1000;
    l.wheel_h = h * 300 / 1000;
    l.wheel_row_h = l.wheel_h / 3;
    return l;
}

static inline void qeaf_tp_init(qeaf_time_picker_t *picker, int32_t x, int32_t y,
                                int32_t w, int32_t h, int32_t hour,
                                int32_t minute, qeaf_tp_theme_t theme)
{
    if(picker == NULL) return;
    for(size_t i = 0; i < sizeof(*picker); i++) ((uint8_t *)picker)[i] = 0;
    picker->x = x;
    picker->y = y;
    picker->w = w;
    picker->h = h > 0 ? h : w * 10 / 7;
    picker->hour = hour;
    picker->minute = minute;
    qeaf_time_normalize(&picker->hour, &picker->minute);
    picker->mode = QEAF_TP_HOUR;
    picker->keyboard = QEAF_TP_DIAL;
    picker->theme = theme;
    picker->press.region = QEAF_TP_NONE;
}

static inline void qeaf_tp_set_time(qeaf_time_picker_t *picker, int32_t hour,
                                    int32_t minute)
{
    if(picker == NULL) return;
    picker->hour = hour;
    picker->minute = minute;
    qeaf_time_normalize(&picker->hour, &picker->minute);
}

/* "07:00 AM" */
static inline char *qeaf_tp_format(const qeaf_time_picker_t *picker, char *out,
                                    size_t cap)
{
    char buf[16];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    if(picker == NULL) {
        out[0] = '\0';
        return out;
    }
    p = qeaf_tp_put_int(p, qeaf_time_hour12(picker->hour));
    *p++ = ':';
    qeaf_tp_two_digits(p, picker->minute);
    p += 2;
    p = qeaf_tp_put_str(p, qeaf_time_is_pm(picker->hour) ? " PM" : " AM");
    *p = '\0';
    size_t i = 0;
    while(buf[i] != '\0' && i + 1 < cap) {
        out[i] = buf[i];
        i++;
    }
    out[i] = '\0';
    return out;
}

/* ---- hit-testing ------------------------------------------------------- */
static inline int qeaf_tp_inside(int32_t x, int32_t y, int32_t rx, int32_t ry,
                                int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static inline qeaf_tp_hit_t qeaf_tp_hit_test(qeaf_time_picker_t *picker,
                                            int32_t x, int32_t y)
{
    qeaf_tp_hit_t hit;
    hit.region = QEAF_TP_NONE;
    hit.value = 0;
    if(picker == NULL) return hit;
    qeaf_tp_layout_t l = qeaf_tp_layout(picker);

    if(qeaf_tp_inside(x, y, picker->x + picker->w - l.pad - 44,
                      l.header_y - 10, 44, 44)) {
        hit.region = QEAF_TP_EDIT;
        return hit;
    }
    if(qeaf_tp_inside(x, y, l.ampm_x, l.field_y, l.ampm_w, l.ampm_h)) {
        hit.region = QEAF_TP_AM;
        return hit;
    }
    if(qeaf_tp_inside(x, y, l.ampm_x, l.field_y + l.ampm_h + 8, l.ampm_w,
                      l.ampm_h)) {
        hit.region = QEAF_TP_PM;
        return hit;
    }
    if(qeaf_tp_inside(x, y, l.hour_x, l.field_y, l.hour_w, l.field_h)) {
        hit.region = QEAF_TP_HOUR_BOX;
        return hit;
    }
    if(qeaf_tp_inside(x, y, l.minute_x, l.field_y, l.minute_w, l.field_h)) {
        hit.region = QEAF_TP_MINUTE_BOX;
        return hit;
    }
    if(qeaf_tp_inside(x, y, picker->x + l.pad, l.footer_y - 10, 64, 48)) {
        hit.region = QEAF_TP_KEYBOARD;
        return hit;
    }
    {
        int32_t ok_w = qeaf_tp_text_w("OK", 24);
        int32_t cancel_w = qeaf_tp_text_w("Cancel", 24);
        int32_t ok_x = picker->x + picker->w - l.pad - ok_w;
        int32_t cancel_x = ok_x - 44 - cancel_w;
        if(qeaf_tp_inside(x, y, cancel_x - 8, l.footer_y - 14, cancel_w + 16, 48)) {
            hit.region = QEAF_TP_CANCEL;
            return hit;
        }
        if(qeaf_tp_inside(x, y, ok_x - 8, l.footer_y - 14, ok_w + 16, 48)) {
            hit.region = QEAF_TP_OK;
            return hit;
        }
    }

    if(picker->keyboard == QEAF_TP_WHEEL) {
        if(qeaf_tp_inside(x, y, l.hour_x, l.wheel_y, l.hour_w, l.wheel_h)) {
            hit.region = QEAF_TP_WHEEL_HOUR;
            hit.value = y < l.wheel_y + l.wheel_row_h ? -1
                      : y < l.wheel_y + 2 * l.wheel_row_h ? 0 : 1;
            return hit;
        }
        if(qeaf_tp_inside(x, y, l.minute_x, l.wheel_y, l.minute_w, l.wheel_h)) {
            hit.region = QEAF_TP_WHEEL_MINUTE;
            hit.value = y < l.wheel_y + l.wheel_row_h ? -1
                      : y < l.wheel_y + 2 * l.wheel_row_h ? 0 : 1;
            return hit;
        }
        return hit;
    }

    {
        int32_t dx = x - l.dial_cx;
        int32_t dy = y - l.dial_cy;
        if (dx * dx + dy * dy > l.dial_r * l.dial_r) return hit;
        int32_t best = 0;
        int64_t best_distance = -1;
        int32_t count = picker->mode == QEAF_TP_HOUR ? 12 : 60;
        for(int32_t i = 0; i < count; i++) {
            int32_t ux, uy;
            int32_t number = picker->mode == QEAF_TP_HOUR ? i : i;
            if(picker->mode == QEAF_TP_HOUR) {
                int32_t n = i;
                qeaf_tp_unit((n % 12) * 5, &ux, &uy);
            } else {
                qeaf_tp_unit(i, &ux, &uy);
            }
            int32_t px = l.dial_cx + ux * l.number_r / 100;
            int32_t py = l.dial_cy + uy * l.number_r / 100;
            int64_t distance = (int64_t)(x - px) * (x - px) +
                                (int64_t)(y - py) * (y - py);
            if(best_distance < 0 || distance < best_distance) {
                best_distance = distance;
                best = number;
            }
        }
        hit.region = QEAF_TP_DIAL_NUMBER;
        hit.value = best;
        return hit;
    }
}

/* ---- touch ------------------------------------------------------------- */
static inline void qeaf_tp_touch_move(qeaf_time_picker_t *picker, int32_t x,
                                      int32_t y)
{
    (void)x;
    if(picker == NULL) return;
    if(picker->press.region == QEAF_TP_WHEEL_HOUR ||
       picker->press.region == QEAF_TP_WHEEL_MINUTE)
        picker->wheel_offset = y - picker->press_y;
}

/* Press/release on the same region commits. Returns the action region. */
static inline int32_t qeaf_tp_touch(qeaf_time_picker_t *picker, int32_t x,
                                    int32_t y, int pressed)
{
    if(picker == NULL) return QEAF_TP_NONE;
    qeaf_tp_hit_t hit = qeaf_tp_hit_test(picker, x, y);
    qeaf_tp_layout_t l = qeaf_tp_layout(picker);
    if(pressed) {
        picker->press = hit;
        picker->press_x = x;
        picker->press_y = y;
        picker->wheel_offset = 0;
        return QEAF_TP_NONE;
    }
    qeaf_tp_hit_t held = picker->press;
    picker->press.region = QEAF_TP_NONE;
    if(held.region == QEAF_TP_WHEEL_HOUR || held.region == QEAF_TP_WHEEL_MINUTE) {
        int32_t row = l.wheel_row_h > 0 ? l.wheel_row_h : 1;
        int32_t steps = picker->wheel_offset / row;
        if(held.region == QEAF_TP_WHEEL_HOUR) {
            picker->hour -= steps;
            picker->mode = QEAF_TP_HOUR;
        } else {
            picker->minute -= steps;
            picker->mode = QEAF_TP_MINUTE;
        }
        qeaf_time_normalize(&picker->hour, &picker->minute);
        picker->wheel_offset = 0;
        return held.region;
    }
    if(hit.region != held.region || hit.value != held.value) return QEAF_TP_NONE;
    switch(hit.region) {
    case QEAF_TP_HOUR_BOX:
        picker->mode = QEAF_TP_HOUR;
        return QEAF_TP_HOUR_BOX;
    case QEAF_TP_MINUTE_BOX:
        picker->mode = QEAF_TP_MINUTE;
        return QEAF_TP_MINUTE_BOX;
    case QEAF_TP_AM:
        picker->hour = picker->hour % 12;
        return QEAF_TP_AM;
    case QEAF_TP_PM:
        picker->hour = picker->hour % 12 + 12;
        return QEAF_TP_PM;
    case QEAF_TP_DIAL_NUMBER:
        if(picker->mode == QEAF_TP_HOUR) {
            int32_t h12 = hit.value % 12;
            picker->hour = h12 + (qeaf_time_is_pm(picker->hour) ? 12 : 0);
        } else {
            picker->minute = hit.value % 60;
        }
        return QEAF_TP_DIAL_NUMBER;
    case QEAF_TP_KEYBOARD:
        picker->keyboard = picker->keyboard == QEAF_TP_DIAL
                           ? QEAF_TP_WHEEL : QEAF_TP_DIAL;
        return QEAF_TP_KEYBOARD;
    case QEAF_TP_WHEEL_HOUR:
        picker->hour += hit.value;
        picker->mode = QEAF_TP_HOUR;
        qeaf_time_normalize(&picker->hour, &picker->minute);
        return QEAF_TP_WHEEL_HOUR;
    case QEAF_TP_WHEEL_MINUTE:
        picker->minute += hit.value;
        picker->mode = QEAF_TP_MINUTE;
        qeaf_time_normalize(&picker->hour, &picker->minute);
        return QEAF_TP_WHEEL_MINUTE;
    case QEAF_TP_EDIT:
        return QEAF_TP_EDIT;
    case QEAF_TP_CANCEL:
        return QEAF_TP_CANCEL;
    case QEAF_TP_OK:
        return QEAF_TP_OK;
    default:
        return QEAF_TP_NONE;
    }
}

/* ---- system IME editing ------------------------------------------------ */
/* Accepts HH:MM, H:MM, HHMM, an optional AM/PM suffix and surrounding
 * spaces. Returns 1 and writes 0..23 / 0..59 when valid. */
static inline int qeaf_tp_parse(const char *text, int32_t *hour, int32_t *minute)
{
    int32_t values[2] = { 0, 0 };
    int32_t n = 0;
    int32_t digits = 0;
    int am = 0;
    int pm = 0;
    int32_t h, m;
    if(text == NULL) return 0;
    for(const char *p = text; *p != '\0'; p++) {
        if(*p >= '0' && *p <= '9') {
            if(digits >= 4) return 0;
            values[n] = values[n] * 10 + (*p - '0');
            digits++;
        } else if(*p == ':' || *p == ' ' || *p == '.') {
            if(digits > 0 && n == 0) {
                n = 1;
                digits = 0;
            }
        } else if(*p == 'A' || *p == 'a') {
            am = 1;
        } else if(*p == 'P' || *p == 'p') {
            pm = 1;
        } else if(*p == 'M' || *p == 'm') {
            continue;
        } else {
            return 0;
        }
    }
    if(n == 1) {
        if(digits == 0) return 0;
        h = values[0];
        m = values[1];
    } else if(digits >= 3) {
        h = values[0] / 100;
        m = values[0] % 100;
    } else {
        h = values[0];
        m = 0;
    }
    if(pm && h < 12) h += 12;
    if(am && h == 12) h = 0;
    if(h < 0 || h > 23 || m < 0 || m > 59) return 0;
    if(hour != NULL) *hour = h;
    if(minute != NULL) *minute = m;
    return 1;
}

/* Opens the OS keyboard with HH:MM. Returns the request id or -1, but still
 * enables editing so a host without an IME can feed hardware keys. */
static inline int qeaf_tp_edit_begin(const qeaf_app_api_v6 *api,
                                    qeaf_time_picker_t *picker)
{
    char initial[8];
    if(picker == NULL || picker->editing) return -1;
    initial[0] = (char)('0' + (picker->hour / 10) % 10);
    initial[1] = (char)('0' + picker->hour % 10);
    initial[2] = ':';
    initial[3] = (char)('0' + (picker->minute / 10) % 10);
    initial[4] = (char)('0' + picker->minute % 10);
    initial[5] = '\0';
    picker->editing = 1;
    for(int i = 0; i < 6; i++) picker->edit_text[i] = initial[i];
    picker->edit_text[6] = '\0';
    if(api == NULL) {
        picker->ime_active = 0;
        return -1;
    }
    int request = qeaf_ime_request(api, QEAF_IME_TEXT, initial);
    picker->ime_active = request >= 0 ? 1 : 0;
    return request;
}

/* Local editing without the OS keyboard (host fallback). */
static inline void qeaf_tp_edit_start(qeaf_time_picker_t *picker)
{
    char initial[8];
    if(picker == NULL || picker->editing) return;
    initial[0] = (char)('0' + (picker->hour / 10) % 10);
    initial[1] = (char)('0' + picker->hour % 10);
    initial[2] = ':';
    initial[3] = (char)('0' + (picker->minute / 10) % 10);
    initial[4] = (char)('0' + picker->minute % 10);
    initial[5] = '\0';
    picker->editing = 1;
    picker->ime_active = 0;
    for(int i = 0; i < 6; i++) picker->edit_text[i] = initial[i];
    picker->edit_text[6] = '\0';
}

/* Replaces the edit buffer, e.g. with text from another input source. */
static inline void qeaf_tp_edit_set_text(qeaf_time_picker_t *picker,
                                         const char *text)
{
    size_t i = 0;
    if(picker == NULL) return;
    if(text != NULL) {
        while(text[i] != '\0' && i + 1 < sizeof(picker->edit_text)) {
            picker->edit_text[i] = text[i];
            i++;
        }
    }
    picker->edit_text[i] = '\0';
}

/* Hardware-key editing: digits, ':', spaces and AM/PM letters, backspace (8),
 * enter (13), escape (27). Returns 0 edited, 1 committed, -1 cancelled,
 * -2 invalid. */
static inline int qeaf_tp_edit_key(qeaf_time_picker_t *picker, int key)
{
    size_t length = 0;
    if(picker == NULL || !picker->editing) return 0;
    while(picker->edit_text[length] != '\0') length++;
    if(key == 8) {
        if(length > 0) picker->edit_text[length - 1] = '\0';
        return 0;
    }
    if(key == 27) {
        picker->editing = 0;
        return -1;
    }
    if(key == 13) {
        int32_t h = picker->hour, m = picker->minute;
        if(!qeaf_tp_parse(picker->edit_text, &h, &m)) return -2;
        picker->hour = h;
        picker->minute = m;
        picker->editing = 0;
        return 1;
    }
    if((key >= '0' && key <= '9') || key == ':' || key == ' ' ||
       key == 'A' || key == 'P' || key == 'M' ||
       key == 'a' || key == 'p' || key == 'm') {
        if(length + 1 < sizeof(picker->edit_text)) {
            picker->edit_text[length] = (char)key;
            picker->edit_text[length + 1] = '\0';
        }
    }
    return 0;
}

/* Call from on_tick: 0 waiting, 1 committed, -1 cancelled. */
static inline int qeaf_tp_edit_poll(const qeaf_app_api_v6 *api,
                                   qeaf_time_picker_t *picker)
{
    char out[16];
    if(api == NULL || picker == NULL || !picker->editing ||
       !picker->ime_active) return 0;
    int state = qeaf_ime_poll(api, out, sizeof(out));
    if(state == 1) {
        int32_t h = picker->hour, m = picker->minute;
        if(qeaf_tp_parse(out, &h, &m)) {
            picker->hour = h;
            picker->minute = m;
        }
        picker->editing = 0;
        return 1;
    }
    if(state < 0) {
        picker->editing = 0;
        return -1;
    }
    return 0;
}

static inline void qeaf_tp_edit_cancel(const qeaf_app_api_v6 *api,
                                       qeaf_time_picker_t *picker)
{
    if(api != NULL && picker != NULL && picker->editing && picker->ime_active)
        qeaf_ime_cancel(api);
    if(picker != NULL) {
        picker->editing = 0;
        picker->ime_active = 0;
    }
}

/* qeaf_tp_touch plus the IME side effects. */
static inline int32_t qeaf_tp_touch_api(const qeaf_app_api_v6 *api,
                                        qeaf_time_picker_t *picker, int32_t x,
                                        int32_t y, int pressed)
{
    int32_t action = qeaf_tp_touch(picker, x, y, pressed);
    if(action == QEAF_TP_EDIT) {
        (void)qeaf_tp_edit_begin(api, picker);
    } else if(action == QEAF_TP_CANCEL) {
        qeaf_tp_edit_cancel(api, picker);
    }
    return action;
}

/* ---- painting ---------------------------------------------------------- */
static inline void qeaf_tp_disc(const qeaf_app_api_v6 *api, int32_t cx,
                               int32_t cy, int32_t r, uint16_t color)
{
    if(r <= 0) return;
    (void)api->fill_rounded_rect(cx - r, cy - r, r * 2, r * 2, r, color);
}

static inline void qeaf_tp_line(const qeaf_app_api_v6 *api, int32_t x0,
                               int32_t y0, int32_t x1, int32_t y1,
                               int32_t thickness, uint16_t color)
{
    int32_t dx = x1 - x0, dy = y1 - y0;
    int32_t steps = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)
                    ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
    if(steps <= 0) steps = 1;
    for(int32_t i = 0; i <= steps; i += 2) {
        int32_t x = x0 + dx * i / steps;
        int32_t y = y0 + dy * i / steps;
        (void)api->fill_rounded_rect(x, y, thickness, thickness,
                                    thickness / 2, color);
    }
}

static inline void qeaf_tp_keyboard_icon(const qeaf_app_api_v6 *api,
                                         int32_t x, int32_t y, uint16_t color,
                                         uint16_t bg)
{
    (void)api->fill_rounded_rect(x, y, 40, 26, 5, color);
    (void)api->fill_rounded_rect(x + 3, y + 3, 34, 20, 3, bg);
    for(int32_t row = 0; row < 2; row++) {
        for(int32_t col = 0; col < 5; col++)
            (void)api->fill_rounded_rect(x + 6 + col * 6, y + 7 + row * 5, 3, 3,
                                        1, color);
    }
    (void)api->fill_rounded_rect(x + 12, y + 17, 16, 3, 1, color);
}

static inline void qeaf_tp_clock_icon(const qeaf_app_api_v6 *api, int32_t cx,
                                      int32_t cy, uint16_t color,
                                      uint16_t bg)
{
    qeaf_tp_disc(api, cx, cy, 14, color);
    qeaf_tp_disc(api, cx, cy, 11, bg);
    (void)api->fill_rounded_rect(cx - 1, cy - 8, 3, 9, 1, color);
    (void)api->fill_rounded_rect(cx, cy - 1, 7, 3, 1, color);
}

static inline void qeaf_tp_draw_ampm(const qeaf_app_api_v6 *api,
                                     qeaf_time_picker_t *picker,
                                     qeaf_tp_layout_t l)
{
    qeaf_tp_theme_t *th = &picker->theme;
    int pm = qeaf_time_is_pm(picker->hour);
    uint16_t am_bg = pm ? th->field : th->accent_soft;
    uint16_t pm_bg = pm ? th->accent_soft : th->field;
    (void)api->fill_rounded_rect(l.ampm_x, l.field_y, l.ampm_w, l.ampm_h,
                                l.ampm_h / 2, am_bg);
    qeaf_tp_text_center(api, l.ampm_x + l.ampm_w / 2,
                        l.field_y + (l.ampm_h - qeaf_fonts_line_height(22)) / 2,
                        "AM", 22, pm ? th->muted : th->accent, am_bg);
    (void)api->fill_rounded_rect(l.ampm_x, l.field_y + l.ampm_h + 8, l.ampm_w,
                                l.ampm_h, l.ampm_h / 2, pm_bg);
    qeaf_tp_text_center(api, l.ampm_x + l.ampm_w / 2,
                        l.field_y + l.ampm_h + 8 +
                        (l.ampm_h - qeaf_fonts_line_height(22)) / 2,
                        "PM", 22, pm ? th->accent : th->muted, pm_bg);
}

static inline void qeaf_tp_draw_dial(const qeaf_app_api_v6 *api,
                                     qeaf_time_picker_t *picker,
                                     qeaf_tp_layout_t l)
{
    qeaf_tp_theme_t *th = &picker->theme;
    qeaf_tp_disc(api, l.dial_cx, l.dial_cy, l.dial_r, th->dial);
    for(int32_t n = 1; n <= 12; n++) {
        int32_t ux, uy;
        qeaf_tp_unit((n % 12) * 5, &ux, &uy);
        int32_t cx = l.dial_cx + ux * l.number_r / 100;
        int32_t cy = l.dial_cy + uy * l.number_r / 100;
        char text[4];
        char *p = qeaf_tp_put_int(text, n);
        *p = '\0';
        qeaf_tp_text_center(api, cx,
                            cy - qeaf_fonts_line_height(26) / 2, text, 30,
                            th->dial_text, th->dial);
    }
    int32_t index = qeaf_tp_hand_index(picker);
    int32_t ux, uy;
    qeaf_tp_unit(index, &ux, &uy);
    int32_t hx = l.dial_cx + ux * l.number_r / 100;
    int32_t hy = l.dial_cy + uy * l.number_r / 100;
    qeaf_tp_line(api, l.dial_cx, l.dial_cy, hx, hy, 4, th->accent);
    qeaf_tp_disc(api, l.dial_cx, l.dial_cy, 7, th->accent);

    char selected[8];
    char *p;
    if(picker->mode == QEAF_TP_HOUR) {
        p = qeaf_tp_put_int(selected, qeaf_time_hour12(picker->hour));
    } else {
        qeaf_tp_two_digits(selected, picker->minute);
        p = selected + 2;
    }
    *p = '\0';
    int32_t bubble = 34;
    qeaf_tp_disc(api, hx, hy, bubble, th->accent);
    qeaf_tp_text_center(api, hx, hy - qeaf_fonts_line_height(30) / 2, selected,
                        30, th->surface, th->accent);
}

static inline void qeaf_tp_draw_wheel(const qeaf_app_api_v6 *api,
                                      qeaf_time_picker_t *picker,
                                      qeaf_tp_layout_t l)
{
    qeaf_tp_theme_t *th = &picker->theme;
    int32_t row = l.wheel_row_h;
    for(int32_t column = 0; column < 2; column++) {
        int32_t x = column == 0 ? l.hour_x : l.minute_x;
        int32_t width = column == 0 ? l.hour_w : l.minute_w;
        int32_t active = (column == 0 ? picker->mode == QEAF_TP_HOUR
                                     : picker->mode == QEAF_TP_MINUTE);
        int32_t value = column == 0 ? picker->hour : picker->minute;
        int32_t span = column == 0 ? 24 : 60;
        uint16_t bg = active ? th->accent_soft : th->field;
        (void)api->fill_rounded_rect(x, l.wheel_y, width, l.wheel_h, 24, bg);
        for(int32_t i = 0; i < 3; i++) {
            int32_t shown = value + (i - 1);
            shown %= span;
            if(shown < 0) shown += span;
            char text[8];
            char *p = qeaf_tp_put_int(text, shown);
            *p = '\0';
            int32_t size = i == 1 ? 56 : 26;
            int32_t cy = l.wheel_y + row + (i - 1) * row + picker->wheel_offset;
            qeaf_tp_text_center(api, x + width / 2,
                                cy - qeaf_fonts_line_height(size) / 2, text,
                                size, i == 1 ? th->on_surface : th->muted, bg);
        }
    }
}

static inline void qeaf_tp_pencil(const qeaf_app_api_v6 *api, int32_t cx,
                                  int32_t cy, uint16_t color)
{
    int32_t x0 = cx - 9, y0 = cy + 9;
    int32_t x1 = cx + 8, y1 = cy - 8;
    int32_t steps = 17;
    for(int32_t i = 0; i <= steps; i++) {
        int32_t x = x0 + (x1 - x0) * i / steps;
        int32_t y = y0 + (y1 - y0) * i / steps;
        int32_t size = 2 + i * 4 / steps;
        (void)api->fill_rounded_rect(x - size / 2, y - size / 2, size, size,
                                    size / 2, color);
    }
    (void)api->fill_rounded_rect(x1 - 3, y1 - 3, 7, 7, 2, color);
}

static inline void qeaf_tp_draw(const qeaf_app_api_v6 *api,
                               qeaf_time_picker_t *picker)
{
    if(api == NULL || picker == NULL || api->fill_rounded_rect == NULL) return;
    qeaf_tp_layout_t l = qeaf_tp_layout(picker);
    qeaf_tp_theme_t *th = &picker->theme;
    int32_t x = picker->x, y = picker->y, w = picker->w, h = picker->h;

    (void)api->fill_rounded_rect(x, y, w, h, w * 28 / 672, th->surface);
    qeaf_tp_text(api, x + l.pad, l.header_y, "Select time", 18, th->muted,
                 th->surface);
    qeaf_tp_pencil(api, x + w - l.pad - 16, l.header_y + 10,
                   picker->editing ? th->accent : th->muted);

    char text[8];
    if(picker->editing) {
        char edit[20];
        char *p = qeaf_tp_put_str(edit, picker->edit_text);
        p = qeaf_tp_put_str(p, "_");
        *p = '\0';
        int32_t left = l.hour_x;
        int32_t width = l.minute_x + l.minute_w - l.hour_x;
        (void)api->fill_rounded_rect(left, l.field_y, width, l.field_h, 18,
                                    th->accent_soft);
        qeaf_tp_text_center(api, left + width / 2,
                            l.field_y +
                            (l.field_h - qeaf_fonts_line_height(52)) / 2,
                            edit, 52, th->accent, th->accent_soft);
    } else {
        uint16_t hour_bg = picker->mode == QEAF_TP_HOUR ? th->accent_soft
                                                       : th->field;
        uint16_t minute_bg = picker->mode == QEAF_TP_MINUTE ? th->accent_soft
                                                           : th->field;
        qeaf_tp_two_digits(text, qeaf_time_hour12(picker->hour));
        (void)api->fill_rounded_rect(l.hour_x, l.field_y, l.hour_w, l.field_h,
                                    18, hour_bg);
        qeaf_tp_text_center(api, l.hour_x + l.hour_w / 2,
                            l.field_y +
                            (l.field_h - qeaf_fonts_line_height(64)) / 2,
                            text, 64,
                            picker->mode == QEAF_TP_HOUR ? th->accent
                                                         : th->on_surface,
                            hour_bg);
        qeaf_tp_disc(api, l.colon_x + 8, l.field_y + l.field_h / 2 - 26, 6,
                     th->on_surface);
        qeaf_tp_disc(api, l.colon_x + 8, l.field_y + l.field_h / 2 + 20, 6,
                     th->on_surface);
        qeaf_tp_two_digits(text, picker->minute);
        (void)api->fill_rounded_rect(l.minute_x, l.field_y, l.minute_w,
                                    l.field_h, 18, minute_bg);
        qeaf_tp_text_center(api, l.minute_x + l.minute_w / 2,
                            l.field_y +
                            (l.field_h - qeaf_fonts_line_height(64)) / 2,
                            text, 64,
                            picker->mode == QEAF_TP_MINUTE ? th->accent
                                                           : th->on_surface,
                            minute_bg);
    }
    qeaf_tp_draw_ampm(api, picker, l);

    if(picker->keyboard == QEAF_TP_WHEEL) qeaf_tp_draw_wheel(api, picker, l);
    else qeaf_tp_draw_dial(api, picker, l);

    if(picker->keyboard == QEAF_TP_WHEEL)
        qeaf_tp_clock_icon(api, x + l.pad + 20, l.footer_y + 12, th->on_surface,
                           th->surface);
    else
        qeaf_tp_keyboard_icon(api, x + l.pad, l.footer_y, th->on_surface,
                              th->surface);

    {
        int32_t ok_w = qeaf_tp_text_w("OK", 24);
        int32_t cancel_w = qeaf_tp_text_w("Cancel", 24);
        int32_t ok_x = x + w - l.pad - ok_w;
        int32_t cancel_x = ok_x - 44 - cancel_w;
        qeaf_tp_text(api, cancel_x, l.footer_y, "Cancel", 24, th->accent,
                     th->surface);
        qeaf_tp_text(api, ok_x, l.footer_y, "OK", 24, th->accent, th->surface);
    }
}

#endif /* VQEAF_QEAF_TIME_PICKER_H */
