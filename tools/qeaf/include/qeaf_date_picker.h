/* qeaf_date_picker.h - "Select date" calendar dialog component.
 *
 * The Material-style date dialog: a title, the big "Mon, Aug 17" line with an
 * edit pencil, a month/year row (dropdown + prev/next), a 7-column weekday
 * header, a 6x7 day grid with today's dot, a focused-day outline and a filled
 * selected day, and Cancel / OK.
 *
 * Text is drawn with qeaf_fonts.h (outline Inter), never the 8x8 pixel face.
 * The component owns the model, layout, hit-testing and painting; the app
 * feeds touches and reads the returned action.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_DATE_PICKER_H
#define VQEAF_QEAF_DATE_PICKER_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_fonts.h"
#include "qeaf_os_services.h"

#define QEAF_DPICK_COLUMNS 7
#define QEAF_DPICK_ROWS 6
#define QEAF_DPICK_CELLS (QEAF_DPICK_COLUMNS * QEAF_DPICK_ROWS)
#define QEAF_DPICK_MONTHS 12

/* Regions returned by hit-testing / actions returned by touch. */
#define QEAF_DPICK_NONE 0
#define QEAF_DPICK_DAY 1
#define QEAF_DPICK_PREV 2
#define QEAF_DPICK_NEXT 3
#define QEAF_DPICK_DROPDOWN 4
#define QEAF_DPICK_EDIT 5
#define QEAF_DPICK_CANCEL 6
#define QEAF_DPICK_OK 7
#define QEAF_DPICK_MONTH 8

typedef struct {
    int32_t year;
    int32_t month;   /* 1..12 */
    int32_t day;     /* 1..31 */
} qeaf_date_t;

typedef struct {
    uint16_t surface;
    uint16_t surface_alt;
    uint16_t on_surface;
    uint16_t muted;
    uint16_t accent;
    uint16_t accent_soft;
    uint16_t outline;
} qeaf_cal_theme_t;

typedef struct {
    int32_t region;
    int32_t day;
} qeaf_cal_hit_t;

typedef struct {
    int32_t x, y, w, h;
    qeaf_date_t selected;
    qeaf_date_t today;
    qeaf_date_t shown;    /* month on screen */
    qeaf_date_t focused;  /* outlined day, optional */
    qeaf_cal_theme_t theme;
    qeaf_cal_hit_t press;
    int32_t expanded;     /* month menu open */
    int32_t editing;      /* edit field visible */
    int32_t ime_active;   /* OS keyboard really opened */
    char edit_text[24];
} qeaf_date_picker_t;

/* Layout derived from the dialog rect, in canvas pixels. */
typedef struct {
    int32_t pad;
    int32_t header_y;
    int32_t title_y;
    int32_t title_size;
    int32_t divider_y;
    int32_t month_y;
    int32_t month_size;
    int32_t weekday_y;
    int32_t grid_y;
    int32_t cell_w;
    int32_t cell_h;
    int32_t footer_y;
    int32_t menu_y;
    int32_t menu_h;
    int32_t menu_cell_w;
    int32_t menu_cell_h;
} qeaf_cal_layout_t;

/* ---- themes ------------------------------------------------------------ */
static inline qeaf_cal_theme_t qeaf_cal_theme_soft(void)
{
    qeaf_cal_theme_t theme;
    theme.surface = 0xE73Du;      /* lavender grey */
    theme.surface_alt = 0xFFFFu;
    theme.on_surface = 0x20C4u;
    theme.muted = 0x6B2Eu;
    theme.accent = 0x8AD3u;       /* muted purple */
    theme.accent_soft = 0xDE9Du;
    theme.outline = 0xBDD8u;
    return theme;
}

static inline qeaf_cal_theme_t qeaf_cal_theme_light(void)
{
    qeaf_cal_theme_t theme;
    theme.surface = 0xFFFFu;
    theme.surface_alt = 0xF7BEu;
    theme.on_surface = 0x2104u;
    theme.muted = 0x630Du;
    theme.accent = 0xD73Du;       /* Google blue */
    theme.accent_soft = 0xCE9Au;
    theme.outline = 0xDEF7u;
    return theme;
}

/* ---- small helpers ----------------------------------------------------- */
static inline char *qeaf_cal_put_str(char *p, const char *s)
{
    while(*s != '\0') *p++ = *s++;
    return p;
}

static inline void qeaf_cal_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if(dst == NULL || cap == 0) return;
    if(src != NULL) {
        while(src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline char *qeaf_cal_put_int(char *p, int32_t v)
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

static inline int qeaf_cal_text_w(const char *s, int32_t size)
{
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, 0xFFFFu, 0x0000u);
    if(s == NULL) return 0;
    return qeaf_fonts_measure(&style, s);
}

static inline void qeaf_cal_text(const qeaf_app_api_v6 *api, int32_t x, int32_t y,
                                const char *s, int32_t size, uint16_t fg,
                                uint16_t bg)
{
    if(api == NULL || s == NULL) return;
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, fg, bg);
    style.fallback = QEAF_FONTS_FALLBACK_FAMILY;
    (void)qeaf_fonts_draw_text(api, x, y, &style, s);
}

static inline void qeaf_cal_text_center(const qeaf_app_api_v6 *api, int32_t cx,
                                       int32_t y, const char *s, int32_t size,
                                       uint16_t fg, uint16_t bg)
{
    qeaf_cal_text(api, cx - qeaf_cal_text_w(s, size) / 2, y, s, size, fg, bg);
}

/* ---- date maths -------------------------------------------------------- */
static inline int qeaf_date_leap(int32_t year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static inline int32_t qeaf_date_days_in_month(int32_t year, int32_t month)
{
    static const int8_t days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if(month < 1 || month > 12) return 0;
    if(month == 2 && qeaf_date_leap(year)) return 29;
    return days[month - 1];
}

/* 0 = Sunday .. 6 = Saturday (Sakamoto). */
static inline int32_t qeaf_date_weekday(int32_t year, int32_t month,
                                        int32_t day)
{
    static const int8_t offsets[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int32_t y = year;
    if(month < 1 || month > 12 || day < 1) return 0;
    if(month < 3) y -= 1;
    int32_t w = (y + y / 4 - y / 100 + y / 400 + offsets[month - 1] + day) % 7;
    return w < 0 ? w + 7 : w;
}

static inline qeaf_date_t qeaf_date_make(int32_t year, int32_t month,
                                         int32_t day)
{
    qeaf_date_t date;
    date.year = year;
    date.month = month;
    date.day = day;
    return date;
}

static inline int qeaf_date_valid(qeaf_date_t date)
{
    if(date.month < 1 || date.month > 12) return 0;
    if(date.day < 1 || date.day > qeaf_date_days_in_month(date.year, date.month))
        return 0;
    return 1;
}

static inline int qeaf_date_equal(qeaf_date_t a, qeaf_date_t b)
{
    return a.year == b.year && a.month == b.month && a.day == b.day;
}

static inline int32_t qeaf_date_compare(qeaf_date_t a, qeaf_date_t b)
{
    if(a.year != b.year) return a.year < b.year ? -1 : 1;
    if(a.month != b.month) return a.month < b.month ? -1 : 1;
    if(a.day != b.day) return a.day < b.day ? -1 : 1;
    return 0;
}

static inline void qeaf_date_add_months(qeaf_date_t *date, int32_t delta)
{
    if(date == NULL) return;
    int32_t total = date->year * 12 + (date->month - 1) + delta;
    if(total < 0) total = 0;
    date->year = total / 12;
    date->month = total % 12 + 1;
    int32_t limit = qeaf_date_days_in_month(date->year, date->month);
    if(date->day > limit) date->day = limit;
}

static const char *const QEAF_DPICK_MONTH_NAMES[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};
static const char *const QEAF_DPICK_MONTH_SHORT[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};
static const char *const QEAF_DPICK_WEEKDAY[7] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};
static const char *const QEAF_DPICK_WEEKDAY_LETTER[7] = {
    "S", "M", "T", "W", "T", "F", "S"
};

/* "Mon, Aug 17" */
static inline char *qeaf_date_format_short(char *out, size_t cap,
                                           qeaf_date_t date)
{
    char buf[32];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    if(!qeaf_date_valid(date)) {
        out[0] = '\0';
        return out;
    }
    p = qeaf_cal_put_str(p, QEAF_DPICK_WEEKDAY[qeaf_date_weekday(
        date.year, date.month, date.day)]);
    p = qeaf_cal_put_str(p, ", ");
    p = qeaf_cal_put_str(p, QEAF_DPICK_MONTH_SHORT[date.month - 1]);
    *p++ = ' ';
    p = qeaf_cal_put_int(p, date.day);
    *p = '\0';
    size_t i = 0;
    while(buf[i] != '\0' && i + 1 < cap) {
        out[i] = buf[i];
        i++;
    }
    out[i] = '\0';
    return out;
}

/* "August 2025" */
static inline char *qeaf_date_format_month(char *out, size_t cap,
                                           qeaf_date_t date)
{
    char buf[32];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    if(date.month < 1 || date.month > 12) {
        out[0] = '\0';
        return out;
    }
    p = qeaf_cal_put_str(p, QEAF_DPICK_MONTH_NAMES[date.month - 1]);
    *p++ = ' ';
    p = qeaf_cal_put_int(p, date.year);
    *p = '\0';
    size_t i = 0;
    while(buf[i] != '\0' && i + 1 < cap) {
        out[i] = buf[i];
        i++;
    }
    out[i] = '\0';
    return out;
}

/* "2026-08-17" */
static inline char *qeaf_date_format_iso(char *out, size_t cap, qeaf_date_t date)
{
    char buf[16];
    char *p = buf;
    if(out == NULL || cap == 0) return out;
    p = qeaf_cal_put_int(p, date.year);
    *p++ = '-';
    *p++ = (char)('0' + (date.month / 10) % 10);
    *p++ = (char)('0' + date.month % 10);
    *p++ = '-';
    *p++ = (char)('0' + (date.day / 10) % 10);
    *p++ = (char)('0' + date.day % 10);
    *p = '\0';
    qeaf_cal_copy(out, cap, buf);
    return out;
}

/* Accepts YYYY-MM-DD, YYYY/MM/DD, DD-MM-YYYY, YYYYMMDD and an ISO datetime
 * prefix. Returns 1 when the parsed date is valid. */
static inline int qeaf_date_parse(const char *text, qeaf_date_t *out)
{
    int32_t v[3] = { 0, 0, 0 };
    int32_t n = 0;
    int32_t digits = 0;
    qeaf_date_t date;
    if(text == NULL || out == NULL) return 0;
    for(const char *p = text; *p != '\0'; p++) {
        if(*p >= '0' && *p <= '9') {
            if(digits >= 8) return 0;
            v[n] = v[n] * 10 + (*p - '0');
            digits++;
        } else if(*p == '-' || *p == '/' || *p == ' ' || *p == '.') {
            if(digits == 0 || n >= 2) return 0;
            n++;
            digits = 0;
        } else if(*p == 'T') {
            break;
        } else {
            return 0;
        }
    }
    if(n == 2) {
        if(v[0] > 31) date = qeaf_date_make(v[0], v[1], v[2]);
        else date = qeaf_date_make(v[2], v[1], v[0]);
    } else if(n == 0 && digits == 8) {
        date = qeaf_date_make(v[0] / 10000, (v[0] / 100) % 100, v[0] % 100);
    } else {
        return 0;
    }
    if(!qeaf_date_valid(date)) return 0;
    *out = date;
    return 1;
}

/* ---- layout ------------------------------------------------------------ */
static inline int qeaf_cal_inside(int32_t x, int32_t y, int32_t rx, int32_t ry,
                                 int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static inline qeaf_cal_layout_t qeaf_cal_layout(const qeaf_date_picker_t *picker)
{
    qeaf_cal_layout_t l;
    for(size_t i = 0; i < sizeof(l); i++) ((uint8_t *)&l)[i] = 0;
    if(picker == NULL || picker->w <= 0 || picker->h <= 0) return l;
    int32_t w = picker->w;
    int32_t h = picker->h;
    l.pad = w * 30 / 672;
    l.header_y = picker->y + h * 38 / 1000;
    l.title_y = picker->y + h * 95 / 1000;
    l.title_size = w * 50 / 672;
    l.divider_y = picker->y + h * 180 / 1000;
    l.month_y = picker->y + h * 212 / 1000;
    l.month_size = w * 30 / 672;
    l.weekday_y = picker->y + h * 282 / 1000;
    l.grid_y = picker->y + h * 330 / 1000;
    l.cell_w = (w - 2 * l.pad) / QEAF_DPICK_COLUMNS;
    l.cell_h = h * 76 / 1000;
    l.footer_y = picker->y + h - h * 60 / 1000;
    l.menu_y = l.month_y + h * 46 / 1000;
    l.menu_cell_h = h * 44 / 1000;
    l.menu_h = 4 * l.menu_cell_h;
    l.menu_cell_w = (w - 2 * l.pad) / 3;
    return l;
}

static inline void qeaf_cal_init(qeaf_date_picker_t *picker, int32_t x, int32_t y,
                                int32_t w, int32_t h, qeaf_date_t selected,
                                qeaf_date_t today, qeaf_cal_theme_t theme)
{
    if(picker == NULL) return;
    for(size_t i = 0; i < sizeof(*picker); i++) ((uint8_t *)picker)[i] = 0;
    picker->x = x;
    picker->y = y;
    picker->w = w;
    picker->h = h > 0 ? h : w * 10 / 7;
    picker->selected = selected;
    picker->today = today;
    picker->shown = selected;
    picker->focused = selected;
    picker->theme = theme;
    picker->press.region = QEAF_DPICK_NONE;
}

static inline void qeaf_cal_open(qeaf_date_picker_t *picker, qeaf_date_t selected,
                                qeaf_date_t today)
{
    if(picker == NULL) return;
    picker->selected = selected;
    picker->today = today;
    picker->shown = selected;
    picker->focused = selected;
    picker->expanded = 0;
    picker->press.region = QEAF_DPICK_NONE;
}

/* Day number in the 6x7 grid, 0 for a leading/trailing blank. */
static inline int32_t qeaf_cal_day_at(const qeaf_date_picker_t *picker,
                                     int32_t index)
{
    if(picker == NULL || index < 0 || index >= QEAF_DPICK_CELLS) return 0;
    int32_t offset = qeaf_date_weekday(picker->shown.year, picker->shown.month, 1);
    int32_t day = index - offset + 1;
    if(day < 1 || day > qeaf_date_days_in_month(picker->shown.year,
                                                picker->shown.month)) return 0;
    return day;
}

static inline void qeaf_cal_cell(const qeaf_date_picker_t *picker, int32_t index,
                                int32_t *cx, int32_t *cy)
{
    qeaf_cal_layout_t l = qeaf_cal_layout(picker);
    int32_t col = index % QEAF_DPICK_COLUMNS;
    int32_t row = index / QEAF_DPICK_COLUMNS;
    if(cx != NULL) *cx = picker->x + l.pad + col * l.cell_w + l.cell_w / 2;
    if(cy != NULL) *cy = l.grid_y + row * l.cell_h + l.cell_h / 2;
}

/* ---- hit-testing ------------------------------------------------------- */
static inline qeaf_cal_hit_t qeaf_cal_hit_test(qeaf_date_picker_t *picker,
                                            int32_t x, int32_t y)
{
    qeaf_cal_hit_t hit;
    hit.region = QEAF_DPICK_NONE;
    hit.day = 0;
    if(picker == NULL) return hit;
    qeaf_cal_layout_t l = qeaf_cal_layout(picker);

    if(picker->expanded) {
        for(int32_t m = 0; m < QEAF_DPICK_MONTHS; m++) {
            int32_t col = m % 3, row = m / 3;
            if(qeaf_cal_inside(x, y, picker->x + l.pad + col * l.menu_cell_w,
                              l.menu_y + row * l.menu_cell_h, l.menu_cell_w,
                              l.menu_cell_h)) {
                hit.region = QEAF_DPICK_MONTH;
                hit.day = m + 1;
                return hit;
            }
        }
    }

    for(int32_t i = 0; i < QEAF_DPICK_CELLS; i++) {
        int32_t day = qeaf_cal_day_at(picker, i);
        int32_t cx, cy;
        if(day == 0) continue;
        qeaf_cal_cell(picker, i, &cx, &cy);
        if(qeaf_cal_inside(x, y, cx - l.cell_w / 2, cy - l.cell_h / 2,
                          l.cell_w, l.cell_h)) {
            hit.region = QEAF_DPICK_DAY;
            hit.day = day;
            return hit;
        }
    }

    char month[32];
    qeaf_date_format_month(month, sizeof(month), picker->shown);
    int32_t month_w = qeaf_cal_text_w(month, l.month_size);
    if(qeaf_cal_inside(x, y, picker->x + l.pad, l.month_y - 8,
                      month_w + 44, l.month_size * 2)) {
        hit.region = QEAF_DPICK_DROPDOWN;
        return hit;
    }
    if(qeaf_cal_inside(x, y, picker->x + picker->w - l.pad - 104,
                      l.month_y - 10, 52, l.month_size * 2)) {
        hit.region = QEAF_DPICK_PREV;
        return hit;
    }
    if(qeaf_cal_inside(x, y, picker->x + picker->w - l.pad - 52,
                      l.month_y - 10, 52, l.month_size * 2)) {
        hit.region = QEAF_DPICK_NEXT;
        return hit;
    }
    if(qeaf_cal_inside(x, y, picker->x + picker->w - l.pad - 48,
                      l.title_y - 8, 48, l.title_size + 16)) {
        hit.region = QEAF_DPICK_EDIT;
        return hit;
    }

    int32_t ok_w = qeaf_cal_text_w("OK", 24);
    int32_t cancel_w = qeaf_cal_text_w("Cancel", 24);
    int32_t ok_x = picker->x + picker->w - l.pad - ok_w;
    int32_t cancel_x = ok_x - 44 - cancel_w;
    if(qeaf_cal_inside(x, y, cancel_x - 8, l.footer_y - 14, cancel_w + 16, 48)) {
        hit.region = QEAF_DPICK_CANCEL;
        return hit;
    }
    if(qeaf_cal_inside(x, y, ok_x - 8, l.footer_y - 14, ok_w + 16, 48)) {
        hit.region = QEAF_DPICK_OK;
        return hit;
    }
    return hit;
}

/* Press/release on the same region commits. Returns the action region, or
 * QEAF_DPICK_NONE while pressing or when the finger moved away. */
static inline int32_t qeaf_cal_touch(qeaf_date_picker_t *picker, int32_t x,
                                    int32_t y, int pressed)
{
    if(picker == NULL) return QEAF_DPICK_NONE;
    qeaf_cal_hit_t hit = qeaf_cal_hit_test(picker, x, y);
    if(pressed) {
        if(picker->expanded && hit.region != QEAF_DPICK_MONTH &&
           hit.region != QEAF_DPICK_DROPDOWN) {
            picker->expanded = 0;
            picker->press.region = QEAF_DPICK_NONE;
            return QEAF_DPICK_NONE;
        }
        picker->press = hit;
        return QEAF_DPICK_NONE;
    }
    qeaf_cal_hit_t held = picker->press;
    picker->press.region = QEAF_DPICK_NONE;
    if(hit.region != held.region || hit.day != held.day) return QEAF_DPICK_NONE;
    switch(hit.region) {
    case QEAF_DPICK_DAY:
        picker->selected = qeaf_date_make(picker->shown.year,
                                         picker->shown.month, hit.day);
        return QEAF_DPICK_DAY;
    case QEAF_DPICK_PREV:
        qeaf_date_add_months(&picker->shown, -1);
        return QEAF_DPICK_PREV;
    case QEAF_DPICK_NEXT:
        qeaf_date_add_months(&picker->shown, 1);
        return QEAF_DPICK_NEXT;
    case QEAF_DPICK_DROPDOWN:
        picker->expanded = !picker->expanded;
        return QEAF_DPICK_DROPDOWN;
    case QEAF_DPICK_MONTH:
        picker->shown.month = hit.day;
        picker->expanded = 0;
        return QEAF_DPICK_MONTH;
    case QEAF_DPICK_EDIT:
        return QEAF_DPICK_EDIT;
    case QEAF_DPICK_CANCEL:
        return QEAF_DPICK_CANCEL;
    case QEAF_DPICK_OK:
        return QEAF_DPICK_OK;
    default:
        return QEAF_DPICK_NONE;
    }
}

/* ---- system IME editing ------------------------------------------------ */
/* Starts the OS keyboard with the selected date. Returns the IME request id,
 * or -1 when ABI v8 / the system IME is unavailable. Editing is still enabled
 * in that case, so a host without an IME can feed hardware keys. */
static inline int qeaf_cal_edit_begin(const qeaf_app_api_v6 *api,
                                      qeaf_date_picker_t *picker)
{
    char initial[24];
    if(picker == NULL || picker->editing) return -1;
    qeaf_date_format_iso(initial, sizeof(initial), picker->selected);
    picker->editing = 1;
    qeaf_cal_copy(picker->edit_text, sizeof(picker->edit_text), initial);
    if(api == NULL) {
        picker->ime_active = 0;
        return -1;
    }
    int request = qeaf_ime_request(api, QEAF_IME_TEXT, initial);
    picker->ime_active = request >= 0 ? 1 : 0;
    return request;
}

/* Local editing without the OS keyboard (host fallback). */
static inline void qeaf_cal_edit_start(qeaf_date_picker_t *picker)
{
    char initial[24];
    if(picker == NULL || picker->editing) return;
    qeaf_date_format_iso(initial, sizeof(initial), picker->selected);
    picker->editing = 1;
    picker->ime_active = 0;
    qeaf_cal_copy(picker->edit_text, sizeof(picker->edit_text), initial);
}

/* Replaces the edit buffer, e.g. with text from another input source. */
static inline void qeaf_cal_edit_set_text(qeaf_date_picker_t *picker,
                                          const char *text)
{
    if(picker == NULL) return;
    qeaf_cal_copy(picker->edit_text, sizeof(picker->edit_text), text);
}

/* Hardware-key editing: date characters, backspace (8), enter (13), escape
 * (27). Returns 0 edited, 1 committed, -1 cancelled, -2 invalid. */
static inline int qeaf_cal_edit_key(qeaf_date_picker_t *picker, int key)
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
        qeaf_date_t parsed;
        if(!qeaf_date_parse(picker->edit_text, &parsed)) return -2;
        picker->selected = parsed;
        picker->shown = parsed;
        picker->focused = parsed;
        picker->editing = 0;
        return 1;
    }
    if((key >= '0' && key <= '9') || key == '-' || key == '/' || key == '.') {
        if(length + 1 < sizeof(picker->edit_text)) {
            picker->edit_text[length] = (char)key;
            picker->edit_text[length + 1] = '\0';
        }
    }
    return 0;
}

/* Call from on_tick. 0 waiting, 1 committed, -1 cancelled; a committed
 * YYYY-MM-DD / DD-MM-YYYY / YYYYMMDD text updates selected + shown. */
static inline int qeaf_cal_edit_poll(const qeaf_app_api_v6 *api,
                                     qeaf_date_picker_t *picker)
{
    char out[24];
    if(api == NULL || picker == NULL || !picker->editing ||
       !picker->ime_active) return 0;
    int state = qeaf_ime_poll(api, out, sizeof(out));
    if(state == 1) {
        qeaf_date_t parsed;
        if(qeaf_date_parse(out, &parsed)) {
            picker->selected = parsed;
            picker->shown = parsed;
            picker->focused = parsed;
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

static inline void qeaf_cal_edit_cancel(const qeaf_app_api_v6 *api,
                                        qeaf_date_picker_t *picker)
{
    if(api != NULL && picker != NULL && picker->editing && picker->ime_active)
        qeaf_ime_cancel(api);
    if(picker != NULL) {
        picker->editing = 0;
        picker->ime_active = 0;
    }
}

/* qeaf_cal_touch plus the IME side effects: the pencil opens the OS keyboard,
 * Cancel closes it. */
static inline int32_t qeaf_cal_touch_api(const qeaf_app_api_v6 *api,
                                         qeaf_date_picker_t *picker, int32_t x,
                                         int32_t y, int pressed)
{
    int32_t action = qeaf_cal_touch(picker, x, y, pressed);
    if(action == QEAF_DPICK_EDIT) {
        (void)qeaf_cal_edit_begin(api, picker);
    } else if(action == QEAF_DPICK_CANCEL) {
        qeaf_cal_edit_cancel(api, picker);
    }
    return action;
}

/* ---- painting ---------------------------------------------------------- */
/* A pencil: tapered tip at the lower-left, body, eraser cap at the upper-right. */
static inline void qeaf_cal_pencil(const qeaf_app_api_v6 *api, int32_t cx,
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

static inline void qeaf_cal_triangle(const qeaf_app_api_v6 *api, int32_t cx,
                                   int32_t cy, int32_t size, uint16_t color)
{
    for(int32_t row = 0; row < size; row++) {
        int32_t half = (size - row) / 2;
        (void)api->fill_rounded_rect(cx - half, cy + row, half * 2 + 1, 1, 0,
                                    color);
    }
}

static inline void qeaf_cal_draw(const qeaf_app_api_v6 *api,
                               qeaf_date_picker_t *picker)
{
    if(api == NULL || picker == NULL || api->fill_rounded_rect == NULL) return;
    qeaf_cal_layout_t l = qeaf_cal_layout(picker);
    qeaf_cal_theme_t *th = &picker->theme;
    int32_t x = picker->x, y = picker->y, w = picker->w, h = picker->h;

    (void)api->fill_rounded_rect(x, y, w, h, w * 28 / 672, th->surface);
    qeaf_cal_text(api, x + l.pad, l.header_y, "Select date", 18, th->muted,
                 th->surface);

    char title[48];
    if(picker->editing) {
        char *p = qeaf_cal_put_str(title, picker->edit_text);
        p = qeaf_cal_put_str(p, "_");
        *p = '\0';
    } else {
        qeaf_date_format_short(title, sizeof(title), picker->selected);
    }
    qeaf_cal_text(api, x + l.pad, l.title_y, title, l.title_size,
                  picker->editing ? th->accent : th->on_surface, th->surface);
    /* pencil */
    {
        int32_t px = x + w - l.pad - 22;
        int32_t py = l.title_y + l.title_size / 2;
        uint16_t pencil = (picker->editing ||
                           picker->press.region == QEAF_DPICK_EDIT)
                          ? th->accent : th->muted;
        qeaf_cal_pencil(api, px, py, pencil);
        for(int32_t i = 0; i < 5; i++)
            (void)api->fill_rounded_rect(px - 12 + i, py + 10 - i, 4 - i / 2, 1,
                                        0, pencil);
        (void)api->fill_rounded_rect(px + 6, py - 13, 6, 6, 2, pencil);
    }

    (void)api->fill_rounded_rect(x + l.pad, l.divider_y, w - 2 * l.pad, 1, 0,
                                th->outline);

    char month[32];
    qeaf_date_format_month(month, sizeof(month), picker->shown);
    qeaf_cal_text(api, x + l.pad, l.month_y, month, l.month_size, th->on_surface,
                 th->surface);
    qeaf_cal_triangle(api, x + l.pad + qeaf_cal_text_w(month, l.month_size) + 18,
                     l.month_y + l.month_size, 10, th->muted);
    qeaf_cal_text(api, x + w - l.pad - 104, l.month_y - 6, "<", 30, th->muted,
                 th->surface);
    qeaf_cal_text(api, x + w - l.pad - 44, l.month_y - 6, ">", 30, th->muted,
                 th->surface);

    for(int32_t col = 0; col < QEAF_DPICK_COLUMNS; col++) {
        qeaf_cal_text_center(api, x + l.pad + col * l.cell_w + l.cell_w / 2,
                            l.weekday_y, QEAF_DPICK_WEEKDAY_LETTER[col], 18,
                            th->muted, th->surface);
    }

    int32_t radius = l.cell_h / 3;
    for(int32_t i = 0; i < QEAF_DPICK_CELLS; i++) {
        int32_t day = qeaf_cal_day_at(picker, i);
        if(day == 0) continue;
        int32_t cx, cy;
        qeaf_cal_cell(picker, i, &cx, &cy);
        qeaf_date_t date = qeaf_date_make(picker->shown.year,
                                         picker->shown.month, day);
        int selected = qeaf_date_equal(date, picker->selected);
        int focused = qeaf_date_equal(date, picker->focused);
        int today = qeaf_date_equal(date, picker->today);
        if(selected) {
            (void)api->fill_rounded_rect(cx - radius, cy - radius, radius * 2,
                                        radius * 2, radius, th->accent);
        } else if(focused) {
            (void)api->fill_rounded_rect(cx - radius, cy - radius, radius * 2,
                                        radius * 2, radius, th->accent);
            (void)api->fill_rounded_rect(cx - radius + 2, cy - radius + 2,
                                        radius * 2 - 4, radius * 2 - 4,
                                        radius - 2, th->surface);
        }
        char number[8];
        char *p = qeaf_cal_put_int(number, day);
        *p = '\0';
        int32_t size = 22;
        int32_t tw = qeaf_cal_text_w(number, size);
        int32_t text_h = qeaf_fonts_line_height(size);
        qeaf_cal_text(api, cx - tw / 2, cy - text_h / 2, number, size,
                     selected ? th->surface : (focused ? th->accent
                                              : th->on_surface),
                     selected ? th->accent : th->surface);
        if(today && !selected)
            (void)api->fill_rounded_rect(cx - 2, cy + radius - 2, 4, 4, 2,
                                        th->accent);
    }

    {
        int32_t ok_w = qeaf_cal_text_w("OK", 24);
        int32_t cancel_w = qeaf_cal_text_w("Cancel", 24);
        int32_t ok_x = x + w - l.pad - ok_w;
        int32_t cancel_x = ok_x - 44 - cancel_w;
        qeaf_cal_text(api, cancel_x, l.footer_y, "Cancel", 24, th->accent,
                     th->surface);
        qeaf_cal_text(api, ok_x, l.footer_y, "OK", 24, th->accent, th->surface);
    }

    if(picker->expanded) {
        (void)api->fill_rounded_rect(x + l.pad, l.menu_y, w - 2 * l.pad,
                                    l.menu_h, 16, th->surface_alt);
        for(int32_t m = 0; m < QEAF_DPICK_MONTHS; m++) {
            int32_t col = m % 3, row = m / 3;
            int32_t mx = x + l.pad + col * l.menu_cell_w;
            int32_t my = l.menu_y + row * l.menu_cell_h;
            int active = picker->shown.month == m + 1;
            qeaf_cal_text_center(api, mx + l.menu_cell_w / 2,
                                my + (l.menu_cell_h -
                                      qeaf_fonts_line_height(20)) / 2,
                                QEAF_DPICK_MONTH_SHORT[m], 20,
                                active ? th->accent : th->on_surface,
                                th->surface_alt);
        }
    }
}

#endif /* VQEAF_QEAF_DATE_PICKER_H */
