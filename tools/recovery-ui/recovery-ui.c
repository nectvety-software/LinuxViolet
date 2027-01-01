/* NovaLinux recovery touch UI - framebuffer + evdev, no external libraries */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/reboot.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#include "font8x16.h"

#define CONF_FILE   "/etc/recovery.conf"
#define TASK_LOG    "/tmp/ui-task.log"

#define C_BG      0x0b0f14
#define C_PANEL   0x141c25
#define C_PANEL2  0x1b2733
#define C_BORDER  0x2a3a49
#define C_TEXT    0xe8eef4
#define C_DIM     0x8fa1b3
#define C_ACCENT  0x00c853
#define C_DANGER  0xff5252
#define C_WARN    0xffb300

static struct {
    int fd, w, h, bpp, stride, rgb565, drm;
    uint8_t *mem;
    size_t len;
    uint32_t drm_fb_id;
} fb;

static int use_drm;

static inline void putpx(int x, int y, uint32_t rgb)
{
    if (x < 0 || y < 0 || x >= fb.w || y >= fb.h)
        return;
    if (fb.rgb565) {
        uint8_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
        uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        *(uint16_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 2) = v;
    } else {
        *(uint32_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 4) = rgb;
    }
}

static void fill_rect(int x, int y, int w, int h, uint32_t rgb)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb.w) w = fb.w - x;
    if (y + h > fb.h) h = fb.h - y;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            putpx(x + i, y + j, rgb);
}

static void frame_rect(int x, int y, int w, int h, int t, uint32_t rgb)
{
    fill_rect(x, y, w, t, rgb);
    fill_rect(x, y + h - t, w, t, rgb);
    fill_rect(x, y, t, h, rgb);
    fill_rect(x + w - t, y, t, h, rgb);
}

static int text_w(int s, const char *str)
{
    return (int)strlen(str) * 8 * s;
}

static void text(int x, int y, int s, uint32_t rgb, const char *str)
{
    for (const char *p = str; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || c > 126) c = '?';
        const unsigned char *g = font8x16 + (size_t)c * 16;
        for (int row = 0; row < 16; row++) {
            unsigned char bits = g[row];
            for (int col = 0; col < 8; col++)
                if (bits & (0x80 >> col))
                    fill_rect(x + col * s, y + row * s, s, s, rgb);
        }
        x += 8 * s;
    }
}

static void text_center(int y, int s, uint32_t rgb, const char *str)
{
    int x = (fb.w - text_w(s, str)) / 2;
    if (x < 0) x = 0;
    text(x, y, s, rgb, str);
}

static void backlight_on(void)
{
    static const char *paths[] = {
        "/sys/class/backlight/panel0-backlight/brightness",
        "/sys/class/backlight/backlight/brightness", NULL };
    for (int i = 0; paths[i]; i++) {
        int f = open(paths[i], O_WRONLY);
        if (f < 0) continue;
        write(f, "255", 3);
        close(f);
        return;
    }
}

static void ui_present(void)
{
    if (!use_drm)
        return;
    struct drm_mode_fb_dirty_cmd d;
    memset(&d, 0, sizeof(d));
    d.fb_id = fb.drm_fb_id;
    ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

/* Direct KMS setup on /dev/dri/card0: connector -> mode -> dumb fb -> crtc. */
static int drm_init(void)
{
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0)
        return -1;
    ioctl(fd, DRM_IOCTL_SET_MASTER, 0);

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        fprintf(stderr, "drm: getresources failed: %s\n", strerror(errno));
        goto fail;
    }
    fprintf(stderr, "drm: conns=%u crtcs=%u encs=%u fbs=%u\n",
            res.count_connectors, res.count_crtcs, res.count_encoders, res.count_fbs);

    uint32_t conns[32], crtcs[32];
    memset(conns, 0, sizeof(conns));
    memset(crtcs, 0, sizeof(crtcs));
    uint32_t nconn = res.count_connectors, ncrtc = res.count_crtcs;
    if (nconn > 32) nconn = 32;
    if (ncrtc > 32) ncrtc = 32;
    res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
    res.count_connectors = nconn;
    res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
    res.count_crtcs = ncrtc;
    res.fb_id_ptr = 0; res.count_fbs = 0;
    res.encoder_id_ptr = 0; res.count_encoders = 0;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        goto fail;

    uint32_t conn_id = 0, crtc_id = 0;
    struct drm_mode_modeinfo mode;
    memset(&mode, 0, sizeof(mode));
    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector c;
        struct drm_mode_modeinfo modes[8];
        uint32_t encs[8];
        memset(&c, 0, sizeof(c));
        memset(modes, 0, sizeof(modes));
        memset(encs, 0, sizeof(encs));
        c.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
            continue;
        fprintf(stderr, "drm: conn %u type=%u status=%u modes=%u enc=%u encs=%u\n",
                conns[i], c.connector_type, c.connection, c.count_modes,
                c.encoder_id, c.count_encoders);
        if (c.connection != 1 || c.count_modes == 0)
            continue;
        c.modes_ptr = (uint64_t)(uintptr_t)modes;
        c.count_modes = 8;
        c.encoders_ptr = (uint64_t)(uintptr_t)encs;
        c.count_encoders = 8;
        c.props_ptr = 0; c.count_props = 0;
        c.prop_values_ptr = 0;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
            continue;
        uint32_t enc_ids[8];
        uint32_t nenc = c.count_encoders > 8 ? 8 : c.count_encoders;
        memcpy(enc_ids, encs, sizeof(uint32_t) * nenc);
        if (c.encoder_id) {
            enc_ids[0] = c.encoder_id;
            nenc = 1;
        }
        for (uint32_t x = 0; x < nenc && !crtc_id; x++) {
            struct drm_mode_get_encoder e;
            memset(&e, 0, sizeof(e));
            e.encoder_id = enc_ids[x];
            if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) < 0)
                continue;
            uint32_t crt = e.crtc_id;
            if (!crt) {
                for (uint32_t k = 0; k < res.count_crtcs; k++) {
                    if (e.possible_crtcs & (1u << k)) { crt = crtcs[k]; break; }
                }
            }
            if (!crt)
                continue;
            conn_id = c.connector_id;
            crtc_id = crt;
            mode = modes[0];
        }
        if (crtc_id)
            break;
    }
    if (!conn_id || !crtc_id) {
        fprintf(stderr, "drm: no usable connector/crtc (conn=%u crtc=%u)\n", conn_id, crtc_id);
        goto fail;
    }
    fprintf(stderr, "drm: conn=%u crtc=%u mode=%s %ux%u\n", conn_id, crtc_id,
            mode.name, mode.hdisplay, mode.vdisplay);

    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof(cd));
    cd.width = mode.hdisplay;
    cd.height = mode.vdisplay;
    cd.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) {
        fprintf(stderr, "drm: create_dumb failed: %s\n", strerror(errno));
        goto fail;
    }

    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = cd.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0) {
        fprintf(stderr, "drm: map_dumb failed: %s\n", strerror(errno));
        goto fail;
    }
    uint8_t *mem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
    if (mem == MAP_FAILED)
        goto fail;

    struct drm_mode_fb_cmd2 f;
    memset(&f, 0, sizeof(f));
    f.width = cd.width;
    f.height = cd.height;
    f.pixel_format = DRM_FORMAT_XRGB8888;
    f.handles[0] = cd.handle;
    f.pitches[0] = cd.pitch;
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0) {
        fprintf(stderr, "drm: addfb2 failed: %s\n", strerror(errno));
        goto fail;
    }

    struct drm_mode_crtc crt;
    memset(&crt, 0, sizeof(crt));
    crt.crtc_id = crtc_id;
    crt.fb_id = f.fb_id;
    crt.set_connectors_ptr = (uint64_t)(uintptr_t)&conn_id;
    crt.count_connectors = 1;
    crt.mode_valid = 1;
    crt.mode = mode;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crt) < 0) {
        fprintf(stderr, "drm: setcrtc failed: %s\n", strerror(errno));
        goto fail;
    }

    fb.fd = fd;
    fb.mem = mem;
    fb.w = cd.width;
    fb.h = cd.height;
    fb.stride = cd.pitch;
    fb.len = cd.size;
    fb.bpp = 32;
    fb.rgb565 = 0;
    fb.drm = 1;
    fb.drm_fb_id = f.fb_id;
    use_drm = 1;
    backlight_on();
    return 0;
fail:
    close(fd);
    return -2;
}

static int fb_init(void)
{
    fb.fd = open("/dev/fb0", O_RDWR);
    if (fb.fd >= 0) {
        struct fb_var_screeninfo var;
        struct fb_fix_screeninfo fix;
        if (ioctl(fb.fd, FBIOGET_VSCREENINFO, &var) == 0 &&
            ioctl(fb.fd, FBIOGET_FSCREENINFO, &fix) == 0) {
            fb.w = var.xres;
            fb.h = var.yres;
            fb.bpp = var.bits_per_pixel;
            fb.stride = fix.line_length;
            fb.len = fix.smem_len;
            fb.rgb565 = (fb.bpp == 16);
            fb.mem = mmap(NULL, fb.len, PROT_READ | PROT_WRITE, MAP_SHARED, fb.fd, 0);
            if (fb.mem != MAP_FAILED && (fb.bpp == 32 || fb.bpp == 16)) {
                ioctl(fb.fd, FBIOBLANK, 0);
                backlight_on();
                return 0;
            }
        }
        close(fb.fd);
    }
    return drm_init();
}

/* ---------- configuration ---------- */
static char nova_boot_url[256] = "http://192.168.42.2:8000/boot-novalinux.img";
static char nova_boot_sha[80];
static char lin_boot_url[256]  = "http://192.168.42.2:8000/boot-lineage.img";
static char lin_boot_sha[80];
static char nova_rec_url[256]  = "http://192.168.42.2:8000/recovery-novalinux.img";
static char nova_rec_sha[80];
static char lin_rec_url[256]   = "http://192.168.42.2:8000/recovery-lineage.img";
static char lin_rec_sha[80];

static void load_conf(void)
{
    FILE *f = fopen(CONF_FILE, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*v == ' ') v++;
        char *nl = strpbrk(v, "\r\n"); if (nl) *nl = 0;
        if (!strcmp(k, "NOVA_BOOT_URL")) snprintf(nova_boot_url, sizeof(nova_boot_url), "%s", v);
        else if (!strcmp(k, "NOVA_BOOT_SHA")) snprintf(nova_boot_sha, sizeof(nova_boot_sha), "%s", v);
        else if (!strcmp(k, "LIN_BOOT_URL")) snprintf(lin_boot_url, sizeof(lin_boot_url), "%s", v);
        else if (!strcmp(k, "LIN_BOOT_SHA")) snprintf(lin_boot_sha, sizeof(lin_boot_sha), "%s", v);
        else if (!strcmp(k, "NOVA_REC_URL")) snprintf(nova_rec_url, sizeof(nova_rec_url), "%s", v);
        else if (!strcmp(k, "NOVA_REC_SHA")) snprintf(nova_rec_sha, sizeof(nova_rec_sha), "%s", v);
        else if (!strcmp(k, "LIN_REC_URL")) snprintf(lin_rec_url, sizeof(lin_rec_url), "%s", v);
        else if (!strcmp(k, "LIN_REC_SHA")) snprintf(lin_rec_sha, sizeof(lin_rec_sha), "%s", v);
    }
    fclose(f);
}

/* ---------- actions ---------- */
enum { ACT_FLASH, ACT_PARTS, ACT_SHELL, ACT_REBOOT, ACT_POWEROFF };
struct action {
    const char *label;
    const char *sub;
    int kind;
    const char *part;
    const char *url;
    const char *sha;
};
static struct action actions[] = {
    { "Install NovaLinux",  "boot (p76)  -  Alpine console",   ACT_FLASH, "boot",     nova_boot_url, nova_boot_sha },
    { "Restore LineageOS",  "boot (p76)  -  Android",          ACT_FLASH, "boot",     lin_boot_url,  lin_boot_sha  },
    { "Install NovaLinux recovery", "recovery (p77) - this UI", ACT_FLASH, "recovery", nova_rec_url,  nova_rec_sha  },
    { "Restore LineageOS recovery", "recovery (p77) - Lineage", ACT_FLASH, "recovery", lin_rec_url,   lin_rec_sha   },
    { "Show partitions",    "GPT table of /dev/mmcblk0",        ACT_PARTS, NULL, NULL, NULL },
    { "Fastboot Shell",     "touch terminal + fastboot commands", ACT_SHELL, NULL, NULL, NULL },
    { "Reboot",             "restart the device",               ACT_REBOOT, NULL, NULL, NULL },
    { "Power off",          "shut down",                        ACT_POWEROFF, NULL, NULL, NULL },
};
#define NACT ((int)(sizeof(actions) / sizeof(actions[0])))

/* ---------- ui state ---------- */
enum { SCR_MENU, SCR_CONFIRM, SCR_RUN, SCR_RESULT, SCR_PARTS };
static int screen = SCR_MENU;
static int selected = 0;
static int confirm_focus = 1;   /* 0 = Yes, 1 = Cancel (safe default) */
static int confirm_action = -1;
static int result_ok;
static char task_log[8192];
static char parts_text[8192];
static char task_title[128];
static int tick;

/* ---------- input ---------- */
#define MAX_FD 8
static int in_fd[MAX_FD];
static int in_touch[MAX_FD];
static int in_n;

/* touch protocol B state, one slot is enough for this size of UI */
static int tcur_x, tcur_y, tactive;
static int cur_slot = 0;

static int is_touch_name(const char *n)
{
    return strstr(n, "NVT") || strstr(n, "touch") || strstr(n, "Touch") ||
           strstr(n, "ts");
}

static void input_scan(void)
{
    in_n = 0;
    for (int i = 0; i < 10 && in_n < MAX_FD; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[128] = "";
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) {
            close(fd); continue;
        }
        in_fd[in_n] = fd;
        in_touch[in_n] = is_touch_name(name);
        in_n++;
    }
}

/* returns: 1 = click(x,y), 2 = key(code); fills coords/code */
static int input_poll(int *cx, int *cy)
{
    int got = 0;
    for (int i = 0; i < in_n; i++) {
        struct input_event ev;
        while (read(in_fd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_MT_SLOT) cur_slot = ev.value;
                else if (ev.code == ABS_MT_TRACKING_ID) {
                    if (ev.value == -1) {
                        if (tactive) { *cx = tcur_x; *cy = tcur_y; got = 1; tactive = 0; }
                    } else {
                        tactive = 1;
                    }
                } else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                    tcur_x = ev.value;
                    if (ev.code == ABS_X) { *cx = tcur_x; *cy = tcur_y; tactive = 1; }
                } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                    tcur_y = ev.value;
                }
            } else if (ev.type == EV_KEY) {
                if (ev.code == BTN_TOUCH) {
                    if (ev.value == 0 && tactive) { *cx = tcur_x; *cy = tcur_y; got = 1; tactive = 0; }
                    else if (ev.value == 1) tactive = 1;
                } else if (ev.value == 1) {
                    *cx = ev.code; got = 2;
                }
            }
        }
    }
    return got;
}

/* ---------- rendering ---------- */
static void draw_header(void)
{
    text_center(70, 5, C_ACCENT, "NovaLinux Recovery");
    text_center(170, 2, C_DIM, "violet / sm6150  -  recovery installer");
}

static void menu_layout(int i, int *x, int *y, int *w, int *h)
{
    *x = 60;
    *w = fb.w - 120;
    *h = 170;
    *y = 260 + i * (*h + 22);
}

static void draw_row(int i)
{
    int x, y, w, h;
    menu_layout(i, &x, &y, &w, &h);
    int sel = (i == selected);
    fill_rect(x, y, w, h, sel ? C_PANEL2 : C_PANEL);
    if (sel) {
        fill_rect(x, y, 12, h, C_ACCENT);
        frame_rect(x, y, w, h, 2, C_ACCENT);
    } else {
        frame_rect(x, y, w, h, 2, C_BORDER);
    }
    const struct action *a = &actions[i];
    int have_src = (a->kind != ACT_FLASH) || (a->url && a->url[0]);
    text(x + 60, y + 34, 3, have_src ? C_TEXT : C_WARN, a->label);
    text(x + 60, y + 106, 2, C_DIM, a->sub);
    if (a->kind == ACT_FLASH && !have_src)
        text(x + w - 420, y + 106, 2, C_WARN, "(image not configured)");
}

static void draw_menu(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    draw_header();
    for (int i = 0; i < NACT; i++)
        draw_row(i);
    text_center(fb.h - 120, 2, C_DIM, "SSH root@192.168.42.1 (novalinux)");
    text_center(fb.h - 80, 2, C_DIM, "PC image server: http://192.168.42.2:8000");
    ui_present();
}

static void draw_confirm(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    draw_header();
    int bw = fb.w - 160, bh = 760, bx = 80, by = 700;
    fill_rect(bx, by, bw, bh, C_PANEL);
    frame_rect(bx, by, bw, bh, 3, C_ACCENT);
    text(bx + 50, by + 40, 3, C_ACCENT, "Confirm write");
    const struct action *a = &actions[confirm_action];
    char line[256];
    snprintf(line, sizeof(line), "Target: %s (p76/p77)", a->part);
    text(bx + 50, by + 140, 2, C_TEXT, line);
    snprintf(line, sizeof(line), "Source: %s", strrchr(a->url, '/') ? strrchr(a->url, '/') + 1 : a->url);
    text(bx + 50, by + 200, 2, C_TEXT, line);
    if (a->sha[0]) {
        snprintf(line, sizeof(line), "sha256: %.16s...", a->sha);
        text(bx + 50, by + 260, 2, C_DIM, line);
    }
    text(bx + 50, by + 330, 2, C_DIM, "The partition is written and read back");
    text(bx + 50, by + 380, 2, C_DIM, "byte for byte before success is shown.");
    int yx = bx + 70, cw = 360, ch = 130, yy = by + bh - 220;
    fill_rect(yx, yy, cw, ch, confirm_focus == 0 ? C_ACCENT : C_PANEL2);
    frame_rect(yx, yy, cw, ch, 2, C_ACCENT);
    text(yx + (cw - text_w(3, "YES")) / 2, yy + 40, 3,
         confirm_focus == 0 ? C_BG : C_TEXT, "YES");
    int cx = bx + bw - 70 - cw;
    fill_rect(cx, yy, cw, ch, confirm_focus == 1 ? C_DANGER : C_PANEL2);
    frame_rect(cx, yy, cw, ch, 2, C_DANGER);
    text(cx + (cw - text_w(3, "CANCEL")) / 2, yy + 40, 3,
         confirm_focus == 1 ? C_BG : C_TEXT, "CANCEL");
    ui_present();
}

static void draw_log_lines(int x, int y, int s, int maxlines, uint32_t col)
{
    char buf[8192];
    snprintf(buf, sizeof(buf), "%s", task_log);
    char *lines[256];
    int n = 0;
    char *p = buf;
    while (p && *p && n < 256) {
        lines[n++] = p;
        char *nl = strchr(p, '\n');
        if (nl) { *nl = 0; p = nl + 1; } else break;
    }
    int start = n > maxlines ? n - maxlines : 0;
    int maxchars = (fb.w - 2 * x) / (8 * s);
    for (int i = start; i < n; i++) {
        char cut[256];
        snprintf(cut, sizeof(cut), "%s", lines[i]);
        if ((int)strlen(cut) > maxchars) cut[maxchars] = 0;
        text(x, y + (i - start) * (16 * s + 14), s, col, cut);
    }
}

static void draw_running(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    text(60, 90, 4, C_ACCENT, "Working...");
    static const char spin[] = "|/-\\";
    char sp[2] = { spin[tick % 4], 0 };
    text(fb.w - 120, 90, 4, C_ACCENT, sp);
    text(60, 190, 2, C_TEXT, task_title);
    text(60, 240, 2, C_WARN, "Keep USB cable connected. Do not power off.");
    fill_rect(60, 300, fb.w - 120, 3, C_BORDER);
    draw_log_lines(60, 340, 2, 55, C_DIM);
    ui_present();
}

static void draw_result(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    text_center(110, 6, result_ok ? C_ACCENT : C_DANGER,
                result_ok ? "VERIFIED" : "FAILED");
    text_center(230, 2, C_TEXT, task_title);
    text(60, 330, 2, C_DIM, "Last output:");
    draw_log_lines(60, 380, 2, 48, C_DIM);
    text_center(fb.h - 100, 2, C_DIM, "Tap anywhere to return to the menu");
    ui_present();
}

static void draw_parts(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    text(60, 70, 4, C_ACCENT, "Partitions of /dev/mmcblk0");
    text(60, 140, 2, C_DIM, "name / partno / size (MiB)");
    char buf[8192];
    snprintf(buf, sizeof(buf), "%s", parts_text);
    char *p = buf;
    int y = 200;
    while (p && *p && y < fb.h - 60) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        char line[128];
        char name[64]; unsigned part; unsigned long kib;
        if (sscanf(p, "%63s %u %lu", name, &part, &kib) == 3) {
            snprintf(line, sizeof(line), "%-14s  p%-4u  %lu MiB", name, part, kib / 1024);
            text(60, y, 2, C_TEXT, line);
            y += 24;
        }
        if (!nl) break;
        p = nl + 1;
    }
    text_center(fb.h - 60, 2, C_DIM, "Tap anywhere to return");
    ui_present();
}

/* ---------- actions ---------- */
static void load_log(void)
{
    int fd = open(TASK_LOG, O_RDONLY);
    if (fd < 0) return;
    ssize_t n = read(fd, task_log, sizeof(task_log) - 1);
    if (n < 0) n = 0;
    task_log[n] = 0;
    close(fd);
}

static void trim_log(void)
{
    /* keep the last ~7.5 KiB so the interesting tail is always shown */
    size_t len = strlen(task_log);
    if (len < sizeof(task_log) - 512) return;
    size_t cut = len - (sizeof(task_log) - 1024);
    char *nl = strchr(task_log + cut, '\n');
    if (nl) cut = (size_t)(nl - task_log) + 1;
    memmove(task_log, task_log + cut, len - cut + 1);
}

static int task_pid = 0;

static void start_task(const char *cmd, const char *title)
{
    snprintf(task_title, sizeof(task_title), "%s", title);
    unlink(TASK_LOG);
    task_log[0] = 0;
    pid_t pid = fork();
    if (pid == 0) {
        int f = open(TASK_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { dup2(f, 1); dup2(f, 2); close(f); }
        execl("/bin/sh", "sh", "-c", cmd, NULL);
        _exit(127);
    }
    task_pid = (pid > 0) ? (int)pid : 0;
    screen = SCR_RUN;
    draw_running();
}

static void poll_task(void)
{
    if (!task_pid) return;
    int st = 0;
    pid_t r = waitpid((pid_t)task_pid, &st, WNOHANG);
    load_log();
    trim_log();
    if (r == (pid_t)task_pid || (r < 0 && errno == ECHILD)) {
        task_pid = 0;
        load_log();
        trim_log();
        result_ok = strstr(task_log, "VERIFIED:") != NULL;
        screen = SCR_RESULT;
        draw_result();
    } else {
        tick++;
        draw_running();
    }
}

static void do_flash(const struct action *a)
{
    char cmd[1024];
    if (a->sha[0])
        snprintf(cmd, sizeof(cmd), "/usr/bin/flash-image %s '%s' %s -y",
                 a->part, a->url, a->sha);
    else
        snprintf(cmd, sizeof(cmd), "/usr/bin/flash-image %s '%s' -y",
                 a->part, a->url);
    start_task(cmd, a->label);
}

static void do_parts(void)
{
    FILE *p = popen("/usr/bin/gptnames 2>/dev/null", "r");
    size_t len = 0;
    parts_text[0] = 0;
    if (p) {
        len = fread(parts_text, 1, sizeof(parts_text) - 1, p);
        pclose(p);
    }
    parts_text[len] = 0;
    screen = SCR_PARTS;
    draw_parts();
}

static void reboot_now(void)
{
    sync();
    reboot(RB_AUTOBOOT);
    while (1) pause();
}

static void poweroff_now(void)
{
    sync();
    reboot(RB_POWER_OFF);
    while (1) pause();
}

/* Hand the display (fb0/DRM master) to /usr/bin/fastboot-shell, wait until it
 * exits (its Exit key), then take the display back and redraw the menu. */
static void fb_release(void)
{
    if (fb.mem && fb.mem != MAP_FAILED)
        munmap(fb.mem, fb.len);
    if (fb.fd >= 0)
        close(fb.fd);
    fb.mem = NULL;
    fb.fd = -1;
    use_drm = 0;
}

static void launch_fastboot_shell(void)
{
    sync();
    fb_release();
    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/bin/fastboot-shell", "fastboot-shell", NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    if (fb_init() < 0) {
        fprintf(stderr, "recovery-ui: display re-init failed after fastboot-shell\n");
        _exit(1);
    }
    input_scan();
    screen = SCR_MENU;
    selected = 0;
    draw_menu();
}

static void activate(int i)
{
    const struct action *a = &actions[i];
    if (a->kind == ACT_FLASH) {
        if (!a->url[0]) return;
        confirm_action = i;
        confirm_focus = 1;
        screen = SCR_CONFIRM;
        draw_confirm();
    } else if (a->kind == ACT_PARTS) {
        do_parts();
    } else if (a->kind == ACT_SHELL) {
        launch_fastboot_shell();
    } else if (a->kind == ACT_REBOOT) {
        reboot_now();
    } else if (a->kind == ACT_POWEROFF) {
        poweroff_now();
    }
}

static void click_menu(int x, int y)
{
    for (int i = 0; i < NACT; i++) {
        int rx, ry, rw, rh;
        menu_layout(i, &rx, &ry, &rw, &rh);
        if (x >= rx && x < rx + rw && y >= ry && y < ry + rh) {
            selected = i;
            draw_menu();
            activate(i);
            return;
        }
    }
}

static void click_confirm(int x, int y)
{
    int bw = fb.w - 160, bh = 760, bx = 80, by = 700;
    int yx = bx + 70, cw = 360, ch = 130, yy = by + bh - 220;
    int cx = bx + bw - 70 - cw;
    if (x >= yx && x < yx + cw && y >= yy && y < yy + ch) {
        const struct action *a = &actions[confirm_action];
        do_flash(a);
    } else if (x >= cx && x < cx + cw && y >= yy && y < yy + ch) {
        screen = SCR_MENU;
        draw_menu();
    }
}

/* ---------- key handling ---------- */
#define K_VOLUP   115
#define K_VOLDOWN 114
#define K_POWER   116
#define K_ENTER   28

static void handle_key(int code)
{
    if (screen == SCR_RUN) return;
    if (screen == SCR_MENU) {
        if (code == K_VOLUP) { selected = (selected + NACT - 1) % NACT; draw_menu(); }
        else if (code == K_VOLDOWN) { selected = (selected + 1) % NACT; draw_menu(); }
        else if (code == K_POWER || code == K_ENTER) activate(selected);
    } else if (screen == SCR_CONFIRM) {
        if (code == K_VOLUP || code == K_VOLDOWN) {
            confirm_focus = !confirm_focus;
            draw_confirm();
        } else if (code == K_POWER || code == K_ENTER) {
            if (confirm_focus == 0) do_flash(&actions[confirm_action]);
            else { screen = SCR_MENU; draw_menu(); }
        }
    } else {
        screen = SCR_MENU;
        draw_menu();
    }
}

/* ---------- main ---------- */
int main(void)
{
    load_conf();
    if (fb_init() < 0) {
        fprintf(stderr, "recovery-ui: framebuffer unavailable\n");
        return 1;
    }
    input_scan();
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    text_center(fb.h / 2 - 40, 5, C_ACCENT, "NovaLinux Recovery");
    text_center(fb.h / 2 + 60, 2, C_DIM, "starting...");
    ui_present();
    usleep(150000);
    draw_menu();

    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        int maxfd = -1;
        for (int i = 0; i < in_n; i++) {
            FD_SET(in_fd[i], &set);
            if (in_fd[i] > maxfd) maxfd = in_fd[i];
        }
        struct timeval tv = { 0, 200000 };
        int r = select(maxfd + 1, &set, NULL, NULL, &tv);
        if (r > 0) {
            int x = 0, y = 0;
            int got = input_poll(&x, &y);
            if (got == 1) {
                if (screen == SCR_MENU) click_menu(x, y);
                else if (screen == SCR_CONFIRM) click_confirm(x, y);
                else if (screen != SCR_RUN) { screen = SCR_MENU; draw_menu(); }
            } else if (got == 2) {
                handle_key(x);
            }
        }
        if (screen == SCR_RUN)
            poll_task();
    }
    return 0;
}
