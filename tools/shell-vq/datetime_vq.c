/* Date & Time picker overlays using the VQEAFEngine .vqe libraries.
 *
 * Dialog model coordinates are the libraries' reference 672 x 960 canvas.
 * The same coordinates feed hit-testing; rendering happens into an offscreen
 * RGBA buffer through a small qeaf_app_api_v6 adapter (fill_rounded_rect +
 * blit_pixels) and the buffer is placed as a scaled VQE image node. Touch
 * coordinates are mapped back into the reference canvas before calling the
 * library's touch API.
 */
#include "shell_vq.h"
#include "screens.h"
#include "datetime_vq.h"
#include "qeaf_api.h"
#include "qeaf_fonts.h"
#include "qeaf_date_picker.h"
#include "qeaf_time_picker.h"
#include "qeaf_menu.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define DT_W 672
#define DT_H 960

enum {
    DT_NONE = 0,
    DT_DATE,
    DT_TIME,
    DT_TZ,
    DT_FONT
};

static int s_mode;
static int s_tz_page;
static qeaf_date_picker_t s_date;
static qeaf_time_picker_t s_time;
static qeaf_menu_t s_menu;
static int s_menu_map[QEAF_MENU_MAX_ITEMS];
static qeaf_menu_t s_font_menu;
static int s_font_map[QEAF_MENU_MAX_ITEMS];
static int s_kb_page = 1;   /* shared OS keypad: 1 = numbers, 0 = letters */
static int s_kb_shift;
static uint32_t s_fb[DT_W * DT_H];

/* ---------- qeaf_app_api_v6 adapter ---------- */

static uint32_t rgb565_to_888(uint16_t c)
{
    uint32_t r = (c >> 11) & 31u;
    uint32_t g = (c >> 5) & 63u;
    uint32_t b = c & 31u;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

static uint16_t rgb_to_565(vqe_color_t c)
{
    return (uint16_t)(((uint32_t)(c.r >> 3) << 11) |
                      ((uint32_t)(c.g >> 2) << 5) |
                      ((uint32_t)(c.b >> 3)));
}

static int QEAF_APP_CALL api_fill_rounded_rect(int x, int y, int w, int h,
                                               int radius, uint16_t color)
{
    if(w <= 0 || h <= 0) return 0;
    uint32_t px = 0xFF000000u | rgb565_to_888(color);
    int y0 = y < 0 ? 0 : y;
    int y1 = y + h > DT_H ? DT_H : y + h;
    for(int py = y0; py < y1; py++) {
        int l, r;
        if(qeaf_rounded_rect_row(x, y, w, h, radius, py, &l, &r) != 0)
            continue;
        if(l < 0) l = 0;
        if(r > DT_W) r = DT_W;
        if(l >= r) continue;
        uint32_t *row = &s_fb[(size_t)py * DT_W];
        for(int xx = l; xx < r; xx++) row[xx] = px;
    }
    return 0;
}

static int QEAF_APP_CALL api_blit_pixels(int x, int y, int w, int h,
                                         int stride, const uint16_t *rgb565)
{
    if(!rgb565 || w <= 0 || h <= 0 || stride < w) return -1;
    int y0 = y < 0 ? 0 : y;
    int y1 = y + h > DT_H ? DT_H : y + h;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > DT_W ? DT_W : x + w;
    if(x0 >= x1) return 0;
    for(int py = y0; py < y1; py++) {
        const uint16_t *src = rgb565 + (size_t)(py - y) * (size_t)stride;
        uint32_t *dst = &s_fb[(size_t)py * DT_W];
        for(int px = x0; px < x1; px++)
            dst[px] = 0xFF000000u | rgb565_to_888(src[px - x]);
    }
    return 0;
}

static const qeaf_app_api_v6 s_api = {
    .size = sizeof(qeaf_app_api_v6),
    .abi_version = VQEAF_APP_API_V6_VERSION,
    .blit_pixels = api_blit_pixels,
    .fill_rounded_rect = api_fill_rounded_rect,
};

/* ---------- themes mapped from the shell palette ---------- */

static uint16_t surface565(void)
{
    const shell_pal_t *P = pal();
    return rgb_to_565(shell_theme_dark ? C(0x1C1C1E) : P->card);
}

static uint16_t raised565(void)
{
    const shell_pal_t *P = pal();
    return rgb_to_565(shell_theme_dark ? C(0x2C2C2E) : P->glass);
}

static qeaf_cal_theme_t date_theme(void)
{
    const shell_pal_t *P = pal();
    qeaf_cal_theme_t t = qeaf_cal_theme_light();
    t.surface = surface565();
    t.surface_alt = raised565();
    t.on_surface = rgb_to_565(P->ink);
    t.muted = rgb_to_565(P->ink3);
    t.accent = rgb_to_565(P->accent);
    t.accent_soft = rgb_to_565(P->accent_soft);
    t.outline = rgb_to_565(P->line);
    return t;
}

static qeaf_tp_theme_t time_theme(void)
{
    const shell_pal_t *P = pal();
    qeaf_tp_theme_t t = qeaf_tp_theme_light();
    t.surface = surface565();
    t.field = raised565();
    t.on_surface = rgb_to_565(P->ink);
    t.muted = rgb_to_565(P->ink3);
    t.accent = rgb_to_565(P->accent);
    t.accent_soft = rgb_to_565(P->accent_soft);
    t.dial = raised565();
    t.dial_text = rgb_to_565(P->ink);
    return t;
}

static qeaf_menu_theme_t menu_theme(void)
{
    const shell_pal_t *P = pal();
    qeaf_menu_theme_t t = qeaf_menu_theme_light();
    t.canvas = surface565();
    t.surface = surface565();
    t.field = raised565();
    t.on_surface = rgb_to_565(P->ink);
    t.muted = rgb_to_565(P->ink3);
    t.accent = rgb_to_565(P->accent);
    t.accent_soft = rgb_to_565(P->accent_soft);
    t.outline = rgb_to_565(P->line);
    t.shadow = rgb_to_565(C(0x000000));
    t.icon_right = 0;
    return t;
}

/* ---------- geometry ---------- */

/* The date/time dialogs' pencil opens the shared OS numeric keypad. While
 * editing, the dialog moves above the keyboard (same layout as the shell's
 * Wi-Fi / folder keyboards). */
static int dt_kb_open(void)
{
    return (s_mode == DT_DATE && s_date.editing) ||
           (s_mode == DT_TIME && s_time.editing);
}

static void dt_kb_geo(struct kb_geo *g)
{
    memset(g, 0, sizeof(*g));
    kb_layout(1, SDP(24), 0, g);
}

static void overlay_rect(int *rx, int *ry, int *rw, int *rh)
{
    int maxw = SW() * 88 / 100;
    int maxh = SH() * 88 / 100;
    int kb = dt_kb_open();
    int area_h = SH();
    if(kb) {
        struct kb_geo g;
        dt_kb_geo(&g);
        int margin = SDP(8);
        area_h = g.y - margin;
        if(area_h < SH() / 4) area_h = SH() / 4;
        int avail = area_h - margin;
        if(maxh > avail) maxh = avail;
        if(maxh < SH() / 5) maxh = SH() / 5;
    }
    int w = maxw;
    int h = w * DT_H / DT_W;
    if(h > maxh) {
        h = maxh;
        w = h * DT_W / DT_H;
    }
    if(w < 1) w = 1;
    if(h < 1) h = 1;
    *rw = w;
    *rh = h;
    *rx = (SW() - w) / 2;
    *ry = kb ? (area_h - h) / 2 : (SH() - h) / 2;
    if(*ry < SDP(4)) *ry = SDP(4);
}

static int map_tap(int x, int y, int *lx, int *ly)
{
    int rx, ry, rw, rh;
    overlay_rect(&rx, &ry, &rw, &rh);
    if(x < rx || y < ry || x >= rx + rw || y >= ry + rh)
        return 0;
    *lx = (x - rx) * DT_W / rw;
    *ly = (y - ry) * DT_H / rh;
    return 1;
}

/* ---------- timezone menu model ---------- */

static void tz_build_menu(void)
{
    int n = vq_tz_count();
    int cur = vq_tz_index();
    qeaf_menu_init(&s_menu);
    s_menu.open = 1;
    if(s_tz_page == 0) {
        int direct = n > QEAF_MENU_MAX_ITEMS - 1 ? QEAF_MENU_MAX_ITEMS - 1 : n;
        for(int i = 0; i < direct; i++) {
            uint8_t flags = QEAF_MENU_FLAG_ENABLED;
            if(i == cur) flags |= QEAF_MENU_FLAG_CHECKED;
            int idx = qeaf_menu_add(&s_menu, vq_tz_label(i), 0, flags);
            if(idx >= 0) s_menu_map[idx] = i;
            if(i == cur) s_menu.selected = idx;
        }
        if(n > direct) {
            int idx = qeaf_menu_add(&s_menu, "Múi giờ khác...", 0,
                                    QEAF_MENU_FLAG_ENABLED |
                                    QEAF_MENU_FLAG_SUBMENU);
            if(idx >= 0) s_menu_map[idx] = -2;
        }
    } else {
        int idx = qeaf_menu_add(&s_menu, "Quay lại", 0,
                                QEAF_MENU_FLAG_ENABLED |
                                QEAF_MENU_FLAG_SUBMENU);
        if(idx >= 0) s_menu_map[idx] = -3;
        for(int i = QEAF_MENU_MAX_ITEMS - 1; i < n; i++) {
            uint8_t flags = QEAF_MENU_FLAG_ENABLED;
            if(i == cur) flags |= QEAF_MENU_FLAG_CHECKED;
            idx = qeaf_menu_add(&s_menu, vq_tz_label(i), 0, flags);
            if(idx >= 0) s_menu_map[idx] = i;
            if(i == cur) s_menu.selected = idx;
        }
    }
    if(s_menu.selected < 0 || s_menu.selected >= s_menu.count)
        s_menu.selected = 0;
    qeaf_menu_layout(&s_menu, 30, 40, DT_W - 60, 64, DT_W - 60, DT_W, DT_H);
}

/* Settings > Hiển thị > Tùy chỉnh > Phông chữ uses the same VQEAFEngine
 * menu library (qeaf_menu.h) as the timezone popup: a select field + popup
 * list with the active family checked. */
static void font_menu_build(void)
{
    int n = nv_font_family_count();
    int cur = nv_font_family_index();
    qeaf_menu_init(&s_font_menu);
    s_font_menu.open = 1;
    for(int i = 0; i < n && i < QEAF_MENU_MAX_ITEMS; i++) {
        uint8_t flags = QEAF_MENU_FLAG_ENABLED;
        if(i == cur) flags |= QEAF_MENU_FLAG_CHECKED;
        int idx = qeaf_menu_add(&s_font_menu, nv_font_family_label(i), 0,
                                flags);
        if(idx >= 0) s_font_map[idx] = i;
        if(i == cur) s_font_menu.selected = idx;
    }
    if(s_font_menu.selected < 0 || s_font_menu.selected >= s_font_menu.count)
        s_font_menu.selected = 0;
    qeaf_menu_layout(&s_font_menu, 30, 40, DT_W - 60, 64, DT_W - 60,
                     DT_W, DT_H);
}

/* ---------- open/close ---------- */

void vq_dt_close(void)
{
    if(s_mode == DT_NONE) return;
    s_mode = DT_NONE;
    s_kb_page = 1;
    s_kb_shift = 0;
    shell_dirty = 1;
}

void vq_dt_open_date(void)
{
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    qeaf_date_t today = qeaf_date_make(lt.tm_year + 1900, lt.tm_mon + 1,
                                       lt.tm_mday);
    qeaf_cal_init(&s_date, 0, 0, DT_W, DT_H, today, today, date_theme());
    s_date.focused = today;
    s_kb_page = 1;
    s_kb_shift = 0;
    s_mode = DT_DATE;
    shell_dirty = 1;
}

void vq_dt_open_time(void)
{
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    qeaf_tp_init(&s_time, 0, 0, DT_W, DT_H, lt.tm_hour, lt.tm_min,
                 time_theme());
    s_kb_page = 1;
    s_kb_shift = 0;
    s_mode = DT_TIME;
    shell_dirty = 1;
}

void vq_dt_open_tz(void)
{
    s_tz_page = 0;
    tz_build_menu();
    s_mode = DT_TZ;
    shell_dirty = 1;
}

void vq_dt_open_font(void)
{
    s_kb_page = 1;
    s_kb_shift = 0;
    font_menu_build();
    s_mode = DT_FONT;
    shell_dirty = 1;
}

int vq_dt_active(void) { return s_mode != DT_NONE; }

/* ---------- rendering ---------- */

static void render_dt(void)
{
    memset(s_fb, 0, sizeof(s_fb));
    switch(s_mode) {
    case DT_DATE:
        qeaf_cal_draw(&s_api, &s_date);
        break;
    case DT_TIME:
        qeaf_tp_draw(&s_api, &s_time);
        break;
    case DT_TZ: {
        qeaf_menu_theme_t theme = menu_theme();
        int card_h = s_menu.py + s_menu.ph + 18 - 18;
        (void)api_fill_rounded_rect(18, 18, DT_W - 36, card_h, 28,
                                    theme.surface);
        qeaf_select_t field = qeaf_select(30, 40, DT_W - 60, 64, "Múi giờ",
                                          vq_tz_index() >= 0
                                              ? vq_tz_label(vq_tz_index())
                                              : "Múi giờ");
        field.open = 1;
        (void)qeaf_select_draw(&s_api, &field, &theme);
        (void)qeaf_menu_draw(&s_api, &s_menu, &theme, NULL, NULL);
        break;
    }
    case DT_FONT: {
        qeaf_menu_theme_t theme = menu_theme();
        int card_h = s_font_menu.py + s_font_menu.ph;
        (void)api_fill_rounded_rect(18, 18, DT_W - 36, card_h, 28,
                                    theme.surface);
        qeaf_select_t field = qeaf_select(
            30, 40, DT_W - 60, 64, "Phông chữ",
            nv_font_family_label(nv_font_family_index()));
        field.open = 1;
        (void)qeaf_select_draw(&s_api, &field, &theme);
        (void)qeaf_menu_draw(&s_api, &s_font_menu, &theme, NULL, NULL);
        break;
    }
    default:
        break;
    }
}

void vq_dt_draw(vqe_node_t *root)
{
    if(s_mode == DT_NONE || !root) return;
    int rx, ry, rw, rh;
    overlay_rect(&rx, &ry, &rw, &rh);
    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 120, 0);
    render_dt();
    vqe_node_t *img = vqe_image_rgba(root, s_fb, DT_W, DT_H, 1);
    if(img) vq_box(img, rx, ry, rw, rh);
    if(dt_kb_open()) {
        struct kb_geo g;
        dt_kb_geo(&g);
        vq_kb_draw_geo(root, &g, s_kb_page, s_kb_shift, NULL);
    }
}

/* ---------- input ---------- */

static void write_manual_clock(void)
{
    FILE *f = fopen("/opt/state/time_auto", "w");
    if(f) {
        fputs("0\n", f);
        fclose(f);
    }
}

/* ---------- shared OS keypad for local date/time editing ---------- */

static void dt_kb_reset(void)
{
    s_kb_page = 1;   /* numbers first */
    s_kb_shift = 0;
}

static int dt_kb_code_of(const struct kb_key *k)
{
    if(!k) return -1;
    switch(k->code) {
    case K_BACK: return 8;
    case K_ENTER: return 13;
    case K_SPACE: return ' ';
    case K_SHIFT: return -3;
    case K_PAGE: return -2;
    case K_CHAR: {
        if(!k->label || !k->label[0]) return -1;
        char c = k->label[0];
        if(s_kb_shift && c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        return (unsigned char)c;
    }
    default:
        return -1;
    }
}

/* Feed a key to the upgraded library local-edit API. Enter commits the text
 * into selected/date or hour/minute; invalid text keeps editing active. */
static int dt_edit_feed(int key)
{
    if(s_mode == DT_DATE && s_date.editing) {
        int r = qeaf_cal_edit_key(&s_date, key);
        if(r == -2)
            shell_toast("Ngày không hợp lệ (YYYY-MM-DD)");
        else if(r != 0)
            dt_kb_reset();
        shell_dirty = 1;
        return 1;
    }
    if(s_mode == DT_TIME && s_time.editing) {
        int r = qeaf_tp_edit_key(&s_time, key);
        if(r == -2)
            shell_toast("Giờ không hợp lệ (HH:MM)");
        else if(r != 0)
            dt_kb_reset();
        shell_dirty = 1;
        return 1;
    }
    return 0;
}

static int dt_kb_tap(int x, int y)
{
    struct kb_geo g;
    dt_kb_geo(&g);
    if(y < g.y || y >= g.y + g.h) return 0;
    const struct kb_key *k = kb_hit(&g, s_kb_page, x, y);
    if(!k) return 1;
    int code = dt_kb_code_of(k);
    if(code == -2) {
        s_kb_page = s_kb_page ? 0 : 1;
        s_kb_shift = 0;
        shell_dirty = 1;
        return 1;
    }
    if(code == -3) {
        s_kb_shift = !s_kb_shift;
        shell_dirty = 1;
        return 1;
    }
    if(code >= 0) dt_edit_feed(code);
    return 1;
}

static int handle_date_tap(int lx, int ly)
{
    int act = qeaf_cal_touch_api(&s_api, &s_date, lx, ly, 1);
    act = qeaf_cal_touch_api(&s_api, &s_date, lx, ly, 0);
    switch(act) {
    case QEAF_DPICK_EDIT:
        dt_kb_reset();
        shell_dirty = 1;
        return 1;
    case QEAF_DPICK_OK: {
        if(s_date.editing) {
            int er = qeaf_cal_edit_key(&s_date, 13);
            if(er == -2) {
                shell_toast("Ngày không hợp lệ (YYYY-MM-DD)");
                shell_dirty = 1;
                return 1;
            }
            dt_kb_reset();
        }
        qeaf_date_t d = s_date.selected;
        time_t now = time(NULL);
        struct tm lt;
        localtime_r(&now, &lt);
        if(qeaf_date_valid(d)) {
            write_manual_clock();
            shell_clock_set_local(d.year, d.month, d.day,
                                  lt.tm_hour, lt.tm_min, lt.tm_sec);
            shell_toast("Ngày: %02d/%02d/%04d", d.day, d.month, d.year);
        }
        vq_dt_close();
        return 1;
    }
    case QEAF_DPICK_CANCEL:
        vq_dt_close();
        return 1;
    default:
        shell_dirty = 1;
        return 1;
    }
}

static int handle_time_tap(int lx, int ly)
{
    if(!s_time.editing && s_time.keyboard == QEAF_TP_WHEEL) {
        qeaf_tp_hit_t pre = qeaf_tp_hit_test(&s_time, lx, ly);
        if((pre.region == QEAF_TP_WHEEL_HOUR ||
            pre.region == QEAF_TP_WHEEL_MINUTE) && pre.value != 0) {
            if(pre.region == QEAF_TP_WHEEL_HOUR) {
                s_time.hour += pre.value;
                s_time.mode = QEAF_TP_HOUR;
            } else {
                s_time.minute += pre.value;
                s_time.mode = QEAF_TP_MINUTE;
            }
            qeaf_time_normalize(&s_time.hour, &s_time.minute);
            shell_dirty = 1;
            return 1;
        }
    }
    int act = qeaf_tp_touch_api(&s_api, &s_time, lx, ly, 1);
    act = qeaf_tp_touch_api(&s_api, &s_time, lx, ly, 0);
    switch(act) {
    case QEAF_TP_EDIT:
        dt_kb_reset();
        shell_dirty = 1;
        return 1;
    case QEAF_TP_OK: {
        if(s_time.editing) {
            int er = qeaf_tp_edit_key(&s_time, 13);
            if(er == -2) {
                shell_toast("Giờ không hợp lệ (HH:MM)");
                shell_dirty = 1;
                return 1;
            }
            dt_kb_reset();
        }
        time_t now = time(NULL);
        struct tm lt;
        localtime_r(&now, &lt);
        write_manual_clock();
        shell_clock_set_local(lt.tm_year + 1900, lt.tm_mon + 1,
                              lt.tm_mday, s_time.hour, s_time.minute, 0);
        shell_toast("Giờ: %02d:%02d", s_time.hour, s_time.minute);
        vq_dt_close();
        return 1;
    }
    case QEAF_TP_CANCEL:
        vq_dt_close();
        return 1;
    default:
        shell_dirty = 1;
        return 1;
    }
}

static int handle_font_tap(int lx, int ly)
{
    int act = qeaf_menu_touch(&s_font_menu, lx, ly, 1);
    act = qeaf_menu_touch(&s_font_menu, lx, ly, 0);
    if(act == QEAF_MENU_ACTION_SELECT) {
        int idx = s_font_menu.chosen;
        int mapped = (idx >= 0 && idx < QEAF_MENU_MAX_ITEMS)
                     ? s_font_map[idx] : -1;
        if(mapped >= 0) {
            nv_font_family_set(mapped);
            shell_toast("Phông chữ: %s", nv_font_family_label(mapped));
            vq_dt_close();
            return 1;
        }
    } else if(act == QEAF_MENU_ACTION_CLOSE) {
        vq_dt_close();
        return 1;
    }
    shell_dirty = 1;
    return 1;
}

static int handle_tz_tap(int lx, int ly)
{
    int act = qeaf_menu_touch(&s_menu, lx, ly, 1);
    act = qeaf_menu_touch(&s_menu, lx, ly, 0);
    if(act == QEAF_MENU_ACTION_SELECT) {
        int idx = s_menu.chosen;
        int mapped = (idx >= 0 && idx < QEAF_MENU_MAX_ITEMS)
                     ? s_menu_map[idx] : -1;
        if(mapped >= 0) {
            vq_tz_pick(mapped);
            vq_dt_close();
            return 1;
        }
    } else if(act == QEAF_MENU_ACTION_SUBMENU) {
        int idx = s_menu.chosen;
        int mapped = (idx >= 0 && idx < QEAF_MENU_MAX_ITEMS)
                     ? s_menu_map[idx] : -1;
        if(mapped == -2) s_tz_page = 1;
        else if(mapped == -3) s_tz_page = 0;
        tz_build_menu();
        shell_dirty = 1;
        return 1;
    } else if(act == QEAF_MENU_ACTION_CLOSE) {
        vq_dt_close();
        return 1;
    }
    return 1;
}

int vq_dt_tap(int x, int y)
{
    if(s_mode == DT_NONE) return 0;
    if(dt_kb_open()) {
        struct kb_geo g;
        dt_kb_geo(&g);
        if(y >= g.y && y < g.y + g.h)
            return dt_kb_tap(x, y);
    }
    int lx = 0, ly = 0;
    if(!map_tap(x, y, &lx, &ly)) {
        vq_dt_close();
        return 1;
    }
    if(s_mode == DT_DATE) return handle_date_tap(lx, ly);
    if(s_mode == DT_TIME) return handle_time_tap(lx, ly);
    if(s_mode == DT_TZ) return handle_tz_tap(lx, ly);
    if(s_mode == DT_FONT) return handle_font_tap(lx, ly);
    return 1;
}

int vq_dt_back(void)
{
    if(s_mode == DT_NONE) return 0;
    if(s_mode == DT_DATE && s_date.editing) {
        (void)qeaf_cal_edit_key(&s_date, 27);
        dt_kb_reset();
        shell_dirty = 1;
        return 1;
    }
    if(s_mode == DT_TIME && s_time.editing) {
        (void)qeaf_tp_edit_key(&s_time, 27);
        dt_kb_reset();
        shell_dirty = 1;
        return 1;
    }
    if(s_mode == DT_TZ && s_tz_page > 0) {
        s_tz_page = 0;
        tz_build_menu();
        shell_dirty = 1;
        return 1;
    }
    vq_dt_close();
    return 1;
}

#ifdef NOVA_SHELL_HOST
void vq_dt_host_preview(const char *what)
{
    if(!what) return;
    if(!strcmp(what, "date") || !strcmp(what, "date-ok"))
        vq_dt_open_date();
    else if(!strcmp(what, "date-edit")) {
        vq_dt_open_date();
        qeaf_cal_edit_start(&s_date);
        dt_kb_reset();
    } else if(!strcmp(what, "time") || !strcmp(what, "time-wheel")) {
        vq_dt_open_time();
        if(!strcmp(what, "time-wheel")) s_time.keyboard = QEAF_TP_WHEEL;
    } else if(!strcmp(what, "time-edit")) {
        vq_dt_open_time();
        qeaf_tp_edit_start(&s_time);
        dt_kb_reset();
    } else if(!strcmp(what, "tz"))
        vq_dt_open_tz();
    else if(!strcmp(what, "tz-more")) {
        vq_dt_open_tz();
        s_tz_page = 1;
        tz_build_menu();
    } else if(!strcmp(what, "font"))
        vq_dt_open_font();
}

static void host_tap_logical(int lx, int ly)
{
    int rx, ry, rw, rh;
    overlay_rect(&rx, &ry, &rw, &rh);
    int sx = rx + lx * rw / DT_W;
    int sy = ry + ly * rh / DT_H;
    vq_dt_tap(sx, sy);
}

static int host_tap_key(const char *label)
{
    struct kb_geo g;
    dt_kb_geo(&g);
    const struct kb_row *rows = kb_rows(s_kb_page);
    for(int r = 0; r < 4; r++) {
        for(int i = 0; i < rows[r].n; i++) {
            if(strcmp(rows[r].keys[i].label, label) != 0) continue;
            int x, y, w, h;
            kb_key_box(&g, s_kb_page, r, i, &x, &y, &w, &h);
            vq_dt_tap(x + w / 2, y + h / 2);
            return 1;
        }
    }
    return 0;
}

int vq_dt_host_test(void)
{
    int fails = 0;
#define CHECK(cond) do { if(!(cond)) { fprintf(stderr, "DT_FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); fails++; } } while(0)

    /* Date: month navigation, month dropdown, day select, Cancel. */
    vq_dt_open_date();
    CHECK(vq_dt_active());
    CHECK(s_date.today.year > 2000);
    qeaf_cal_layout_t dl = qeaf_cal_layout(&s_date);
    int m0 = s_date.shown.month, y0 = s_date.shown.year;
    host_tap_logical(DT_W - dl.pad - 26, dl.month_y - 10 + dl.month_size);
    CHECK(s_date.shown.month != m0 || s_date.shown.year != y0);
    host_tap_logical(DT_W - dl.pad - 78, dl.month_y - 10 + dl.month_size);
    CHECK(s_date.shown.month == m0 && s_date.shown.year == y0);
    char mname[32];
    qeaf_date_format_month(mname, sizeof(mname), s_date.shown);
    int mw = qeaf_cal_text_w(mname, dl.month_size);
    host_tap_logical(dl.pad + mw / 2, dl.month_y - 8 + dl.month_size);
    CHECK(s_date.expanded == 1);
    host_tap_logical(dl.pad + dl.menu_cell_w / 2,
                     dl.menu_y + dl.menu_cell_h / 2);
    CHECK(s_date.expanded == 0 && s_date.shown.month == 1);
    host_tap_logical(DT_W - dl.pad - 26, dl.month_y - 10 + dl.month_size);
    int day15 = -1;
    for(int i = 0; i < QEAF_DPICK_CELLS; i++)
        if(qeaf_cal_day_at(&s_date, i) == 15) { day15 = i; break; }
    CHECK(day15 >= 0);
    if(day15 >= 0) {
        int cx, cy;
        qeaf_cal_cell(&s_date, day15, &cx, &cy);
        host_tap_logical(cx, cy);
        CHECK(s_date.selected.day == 15);
    }
    dl = qeaf_cal_layout(&s_date);
    int cw_ok = qeaf_cal_text_w("OK", 22);
    int cw_cancel = qeaf_cal_text_w("Cancel", 22);
    int ok_x = DT_W - dl.pad - cw_ok;
    int cancel_x = ok_x - 44 - cw_cancel;
    host_tap_logical(cancel_x + cw_cancel / 2, dl.footer_y + 10);
    CHECK(!vq_dt_active());

    /* Time: dial select hour/minute, keyboard toggle, wheel row, Cancel. */
    vq_dt_open_time();
    CHECK(vq_dt_active());
    s_time.hour = 1;
    s_time.minute = 7;
    s_time.mode = QEAF_TP_HOUR;
    s_time.keyboard = QEAF_TP_DIAL;
    qeaf_tp_layout_t tl = qeaf_tp_layout(&s_time);
    int ux, uy;
    qeaf_tp_unit(15, &ux, &uy);   /* 3 o'clock */
    host_tap_logical(tl.dial_cx + ux * tl.number_r / 100,
                     tl.dial_cy + uy * tl.number_r / 100);
    CHECK(s_time.hour == 3);
    host_tap_logical(tl.minute_x + tl.minute_w / 2,
                     tl.field_y + tl.field_h / 2);
    CHECK(s_time.mode == QEAF_TP_MINUTE);
    qeaf_tp_unit(30, &ux, &uy);   /* 6 o'clock = 30 minutes */
    host_tap_logical(tl.dial_cx + ux * tl.number_r / 100,
                     tl.dial_cy + uy * tl.number_r / 100);
    CHECK(s_time.minute == 30);
    host_tap_logical(tl.pad + 32, tl.footer_y + 14);
    CHECK(s_time.keyboard == QEAF_TP_WHEEL);
    int h_before = s_time.hour;
    host_tap_logical(tl.hour_x + tl.hour_w / 2,
                     tl.wheel_y + tl.wheel_row_h * 2 + tl.wheel_row_h / 2);
    CHECK(s_time.hour == h_before + 1);
    tl = qeaf_tp_layout(&s_time);
    int okw = qeaf_tp_text_w("OK", 22);
    int canw = qeaf_tp_text_w("Cancel", 22);
    int t_okx = DT_W - tl.pad - okw;
    int t_canx = t_okx - 44 - canw;
    host_tap_logical(t_canx + canw / 2, tl.footer_y + 10);
    CHECK(!vq_dt_active());

    /* Timezone menu: first page has 8 rows + submenu, page 2 back. */
    vq_dt_open_tz();
    CHECK(vq_dt_active());
    CHECK(s_menu.count == QEAF_MENU_MAX_ITEMS);
    CHECK(s_menu_map[s_menu.count - 1] == -2);
    host_tap_logical(s_menu.px + s_menu.pw / 2,
                     qeaf_menu_row_y(&s_menu, s_menu.count - 1) +
                         s_menu.item_h / 2);
    CHECK(s_tz_page == 1 && s_menu_map[0] == -3);
    host_tap_logical(s_menu.px + s_menu.pw / 2,
                     qeaf_menu_row_y(&s_menu, 0) + s_menu.item_h / 2);
    CHECK(s_tz_page == 0);
    host_tap_logical(4, DT_H - 4);
    CHECK(!vq_dt_active());

    /* Font family popup uses qeaf_menu.h: checked current + select another. */
    int orig_family = nv_font_family_index();
    vq_dt_open_font();
    CHECK(vq_dt_active());
    CHECK(s_font_menu.count == nv_font_family_count());
    int pick_family = s_font_menu.count > 1
                          ? (orig_family + 1) % s_font_menu.count : 0;
    host_tap_logical(s_font_menu.px + s_font_menu.pw / 2,
                     qeaf_menu_row_y(&s_font_menu, pick_family) +
                         s_font_menu.item_h / 2);
    CHECK(nv_font_family_index() == pick_family);
    CHECK(!vq_dt_active());
    nv_font_family_set(orig_family);
    vq_dt_open_font();
    host_tap_logical(4, DT_H - 4);
    CHECK(!vq_dt_active());

    /* Date pencil: local editing (new upgraded library API) + shared keypad. */
    vq_dt_open_date();
    qeaf_cal_layout_t el = qeaf_cal_layout(&s_date);
    int edit_x = s_date.x + s_date.w - el.pad - 22;
    int edit_y = el.title_y + el.title_size / 2;
    host_tap_logical(edit_x, edit_y);
    CHECK(s_date.editing == 1);
    CHECK(dt_kb_open());
    qeaf_cal_edit_set_text(&s_date, "");
    CHECK(host_tap_key("2"));
    CHECK(host_tap_key("0"));
    CHECK(host_tap_key("2"));
    CHECK(host_tap_key("6"));
    CHECK(host_tap_key("-"));
    CHECK(host_tap_key("0"));
    CHECK(host_tap_key("3"));
    CHECK(host_tap_key("-"));
    CHECK(host_tap_key("1"));
    CHECK(host_tap_key("5"));
    CHECK(host_tap_key("enter"));
    CHECK(s_date.selected.year == 2026 && s_date.selected.month == 3 &&
          s_date.selected.day == 15);
    CHECK(s_date.editing == 0 && !dt_kb_open());
    vq_dt_close();

    /* Time pencil: local edit keypad, colon and enter commit. */
    vq_dt_open_time();
    qeaf_tp_layout_t tl0 = qeaf_tp_layout(&s_time);
    host_tap_logical(s_time.x + s_time.w - tl0.pad - 16,
                     tl0.header_y + 10);
    CHECK(s_time.editing == 1);
    CHECK(dt_kb_open());
    qeaf_tp_edit_set_text(&s_time, "");
    CHECK(host_tap_key("1"));
    CHECK(host_tap_key("8"));
    CHECK(host_tap_key(":"));
    CHECK(host_tap_key("4"));
    CHECK(host_tap_key("5"));
    CHECK(host_tap_key("enter"));
    CHECK(s_time.hour == 18 && s_time.minute == 45);
    CHECK(s_time.editing == 0 && !dt_kb_open());
    vq_dt_close();

    /* Letters page for AM/PM: 7:30p -> 19:30. */
    vq_dt_open_time();
    tl0 = qeaf_tp_layout(&s_time);
    host_tap_logical(s_time.x + s_time.w - tl0.pad - 16,
                     tl0.header_y + 10);
    CHECK(s_time.editing == 1);
    qeaf_tp_edit_set_text(&s_time, "");
    CHECK(host_tap_key("7"));
    CHECK(host_tap_key(":"));
    CHECK(host_tap_key("3"));
    CHECK(host_tap_key("0"));
    CHECK(host_tap_key("ABC"));
    CHECK(s_kb_page == 0);
    CHECK(host_tap_key("p"));
    CHECK(host_tap_key("enter"));
    CHECK(s_time.hour == 19 && s_time.minute == 30);
    CHECK(s_time.editing == 0 && s_kb_page == 1);
    vq_dt_close();

#undef CHECK
    return fails;
}
#endif
