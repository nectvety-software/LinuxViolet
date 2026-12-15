#include "shell_vq.h"
#include "screens.h"

#include <math.h>
#include <dirent.h>
#include <unistd.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* icon drag state (functions at the end of the file) */
int home_drag_ai = -1, home_drag_x, home_drag_y;

/* folder-widget drag state (functions near the icon-drag section below;
 * declared here because vq_build_home already reads them) */
static int wid_drag_pos = -1, wid_drag_y, wid_drag_off;
static int wid_drag_order[16], wid_drag_n;

static vqe_node_t *wall(vqe_node_t *root)
{
    int w = 0, h = 0;
    const uint32_t *px = vq_wall_cover(0, &w, &h);
    if(px) {
        vqe_node_t *img = vqe_image_opaque(root, px, w, h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    }
    return root;
}

static vqe_node_t *wall_dim(vqe_node_t *root, int opa)
{
    int w = 0, h = 0;
    const uint32_t *px = vq_wall_cover(opa, &w, &h);
    if(px) {
        vqe_node_t *img = vqe_image_opaque(root, px, w, h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    }
    return root;
}

/* ---------- lock ---------- */
vqe_node_t *vq_build_lock(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall(root);
    vq_status_bar_lock(root);

    int side = SW() < SH() ? SW() : SH();
    int u = side / 360;
    if(u < 1) u = 1;

    char t[16], d[64];
    shell_clock_str(t, sizeof(t));
    shell_date_str(d, sizeof(d));

    int top = nv_status_height() + 20 * u;
    vqe_node_t *clk = vq_lab(root, t, 80 * u, P->ink, VQE_TEXT_LEFT);
    vq_text_in(clk, 24 * u, top, SW() - 48 * u, 92 * u, VQE_TEXT_LEFT);

    vqe_node_t *date = vq_lab(root, d, 15 * u, P->ink2, VQE_TEXT_LEFT);
    vq_text_in(date, 24 * u, top + 92 * u, SW() - 48 * u, 22 * u,
               VQE_TEXT_LEFT);

    /* Optional second clock (UTC) under the main one. */
    if(nv_read_int("/opt/state/dual_clock", 0)) {
        time_t nowt = time(NULL);
        struct tm g;
        gmtime_r(&nowt, &g);
        char t2[32];
        snprintf(t2, sizeof(t2), "%02d:%02d UTC", g.tm_hour, g.tm_min);
        vqe_node_t *c2 = vq_lab(root, t2, 13 * u, P->ink3, VQE_TEXT_LEFT);
        vq_text_in(c2, 24 * u, top + 118 * u, SW() - 48 * u, 20 * u,
                   VQE_TEXT_LEFT);
    }

    vqe_color_t chip = shell_theme_dark ? C(0x000000) : C(0xFFFFFF);
    int chip_opa = shell_theme_dark ? 90 : 150;
    int sz = 56 * u;
    int sy = SH() - 100 * u;
    int lx = 20 * u;
    int rx = SW() - 20 * u - sz;

    if(vq_lock_pin_set()) {
        vq_pin_lock_layer(root);
    } else {
    vq_fill(root, lx, sy, sz, sz, chip, chip_opa, sz / 2);
    vq_icon(root, shell_icon_cp("flashlight"), lx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u,
            torch_on() ? P->accent : P->ink);
    vqe_node_t *lh = vq_nd(root);
    vq_box(lh, lx, sy, sz, sz);
    lh->style.radius = sz / 2;
    vqe_node_set_tap(lh, vq_action, (void *)(intptr_t)A_TORCH);

    vq_fill(root, rx, sy, sz, sz, chip, chip_opa, sz / 2);
    vq_icon(root, shell_icon_cp("camera"), rx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u, P->ink);
    vqe_node_t *rh = vq_nd(root);
    vq_box(rh, rx, sy, sz, sz);
    rh->style.radius = sz / 2;
    vqe_node_set_tap(rh, vq_action, (void *)(intptr_t)A_CAMERA);

    vqe_node_t *hint = vq_lab(root, "Vuốt lên để mở khóa", 13 * u, P->ink2,
                              VQE_TEXT_CENTER);
    vq_text_in(hint, 0, SH() - 146 * u, SW(), 20 * u, VQE_TEXT_CENTER);
    }

    int lbar_w = vq_hw(134), lbar_h = vq_hh(5);
    if(lbar_h < 3) lbar_h = 3;
    vq_fill(root, SW() / 2 - lbar_w / 2, SH() - vq_hh(8) - lbar_h,
            lbar_w, lbar_h, P->ink, 200, lbar_h / 2);

    vq_toast(root);
    return root;
}

/* ---------- home items: ungrouped apps, then folder tiles ---------- */
static int item_ai[MAX_APPS];
static int home_nitems;
static int folder_base;

static void home_items_build(void)
{
    home_nitems = 0;
    for(int i = 0; i < napps; i++)
        if(vq_app_in_folder(i) < 0)
            item_ai[home_nitems++] = i;
    folder_base = home_nitems;
    home_nitems += vq_folder_count();
}

/* ---------- home ---------- */
typedef struct {
    int icon, gap, margin, pitch, first, dock_h, dock_top;
    int cols, rows, per_page, pages;
    int rows0, per_page0, first0, wid_stack;
    int wid_weather, wid_calendar, wid_clock, wid_folder_on, wid_count;
    int wid_folders[16], wid_folder_n;
} home_grid_t;

#define WID_H_DP 118
#define WID_CAP_DP 20

static int hpage_start(const home_grid_t *g, int p)
{
    return p <= 0 ? 0 : g->per_page0 + (p - 1) * g->per_page;
}
static int hpage_cap(const home_grid_t *g, int p)
{
    return p <= 0 ? g->per_page0 : g->per_page;
}
static int hpage_first(const home_grid_t *g, int p)
{
    return p <= 0 ? g->first0 : g->first;
}
static int hpage_rows(const home_grid_t *g, int p)
{
    return p <= 0 ? g->rows0 : g->rows;
}

static void home_grid(home_grid_t *g)
{
    memset(g, 0, sizeof(*g));
    g->icon = vq_hw(60);
    g->gap = vq_hw(32);
    /* Columns follow the width; rows follow the remaining height. */
    g->cols = (SW() - vq_hw(32)) / (g->icon + g->gap);
    if(g->cols < 4) g->cols = 4;
    if(g->cols > 8) g->cols = 8;
    g->margin = (SW() - g->cols * g->icon - (g->cols - 1) * g->gap) / 2;
    if(g->margin < vq_hw(12)) g->margin = vq_hw(12);
    g->pitch = vq_hh(107);
    if(g->pitch < g->icon) g->pitch = g->icon;
    g->first = vq_hh(79);
    g->dock_h = vq_hh(82);
    g->dock_top = SH() - vq_hh(20) - g->dock_h;
    g->rows = (g->dock_top - g->first) / g->pitch;
    if(g->rows < 1) g->rows = 1;

    /* User grid from Settings > Màn hình chính (e.g. "5x6"). */
    char gc[16] = "";
    nv_read_str("/opt/state/home_grid", gc, sizeof(gc));
    int uc = 0, ur = 0;
    if(sscanf(gc, "%dx%d", &uc, &ur) == 2 && uc >= 4 && uc <= 8 && ur >= 3 && ur <= 8) {
        g->cols = uc;
        g->rows = ur;
        g->margin = (SW() - g->cols * g->icon - (g->cols - 1) * g->gap) / 2;
        if(g->margin < vq_hw(12)) g->margin = vq_hw(12);
        g->pitch = (g->dock_top - g->first) / g->rows;
        if(g->pitch < g->icon) g->pitch = g->icon;
    }

    /* Widgets span the top of page 0 only (medium-size cards, like the
     * reference). Each kind toggles independently in the widget picker;
     * weather/calendar fall back to the legacy combined switch. */
    int wid_legacy = nv_read_int("/opt/state/home_widgets", 1);
    g->wid_weather = nv_read_int("/opt/state/home_w_weather", wid_legacy);
    g->wid_calendar = nv_read_int("/opt/state/home_w_calendar", wid_legacy);
    g->wid_clock = nv_read_int("/opt/state/home_widget", 0);
    g->wid_folder_on = nv_read_int("/opt/state/home_widget_folder", 0);
    g->wid_folder_n = g->wid_folder_on
        ? vq_folder_widget_list(g->wid_folders, 16) : 0;
    g->wid_count = (g->wid_weather != 0) + (g->wid_calendar != 0) +
                   (g->wid_clock != 0) +
                   (g->wid_folder_on
                        ? (g->wid_folder_n > 0 ? g->wid_folder_n : 1) : 0);
    g->wid_stack = SDP(g->wid_count * (WID_H_DP + WID_CAP_DP));
    g->first0 = g->first + g->wid_stack;
    g->rows0 = (g->dock_top - g->first0) / g->pitch;
    if(g->rows0 < 1) g->rows0 = 1;
    if(g->rows0 > g->rows) g->rows0 = g->rows;
    g->per_page = g->rows * g->cols;
    g->per_page0 = g->rows0 * g->cols;

    int nitems = 0;
    for(int i = 0; i < napps; i++)
        if(vq_app_in_folder(i) < 0) nitems++;
    nitems += vq_folder_count();
    if(g->wid_count && nitems > g->per_page0)
        g->pages = 1 + (nitems - g->per_page0 + g->per_page - 1) / g->per_page;
    else if(g->per_page > 0)
        g->pages = (nitems + g->per_page - 1) / g->per_page;
    if(g->pages < 1) g->pages = 1;
}

int vq_home_pages(void)
{
    home_grid_t g;
    home_grid(&g);
    return g.pages;
}

static uint32_t blend_over(uint32_t dst, uint32_t rgb, int a)
{
    int ia = 255 - a;
    uint32_t r = (((rgb >> 16) & 0xFF) * a + ((dst >> 16) & 0xFF) * ia) / 255;
    uint32_t g = (((rgb >> 8) & 0xFF) * a + ((dst >> 8) & 0xFF) * ia) / 255;
    uint32_t b = ((rgb & 0xFF) * a + (dst & 0xFF) * ia) / 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void bg_rr(uint32_t *dst, int stride, int x, int y, int w, int h,
                  int r, uint32_t rgb, int opa)
{
    if(w <= 0 || h <= 0) return;
    if(r * 2 > w) r = w / 2;
    if(r * 2 > h) r = h / 2;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > SW() ? SW() : x + w;
    int y1 = y + h > SH() ? SH() : y + h;

    for(int yy = y0; yy < y1; yy++) {
        int inset = 0;
        if(r > 0) {
            int dy = -1;
            if(yy < y + r) dy = (y + r) - yy - 1;
            else if(yy >= y + h - r) dy = yy - (y + h - r);
            if(dy >= 0) {
                int d2 = r * r - dy * dy;
                int d = d2 > 0 ? (int)sqrtf((float)d2) : 0;
                inset = r - d;
            }
        }
        int lx = x + inset, rx = x + w - inset;
        if(lx < x0) lx = x0;
        if(rx > x1) rx = x1;
        uint32_t *row = dst + (size_t)yy * (size_t)stride;
        if(opa >= 255) {
            for(int xx = lx; xx < rx; xx++) row[xx] = rgb;
        } else {
            for(int xx = lx; xx < rx; xx++) row[xx] = blend_over(row[xx], rgb, opa);
        }
    }
}

/* Wallpaper with the current page's icon plates pre-blended.
 * Rebuilt only when the page, theme, apps or wallpaper change. */
static uint32_t *home_bg_buf;
static const uint32_t *home_bg_wp;
static int home_bg_w, home_bg_h, home_bg_page = -1, home_bg_napps = -1;
static int home_bg_dark = -1;
static int home_bg_dock[4] = { -1, -1, -1, -1 };
static int home_bg_folders = -1;
static int home_bg_first0 = -1, home_bg_per0 = -1;

static const uint32_t *home_bg_image(void)
{
    int ww = 0, wh = 0;
    const uint32_t *wp = shell_wallpaper(&ww, &wh);
    if(!wp) return NULL;

    home_grid_t g;
    home_grid(&g);
    int w = SW(), h = SH();

    if(home_bg_buf && home_bg_w == w && home_bg_h == h && home_bg_wp == wp &&
       home_bg_dark == shell_theme_dark && home_bg_page == home_page &&
       home_bg_napps == napps && home_bg_folders == vq_folder_count() &&
       home_bg_first0 == g.first0 && home_bg_per0 == g.per_page0 &&
       memcmp(home_bg_dock, dock_idx, sizeof(home_bg_dock)) == 0)
        return home_bg_buf;

    if(!home_bg_buf || home_bg_w != w || home_bg_h != h) {
        free(home_bg_buf);
        home_bg_buf = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        if(!home_bg_buf) return NULL;
        home_bg_w = w;
        home_bg_h = h;
    }

    int cw = 0, ch = 0;
    const uint32_t *cov = vq_wall_cover(0, &cw, &ch);
    if(!cov || cw != w || ch != h) return NULL;
    memcpy(home_bg_buf, cov, (size_t)w * (size_t)h * 4);

    int dm = vq_hw(8);

    home_items_build();
    int start = hpage_start(&g, home_page);
    int cap = hpage_cap(&g, home_page);
    int fy = hpage_first(&g, home_page);
    for(int k = 0; k < cap; k++) {
        int idx = start + k;
        if(idx >= home_nitems) break;
        /* Folder tiles draw their own fill; only app plates are baked. */
        if(idx >= folder_base) continue;
        int i = item_ai[idx];
        if(apps[i].icon_tile || vq_app_has_icon(i)) continue;
        int col = k % g.cols, row = k / g.cols;
        int x = g.margin + col * (g.icon + g.gap);
        int y = fy + row * g.pitch;
        unsigned tint = vq_tint(apps[i].name);
        bg_rr(home_bg_buf, w, x, y, g.icon, g.icon,
              g.icon * 22 / 100, 0xFF000000u | tint, 255);
    }

    for(int s = 0; s < 4; s++) {
        int ai = dock_idx[s];
        if(ai < 0 || ai >= napps) continue;
        int cx = dm + (w - 2 * dm) * (2 * s + 1) / 8;
        int cy = g.dock_top + (g.dock_h - g.icon) / 2;
        unsigned tint = vq_tint(apps[ai].name);
        bg_rr(home_bg_buf, w, cx - g.icon / 2, cy, g.icon, g.icon,
              g.icon * 22 / 100, 0xFF000000u | tint, 255);
    }

    memcpy(home_bg_dock, dock_idx, sizeof(home_bg_dock));
    home_bg_wp = wp;
    home_bg_dark = shell_theme_dark;
    home_bg_page = home_page;
    home_bg_napps = napps;
    home_bg_folders = vq_folder_count();
    home_bg_first0 = g.first0;
    home_bg_per0 = g.per_page0;
    return home_bg_buf;
}

/* Plates are blended into the wallpaper copy; any reorder must drop it. */
void home_bg_invalidate(void)
{
    free(home_bg_buf);
    home_bg_buf = NULL;
    home_bg_page = -1;
    home_bg_folders = -1;
    home_bg_first0 = -1;
    home_bg_per0 = -1;
    home_bg_napps = -1;
}

static void home_cell(vqe_node_t *parent, int i, int x, int y, int plate)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);

    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + SDP(44));

    /* Packages with their own icon art are drawn bigger and without the
     * system plate, like a desktop icon. */
    int gsz = (apps[i].icon_tile || vq_app_has_icon(i)) ? plate : plate * 58 / 100;
    vq_app_icon(parent, i, x + (plate - gsz) / 2, y + (plate - gsz) / 2, gsz,
                C(0xFFFFFF));
    vq_app_badge_draw(parent, i, x, y, plate);

    int lpx = SDP(14);
    char lbl[64];
    vq_short_label(apps[i].name, lbl, sizeof(lbl), 12);
    vqe_node_t *l = vq_lab(parent, lbl, lpx, P->ink, VQE_TEXT_CENTER);
    if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                     plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);

    vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)i);
}


static void folder_cell(vqe_node_t *parent, int fi, int x, int y, int plate)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);
    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + SDP(44));

    vq_fill(parent, x, y, plate, plate,
            shell_theme_dark ? C(0x2C2C2E) : C(0xE8EAED), 210,
            plate * 26 / 100);

    const char *ids[4];
    int n = vq_folder_apps(fi, ids, 4);
    int mini = plate * 30 / 100;
    int gap = plate * 8 / 100;
    int ox = x + (plate - (2 * mini + gap)) / 2;
    int oy = y + (plate - (2 * mini + gap)) / 2;
    for(int k = 0; k < n && k < 4; k++) {
        int ai = app_find(ids[k]);
        int mx = ox + (k % 2) * (mini + gap);
        int my = oy + (k / 2) * (mini + gap);
        vq_app_icon(parent, ai, mx, my, mini, P->ink);
    }
    if(vq_folder_locked(fi)) {
        /* frosted cover: contents stay hidden until the PIN is entered */
        vq_fill(parent, x, y, plate, plate, C(0xFFFFFF), 130,
                plate * 26 / 100);
        vq_icon(parent, shell_icon_cp("lock"), x + plate / 2 - SDP(12),
                y + plate / 2 - SDP(12), SDP(24), P->ink);
    }

    int lpx = SDP(14);
    vqe_node_t *l = vq_lab(parent, vq_folder_name(fi), lpx, P->ink,
                           VQE_TEXT_CENTER);
    if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                     plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);

    vqe_node_set_tap(cell, vq_folder_tap, (void *)(intptr_t)fi);
}

/* ---------- home widgets (page 0, medium cards) ---------- */
typedef struct {
    char city[48];
    char cond[64];
    char icon[16];
    int temp, hi, lo, has_temp;
    int nh;
    char ht_time[5][16];
    char ht_icon[5][16];
    int ht_temp[5];
} weather_t;

static void weather_icon_sanitize(char *s)
{
    if(strcmp(s, "sun") && strcmp(s, "cloudy") && strcmp(s, "cloud"))
        snprintf(s, 16, "cloud");
}

/* /opt/state/weather is written by /usr/bin/weather-sync (key=value lines);
 * a plain one-line file is still read as the condition text. */
static void weather_load(weather_t *w)
{
    memset(w, 0, sizeof(*w));
    snprintf(w->icon, sizeof(w->icon), "cloud");
    FILE *f = fopen("/opt/state/weather", "r");
    if(!f) return;
    char line[192];
    while(fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if(!eq) {
            if(!w->cond[0])
                snprintf(w->cond, sizeof(w->cond), "%s", line);
            continue;
        }
        *eq = 0;
        const char *val = eq + 1;
        if(!strcmp(line, "CITY")) snprintf(w->city, sizeof(w->city), "%s", val);
        else if(!strcmp(line, "COND")) snprintf(w->cond, sizeof(w->cond), "%s", val);
        else if(!strcmp(line, "ICON")) snprintf(w->icon, sizeof(w->icon), "%s", val);
        else if(!strcmp(line, "TEMP")) { w->temp = atoi(val); w->has_temp = 1; }
        else if(!strcmp(line, "HI")) w->hi = atoi(val);
        else if(!strcmp(line, "LO")) w->lo = atoi(val);
        else if(!strcmp(line, "HOUR") && w->nh < 5) {
            char *p1 = strchr(val, '|');
            if(!p1) continue;
            char *p2 = strchr(p1 + 1, '|');
            if(!p2) continue;
            *p1 = 0; *p2 = 0;
            snprintf(w->ht_time[w->nh], sizeof(w->ht_time[0]), "%s", val);
            snprintf(w->ht_icon[w->nh], sizeof(w->ht_icon[0]), "%s", p1 + 1);
            weather_icon_sanitize(w->ht_icon[w->nh]);
            w->ht_temp[w->nh] = atoi(p2 + 1);
            w->nh++;
        }
    }
    fclose(f);
    weather_icon_sanitize(w->icon);
    if(!w->city[0])
        snprintf(w->city, sizeof(w->city), "Thời tiết");
}

static void wid_card(vqe_node_t *root, int x, int y, int w, int h,
                     unsigned rgb_dark, const shell_pal_t *P)
{
    vqe_color_t col = shell_theme_dark ? C(rgb_dark) : P->card;
    vq_fill(root, x, y, w, h, col, shell_theme_dark ? 242 : 248, SDP(22));
}

static void wid_tap(vqe_node_t *root, int x, int y, int w, int h, int action)
{
    vqe_node_t *hit = vq_nd(root);
    vq_box(hit, x, y, w, h);
    hit->style.radius = SDP(22);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
}

static void wid_caption(vqe_node_t *root, const char *text, int x, int y, int w)
{
    const shell_pal_t *P = pal();
    vqe_font_t *f = shell_font(SDP(10));
    int tw = f ? vqe_font_width(f, text, w) : SDP(40);
    int pw = tw + SDP(20), ph = SDP(20);
    int px = x + (w - pw) / 2;
    /* Frosted pill behind the caption so it stays readable on bright
     * wallpapers (the reference captions sit on the photo). */
    vq_fill(root, px, y - SDP(2), pw, ph,
            shell_theme_dark ? C(0x000000) : C(0xFFFFFF),
            shell_theme_dark ? 110 : 140, ph / 2);
    vqe_node_t *l = vq_lab(root, text, SDP(10),
                           shell_theme_dark ? C(0xFFFFFF) : P->ink2,
                           VQE_TEXT_CENTER);
    vq_text_in(l, px, y - SDP(2), pw, ph, VQE_TEXT_CENTER);
}

static void draw_weather_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    weather_t wt;
    weather_load(&wt);
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xB9C4D4) : P->ink2;
    int pad = SDP(14);

    wid_card(root, x, y, w, h, 0x2E3B4C, P);

    vqe_node_t *city = vq_lab(root, wt.city, SDP(14), ink, VQE_TEXT_LEFT);
    vq_text_in(city, x + pad, y + SDP(6), w - 2 * pad - SDP(26), SDP(20),
               VQE_TEXT_LEFT);
    vq_icon(root, shell_icon_cp(wt.icon), x + w - pad - SDP(22), y + SDP(6),
            SDP(20), sub);

    if(wt.has_temp) {
        char tb[16], hb[40];
        snprintf(tb, sizeof(tb), "%d°", wt.temp);
        vqe_node_t *t = vq_lab(root, tb, SDP(36), ink, VQE_TEXT_LEFT);
        vq_text_in(t, x + pad - SDP(2), y + SDP(24), w / 2, SDP(44),
                   VQE_TEXT_LEFT);
        snprintf(hb, sizeof(hb), "C:%d°  T:%d°", wt.hi, wt.lo);
        vqe_node_t *hl = vq_lab(root, hb, SDP(13), ink, VQE_TEXT_RIGHT);
        vq_text_in(hl, x + w / 2, y + SDP(44), w / 2 - pad, SDP(20),
                   VQE_TEXT_RIGHT);
    } else {
        vqe_node_t *t = vq_lab(root, wt.cond[0] ? wt.cond : "Chưa có dữ liệu",
                               SDP(15), sub, VQE_TEXT_LEFT);
        vq_text_in(t, x + pad, y + SDP(30), w - 2 * pad, SDP(22),
                   VQE_TEXT_LEFT);
        vqe_node_t *hint = vq_lab(root, "Chạm để cập nhật", SDP(11),
                                  dark ? C(0x8E9DB4) : P->ink3, VQE_TEXT_LEFT);
        vq_text_in(hint, x + pad, y + SDP(54), w - 2 * pad, SDP(16),
                   VQE_TEXT_LEFT);
    }

    if(wt.nh > 0) {
        vq_fill(root, x + pad, y + SDP(72), w - 2 * pad, 1,
                dark ? C(0xFFFFFF) : C(0x000000), 40, 0);
        int slotw = (w - 2 * pad) / wt.nh;
        for(int i = 0; i < wt.nh; i++) {
            int sx = x + pad + i * slotw;
            vqe_node_t *tm = vq_lab(root, wt.ht_time[i], SDP(11), sub,
                                    VQE_TEXT_CENTER);
            vq_text_in(tm, sx, y + SDP(75), slotw, SDP(13), VQE_TEXT_CENTER);
            vq_icon(root, shell_icon_cp(wt.ht_icon[i]),
                    sx + (slotw - SDP(15)) / 2, y + SDP(88), SDP(15), ink);
            char tb[12];
            snprintf(tb, sizeof(tb), "%d°", wt.ht_temp[i]);
            vqe_node_t *tt = vq_lab(root, tb, SDP(11), ink, VQE_TEXT_CENTER);
            vq_text_in(tt, sx, y + SDP(102), slotw, SDP(14), VQE_TEXT_CENTER);
        }
    }

    wid_tap(root, x, y, w, h, A_WEATHER_REFRESH);
}

static int days_in_month(int y, int m)
{
    static const int d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if(m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}

static void draw_calendar_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    vqe_color_t red = dark ? C(0xFF6B60) : C(0xD92D20);
    int pad = SDP(14);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    static const char *wdcap[] = { "CHỦ NHẬT", "THỨ 2", "THỨ 3", "THỨ 4",
                                   "THỨ 5", "THỨ 6", "THỨ 7" };
    static const char *wdhead[] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };

    wid_card(root, x, y, w, h, 0x17181C, P);
    int left_w = w * 34 / 100;

    vqe_node_t *wd = vq_lab(root, wdcap[tm.tm_wday], SDP(12), red,
                            VQE_TEXT_LEFT);
    vq_text_in(wd, x + pad, y + SDP(10), left_w, SDP(16), VQE_TEXT_LEFT);
    char db[8];
    snprintf(db, sizeof(db), "%d", tm.tm_mday);
    vqe_node_t *dnum = vq_lab(root, db, SDP(38), ink, VQE_TEXT_LEFT);
    vq_text_in(dnum, x + pad - SDP(2), y + SDP(26), left_w, SDP(44),
               VQE_TEXT_LEFT);
    vqe_node_t *ev = vq_lab(root, "Chưa có sự kiện", SDP(11), sub,
                            VQE_TEXT_LEFT);
    vq_text_in(ev, x + pad, y + SDP(80), left_w + SDP(24), SDP(16),
               VQE_TEXT_LEFT);

    int divx = x + left_w + pad;
    vq_fill(root, divx, y + SDP(12), 1, h - SDP(24),
            dark ? C(0xFFFFFF) : C(0x000000), 35, 0);

    int rx = divx + SDP(10);
    int rw = x + w - pad - rx;
    char mh[24];
    snprintf(mh, sizeof(mh), "THÁNG %d", tm.tm_mon + 1);
    vqe_node_t *mt = vq_lab(root, mh, SDP(12), red, VQE_TEXT_LEFT);
    vq_text_in(mt, rx, y + SDP(10), rw, SDP(16), VQE_TEXT_LEFT);

    int cellw = rw / 7;
    for(int i = 0; i < 7; i++) {
        vqe_node_t *hh = vq_lab(root, wdhead[i], SDP(8), sub,
                                VQE_TEXT_CENTER);
        vq_text_in(hh, rx + i * cellw, y + SDP(27), cellw, SDP(11),
                   VQE_TEXT_CENTER);
    }
    int off = (tm.tm_wday + 6) % 7;   /* Monday first */
    int dim = days_in_month(tm.tm_year + 1900, tm.tm_mon + 1);
    int gy = y + SDP(40);
    int rowh = SDP(11);
    for(int d = 1; d <= dim; d++) {
        int idx = off + d - 1;
        int cx = rx + (idx % 7) * cellw;
        int cy = gy + (idx / 7) * rowh;
        char db2[8];
        snprintf(db2, sizeof(db2), "%d", d);
        vqe_color_t col = ink;
        if(d == tm.tm_mday) {
            int r = SDP(8);
            vq_fill(root, cx + cellw / 2 - r, cy + rowh / 2 - r, 2 * r, 2 * r,
                    C(0xE8322A), 255, r);
            col = C(0xFFFFFF);
        }
        vqe_node_t *dl = vq_lab(root, db2, SDP(9), col, VQE_TEXT_CENTER);
        vq_text_in(dl, cx, cy, cellw, rowh, VQE_TEXT_CENTER);
    }

    wid_tap(root, x, y, w, h, A_CALENDAR_OPEN);
}

static void draw_clock_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    int pad = SDP(16);

    wid_card(root, x, y, w, h, 0x17181C, P);
    char t[16], d[64];
    shell_clock_str(t, sizeof(t));
    shell_date_str(d, sizeof(d));
    vqe_node_t *tl = vq_lab(root, t, SDP(36), ink, VQE_TEXT_LEFT);
    vq_text_in(tl, x + pad, y + SDP(22), w - 2 * pad, SDP(44), VQE_TEXT_LEFT);
    vqe_node_t *dl = vq_lab(root, d, SDP(13), sub, VQE_TEXT_LEFT);
    vq_text_in(dl, x + pad, y + SDP(72), w - 2 * pad, SDP(18), VQE_TEXT_LEFT);

    wid_tap(root, x, y, w, h, A_CALENDAR_OPEN);
}

static void draw_folder_widget(vqe_node_t *root, int x, int y, int w, int h,
                               int fi)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    int pad = SDP(14);

    wid_card(root, x, y, w, h, 0x17181C, P);
    if(fi < 0) {
        vqe_node_t *t = vq_lab(root, "Chưa có thùng chứa", SDP(15), ink,
                               VQE_TEXT_CENTER);
        vq_text_in(t, x + pad, y + SDP(36), w - 2 * pad, SDP(22),
                   VQE_TEXT_CENTER);
        vqe_node_t *s = vq_lab(root, "Nhấn giữ một biểu tượng để tạo thùng chứa",
                               SDP(11), sub, VQE_TEXT_CENTER);
        vq_text_in(s, x + pad, y + SDP(62), w - 2 * pad, SDP(16),
                   VQE_TEXT_CENTER);
        wid_tap(root, x, y, w, h, A_FOLDER_WIDGET);
        return;
    }

    vqe_node_t *t = vq_lab(root, vq_folder_name(fi), SDP(14), ink,
                           VQE_TEXT_LEFT);
    vq_text_in(t, x + pad, y + SDP(8), w - 2 * pad - SDP(90), SDP(20),
               VQE_TEXT_LEFT);
    const char *ids[32];
    int nall = vq_folder_apps(fi, ids, 32);
    char cnt[32];
    snprintf(cnt, sizeof(cnt), "%d ứng dụng", nall);
    vqe_node_t *c = vq_lab(root, cnt, SDP(11), sub, VQE_TEXT_RIGHT);
    vq_text_in(c, x + w - pad - SDP(90), y + SDP(8), SDP(90), SDP(20),
               VQE_TEXT_RIGHT);

    int cols = 4;
    int plate = SDP(34);
    int pitch = (w - 2 * pad) / cols;
    for(int k = 0; k < nall && k < 8; k++) {
        int ai = app_find(ids[k]);
        if(ai < 0) continue;
        int ix = x + pad + (k % cols) * pitch + (pitch - plate) / 2;
        int iy = y + SDP(34) + (k / cols) * SDP(46);
        if(vq_app_has_icon(ai))
            vq_app_icon(root, ai, ix, iy, plate, C(0xFFFFFF));
        else {
            vq_app_plate(root, ai, ix, iy, plate);
            vq_app_icon(root, ai, ix + SDP(5), iy + SDP(5), plate - SDP(10),
                        P->ink);
        }
    }
    wid_tap(root, x, y, w, h, A_FOLDERW_BASE + fi);
}

vqe_node_t *vq_build_home(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    home_items_build();
    home_grid_t g;
    home_grid(&g);
    if(home_page >= g.pages) home_page = g.pages - 1;
    if(home_page < 0) home_page = 0;

    const uint32_t *bgpx = home_bg_image();
    if(bgpx) {
        vqe_node_t *img = vqe_image_opaque(root, bgpx, SW(), SH());
        if(img) vq_box(img, 0, 0, SW(), SH());
    } else {
        wall(root);
    }
    vq_status_bar(root, !shell_theme_dark);

    while(home_page > 0 && hpage_start(&g, home_page) >= home_nitems)
        home_page--;
    int start = hpage_start(&g, home_page);
    int cap = hpage_cap(&g, home_page);
    int fy = hpage_first(&g, home_page);
    for(int k = 0; k < cap; k++) {
        int idx = start + k;
        if(idx >= home_nitems) break;
        int col = k % g.cols, row = k / g.cols;
        int hx = g.margin + col * (g.icon + g.gap);
        int hy = fy + row * g.pitch;
        if(idx < folder_base)
            home_cell(root, item_ai[idx], hx, hy, g.icon);
        else
            folder_cell(root, idx - folder_base, hx, hy, g.icon);
    }

    if(napps == 0) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào trong /opt/apps",
                                   vq_hw(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, g.first, SW(), vq_hw(24), VQE_TEXT_CENTER);
    }

    /* Medium widgets across the top of the first page only. */
    if(home_page == 0 && g.wid_count) {
        int wx = g.margin, ww = SW() - 2 * g.margin, wy = g.first;
        int whh = SDP(WID_H_DP);
        if(g.wid_weather) {
            draw_weather_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Thời tiết", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_calendar) {
            draw_calendar_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Lịch", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_clock) {
            draw_clock_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Đồng hồ", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_folder_on) {
            if(g.wid_folder_n == 0) {
                draw_folder_widget(root, wx, wy, ww, whh, -1);
                wid_caption(root, "Thùng chứa", wx, wy + whh + SDP(2), ww);
            } else {
                for(int j = 0; j < g.wid_folder_n; j++) {
                    int fi = wid_drag_pos >= 0 ? wid_drag_order[j]
                                                 : g.wid_folders[j];
                    int yy = wy;
                    if(wid_drag_pos == j)
                        yy = wid_drag_y - wid_drag_off;
                    draw_folder_widget(root, wx, yy, ww, whh, fi);
                    char cap[64];
                    vq_short_label(vq_folder_name(fi), cap, sizeof(cap), 12);
                    wid_caption(root, cap, wx, yy + whh + SDP(2), ww);
                    wy += SDP(WID_H_DP + WID_CAP_DP);
                }
            }
        }
    }

    /* Search pill above the dock; the page dots live inside it. */
    int dot = vq_hw(7);
    int ndots = g.pages < 6 ? g.pages : 6;
    int dots_w = ndots > 1 ? ndots * dot + (ndots - 1) * dot : 0;
    int pill_h = vq_hh(40);
    int pill_w = vq_hw(14) + vq_hw(15) + vq_hw(9) + vq_hw(58) + vq_hw(14);
    if(dots_w) pill_w += vq_hw(12) + dots_w;
    int pill_x = SW() / 2 - pill_w / 2;
    int pill_y = g.dock_top - vq_hh(26) - pill_h;
    vq_fill(root, pill_x, pill_y, pill_w, pill_h, P->card, 170, pill_h / 2);
    vq_icon(root, shell_icon_cp("search"), pill_x + vq_hw(14),
            pill_y + (pill_h - vq_hw(15)) / 2, vq_hw(15), P->ink2);
    vqe_node_t *pt = vq_lab(root, "Tìm kiếm", SDP(12), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(pt, pill_x + vq_hw(38), pill_y, vq_hw(58), pill_h, VQE_TEXT_LEFT);
    int dot_x = pill_x + pill_w - vq_hw(14) - dots_w;
    for(int p = 0; p < ndots; p++)
        vq_fill(root, dot_x + p * dot * 2, pill_y + (pill_h - dot) / 2, dot, dot,
                p == home_page ? P->ink : P->ink3,
                p == home_page ? 240 : 110, dot / 2);
    {
        vqe_node_t *ph = vq_nd(root);
        vq_box(ph, pill_x, pill_y, pill_w, pill_h);
        vqe_node_set_tap(ph, vq_action, (void *)(intptr_t)A_APPS_OPEN);
    }

    /* Frosted dock panel behind the dock icons. */
    vq_fill(root, SDP(14), g.dock_top, SW() - 2 * SDP(14), g.dock_h,
            shell_theme_dark ? C(0x14181E) : C(0xFFFFFF),
            shell_theme_dark ? 150 : 130, SDP(26));

    int dm = vq_hw(8);
    for(int s = 0; s < 4; s++) {
        int ai = dock_idx[s];
        if(ai < 0 || ai >= napps) continue;
        int cx = dm + (SW() - 2 * dm) * (2 * s + 1) / 8;
        int cy = g.dock_top + (g.dock_h - g.icon) / 2;
        int dgsz = (apps[ai].icon_tile || vq_app_has_icon(ai)) ? g.icon : g.icon * 58 / 100;
        vq_app_icon(root, ai, cx - dgsz / 2, cy + (g.icon - dgsz) / 2, dgsz,
                    C(0xFFFFFF));
        vq_app_badge_draw(root, ai, cx - g.icon / 2, cy, g.icon);
        vqe_node_t *cell = vq_nd(root);
        vq_box(cell, cx - g.icon / 2, cy, g.icon, g.icon);
        vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)ai);
    }

    int bar_w = vq_hw(134), bar_h = vq_hh(5);
    if(bar_h < 3) bar_h = 3;
    vq_fill(root, SW() / 2 - bar_w / 2, SH() - vq_hh(8) - bar_h,
            bar_w, bar_h, P->ink, 200, bar_h / 2);

    /* lifted icon follows the finger while dragging */
    if(home_drag_ai >= 0 && home_drag_ai < napps) {
        int sz = g.icon * 6 / 5;
        int cx = home_drag_x - sz / 2, cy = home_drag_y - sz / 2;
        vq_fill(root, cx, cy, sz, sz, C(0x30343b), 190, sz * 22 / 100);
        int gsz = sz * 58 / 100;
        vq_icon(root, shell_icon_cp_for_app(apps[home_drag_ai].name),
                cx + (sz - gsz) / 2, cy + (sz - gsz) / 2, gsz, C(0xFFFFFF));
    }

    vq_toast(root);
    return root;
}

/* ---------- app drawer ---------- */
vqe_node_t *vq_build_apps(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall(root);
    vq_status_bar(root, !shell_theme_dark);

    vqe_node_t *title = vq_lab(root, "Ứng dụng", vq_hw(22), P->ink,
                               VQE_TEXT_LEFT);
    vq_text_in(title, vq_hw(20), vq_hh(44), SW() - vq_hw(40), vq_hh(30),
               VQE_TEXT_LEFT);

    int plate = vq_hw(60);
    int gap = vq_hw(32);
    int cols = (SW() - vq_hw(32)) / (plate + gap);
    if(cols < 4) cols = 4;
    if(cols > 8) cols = 8;
    int margin = (SW() - cols * plate - (cols - 1) * gap) / 2;
    if(margin < vq_hw(12)) margin = vq_hw(12);
    int row_h = vq_hh(107);
    int y0 = vq_hh(115);
    int rows = (napps + cols - 1) / cols;
    if(rows < 1) rows = 1;

    vqe_node_t *view = vq_nd(root);
    vq_box(view, 0, y0, SW(), SH() - y0 - vq_hh(28));
    view->flags |= VQE_FLAG_SCROLL;
    vqe_node_set_flow(view, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_START, 0);
    vqe_node_set_pad(view, 0);
    view->style.bg_opa = 0;
    apps_view = view;

    for(int r = 0; r < rows; r++) {
        vqe_node_t *row = vq_nd(view);
        vqe_node_set_size(row, SW(), row_h);
        for(int c = 0; c < cols; c++) {
            int i = r * cols + c;
            if(i >= napps) break;
            int cx = margin + c * (plate + gap);
            vq_app_cell(row, i, cx, vq_hh(12), plate, 4, 1);
        }
    }

    if(!napps) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào", vq_hw(15),
                                   P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2, SW(), vq_hh(20), VQE_TEXT_CENTER);
    }

    int gbar_w = vq_hw(134), gbar_h = vq_hh(5);
    if(gbar_h < 3) gbar_h = 3;
    vq_fill(root, SW() / 2 - gbar_w / 2, SH() - vq_hh(8) - gbar_h,
            gbar_w, gbar_h, P->ink, 110, gbar_h / 2);

    vq_toast(root);
    return root;
}

/* ---------- recents ---------- */
vqe_node_t *vq_build_recents_old(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall_dim(root, 170);

    vqe_node_t *title = vq_lab(root, "Gần đây", SDP(24), P->ink,
                               VQE_TEXT_LEFT);
    vq_text_in(title, SDP(24), SDP(40), SW() / 2, SDP(36), VQE_TEXT_LEFT);

    /* Optional memory readout: free RAM from /proc/meminfo. */
    if(nv_read_int("/opt/state/recents_mem", 0)) {
        long total = 0, avail = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        char line[128];
        while(mf && fgets(line, sizeof(line), mf)) {
            if(!strncmp(line, "MemTotal:", 9))
                total = atol(line + 9);
            else if(!strncmp(line, "MemAvailable:", 13))
                avail = atol(line + 13);
        }
        if(mf)
            fclose(mf);
        if(total > 0) {
            char mem[80];
            snprintf(mem, sizeof(mem), "RAM trống %d%% · %ld MB",
                     (int)(avail * 100 / total), avail / 1024);
            vqe_node_t *ml = vq_lab(root, mem, SDP(12), P->ink3, VQE_TEXT_RIGHT);
            vq_text_in(ml, SW() / 2, SDP(76), SW() / 2 - SDP(24), SDP(22),
                       VQE_TEXT_RIGHT);
        }
    }

    if(nrecent > 0) {
        vqe_node_t *clear = vq_lab(root, "Xóa tất cả", SDP(13), P->ink2,
                                   VQE_TEXT_RIGHT);
        vq_text_in(clear, SW() / 2, SDP(40), SW() / 2 - SDP(24), SDP(36),
                   VQE_TEXT_RIGHT);
        vqe_node_set_tap(clear, vq_action, (void *)(intptr_t)A_CLEAR_RECENT);
    }

    int y = SDP(110);
    int card_h = SDP(58);
    int card_w = SW() - SDP(48);

    if(nrecent == 0 && shell_njobs == 0) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào được mở",
                                   SDP(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2 - SDP(40), SW(), SDP(28),
                   VQE_TEXT_CENTER);
    }

    for(int j = 0; j < shell_njobs && y + card_h < SH() - SDP(60); j++) {
        int ai = app_find(shell_jobs[j].id);
        const char *name = ai >= 0 ? apps[ai].name : shell_jobs[j].id;
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        vq_fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        vq_fill(root, plate_x, plate_y, plate_sz, plate_sz,
                C(vq_tint(name)), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        if(ai >= 0)
            vq_app_icon(root, ai, plate_x + (plate_sz - isz) / 2,
                        plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));
        else
            vq_icon(root, ic, plate_x + (plate_sz - isz) / 2,
                    plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = vq_lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *sub = vq_lab(root, "Đang chạy", SDP(12), P->good,
                                 VQE_TEXT_LEFT);
        vq_text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                   VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = vq_lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                   VQE_TEXT_CENTER);
        vqe_node_set_tap(x, vq_close_job, (void *)(intptr_t)ai);

        y += card_h + SDP(14);
    }

    for(int k = 0; k < nrecent && y + card_h < SH() - SDP(60); k++) {
        if(shell_job_find(recent_ids[k]) >= 0) continue;

        int ai = app_find(recent_ids[k]);
        const char *name = ai >= 0 ? apps[ai].name : recent_ids[k];
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        vq_fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        vq_fill(root, plate_x, plate_y, plate_sz, plate_sz,
                C(vq_tint(name)), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        if(ai >= 0)
            vq_app_icon(root, ai, plate_x + (plate_sz - isz) / 2,
                        plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));
        else
            vq_icon(root, ic, plate_x + (plate_sz - isz) / 2,
                    plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = vq_lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *sub = vq_lab(root, ai >= 0 ? apps[ai].id : recent_ids[k],
                                 SDP(12), P->ink3, VQE_TEXT_LEFT);
        vq_text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                   VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = vq_lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                   VQE_TEXT_CENTER);
        vqe_node_set_tap(x, vq_close_recent, (void *)(intptr_t)k);

        y += card_h + SDP(14);
    }

    vqe_node_t *hint = vq_lab(root, "Nhấn để chuyển ứng dụng · × để đóng",
                              SDP(12), P->ink3, VQE_TEXT_CENTER);
    vq_text_in(hint, 0, SH() - SDP(44), SW(), SDP(20), VQE_TEXT_CENTER);

    vq_toast(root);
    return root;
}


/* ---------- folder-widget drag reorder ---------- */


int vq_widget_dragging(void) { return wid_drag_pos >= 0; }

static int wid_folder_top(home_grid_t *g)
{
    int pre = (g->wid_weather != 0) + (g->wid_calendar != 0) +
              (g->wid_clock != 0);
    return g->first + pre * SDP(WID_H_DP + WID_CAP_DP);
}

int vq_widget_folder_slot_at(int x, int y)
{
    if(home_page != 0) return -1;
    home_grid_t g;
    home_grid(&g);
    if(!g.wid_folder_on || g.wid_folder_n <= 0) return -1;
    int wx = g.margin, ww = SW() - 2 * g.margin;
    if(x < wx || x >= wx + ww) return -1;
    int top = wid_folder_top(&g), wh = SDP(WID_H_DP);
    for(int j = 0; j < g.wid_folder_n; j++) {
        int y0 = top + j * SDP(WID_H_DP + WID_CAP_DP);
        if(y >= y0 && y < y0 + wh) return j;
    }
    return -1;
}

void vq_widget_drag_begin(int slot, int x, int y)
{
    (void)x;
    home_grid_t g;
    home_grid(&g);
    if(slot < 0 || slot >= g.wid_folder_n) return;
    wid_drag_n = g.wid_folder_n;
    for(int i = 0; i < wid_drag_n; i++)
        wid_drag_order[i] = g.wid_folders[i];
    wid_drag_pos = slot;
    wid_drag_y = y;
    wid_drag_off = y - (wid_folder_top(&g) +
                        slot * SDP(WID_H_DP + WID_CAP_DP));
    shell_vibrate(16);
    shell_dirty = 1;
}

void vq_widget_drag_move(int x, int y)
{
    (void)x;
    if(wid_drag_pos < 0) return;
    wid_drag_y = y;
    home_grid_t g;
    home_grid(&g);
    int wh = SDP(WID_H_DP), step = SDP(WID_H_DP + WID_CAP_DP);
    int top = wid_folder_top(&g);
    for(;;) {
        int center = y - wid_drag_off + wh / 2;
        if(wid_drag_pos > 0) {
            int prevc = top + (wid_drag_pos - 1) * step + wh / 2;
            if(center < prevc) {
                int t = wid_drag_order[wid_drag_pos];
                wid_drag_order[wid_drag_pos] = wid_drag_order[wid_drag_pos - 1];
                wid_drag_order[wid_drag_pos - 1] = t;
                wid_drag_pos--;
                continue;
            }
        }
        if(wid_drag_pos < wid_drag_n - 1) {
            int nextc = top + (wid_drag_pos + 1) * step + wh / 2;
            if(center > nextc) {
                int t = wid_drag_order[wid_drag_pos];
                wid_drag_order[wid_drag_pos] = wid_drag_order[wid_drag_pos + 1];
                wid_drag_order[wid_drag_pos + 1] = t;
                wid_drag_pos++;
                continue;
            }
        }
        break;
    }
    shell_dirty = 1;
}

void vq_widget_drag_end(int x, int y)
{
    (void)x; (void)y;
    if(wid_drag_pos < 0) return;
    vq_folder_widget_save_order(wid_drag_order, wid_drag_n);
    wid_drag_pos = -1;
    wid_drag_n = 0;
    shell_dirty = 1;
}

/* ---------- icon drag and drop ---------- */
void home_drag_begin(int ai, int x, int y)
{
    if(ai < 0 || ai >= napps) return;
    if(nv_read_int("/opt/state/home_locklayout", 0)) return;
    home_drag_ai = ai;
    home_drag_x = x;
    home_drag_y = y;
    shell_vibrate(16);
    shell_dirty = 1;
}

void home_drag_move(int x, int y)
{
    if(home_drag_ai < 0) return;
    home_drag_x = x;
    home_drag_y = y;
    shell_dirty = 1;
}

/* Cell index under a point, -1 outside the grid. */
static int home_cell_at(home_grid_t *g, int x, int y)
{
    int fy = hpage_first(g, home_page);
    if(x < g->margin || y < fy) return -1;
    int col = (x - g->margin) / (g->icon + g->gap);
    int row = (y - fy) / g->pitch;
    if(col < 0 || col >= g->cols ||
       row < 0 || row >= hpage_rows(g, home_page)) return -1;
    return hpage_start(g, home_page) + row * g->cols + col;
}

void home_drag_end(int x, int y)
{
    int ai = home_drag_ai;
    home_drag_ai = -1;
    shell_dirty = 1;
    if(ai < 0 || ai >= napps) return;

    home_grid_t g;
    home_grid(&g);
    int cell = home_cell_at(&g, x, y);
    if(cell < 0) return;
    home_items_build();
    int idx = cell;
    if(idx < home_nitems) {
        if(idx < folder_base) {
            int aj = item_ai[idx];
            if(aj != ai)
                vq_folder_create(ai, aj);
        } else {
            vq_folder_add(idx - folder_base, ai);
        }
        shell_dirty = 1;
        return;
    }
    /* Empty cell: move to the end of the ungrouped apps. */
    int target;
    if(folder_base > 0)
        target = item_ai[folder_base - 1];
    else
        return;
    if(target == ai) return;

    struct sapp moved = apps[ai];
    if(target > ai)
        memmove(&apps[ai], &apps[ai + 1], sizeof(apps[0]) * (size_t)(target - ai));
    else
        memmove(&apps[target + 1], &apps[target], sizeof(apps[0]) * (size_t)(ai - target));
    apps[target] = moved;

    FILE *f = fopen("/opt/state/home_order", "w");
    if(f) {
        for(int i = 0; i < napps; i++)
            fprintf(f, "%s\n", apps[i].id);
        fclose(f);
    }
    shell_scan_apps();
    home_bg_invalidate();
    shell_dirty = 1;
}

/* ---------- recents carousel ---------- */
int vq_rec_page;

struct rcard {
    const char *name;
    int ai;
    int job;
    int recent_k;
};

static int recents_collect(struct rcard *cards, int max)
{
    int nc = 0;
    for(int j = 0; j < shell_njobs && nc < max; j++) {
        int ai = app_find(shell_jobs[j].id);
        cards[nc].name = ai >= 0 ? apps[ai].name : shell_jobs[j].id;
        cards[nc].ai = ai;
        cards[nc].job = 1;
        cards[nc].recent_k = -1;
        nc++;
    }
    for(int k = 0; k < nrecent && nc < max; k++) {
        if(shell_job_find(recent_ids[k]) >= 0) continue;
        int ai = app_find(recent_ids[k]);
        cards[nc].name = ai >= 0 ? apps[ai].name : recent_ids[k];
        cards[nc].ai = ai;
        cards[nc].job = 0;
        cards[nc].recent_k = k;
        nc++;
    }
    return nc;
}

vqe_node_t *vq_build_recents(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall_dim(root, 170);

    /* title chip */
    const char *ttl = "?ng d?ng g?n d�y";
    int chipw = SDP(240), chiph = SDP(40);
    int chipx = SW() / 2 - chipw / 2;
    vq_fill(root, chipx, SDP(46), chipw, chiph, P->card, 220, chiph / 2);
    vq_icon(root, shell_icon_cp("apps"), chipx + SDP(14),
            SDP(46) + (chiph - SDP(18)) / 2, SDP(18), P->ink2);
    vqe_node_t *t = vq_lab(root, ttl, SDP(15), P->ink, VQE_TEXT_LEFT);
    vq_text_in(t, chipx + SDP(40), SDP(46), chipw - SDP(52), chiph, VQE_TEXT_LEFT);

    if(nv_read_int("/opt/state/recents_mem", 0)) {
        long total = 0, avail = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        char line[128];
        while(mf && fgets(line, sizeof(line), mf)) {
            if(!strncmp(line, "MemTotal:", 9)) total = atol(line + 9);
            else if(!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
        }
        if(mf) fclose(mf);
        if(total > 0) {
            char mem[80];
            snprintf(mem, sizeof(mem), "RAM tr?ng %d%% � %ld MB",
                     (int)(avail * 100 / total), avail / 1024);
            vqe_node_t *ml = vq_lab(root, mem, SDP(12), P->ink3, VQE_TEXT_CENTER);
            vq_text_in(ml, 0, SDP(92), SW(), SDP(20), VQE_TEXT_CENTER);
        }
    }

    struct rcard cards[16];
    int nc = recents_collect(cards, 16);
    if(vq_rec_page >= nc) vq_rec_page = nc > 0 ? nc - 1 : 0;
    if(vq_rec_page < 0) vq_rec_page = 0;

    if(nc == 0) {
        vqe_node_t *empty = vq_lab(root, "Chua c� ?ng d?ng n�o du?c m?",
                                   SDP(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2 - SDP(40), SW(), SDP(28), VQE_TEXT_CENTER);
    }

    int cw = SW() * 64 / 100, ch = SH() * 50 / 100;
    int stride = cw + SDP(16);
    int cy = SDP(150) + (SH() - SDP(150) - SDP(170)) / 2 - ch / 2;
    int cx0 = (SW() - cw) / 2;
    for(int i = 0; i < nc; i++) {
        int x = cx0 + (i - vq_rec_page) * stride;
        if(x + cw < -SDP(24) || x > SW() + SDP(24)) continue;
        int center = i == vq_rec_page;
        int opa = center ? 245 : 150;

        vq_fill(root, x, cy, cw, ch, P->card, opa, SDP(24));

        /* header: icon + name */
        int ps = SDP(30);
        if(cards[i].ai < 0 || !vq_app_has_icon(cards[i].ai))
            vq_app_plate(root, cards[i].ai, x + SDP(12), cy + SDP(10), ps);
        if(cards[i].ai >= 0)
            vq_app_icon(root, cards[i].ai, x + SDP(12), cy + SDP(10), ps, C(0xFFFFFF));
        else
            vq_icon(root, shell_icon_cp("apps"), x + SDP(12), cy + SDP(10), ps, C(0xFFFFFF));
        vqe_node_t *nm = vq_lab(root, cards[i].name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, x + SDP(50), cy + SDP(12), cw - SDP(66), SDP(28), VQE_TEXT_LEFT);

        /* body */
        int big = SDP(84);
        if(cards[i].ai >= 0)
            vq_app_icon(root, cards[i].ai, x + cw / 2 - big / 2,
                        cy + ch / 2 - big / 2 - SDP(10), big, P->ink);
        vqe_node_t *sub = vq_lab(root, cards[i].job ? "�ang ch?y" : "G?n d�y",
                                 SDP(12), cards[i].job ? P->good : P->ink3,
                                 VQE_TEXT_CENTER);
        vq_text_in(sub, x, cy + ch - SDP(42), cw, SDP(20), VQE_TEXT_CENTER);

        /* open */
        if(cards[i].ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, x, cy, cw - SDP(48), ch);
            hit->style.radius = SDP(24);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)cards[i].ai);
        }
        /* close */
        vqe_node_t *xb = vq_lab(root, "�", SDP(20), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(xb, x + cw - SDP(44), cy + SDP(4), SDP(40), SDP(40), VQE_TEXT_CENTER);
        if(cards[i].job)
            vqe_node_set_tap(xb, vq_close_job, (void *)(intptr_t)cards[i].ai);
        else
            vqe_node_set_tap(xb, vq_close_recent, (void *)(intptr_t)cards[i].recent_k);
    }

    /* close all */
    int bx = SW() / 2, by = SH() - SDP(120);
    vq_fill(root, bx - SDP(30), by - SDP(30), SDP(60), SDP(60), P->card, 220, SDP(30));
    vqe_node_t *xall = vq_lab(root, "�", SDP(30), P->ink, VQE_TEXT_CENTER);
    vq_text_in(xall, bx - SDP(30), by - SDP(30), SDP(60), SDP(60), VQE_TEXT_CENTER);
    vqe_node_set_tap(xall, vq_action, (void *)(intptr_t)A_CLEAR_ALL);
    vqe_node_t *cl = vq_lab(root, "��ng t?t c?", SDP(13), P->ink2, VQE_TEXT_CENTER);
    vq_text_in(cl, 0, by + SDP(36), SW(), SDP(22), VQE_TEXT_CENTER);
    vqe_node_set_tap(cl, vq_action, (void *)(intptr_t)A_CLEAR_ALL);

    vq_toast(root);
    return root;
}

/* Cycle the home wallpaper through /opt/wallpapers/*.jpg (empty = default). */
void vq_wall_cycle(void)
{
    char cand[16][256];
    int n = 0;
    snprintf(cand[n++], 256, "%s", "");
    DIR *d = opendir("/opt/wallpapers");
    if(d) {
        struct dirent *de;
        while(n < 16 && (de = readdir(d))) {
            const char *dot = strrchr(de->d_name, '.');
            if(!dot || strcasecmp(dot, ".jpg")) continue;
            snprintf(cand[n++], 256, "/opt/wallpapers/%s", de->d_name);
        }
        closedir(d);
    }
    if(n < 2) {
        shell_toast("Chưa có ảnh nền khác trong /opt/wallpapers");
        return;
    }
    static int idx;
    idx = (idx + 1) % n;
    if(idx == 0) {
        unlink("/opt/state/wallpaper.jpg");
    } else {
        FILE *in = fopen(cand[idx], "rb");
        FILE *out = fopen("/opt/state/wallpaper.jpg", "wb");
        if(in && out) {
            char b[4096];
            size_t r;
            while((r = fread(b, 1, sizeof(b), in)) > 0)
                fwrite(b, 1, r, out);
        }
        if(in) fclose(in);
        if(out) fclose(out);
    }
    shell_wallpaper_reload();
    shell_toast(idx ? "Đã đổi hình nền" : "Hình nền mặc định");
    shell_dirty = 1;
}
