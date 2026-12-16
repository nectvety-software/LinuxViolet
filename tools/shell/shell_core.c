#define _GNU_SOURCE 1
#include "shell_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <net/if.h>

#ifndef NOVA_FONT_FILE
#define NOVA_FONT_FILE "/usr/share/fonts/Roboto.ttf"
#endif
#ifndef NOVA_ICON_FONT_FILE
#define NOVA_ICON_FONT_FILE "/usr/share/fonts/MaterialIcons.ttf"
#endif
#ifndef NOVA_WALLPAPER_FILE
#define NOVA_WALLPAPER_FILE "/usr/share/wallpapers/nova.jpg"
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#include "../launcher/vendor/stb_image.h"
#include "../launcher/icons/nova_app_icons.h"

#define APPS_DIR   "/opt/apps"
#define STATE_DIR  "/opt/state"
#define BRIGHT_FILE STATE_DIR "/brightness"
#define THEME_FILE  STATE_DIR "/theme"

struct sapp apps[MAX_APPS];
int napps;
char recent_ids[MAX_RECENT][32];
int nrecent;
int dock_idx[4] = { -1, -1, -1, -1 };

int shell_screen = S_LOCK;
int shell_dirty = 1;
int home_page = 0;
int shell_theme_dark = 1;
int shell_bright = 3200;
int shell_haptics = 1;
int shell_cpu_mode = 0;
int shell_deepsleep = 0;
int shell_volume = 50;
int pending_launch = -1;
int shell_quit = 0;

static char toast_buf[96];
static time_t toast_until;
static int st_torch;

int SW(void) { return nv_fb()->w; }
int SH(void) { return nv_fb()->h; }
/* Density follows the short edge so a rotation keeps physical sizes. */
int SDP(int dp)
{
    int a = SW(), b = SH();
    return dp * (a < b ? a : b) / 360;
}

/* Wallpaper is decoded once and kept as 0xAARRGGBB so VQE can own it in an
 * image node without another copy per screen rebuild. */
static uint32_t *wall_px;
static int wall_w, wall_h;
static int wall_tried;

/* Screen-sized composite of the wallpaper plus the theme tints. Rebuilding it
 * once per size/theme turns every redraw into a plain row copy instead of a
 * scaled blit with two full-frame alpha blends. */
static uint32_t *wall_fit;
static int wall_fit_w, wall_fit_h;
static int wall_fit_dark = -1;

static inline uint32_t blend_px(uint32_t dst, unsigned rgb, int a)
{
    int ia = 255 - a;
    int dr = (int)((dst >> 16) & 0xFF), dg = (int)((dst >> 8) & 0xFF);
    int db = (int)(dst & 0xFF);
    int r = (int)((rgb >> 16) & 0xFF), g = (int)((rgb >> 8) & 0xFF);
    int b = (int)(rgb & 0xFF);
    return 0xFF000000u |
           ((uint32_t)((r * a + dr * ia) / 255) << 16) |
           ((uint32_t)((g * a + dg * ia) / 255) << 8) |
           (uint32_t)((b * a + db * ia) / 255);
}

/* Drop the decoded wallpaper so a new file applies without a restart. */
void shell_wallpaper_reload(void)
{
    free(wall_px);
    wall_px = NULL;
    wall_tried = 0;
    free(wall_fit);
    wall_fit = NULL;
    wall_fit_dark = -1;
}

const uint32_t *shell_wallpaper(int *w, int *h)
{    if(!wall_tried) {
        wall_tried = 1;
        const char *paths[] = { STATE_DIR "/wallpaper.jpg", NOVA_WALLPAPER_FILE };
        for(size_t p = 0; p < sizeof(paths) / sizeof(paths[0]); p++) {
            int iw = 0, ih = 0, n = 0;
            unsigned char *rgb = stbi_load(paths[p], &iw, &ih, &n, 3);
            if(!rgb || iw <= 0 || ih <= 0) {
                stbi_image_free(rgb);
                continue;
            }
            wall_px = (uint32_t *)malloc((size_t)iw * (size_t)ih * 4);
            if(!wall_px) {
                stbi_image_free(rgb);
                break;
            }
            for(size_t i = 0; i < (size_t)iw * (size_t)ih; i++)
                wall_px[i] = 0xFF000000u |
                             ((uint32_t)rgb[i * 3] << 16) |
                             ((uint32_t)rgb[i * 3 + 1] << 8) |
                             rgb[i * 3 + 2];
            wall_w = iw;
            wall_h = ih;
            stbi_image_free(rgb);
            break;
        }
    }
    if(!wall_px) return NULL;

    int tw = nv_fb()->w, th = nv_fb()->h;
    if(tw <= 0 || th <= 0) {
        *w = wall_w;
        *h = wall_h;
        return wall_px;
    }
    if(!wall_fit || wall_fit_w != tw || wall_fit_h != th ||
       wall_fit_dark != shell_theme_dark) {
        uint32_t *buf = (uint32_t *)malloc((size_t)tw * (size_t)th * 4);
        if(!buf) {
            *w = wall_w;
            *h = wall_h;
            return wall_px;
        }

        /* centre-crop to cover, then the same two tints base_screen applied
         * as nodes: light-theme brightening, then the status strip shade */
        int cw = wall_w, ch = wall_h;
        long sa = (long)wall_w * th, ta = (long)tw * wall_h;
        if(sa > ta) cw = (int)((long)wall_h * tw / th);
        else ch = (int)((long)wall_w * th / tw);
        int cx = (wall_w - cw) / 2, cy = (wall_h - ch) / 2;
        int strip = 40 * tw / 360;
        int dark = shell_theme_dark;

        for(int y = 0; y < th; y++) {
            const uint32_t *srow =
                wall_px + (size_t)(cy + (long)y * ch / th) * (size_t)wall_w;
            uint32_t *orow = buf + (size_t)y * (size_t)tw;
            int in_strip = y < strip;
            for(int x = 0; x < tw; x++) {
                uint32_t v = srow[cx + (long)x * cw / tw];
                if(!dark) v = blend_px(v, 0xF4F7FB, 135);
                if(in_strip) v = blend_px(v, 0x000000, 30);
                orow[x] = v;
            }
        }

        free(wall_fit);
        wall_fit = buf;
        wall_fit_w = tw;
        wall_fit_h = th;
        wall_fit_dark = dark;
    }
    *w = wall_fit_w;
    *h = wall_fit_h;
    return wall_fit;
}

/* Wallpaper pre-blended with a black scrim, cached per slot. Two slots keep
 * the control (150) and recents (170) backgrounds alive across screen
 * switches so dimming costs one bake, not one blend per frame. */
static uint32_t *wall_dim[2];
static int wall_dim_opa[2] = { -1, -1 };
static int wall_dim_dark[2];
static int wall_dim_w[2], wall_dim_h[2];
static size_t wall_dim_cap[2];

const uint32_t *shell_wallpaper_dim(int opa, int *w, int *h)
{
    int ww = 0, wh = 0;
    const uint32_t *src = shell_wallpaper(&ww, &wh);
    if(!src) return NULL;
    *w = ww;
    *h = wh;

    for(int i = 0; i < 2; i++)
        if(wall_dim[i] && wall_dim_opa[i] == opa &&
           wall_dim_dark[i] == shell_theme_dark &&
           wall_dim_w[i] == ww && wall_dim_h[i] == wh)
            return wall_dim[i];

    static int next;
    int slot = next;
    next ^= 1;
    size_t need = (size_t)ww * (size_t)wh * 4;
    if(wall_dim_cap[slot] < need) {
        uint32_t *buf = (uint32_t *)realloc(wall_dim[slot], need);
        if(!buf) return src;
        wall_dim[slot] = buf;
        wall_dim_cap[slot] = need;
    }

    int ia = 255 - (opa & 0xFF);
    uint32_t *dst = wall_dim[slot];
    for(size_t i = 0; i < (size_t)ww * (size_t)wh; i++) {
        uint32_t v = src[i];
        int r = (int)((v >> 16) & 0xFF) * ia / 255;
        int g = (int)((v >> 8) & 0xFF) * ia / 255;
        int b = (int)(v & 0xFF) * ia / 255;
        dst[i] = 0xFF000000u | ((uint32_t)r << 16) |
                 ((uint32_t)g << 8) | (uint32_t)b;
    }
    wall_dim_opa[slot] = opa;
    wall_dim_dark[slot] = shell_theme_dark;
    wall_dim_w[slot] = ww;
    wall_dim_h[slot] = wh;
    return dst;
}

vqe_color_t C(unsigned rgb)
{
    vqe_color_t c;
    c.r = (uint8_t)((rgb >> 16) & 0xFF);
    c.g = (uint8_t)((rgb >> 8) & 0xFF);
    c.b = (uint8_t)(rgb & 0xFF);
    return c;
}

static const shell_pal_t DARK = {
    .wall1 = { 31, 76, 146 }, .wall2 = { 43, 111, 198 }, .wall3 = { 58, 147, 239 },
    .ink = { 255, 255, 255 }, .ink2 = { 183, 199, 219 }, .ink3 = { 138, 159, 184 },
    .glass = { 255, 255, 255 }, .sheet = { 37, 42, 50 }, .card = { 47, 54, 64 },
    .card_hi = { 58, 66, 78 }, .line = { 255, 255, 255 },
    .accent = { 76, 141, 255 }, .accent_soft = { 41, 74, 128 }, .on_accent = { 255, 255, 255 },
    .danger = { 255, 99, 99 }, .good = { 83, 214, 146 },
};

static const shell_pal_t LIGHT = {
    .wall1 = { 226, 236, 252 }, .wall2 = { 179, 207, 250 }, .wall3 = { 168, 200, 255 },
    .ink = { 14, 27, 48 }, .ink2 = { 70, 87, 112 }, .ink3 = { 108, 124, 148 },
    .glass = { 255, 255, 255 }, .sheet = { 247, 249, 253 }, .card = { 255, 255, 255 },
    .card_hi = { 238, 243, 250 }, .line = { 226, 232, 241 },
    .accent = { 38, 99, 214 }, .accent_soft = { 219, 232, 253 }, .on_accent = { 255, 255, 255 },
    .danger = { 200, 52, 52 }, .good = { 22, 138, 88 },
};

const shell_pal_t *pal(void) { return shell_theme_dark ? &DARK : &LIGHT; }

/* ---------- fonts ---------- */
static vqe_font_t *fonts[24];
static int font_px[24];
static int nfonts;

int shell_font_scale;
static int font_scale_loaded;

int shell_font_scale_percent(void)
{
    if(!font_scale_loaded) {
        font_scale_loaded = 1;
        int pct = nv_read_int(STATE_DIR "/font_scale", 100);
        if(pct < 70) pct = 70;
        if(pct > 200) pct = 200;
        shell_font_scale = pct;
    }
    return shell_font_scale > 0 ? shell_font_scale : 100;
}

void shell_set_font_scale(int pct)
{
    if(pct < 70) pct = 70;
    if(pct > 200) pct = 200;
    font_scale_loaded = 1;
    shell_font_scale = pct;
    FILE *f = fopen(STATE_DIR "/font_scale", "w");
    if(f) {
        fprintf(f, "%d\n", pct);
        fclose(f);
    }
}

vqe_font_t *shell_font(int px)
{
    /* Cache key is the effective (scaled) size, so changing the system
     * font size needs no cache flush: new sizes simply miss and load. */
    int eff = px * shell_font_scale_percent() / 100;
    if(eff < 6) eff = 6;
    for(int i = 0; i < nfonts; i++)
        if(font_px[i] == eff) return fonts[i];

    vqe_font_t *f = vqe_font_open(NOVA_FONT_FILE, eff);
    if(!f) return NULL;

    if(nfonts < 24) {
        fonts[nfonts] = f;
        font_px[nfonts] = eff;
        nfonts++;
    }
    return f;
}

/* Icon font sizes are few (48/72/96...), keep their own cache. */
static vqe_font_t *ifonts[16];
static int ifont_px[16];
static int nifonts;

vqe_font_t *shell_icon_font(int px)
{
    for(int i = 0; i < nifonts; i++)
        if(ifont_px[i] == px) return ifonts[i];

    vqe_font_t *f = vqe_font_open(NOVA_ICON_FONT_FILE, px);
    if(!f) return NULL;

    if(nifonts < 16) {
        ifonts[nifonts] = f;
        ifont_px[nifonts] = px;
        nifonts++;
    }
    return f;
}

/* ---------- battery ---------- */
int batt_cap(void)
{
    return nv_batt_capacity();
}

int batt_charging(void)
{
    char st[32] = "";
    nv_read_str("/sys/class/power_supply/battery/status", st, sizeof(st));
    return strstr(st, "Charg") || strstr(st, "Full") || strstr(st, "Unknown");
}

void batt_text(char *buf, int len)
{
    int cap = batt_cap();
    if(cap < 0) { snprintf(buf, len, "Pin không có"); return; }
    if(cap == 100) snprintf(buf, len, "100%% · Đã đầy");
    else if(cap <= 15) snprintf(buf, len, "%d%% · Sắp hết pin", cap);
    else if(batt_charging()) snprintf(buf, len, "%d%% · Đang sạc", cap);
    else snprintf(buf, len, "%d%%", cap);
}

/* ---------- clock ---------- */
void shell_clock_str(char *buf, int len)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    /* 24h by default; Settings > Ngày & giờ can switch to 12h. */
    if(nv_read_int("/opt/state/time24", 1)) {
        strftime(buf, len, "%H:%M", &tm);
    } else {
        int h = tm.tm_hour % 12;
        if(h == 0) h = 12;
        snprintf(buf, len, "%d:%02d %s", h, tm.tm_min,
                 tm.tm_hour < 12 ? "SA" : "CH");
    }
}

void shell_date_str(char *buf, int len)
{
    static const char *wd[] = {
        "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
        "Thứ năm", "Thứ sáu", "Thứ bảy"
    };
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(buf, len, "%s, %d tháng %d", wd[tm.tm_wday], tm.tm_mday, tm.tm_mon + 1);
}

/* ---------- apps ---------- */
/* Built-in apps exposed by the shell. They are not installed under
 * /opt/apps: the shell shows their tiles and hands the feature to a
 * standalone binary when one exists. */
static const struct { const char *id, *name; } BUILTINS[] = {
    { "phone",     "Phone"     },
    { "messages",  "Messages"  },
    { "camera",    "Camera"    },
    { "gallery",   "Gallery"   },
    { "calendar",  "Calendar"  },
    { "weather",   "Weather"   },
    { "browser",   "Browser"   },
    { "youtube",   "YouTube"   },
    { "settings",  "Settings"  },
    { "files",     "Files"     },
    { "music",     "Music"     },
    { "recents",   "Recent"    },
};
#define NBUILTIN ((int)(sizeof(BUILTINS) / sizeof(BUILTINS[0])))

static int builtin_index(const char *id)
{
    for(int i = 0; i < NBUILTIN; i++)
        if(!strcmp(BUILTINS[i].id, id)) return i;
    return -1;
}

/* Full-bleed squircle tile art for built-ins that ship in the color icon
 * set (RGB565, NOVA_APP_KEY transparent): expand to ARGB once per scan. */
static void builtin_tile_icon(struct sapp *a)
{
    const unsigned short *px = NULL;
    for(unsigned i = 0; i < sizeof(nova_app_icons) / sizeof(nova_app_icons[0]); i++)
        if(!strcmp(nova_app_icons[i].name, a->id)) { px = nova_app_icons[i].px; break; }
    if(!px)
        return;
    uint32_t *pix = (uint32_t *)malloc((size_t)NOVA_APP_LEN * sizeof(uint32_t));
    if(!pix) return;
    for(int k = 0; k < NOVA_APP_LEN; k++) {
        unsigned short v = px[k];
        if(v == NOVA_APP_KEY) { pix[k] = 0; continue; }
        unsigned r = (v >> 11) & 0x1F, g = (v >> 5) & 0x3F, b = v & 0x1F;
        pix[k] = 0xFF000000u | ((r * 255 / 31) << 16) |
                 ((g * 255 / 63) << 8) | (b * 255 / 31);
    }
    a->icon_px = pix;
    a->icon_w = a->icon_h = NOVA_APP_W;
    a->icon_tile = 1;
}

static int app_cmp(const void *a, const void *b)
{
    return strcmp(((const struct sapp *)a)->name, ((const struct sapp *)b)->name);
}

void shell_scan_apps(void)
{
    napps = 0;
    DIR *d = opendir(APPS_DIR);
    if(d) {
        struct dirent *de;
        while((de = readdir(d)) && napps < MAX_APPS - NBUILTIN) {
            if(de->d_name[0] == '.') continue;
            char conf[512];
            snprintf(conf, sizeof(conf), "%s/%s/app.conf", APPS_DIR, de->d_name);
            FILE *f = fopen(conf, "r");
            if(!f) continue;
            struct sapp *a = &apps[napps];
            memset(a, 0, sizeof(*a));
            snprintf(a->id, sizeof(a->id), "%s", de->d_name);
            snprintf(a->name, sizeof(a->name), "%s", de->d_name);
            snprintf(a->exec, sizeof(a->exec), "run");
            char line[256];
            while(fgets(line, sizeof(line), f)) {
                char *eq = strchr(line, '=');
                if(!eq) continue;
                *eq++ = 0;
                char *nl = strchr(eq, '\n');
                if(nl) *nl = 0;
                if(!strcmp(line, "NAME")) snprintf(a->name, sizeof(a->name), "%s", eq);
                else if(!strcmp(line, "EXEC")) snprintf(a->exec, sizeof(a->exec), "%s", eq);
            }
            fclose(f);
            /* Metadata icon from the package (raw RGBA, square). */
            {
                char ip[600];
                snprintf(ip, sizeof(ip), "%s/%s/assets/icon.rgba", APPS_DIR, de->d_name);
                FILE *ic = fopen(ip, "rb");
                if(ic) {
                    fseek(ic, 0, SEEK_END);
                    long sz = ftell(ic);
                    fseek(ic, 0, SEEK_SET);
                    long np = sz / 4;
                    int side = 0;
                    for(int s2 = 8; s2 < 512; s2++)
                        if((long)s2 * s2 == np) side = s2;
                    unsigned char *raw = side ? malloc((size_t)sz) : NULL;
                    uint32_t *pix = side ? malloc((size_t)np * 4) : NULL;
                    if(raw && pix && fread(raw, 1, (size_t)sz, ic) == (size_t)sz) {
                        for(long k = 0; k < np; k++) {
                            unsigned r = raw[4 * k], g = raw[4 * k + 1];
                            unsigned b = raw[4 * k + 2], al = raw[4 * k + 3];
                            pix[k] = (al << 24) | (r << 16) | (g << 8) | b;
                        }
                        a->icon_px = pix;
                        a->icon_w = a->icon_h = side;
                    } else {
                        free(pix);
                    }
                    free(raw);
                    fclose(ic);
                }
            }
            napps++;
        }
        closedir(d);
    }
    qsort(apps, napps, sizeof(apps[0]), app_cmp);

    int nb = NBUILTIN;
    if(napps + nb > MAX_APPS) nb = MAX_APPS - napps;
    memmove(&apps[nb], &apps[0], sizeof(apps[0]) * (size_t)napps);
    for(int i = 0; i < nb; i++) {
        memset(&apps[i], 0, sizeof(apps[i]));
        snprintf(apps[i].id, sizeof(apps[i].id), "%s", BUILTINS[i].id);
        snprintf(apps[i].name, sizeof(apps[i].name), "%s", BUILTINS[i].name);
        snprintf(apps[i].exec, sizeof(apps[i].exec), "@builtin");
        builtin_tile_icon(&apps[i]);
    }
    napps += nb;

    /* User arrangement saved by home-screen drag and drop. */
    {
        FILE *f = fopen(STATE_DIR "/home_order", "r");
        if(f) {
            static struct sapp tmp[MAX_APPS];
            char line[64];
            int nt = 0;
            while(nt < napps && fgets(line, sizeof(line), f)) {
                char *nl = strchr(line, '\n');
                if(nl) *nl = 0;
                if(!line[0]) continue;
                for(int i = 0; i < napps; i++) {
                    if(!strcmp(apps[i].id, line)) {
                        int dup = 0;
                        for(int k = 0; k < nt; k++)
                            if(!strcmp(tmp[k].id, apps[i].id)) dup = 1;
                        if(!dup) tmp[nt++] = apps[i];
                        break;
                    }
                }
            }
            fclose(f);
            for(int i = 0; i < napps; i++) {
                int seen = 0;
                for(int k = 0; k < nt; k++)
                    if(!strcmp(tmp[k].id, apps[i].id)) seen = 1;
                if(!seen && nt < napps) tmp[nt++] = apps[i];
            }
            if(nt == napps)
                memcpy(apps, tmp, sizeof(apps[0]) * (size_t)napps);
        }
    }

    for(int i = 0; i < 4; i++) dock_idx[i] = -1;
    static const char *want[] = { "browser", "camera", "files", "settings" };
    for(int w = 0; w < 4; w++) {
        for(int i = 0; i < napps; i++) {
            if(strstr(apps[i].id, want[w]) || strstr(apps[i].name, want[w])) {
                int used = 0;
                for(int k = 0; k < 4; k++) if(dock_idx[k] == i) used = 1;
                if(!used) { dock_idx[w] = i; break; }
            }
        }
        if(dock_idx[w] < 0 && w < napps) dock_idx[w] = w;
    }
}

int app_find(const char *id)
{
    for(int i = 0; i < napps; i++)
        if(!strcmp(apps[i].id, id)) return i;
    return -1;
}

void recent_push(const char *id)
{
    int at = -1;
    for(int i = 0; i < nrecent; i++)
        if(!strcmp(recent_ids[i], id)) { at = i; break; }
    if(at > 0) {
        char tmp[32];
        memcpy(tmp, recent_ids[at], sizeof(tmp));
        memmove(recent_ids[1], recent_ids[0], sizeof(recent_ids[0]) * (size_t)at);
        memcpy(recent_ids[0], tmp, sizeof(tmp));
        return;
    }
    if(at == 0) return;
    int last = nrecent < MAX_RECENT ? nrecent : MAX_RECENT - 1;
    if(nrecent < MAX_RECENT) nrecent++;
    memmove(recent_ids[1], recent_ids[0], sizeof(recent_ids[0]) * (size_t)last);
    snprintf(recent_ids[0], sizeof(recent_ids[0]), "%s", id);
}

void recent_remove(const char *id)
{
    for(int i = 0; i < nrecent; i++) {
        if(!strcmp(recent_ids[i], id)) {
            for(int j = i; j < nrecent - 1; j++)
                memcpy(recent_ids[j], recent_ids[j + 1], sizeof(recent_ids[0]));
            nrecent--;
            return;
        }
    }
}

/* ---------- system actions ---------- */
static void state_write(const char *path, const char *text)
{
    mkdir(STATE_DIR, 0755);
    FILE *f = fopen(path, "w");
    if(!f) return;
    fputs(text, f);
    fclose(f);
}

static int64_t shell_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t mono_ms(void) { return shell_mono_ms(); }

void shell_set_brightness(int v)
{
    if(v < 40) v = 40;
    if(v > 4095) v = 4095;
    shell_bright = v;
    nv_backlight(v);
    char b[16];
    snprintf(b, sizeof(b), "%d\n", v);
    state_write(BRIGHT_FILE, b);
}

void shell_set_theme(int dark)
{
    shell_theme_dark = dark ? 1 : 0;
    wall_fit_dark = -1; /* the baked wallpaper carries the theme tint */
    state_write(THEME_FILE, dark ? "dark\n" : "light\n");
}

void shell_rotate(void)
{
    int deg = (nv_rotation() + 90) % 360;
    nv_set_rotation(deg);
    const struct nv_fb *f = nv_fb();
    if(!f || f->w <= 0 || f->h <= 0 || !f->mem) {
        shell_toast("Xoay màn hình thất bại");
        return;
    }
    shell_dirty = 1;
}

int shell_torch(int on)
{
    static const char *leds[] = {
        "/sys/class/leds/led:torch_0/brightness",
        "/sys/class/leds/led:torch_1/brightness", NULL
    };
    char b[16];
    int n = snprintf(b, sizeof(b), "%d\n", on ? 900 : 0);
    int ok = 0;
    for(int i = 0; leds[i]; i++) {
        int fd = open(leds[i], O_WRONLY | O_CLOEXEC);
        if(fd < 0) continue;
        ssize_t wr = write(fd, b, (size_t)n);
        close(fd);
        if(wr == n) ok++;
    }
    if(!ok) {
        /* some kernels expose only the generic white LED */
        int fd = open("/sys/class/leds/white/brightness",
                      O_WRONLY | O_CLOEXEC);
        if(fd >= 0) {
            ssize_t wr = write(fd, b, (size_t)n);
            close(fd);
            if(wr == n) ok++;
        }
    }
    if(ok || !on) {
        st_torch = on ? 1 : 0;
        state_write(STATE_DIR "/torch", on ? "1\n" : "0\n");
    }
    return ok ? 0 : -1;
}

int torch_on(void) { return st_torch; }

/* Control-centre radios: Wi-Fi is the wlan interface flag; Bluetooth is the
 * rfkill switch the firmware exposes after btattach created hci0. */
int shell_wifi_set(int on)
{
    static const char *names[] = { "wlan0", "wlan1", "wlan2", "wlan3" };
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if(fd < 0) return -1;
    int rc = -1;
    for(size_t i = 0; i < sizeof(names) / sizeof(names[0]) && rc < 0; i++) {
        struct ifreq ifr;
        memset(&ifr, 0, sizeof(ifr));
        snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", names[i]);
        if(ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) continue;
        if(on) ifr.ifr_flags |= IFF_UP;
        else ifr.ifr_flags &= ~IFF_UP;
        if(ioctl(fd, SIOCSIFFLAGS, &ifr) == 0) rc = 0;
    }
    close(fd);
    return rc;
}

int shell_wifi_on(void)
{
    static const char *names[] = { "wlan0", "wlan1", "wlan2", "wlan3" };
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if(fd < 0) return -1;
    int rc = -1;
    for(size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        struct ifreq ifr;
        memset(&ifr, 0, sizeof(ifr));
        snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", names[i]);
        if(ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) continue;
        rc = (ifr.ifr_flags & IFF_UP) ? 1 : 0;
        break;
    }
    close(fd);
    return rc;
}

static int bt_rfkill(int *blocked)
{
    int found = 0, any_blocked = 0;
    for(int i = 0; i < 8; i++) {
        char dir[64], path[96], type[24] = "";
        snprintf(dir, sizeof(dir), "/sys/class/rfkill/rfkill%d", i);
        snprintf(path, sizeof(path), "%s/type", dir);
        if(access(dir, F_OK) != 0) continue;
        if(nv_read_str(path, type, sizeof(type)) != 0 ||
           strncmp(type, "bluetooth", 9))
            continue;
        found = 1;
        snprintf(path, sizeof(path), "%s/soft", dir);
        if(nv_read_int(path, 0))
            any_blocked = 1;
        snprintf(path, sizeof(path), "%s/hard", dir);
        if(nv_read_int(path, 0))
            any_blocked = 1;
    }
    if(blocked) *blocked = any_blocked;
    return found;
}

int shell_bt_on(void)
{
    int blocked = 0;
    if(bt_rfkill(&blocked))
        return !blocked;
    if(access("/sys/class/bluetooth/hci0", F_OK) == 0)
        return 1;
    return 0;
}

int shell_bt_set(int on)
{
    int changed = 0;
    for(int i = 0; i < 8; i++) {
        char dir[64], path[96], type[24] = "";
        snprintf(dir, sizeof(dir), "/sys/class/rfkill/rfkill%d", i);
        snprintf(path, sizeof(path), "%s/type", dir);
        if(access(dir, F_OK) != 0 ||
           nv_read_str(path, type, sizeof(type)) != 0 ||
           strncmp(type, "bluetooth", 9))
            continue;
        if(on) {
            snprintf(path, sizeof(path), "%s/hard", dir);
            if(nv_read_int(path, 0)) continue;   /* cannot be cleared in sw */
        }
        snprintf(path, sizeof(path), "%s/soft", dir);
        int fd = open(path, O_WRONLY | O_CLOEXEC);
        if(fd < 0) continue;
        char b[8];
        int n = snprintf(b, sizeof(b), "%d\n", on ? 0 : 1);
        ssize_t wr = write(fd, b, (size_t)n);
        close(fd);
        if(wr == n) changed = 1;
    }
    return changed ? 0 : -1;
}

/* qpnp-vibrator-ldo: duration (ms) then activate. brightness is a no-op. */
void shell_vibrate(int ms)
{
    if(!shell_haptics || ms <= 0) return;
    char b[16];
    snprintf(b, sizeof(b), "%d\n", ms);
    FILE *f = fopen("/sys/class/leds/vibrator/duration", "w");
    if(!f) return;
    fputs(b, f);
    fclose(f);
    f = fopen("/sys/class/leds/vibrator/activate", "w");
    if(!f) return;
    fputs("1\n", f);
    fclose(f);
}

void shell_set_haptics(int on)
{
    shell_haptics = on ? 1 : 0;
    state_write(STATE_DIR "/haptics", on ? "1\n" : "0\n");
}

static void cpu_apply(void)
{
    const char *gov = shell_cpu_mode == 1 ? "performance" :
                      shell_cpu_mode == 2 ? "powersave" : "schedutil";
    char p[128];
    for(int c = 0; c < 8; c++) {
        snprintf(p, sizeof(p),
                 "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
        FILE *f = fopen(p, "w");
        if(!f) continue;
        fprintf(f, "%s\n", gov);
        fclose(f);
    }
    FILE *f = fopen("/sys/class/kgsl/kgsl-3d0/devfreq/governor", "w");
    if(f) {
        fprintf(f, "%s\n", shell_cpu_mode == 1 ? "performance" : "msm-adreno-tz");
        fclose(f);
    }
    state_write(STATE_DIR "/cpumode", shell_cpu_mode == 1 ? "1\n" :
                shell_cpu_mode == 2 ? "2\n" : "0\n");
}

void shell_cycle_cpu(void)
{
    shell_cpu_mode = (shell_cpu_mode + 1) % 3;
    cpu_apply();
    shell_vibrate(12);
}

void shell_set_deepsleep(int on)
{
    shell_deepsleep = on ? 1 : 0;
    FILE *f = fopen("/sys/module/lpm_levels/parameters/sleep_disabled", "w");
    if(f) {
        fputs(on ? "N\n" : "Y\n", f);
        fclose(f);
    }
    state_write(STATE_DIR "/deepsleep", on ? "1\n" : "0\n");
}

/* Persist the wall clock so the next boot starts near the real time. */
void shell_time_save(void)
{
    if(nv_read_int(STATE_DIR "/time_auto", 1) == 0)
        return;
    time_t t = time(NULL);
    struct tm g;
    gmtime_r(&t, &g);
    char b[40];
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S\n", &g);
    state_write(STATE_DIR "/time", b);
}

/* Adjust the wall clock and persist it in the format /init expects. */
void shell_clock_adjust(int secs)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    tv.tv_sec += secs;
    settimeofday(&tv, NULL);
    time_t t = tv.tv_sec;
    struct tm g;
    gmtime_r(&t, &g);
    char b[40];
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S\n", &g);
    state_write(STATE_DIR "/time", b);
}

/* ---------- detached helpers ----------
 * Anything that spawns a program from a UI callback must not block the
 * render loop. shell_run_bg() starts a shell command detached and
 * shell_async_tick() reaps it (with a timeout for the volume helper). */
#define MAX_BG_PROCS 8
static pid_t bg_pids[MAX_BG_PROCS];
static int nbg_pids;

static void bg_reap(void)
{
    for(int i = 0; i < nbg_pids; ) {
        int st;
        pid_t r = waitpid(bg_pids[i], &st, WNOHANG);
        if(r == bg_pids[i] || (r < 0 && errno == ECHILD))
            bg_pids[i] = bg_pids[--nbg_pids];
        else
            i++;
    }
}

void shell_run_bg(const char *cmd)
{
#ifdef NOVA_SHELL_HOST
    (void)cmd;
#else
    if(!cmd || !*cmd) return;
    bg_reap();
    if(nbg_pids >= MAX_BG_PROCS) return;
    pid_t p = fork();
    if(p < 0) return;
    if(p == 0) {
        setsid();
        int fd = open("/dev/null", O_RDWR);
        if(fd >= 0) {
            dup2(fd, 0);
            dup2(fd, 1);
            dup2(fd, 2);
            if(fd > 2) close(fd);
        }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    bg_pids[nbg_pids++] = p;
#endif
}

/* Volume changes are debounced (60 ms after the last change) and throttled
 * (one helper at most every 120 ms), with only one helper alive at a time.
 * Dragging the slider therefore never forks on every input event and never
 * blocks the render loop on tinymix. */
static int vol_pending = -1;
static int vol_hw_applied = -1;
static int64_t vol_change_ms;
static int64_t vol_last_apply_ms;
static pid_t vol_child = -1;
static int64_t vol_child_ms;

static void volume_apply_now(int v)
{
#ifndef NOVA_SHELL_HOST
    if(access("/usr/bin/volume-set", X_OK) != 0) return;
    char arg[16];
    snprintf(arg, sizeof(arg), "%d", v);
    pid_t p = fork();
    if(p < 0) return;
    if(p == 0) {
        setsid();
        int fd = open("/dev/null", O_RDWR);
        if(fd >= 0) {
            dup2(fd, 0);
            dup2(fd, 1);
            dup2(fd, 2);
            if(fd > 2) close(fd);
        }
        char *argv[] = { (char *)"/usr/bin/volume-set", arg, NULL };
        execv(argv[0], argv);
        _exit(127);
    }
    vol_child = p;
    vol_child_ms = mono_ms();
#else
    (void)v;
#endif
}

void shell_async_tick(void)
{
    bg_reap();
    int64_t now = mono_ms();
    if(vol_child > 0) {
        int st;
        pid_t r = waitpid(vol_child, &st, WNOHANG);
        if(r == vol_child || (r < 0 && errno == ECHILD)) {
            vol_child = -1;
        } else if(now - vol_child_ms > 2000) {
            kill(vol_child, SIGKILL);
            (void)waitpid(vol_child, &st, 0);
            vol_child = -1;
        }
    }
    if(vol_pending < 0 || vol_child > 0) return;
    int due = (now - vol_change_ms >= 60) ||
              (vol_last_apply_ms == 0 || now - vol_last_apply_ms >= 120);
    if(!due) return;
    int v = vol_pending;
    vol_hw_applied = v;
    vol_pending = -1;
    vol_last_apply_ms = now;
    volume_apply_now(v);
}

void shell_volume_sync(int v)
{
    if(v < 0) v = 0;
    if(v > 100) v = 100;
    shell_volume = v;
    vol_pending = -1;
}

void shell_set_volume(int v)
{
    if(v < 0) v = 0;
    if(v > 100) v = 100;
    if(v == shell_volume && v == vol_hw_applied)
        return;
    shell_volume = v;
    /* Persist immediately: every app/UI reads /opt/state/volume. Hardware
     * (SoftMaster + HP PA) is applied asynchronously by volume-set. */
    char b[16];
    snprintf(b, sizeof(b), "%d\n", v);
    state_write(STATE_DIR "/volume", b);
    if(v != vol_hw_applied) {
        vol_pending = v;
        vol_change_ms = mono_ms();
    }
}

/* Adjust from the value on disk: the browser and launcher also write it, so
 * the shell's in-memory copy can be stale. */
void shell_volume_step(int delta)
{
    int v = nv_read_int(STATE_DIR "/volume", shell_volume) + delta;
    shell_set_volume(v);
}

#ifndef NOVA_SHELL_HOST
void shell_poweroff(void)
{
    nv_backlight(0);
    sync();
    nv_ui_release();
    reboot(RB_POWER_OFF);
    for(;;) pause();
}

void shell_reboot(void)
{
    nv_backlight(0);
    sync();
    nv_ui_release();
    reboot(RB_AUTOBOOT);
    for(;;) pause();
}
#else
void shell_poweroff(void)
{
    shell_toast("poweroff (host preview)");
}

void shell_reboot(void)
{
    shell_toast("reboot (host preview)");
}
#endif

void shell_toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast_buf, sizeof(toast_buf), fmt, ap);
    va_end(ap);
    toast_until = time(NULL) + 2;
}

const char *shell_toast_msg(void)
{
    return time(NULL) <= toast_until && toast_buf[0] ? toast_buf : NULL;
}

/* ---------- app launch ---------- */
struct shell_job shell_jobs[MAX_JOBS];
int shell_njobs;

int shell_job_find(const char *id)
{
    for(int i = 0; i < shell_njobs; i++)
        if(!strcmp(shell_jobs[i].id, id)) return i;
    return -1;
}

static void job_remove_at(int i)
{
    if(i < 0 || i >= shell_njobs) return;
    shell_jobs[i] = shell_jobs[--shell_njobs];
}

static int job_add(pid_t pid, const char *id)
{
    if(shell_njobs >= MAX_JOBS) {
        /* evict the oldest background app so RAM stays bounded */
        pid_t old = shell_jobs[0].pid;
        kill(old, SIGKILL);
        waitpid(old, NULL, 0);
        job_remove_at(0);
    }
    struct shell_job *j = &shell_jobs[shell_njobs];
    memset(j, 0, sizeof(*j));
    j->pid = pid;
    snprintf(j->id, sizeof(j->id), "%s", id);
    j->cx = shell_tap_x;
    j->cy = shell_tap_y;
    return shell_njobs++;
}

void shell_job_close(const char *id)
{
    int i = shell_job_find(id);
    if(i < 0) return;
    kill(shell_jobs[i].pid, SIGKILL);
    waitpid(shell_jobs[i].pid, NULL, 0);
    job_remove_at(i);
}

void shell_job_clear(void)
{
    while(shell_njobs > 0) {
        kill(shell_jobs[0].pid, SIGKILL);
        waitpid(shell_jobs[0].pid, NULL, 0);
        job_remove_at(0);
    }
}

void shell_job_cleanup(void) { shell_job_clear(); }

/* Returns 1 when the app put itself in the background (SIGSTOP), 0 when it
 * exited. WUNTRACED is what lets the shell wake up on the suspend. */
static int wait_foreground(pid_t p)
{
    for(;;) {
        int st;
        pid_t r = waitpid(p, &st, WUNTRACED);
        if(r == p) {
            if(WIFSTOPPED(st)) return 1;
            if(WIFEXITED(st) || WIFSIGNALED(st)) return 0;
            continue;
        }
        if(r < 0 && errno == EINTR) continue;
        return 0;
    }
}

/* Apps that can release the display and stop themselves on Home. */
static int job_aware(const char *path)
{
    return !strcmp(path, "/usr/bin/nova-browser")
        || !strcmp(path, "/usr/bin/nova-youtube");
}

static pid_t spawn_app(const char *path, const char *dir, const char *env_start,
                       int handoff_rd, int handoff_wr, int job_env)
{
    pid_t p = fork();
    if(p != 0) return p;

    if(handoff_wr >= 0 && handoff_wr != handoff_rd) close(handoff_wr);
    setsid();
    if(chdir(dir) != 0) { }
    if(job_env || handoff_rd >= 0) {
        char fd[16];
        setenv("NOVA_SHELL_JOB", "1", 1);
        if(handoff_rd >= 0) {
            snprintf(fd, sizeof(fd), "%d", handoff_rd);
            setenv("NOVA_HANDOFF_FD", fd, 1);
        }
    }
    if(env_start) setenv("NOVA_START", env_start, 1);
    execl(path, path, (char *)NULL);
    _exit(127);
}

void shell_launch(int i)
{
#ifdef NOVA_SHELL_HOST
    (void)i;
#else
    if(i < 0 || i >= napps) return;

    struct sapp *a = &apps[i];
    int bi = strcmp(a->exec, "@builtin") ? -1 : builtin_index(a->id);
    const char *env_start = NULL;

    if(bi >= 0) {
        const char *id = BUILTINS[bi].id;
        if(!strcmp(id, "settings")) {
            extern int vq_settings_sub, vq_settings_from;
            if(shell_screen != S_SETTINGS) vq_settings_from = shell_screen;
            vq_settings_sub = 0;
            recent_push(id);
            shell_screen = S_SETTINGS;
            shell_dirty = 1;
            return;
        }
        if(!strcmp(id, "recents")) {
            shell_screen = S_RECENTS;
            shell_dirty = 1;
            return;
        }
        if(!strcmp(id, "phone")) {
            shell_toast("Điện thoại không khả dụng");
            return;
        }
        if(!strcmp(id, "messages")) {
            shell_toast("Chưa có ứng dụng tin nhắn");
            return;
        }
    }

    char path[320], dir[256];
    if(bi >= 0) {
        const char *id = BUILTINS[bi].id;
        snprintf(dir, sizeof(dir), "/");
        if(!strcmp(id, "camera"))
            snprintf(path, sizeof(path), "/usr/bin/nova-camera");
        else if(!strcmp(id, "browser"))
            snprintf(path, sizeof(path), "/usr/bin/nova-browser");
        else if(!strcmp(id, "youtube"))
            snprintf(path, sizeof(path), "/usr/bin/nova-youtube");
        else if(!strcmp(id, "files"))
            snprintf(path, sizeof(path), "/usr/bin/nova-files");
        else if(!strcmp(id, "gallery"))
            snprintf(path, sizeof(path), "/usr/bin/nova-gallery");
        else if(!strcmp(id, "calendar"))
            snprintf(path, sizeof(path), "/usr/bin/nova-calendar");
        else if(!strcmp(id, "weather"))
            snprintf(path, sizeof(path), "/usr/bin/nova-weather");
        else if(!strcmp(id, "music"))
            snprintf(path, sizeof(path), "/usr/bin/nova-music");
        else {
            shell_toast("%s: chưa hỗ trợ", a->name);
            return;
        }
    } else {
        snprintf(dir, sizeof(dir), "%s/%s", APPS_DIR, a->id);
        if(a->exec[0] == '/') snprintf(path, sizeof(path), "%s", a->exec);
        else snprintf(path, sizeof(path), "%s/%s", dir, a->exec);
    }

    if(access(path, X_OK) != 0) {
        shell_toast("%s: không mở được", a->name);
        return;
    }

    recent_push(a->id);

    int ji = shell_job_find(a->id);
    if(ji >= 0 && kill(shell_jobs[ji].pid, 0) != 0) {
        job_remove_at(ji);
        ji = -1;
    }

    int cxp = shell_tap_x, cyp = shell_tap_y;
    pid_t p = -1;
    int suspended = 0;

    if(ji >= 0) {
        /* resume the stopped process; the card expands while it re-inits */
        shell_jobs[ji].stopped = 0;
        shell_jobs[ji].cx = cxp;
        shell_jobs[ji].cy = cyp;
        shell_anim_open(cxp, cyp);
        nv_ui_release();
        p = shell_jobs[ji].pid;
        if(kill(p, SIGCONT) != 0) {
            job_remove_at(ji);
            p = -1;
        }
    } else {
        /* Job-aware apps (the browser) always get NOVA_SHELL_JOB, even
         * when the handoff pipe could not be created: without the env the
         * browser treats Home/Recents gestures as "quit" and gets thrown
         * out of the job instead of suspending. */
        int aware = job_aware(path);
        int gate = 0;
        int hp[2] = { -1, -1 };
        if(aware && pipe(hp) == 0) {
            p = spawn_app(path, dir, env_start, hp[0], hp[1], 1);
            if(p > 0) close(hp[0]);
            else { close(hp[0]); close(hp[1]); hp[0] = hp[1] = -1; }
            gate = p > 0;
        }

        shell_anim_open(cxp, cyp);
        nv_ui_release();

        if(!gate) {
            p = spawn_app(path, dir, env_start, -1, -1, aware);
        } else {
            char c = '1';
            ssize_t wr = write(hp[1], &c, 1);
            (void)wr;
            close(hp[1]);
        }
        if(p > 0) job_add(p, a->id);
    }

    if(p > 0) {
        suspended = wait_foreground(p);
        int j2 = shell_job_find(a->id);
        if(j2 >= 0) {
            if(suspended) shell_jobs[j2].stopped = 1;
            else job_remove_at(j2);
        }
    }

    char nx[16] = "";
    nv_read_str(STATE_DIR "/after_app", nx, sizeof(nx));
    unlink(STATE_DIR "/after_app");

    nv_ui_init();
    shell_anim_close(cxp, cyp);
    nv_drain_input();
    shell_scan_apps();
    shell_screen = !strcmp(nx, "recents") ? S_RECENTS :
                   !strcmp(nx, "control") ? S_CONTROL : S_HOME;
    shell_dirty = 1;
#endif
}

/* ---------- startup ---------- */
void shell_init_state(void)
{
    mkdir(STATE_DIR, 0755);

    char th[16] = "";
    nv_read_str(THEME_FILE, th, sizeof(th));
    if(strstr(th, "light")) shell_theme_dark = 0;

    shell_bright = nv_read_int(BRIGHT_FILE, 3200);
    if(shell_bright <= 0) shell_bright = 3200;
    if(shell_bright < 40) shell_bright = 40;
    if(shell_bright > 4095) shell_bright = 4095;
    nv_backlight(shell_bright);

    st_torch = nv_read_int(STATE_DIR "/torch", 0);
    shell_haptics = nv_read_int(STATE_DIR "/haptics", 1);
    shell_deepsleep = nv_read_int(STATE_DIR "/deepsleep", 0);
    shell_cpu_mode = nv_read_int(STATE_DIR "/cpumode", 0);
    if(shell_cpu_mode < 0 || shell_cpu_mode > 2) shell_cpu_mode = 0;
    shell_volume = nv_read_int(STATE_DIR "/volume", 50);
    if(shell_volume < 0) shell_volume = 0;
    if(shell_volume > 100) shell_volume = 100;

    shell_scan_apps();

    char ids[128] = "";
    nv_read_str(STATE_DIR "/recent", ids, sizeof(ids));
    nrecent = 0;
    char *save = NULL;
    for(char *tok = strtok_r(ids, " \n", &save); tok && nrecent < MAX_RECENT;
        tok = strtok_r(NULL, " \n", &save)) {
        if(app_find(tok) >= 0)
            snprintf(recent_ids[nrecent++], sizeof(recent_ids[0]), "%s", tok);
    }

    if(access(APPS_DIR, F_OK) != 0) {
        static const char *demo[] = {
            "files", "camera", "gallery", "music", "terminal", "settings",
            "clock", "notes", "maps", "mail", "calc", "weather",
            "browser", "store", "phone", "messages"
        };
        int n = (int)(sizeof(demo) / sizeof(demo[0]));
        for(int i = 0; i < n && napps < MAX_APPS; i++) {
            if(app_find(demo[i]) >= 0) continue;
            struct sapp *a = &apps[napps];
            snprintf(a->id, sizeof(a->id), "%s", demo[i]);
            snprintf(a->name, sizeof(a->name), "%s", demo[i]);
            snprintf(a->exec, sizeof(a->exec), "run");
            napps++;
        }
    }
}

void shell_persist_recent(void)
{
    char buf[MAX_RECENT * 34] = "";
    for(int i = 0; i < nrecent; i++) {
        strncat(buf, recent_ids[i], sizeof(buf) - strlen(buf) - 2);
        strncat(buf, "\n", sizeof(buf) - strlen(buf) - 1);
    }
    state_write(STATE_DIR "/recent", buf);
}
