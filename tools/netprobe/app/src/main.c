/* NetProbe - QEAPP native network tool (ABI v9).
 *
 * Three panes over the nova-netprobe host daemon (127.0.0.1:19540):
 *   1. CAPTURE - live packet capture: counters, top talkers, recent packets
 *   2. WI-FI   - nl80211 scan and audit: signal, channel, security, WPS
 *   3. BLE     - raw HCI LE scan: advertisers, address type, RSSI, names
 *
 * The module has no libc and no syscall: the daemon does the kernel work and
 * this app reaches it through the host-brokered TCP table (net.internet).
 */
#include "qeaf_api.h"
#include "qeaf_net.h"
#include "qeaf_native_abi.h"

#define AW 720
#define AH 1560
#define DAEMON_PORT 19540

#define RGB565(r, g, b)                                                       \
    ((uint16_t)((((uint16_t)((r)*31u / 255u) & 0x1Fu) << 11) |                \
                (((uint16_t)((g)*63u / 255u) & 0x3Fu) << 5) |                 \
                ((uint16_t)((b)*31u / 255u) & 0x1Fu)))

#define COL_BG     RGB565(10, 16, 24)
#define COL_PANEL  RGB565(20, 30, 42)
#define COL_CARD   RGB565(28, 41, 56)
#define COL_TEXT   RGB565(226, 234, 242)
#define COL_MUTED  RGB565(139, 152, 168)
#define COL_ACCENT RGB565(63, 185, 80)
#define COL_WARN   RGB565(210, 153, 34)
#define COL_ERR    RGB565(248, 81, 73)
#define COL_BLUE   RGB565(88, 166, 255)

#define TAB_CAP  0
#define TAB_WIFI 1
#define TAB_BLE  2

#define MAX_QUEUE 6
#define MAX_LINES 64
#define LINE_LEN  96

static const qeaf_app_api_v6 *g_api;
static void *g_handle;
static uint64_t g_now;

static int g_tab;
static int g_sock = -1;
static int g_open;
static int g_busy;
static int g_last_err;

static char g_cmdq[MAX_QUEUE][128];
static int g_qh, g_qt;

static char g_pending[128];
static char g_rx[6144];
static int g_rxlen;

static char g_lines[MAX_LINES][LINE_LEN];
static int g_nlines;

static char g_sel_if[24];
static int g_capturing;
static uint64_t g_last_poll;

static int sl_len(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void sl_copy(char *dst, const char *src, int cap)
{
    int i = 0;
    while (i + 1 < cap && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void sl_append(char *dst, int cap, const char *src)
{
    int n = sl_len(dst);
    int i = 0;
    while (n + 1 < cap && src[i]) dst[n++] = src[i++];
    dst[n] = 0;
}

static int sl_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int sl_starts(const char *s, const char *p)
{
    while (*p) {
        if (*s++ != *p++) return 0;
    }
    return 1;
}

static int sl_find(const char *s, const char *needle)
{
    int n = sl_len(needle);
    for (int i = 0; s[i]; i++) {
        int k = 0;
        while (k < n && s[i + k] == needle[k]) k++;
        if (k == n) return i;
    }
    return -1;
}

/* Extracts the value of `key=` from a pipe-delimited field line. */
static int kv_get(const char *line, const char *key, char *out, int cap)
{
    int kl = sl_len(key);
    for (int i = 0; line[i]; i++) {
        if ((i == 0 || line[i - 1] == '|' || line[i - 1] == ' ') &&
            sl_starts(line + i, key) && line[i + kl] == '=') {
            int j = 0, k = i + kl + 1;
            while (line[k] && line[k] != '|' && j + 1 < cap) out[j++] = line[k++];
            out[j] = 0;
            return j;
        }
    }
    if (cap > 0) out[0] = 0;
    return 0;
}

/* ---------- daemon link ---------- */

static void q_push(const char *cmd)
{
    if (g_qt - g_qh >= MAX_QUEUE) return;
    sl_copy(g_cmdq[g_qt % MAX_QUEUE], cmd, 128);
    g_qt++;
}

static void lines_clear(void) { g_nlines = 0; }

static void lines_add(const char *s)
{
    if (g_nlines >= MAX_LINES) return;
    sl_copy(g_lines[g_nlines], s, LINE_LEN);
    g_nlines++;
}

static void parse_reply(void)
{
    lines_clear();
    char cur[LINE_LEN];
    int n = 0;
    for (int i = 0; i < g_rxlen; i++) {
        char c = g_rx[i];
        if (c == '\n') {
            cur[n] = 0;
            n = 0;
            if (cur[0] == 0) continue;
            if (sl_eq(cur, "--END")) break;
            lines_add(cur);
        } else if (n + 1 < LINE_LEN) {
            cur[n++] = c;
        }
    }
    for (int i = 0; i < g_nlines; i++) {
        const char *l = g_lines[i];
        if (sl_starts(l, "CAP ")) {
            char v[8] = "";
            if (kv_get(l, "running", v, sizeof(v)) && sl_eq(v, "1")) g_capturing = 1;
            else if (sl_starts(l, "CAP if=")) g_capturing = 0;
        }
    }
}

static void pump_link(void)
{
    if (g_sock <= 0) {
        if (g_qh == g_qt) return;
        g_sock = qeaf_net_open(g_api, QEAF_NET_TCP, "127.0.0.1", DAEMON_PORT);
        g_open = 0;
        g_last_err = 0;
        if (g_sock <= 0) {
            g_last_err = g_sock;
            g_sock = -1;
            g_qh = g_qt;
        }
        return;
    }
    if (!g_open) {
        int st = qeaf_net_state(g_api, g_sock);
        if (st == QEAF_NET_OPEN) {
            g_open = 1;
            return;
        }
        if (st < 0) {
            g_last_err = st;
            qeaf_net_close(g_api, g_sock);
            g_sock = -1;
            return;
        }
        return;
    }
    if (g_busy) {
        int n = qeaf_net_recv(g_api, g_sock, g_rx + g_rxlen, sizeof(g_rx) - g_rxlen - 1);
        if (n > 0) {
            g_rxlen += n;
            g_rx[g_rxlen] = 0;
            if (sl_find(g_rx, "--END\n") >= 0) {
                parse_reply();
                g_busy = 0;
                g_rxlen = 0;
            }
        } else if (n == 0 || (n < 0 && n != QEAF_NET_ERR_AGAIN)) {
            g_last_err = n < 0 ? n : -11;
            qeaf_net_close(g_api, g_sock);
            g_sock = -1;
            g_open = 0;
            g_busy = 0;
            g_rxlen = 0;
        }
        return;
    }
    if (g_qh < g_qt) {
        sl_copy(g_pending, g_cmdq[g_qh % MAX_QUEUE], 128);
        g_qh++;
        int len = sl_len(g_pending);
        g_pending[len] = '\n';
        g_pending[len + 1] = 0;
        int rc = qeaf_net_send(g_api, g_sock, g_pending, (size_t)(len + 1));
        if (rc > 0) {
            g_busy = 1;
            g_rxlen = 0;
        } else if (rc != QEAF_NET_ERR_AGAIN) {
            g_last_err = rc;
            g_qh--;
        }
    }
}

/* ---------- drawing ---------- */

static void fill_rect(int x, int y, int w, int h, uint16_t col)
{
    if (g_api->fill_rounded_rect) g_api->fill_rounded_rect(x, y, w, h, 0, col);
}

static void text(int x, int y, const char *s, uint32_t size, uint16_t fg,
                 uint16_t bg)
{
    if (g_api->draw_text_ex) g_api->draw_text_ex(x, y, s, size, 0, fg, bg);
}

static void text_clip(int x, int y, const char *s, uint32_t size, int maxw,
                      uint16_t fg, uint16_t bg)
{
    char buf[64];
    int cols = maxw / (int)size;
    int i = 0;
    for (; s[i] && i < cols && i < (int)sizeof(buf) - 1; i++) buf[i] = s[i];
    buf[i] = 0;
    text(x, y, buf, size, fg, bg);
}

static void button(int x, int y, int w, int h, const char *label, uint16_t bg,
                   uint16_t fg)
{
    if (g_api->fill_rounded_rect)
        g_api->fill_rounded_rect(x, y, w, h, 16, bg);
    qeaf_text_metrics_t m;
    if (g_api->measure_text && g_api->measure_text(label, 16, &m) == 0)
        text(x + (w - m.width) / 2, y + (h - m.height) / 2, label, 16, fg, bg);
}

static uint16_t sec_color(const char *sec)
{
    if (sl_eq(sec, "OPEN") || sl_eq(sec, "WEP")) return COL_ERR;
    if (sl_eq(sec, "WPA")) return COL_WARN;
    if (sl_eq(sec, "WPA3")) return COL_ACCENT;
    return COL_TEXT;
}

static uint16_t rssi_color(int rssi)
{
    if (rssi > -60) return COL_ACCENT;
    if (rssi > -75) return COL_WARN;
    return COL_ERR;
}

static void draw_bss_line(int y, const char *l)
{
    char ssid[40], bssid[24], ch[8], rssi[8], sec[12], wps[4];
    kv_get(l, "ssid", ssid, sizeof(ssid));
    kv_get(l, "bssid", bssid, sizeof(bssid));
    kv_get(l, "ch", ch, sizeof(ch));
    kv_get(l, "rssi", rssi, sizeof(rssi));
    kv_get(l, "sec", sec, sizeof(sec));
    kv_get(l, "wps", wps, sizeof(wps));
    char head[32];
    int sl = sl_len(ssid);
    int k = 0;
    for (int i = 0; i < sl && i < 21; i++) head[k++] = ssid[i];
    head[k] = 0;
    text(20, y, head, 16, COL_TEXT, COL_BG);
    char right[40];
    char *q = right;
    *q++ = 'c';
    *q++ = 'h';
    *q++ = ' ';
    int i = 0;
    while (ch[i] && q < right + 16) *q++ = ch[i++];
    *q++ = ' ';
    i = 0;
    while (rssi[i] && q < right + 24) *q++ = rssi[i++];
    *q++ = ' ';
    i = 0;
    while (sec[i] && q < right + 34) *q++ = sec[i++];
    *q = 0;
    text(330, y, right, 16, sec_color(sec), COL_BG);
    if (sl_eq(wps, "1")) text(600, y, "WPS", 16, COL_WARN, COL_BG);
}

static void draw_dev_line(int y, const char *l)
{
    char addr[24], name[40], rssi[8], typ[4];
    kv_get(l, "addr", addr, sizeof(addr));
    kv_get(l, "name", name, sizeof(name));
    kv_get(l, "rssi", rssi, sizeof(rssi));
    kv_get(l, "type", typ, sizeof(typ));
    int rv = 0;
    int neg = 0, k = 0;
    if (rssi[0] == '-') { neg = 1; k = 1; }
    for (; rssi[k]; k++) rv = rv * 10 + (rssi[k] - '0');
    if (neg) rv = -rv;
    text(20, y, addr, 16, COL_TEXT, COL_BG);
    text(330, y, sl_eq(name, "-") ? "(no name)" : name, 16,
         sl_eq(name, "-") ? COL_MUTED : COL_TEXT, COL_BG);
    text(600, y, rssi, 16, rssi_color(rv), COL_BG);
}

static void draw_screen(void)
{
    fill_rect(0, 0, AW, AH, COL_BG);

    text(24, 34, "NetProbe", 32, COL_TEXT, COL_BG);
    char status[80];
    if (g_sock > 0 && g_open)
        sl_copy(status, "daemon 127.0.0.1:19540 connected", sizeof(status));
    else if (g_sock > 0)
        sl_copy(status, "daemon connecting...", sizeof(status));
    else if (g_last_err)
        sl_copy(status, "daemon down - start nova-netprobe", sizeof(status));
    else
        sl_copy(status, "idle", sizeof(status));
    text(24, 78, status, 16, (g_sock > 0 && g_open) ? COL_ACCENT : COL_WARN, COL_BG);

    static const char *TAB_NAMES[3] = { "1 CAPTURE", "2 WI-FI", "3 BLE" };
    for (int i = 0; i < 3; i++) {
        int x = 12 + i * 236;
        uint16_t bg = (i == g_tab) ? COL_BLUE : COL_PANEL;
        if (g_api->fill_rounded_rect) g_api->fill_rounded_rect(x, 116, 224, 64, 16, bg);
        qeaf_text_metrics_t m;
        if (g_api->measure_text && g_api->measure_text(TAB_NAMES[i], 16, &m) == 0)
            text(x + (224 - m.width) / 2, 140, TAB_NAMES[i], 16, COL_TEXT, bg);
    }

    int y = 200;
    if (g_nlines == 0) {
        text(24, y, "no data yet - press an action button", 16, COL_MUTED, COL_BG);
    }
    for (int i = 0; i < g_nlines && y < 1370; i++) {
        const char *l = g_lines[i];
        if (sl_starts(l, "BSS ")) {
            draw_bss_line(y, l);
        } else if (sl_starts(l, "DEV ")) {
            draw_dev_line(y, l);
        } else if (sl_starts(l, "ERR")) {
            text_clip(20, y, l, 16, 680, COL_ERR, COL_BG);
        } else if (sl_starts(l, "IF ")) {
            uint16_t col = (g_sel_if[0] && sl_find(l, g_sel_if) >= 0) ? COL_ACCENT : COL_TEXT;
            text_clip(20, y, l, 16, 680, col, COL_BG);
        } else if (sl_starts(l, "PROTO") || sl_starts(l, "TOP ")) {
            text_clip(20, y, l, 16, 680, COL_MUTED, COL_BG);
        } else if (sl_starts(l, "PKT ")) {
            text_clip(20, y, l, 16, 680, COL_TEXT, COL_BG);
        } else if (sl_starts(l, "CAP ")) {
            text_clip(20, y, l, 16, 680, COL_BLUE, COL_BG);
        } else if (sl_starts(l, "WIFI")) {
            text_clip(20, y, l, 16, 680, COL_BLUE, COL_BG);
        } else {
            text_clip(20, y, l, 16, 680, COL_TEXT, COL_BG);
        }
        y += 20;
    }

    static const char *CAP_BTNS[3] = { "IFACES", "START", "STOP" };
    static const char *WIFI_BTNS[3] = { "INFO", "SCAN", "-" };
    static const char *BLE_BTNS[3] = { "INFO", "SCAN 6s", "-" };
    static const uint16_t BTN_BG[5] = { 0, 0, 0, 0, 0 };
    (void)BTN_BG;
    const char **names = CAP_BTNS;
    if (g_tab == TAB_WIFI) names = WIFI_BTNS;
    else if (g_tab == TAB_BLE) names = BLE_BTNS;
    for (int i = 0; i < 3; i++) {
        int x = 12 + i * 236;
        uint16_t bg = COL_PANEL;
        if (g_tab == TAB_CAP && i == 1 && g_capturing) bg = COL_ACCENT;
        if (names[i][0] == '-' ) continue;
        button(x, 1400, 224, 84, names[i], bg, COL_TEXT);
    }
    if (g_tab == TAB_CAP) {
        char sel[64];
        sl_copy(sel, "capture on: ", sizeof(sel));
        if (g_sel_if[0]) sl_append(sel, sizeof(sel), g_sel_if);
        else sl_append(sel, sizeof(sel), "(tap an IF row)");
        text(20, 1340, sel, 16, COL_MUTED, COL_BG);
    }
}

/* ---------- lifecycle ---------- */

void *create(const qeaf_app_api_v6 *api)
{
    if (!api || !qeaf_api_v9(api)) return 0;
    g_api = api;
    return (void *)&g_api;
}

int start(void *handle)
{
    g_handle = handle;
    (void)g_handle;
    if (g_api->request_permission)
        g_api->request_permission("net.internet");
    q_push("PING");
    q_push("IFACES");
    return 0;
}

int stop(void *handle)
{
    (void)handle;
    if (g_sock > 0) {
        qeaf_net_close(g_api, g_sock);
        g_sock = -1;
        g_open = 0;
    }
    return 0;
}

void destroy(void *handle)
{
    (void)handle;
    g_api = 0;
}

int on_tick(void *handle, uint64_t now_ms, uint32_t dt_ms)
{
    (void)handle;
    (void)dt_ms;
    g_now = now_ms;
    pump_link();
    if (g_tab == TAB_CAP && g_capturing && !g_busy && g_qh == g_qt &&
        g_now - g_last_poll > 900) {
        g_last_poll = g_now;
        q_push("CAP STAT");
    }
    draw_screen();
    return 0;
}

void on_input(void *handle, const qeaf_input_event_t *ev)
{
    (void)handle;
    if (!ev || ev->type != QEAF_INPUT_TOUCH || !ev->pressed) return;
    int x = ev->x, y = ev->y;
    if (y >= 116 && y < 180) {
        int t = x / 236;
        if (t >= 0 && t < 3 && t != g_tab) {
            g_tab = t;
            g_last_poll = 0;
            if (t == TAB_WIFI) q_push("WIFI");
            if (t == TAB_BLE) q_push("BLE");
            if (t == TAB_CAP) q_push("IFACES");
        }
        return;
    }
    if (y >= 200 && y < 1370 && g_tab == TAB_CAP) {
        int idx = (y - 200) / 20;
        if (idx >= 0 && idx < g_nlines && sl_starts(g_lines[idx], "IF ")) {
            char nm[24];
            /* "IF name up=..." - take the token after "IF " */
            const char *l = g_lines[idx] + 3;
            int i = 0;
            while (l[i] && l[i] != ' ' && i < 23) {
                nm[i] = l[i];
                i++;
            }
            nm[i] = 0;
            sl_copy(g_sel_if, nm, sizeof(g_sel_if));
        }
        return;
    }
    if (y >= 1400) {
        int b = x / 236;
        if (g_tab == TAB_CAP) {
            if (b == 0) q_push("IFACES");
            else if (b == 1 && g_sel_if[0]) {
                char cmd[64];
                sl_copy(cmd, "CAP START ", sizeof(cmd));
                sl_append(cmd, sizeof(cmd), g_sel_if);
                q_push(cmd);
            } else if (b == 2) {
                q_push("CAP STOP");
                g_capturing = 0;
            }
        } else if (g_tab == TAB_WIFI) {
            if (b == 0) q_push("WIFI");
            else if (b == 1) q_push("WIFI SCAN");
        } else {
            if (b == 0) q_push("BLE");
            else if (b == 1) q_push("BLE SCAN 6");
        }
    }
}
