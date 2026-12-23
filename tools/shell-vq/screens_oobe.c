#include "shell_vq.h"
#include "screens.h"
#include "feedback_vq.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* First-boot setup wizard and the shared 4-digit PIN keypad, ported from
 * tools/launcher/launcher.c to the VQE shell. */

enum { OB_WELCOME, OB_LANG, OB_REGION, OB_LAYOUT, OB_TZ, OB_NET, OB_UPD,
       OB_IDENT, OB_PIN, OB_RESTORE, OB_PRIVACY, OB_DONE };

static const char *ob_titles[] = {
    "Welcome", "Language", "Region", "Keyboard layout", "Time zone",
    "Network", "Updates and licenses", "Sign in", "Secure your device",
    "Restore backup", "Privacy", "Done"
};
static const char *ob_langs[] = { "English", "Tiếng Việt", "中文", "日本語" };
static const char *ob_regions[] = { "Vietnam", "United States", "China",
                                    "Japan", "India", "European Union" };
static const char *ob_layouts[] = { "QWERTY", "AZERTY", "QWERTZ" };
static const char *ob_priv_txt[] = { "Diagnostic data", "Location services",
                                     "Ads and personalization",
                                     "Device linking" };

static const struct { const char *name, *tz; } ob_tzs[] = {
    { "Vietnam GMT+7", "ICT-7" },
    { "UTC GMT+0", "UTC0" },
    { "China GMT+8", "CST-8" },
    { "Japan GMT+9", "JST-9" },
    { "India GMT+5:30", "IST-5:30" },
    { "Europe GMT+1", "CET-1" },
    { "US East GMT-5", "EST5" },
    { "US West GMT-8", "PST8" },
};

int vq_oobe_wifi;

static int ob_active;
static int ob_step, ob_lang, ob_region, ob_layout, ob_tzi;
static int ob_priv_on[4];
static char ob_pin[5], ob_first[5];
static int ob_len, ob_stage;

static char pin_cached[65];
static char lock_pin[5];
static int lock_len;
static time_t lock_bad_until;

/* Shared density: short-side dp with the display-zoom setting applied. */
static int ob_dp(int v)
{
    return SDP(v);
}

#define OB_M ob_dp(16)

/* ---------- drawing helpers ---------- */
static vqe_node_t *ob_text(vqe_node_t *p, const char *s, int ts, vqe_color_t c,
                           int x, int y, int w, int align)
{
    vqe_node_t *n = vq_lab(p, s, ts * 16, c, align);
    if(!n) return NULL;
    int lh = vqe_font_line_height(n->font);
    vq_text_in(n, x, y, w, lh, align);
    return n;
}

static vqe_node_t *ob_center(vqe_node_t *p, const char *s, int ts,
                             vqe_color_t c, int y)
{
    return ob_text(p, s, ts, c, 0, y, SW(), VQE_TEXT_CENTER);
}

static vqe_node_t *ob_panel(vqe_node_t *p, int x, int y, int w, int h,
                            vqe_color_t fill, vqe_color_t border)
{
    vqe_node_t *n = vq_fill(p, x, y, w, h, fill, 255, ob_dp(14));
    n->style.border = border;
    n->style.border_opa = 130;
    n->style.border_w = 2;
    return n;
}

static void ob_button(vqe_node_t *p, int x, int y, int w, int h,
                      const char *label, int primary)
{
    const shell_pal_t *P = pal();
    ob_panel(p, x, y, w, h, primary ? P->accent : P->card,
             primary ? P->accent : P->line);
    vqe_node_t *t = vq_lab(p, label, 48, primary ? P->on_accent : P->ink2,
                           VQE_TEXT_CENTER);
    if(!t) return;
    int lh = vqe_font_line_height(t->font);
    vq_text_in(t, x, y + (h - lh) / 2, w, lh, VQE_TEXT_CENTER);
}

static uint32_t ob_rgb(vqe_color_t c)
{
    return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

/* Tap feedback for the wizard's card-like options and buttons, which are
 * drawn directly instead of being clickable VQE nodes. */
static void ob_feedback(int x, int y, int w, int h, int radius,
                        vqe_color_t base, int tap_x, int tap_y)
{
    vq_feedback_region(x, y, w, h, radius, ob_rgb(base), tap_x, tap_y,
                       vq_feedback_now_ms(), vq_shell_view_id());
}

static void ob_title(vqe_node_t *p, const char *t)
{
    const shell_pal_t *P = pal();
    ob_center(p, t, 5, P->ink, ob_dp(88));
    vq_fill(p, (SW() - ob_dp(56)) / 2, ob_dp(168), ob_dp(56), ob_dp(3),
            P->accent, 255, ob_dp(1));
}

static void ob_btn_geo(int *bx, int *by, int *bw, int *bh)
{
    *bw = ob_dp(140);
    *bh = ob_dp(56);
    *by = SH() - ob_dp(148);
    *bx = SW() - OB_M - *bw;
}

static void ob_list_geo(int n, int *cols, int *rh, int *gap, int *y0,
                        int *colw)
{
    *cols = n > 4 ? 2 : 1;
    *rh = ob_dp(52);
    *gap = ob_dp(8);
    *y0 = ob_dp(210);
    *colw = (SW() - 2 * OB_M - (*cols - 1) * ob_dp(12)) / *cols;
}

static void ob_radio(vqe_node_t *p, int cx, int cy, int sel)
{
    const shell_pal_t *P = pal();
    int r = ob_dp(9);
    vq_fill(p, cx - r, cy - r, 2 * r, 2 * r, sel ? P->accent : P->ink3, 255, r);
    if(sel) {
        int ir = r / 2;
        vq_fill(p, cx - ir, cy - ir, 2 * ir, 2 * ir, P->sheet, 255, ir);
    }
}

static void ob_switch(vqe_node_t *p, int x, int y, int on)
{
    const shell_pal_t *P = pal();
    int h = ob_dp(28), w = ob_dp(52), r = h / 2;
    vq_fill(p, x, y, w, h, on ? P->accent : P->card_hi, 255, r);
    int kr = r - ob_dp(3);
    int kx = on ? x + w - r : x + r;
    vq_fill(p, kx - kr, y + r - kr, 2 * kr, 2 * kr, C(0xFFFFFF), 255, kr);
}

/* ---------- state files ---------- */
static void ob_save(const char *name, const char *val)
{
    char p[128];
    mkdir("/opt/state", 0755);
    snprintf(p, sizeof(p), "/opt/state/%s", name);
    FILE *f = fopen(p, "w");
    if(f) {
        fprintf(f, "%s\n", val);
        fclose(f);
    }
}

static void ob_save_int(const char *name, int v)
{
    char b[16];
    snprintf(b, sizeof(b), "%d", v);
    ob_save(name, b);
}

static int ob_backups(void)
{
    int n = 0;
    const char *dirs[] = { "/opt/backups", "/mnt/sdcard" };
    for(int d = 0; d < 2; d++) {
        DIR *dp = opendir(dirs[d]);
        if(!dp) continue;
        struct dirent *e;
        while((e = readdir(dp)))
            if(strstr(e->d_name, ".nova-backup")) n++;
        closedir(dp);
    }
    return n;
}

static int ob_tz_count(void)
{
    return (int)(sizeof(ob_tzs) / sizeof(ob_tzs[0]));
}

static int ob_tz_current(void)
{
    int i = nv_read_int("/opt/state/tzi", 0);
    if(i < 0 || i >= ob_tz_count()) i = 0;
    return i;
}

static void ob_tz_set(int i)
{
    if(i < 0 || i >= ob_tz_count()) i = 0;
    ob_save_int("tzi", i);
    ob_save("tz", ob_tzs[i].tz);
    setenv("TZ", ob_tzs[i].tz, 1);
    tzset();
    shell_dirty = 1;
}

/* ---------- SHA-256 for the device PIN ---------- */
static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_hex(const char *s, char out[65])
{
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint8_t msg[64];
    size_t n = strlen(s);
    if(n > 55) n = 55;
    memcpy(msg, s, n);
    msg[n] = 0x80;
    memset(msg + n + 1, 0, 63 - n);
    uint64_t bits = (uint64_t)n * 8;
    for(int i = 0; i < 8; i++)
        msg[63 - i] = (uint8_t)(bits >> (8 * i));
    uint32_t w[64];
    for(int i = 0; i < 16; i++)
        w[i] = (uint32_t)msg[i * 4] << 24 | (uint32_t)msg[i * 4 + 1] << 16 |
               (uint32_t)msg[i * 4 + 2] << 8 | msg[i * 4 + 3];
    for(int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5],
             g = h[6], hh = h[7];
    for(int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + k[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    for(int i = 0; i < 8; i++)
        sprintf(out + i * 8, "%08x", h[i]);
}

/* ---------- shared 4-digit PIN keypad (light Material template) ---------- */
static void pinpad_geo(int *x0, int *y0, int *bw, int *bh, int *gx, int *gy)
{
    vq_keypad_geo(x0, y0, bw, bh, gx, gy);
}

static void pinpad_draw(vqe_node_t *p)
{
    static const char *keys[12] = { "1", "2", "3", "4", "5", "6",
                                    "7", "8", "9", "", "0", "" };
    static const char *subs[12] = { "", "ABC", "DEF", "GHI", "JKL", "MNO",
                                    "PQRS", "TUV", "WXYZ", "", "+", "" };
    int x0, y0, bw, bh, gx, gy;
    pinpad_geo(&x0, &y0, &bw, &bh, &gx, &gy);
    for(int i = 0; i < 12; i++) {
        if(i == 9) continue;           /* blank bottom-left slot */
        int cx = x0 + (i % 3) * (bw + gx);
        int cy = y0 + (i / 3) * (bh + gy);
        if(i == 11) {
            vq_key_icon(p, cx, cy, bw, bh, shell_icon_cp("backspace"), 0);
        } else {
            vq_key_digit(p, cx, cy, bw, bh, keys[i], subs[i], i == 0);
        }
    }
}

/* digit 0-9, -1 delete, -2 empty slot, -3 miss */
static int pinpad_hit(int x, int y)
{
    int x0, y0, bw, bh, gx, gy;
    pinpad_geo(&x0, &y0, &bw, &bh, &gx, &gy);
    for(int i = 0; i < 12; i++) {
        int cx = x0 + (i % 3) * (bw + gx);
        int cy = y0 + (i / 3) * (bh + gy);
        if(x < cx || x >= cx + bw || y < cy || y >= cy + bh) continue;
        if(i == 9) return -2;           /* bottom-left empty slot */
        vq_keypad_feedback(x, y);
        if(i == 11) return -1;          /* bottom-right backspace */
        return i == 10 ? 0 : i + 1;
    }
    return -3;
}

/* "total" dots follow the passcode length of the tier being entered: 4, 6 or
 * 8 digits, laid out around the centre and thinned out for 8 so the row still
 * fits the screen. */
void vq_pin_dots_draw(vqe_node_t *p, int cx, int y, int filled, int bad,
                      int total)
{
    if(total < 4) total = 4;
    if(total > 8) total = 8;
    int r = ob_dp(total > 6 ? 7 : 8);
    if(r < 4) r = 4;
    int step = ob_dp(total > 6 ? 26 : 34);
    int start = cx - (total - 1) * step / 2;
    uint32_t ink = shell_theme_dark ? 0xF2F2F5u : 0x1C1C1Cu;
    uint32_t edge = shell_theme_dark ? 0x5A5A60u : 0xB3B3AEu;
    for(int i = 0; i < total; i++) {
        int x = start + i * step;
        if(i < filled) {
            vq_fill(p, x - r, y - r, 2 * r, 2 * r,
                    bad ? C(0xD9433E) : C(ink), 255, r);
        } else {
            vqe_node_t *n = vq_nd(p);
            vq_box(n, x - r, y - r, 2 * r, 2 * r);
            n->style.radius = (int16_t)r;
            n->style.bg_opa = 0;
            n->style.border = C(edge);
            n->style.border_opa = 255;
            n->style.border_w = 3;
        }
    }
}

static void pin_dots(vqe_node_t *p, int cx, int y, int filled, int bad)
{
    vq_pin_dots_draw(p, cx, y, filled, bad, vq_pin_length(1));
}

/* ---------- PIN storage shared with the lock screen ----------
 * Three tiers of passcode: tier 1 unlocks the device, tiers 2 and 3 are the
 * extra layers a high-security app can demand on top of tier 1.  Each tier
 * keeps its own hash and its own digit count (4, 6 or 8). */
static void pin_path_tier(int tier, char *out, size_t n)
{
    const char *d = getenv("NOVA_FACEID_DIR");
    if(!d || !*d) d = "/opt/state";
    mkdir(d, 0755);
    const char *name = tier == 2 ? "pin2_sha256"
                     : tier == 3 ? "pin3_sha256" : "pin_sha256";
    snprintf(out, n, "%s/%s", d, name);
}

static void pin_path(char *out, size_t n) { pin_path_tier(1, out, n); }

static void pin_len_path(int tier, char *out, size_t n)
{
    const char *d = getenv("NOVA_FACEID_DIR");
    if(!d || !*d) d = "/opt/state";
    mkdir(d, 0755);
    const char *name = tier == 2 ? "pin2_len" : tier == 3 ? "pin3_len" : "pin_len";
    snprintf(out, n, "%s/%s", d, name);
}

int vq_pin_length(int tier)
{
    int dflt = tier == 3 ? 8 : tier == 2 ? 6 : 4;
    char p[256];
    pin_len_path(tier, p, sizeof(p));
    int v = nv_read_int(p, dflt);
    return v == 6 || v == 8 ? v : 4;
}

int vq_pin_length_cycle(void)
{
    int next = vq_pin_length(1) == 4 ? 6 : vq_pin_length(1) == 6 ? 8 : 4;
    char p[256];
    pin_len_path(1, p, sizeof(p));
    FILE *f = fopen(p, "w");
    if(f) {
        fprintf(f, "%d\n", next);
        fclose(f);
    }
    /* A hash of the old length can never match again. */
    char h[256];
    pin_path_tier(1, h, sizeof(h));
    unlink(h);
    pin_cached[0] = 0;
    lock_len = 0;
    return next;
}

int vq_pin_tier_set(int tier)
{
    char p[256];
    pin_path_tier(tier, p, sizeof(p));
    char b[80] = "";
    nv_read_str(p, b, sizeof(b));
    return b[0] != 0;
}

void vq_pin_tier_clear(int tier)
{
    char p[256];
    pin_path_tier(tier, p, sizeof(p));
    unlink(p);
    if(tier == 1) pin_cached[0] = 0;
}

int vq_pin_tiers(void)
{
    int n = 1;
    if(vq_pin_tier_set(2)) n = 2;
    if(vq_pin_tier_set(3)) n = 3;
    return n;
}

int vq_pin_tier_check(int tier, const char *pin)
{
    if(!pin) return 0;
    char p[256], b[80] = "";
    pin_path_tier(tier, p, sizeof(p));
    nv_read_str(p, b, sizeof(b));
    if(!b[0]) return 0;
    char hex[65];
    sha256_hex(pin, hex);
    return !strcmp(hex, b);
}

void vq_pin_tier_set_new(int tier, const char *pin)
{
    if(!pin) return;
    char hex[65], p[256];
    sha256_hex(pin, hex);
    pin_path_tier(tier, p, sizeof(p));
    FILE *f = fopen(p, "w");
    if(f) {
        fprintf(f, "%s\n", hex);
        fclose(f);
    }
    pin_len_path(tier, p, sizeof(p));
    f = fopen(p, "w");
    if(f) {
        fprintf(f, "%d\n", (int)strlen(pin));
        fclose(f);
    }
    if(tier == 1) {
        snprintf(pin_cached, sizeof(pin_cached), "%s", hex);
        lock_len = 0;
        lock_bad_until = 0;
    }
}

static void pin_sync(void)
{
    char p[256], b[80] = "";
    pin_path(p, sizeof(p));
    nv_read_str(p, b, sizeof(b));
    snprintf(pin_cached, sizeof(pin_cached), "%s", b);
}

int vq_pin_check(const char *pin) { return vq_pin_tier_check(1, pin); }

void vq_pin_set_new(const char *pin) { vq_pin_tier_set_new(1, pin); }

void vq_pin_clear(void)
{
    char p[256];
    pin_path(p, sizeof(p));
    unlink(p);
    pin_cached[0] = 0;
    lock_len = 0;
    lock_bad_until = 0;
}

int vq_lock_pin_len(void) { return lock_len; }
int vq_lock_pin_need(void) { return vq_pin_length(1); }
void vq_pinpad_draw(vqe_node_t *root) { pinpad_draw(root); }
int vq_pinpad_hit(int x, int y) { return pinpad_hit(x, y); }
void vq_pinpad_dots(vqe_node_t *root, int cx, int y, int filled, int bad,
                    int total)
{
    vq_pin_dots_draw(root, cx, y, filled, bad, total);
}

int vq_lock_pin_set(void)
{
    pin_sync();
    return pin_cached[0] != 0;
}

int vq_lock_pin_bad(void)
{
    return lock_bad_until && time(NULL) < lock_bad_until;
}

/* returns 0 = not consumed, 1 = consumed, 2 = unlocked */
int vq_lock_pin_tap(int x, int y)
{
    if(!vq_lock_pin_set()) return 0;
    int d = pinpad_hit(x, y);
    if(d == -1) {
        if(lock_len > 0) lock_len--;
        shell_dirty = 1;
        return 1;
    }
    if(d < 0) return 1;
    int need = vq_pin_length(1);
    if(lock_len < need) lock_pin[lock_len++] = (char)('0' + d);
    if(lock_len == need) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%.*s", lock_len, lock_pin);
        lock_len = 0;
        if(vq_pin_check(buf)) {
            lock_bad_until = 0;
            shell_dirty = 1;
            return 2;
        }
        lock_bad_until = time(NULL) + 2;
    }
    shell_dirty = 1;
    return 1;
}

void vq_pin_lock_layer(vqe_node_t *root)
{
    int bad = vq_lock_pin_bad();
    if(SW() > SH()) {
        int lw = SW() / 2;
        ob_center(root, "Nhập mật mã", 4,
                  shell_theme_dark ? C(0xF2F2F5) : C(0x171717),
                  SH() * 24 / 100);
        if(bad)
            ob_center(root, "Sai mật mã - thử lại", 2, C(0xD9433E),
                      SH() * 24 / 100 + ob_dp(26));
        pin_dots(root, lw / 2, SH() * 36 / 100, lock_len, bad);
    } else {
        ob_center(root, "Nhập mật mã", 4,
                  shell_theme_dark ? C(0xF2F2F5) : C(0x171717),
                  SH() * 31 / 100);
        if(bad)
            ob_center(root, "Sai mật mã - thử lại", 2, C(0xD9433E),
                      SH() * 31 / 100 + ob_dp(26));
        pin_dots(root, SW() / 2, SH() * 40 / 100, lock_len, bad);
    }
    pinpad_draw(root);
}

/* ---------- wizard flow ---------- */
static void ob_finish(void)
{
    ob_save("oobe_done", "1");
    ob_active = 0;
    shell_screen = S_HOME;
    shell_dirty = 1;
}

static void ob_advance(void)
{
    switch(ob_step) {
    case OB_LANG:
        ob_save("lang", ob_langs[ob_lang]);
        ob_save_int("kb_vi", ob_lang == 1);
        break;
    case OB_REGION:
        ob_save("region", ob_regions[ob_region]);
        break;
    case OB_LAYOUT:
        ob_save("kb_layout", ob_layouts[ob_layout]);
        break;
    case OB_TZ:
        ob_tz_set(ob_tzi);
        break;
    case OB_UPD:
        ob_save("license_ack", "1");
        break;
    case OB_IDENT:
        ob_save("owner", "local");
        break;
    case OB_PRIVACY:
        ob_save_int("diag", ob_priv_on[0]);
        ob_save_int("location", ob_priv_on[1]);
        ob_save_int("persona", ob_priv_on[2]);
        ob_save_int("devlink", ob_priv_on[3]);
        break;
    }
    ob_step++;
    shell_dirty = 1;
}

void vq_oobe_begin(void)
{
    ob_active = 1;
    ob_step = OB_WELCOME;
    ob_lang = ob_region = ob_layout = 0;
    ob_tzi = ob_tz_current();
    memset(ob_priv_on, 0, sizeof(ob_priv_on));
    ob_priv_on[0] = 1;
    ob_len = ob_stage = 0;
    ob_pin[0] = ob_first[0] = 0;
    vq_oobe_wifi = 0;
    pin_sync();
    shell_screen = S_OOBE;
    shell_dirty = 1;
}

#ifdef NOVA_SHELL_HOST
void vq_oobe_host_pin(int stage)
{
    vq_oobe_begin();
    ob_step = OB_PIN;
    ob_stage = stage ? 1 : 0;
    ob_len = 2;
    ob_pin[0] = '1';
    ob_pin[1] = '2';
    ob_pin[2] = 0;
    shell_dirty = 1;
}
#endif

int vq_oobe_active(void)
{
    return ob_active;
}

int vq_oobe_step(void)
{
    return ob_step;
}

void vq_oobe_back(void)
{
    if(!ob_active) return;
    if(ob_step > OB_WELCOME) ob_step--;
    shell_dirty = 1;
}

static void ob_net_strings(char *l1, int n1, char *l2, int n2, int *linked)
{
    char ssid[64] = "", ip[32] = "";
    int wifi = 0;
    FILE *f = popen("/sbin/wpa_cli -i wlan0 status 2>/dev/null", "r");
    if(f) {
        char line[128];
        while(fgets(line, sizeof(line), f)) {
            char *nl = strpbrk(line, "\r\n");
            if(nl) *nl = 0;
            if(!strncmp(line, "ssid=", 5)) {
                snprintf(ssid, sizeof(ssid), "%s", line + 5);
            } else if(!strncmp(line, "wpa_state=", 10)) {
                wifi = !strcmp(line + 10, "COMPLETED");
            }
        }
        pclose(f);
    }
    f = popen("/sbin/ip -4 addr show wlan0 2>/dev/null", "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            char *p = strstr(line, "inet ");
            if(!p) continue;
            char a[24] = "";
            if(sscanf(p + 5, "%23s", a) == 1) {
                char *sl = strchr(a, '/');
                if(sl) *sl = 0;
                snprintf(ip, sizeof(ip), "%s", a);
            }
            break;
        }
        pclose(f);
    }
    if(wifi && ssid[0])
        snprintf(l1, n1, "Wi-Fi: %s", ssid);
    else
        snprintf(l1, n1, "Wi-Fi: not connected");

    char op[24] = "";
    nv_read_str("/sys/class/net/rndis0/operstate", op, sizeof(op));
    int usb = !strcmp(op, "up");
    if(!usb) {
        nv_read_str("/sys/class/net/usb0/operstate", op, sizeof(op));
        usb = !strcmp(op, "up");
    }
    if(wifi && ip[0])
        snprintf(l2, n2, "IP address: %s", ip);
    else if(usb)
        snprintf(l2, n2, "USB network: connected");
    else
        snprintf(l2, n2, "Connect now or later; updates need a network");
    if(linked) *linked = wifi && ssid[0];
}

vqe_node_t *vq_build_oobe(vqe_node_t *root)
{
    const shell_pal_t *P = pal();

    if(ob_step == OB_PIN) {
        vq_light_bg(root);
        vq_light_handle(root, SDP(14));
        ob_text(root, "Skip", 3, C(0x2E9B4B), 0, SDP(28), SW() - OB_M,
                VQE_TEXT_RIGHT);
        ob_center(root, ob_stage == 0 ? "Choose a 4-digit PIN"
                                      : "Confirm your PIN",
                  5, C(0x171717), SDP(170));
        ob_center(root, "Used to unlock the screen. Skip to continue without one.",
                  2, C(0x6E6E6E), SDP(202));
        pin_dots(root, SW() / 2, SDP(320), ob_len, 0);
        pinpad_draw(root);
        vq_toast(root);
        return root;
    }

    vq_fill(root, 0, 0, SW(), SH(), P->sheet, 255, 0);

    if(ob_step == OB_WELCOME) {
        ob_center(root, "Welcome", 7, P->ink, SH() * 28 / 100);
        ob_center(root, "NovaLinux", 5, P->accent,
                  SH() * 28 / 100 + 7 * 16 + ob_dp(10));
        ob_center(root, "A few quick steps and your", 3, P->ink2,
                  SH() * 42 / 100);
        ob_center(root, "phone is ready to use.", 3, P->ink2,
                  SH() * 42 / 100 + 48 + ob_dp(4));
        int w = ob_dp(220), h = ob_dp(60), cx = (SW() - w) / 2;
        ob_button(root, cx, SH() * 62 / 100, w, h, "Get started", 1);
        vq_toast(root);
        return root;
    }

    if(ob_step <= OB_PRIVACY) {
        char prog[32];
        snprintf(prog, sizeof(prog), "Step %d of 10", ob_step);
        ob_text(root, prog, 2, P->ink2, 0, ob_dp(40), SW() - OB_M,
                VQE_TEXT_RIGHT);
    }
    ob_title(root, ob_titles[ob_step]);

    switch(ob_step) {
    case OB_LANG:
    case OB_REGION:
    case OB_LAYOUT:
    case OB_TZ: {
        int n = ob_step == OB_LANG ? 4 :
                ob_step == OB_REGION ? 6 :
                ob_step == OB_LAYOUT ? 3 : ob_tz_count();
        int cols, rh, gap, y0, colw;
        ob_list_geo(n, &cols, &rh, &gap, &y0, &colw);
        int sel_all = ob_step == OB_LANG ? ob_lang :
                      ob_step == OB_REGION ? ob_region :
                      ob_step == OB_LAYOUT ? ob_layout : ob_tzi;
        for(int i = 0; i < n; i++) {
            int c = i % cols, r = i / cols;
            int rx = OB_M + c * (colw + ob_dp(12));
            int ry = y0 + r * (rh + gap);
            int sel = i == sel_all;
            ob_panel(root, rx, ry, colw, rh, sel ? P->card_hi : P->card,
                     sel ? P->accent : P->line);
            ob_radio(root, rx + ob_dp(26), ry + rh / 2, sel);
            const char *lbl = ob_step == OB_LANG ? ob_langs[i] :
                              ob_step == OB_REGION ? ob_regions[i] :
                              ob_step == OB_LAYOUT ? ob_layouts[i] :
                              ob_tzs[i].name;
            ob_text(root, lbl, 3, sel ? P->ink : P->ink2, rx + ob_dp(48),
                    ry + (rh - 48) / 2, colw - ob_dp(56), VQE_TEXT_LEFT);
        }
        const char *note = ob_step == OB_LANG ?
            "Used for date formats and future apps." :
            ob_step == OB_LAYOUT ?
            "The built-in on-screen keyboard stays QWERTY for now." :
            ob_step == OB_TZ ? "Applied to the clock right away." : NULL;
        if(note)
            ob_center(root, note, 2, P->ink2,
                      y0 + ((n + cols - 1) / cols) * (rh + gap) + ob_dp(18));
        break;
    }
    case OB_NET: {
        int cy = ob_dp(210), cw = SW() - 2 * OB_M;
        char l1[96], l2[128];
        int linked = 0;
        ob_net_strings(l1, sizeof(l1), l2, sizeof(l2), &linked);
        ob_panel(root, OB_M, cy, cw, ob_dp(120), P->card, P->line);
        ob_text(root, l1, 3, linked ? P->accent : P->ink, OB_M + ob_dp(20),
                cy + ob_dp(24), cw - ob_dp(40), VQE_TEXT_LEFT);
        ob_text(root, l2, 2, P->ink2, OB_M + ob_dp(20), cy + ob_dp(70),
                cw - ob_dp(40), VQE_TEXT_LEFT);
        int bw = ob_dp(190), bh = ob_dp(52);
        ob_button(root, (SW() - bw) / 2, cy + ob_dp(150), bw, bh,
                  "Open Wi-Fi", 0);
        break;
    }
    case OB_UPD: {
        char rel[64], kl[96];
        nv_read_str("/proc/sys/kernel/osrelease", rel, sizeof(rel));
        snprintf(kl, sizeof(kl), "Kernel: %s", rel);
        const char *lines[] = {
            "NovaLinux 0.1 for violet (SM6150)", kl,
            "Updates are delivered as OS images written from a PC;",
            "no over-the-air update service is configured.",
            "",
            "Included open-source licenses: Alpine Linux, BlueZ,",
            "BlueALSA, wpa_supplicant, llama.cpp, QuickJS.",
            "By continuing you accept these licenses.",
        };
        int y = ob_dp(200);
        for(int i = 0; i < 8; i++, y += ob_dp(16)) {
            if(!lines[i][0]) continue;
            ob_text(root, lines[i], 2, i == 0 ? P->ink : P->ink2,
                    OB_M, y, SW() - 2 * OB_M, VQE_TEXT_LEFT);
        }
        int bw = ob_dp(190), bh = ob_dp(52);
        ob_button(root, (SW() - bw) / 2, y + ob_dp(8), bw, bh,
                  "Check now", 0);
        break;
    }
    case OB_IDENT: {
        int cy = ob_dp(210), cw = SW() - 2 * OB_M;
        ob_panel(root, OB_M, cy, cw, ob_dp(96), P->card_hi, P->accent);
        ob_text(root, "Local account", 3, P->ink, OB_M + ob_dp(20),
                cy + ob_dp(16), cw - ob_dp(40), VQE_TEXT_LEFT);
        ob_text(root, "No online account required", 2, P->ink2,
                OB_M + ob_dp(20), cy + ob_dp(56), cw - ob_dp(40),
                VQE_TEXT_LEFT);
        ob_text(root, "Microsoft, Google and similar cloud", 2, P->ink2,
                OB_M, cy + ob_dp(130), SW() - 2 * OB_M, VQE_TEXT_LEFT);
        ob_text(root, "accounts are not available on NovaLinux", 2, P->ink2,
                OB_M, cy + ob_dp(152), SW() - 2 * OB_M, VQE_TEXT_LEFT);
        ob_text(root, "yet. You can add one in a later release.", 2, P->ink2,
                OB_M, cy + ob_dp(174), SW() - 2 * OB_M, VQE_TEXT_LEFT);
        break;
    }
    case OB_PIN:
        ob_text(root, "Skip", 3, P->accent, 0, ob_dp(32),
                SW() - OB_M, VQE_TEXT_RIGHT);
        ob_center(root, ob_stage == 0 ? "Choose a 4-digit PIN"
                                      : "Confirm your PIN",
                  3, ob_stage == 0 ? P->ink : P->ink2, ob_dp(210));
        ob_center(root, "Used to unlock the screen. Skip to continue without one.",
                  2, P->ink2, ob_dp(210) + ob_dp(24));
        pin_dots(root, SW() / 2, ob_dp(300), ob_len, 0);
        pinpad_draw(root);
        break;
    case OB_RESTORE: {
        int n = ob_backups();
        int cy = ob_dp(210);
        ob_panel(root, OB_M, cy, SW() - 2 * OB_M, ob_dp(96), P->card, P->line);
        if(n > 0) {
            char l[96];
            snprintf(l, sizeof(l), "%d backup found on this device", n);
            ob_text(root, l, 3, P->accent, OB_M + ob_dp(20),
                    cy + ob_dp(18), SW() - 2 * OB_M - ob_dp(40),
                    VQE_TEXT_LEFT);
            ob_text(root, "Restoring apps and photos comes with a later release.",
                    2, P->ink2, OB_M + ob_dp(20), cy + ob_dp(60),
                    SW() - 2 * OB_M - ob_dp(40), VQE_TEXT_LEFT);
        } else {
            ob_text(root, "No backup found", 3, P->ink, OB_M + ob_dp(20),
                    cy + ob_dp(18), SW() - 2 * OB_M - ob_dp(40),
                    VQE_TEXT_LEFT);
            ob_text(root, "Looked on this device and the microSD card.",
                    2, P->ink2, OB_M + ob_dp(20), cy + ob_dp(60),
                    SW() - 2 * OB_M - ob_dp(40), VQE_TEXT_LEFT);
        }
        ob_center(root, "You can restore a backup later from Settings.",
                  2, P->ink2, cy + ob_dp(150));
        break;
    }
    case OB_PRIVACY: {
        int y0 = ob_dp(200), rh = ob_dp(56), gap = ob_dp(8);
        for(int i = 0; i < 4; i++) {
            int ry = y0 + i * (rh + gap);
            ob_panel(root, OB_M, ry, SW() - 2 * OB_M, rh,
                     ob_priv_on[i] ? P->card_hi : P->card, P->line);
            ob_text(root, ob_priv_txt[i], 3, P->ink, OB_M + ob_dp(18),
                    ry + (rh - 48) / 2, SW() - 2 * OB_M - ob_dp(110),
                    VQE_TEXT_LEFT);
            ob_switch(root, SW() - OB_M - ob_dp(18) - ob_dp(52),
                      ry + (rh - ob_dp(28)) / 2, ob_priv_on[i]);
        }
        ob_text(root, "You can change all of these later in Settings.",
                2, P->ink2, OB_M, y0 + 4 * (rh + gap) + ob_dp(14),
                SW() - 2 * OB_M, VQE_TEXT_LEFT);
        break;
    }
    case OB_DONE: {
        ob_center(root, "You're all set", 6, P->accent, SH() * 30 / 100);
        ob_center(root, "NovaLinux is ready", 3, P->ink,
                  SH() * 30 / 100 + 6 * 16 + ob_dp(12));
        ob_center(root, "Language, region, keyboard and time zone were saved.",
                  2, P->ink2, SH() * 30 / 100 + 6 * 16 + ob_dp(52));
        int w = ob_dp(300), h = ob_dp(60), cx = (SW() - w) / 2;
        ob_button(root, cx, SH() - ob_dp(160), w, h,
                  "Start using NovaLinux", 1);
        break;
    }
    }

    if(ob_step != OB_PIN && ob_step != OB_DONE) {
        int bx, by, bw, bh;
        ob_btn_geo(&bx, &by, &bw, &bh);
        ob_button(root, OB_M, by, ob_dp(110), bh, "Back", 0);
        ob_button(root, bx, by, bw, bh, "Next", 1);
    }

    vq_toast(root);
    return root;
}

void vq_oobe_tap(int x, int y)
{
    const shell_pal_t *P = pal();
    if(!ob_active) return;

    if(ob_step == OB_WELCOME) {
        int w = ob_dp(220), h = ob_dp(60), cx = (SW() - w) / 2,
            cy = SH() * 62 / 100;
        if(x >= cx && x < cx + w && y >= cy && y < cy + h) {
            ob_feedback(cx, cy, w, h, ob_dp(14), P->accent, x, y);
            ob_step = OB_LANG;
            shell_dirty = 1;
        }
        return;
    }

    if(ob_step == OB_PIN) {
        if(x >= SW() - OB_M - ob_dp(90) && y >= ob_dp(24) &&
           y < ob_dp(24) + ob_dp(56)) {
            ob_feedback(SW() - OB_M - ob_dp(90), ob_dp(24), ob_dp(90),
                        ob_dp(56), ob_dp(14), P->sheet, x, y);
            vq_pin_clear();
            ob_len = ob_stage = 0;
            ob_advance();
            return;
        }
        int d = pinpad_hit(x, y);
        if(d == -1) {
            if(ob_len > 0) ob_len--;
            shell_dirty = 1;
            return;
        }
        if(d < 0) return;
        if(ob_len < 4) ob_pin[ob_len++] = (char)('0' + d);
        if(ob_len == 4) {
            ob_pin[4] = 0;
            if(ob_stage == 0) {
                memcpy(ob_first, ob_pin, 5);
                ob_len = 0;
                ob_stage = 1;
            } else if(!strcmp(ob_pin, ob_first)) {
                vq_pin_set_new(ob_pin);
                ob_len = ob_stage = 0;
                shell_vibrate(10);
                ob_advance();
                return;
            } else {
                ob_len = ob_stage = 0;
                ob_first[0] = 0;
                shell_toast("PINs do not match - try again");
            }
        }
        shell_dirty = 1;
        return;
    }

    if(ob_step == OB_DONE) {
        int w = ob_dp(300), h = ob_dp(60), cx = (SW() - w) / 2,
            cy = SH() - ob_dp(160);
        if(x >= cx && x < cx + w && y >= cy && y < cy + h) {
            ob_feedback(cx, cy, w, h, ob_dp(14), P->accent, x, y);
            ob_finish();
        }
        return;
    }

    int n = ob_step == OB_LANG ? 4 :
            ob_step == OB_REGION ? 6 :
            ob_step == OB_LAYOUT ? 3 :
            ob_step == OB_TZ ? ob_tz_count() : 0;
    if(n > 0) {
        int cols, rh, gap, y0, colw;
        ob_list_geo(n, &cols, &rh, &gap, &y0, &colw);
        for(int i = 0; i < n; i++) {
            int c = i % cols, r = i / cols;
            int rx = OB_M + c * (colw + ob_dp(12));
            int ry = y0 + r * (rh + gap);
            if(x < rx || x >= rx + colw || y < ry || y >= ry + rh)
                continue;
            int sel = ob_step == OB_LANG ? ob_lang :
                      ob_step == OB_REGION ? ob_region :
                      ob_step == OB_LAYOUT ? ob_layout : ob_tzi;
            ob_feedback(rx, ry, colw, rh, ob_dp(14),
                        i == sel ? P->card_hi : P->card, x, y);
            if(ob_step == OB_LANG) ob_lang = i;
            else if(ob_step == OB_REGION) ob_region = i;
            else if(ob_step == OB_LAYOUT) ob_layout = i;
            else ob_tzi = i;
            shell_dirty = 1;
            return;
        }
    }
    if(ob_step == OB_NET) {
        int cy = ob_dp(210), bw = ob_dp(190), bh = ob_dp(52);
        if(x >= (SW() - bw) / 2 && x < (SW() + bw) / 2 &&
           y >= cy + ob_dp(150) && y < cy + ob_dp(150) + bh) {
            ob_feedback((SW() - bw) / 2, cy + ob_dp(150), bw, bh, ob_dp(14),
                        P->card, x, y);
            vq_oobe_wifi = 1;
            vq_settings_sub = 1;
            shell_screen = S_SETTINGS;
            shell_dirty = 1;
            return;
        }
    }
    if(ob_step == OB_PRIVACY) {
        int y0 = ob_dp(200), rh = ob_dp(56), gap = ob_dp(8);
        for(int i = 0; i < 4; i++) {
            int ry = y0 + i * (rh + gap);
            if(x >= OB_M && x < SW() - OB_M && y >= ry && y < ry + rh) {
                ob_feedback(OB_M, ry, SW() - 2 * OB_M, rh, ob_dp(14),
                            ob_priv_on[i] ? P->card_hi : P->card, x, y);
                ob_priv_on[i] = !ob_priv_on[i];
                shell_dirty = 1;
                return;
            }
        }
    }

    int bx, by, bw, bh;
    ob_btn_geo(&bx, &by, &bw, &bh);
    if(y >= by && y < by + bh) {
        if(x >= OB_M && x < OB_M + ob_dp(110)) {
            ob_feedback(OB_M, by, ob_dp(110), bh, ob_dp(14), P->card, x, y);
            vq_oobe_back();
            return;
        }
        if(x >= bx && x < bx + bw) {
            ob_feedback(bx, by, bw, bh, ob_dp(14), P->accent, x, y);
            ob_advance();
            return;
        }
    }
}
