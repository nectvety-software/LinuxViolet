#include "shell_vq.h"
#include "screens.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Settings sub-pages owned here:
 * 1 nearby list, 2 network details, 3 saved networks,
 * 4 password entry, 5 IP settings, 6 IP field edit. */

#define WIFI_MAX 12

struct wifi_ap {
    char ssid[34];
    char bssid[24];
    char flags[40];
    int sig;
    int sec;
};

static struct wifi_ap wifi_list[WIFI_MAX];
static int wifi_n;
static char wifi_cur[40];

static char wifi_sel_ssid[40];
static int wifi_sel = -1;

static char wifi_pass[65];
static int wifi_pass_len;
static int wifi_pass_show;
static int wifi_shift, wifi_page;

static int wifi_cfg_loaded;
static char wifi_mode[8] = "auto";
static char wifi_ip[20] = "192.168.1.100";
static char wifi_mask[20] = "255.255.255.0";
static char wifi_gw[20] = "192.168.1.1";
static char wifi_dns[20] = "8.8.8.8";
static int wifi_ip_menu;
static int wifi_edit_field;     /* 0 ip, 1 mask, 2 gateway, 3 dns */
static char wifi_field[40];
static int wifi_field_len;

static char wifi_conn_ssid[40];
static time_t wifi_conn_t0;
static void wifi_conn_tick(const char *ssid);
static int wifi_join_pending;
static time_t wifi_join_started;
#define WIFI_JOIN_RESULT "/opt/state/.wifi-join-result"

struct saved_net {
    int id;
    char ssid[34];
    int cur;
};

/* ---------- live data ---------- */
static void wifi_current(char *buf, int len)
{
    buf[0] = 0;
    FILE *f = popen("/sbin/wpa_cli -i wlan0 status 2>/dev/null", "r");
    if(!f) return;
    char line[128];
    while(fgets(line, sizeof(line), f)) {
        if(!strncmp(line, "ssid=", 5)) {
            char *nl = strchr(line + 5, '\n');
            if(nl) *nl = 0;
            nl = strchr(line + 5, '\r');
            if(nl) *nl = 0;
            snprintf(buf, len, "%s", line + 5);
            break;
        }
    }
    pclose(f);
}

static int wifi_scan(void)
{
    char line[256];
    int n = 0;
    if(shell_wifi_on() != 1) return 0;
    FILE *f = popen("/sbin/wpa_cli -i wlan0 scan_results 2>/dev/null", "r");
    if(!f) return 0;
    while(fgets(line, sizeof(line), f) && n < WIFI_MAX) {
        char bssid[24];
        int freq, sig, off = 0;
        if(!strncmp(line, "bssid ", 6)) continue;
        if(sscanf(line, "%23s %d %d %n", bssid, &freq, &sig, &off) < 3)
            continue;
        char *p = line + off;
        while(*p == ' ' || *p == '\t') p++;
        char *flags = p;
        while(*p && *p != ' ' && *p != '\t') p++;
        if(!*p || flags[0] != '[') continue;
        *p++ = 0;
        while(*p == ' ' || *p == '\t') p++;
        char *nl = strchr(p, '\n');
        if(nl) *nl = 0;
        nl = strchr(p, '\r');
        if(nl) *nl = 0;
        if(!*p) continue;   /* hidden SSID */
        int sec = (strstr(flags, "WPA") || strstr(flags, "PSK") ||
                   strstr(flags, "SAE") || strstr(flags, "WEP")) != 0;
        int dup = -1;
        for(int k = 0; k < n; k++)
            if(!strcmp(wifi_list[k].ssid, p)) { dup = k; break; }
        if(dup >= 0) {
            if(sig > wifi_list[dup].sig) {
                wifi_list[dup].sig = sig;
                wifi_list[dup].sec = sec;
                snprintf(wifi_list[dup].bssid, sizeof(wifi_list[dup].bssid),
                         "%s", bssid);
                snprintf(wifi_list[dup].flags, sizeof(wifi_list[dup].flags),
                         "%s", flags);
            }
        } else {
            snprintf(wifi_list[n].ssid, sizeof(wifi_list[n].ssid), "%s", p);
            snprintf(wifi_list[n].bssid, sizeof(wifi_list[n].bssid), "%s", bssid);
            snprintf(wifi_list[n].flags, sizeof(wifi_list[n].flags), "%s", flags);
            wifi_list[n].sig = sig;
            wifi_list[n].sec = sec;
            n++;
        }
    }
    pclose(f);
    for(int a = 0; a < n; a++)
        for(int b = a + 1; b < n; b++)
            if(wifi_list[b].sig > wifi_list[a].sig) {
                struct wifi_ap t = wifi_list[a];
                wifi_list[a] = wifi_list[b];
                wifi_list[b] = t;
            }
    return n;
}

static int wifi_kick_scan(void)
{
    return system("(/sbin/wpa_cli -i wlan0 scan >/dev/null 2>&1 "
                  "</dev/null &)");
}

/* Run a fixed wpa_cli verb and require its protocol-level OK response. The
 * old fire-and-forget shell line treated FAIL and a missing client as success,
 * so saved profiles could survive a supposedly successful Forget action. */
static int wifi_cli_ok(const char *verb)
{
    char cmd[192];
    snprintf(cmd, sizeof(cmd),
             "/sbin/wpa_cli -i wlan0 %s 2>/dev/null", verb);
    FILE *f = popen(cmd, "r");
    if(!f) return 0;
    char line[128];
    int ok = 0;
    while(fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if(nl) *nl = 0;
        if(!strcmp(line, "OK")) ok = 1;
        else if(!strcmp(line, "FAIL")) ok = 0;
    }
    pclose(f);
    return ok;
}

static int wifi_saved(struct saved_net *out, int max)
{
    FILE *f = popen("/sbin/wpa_cli -i wlan0 list_networks 2>/dev/null", "r");
    if(!f) return 0;
    char line[256];
    int n = 0;
    while(fgets(line, sizeof(line), f) && n < max) {
        if(!isdigit((unsigned char)line[0])) continue;
        char *t1 = strchr(line, '\t');
        if(!t1) continue;
        char *t2 = strchr(t1 + 1, '\t');
        if(!t2) continue;
        *t1 = 0;
        *t2 = 0;
        out[n].id = atoi(line);
        snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", t1 + 1);
        out[n].cur = strstr(t2 + 1, "[CURRENT]") != NULL;
        if(out[n].ssid[0]) n++;
    }
    pclose(f);
    return n;
}

static int wifi_saved_find(const char *ssid)
{
    struct saved_net sv[24];
    int n = wifi_saved(sv, 24);
    for(int i = 0; i < n; i++)
        if(!strcmp(sv[i].ssid, ssid)) return sv[i].id;
    return -1;
}

struct wifi_info {
    char ssid[40];
    char bssid[24];
    char keymgmt[24];
    char devmac[24];
    char ip[20];
    char mask[20];
    char gw[20];
    char dns[40];
    char rate[24];
    int sig;
    int freq;
    int connected;
};

static void wifi_read_info(struct wifi_info *wi)
{
    memset(wi, 0, sizeof(*wi));
    if(shell_wifi_on() != 1) return;

    FILE *f = popen("/sbin/wpa_cli -i wlan0 status 2>/dev/null", "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            char *nl = strpbrk(line, "\r\n");
            if(nl) *nl = 0;
            if(!strncmp(line, "ssid=", 5))
                snprintf(wi->ssid, sizeof(wi->ssid), "%s", line + 5);
            else if(!strncmp(line, "bssid=", 6))
                snprintf(wi->bssid, sizeof(wi->bssid), "%s", line + 6);
            else if(!strncmp(line, "key_mgmt=", 9))
                snprintf(wi->keymgmt, sizeof(wi->keymgmt), "%s", line + 9);
            else if(!strncmp(line, "freq=", 5))
                wi->freq = atoi(line + 5);
            else if(!strncmp(line, "wpa_state=", 10))
                wi->connected = !strcmp(line + 10, "COMPLETED");
        }
        pclose(f);
    }

    f = popen("/sbin/ip -4 addr show wlan0 2>/dev/null", "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            char *p = strstr(line, "inet ");
            if(!p) continue;
            p += 5;
            char ip[24] = "";
            int prefix = 24;
            if(sscanf(p, "%23s", ip) == 1) {
                char *sl = strchr(ip, '/');
                if(sl) { prefix = atoi(sl + 1); *sl = 0; }
                snprintf(wi->ip, sizeof(wi->ip), "%s", ip);
                unsigned mk = prefix >= 32 ? 0xFFFFFFFFu :
                              prefix <= 0 ? 0u :
                              (0xFFFFFFFFu << (32 - prefix));
                snprintf(wi->mask, sizeof(wi->mask), "%u.%u.%u.%u",
                         (mk >> 24) & 255u, (mk >> 16) & 255u,
                         (mk >> 8) & 255u, mk & 255u);
            }
            break;
        }
        pclose(f);
    }

    f = popen("/sbin/ip route show default 2>/dev/null", "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            if(!strstr(line, "dev wlan0")) continue;
            char *via = strstr(line, "via ");
            if(via) sscanf(via + 4, "%19s", wi->gw);
            break;
        }
        pclose(f);
    }

    f = fopen("/etc/resolv.conf", "r");
    if(f) {
        char line[128];
        while(fgets(line, sizeof(line), f)) {
            if(!strncmp(line, "nameserver ", 11)) {
                sscanf(line + 11, "%39s", wi->dns);
                break;
            }
        }
        fclose(f);
    }

    f = popen("iw dev wlan0 link 2>/dev/null", "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            char *p = strstr(line, "signal:");
            if(p) wi->sig = atoi(p + 7);
            p = strstr(line, "tx bitrate:");
            if(p) {
                float r = 0;
                if(sscanf(p + 11, "%f", &r) == 1)
                    snprintf(wi->rate, sizeof(wi->rate), "%.1f Mbps",
                             (double)r);
            }
        }
        pclose(f);
    }

    nv_read_str("/sys/class/net/wlan0/address", wi->devmac,
                sizeof(wi->devmac));
}

static void wifi_sec_label(const char *flags, const char *keymgmt,
                           char *out, int len)
{
    if(flags && flags[0]) {
        if(strstr(flags, "SAE"))
            snprintf(out, len, "WPA3-PSK");
        else if(strstr(flags, "WPA2") && strstr(flags, "PSK"))
            snprintf(out, len, "WPA/WPA2-PSK");
        else if(strstr(flags, "WPA") && strstr(flags, "PSK"))
            snprintf(out, len, "WPA-PSK");
        else if(strstr(flags, "WPA"))
            snprintf(out, len, "WPA/WPA2");
        else if(strstr(flags, "WEP"))
            snprintf(out, len, "WEP");
        else
            snprintf(out, len, "Mở");
        return;
    }
    if(keymgmt && keymgmt[0])
        snprintf(out, len, "%s", keymgmt);
    else
        snprintf(out, len, "Không rõ");
}

static const char *wifi_sig_label(int sig)
{
    if(sig >= -55) return "Xuất sắc";
    if(sig >= -67) return "Tốt";
    if(sig >= -75) return "Trung bình";
    return "Yếu";
}

static void wifi_fmt_dur(long secs, char *out, int len)
{
    if(secs < 0) secs = 0;
    snprintf(out, len, "%02ld:%02ld:%02ld", secs / 3600,
             (secs / 60) % 60, secs % 60);
}

static int ip4_ok(const char *s)
{
    int a, b, c, d;
    char extra;
    if(sscanf(s, "%d.%d.%d.%d%c", &a, &b, &c, &d, &extra) != 4)
        return 0;
    return a >= 0 && a < 256 && b >= 0 && b < 256 &&
           c >= 0 && c < 256 && d >= 0 && d < 256;
}

static int mask_prefix(const char *m)
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    if(sscanf(m, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return 24;
    unsigned v = (a << 24) | (b << 16) | (c << 8) | d;
    int p = 0;
    while(v & 0x80000000u) { p++; v <<= 1; }
    return p;
}

static void wifi_cfg_load(void)
{
    if(wifi_cfg_loaded) return;
    wifi_cfg_loaded = 1;
    nv_read_str("/opt/state/wifi-ipmode", wifi_mode, sizeof(wifi_mode));
    if(strcmp(wifi_mode, "static")) snprintf(wifi_mode, sizeof(wifi_mode),
                                             "auto");
    FILE *f = fopen("/opt/state/wifi-ip", "r");
    if(!f) return;
    char line[40];
    char *dst[4] = { wifi_ip, wifi_mask, wifi_gw, wifi_dns };
    for(int i = 0; i < 4 && fgets(line, sizeof(line), f); i++) {
        char *nl = strpbrk(line, "\r\n");
        if(nl) *nl = 0;
        if(line[0] && ip4_ok(line))
            snprintf(dst[i], 20, "%s", line);
    }
    fclose(f);
}

static void wifi_cfg_save(void)
{
    FILE *f = fopen("/opt/state/wifi-ipmode", "w");
    if(f) { fputs(wifi_mode, f); fclose(f); }
    f = fopen("/opt/state/wifi-ip", "w");
    if(f) {
        fprintf(f, "%s\n%s\n%s\n%s\n", wifi_ip, wifi_mask, wifi_gw, wifi_dns);
        fclose(f);
    }
}
/* ---------- small UI helpers ---------- */
static vqe_color_t wifi_card_col(void)
{
    return shell_theme_dark ? C(0x1C1C1E) : pal()->card;
}

static void wifi_base(vqe_node_t *root)
{
    if(shell_theme_dark)
        vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
    vq_status_bar(root, 1);
}

static void nav_tap(vqe_node_t *n, void *u)
{
    (void)n;
    vq_settings_sub = (int)(intptr_t)u;
    shell_dirty = 1;
}

/* back_sub < 0 returns to the settings list root */
static void wifi_hdr(vqe_node_t *root, const char *title, int back_sub)
{
    const shell_pal_t *P = pal();
    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, wifi_card_col(), 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    vqe_node_t *hit = vq_nd(root);
    vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
    if(back_sub < 0)
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_SETTINGS);
    else
        vqe_node_set_tap(hit, nav_tap, (void *)(intptr_t)back_sub);
    vqe_node_t *t = vq_lab(root, title, SDP(17), P->ink, VQE_TEXT_CENTER);
    vq_text_in(t, SDP(56), SDP(56), SW() - SDP(112), SDP(30),
               VQE_TEXT_CENTER);
}

static void wifi_round_btn(vqe_node_t *root, int x, int y, int d,
                           const char *icon, void (*fn)(vqe_node_t *, void *),
                           intptr_t u)
{
    const shell_pal_t *P = pal();
    vq_fill(root, x, y, d, d, wifi_card_col(), 255, d / 2);
    vq_icon(root, shell_icon_cp(icon), x + (d - SDP(14)) / 2,
            y + (d - SDP(14)) / 2, SDP(14), P->ink);
    vqe_node_t *hit = vq_nd(root);
    vq_box(hit, x - SDP(4), y - SDP(4), d + SDP(8), d + SDP(8));
    vqe_node_set_tap(hit, fn, (void *)u);
}

static void wifi_btn(vqe_node_t *root, int x, int y, int w, int h,
                     const char *text, unsigned rgb, unsigned txt,
                     void (*fn)(vqe_node_t *, void *), intptr_t u)
{
    vq_fill(root, x, y, w, h, C(rgb), 255, h / 2);
    vqe_node_t *l = vq_lab(root, text, SDP(15), C(txt), VQE_TEXT_CENTER);
    vq_text_in(l, x, y, w, h, VQE_TEXT_CENTER);
    vqe_node_t *hit = vq_nd(root);
    vq_box(hit, x, y, w, h);
    vqe_node_set_tap(hit, fn, (void *)u);
}

static int wifi_row(vqe_node_t *card, int x, int y, int w, int h,
                    const char *ic, unsigned plate, const char *label,
                    const char *value, int chev, int last)
{
    const shell_pal_t *P = pal();
    int cx = x + SDP(18);
    int ps = SDP(19);
    int cy = y + (h - ps) / 2;
    vq_fill(card, cx, cy, ps, ps, C(plate), 255, SDP(6));
    vq_icon(card, shell_icon_cp(ic), cx + (ps - SDP(11)) / 2,
            cy + (ps - SDP(11)) / 2, SDP(11), C(0xFFFFFF));

    int tx = cx + ps + SDP(10);
    int rz = chev ? SDP(28) : SDP(18);
    vqe_node_t *l = vq_lab(card, label, SDP(14), P->ink, VQE_TEXT_LEFT);
    vq_text_in(l, tx, y, w - SDP(59) - rz, h, VQE_TEXT_LEFT);

    if(value && value[0]) {
        vqe_node_t *v = vq_lab(card, value, SDP(12), P->ink2,
                               VQE_TEXT_RIGHT);
        vq_text_in(v, x + SDP(24), y, w - SDP(24) - rz - SDP(6), h,
                   VQE_TEXT_RIGHT);
    }
    if(chev)
        vq_icon(card, shell_icon_cp("chevron_right"),
                x + w - SDP(18) - SDP(10), y + (h - SDP(10)) / 2,
                SDP(10), P->ink3);
    if(!last)
        vq_fill(card, x + SDP(16), y + h - 1, w - SDP(32), 1,
                shell_theme_dark ? C(0x38383A) : P->line,
                shell_theme_dark ? 255 : 60, 0);
    return y + h;
}

static int wifi_info_row(vqe_node_t *card, int x, int y, int w,
                         const char *label, const char *value,
                         int chev, int last)
{
    const shell_pal_t *P = pal();
    int h = SDP(36);
    int rz = chev ? SDP(26) : SDP(10);
    vqe_node_t *l = vq_lab(card, label, SDP(12), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(l, x + SDP(18), y, w / 2, h, VQE_TEXT_LEFT);
    if(value && value[0]) {
        vqe_node_t *v = vq_lab(card, value, SDP(13), P->ink,
                               VQE_TEXT_RIGHT);
        vq_text_in(v, x + w / 2 - SDP(8), y, w / 2 + SDP(8) - rz, h,
                   VQE_TEXT_RIGHT);
    }
    if(chev)
        vq_icon(card, shell_icon_cp("chevron_right"),
                x + w - SDP(18) - SDP(10), y + (h - SDP(10)) / 2,
                SDP(10), P->ink3);
    if(!last)
        vq_fill(card, x + SDP(16), y + h - 1, w - SDP(32), 1,
                shell_theme_dark ? C(0x38383A) : P->line,
                shell_theme_dark ? 255 : 60, 0);
    return y + h;
}

/* ---------- virtual keyboard ----------
/* Key data and painting come from the shared OS keyboard
 * (kb_rows + vq_kb_draw_geo in screens_chrome.c); only the
 * placement geometry below is Wi-Fi-specific. */

#define KB_KBM  SDP(6)
#define KB_GAP  SDP(5)
#define KB_RGAP SDP(5)
#define KB_BOT  SDP(10)

static int kb_land(void) { return SW() > SH(); }

static int kb_width(void)
{
    /* Landscape: keyboard docks to the right so the page keeps its input
     * field visible; portrait keeps the usual full-width bottom dock. */
    return kb_land() ? SW() * 52 / 100 : SW();
}

static int kb_x0(void) { return SW() - kb_width(); }

static int kb_keyh(void)
{
    int h = SDP(50);
    int fit;
    if(kb_land())
        fit = (SH() - SDP(96) - 2 * KB_BOT - 3 * KB_RGAP) / 4;
    else
        fit = (SH() * 46 / 100 - 3 * KB_RGAP - KB_BOT) / 4;
    if(fit > h) fit = h;
    if(fit < SDP(26)) fit = SDP(26);
    return fit;
}

static int kb_top(void)
{
    if(kb_land()) return SDP(96);
    return SH() - 4 * kb_keyh() - 3 * KB_RGAP - KB_BOT;
}

void vq_kb_metrics(int *x0, int *w, int *top, int *keyh)
{
    if(x0) *x0 = kb_x0();
    if(w) *w = kb_width();
    if(top) *top = kb_top();
    if(keyh) *keyh = kb_keyh();
}

static void wifi_kb_tap(vqe_node_t *n, void *u);

static void wifi_kb_geo(struct kb_geo *g)
{
    memset(g, 0, sizeof(*g));
    int toolbar = vq_settings_sub != 4;   /* never paste into a password */
    g->kbm = kb_x0() + KB_KBM;
    g->gap = KB_GAP;
    g->half = (kb_width() - 2 * KB_KBM + KB_GAP) / 20;
    g->key_h = kb_keyh();
    g->row_gap = KB_RGAP;
    g->tool_h = toolbar ? SDP(36) : 0;
    int extra = toolbar ? g->tool_h + SDP(6) : 0;
    g->row_y0 = kb_top();
    g->y = (kb_land() ? kb_top() - SDP(16) : kb_top() - SDP(8)) - extra;
    g->tool_y = g->y + SDP(4);
    g->h = SH() - g->y;
}

static void wifi_kb_draw(vqe_node_t *root, int page, int shift)
{
    struct kb_geo g;
    wifi_kb_geo(&g);
    vq_kb_draw_geo(root, &g, page, shift, wifi_kb_tap);
}


/* ---------- keyboard input ---------- */
static char *kb_buf(void)
{
    return vq_settings_sub == 4 ? wifi_pass : wifi_field;
}

static int *kb_lenp(void)
{
    return vq_settings_sub == 4 ? &wifi_pass_len : &wifi_field_len;
}

static int kb_cap(void)
{
    return vq_settings_sub == 4 ? (int)sizeof(wifi_pass) - 1 :
                                  (int)sizeof(wifi_field) - 1;
}

static int ssid_ok(const char *ssid)
{
    for(const char *c = ssid; *c; c++)
        if(!(isalnum((unsigned char)*c) || *c == ' ' || *c == '_' ||
             *c == '-' || *c == '.')) return 0;
    return 1;
}

static int pass_ok(const char *p)
{
    for(; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if(c < 32 || c > 126 || c == '\'' || c == '\\') return 0;
    }
    return 1;
}

static void wifi_join_cmd(const char *ssid, const char *pass)
{
    if(wifi_join_pending) {
        shell_toast("Đang xử lý kết nối Wi-Fi");
        shell_dirty = 1;
        return;
    }
    if(!ssid_ok(ssid)) {
        shell_toast("Tên mạng không hỗ trợ");
        shell_dirty = 1;
        return;
    }
    if(strcmp(pass, "-") && !pass_ok(pass)) {
        shell_toast("Mật khẩu có ký tự không hỗ trợ");
        shell_dirty = 1;
        return;
    }
    unlink(WIFI_JOIN_RESULT);
    char cmd[400];
    snprintf(cmd, sizeof(cmd),
             "(/usr/bin/wifi-join '%s' '%s' > '%s' 2>&1 </dev/null &)",
             ssid, pass, WIFI_JOIN_RESULT);
    int rc = system(cmd);
    if(rc < 0) {
        shell_toast("Không thể khởi chạy kết nối Wi-Fi");
        shell_dirty = 1;
        return;
    }
    wifi_join_pending = 1;
    wifi_join_started = time(NULL);
    shell_toast("Đang kết nối...");
    shell_dirty = 1;
}

/* wifi-join keeps running off the UI thread; consume its final protocol line
 * once per second so a failed PSK or DHCP attempt produces a useful toast. */
void vq_wifi_tick(void)
{
    if(!wifi_join_pending) return;
    static time_t next_poll;
    time_t now = time(NULL);
    if(now < next_poll) return;
    next_poll = now + 1;

    FILE *f = fopen(WIFI_JOIN_RESULT, "r");
    char result[256] = "";
    if(f) {
        char line[256];
        while(fgets(line, sizeof(line), f)) {
            if(!strncmp(line, "WIFI-OK", 7) ||
               !strncmp(line, "WIFI-FAIL", 9)) {
                snprintf(result, sizeof(result), "%s", line);
                break;
            }
        }
        fclose(f);
    }
    if(result[0]) {
        wifi_join_pending = 0;
        unlink(WIFI_JOIN_RESULT);
        if(!strncmp(result, "WIFI-OK", 7)) {
            shell_toast("Đã kết nối Wi-Fi");
        } else if(strstr(result, "state=DISCONNECTED") ||
                  strstr(result, "state=4WAY_HANDSHAKE") ||
                  strstr(result, "WRONG_KEY")) {
            shell_toast("Mật khẩu sai hoặc xác thực bị từ chối");
        } else if(strstr(result, "dhcp:")) {
            shell_toast("Đã xác thực nhưng không nhận được địa chỉ IP");
        } else {
            shell_toast("Kết nối Wi-Fi thất bại, hãy thử lại");
        }
        shell_dirty = 1;
        return;
    }
    if(now - wifi_join_started >= 45) {
        wifi_join_pending = 0;
        unlink(WIFI_JOIN_RESULT);
        shell_toast("Kết nối Wi-Fi hết thời gian; kiểm tra mật khẩu");
        shell_dirty = 1;
    }
}

static const char *wifi_field_name(int f)
{
    static const char *nm[4] = { "Địa chỉ IP", "Mặt nạ mạng con",
                                 "Cổng mặc định", "DNS" };
    return f >= 0 && f < 4 ? nm[f] : "";
}

static void wifi_kb_submit(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(vq_settings_sub == 4) {
        if(wifi_pass_len < 8) {
            shell_toast("Mật khẩu tối thiểu 8 ký tự");
            shell_dirty = 1;
            return;
        }
        if(!pass_ok(wifi_pass)) {
            shell_toast("Mật khẩu có ký tự không hỗ trợ");
            shell_dirty = 1;
            return;
        }
        wifi_join_cmd(wifi_sel_ssid, wifi_pass);
        memset(wifi_pass, 0, sizeof(wifi_pass));
        wifi_pass_len = 0;
        vq_settings_sub = 1;
        shell_dirty = 1;
        return;
    }
    if(!ip4_ok(wifi_field)) {
        shell_toast("Địa chỉ không hợp lệ");
        shell_dirty = 1;
        return;
    }
    char *dst = wifi_edit_field == 0 ? wifi_ip :
                wifi_edit_field == 1 ? wifi_mask :
                wifi_edit_field == 2 ? wifi_gw : wifi_dns;
    snprintf(dst, 20, "%s", wifi_field);
    vq_settings_sub = 5;
    shell_dirty = 1;
}

static void wifi_clip_apply(const char *text)
{
    if(vq_settings_sub == 4) return;
    char *buf = kb_buf();
    int *len = kb_lenp();
    int cap = kb_cap();
    for(const char *p = text; p && *p; p++) {
        char c = *p;
        if(c == '\n' || c == '\r' || c == '\t') c = ' ';
        if((unsigned char)c < 32) continue;
        if(*len < cap) { buf[*len] = c; buf[++*len] = 0; }
    }
    shell_dirty = 1;
}

int vq_wifi_voice_apply(const char *text)
{
    if(shell_screen != S_SETTINGS) return 0;
    if(vq_settings_sub == 4) {
        shell_toast("Không dùng giọng nói cho mật khẩu");
        return 1;
    }
    if(vq_settings_sub != 6) return 0;
    wifi_clip_apply(text);
    return 1;
}

static void wifi_kb_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int enc = (int)(intptr_t)u;
    int row = (enc >> 4) & 0xF;
    int idx = enc & 0xF;
    if(row == 15) {
        if(idx == 5) {
            if(vq_settings_sub == 4)
                shell_toast("Không dán vào mật khẩu");
            else
                vq_clip_picker_open(wifi_clip_apply);
        } else if(idx == 6) {
            if(vq_settings_sub == 4)
                shell_toast("Không dùng giọng nói cho mật khẩu");
            else
                vq_kb_voice_toggle();
        }
        return;
    }
    if(row < 0 || row >= 4) return;
    const struct kb_row *r = &kb_rows(wifi_page)[row];
    if(idx >= r->n) return;
    const struct kb_key *k = &r->keys[idx];
    char *buf = kb_buf();
    int *len = kb_lenp();
    int cap = kb_cap();

    switch(k->code) {
    case K_CHAR: {
        char ch = k->label[0];
        if(wifi_shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        if(*len < cap) { buf[*len] = ch; buf[++*len] = 0; }
        break;
    }
    case K_SHIFT:
        wifi_shift = !wifi_shift;
        break;
    case K_BACK:
        if(*len > 0) buf[--*len] = 0;
        break;
    case K_PAGE:
        wifi_page = !wifi_page;
        break;
    case K_SPACE:
        if(*len < cap) { buf[*len] = ' '; buf[++*len] = 0; }
        break;
    case K_ENTER:
        wifi_kb_submit(NULL, NULL);
        return;
    default:        /* VI/emoji/globe: no Telex for passwords and IPs */
        break;
    }
    shell_dirty = 1;
}


/* ---------- actions ---------- */
static void wifi_refresh_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(shell_wifi_on() != 1) {
        shell_toast("Wi-Fi đang tắt");
        shell_dirty = 1;
        return;
    }
    int rc = wifi_kick_scan();
    (void)rc;
    shell_toast("Đang quét...");
    shell_dirty = 1;
}

static void wifi_ap_pick(vqe_node_t *n, void *u)
{
    (void)n;
    int i = (int)(intptr_t)u;
    if(i < 0 || i >= wifi_n) return;
    snprintf(wifi_sel_ssid, sizeof(wifi_sel_ssid), "%s", wifi_list[i].ssid);
    wifi_sel = i;
    /* Connected or saved networks open their details page (connect /
     * disconnect / forget live there), like the system Wi-Fi settings. */
    if(!strcmp(wifi_list[i].ssid, wifi_cur) ||
       wifi_saved_find(wifi_list[i].ssid) >= 0) {
        vq_settings_sub = 2;
        shell_dirty = 1;
        return;
    }
    if(!wifi_list[i].sec) {
        wifi_join_cmd(wifi_list[i].ssid, "-");
        return;
    }
    memset(wifi_pass, 0, sizeof(wifi_pass));
    wifi_pass_len = 0;
    wifi_pass_show = 0;
    wifi_shift = 0;
    wifi_page = 0;
    vq_settings_sub = 4;
    shell_dirty = 1;
}

static void wifi_saved_pick(vqe_node_t *n, void *u)
{
    (void)n;
    int id = (int)(intptr_t)u;
    struct saved_net sv[24];
    int nsv = wifi_saved(sv, 24);
    for(int i = 0; i < nsv; i++)
        if(sv[i].id == id) {
            snprintf(wifi_sel_ssid, sizeof(wifi_sel_ssid), "%s", sv[i].ssid);
            vq_settings_sub = 2;
            shell_dirty = 1;
            return;
        }
}

static void wifi_saved_forget(vqe_node_t *n, void *u)
{
    (void)n;
    int id = (int)(intptr_t)u;
    if(id < 0) {
        shell_toast("Mạng chưa được lưu");
        shell_dirty = 1;
        return;
    }
    char cur[40];
    wifi_current(cur, sizeof(cur));
    int was_connected = wifi_sel_ssid[0] && !strcmp(cur, wifi_sel_ssid);
    char verb[64];
    if(was_connected)
        (void)wifi_cli_ok("disconnect");
    snprintf(verb, sizeof(verb), "remove_network %d", id);
    if(!wifi_cli_ok(verb)) {
        shell_toast("Không thể xóa hồ sơ Wi-Fi");
        shell_dirty = 1;
        return;
    }
    if(!wifi_cli_ok("save_config")) {
        shell_toast("Đã xóa tạm; không lưu được cấu hình mạng");
        shell_dirty = 1;
        return;
    }
    vq_settings_sub = 1;
    shell_toast(was_connected ? "Đã quên và ngắt mạng" : "Đã quên mạng");
    shell_dirty = 1;
}

static void wifi_disc_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_toast(wifi_cli_ok("disconnect") ?
                "Đã ngắt kết nối" : "Không thể ngắt kết nối Wi-Fi");
    shell_dirty = 1;
}

static void wifi_connect_sel(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(wifi_saved_find(wifi_sel_ssid) >= 0 ||
       (wifi_sel >= 0 && wifi_sel < wifi_n && !wifi_list[wifi_sel].sec)) {
        wifi_join_cmd(wifi_sel_ssid, "-");
        vq_settings_sub = 1;
        shell_dirty = 1;
        return;
    }
    memset(wifi_pass, 0, sizeof(wifi_pass));
    wifi_pass_len = 0;
    wifi_pass_show = 0;
    wifi_shift = 0;
    wifi_page = 0;
    vq_settings_sub = 4;
    shell_dirty = 1;
}

static void wifi_eye_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    wifi_pass_show = !wifi_pass_show;
    shell_dirty = 1;
}

static void wifi_field_tap(vqe_node_t *n, void *u)
{
    (void)n;
    wifi_edit_field = (int)(intptr_t)u;
    const char *src = wifi_edit_field == 0 ? wifi_ip :
                      wifi_edit_field == 1 ? wifi_mask :
                      wifi_edit_field == 2 ? wifi_gw : wifi_dns;
    snprintf(wifi_field, sizeof(wifi_field), "%s", src);
    wifi_field_len = (int)strlen(wifi_field);
    wifi_page = 1;
    vq_settings_sub = 6;
    shell_dirty = 1;
}

static void wifi_ipmenu_open(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    wifi_ip_menu = 1;
    shell_dirty = 1;
}

static void wifi_ipmenu_close(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    wifi_ip_menu = 0;
    shell_dirty = 1;
}

static void wifi_ipmenu_pick(vqe_node_t *n, void *u)
{
    (void)n;
    wifi_ip_menu = 0;
    snprintf(wifi_mode, sizeof(wifi_mode), "%s",
             (int)(intptr_t)u ? "static" : "auto");
    shell_dirty = 1;
}

static void wifi_apply_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(shell_wifi_on() != 1) {
        shell_toast("Wi-Fi đang tắt");
        shell_dirty = 1;
        return;
    }
    char cur[40];
    wifi_current(cur, sizeof(cur));
    if(!cur[0]) {
        shell_toast("Chưa kết nối mạng");
        shell_dirty = 1;
        return;
    }
    if(!strcmp(wifi_mode, "auto")) {
        int rc = system("(pkill -f 'udhcpc -i wlan0'; "
                        "/sbin/ip addr flush dev wlan0; "
                        "/sbin/udhcpc -i wlan0 -n -q -t 8 -T 1 "
                        ">/dev/null 2>&1 &)");
        (void)rc;
        shell_toast("Đang lấy IP tự động...");
    } else {
        if(!ip4_ok(wifi_ip) || !ip4_ok(wifi_mask) ||
           !ip4_ok(wifi_gw) || !ip4_ok(wifi_dns)) {
            shell_toast("Địa chỉ không hợp lệ");
            shell_dirty = 1;
            return;
        }
        char cmd[420];
        snprintf(cmd, sizeof(cmd),
                 "(pkill -f 'udhcpc -i wlan0'; "
                 "/sbin/ip addr flush dev wlan0; "
                 "/sbin/ip addr add %s/%d dev wlan0; "
                 "/sbin/ip route replace default via %s dev wlan0; "
                 "printf 'nameserver %s\\n' > /etc/resolv.conf) "
                 ">/dev/null 2>&1",
                 wifi_ip, mask_prefix(wifi_mask), wifi_gw, wifi_dns);
        int rc = system(cmd);
        (void)rc;
        shell_toast("Đã áp dụng IP tĩnh");
    }
    wifi_cfg_save();
    shell_dirty = 1;
}
/* ---------- page: nearby networks ---------- */
static vqe_node_t *wifi_build_main(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, "Wi-Fi", -1);
    wifi_round_btn(root, SW() - SDP(46), SDP(44), SDP(30), "refresh",
                   wifi_refresh_tap, 0);

    vqe_node_t *sheet = root;
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, SDP(134), SW(), SH() - SDP(134));
    sl->flags |= VQE_FLAG_SCROLL | VQE_FLAG_SCROLLBAR;
    settings_view = sl;
    root = sl;

    int x = SDP(16);
    int cw = SW() - SDP(32);
    int y = 0;

    wifi_current(wifi_cur, sizeof(wifi_cur));
    wifi_conn_tick(wifi_cur[0] ? wifi_cur : NULL);
    int on = shell_wifi_on();
    char state[72];
    if(on == 1) {
        if(wifi_cur[0])
            snprintf(state, sizeof(state), "Đang bật · %s", wifi_cur);
        else
            snprintf(state, sizeof(state), "Đang bật");
    } else if(on == 0) {
        snprintf(state, sizeof(state), "Đang tắt");
    } else {
        snprintf(state, sizeof(state), "Không có thiết bị Wi-Fi");
    }

    vq_fill(root, x, y, cw, SDP(96), wifi_card_col(), 255, SDP(18));
    int di = SDP(52);
    vq_fill(root, x + SDP(18), y + SDP(22), di, di, C(0x1A73E8), 255,
            di / 2);
    vq_icon(root, shell_icon_cp("wifi"),
            x + SDP(18) + (di - SDP(26)) / 2,
            y + SDP(22) + (di - SDP(26)) / 2, SDP(26), C(0xFFFFFF));
    vqe_node_t *lab = vq_lab(root, "Wi-Fi", SDP(17), P->ink, VQE_TEXT_LEFT);
    vq_text_in(lab, x + SDP(86), y + SDP(20), cw - SDP(86) - SDP(70),
               SDP(26), VQE_TEXT_LEFT);
    vqe_node_t *st = vq_lab(root, state, SDP(12), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(st, x + SDP(86), y + SDP(52), cw - SDP(86) - SDP(70),
               SDP(20), VQE_TEXT_LEFT);
    {
        int pw = SDP(34), ph = SDP(20);
        int px = x + cw - SDP(18) - pw;
        int py = y + (SDP(96) - ph) / 2;
        vq_fill(root, px, py, pw, ph,
                on == 1 ? C(0x69CD66) :
                (shell_theme_dark ? C(0x39393D) : P->card_hi), 255, ph / 2);
        int kw = ph - SDP(4);
        int kx = on == 1 ? px + pw - kw - SDP(2) : px + SDP(2);
        vq_fill(root, kx, py + SDP(2), kw, kw, C(0xFFFFFF), 255, kw / 2);
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, px - SDP(10), py - SDP(12), pw + SDP(20),
               ph + SDP(24));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_WIFI);
    }

    wifi_n = wifi_scan();
    if(!wifi_n && on == 1) {
        int rc = wifi_kick_scan();
        (void)rc;
    }
    y += SDP(96) + SDP(12);
    int shown = wifi_n > 8 ? 8 : wifi_n;
    int rows = shown ? shown : 1;
    vq_fill(root, x, y, cw, SDP(44) + rows * SDP(40), wifi_card_col(), 255,
            SDP(18));
    int ry = y + SDP(44);
    {
        vqe_node_t *h = vq_lab(root, "Mạng khả dụng", SDP(13), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(h, x + SDP(18), y, cw - SDP(36), SDP(44), VQE_TEXT_LEFT);
    }
    if(!shown) {
        const char *msg = on != 1 ? "Wi-Fi đang tắt" :
                          wifi_n ? "" : "Đang quét...";
        vqe_node_t *none = vq_lab(root, msg, SDP(13), P->ink3,
                                  VQE_TEXT_LEFT);
        vq_text_in(none, x + SDP(18), ry, cw - SDP(36), SDP(40),
                   VQE_TEXT_LEFT);
    } else {
        for(int i = 0; i < shown; i++) {
            unsigned plate = wifi_list[i].sig >= -55 ? 0x1E8E3E :
                             wifi_list[i].sig >= -70 ? 0xE37400 : 0x5F6368;
            int is_cur = !strcmp(wifi_list[i].ssid, wifi_cur);
            int row_y = ry;
            ry = wifi_row(root, x, ry, cw, SDP(40), "wifi", plate,
                          wifi_list[i].ssid,
                          is_cur ? "Đã kết nối" : NULL, 1,
                          i == shown - 1);
            if(wifi_list[i].sec && !is_cur)
                vq_icon(root, shell_icon_cp("lock"),
                        x + cw - SDP(18) - SDP(10) - SDP(16),
                        row_y + (SDP(40) - SDP(12)) / 2, SDP(12), P->ink3);
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, x, row_y, cw, SDP(40));
            vqe_node_set_tap(hit, wifi_ap_pick, (void *)(intptr_t)i);
        }
    }

    y += SDP(44) + rows * SDP(40) + SDP(12);
    vq_fill(root, x, y, cw, SDP(80), wifi_card_col(), 255, SDP(18));
    ry = wifi_row(root, x, y, cw, SDP(40), "wifi", 0x2A8FA8,
                  "Mạng đã lưu", NULL, 1, 0);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x, y, cw, SDP(40));
        vqe_node_set_tap(hit, nav_tap, (void *)(intptr_t)3);
    }
    ry = wifi_row(root, x, ry, cw, SDP(40), "settings", 0x5F6368,
                  "Cài đặt IP",
                  !strcmp(wifi_mode, "static") ? "Thủ công" : "Tự động",
                  1, 1);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x, ry - SDP(40), cw, SDP(40));
        vqe_node_set_tap(hit, nav_tap, (void *)(intptr_t)5);
    }

    vq_toast(sheet);
    return sheet;
}

/* ---------- page: saved networks ---------- */
static vqe_node_t *wifi_build_saved(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, "Mạng đã lưu", 1);

    vqe_node_t *sheet = root;
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, SDP(134), SW(), SH() - SDP(134));
    sl->flags |= VQE_FLAG_SCROLL | VQE_FLAG_SCROLLBAR;
    settings_view = sl;
    root = sl;

    struct saved_net sv[24];
    int n = wifi_saved(sv, 24);
    int x = SDP(16);
    int cw = SW() - SDP(32);
    int y = 0;
    int rows = n ? n : 1;
    vq_fill(root, x, y, cw, SDP(44) + rows * SDP(40), wifi_card_col(), 255,
            SDP(18));
    {
        vqe_node_t *h = vq_lab(root, "Mạng đã lưu", SDP(13), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(h, x + SDP(18), y, cw - SDP(36), SDP(44), VQE_TEXT_LEFT);
    }
    int ry = y + SDP(44);
    if(!n) {
        vqe_node_t *none = vq_lab(root, "Chưa có mạng nào được lưu",
                                  SDP(13), P->ink3, VQE_TEXT_LEFT);
        vq_text_in(none, x + SDP(18), ry, cw - SDP(36), SDP(40),
                   VQE_TEXT_LEFT);
    } else {
        for(int i = 0; i < n; i++) {
            int row_y = ry;
            ry = wifi_row(root, x, ry, cw, SDP(40), "wifi",
                          sv[i].cur ? 0x1E8E3E : 0x5F6368,
                          sv[i].ssid, sv[i].cur ? "Đang dùng" : NULL, 0,
                          i == n - 1);
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, x, row_y, cw - SDP(56), SDP(40));
            vqe_node_set_tap(hit, wifi_saved_pick,
                             (void *)(intptr_t)sv[i].id);
            vqe_node_t *del = vq_lab(root, "×", SDP(20), P->ink2,
                                     VQE_TEXT_CENTER);
            vq_text_in(del, x + cw - SDP(58), row_y, SDP(40), SDP(40),
                       VQE_TEXT_CENTER);
            vqe_node_set_tap(del, wifi_saved_forget,
                             (void *)(intptr_t)sv[i].id);
        }
    }

    vqe_node_t *hint = vq_lab(root, "Nhấn để kết nối · × để quên",
                              SDP(12), P->ink3, VQE_TEXT_CENTER);
    vq_text_in(hint, 0, ry + SDP(8), SW(), SDP(20), VQE_TEXT_CENTER);

    vq_toast(sheet);
    return sheet;
}
/* ---------- connection uptime ---------- */
static void wifi_conn_tick(const char *ssid)
{
    if(!ssid || !ssid[0]) {
        wifi_conn_ssid[0] = 0;
        wifi_conn_t0 = 0;
        return;
    }
    if(strcmp(wifi_conn_ssid, ssid)) {
        snprintf(wifi_conn_ssid, sizeof(wifi_conn_ssid), "%s", ssid);
        wifi_conn_t0 = time(NULL);
    }
}

/* ---------- page: password entry ---------- */
static vqe_node_t *wifi_build_password(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, "Mật khẩu Wi-Fi", 1);

    int land = kb_land();
    int x = SDP(16);
    int cw = (land ? kb_x0() : SW()) - 2 * x;
    int y = land ? SDP(110) : SDP(134);

    vq_fill(root, x, y, cw, SDP(96), wifi_card_col(), 255, SDP(18));
    int di = SDP(52);
    vq_fill(root, x + SDP(18), y + SDP(22), di, di, C(0x1A73E8), 255,
            di / 2);
    vq_icon(root, shell_icon_cp("wifi"),
            x + SDP(18) + (di - SDP(26)) / 2,
            y + SDP(22) + (di - SDP(26)) / 2, SDP(26), C(0xFFFFFF));
    vqe_node_t *lab = vq_lab(root, wifi_sel_ssid, SDP(16), P->ink,
                             VQE_TEXT_LEFT);
    vq_text_in(lab, x + SDP(86), y + SDP(24), cw - SDP(104), SDP(26),
               VQE_TEXT_LEFT);
    vqe_node_t *sub = vq_lab(root, "Nhập mật khẩu để kết nối",
                             SDP(12), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(sub, x + SDP(86), y + SDP(54), cw - SDP(104), SDP(20),
               VQE_TEXT_LEFT);

    int fy = land ? SDP(216) : SDP(248);
    vq_fill(root, x, fy, cw, SDP(54), wifi_card_col(), 255, SDP(14));
    char shown[72];
    if(wifi_pass_show) {
        snprintf(shown, sizeof(shown), "%s", wifi_pass);
    } else {
        int dots = wifi_pass_len > 20 ? 20 : wifi_pass_len;
        int k = 0;
        if(wifi_pass_len > 20) {
            shown[k++] = '.';
            shown[k++] = '.';
            shown[k++] = '.';
        }
        for(int i = 0; i < dots; i++) shown[k++] = '*';
        shown[k] = 0;
    }
    vqe_node_t *pv = vq_lab(root, shown[0] ? shown : "Mật khẩu",
                            SDP(16), shown[0] ? P->ink : P->ink3,
                            VQE_TEXT_LEFT);
    vq_text_in(pv, x + SDP(18), fy, cw - SDP(80), SDP(54), VQE_TEXT_LEFT);
    vq_icon(root, shell_icon_cp("eye"), x + cw - SDP(44),
            fy + (SDP(54) - SDP(20)) / 2, SDP(20),
            wifi_pass_show ? P->accent : P->ink3);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x + cw - SDP(56), fy, SDP(52), SDP(54));
        vqe_node_set_tap(hit, wifi_eye_tap, 0);
    }
    vqe_node_t *hint = vq_lab(root, "Tối thiểu 8 ký tự · lưu để lần sau "
                              "tự kết nối", SDP(12), P->ink3,
                              VQE_TEXT_CENTER);
    vq_text_in(hint, x, fy + SDP(62), cw, SDP(20), VQE_TEXT_CENTER);

    wifi_btn(root, x, land ? SDP(300) : kb_top() - SDP(66), cw, SDP(46),
             "Kết nối",
             0x30D158, 0xFFFFFF, wifi_kb_submit, 0);

    wifi_kb_draw(root, wifi_page, wifi_shift);
    vq_toast(root);
    return root;
}

/* ---------- page: static IP field ---------- */
static vqe_node_t *wifi_build_field(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, wifi_field_name(wifi_edit_field), 5);

    int x = SDP(16);
    int cw = (kb_land() ? kb_x0() : SW()) - 2 * x;
    vqe_node_t *lab = vq_lab(root, "Nhập địa chỉ IPv4", SDP(13), P->ink2,
                             VQE_TEXT_LEFT);
    vq_text_in(lab, x, SDP(142), cw, SDP(24), VQE_TEXT_LEFT);

    int fy = SDP(178);
    vq_fill(root, x, fy, cw, SDP(54), wifi_card_col(), 255, SDP(14));
    vqe_node_t *v = vq_lab(root, wifi_field[0] ? wifi_field : "0.0.0.0",
                           SDP(17), wifi_field[0] ? P->ink : P->ink3,
                           VQE_TEXT_LEFT);
    vq_text_in(v, x + SDP(18), fy, cw - SDP(36), SDP(54), VQE_TEXT_LEFT);

    vqe_node_t *hint = vq_lab(root, "Dùng bàn phím số, OK để xác nhận",
                              SDP(12), P->ink3, VQE_TEXT_CENTER);
    vq_text_in(hint, x, fy + SDP(62), cw, SDP(20), VQE_TEXT_CENTER);

    wifi_kb_draw(root, wifi_page, wifi_shift);
    vq_toast(root);
    return root;
}

/* ---------- page: IP configuration + mode overlay ---------- */
static void wifi_ipmenu_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 150, 0);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, 0, 0, SW(), SH());
        vqe_node_set_tap(hit, wifi_ipmenu_close, 0);
    }

    int px = SDP(36);
    int pw = SW() - SDP(72);
    int py = SDP(320);
    int ph = SDP(196);
    vq_fill(root, px, py, pw, ph, wifi_card_col(), 255, SDP(18));
    vqe_node_t *t = vq_lab(root, "Cấu hình IP", SDP(14), P->ink2,
                           VQE_TEXT_LEFT);
    vq_text_in(t, px + SDP(20), py, pw - SDP(40), SDP(50), VQE_TEXT_LEFT);

    static const char *opt[2] = { "Tự động (DHCP)", "Thủ công (IP tĩnh)" };
    for(int i = 0; i < 2; i++) {
        int ry = py + SDP(50) + i * SDP(56);
        int sel = (!strcmp(wifi_mode, "static")) == i;
        vqe_node_t *l = vq_lab(root, opt[i], SDP(15), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(l, px + SDP(20), ry, pw - SDP(80), SDP(56),
                   VQE_TEXT_LEFT);
        if(sel)
            vq_icon(root, shell_icon_cp("check"), px + pw - SDP(44),
                    ry + (SDP(56) - SDP(18)) / 2, SDP(18), P->accent);
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, px, ry, pw, SDP(56));
        vqe_node_set_tap(hit, wifi_ipmenu_pick, (void *)(intptr_t)i);
        if(i == 0)
            vq_fill(root, px + SDP(16), ry + SDP(55), pw - SDP(32), 1,
                    shell_theme_dark ? C(0x38383A) : P->line,
                    shell_theme_dark ? 255 : 60, 0);
    }
}

static vqe_node_t *wifi_build_ip(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, "Cài đặt IP", 1);

    int x = SDP(16);
    int cw = SW() - SDP(32);
    int y = SDP(134);
    int is_static = !strcmp(wifi_mode, "static");

    vq_fill(root, x, y, cw, SDP(80), wifi_card_col(), 255, SDP(18));
    int ry = wifi_row(root, x, y, cw, SDP(40), "settings", 0x5F6368,
                      "Phương thức", is_static ? "Thủ công" : "Tự động",
                      1, 0);
    wifi_row(root, x, ry, cw, SDP(40), "wifi", 0x2A8FA8,
             "Lấy địa chỉ", is_static ? "Nhập tay" : "DHCP",
             0, 1);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x, y, cw, SDP(80));
        vqe_node_set_tap(hit, wifi_ipmenu_open, 0);
    }

    y += SDP(80) + SDP(12);
    int fy = y;
    if(is_static) {
        static const int fld[4] = { 0, 1, 2, 3 };
        vq_fill(root, x, y, cw, SDP(160), wifi_card_col(), 255, SDP(18));
        for(int i = 0; i < 4; i++) {
            int row_y = y + i * SDP(40);
            int f = fld[i];
            const char *val = f == 0 ? wifi_ip : f == 1 ? wifi_mask :
                              f == 2 ? wifi_gw : wifi_dns;
            wifi_row(root, x, row_y, cw, SDP(40), "wifi", 0x5F6368,
                     wifi_field_name(f), val, 1, i == 3);
            {
                vqe_node_t *hit = vq_nd(root);
                vq_box(hit, x, row_y, cw, SDP(40));
                vqe_node_set_tap(hit, wifi_field_tap,
                                 (void *)(intptr_t)f);
            }
        }
        y += SDP(160) + SDP(14);
    }

    vqe_node_t *note = vq_lab(root, is_static
                              ? "Cấu hình tĩnh được lưu trên thiết bị và "
                                "áp dụng ngay khi kết nối."
                              : "Nhà mạng cấp địa chỉ IP tự động qua DHCP.",
                              SDP(12), P->ink3, VQE_TEXT_LEFT);
    if(note) {
        note->style.wrap = true;
        vq_box(note, x + SDP(4), y, cw - SDP(8), SDP(44));
    }

    y = (is_static ? fy + SDP(160) + SDP(60) : y + SDP(60));
    wifi_btn(root, x, y, cw, SDP(46), "Áp dụng",
             0x30D158, 0xFFFFFF, wifi_apply_tap, 0);

    if(wifi_ip_menu) wifi_ipmenu_draw(root);
    vq_toast(root);
    return root;
}

/* ---------- page: network details ---------- */
static void wifi_forget_sel(vqe_node_t *n, void *u)
{
    char cur[40];
    wifi_current(cur, sizeof(cur));
    const char *ssid = wifi_sel_ssid[0] ? wifi_sel_ssid : cur;
    int id = ssid[0] ? wifi_saved_find(ssid) : -1;
    if(id < 0) {
        shell_toast("Mạng chưa được lưu");
        shell_dirty = 1;
        return;
    }
    wifi_saved_forget(n, (void *)(intptr_t)id);
}

static vqe_node_t *wifi_build_details(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wifi_base(root);
    wifi_hdr(root, "Thông tin mạng", 1);

    struct wifi_info wi;
    wifi_read_info(&wi);
    if(wi.connected) wifi_conn_tick(wi.ssid);

    int x = SDP(16);
    int cw = SW() - SDP(32);
    int y = SDP(118);

    char sec[24];
    {
        const char *flags = NULL;
        for(int i = 0; i < wifi_n; i++)
            if(!strcmp(wifi_list[i].ssid, wi.ssid)) {
                flags = wifi_list[i].flags;
                break;
            }
        wifi_sec_label(flags, wi.keymgmt, sec, sizeof(sec));
    }

    vq_fill(root, x, y, cw, SDP(88), wifi_card_col(), 255, SDP(18));
    int di = SDP(52);
    vq_fill(root, x + SDP(18), y + SDP(18), di, di,
            C(wi.connected ? 0x1E8E3E : 0x5F6368), 255, di / 2);
    vq_icon(root, shell_icon_cp("wifi"),
            x + SDP(18) + (di - SDP(26)) / 2,
            y + SDP(18) + (di - SDP(26)) / 2, SDP(26), C(0xFFFFFF));
    vqe_node_t *nm = vq_lab(root, wifi_sel_ssid[0] ? wifi_sel_ssid :
                            wi.ssid, SDP(16), P->ink, VQE_TEXT_LEFT);
    vq_text_in(nm, x + SDP(86), y + SDP(16), cw - SDP(104), SDP(26),
               VQE_TEXT_LEFT);
    vqe_node_t *st = vq_lab(root,
                            wi.connected ? "Đã kết nối" : "Chưa kết nối",
                            SDP(12), wi.connected ? P->good : P->ink2,
                            VQE_TEXT_LEFT);
    vq_text_in(st, x + SDP(86), y + SDP(48), cw - SDP(104), SDP(20),
               VQE_TEXT_LEFT);

    y += SDP(88) + SDP(12);
    vq_fill(root, x, y, cw, SDP(40) + 7 * SDP(34), wifi_card_col(), 255,
            SDP(18));
    {
        vqe_node_t *h = vq_lab(root, "Kết nối", SDP(13), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(h, x + SDP(18), y, cw - SDP(36), SDP(40), VQE_TEXT_LEFT);
    }
    int ry = y + SDP(40);
    char tmp[48], dur[24];

    ry = wifi_info_row(root, x, ry, cw, "Bảo mật", sec, 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "BSSID",
                       wi.bssid[0] ? wi.bssid : "—", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "MAC thiết bị",
                       wi.devmac[0] ? wi.devmac : "—", 0, 0);
    snprintf(tmp, sizeof(tmp), "%d MHz", wi.freq);
    if(!wi.freq) snprintf(tmp, sizeof(tmp), "—");
    ry = wifi_info_row(root, x, ry, cw, "Tần số", tmp, 0, 0);
    if(wi.sig)
        snprintf(tmp, sizeof(tmp), "%d dBm · %s", wi.sig,
                 wifi_sig_label(wi.sig));
    else
        snprintf(tmp, sizeof(tmp), "—");
    ry = wifi_info_row(root, x, ry, cw, "Tín hiệu", tmp, 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "Tốc độ liên kết",
                       wi.rate[0] ? wi.rate : "—", 0, 0);
    if(wi.connected && wifi_conn_t0)
        wifi_fmt_dur((long)(time(NULL) - wifi_conn_t0), dur, sizeof(dur));
    else
        snprintf(dur, sizeof(dur), "—");
    ry = wifi_info_row(root, x, ry, cw, "Thời gian kết nối", dur, 0, 1);

    y += SDP(40) + 7 * SDP(34) + SDP(12);
    vq_fill(root, x, y, cw, 6 * SDP(34), wifi_card_col(), 255, SDP(18));
    ry = y;
    ry = wifi_info_row(root, x, ry, cw, "Địa chỉ IP",
                       wi.ip[0] ? wi.ip : "—", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "Mặt nạ mạng con",
                       wi.mask[0] ? wi.mask : "—", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "Cổng mặc định",
                       wi.gw[0] ? wi.gw : "—", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "DNS",
                       wi.dns[0] ? wi.dns : "—", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "Trạng thái",
                       wi.connected ? "Đã kết nối" : "Ngắt kết nối", 0, 0);
    ry = wifi_info_row(root, x, ry, cw, "Cấu hình IP",
                       !strcmp(wifi_mode, "static") ? "Thủ công" :
                       "Tự động", 1, 1);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x, ry - SDP(34), cw, SDP(34));
        vqe_node_set_tap(hit, nav_tap, (void *)(intptr_t)5);
    }

    int by = SDP(724);
    int bw = (cw - SDP(12)) / 2;
    if(wi.connected)
        wifi_btn(root, x, by, bw, SDP(42), "Ngắt kết nối",
                 0xFF3B30, 0xFFFFFF, wifi_disc_tap, 0);
    else
        wifi_btn(root, x, by, bw, SDP(42), "Kết nối",
                 0x30D158, 0xFFFFFF, wifi_connect_sel, 0);
    wifi_btn(root, x + bw + SDP(12), by, bw, SDP(42), "Quên mạng",
             shell_theme_dark ? 0x2C2C2E : 0xF2F2F7,
             shell_theme_dark ? 0xFFFFFF : 0xFF3B30,
             wifi_forget_sel, 0);

    vq_toast(root);
    return root;
}

/* ---------- dispatcher ---------- */
#ifdef NOVA_SHELL_HOST
void vq_wifi_host_setup(int sub)
{
    vq_settings_sub = sub;
    if(sub == 4)
        snprintf(wifi_sel_ssid, sizeof(wifi_sel_ssid), "NovaHome");
    if(sub == 2) {
        snprintf(wifi_cur, sizeof(wifi_cur), "NovaHome");
        wifi_n = 2;
        snprintf(wifi_list[0].ssid, sizeof(wifi_list[0].ssid), "NovaHome");
        snprintf(wifi_list[0].flags, sizeof(wifi_list[0].flags),
                 "[WPA2-PSK-CCMP][ESS]");
        wifi_list[0].sig = -52;
        wifi_list[0].sec = 1;
        snprintf(wifi_list[1].ssid, sizeof(wifi_list[1].ssid), "CafeGuest");
        wifi_list[1].sec = 0;
        wifi_list[1].sig = -71;
    }
}
#endif

void vq_wifi_poll(void)
{
    if(shell_wifi_on() != 1) return;
    int rc = wifi_kick_scan();
    (void)rc;
}

vqe_node_t *vq_build_wifi(vqe_node_t *root)
{
    wifi_cfg_load();
    switch(vq_settings_sub) {
    case 2: return wifi_build_details(root);
    case 3: return wifi_build_saved(root);
    case 4: return wifi_build_password(root);
    case 5: return wifi_build_ip(root);
    case 6: return wifi_build_field(root);
    default: return wifi_build_main(root);
    }
}
