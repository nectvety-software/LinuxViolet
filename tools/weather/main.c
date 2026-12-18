/* nova-weather - weather app for NovaLinux.
 *
 * Shows the data /usr/bin/weather-sync writes to /opt/state/weather
 * (current conditions, next hours, 7-day forecast). The city list carries
 * the presets from the reference app; picking a city rewrites
 * /opt/state/weather_loc and re-runs the sync against Open-Meteo, so every
 * value on screen is real fetched data - nothing is hard-coded.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"

#define WEATHER_PATH "/opt/state/weather"
#define LOC_PATH "/opt/state/weather_loc"
#define TS_PATH "/opt/state/weather_ts"

static int ui_u, margin, sbh;
static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------- data ---------- */
enum { IC_SUN, IC_CLOUDY, IC_CLOUD };
static int icon_kind(const char *s)
{
    if(!strcmp(s, "sun")) return IC_SUN;
    if(!strcmp(s, "cloudy")) return IC_CLOUDY;
    return IC_CLOUD;
}
static int code_kind(int code)
{
    if(code == 0) return IC_SUN;
    if(code == 1 || code == 2) return IC_CLOUDY;
    return IC_CLOUD;
}

struct hour { char label[16]; int icon, temp; };
struct day { char date[16]; int code, lo, hi; };

static char w_city[48], w_cond[64], w_icon[16];
static int w_temp, w_hi, w_lo, w_hum, w_wind, w_has_temp, w_has_hum, w_has_wind;
static struct hour w_hours[5];
static int w_nhours;
static struct day w_days[7];
static int w_ndays;
static char want_city[48];

static void weather_load(void)
{
    w_city[0] = w_cond[0] = 0;
    snprintf(w_icon, sizeof(w_icon), "cloud");
    w_temp = w_hi = w_lo = w_hum = w_wind = 0;
    w_has_temp = w_has_hum = w_has_wind = 0;
    w_nhours = w_ndays = 0;
    FILE *f = fopen(WEATHER_PATH, "r");
    if(!f) return;
    char line[256];
    while(fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if(!eq) {
            if(!w_cond[0]) snprintf(w_cond, sizeof(w_cond), "%s", line);
            continue;
        }
        *eq = 0;
        const char *v = eq + 1;
        if(!strcmp(line, "CITY")) snprintf(w_city, sizeof(w_city), "%s", v);
        else if(!strcmp(line, "COND")) snprintf(w_cond, sizeof(w_cond), "%s", v);
        else if(!strcmp(line, "ICON")) snprintf(w_icon, sizeof(w_icon), "%s", v);
        else if(!strcmp(line, "TEMP")) { w_temp = atoi(v); w_has_temp = 1; }
        else if(!strcmp(line, "HI")) w_hi = atoi(v);
        else if(!strcmp(line, "LO")) w_lo = atoi(v);
        else if(!strcmp(line, "HUM")) { w_hum = atoi(v); w_has_hum = 1; }
        else if(!strcmp(line, "WIND")) { w_wind = atoi(v); w_has_wind = 1; }
        else if(!strcmp(line, "HOUR") && w_nhours < 5) {
            char *p1 = strchr(v, '|'), *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
            if(!p1 || !p2) continue;
            *p1 = *p2 = 0;
            snprintf(w_hours[w_nhours].label, sizeof(w_hours[0].label), "%s", v);
            w_hours[w_nhours].icon = icon_kind(p1 + 1);
            w_hours[w_nhours].temp = atoi(p2 + 1);
            w_nhours++;
        } else if(!strcmp(line, "DAY") && w_ndays < 7) {
            char *p1 = strchr(v, '|'), *p2 = p1 ? strchr(p1 + 1, '|') : NULL,
                 *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
            if(!p1 || !p2 || !p3) continue;
            *p1 = *p2 = *p3 = 0;
            snprintf(w_days[w_ndays].date, sizeof(w_days[0].date), "%s", v);
            w_days[w_ndays].code = atoi(p1 + 1);
            w_days[w_ndays].lo = atoi(p2 + 1);
            w_days[w_ndays].hi = atoi(p3 + 1);
            w_ndays++;
        }
    }
    fclose(f);
}

struct city { const char *name; const char *loc; };
static const struct city CITIES[] = {
    { "Hà Nội",        "21.0285,106.8542,Hà Nội" },
    { "Hồ Chí Minh",   "10.8231,106.6297,Hồ Chí Minh" },
    { "Đà Nẵng",       "16.0471,108.2068,Đà Nẵng" },
    { "Cần Thơ",       "10.0341,105.7874,Cần Thơ" },
};
#define NCITIES ((int)(sizeof(CITIES) / sizeof(CITIES[0])))

/* The row for the location the weather file currently describes. */
static int current_city_idx(void)
{
    for(int i = 0; i < NCITIES; i++)
        if(!strcmp(w_city, CITIES[i].name)) return i;
    return -1;
}

/* ---------- drawing helpers ---------- */
static int vtext(int band_y, int band_h, int s)
{
    return band_y + (band_h - 16 * s) / 2;
}
static void text_left(int x, int band_y, int band_h, int s, uint32_t rgb, const char *t)
{
    nv_text(x, vtext(band_y, band_h, s), s, rgb, t);
}
static void text_center(int cx, int band_y, int band_h, int s, uint32_t rgb, const char *t)
{
    nv_text(cx - nv_textw(s, t) / 2, vtext(band_y, band_h, s), s, rgb, t);
}
static void text_right(int xr, int band_y, int band_h, int s, uint32_t rgb, const char *t)
{
    nv_text(xr - nv_textw(s, t), vtext(band_y, band_h, s), s, rgb, t);
}
static void trunc_to(char *buf, int bufsz, int s, int maxw, const char *src)
{
    snprintf(buf, bufsz, "%s", src);
    while(buf[0] && nv_textw(s, buf) > maxw) {
        int n = (int)strlen(buf);
        while(n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) n--;
        if(n > 0) n--;
        buf[n] = 0;
        if(n <= 3) break;
    }
    int n = (int)strlen(buf);
    if((int)strlen(src) > n) {
        while(n > 0 && nv_textw(s, buf) + nv_textw(s, "...") > maxw) {
            n--;
            while(n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) n--;
            buf[n] = 0;
        }
        strcat(buf, "...");
    }
}
static void disc(int cx, int cy, int r, uint32_t rgb)
{
    nv_rrect(cx - r, cy - r, 2 * r, 2 * r, r, rgb);
}
static void line_px(int x0, int y0, int x1, int y1, uint32_t rgb)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for(;;) {
        nv_fill(x0, y0, dp(2) > 2 ? dp(2) : 2, dp(2) > 2 ? dp(2) : 2, rgb);
        if(x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if(e2 >= dy) { err += dy; x0 += sx; }
        if(e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void weather_glyph(int kind, int cx, int cy, int size, uint32_t rgb)
{
    int r = size / 2;
    if(kind == IC_SUN) {
        disc(cx, cy, size * 28 / 100, rgb);
        for(int i = 0; i < 8; i++) {
            double a = i * M_PI / 4.0;
            int x0 = cx + (int)((r * 0.72) * cos(a));
            int y0 = cy + (int)((r * 0.72) * sin(a));
            int x1 = cx + (int)(r * 0.98 * cos(a));
            int y1 = cy + (int)(r * 0.98 * sin(a));
            line_px(x0, y0, x1, y1, rgb);
        }
    } else {
        int cw = size * 72 / 100, chh = size * 34 / 100;
        nv_rrect(cx - cw / 2, cy + size * 6 / 100, cw, chh, chh / 2, rgb);
        disc(cx - cw / 6, cy - size * 2 / 100, size * 22 / 100, rgb);
        disc(cx + cw / 5, cy - size * 8 / 100, size * 28 / 100, rgb);
        if(kind == IC_CLOUD) {
            for(int i = -1; i <= 1; i++) {
                int lx = cx + i * size * 22 / 100;
                int ly = cy + size * 30 / 100;
                line_px(lx, ly, lx - size * 8 / 100, ly + size * 18 / 100, rgb);
            }
        }
    }
}

static void draw_status(void)
{
    struct nv_status_info si;
    nv_status_collect(&si);
    nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static char toast_msg[128];
static long long toast_until;
static void toast(const char *fmt, ...)
{
    /* no varargs include juggling in this app: fixed messages only */
    snprintf(toast_msg, sizeof(toast_msg), "%s", fmt);
    toast_until = now_ms() + 2500;
}
static void draw_toast(void)
{
    if(!toast_until || now_ms() >= toast_until) return;
    int h = dp(48);
    int y = H() - h - dp(24);
    int w = W() - 2 * margin;
    char t[160];
    trunc_to(t, sizeof(t), 2, w - dp(24), toast_msg);
    nv_rrect(margin, y, w, h, dp(12), NV_PANEL2);
    nv_text_center(vtext(y, h, 2), 2, NV_TEXT, t);
}

enum { SCR_LIST, SCR_DETAIL };
static int scr = SCR_LIST;
static int running = 1;
static long long last_load_ms;
static int detail_scroll;
static int detail_content_h;

static void run_sync(void)
{
    int rc = system("sh /usr/bin/weather-sync --force >/tmp/weather.log 2>&1 &");
    (void)rc;
}

static void draw_list(void)
{
    nv_fill(0, 0, W(), H(), NV_BG);
    draw_status();
    text_left(margin, sbh + dp(6), dp(48), 4, NV_TEXT, "Thời tiết");

    int ly = sbh + dp(72);
    int rh = dp(92);
    int cur = current_city_idx();
    if(!w_city[0]) {
        text_left(margin, ly, dp(26), 2, NV_FAINT, "Chưa có dữ liệu — chọn thành phố để cập nhật");
    }
    for(int i = 0; i < NCITIES; i++) {
        int ry = ly + i * (rh + dp(12));
        nv_rrect(margin, ry, W() - 2 * margin, rh, dp(20), NV_PANEL);
        int is_cur = (i == cur);
        text_left(margin + dp(18), ry + dp(10), dp(34), 4, NV_TEXT, CITIES[i].name);
        if(is_cur && w_has_temp) {
            char tb[16];
            snprintf(tb, sizeof(tb), "%d°", w_temp);
            text_right(W() - margin - dp(18), ry + dp(16), dp(44), 6, NV_TEXT, tb);
            text_left(margin + dp(18), ry + dp(48), dp(20), 2, NV_DIM,
                      w_cond[0] ? w_cond : "—");
            char hl[48];
            snprintf(hl, sizeof(hl), "C:%d°  T:%d°", w_hi, w_lo);
            text_right(W() - margin - dp(18), ry + dp(56), dp(20), 2, NV_DIM, hl);
        } else {
            char sub[64];
            snprintf(sub, sizeof(sub), "%s", is_cur ? "Vị trí hiện tại" : "Chạm để xem dự báo");
            text_left(margin + dp(18), ry + dp(46), dp(20), 2, NV_DIM, sub);
            text_right(W() - margin - dp(18), ry + dp(28), dp(28), 3, NV_FAINT, "›");
        }
    }
    int by = ly + NCITIES * (rh + dp(12)) + dp(16);
    nv_rrect(margin, by, W() - 2 * margin, dp(48), dp(24), NV_PANEL2);
    text_center(W() / 2, by, dp(48), 3, NV_TEXT, "Làm mới dữ liệu");
    draw_toast();
}

static int weekday_of(int y, int m, int d)
{
    static const int t[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    if(m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m-1] + d) % 7;
}
static const char *WD_FULL[] = { "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
                                 "Thứ năm", "Thứ sáu", "Thứ bảy" };
static const char *WD_SHORT[] = { "CN", "T2", "T3", "T4", "T5", "T6", "T7" };

static void draw_detail(void)
{
    nv_fill(0, 0, W(), H(), NV_BG);
    draw_status();
    int waiting = want_city[0] && strcmp(w_city, want_city);
    int cy = sbh + dp(64) - detail_scroll;
    int cw = W() - 2 * margin;
    nv_rrect(margin, cy, cw, dp(196), dp(24), NV_PANEL);
    if(waiting) {
        text_center(W() / 2, cy + dp(60), dp(30), 3, NV_TEXT, "Đang cập nhật…");
        text_center(W() / 2, cy + dp(100), dp(24), 2, NV_DIM, want_city);
    } else if(!w_has_temp) {
        text_center(W() / 2, cy + dp(50), dp(30), 3, NV_TEXT, "Chưa có dữ liệu");
        text_center(W() / 2, cy + dp(90), dp(24), 2, NV_DIM,
                    "Kiểm tra Wi-Fi rồi nhấn Làm mới");
    } else {
        const char *city = w_city[0] ? w_city : "—";
        text_left(margin + dp(18), cy + dp(10), dp(26), 2, NV_DIM, city);
        char tb[16];
        snprintf(tb, sizeof(tb), "%d°", w_temp);
        text_left(margin + dp(16), cy + dp(36), dp(96), 8, NV_TEXT, tb);
        if(w_cond[0])
            text_left(margin + dp(18), cy + dp(140), dp(28), 3, NV_TEXT, w_cond);
        char hl[64];
        snprintf(hl, sizeof(hl), "C:%d°  T:%d°", w_hi, w_lo);
        text_right(W() - margin - dp(18), cy + dp(140), dp(28), 2, NV_DIM, hl);
        weather_glyph(icon_kind(w_icon), W() - margin - dp(48), cy + dp(64), dp(52), NV_ACCENT);
        char meta[128] = "";
        if(w_has_hum) snprintf(meta, sizeof(meta), "Độ ẩm %d%%", w_hum);
        if(w_has_wind) {
            char wbuf[48];
            snprintf(wbuf, sizeof(wbuf), "%sGió %d km/h", meta[0] ? "  ·  " : "", w_wind);
            strncat(meta, wbuf, sizeof(meta) - strlen(meta) - 1);
        }
        long ts = 0;
        FILE *tf = fopen(TS_PATH, "r");
        if(tf) { if(fscanf(tf, "%ld", &ts) != 1) ts = 0; fclose(tf); }
        if(ts > 0) {
            char ubuf[48];
            time_t tt = (time_t)ts;
            struct tm tmv;
            localtime_r(&tt, &tmv);
            snprintf(ubuf, sizeof(ubuf), "%sLúc %02d:%02d", meta[0] ? "  ·  " : "",
                     tmv.tm_hour, tmv.tm_min);
            strncat(meta, ubuf, sizeof(meta) - strlen(meta) - 1);
        }
        if(meta[0])
            text_left(margin + dp(18), cy + dp(170), dp(22), 2, NV_FAINT, meta);
    }

    int py = cy + dp(196) + dp(16);
    if(w_nhours > 0 && !waiting) {
        text_left(margin, py, dp(26), 3, NV_TEXT, "Dự báo theo giờ");
        py += dp(34);
        int rh = dp(52);
        nv_rrect(margin, py, cw, w_nhours * rh + dp(8), dp(16), NV_PANEL);
        for(int i = 0; i < w_nhours; i++) {
            int ry = py + dp(4) + i * rh;
            text_left(margin + dp(16), ry, rh - dp(6), 2, NV_TEXT, w_hours[i].label);
            weather_glyph(w_hours[i].icon, margin + dp(150), ry + (rh - dp(6)) / 2,
                          dp(26), NV_DIM);
            char tb[12];
            snprintf(tb, sizeof(tb), "%d°", w_hours[i].temp);
            text_right(W() - margin - dp(16), ry, rh - dp(6), 2, NV_TEXT, tb);
        }
        py += w_nhours * rh + dp(8) + dp(16);
    }

    if(w_ndays > 0 && !waiting) {
        int week_lo = w_days[0].lo, week_hi = w_days[0].hi;
        for(int i = 0; i < w_ndays; i++) {
            if(w_days[i].lo < week_lo) week_lo = w_days[i].lo;
            if(w_days[i].hi > week_hi) week_hi = w_days[i].hi;
        }
        if(week_hi <= week_lo) week_hi = week_lo + 1;
        text_left(margin, py, dp(26), 3, NV_TEXT, "Dự báo 7 ngày");
        py += dp(34);
        int rh = dp(52);
        nv_rrect(margin, py, cw, w_ndays * rh + dp(8), dp(16), NV_PANEL);
        for(int i = 0; i < w_ndays; i++) {
            int ry = py + dp(4) + i * rh;
            int y = 2000, m = 1, d = 1;
            sscanf(w_days[i].date, "%d-%d-%d", &y, &m, &d);
            char when[40];
            snprintf(when, sizeof(when), "%s %d/%d", WD_SHORT[weekday_of(y, m, d)],
                     d, m);
            text_left(margin + dp(16), ry, rh - dp(6), 2, NV_TEXT, when);
            weather_glyph(code_kind(w_days[i].code), margin + dp(150),
                          ry + (rh - dp(6)) / 2, dp(26), NV_DIM);
            char lb[12];
            snprintf(lb, sizeof(lb), "%d°", w_days[i].lo);
            text_left(margin + dp(190), ry, rh - dp(6), 2, NV_DIM, lb);
            int bar_x = margin + dp(238), bar_w = cw - dp(238) - dp(120);
            int bx = bar_x + (w_days[i].lo - week_lo) * bar_w / (week_hi - week_lo);
            int bw = (w_days[i].hi - w_days[i].lo) * bar_w / (week_hi - week_lo);
            if(bw < dp(6)) bw = dp(6);
            nv_rrect(bar_x, ry + (rh - dp(6)) / 2 - dp(4), bar_w, dp(8), dp(4), NV_PANEL2);
            nv_rrect(bx, ry + (rh - dp(6)) / 2 - dp(4), bw, dp(8), dp(4), NV_ACCENT);
            char hb[12];
            snprintf(hb, sizeof(hb), "%d°", w_days[i].hi);
            text_right(W() - margin - dp(16), ry, rh - dp(6), 2, NV_TEXT, hb);
        }
        py += w_ndays * rh + dp(8);
    }
    detail_content_h = py - (sbh + dp(64)) + dp(8);
    /* fixed chrome drawn last so it stays on top while content scrolls */
    int btn = dp(40);
    nv_rrect(margin, sbh + dp(8), btn, btn, btn / 2, NV_PANEL2);
    text_center(margin + btn / 2, sbh + dp(8), btn, 3, NV_TEXT, "‹");
    int rx = W() - margin - dp(104);
    nv_rrect(rx, sbh + dp(8), dp(104), btn, btn / 2, NV_PANEL2);
    text_center(rx + dp(52), sbh + dp(8), btn, 3, NV_TEXT, "Làm mới");
    draw_toast();
}

static void draw(void)
{
    if(scr == SCR_LIST) draw_list();
    else draw_detail();
    nv_present();
}

static void pick_city(int i)
{
    FILE *f = fopen(LOC_PATH, "w");
    if(f) { fprintf(f, "%s\n", CITIES[i].loc); fclose(f); }
    snprintf(want_city, sizeof(want_city), "%s", CITIES[i].name);
    scr = SCR_DETAIL;
    run_sync();
    last_load_ms = now_ms();
}

static void tap_list(int x, int y)
{
    int ly = sbh + dp(72);
    int rh = dp(92);
    for(int i = 0; i < NCITIES; i++) {
        int ry = ly + i * (rh + dp(12));
        if(x >= margin && x < W() - margin && y >= ry && y < ry + rh) {
            pick_city(i);
            return;
        }
    }
    int by = ly + NCITIES * (rh + dp(12)) + dp(16);
    if(y >= by && y < by + dp(48) && x >= margin && x < W() - margin) {
        run_sync();
        toast("Đang cập nhật thời tiết…");
        last_load_ms = now_ms();
    }
}

static void tap_detail(int x, int y)
{
    int btn = dp(40);
    if(x >= margin && x < margin + btn && y >= sbh + dp(8) && y < sbh + dp(8) + btn) {
        want_city[0] = 0;
        scr = SCR_LIST;
        return;
    }
    int rx = W() - margin - dp(104);
    if(x >= rx && x < rx + dp(104) && y >= sbh + dp(8) && y < sbh + dp(8) + btn) {
        run_sync();
        toast("Đang cập nhật thời tiết…");
        last_load_ms = now_ms();
    }
}

static void tap(int x, int y)
{
    if(scr == SCR_LIST) tap_list(x, y);
    else tap_detail(x, y);
}

static void suspend_app(const char *dest)
{
    if(!strcmp(dest, "control"))
        nv_save_backdrop();
    FILE *f = fopen("/opt/state/after_app", "w");
    if(f) { fprintf(f, "%s\n", dest); fclose(f); }
    sync();
    nv_ui_release();
    raise(SIGSTOP);
    for(int i = 0; i < 60; i++) {
        if(nv_ui_init() == 0) break;
        usleep(100 * 1000);
        if(i == 59) _exit(1);
    }
    ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
    if(ui_u < 1) ui_u = 1;
    margin = dp(16);
    sbh = nv_status_height();
    if(sbh < dp(20)) sbh = dp(24);
    nv_drain_input();
    draw();
}

static void gesture(int kind)
{
    switch(kind) {
    case NV_GESTURE_NOTIF:
        suspend_app("control");
        break;
    case NV_GESTURE_HOME:
        suspend_app("home");
        break;
    case NV_GESTURE_RECENTS:
        suspend_app("recents");
        break;
    case NV_GESTURE_BACK:
        if(scr == SCR_DETAIL) { scr = SCR_LIST; want_city[0] = 0; }
        else running = 0;
        break;
    default:
        break;
    }
}

/* ---------- debug channel (same shape as nova-files/calendar) ---------- */
#define DBG_DIR "/opt/state/debug"
static void debug_frame(void)
{
    if(access(DBG_DIR "/want_frame", F_OK) != 0)
        return;
    unlink(DBG_DIR "/want_frame");
    const struct nv_fb *f = nv_fb();
    FILE *fp = fopen(DBG_DIR "/frame.ppm", "wb");
    if(!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	/* After a page flip fb.mem is the next back buffer; the frame on
	 * the panel is fb.mem2 (double-buffered DRM). Read the displayed one. */
	const uint8_t *base = (f->dbl && f->mem2) ? f->mem2 : f->mem;
    for(int y = 0; y < f->h; y++) {
        if(f->rgb565) {
            const uint16_t *row = (const uint16_t *)(base + (size_t)y * f->stride);
            for(int x = 0; x < f->w; x++) {
                uint16_t v = row[x];
                unsigned char p[3] = {
                    (unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
                    (unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
                    (unsigned char)((v & 0x1f) * 255 / 31) };
                fwrite(p, 1, 3, fp);
            }
        } else {
            const uint32_t *row = (const uint32_t *)(base + (size_t)y * (size_t)f->stride);
            for(int x = 0; x < f->w; x++) {
                uint32_t v = row[x];
                unsigned char p[3] = {
                    (unsigned char)(v >> 16),
                    (unsigned char)(v >> 8),
                    (unsigned char)v };
                fwrite(p, 1, 3, fp);
            }
        }
    }
    fclose(fp);
}
static void debug_cmd(void)
{
    FILE *f = fopen(DBG_DIR "/appcmd", "r");
    if(!f) return;
    char buf[128];
    if(fgets(buf, sizeof(buf), f)) {
        char *nl = strchr(buf, '\n');
        if(nl) *nl = 0;
        fclose(f);
        unlink(DBG_DIR "/appcmd");
        int x, y;
        int dy = 0;
        if(sscanf(buf, "tap %d %d", &x, &y) == 2) {
            tap(x, y);
            draw();
        } else if(sscanf(buf, "scroll %d", &dy) == 1) {
            if(scr == SCR_DETAIL) {
                int maxs = detail_content_h - (H() - sbh - dp(64) - dp(16));
                if(maxs < 0) maxs = 0;
                detail_scroll += dy;
                if(detail_scroll < 0) detail_scroll = 0;
                if(detail_scroll > maxs) detail_scroll = maxs;
                draw();
            }
        } else if(!strcmp(buf, "quit")) {
            running = 0;
        }
        return;
    }
    fclose(f);
}

int main(void)
{
    if(nv_ui_init() < 0)
        return 1;
    ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
    if(ui_u < 1) ui_u = 1;
    margin = dp(16);
    sbh = nv_status_height();
    if(sbh < dp(20)) sbh = dp(24);
    nv_splash_draw("Thời tiết", "Đang tải dữ liệu...", 0, 20);

    weather_load();
    last_load_ms = now_ms();
    draw();
    int drag_last = -1;
    while(running) {
        int x = 0, y = 0;
        int ev = nv_poll(&x, &y);
        if(ev == NV_EV_TAP) {
            drag_last = -1;
            tap(x, y);
            if(running) draw();
        } else if(ev == NV_EV_DRAG) {
            if(scr == SCR_DETAIL && drag_last >= 0) {
                int maxs = detail_content_h - (H() - sbh - dp(64) - dp(16));
                if(maxs < 0) maxs = 0;
                detail_scroll -= (y - drag_last);
                if(detail_scroll < 0) detail_scroll = 0;
                if(detail_scroll > maxs) detail_scroll = maxs;
                draw();
            }
            drag_last = y;
        } else if(ev == NV_EV_DROP) {
            drag_last = -1;
        } else if(ev == NV_EV_GESTURE) {
            gesture(nv_gesture_kind());
            if(running) draw();
        } else if(ev == NV_EV_KEY && x == 116) {
            running = 0;
        } else if(toast_until && now_ms() >= toast_until) {
            toast_until = 0;
            draw();
        } else {
            nv_wait(100);
            debug_cmd();
            debug_frame();
            /* a background sync may land while the detail page waits */
            if(now_ms() - last_load_ms >= 2000) {
                char before[48];
                snprintf(before, sizeof(before), "%s", w_city);
                weather_load();
                last_load_ms = now_ms();
                if(strcmp(before, w_city) || scr == SCR_DETAIL)
                    draw();
            }
        }
    }
    return 0;
}
