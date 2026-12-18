/* nova-calendar - calendar app for NovaLinux.
 *
 * Month view with solar dates, Vietnamese lunar dates under each day
 * (astronomical rules for GMT+7, Meeus algorithms), today highlighted and
 * per-day events stored in /opt/state/calendar/events
 * ("YYYY-MM-DD HH:MM|title" per line). Adding an event goes through the
 * shared OS keyboard (nova-kb) - this app draws no keyboard of its own.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"

#define EVENTS_MAX 512
#define EVENTS_PATH "/opt/state/calendar/events"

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

/* ---------- lunar calendar (Meeus, GMT+7) ---------- */
#define JD1900 2415021.076998695
#define NEWMOON_CYCLE 29.530588853
#define VN_TZ 7

static int jd_from_date(int dd, int mm, int yy)
{
    int a = (14 - mm) / 12, y = yy + 4800 - a, m = mm + 12 * a - 3;
    return dd + (153 * m + 2) / 5 + 365 * y + y / 4 - y / 100 + y / 400 - 32045;
}

static double new_moon(int k)
{
    double T = k / 1236.85, t2 = T * T, t3 = t2 * T, dr = M_PI / 180.0;
    double jd = 2415020.75933 + 29.53058868 * k + 0.0001178 * t2 - 0.000000155 * t3;
    jd += 0.00033 * sin((166.56 + 132.87 * T - 0.009173 * t2) * dr);
    double M = 359.2242 + 29.10535608 * k - 0.0000333 * t2 - 0.00000347 * t3;
    double mpr = 306.0253 + 385.81691806 * k + 0.0107306 * t2 + 0.00001236 * t3;
    double F = 21.2964 + 390.67050646 * k - 0.0016528 * t2 - 0.00000239 * t3;
    double c1 = (0.1734 - 0.000393 * T) * sin(M * dr) + 0.0021 * sin(2 * dr * M);
    c1 = c1 - 0.4068 * sin(mpr * dr) + 0.0161 * sin(dr * 2 * mpr);
    c1 = c1 - 0.0004 * sin(dr * 3 * mpr);
    c1 = c1 + 0.0104 * sin(dr * 2 * F) - 0.0051 * sin(dr * (M + mpr));
    c1 = c1 - 0.0074 * sin(dr * (M - mpr)) + 0.0004 * sin(dr * (2 * F + M));
    c1 = c1 - 0.0004 * sin(dr * (2 * F - M)) - 0.0006 * sin(dr * (2 * F + mpr));
    c1 = c1 + 0.0010 * sin(dr * (2 * F - mpr)) + 0.0005 * sin(dr * (2 * mpr + M));
    double delta = (T < -11)
        ? 0.001 + 0.000839 * T + 0.0002261 * t2 - 0.00000845 * t3 - 0.000000081 * T * t3
        : -0.000278 + 0.000265 * T + 0.000262 * t2;
    return jd + c1 - delta;
}

static double sun_longitude(double jdn)
{
    double T = (jdn - 2451545.0) / 36525.0, t2 = T * T, dr = M_PI / 180.0;
    double M = 357.52910 + 35999.05030 * T - 0.0001559 * t2 - 0.00000048 * T * t2;
    double l0 = 280.46645 + 36000.76983 * T + 0.0003032 * t2;
    double dl = (1.914600 - 0.004817 * T - 0.000014 * t2) * sin(dr * M);
    dl += (0.019993 - 0.000101 * T) * sin(dr * 2 * M) + 0.000290 * sin(dr * 3 * M);
    double L = (l0 + dl) * dr;
    return L - 2 * M_PI * floor(L / (2 * M_PI));
}

static int sun_sector(int day_number)
{
    return (int)floor(sun_longitude(day_number - 0.5 - VN_TZ / 24.0) / M_PI * 6);
}
static int new_moon_day(int k)
{
    return (int)floor(new_moon(k) + 0.5 + VN_TZ / 24.0);
}
static int lunar_month11(int yy)
{
    double off = jd_from_date(31, 12, yy) - 2415021;
    int k = (int)floor(off / NEWMOON_CYCLE);
    int nm = new_moon_day(k);
    if(sun_sector(nm) >= 9)
        nm = new_moon_day(k - 1);
    return nm;
}
static int leap_month_offset(int a11)
{
    int k = (int)floor((a11 - JD1900) / NEWMOON_CYCLE + 0.5);
    int last = 0, i = 1;
    int arc = sun_sector(new_moon_day(k + i));
    do {
        last = arc;
        i++;
        arc = sun_sector(new_moon_day(k + i));
    } while(arc != last && i < 14);
    return i - 1;
}

/* out = {lunar day, lunar month, lunar year, leap flag} */
static void solar_to_lunar(int dd, int mm, int yy, int out[4])
{
    int day_number = jd_from_date(dd, mm, yy);
    int k = (int)((day_number - JD1900) / NEWMOON_CYCLE);
    int month_start = new_moon_day(k + 1);
    if(month_start > day_number)
        month_start = new_moon_day(k);
    int a11 = lunar_month11(yy), b11 = a11, lunar_year;
    if(a11 >= month_start) {
        lunar_year = yy;
        a11 = lunar_month11(yy - 1);
    } else {
        lunar_year = yy + 1;
        b11 = lunar_month11(yy + 1);
    }
    int lunar_day = day_number - month_start + 1;
    int diff = (month_start - a11) / 29;
    int lunar_leap = 0;
    int lunar_month = diff + 11;
    if(b11 - a11 > 365) {
        int leap_diff = leap_month_offset(a11);
        if(diff >= leap_diff) {
            lunar_month = diff + 10;
            if(diff == leap_diff)
                lunar_leap = 1;
        }
    }
    if(lunar_month > 12)
        lunar_month -= 12;
    if(lunar_month >= 11 && diff < 4)
        lunar_year -= 1;
    out[0] = lunar_day; out[1] = lunar_month; out[2] = lunar_year; out[3] = lunar_leap;
}

static const char *CAN[] = { "Giáp", "Ất", "Bính", "Đinh", "Mậu",
                             "Kỷ", "Canh", "Tân", "Nhâm", "Quý" };
static const char *CHI[] = { "Tý", "Sửu", "Dần", "Mão", "Thìn", "Tỵ",
                             "Ngọ", "Mùi", "Thân", "Dậu", "Tuất", "Hợi" };
static void lunar_year_name(int ly, char *buf, int n)
{
    int c = ((ly + 6) % 10 + 10) % 10, z = ((ly + 8) % 12 + 12) % 12;
    snprintf(buf, n, "năm %s %s", CAN[c], CHI[z]);
}

/* ---------- state ---------- */
enum { SCR_MONTH, SCR_DAY, SCR_ADD_TITLE, SCR_ADD_TIME };
static int scr = SCR_MONTH;
static int running = 1;

static int view_y, view_m;          /* month being shown */
static int today_y, today_m, today_d;
static int sel_y, sel_m, sel_d;     /* selected solar date */

struct event { int y, m, d; char time[8]; char title[96]; };
static struct event events[EVENTS_MAX];
static int nevents;
static int armed_ev = -1;           /* event index armed for deletion */

static char kb_buf[128];
static int kb_len, kb_shift, kb_page, kb_vi;
static struct kb_telex tl;
static char time_buf[8];            /* HHMM while adding */
static int time_len;

static char toast_msg[128];
static long long toast_until;
static void toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast_msg, sizeof(toast_msg), fmt, ap);
    va_end(ap);
    toast_until = now_ms() + 2500;
}

static int days_in_month(int y, int m)
{
    static const int d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if(m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}
static int weekday_of(int y, int m, int d)
{
    /* Sakamoto, 0 = Sunday */
    static const int t[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    if(m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m-1] + d) % 7;
}
static const char *WD_FULL[] = { "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
                                 "Thứ năm", "Thứ sáu", "Thứ bảy" };

static void events_load(void)
{
    nevents = 0;
    FILE *f = fopen(EVENTS_PATH, "r");
    if(!f) return;
    char line[256];
    while(fgets(line, sizeof(line), f) && nevents < EVENTS_MAX) {
        int y, m, d;
        char tm[8] = "";
        char *bar = strchr(line, '|');
        if(!bar) continue;
        *bar = 0;
        if(sscanf(line, "%d-%d-%d %7s", &y, &m, &d, tm) < 3) continue;
        struct event *e = &events[nevents];
        e->y = y; e->m = m; e->d = d;
        snprintf(e->time, sizeof(e->time), "%s", tm[0] ? tm : "08:00");
        snprintf(e->title, sizeof(e->title), "%s", bar + 1);
        e->title[strcspn(e->title, "\r\n")] = 0;
        nevents++;
    }
    fclose(f);
}
static void events_save(void)
{
    mkdir("/opt/state/calendar", 0755);
    FILE *f = fopen(EVENTS_PATH, "w");
    if(!f) return;
    for(int i = 0; i < nevents; i++)
        fprintf(f, "%04d-%02d-%02d %s|%s\n", events[i].y, events[i].m, events[i].d,
                events[i].time, events[i].title);
    fclose(f);
}
static int events_on(int y, int m, int d)
{
    int n = 0;
    for(int i = 0; i < nevents; i++)
        if(events[i].y == y && events[i].m == m && events[i].d == d) n++;
    return n;
}

/* ---------- drawing helpers ---------- */
static int vtext(int band_y, int band_h, int s)
{
    return band_y + (band_h - 16 * s) / 2;
}
static void trunc_to(char *buf, int bufsz, int s, int maxw, const char *src)
{
    snprintf(buf, bufsz, "%s", src);
    while(buf[0] && nv_textw(s, buf) > maxw) {
        int n = (int)strlen(buf);
        while(n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) n--;
        if(n > 0) n--;
        /* back off one whole UTF-8 char, then add ellipsis room via width loop */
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
static void text_left(int x, int band_y, int band_h, int s, uint32_t rgb, const char *t)
{
    nv_text(x, vtext(band_y, band_h, s), s, rgb, t);
}
static void text_center(int cx, int band_y, int band_h, int s, uint32_t rgb, const char *t)
{
    nv_text(cx - nv_textw(s, t) / 2, vtext(band_y, band_h, s), s, rgb, t);
}
static void draw_status(void)
{
    struct nv_status_info si;
    nv_status_collect(&si);
    nv_status_bar(&si, NV_TEXT, NV_DIM);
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

static int cell_geom(int *x0, int *y0, int *cw, int *ch)
{
    int nav_y = sbh + dp(58);
    int head_h = dp(34);
    int top = nav_y + dp(52) + head_h;
    *x0 = margin;
    *cw = (W() - 2 * margin) / 7;
    *ch = dp(66);
    *y0 = top;
    return nav_y;
}

static void draw_month(void)
{
    nv_fill(0, 0, W(), H(), NV_BG);
    draw_status();
    int nav_y = sbh + dp(58);

    text_left(margin, sbh + dp(6), dp(48), 4, NV_TEXT, "Lịch");

    /* month navigation */
    int by = sbh + dp(58);
    int btn = dp(40);
    char lbl[64];
    snprintf(lbl, sizeof(lbl), "Tháng %d · %d", view_m, view_y);
    nv_rrect(margin, by, btn, btn, btn / 2, NV_PANEL2);
    text_center(margin + btn / 2, by, btn, 3, NV_TEXT, "‹");
    int bx2 = margin + btn + dp(8);
    nv_rrect(bx2, by, btn, btn, btn / 2, NV_PANEL2);
    text_center(bx2 + btn / 2, by, btn, 3, NV_TEXT, "›");
    text_left(bx2 + btn + dp(14), by, btn, 3, NV_TEXT, lbl);
    int chip_x = W() - margin - dp(96);
    nv_rrect(chip_x, by + dp(2), dp(96), dp(36), dp(18), NV_ACCENT_SOFT);
    text_center(chip_x + dp(48), by + dp(2), dp(36), 2, NV_ACCENT, "Hôm nay");
    (void)nav_y;

    static const char *WD[] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    int gx, gy, cw, ch2;
    cell_geom(&gx, &gy, &cw, &ch2);
    int head_y = gy - dp(34);
    for(int i = 0; i < 7; i++)
        text_center(gx + i * cw + cw / 2, head_y, dp(34), 2, NV_DIM, WD[i]);

    int dim = days_in_month(view_y, view_m);
    int pm = view_m == 1 ? 12 : view_m - 1;
    int py = view_m == 1 ? view_y - 1 : view_y;
    int pdim = days_in_month(py, pm);
    int nm = view_m == 12 ? 1 : view_m + 1;
    int ny = view_m == 12 ? view_y + 1 : view_y;
    int off = (weekday_of(view_y, view_m, 1) + 6) % 7;   /* Monday first */

    for(int cell = 0; cell < 42; cell++) {
        int daynum, cy, cm, cd, in_month = 1;
        int idx = cell - off + 1;
        if(idx < 1) { cd = pdim + idx; cy = py; cm = pm; in_month = 0; }
        else if(idx > dim) { cd = idx - dim; cy = ny; cm = nm; in_month = 0; }
        else { cd = idx; cy = view_y; cm = view_m; }
        daynum = cd;
        int cx = gx + (cell % 7) * cw;
        int cy2 = gy + (cell / 7) * ch2;
        if(cell >= 35 && idx > dim && (cell % 7) == 0 && idx > dim + 7)
            continue;
        int is_today = (cy == today_y && cm == today_m && cd == today_d);
        int is_sel = (cy == sel_y && cm == sel_m && cd == sel_d);
        if(is_sel && !is_today)
            nv_rrect(cx + dp(2), cy2 + dp(2), cw - dp(4), ch2 - dp(4), dp(12), NV_PANEL2);
        int lun[4];
        solar_to_lunar(cd, cm, cy, lun);
        char small[16];
        if(lun[0] == 1)
            snprintf(small, sizeof(small), "Thg %d%s", lun[1], lun[3] ? " N" : "");
        else
            snprintf(small, sizeof(small), "%d", lun[0]);
        char dbuf[8];
        snprintf(dbuf, sizeof(dbuf), "%d", daynum);
        int num_cy = cy2 + dp(20);
        if(is_today) {
            int r = dp(12);
            nv_rrect(cx + cw / 2 - r, num_cy - r + dp(8), 2 * r, 2 * r, r, NV_DANGER);
            text_center(cx + cw / 2, num_cy - dp(8) + dp(8), dp(16), 2, 0xFFFFFF, dbuf);
        } else {
            text_center(cx + cw / 2, num_cy - dp(8), dp(16), 2,
                        in_month ? NV_TEXT : NV_FAINT, dbuf);
        }
        text_center(cx + cw / 2, cy2 + dp(38), dp(20), 2,
                    in_month ? NV_DIM : NV_FAINT, small);
        if(events_on(cy, cm, cd) > 0) {
            int r = dp(3);
            nv_rrect(cx + cw / 2 - r, cy2 + ch2 - dp(9), 2 * r, 2 * r, r, NV_ACCENT);
        }
    }

    /* selected-day summary */
    int sy = gy + 6 * ch2 + dp(16);
    int lun[4];
    solar_to_lunar(sel_d, sel_m, sel_y, lun);
    char yname[32];
    lunar_year_name(lun[2], yname, sizeof(yname));
    char line1[128];
    snprintf(line1, sizeof(line1), "%s, %d tháng %d năm %d",
             WD_FULL[weekday_of(sel_y, sel_m, sel_d)], sel_d, sel_m, sel_y);
    int pw = W() - 2 * margin;
    nv_rrect(margin, sy, pw, dp(150), dp(16), NV_PANEL);
    text_left(margin + dp(16), sy + dp(12), dp(26), 2, NV_TEXT, line1);
    char line2[128];
    snprintf(line2, sizeof(line2), "Âm lịch: %d/%d %s", lun[0], lun[1], yname);
    if(lun[3]) strncat(line2, " (nhuận)", sizeof(line2) - strlen(line2) - 1);
    text_left(margin + dp(16), sy + dp(42), dp(22), 2, NV_DIM, line2);
    int shown = 0;
    for(int i = 0; i < nevents && shown < 3; i++) {
        if(events[i].y != sel_y || events[i].m != sel_m || events[i].d != sel_d) continue;
        char row[192], t2[160];
        snprintf(row, sizeof(row), "%s  %s", events[i].time, events[i].title);
        trunc_to(t2, sizeof(t2), 2, pw - dp(32), row);
        text_left(margin + dp(16), sy + dp(72) + shown * dp(24), dp(20), 2, NV_TEXT, t2);
        shown++;
    }
    if(!shown)
        text_left(margin + dp(16), sy + dp(72), dp(22), 2, NV_FAINT,
                  "Không có sự kiện — chạm ngày để thêm");
    else if(events_on(sel_y, sel_m, sel_d) > shown)
        text_left(margin + dp(16), sy + dp(72) + shown * dp(24), dp(20), 2, NV_FAINT, "…");
    draw_toast();
}

/* day screen + add forms share the chrome below */
static int day_ev_index(int shown_row)
{
    int n = 0;
    for(int i = 0; i < nevents; i++) {
        if(events[i].y != sel_y || events[i].m != sel_m || events[i].d != sel_d) continue;
        if(n == shown_row) return i;
        n++;
    }
    return -1;
}

static void draw_day(void)
{
    nv_fill(0, 0, W(), H(), NV_BG);
    draw_status();
    int lun[4];
    solar_to_lunar(sel_d, sel_m, sel_y, lun);
    char yname[32];
    lunar_year_name(lun[2], yname, sizeof(yname));

    int btn = dp(40);
    nv_rrect(margin, sbh + dp(8), btn, btn, btn / 2, NV_PANEL2);
    text_center(margin + btn / 2, sbh + dp(8), btn, 3, NV_TEXT, "‹");
    char title[128];
    snprintf(title, sizeof(title), "%s, %d/%d/%d",
             WD_FULL[weekday_of(sel_y, sel_m, sel_d)], sel_d, sel_m, sel_y);
    text_left(margin + btn + dp(12), sbh + dp(8), btn, 4, NV_TEXT, title);
    char line2[128];
    snprintf(line2, sizeof(line2), "Âm lịch: %d/%d %s%s", lun[0], lun[1], yname,
             lun[3] ? " (tháng nhuận)" : "");
    text_left(margin + btn + dp(12), sbh + dp(52), dp(28), 3, NV_DIM, line2);

    int ly = sbh + dp(96);
    int rh = dp(56);
    int n = events_on(sel_y, sel_m, sel_d);
    int rows = n > 0 ? n : 1;
    nv_rrect(margin, ly, W() - 2 * margin, rows * rh + dp(8), dp(16), NV_PANEL);
    if(n == 0) {
        text_center(W() / 2, ly, rh + dp(8), 2, NV_FAINT, "Chưa có sự kiện nào");
    }
    for(int r = 0; r < n; r++) {
        int i = day_ev_index(r);
        if(i < 0) continue;
        int ry = ly + dp(4) + r * rh;
        if(i == armed_ev)
            nv_rrect(margin + dp(4), ry, W() - 2 * margin - dp(8), rh - dp(6), dp(10), NV_ACCENT_SOFT);
        text_left(margin + dp(16), ry, rh - dp(6), 3, NV_ACCENT, events[i].time);
        char t[192];
        trunc_to(t, sizeof(t), 2, W() - 2 * margin - dp(120), events[i].title);
        if(i == armed_ev) {
            char t2[224];
            snprintf(t2, sizeof(t2), "%s  ·  chạm lại để xoá", t);
            text_left(margin + dp(100), ry, rh - dp(6), 3, NV_DANGER, t2);
        } else {
            text_left(margin + dp(100), ry, rh - dp(6), 3, NV_TEXT, t);
        }
    }

    int by = H() - dp(24) - dp(48);
    nv_rrect(margin, by, W() - 2 * margin, dp(48), dp(24), NV_ACCENT);
    text_center(W() / 2, by, dp(48), 3, NV_ON_ACCENT, "+  Thêm sự kiện");
    draw_toast();
}

static void draw_add(int is_time)
{
    nv_fill(0, 0, W(), H(), NV_BG);
    draw_status();
    char head[128];
    snprintf(head, sizeof(head), "%s", is_time ? "Giờ bắt đầu (HHMM)" : "Tên sự kiện");
    text_left(margin, sbh + dp(16), dp(34), 4, NV_TEXT, head);
    char sub[128];
    snprintf(sub, sizeof(sub), "%d/%d/%d", sel_d, sel_m, sel_y);
    text_left(margin, sbh + dp(50), dp(24), 2, NV_DIM, sub);

    int fy = sbh + dp(96);
    nv_rrect(margin, fy, W() - 2 * margin, dp(52), dp(12), NV_PANEL2);
    char shown[160];
    if(is_time) {
        if(time_len == 0) snprintf(shown, sizeof(shown), "08:00");
        else if(time_len <= 2) snprintf(shown, sizeof(shown), "%.*s", time_len, time_buf);
        else snprintf(shown, sizeof(shown), "%.2s:%s", time_buf, time_buf + 2);
    } else {
        snprintf(shown, sizeof(shown), "%s_", kb_buf);
    }
    text_left(margin + dp(14), fy, dp(52), 4, NV_TEXT, shown);

    int by = fy + dp(72);
    int bw = (W() - 2 * margin - dp(12)) / 2;
    nv_rrect(margin, by, bw, dp(46), dp(23), NV_PANEL2);
    text_center(margin + bw / 2, by, dp(46), 3, NV_TEXT, "Huỷ");
    nv_rrect(margin + bw + dp(12), by, bw, dp(46), dp(23), NV_ACCENT);
    text_center(margin + bw + dp(12) + bw / 2, by, dp(46), 3, NV_ON_ACCENT,
                is_time ? "Lưu" : "Tiếp tục");

    struct kb_geo g;
    kb_layout(kb_page, dp(24), 0, &g);
    kb_draw(&g, kb_page, kb_shift, kb_vi, NULL);
}

static void draw(void)
{
    if(scr == SCR_MONTH) draw_month();
    else if(scr == SCR_DAY) draw_day();
    else draw_add(scr == SCR_ADD_TIME);
    nv_present();
}

/* ---------- input ---------- */
static void add_title_key(const struct kb_key *k)
{
    if(!k) return;
    if(k->code == K_CHAR) {
        char c = k->label[0];
        if(kb_vi) {
            kb_telex_key(&tl, kb_buf, &kb_len, sizeof(kb_buf), c);
        } else {
            if(kb_shift && c >= 'a' && c <= 'z') c = (char)(c - 32);
            if(kb_len < (int)sizeof(kb_buf) - 1) {
                kb_buf[kb_len++] = c;
                kb_buf[kb_len] = 0;
            }
        }
    } else if(k->code == K_SPACE) {
        kb_telex_end(&tl);
        if(kb_len < (int)sizeof(kb_buf) - 1) {
            kb_buf[kb_len++] = ' ';
            kb_buf[kb_len] = 0;
        }
    } else if(k->code == K_BACK) {
        if(kb_vi) kb_telex_backspace(&tl, kb_buf, &kb_len, sizeof(kb_buf));
        else if(kb_len > 0) kb_buf[--kb_len] = 0;
    } else if(k->code == K_SHIFT) {
        kb_shift = !kb_shift;
    } else if(k->code == K_PAGE) {
        kb_page = !kb_page;
    } else if(k->code == K_LANG) {
        kb_vi = !kb_vi;
        if(!kb_vi) kb_telex_end(&tl);
        memset(&tl, 0, sizeof(tl));
    } else if(k->code == K_ENTER) {
        kb_telex_end(&tl);
        scr = SCR_ADD_TIME;
        kb_page = 1;
        time_len = 0;
        time_buf[0] = 0;
    }
}

static void add_time_key(const struct kb_key *k)
{
    if(!k) return;
    if(k->code == K_CHAR && k->label[0] >= '0' && k->label[0] <= '9') {
        if(time_len < 4) {
            time_buf[time_len++] = k->label[0];
            time_buf[time_len] = 0;
        }
    } else if(k->code == K_BACK) {
        if(time_len > 0) time_buf[--time_len] = 0;
    } else if(k->code == K_PAGE) {
        kb_page = !kb_page;
    } else if(k->code == K_ENTER) {
        char tm[8] = "08:00";
        if(time_len == 4) {
            int hh = (time_buf[0] - '0') * 10 + (time_buf[1] - '0');
            int mm = (time_buf[2] - '0') * 10 + (time_buf[3] - '0');
            if(hh > 23 || mm > 59) {
                toast("Giờ không hợp lệ");
                return;
            }
            snprintf(tm, sizeof(tm), "%.2s:%s", time_buf, time_buf + 2);
        }
        if(nevents < EVENTS_MAX) {
            struct event *e = &events[nevents++];
            e->y = sel_y; e->m = sel_m; e->d = sel_d;
            snprintf(e->time, sizeof(e->time), "%s", tm);
            snprintf(e->title, sizeof(e->title), "%s", kb_buf[0] ? kb_buf : "(không tên)");
            for(char *p = e->title; *p; p++) if(*p == '|') *p = '/';
            events_save();
            toast("Đã thêm sự kiện");
        }
        scr = SCR_DAY;
    }
}

static void tap_add(int x, int y, int is_time)
{
    struct kb_geo g;
    kb_layout(kb_page, dp(24), 0, &g);
    if(y >= g.y) {
        const struct kb_key *k = kb_hit(&g, kb_page, x, y);
        if(is_time) add_time_key(k);
        else add_title_key(k);
        return;
    }
    int fy = sbh + dp(96);
    int by = fy + dp(72);
    int bw = (W() - 2 * margin - dp(12)) / 2;
    if(y >= by && y < by + dp(46)) {
        if(x >= margin && x < margin + bw) {
            scr = SCR_DAY;
        } else if(x >= margin + bw + dp(12) && x < margin + 2 * bw + dp(12)) {
            /* same as pressing Enter on the keyboard */
            struct kb_key enter = { "enter", 3, K_ENTER, NULL };
            if(is_time) add_time_key(&enter);
            else add_title_key(&enter);
        }
    }
}

static void tap_month(int x, int y)
{
    int gx, gy, cw, ch;
    int nav_y = cell_geom(&gx, &gy, &cw, &ch);
    int by = nav_y;
    int btn = dp(40);
    if(y >= by && y < by + btn) {
        if(x >= margin && x < margin + btn) {
            if(--view_m < 1) { view_m = 12; view_y--; }
            return;
        }
        int bx2 = margin + btn + dp(8);
        if(x >= bx2 && x < bx2 + btn) {
            if(++view_m > 12) { view_m = 1; view_y++; }
            return;
        }
        int chip_x = W() - margin - dp(96);
        if(x >= chip_x && x < chip_x + dp(96)) {
            view_y = today_y; view_m = today_m;
            sel_y = today_y; sel_m = today_m; sel_d = today_d;
            return;
        }
    }
    if(x < gx || x >= gx + 7 * cw || y < gy || y >= gy + 6 * ch)
        return;
    int col = (x - gx) / cw, row = (y - gy) / ch;
    int cell = row * 7 + col;
    int dim = days_in_month(view_y, view_m);
    int pm = view_m == 1 ? 12 : view_m - 1;
    int py = view_m == 1 ? view_y - 1 : view_y;
    int pdim = days_in_month(py, pm);
    int nm = view_m == 12 ? 1 : view_m + 1;
    int ny = view_m == 12 ? view_y + 1 : view_y;
    int off = (weekday_of(view_y, view_m, 1) + 6) % 7;
    int idx = cell - off + 1;
    int cy, cm, cd;
    if(idx < 1) { cd = pdim + idx; cy = py; cm = pm; }
    else if(idx > dim) { cd = idx - dim; cy = ny; cm = nm; }
    else { cd = idx; cy = view_y; cm = view_m; }
    sel_y = cy; sel_m = cm; sel_d = cd;
    armed_ev = -1;
    scr = SCR_DAY;
}

static void tap_day(int x, int y)
{
    int btn = dp(40);
    if(x >= margin && x < margin + btn && y >= sbh + dp(8) && y < sbh + dp(8) + btn) {
        scr = SCR_MONTH;
        return;
    }
    int by = H() - dp(24) - dp(48);
    if(y >= by && y < by + dp(48) && x >= margin && x < W() - margin) {
        kb_buf[0] = 0; kb_len = 0; kb_shift = 0; kb_page = 0; kb_vi = 0;
        memset(&tl, 0, sizeof(tl));
        scr = SCR_ADD_TITLE;
        return;
    }
    int ly = sbh + dp(96);
    int rh = dp(56);
    int r = (y - ly - dp(4)) / rh;
    int idx = (r >= 0 && r < events_on(sel_y, sel_m, sel_d)) ? day_ev_index(r) : -1;
    if(idx >= 0 && y >= ly + dp(4) + r * rh && y < ly + dp(4) + (r + 1) * rh) {
        if(armed_ev == idx) {
            memmove(&events[idx], &events[idx + 1],
                    sizeof(events[0]) * (size_t)(nevents - idx - 1));
            nevents--;
            armed_ev = -1;
            events_save();
            toast("Đã xoá sự kiện");
        } else {
            armed_ev = idx;
        }
    } else {
        armed_ev = -1;
    }
}

static void tap(int x, int y)
{
    if(scr == SCR_MONTH) tap_month(x, y);
    else if(scr == SCR_DAY) tap_day(x, y);
    else tap_add(x, y, scr == SCR_ADD_TIME);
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
        if(scr == SCR_ADD_TITLE || scr == SCR_ADD_TIME) scr = SCR_DAY;
        else if(scr == SCR_DAY) scr = SCR_MONTH;
        else if(armed_ev >= 0) armed_ev = -1;
        else running = 0;
        break;
    default:
        break;
    }
}

/* ---------- debug channel (same shape as nova-files) ---------- */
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
        if(sscanf(buf, "tap %d %d", &x, &y) == 2) {
            tap(x, y);
            draw();
        } else if(!strcmp(buf, "quit")) {
            running = 0;
        }
        return;
    }
    fclose(f);
}

int main(void)
{
#ifdef LUNAR_TEST
    int out[4];
    struct { int d, m, y; } anchors[] = {
        {17,2,2026}, {15,12,2026}, {10,2,2024}, {29,1,2025}, {6,10,2025}, {25,9,2026}
    };
    for(unsigned i = 0; i < sizeof(anchors)/sizeof(anchors[0]); i++) {
        solar_to_lunar(anchors[i].d, anchors[i].m, anchors[i].y, out);
        printf("%d/%d/%d -> %d/%d/%d%s\n", anchors[i].d, anchors[i].m, anchors[i].y,
               out[0], out[1], out[2], out[3] ? " (nhuan)" : "");
    }
    return 0;
#else
    if(nv_ui_init() < 0)
        return 1;
    ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
    if(ui_u < 1) ui_u = 1;
    margin = dp(16);
    sbh = nv_status_height();
    if(sbh < dp(20)) sbh = dp(24);
    nv_splash_draw("Lịch", "Đang tải sự kiện...", 0, 20);

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    today_y = tmv.tm_year + 1900; today_m = tmv.tm_mon + 1; today_d = tmv.tm_mday;
    view_y = sel_y = today_y;
    view_m = sel_m = today_m;
    sel_d = today_d;
    events_load();

    draw();
    while(running) {
        int x = 0, y = 0;
        int ev = nv_poll(&x, &y);
        if(ev == NV_EV_TAP) {
            tap(x, y);
            if(running) draw();
        } else if(ev == NV_EV_GESTURE) {
            gesture(nv_gesture_kind());
            if(running) draw();
        } else if(ev == NV_EV_KEY && x == 116) {
            running = 0;
        } else if(toast_until && now_ms() >= toast_until) {
            toast_until = 0;
            draw();
        } else {
            nv_wait(30);
            debug_cmd();
            debug_frame();
        }
    }
    return 0;
#endif
}
