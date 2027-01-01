/* NovaLinux Fastboot Shell - standalone touch terminal UI (DRM/fbdev + evdev).
 *
 * Runs on the phone like recovery-ui (no external libraries, ASCII 8x16 font):
 *   - full-screen terminal backed by a real PTY (/bin/sh)
 *   - on-screen QWERTY/symbol keyboard for touchscreens + USB/volume key input
 *   - `fastboot ...` commands are provided by /usr/bin/fastboot (companion shim)
 *
 * Build (device, static):
 *   aarch64-linux-gnu-gcc-12 -static -Os -s -o fastboot-shell fastboot-shell.c
 * Build (host preview / self test):
 *   gcc -O2 -DFB_HOST -o fastboot-shell-host fastboot-shell.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <signal.h>
#include <time.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <linux/input.h>
#include <linux/fb.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#include "font8x16.h"

#define VERSION "1.0"

#define C_BG      0x05090d
#define C_PANEL   0x141c25
#define C_PANEL2  0x1b2733
#define C_BORDER  0x2a3a49
#define C_TEXT    0xe8eef4
#define C_DIM     0x8fa1b3
#define C_ACCENT  0x00c853
#define C_DANGER  0xff5252
#define C_WARN    0xffb300
#define C_KEY     0x1b2733
#define C_KEY_ON  0x14352f

#define TSCALE    2
#define CW        (8 * TSCALE)
#define CH        (16 * TSCALE)
#define LH        (CH + 4)
#define PAD_X     16

#define MAXL      300
#define MAXC      96

/* ------------------------------------------------------------------ */
/* Framebuffer / DRM                                                   */
/* ------------------------------------------------------------------ */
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
    if (w <= 0 || h <= 0) return;
    if (fb.rgb565) {
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                putpx(x + i, y + j, rgb);
    } else {
        for (int j = 0; j < h; j++) {
            uint32_t *row = (uint32_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
            for (int i = 0; i < w; i++) row[i] = rgb;
        }
    }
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
        if (c < 32 || c > 126) c = ' ';
        const unsigned char *g = font8x16 + (size_t)c * 16;
        for (int row = 0; row < 16; row++) {
            unsigned char bits = g[row];
            if (!bits) continue;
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

#ifndef FB_HOST
static void backlight_on(void)
{
    static const char *paths[] = {
        "/sys/class/backlight/panel0-backlight/brightness",
        "/sys/class/backlight/backlight/brightness", NULL };
    for (int i = 0; paths[i]; i++) {
        int f = open(paths[i], O_WRONLY);
        if (f < 0) continue;
        if (write(f, "255", 3) < 0) {}
        close(f);
        return;
    }
}
#endif

static void ui_present(void)
{
    if (!use_drm || fb.fd < 0)
        return;
    struct drm_mode_fb_dirty_cmd d;
    memset(&d, 0, sizeof(d));
    d.fb_id = fb.drm_fb_id;
    ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

/* ------------------------------------------------------------------ */
/* Device display drivers (copied from recovery-ui)                    */
/* ------------------------------------------------------------------ */
#ifndef FB_HOST
static int drm_init(void)
{
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0)
        return -1;
    ioctl(fd, DRM_IOCTL_SET_MASTER, 0);

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        goto fail;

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
    if (!conn_id || !crtc_id)
        goto fail;

    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof(cd));
    cd.width = mode.hdisplay;
    cd.height = mode.vdisplay;
    cd.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0)
        goto fail;

    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = cd.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
        goto fail;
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
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
        goto fail;

    struct drm_mode_crtc crt;
    memset(&crt, 0, sizeof(crt));
    crt.crtc_id = crtc_id;
    crt.fb_id = f.fb_id;
    crt.set_connectors_ptr = (uint64_t)(uintptr_t)&conn_id;
    crt.count_connectors = 1;
    crt.mode_valid = 1;
    crt.mode = mode;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crt) < 0)
        goto fail;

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
        fb.fd = -1;
    }
    return drm_init();
}
#else
static int fb_init(void)
{
    fb.w = 1080;
    fb.h = 2340;
    fb.bpp = 32;
    fb.rgb565 = 0;
    fb.stride = fb.w * 4;
    fb.len = (size_t)fb.stride * fb.h;
    fb.mem = (uint8_t *)calloc(1, fb.len);
    if (!fb.mem) return -1;
    fb.fd = -1;
    fb.drm = 0;
    use_drm = 0;
    return 0;
}
#endif

/* ------------------------------------------------------------------ */
/* Terminal emulator (simple line buffer, ASCII, strips ANSI)          */
/* ------------------------------------------------------------------ */
static char tlines[MAXL][MAXC + 1];
static int tlen[MAXL];
static int cur_l = 0, cur_c = 0;
static int cols = 65, rows = 40;
static int view_offset = 0;
static int term_y0, term_y1;
static int dirty = 1;

enum { S_NONE, S_ESC, S_CSI };
static int esc_state = S_NONE;

static void term_clear_screen(void)
{
    for (int i = 0; i < MAXL; i++) { tlines[i][0] = 0; tlen[i] = 0; }
    cur_l = 0; cur_c = 0; view_offset = 0;
}

static void term_newline(void)
{
    cur_c = 0;
    if (cur_l + 1 >= MAXL) {
        memmove(tlines[0], tlines[1], sizeof(tlines[0]) * (MAXL - 1));
        memmove(tlen, tlen + 1, sizeof(tlen[0]) * (MAXL - 1));
        cur_l = MAXL - 1;
    } else {
        cur_l++;
    }
    tlines[cur_l][0] = 0;
    tlen[cur_l] = 0;
    cur_c = 0;
    view_offset = 0;
}

static void term_putc(int c)
{
    if (c == '\n') { term_newline(); return; }
    if (c == '\r') { cur_c = 0; return; }
    if (c == '\b') { if (cur_c > 0) cur_c--; return; }
    if (c == '\t') {
        int nc = (cur_c + 8) & ~7;
        while (cur_c < nc && cur_c < cols) {
            tlines[cur_l][cur_c] = ' ';
            cur_c++;
        }
        if (cur_c > tlen[cur_l]) { tlen[cur_l] = cur_c; tlines[cur_l][cur_c] = 0; }
        return;
    }
    if (c == '\a' || c == 0) return;
    if (c < 32) return;
    if (c > 126) c = '.';
    if (cur_c >= cols) term_newline();
    if (cur_c >= MAXC) return;
    tlines[cur_l][cur_c] = (char)c;
    if (cur_c + 1 > tlen[cur_l]) {
        tlen[cur_l] = cur_c + 1;
        tlines[cur_l][tlen[cur_l]] = 0;
    }
    cur_c++;
}

static void term_feed(const char *buf, int n)
{
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (esc_state == S_ESC) {
            if (c == '[') { esc_state = S_CSI; continue; }
            esc_state = S_NONE;
            continue;
        }
        if (esc_state == S_CSI) {
            if (c >= 0x40 && c <= 0x7e) {
                if (c == 'K') {
                    for (int k = cur_c; k < MAXC; k++) tlines[cur_l][k] = 0;
                    if (cur_c < tlen[cur_l]) tlen[cur_l] = cur_c;
                    tlines[cur_l][tlen[cur_l]] = 0;
                } else if (c == 'J') {
                    if (cur_c < tlen[cur_l]) tlen[cur_l] = cur_c;
                    tlines[cur_l][tlen[cur_l]] = 0;
                } else if (c == 'A') {
                    if (cur_l > 0) cur_l--;
                } else if (c == 'B') {
                    if (cur_l + 1 < MAXL) cur_l++;
                } else if (c == 'D') {
                    if (cur_c > 0) cur_c--;
                } else if (c == 'C') {
                    if (cur_c < cols) cur_c++;
                }
                esc_state = S_NONE;
            }
            continue;
        }
        if (c == 0x1b) { esc_state = S_ESC; continue; }
        term_putc(c);
    }
    dirty = 1;
}

/* Prefix lines printed before the shell starts */
static void term_banner(void)
{
    static const char *b[] = {
        "NovaLinux Fastboot Shell " VERSION,
        "On-device terminal + fastboot-compatible commands.",
        "Type 'help' or 'fastboot --help'. 'fastboot devices'",
        "'fastboot getvar all' 'fastboot flash boot <file> [sha]'.",
        "Tap keys below, swipe the log to scroll back.",
        NULL
    };
    for (int i = 0; b[i]; i++) {
        term_feed(b[i], (int)strlen(b[i]));
        term_putc('\n');
    }
}

/* ------------------------------------------------------------------ */
/* PTY shell                                                           */
/* ------------------------------------------------------------------ */
static int pty_fd = -1;
static pid_t sh_pid = -1;

static void update_winsize(void)
{
    if (pty_fd < 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)(rows > 2 ? rows : 24);
    ws.ws_col = (unsigned short)(cols > 2 ? cols : 80);
    ioctl(pty_fd, TIOCSWINSZ, &ws);
}

static int spawn_shell(void)
{
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0) return -1;
    if (grantpt(m) < 0 || unlockpt(m) < 0) { close(m); return -1; }
    char *sl = ptsname(m);
    if (!sl) { close(m); return -1; }
    char slcopy[128];
    snprintf(slcopy, sizeof(slcopy), "%s", sl);
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)(rows > 2 ? rows : 24);
    ws.ws_col = (unsigned short)(cols > 2 ? cols : 80);
    ioctl(m, TIOCSWINSZ, &ws);

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int s = open(slcopy, O_RDWR);
        if (s < 0) _exit(127);
        ioctl(s, TIOCSCTTY, 0);
        dup2(s, 0); dup2(s, 1); dup2(s, 2);
        if (s > 2) close(s);
        close(m);
#ifdef FB_HOST
        const char *hp = getenv("FB_HOST_PATH");
        setenv("PATH", hp ? hp : "/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
#else
        setenv("PATH", "/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
#endif
        setenv("HOME", "/root", 1);
        setenv("TERM", "vt100", 1);
        setenv("PS1", "fastboot# ", 1);
        setenv("FASTBOOT_SHELL", "1", 1);
        execl("/bin/sh", "sh", "-i", NULL);
        execl("/bin/sh", "sh", NULL);
        _exit(127);
    }
    if (pid < 0) { close(m); return -1; }
    fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
    pty_fd = m;
    sh_pid = pid;
    return 0;
}

static void shell_write(const char *s, int n)
{
    if (pty_fd < 0 || n <= 0) return;
    ssize_t wr = write(pty_fd, s, (size_t)n);
    (void)wr;
}

static void shell_write_str(const char *s)
{
    shell_write(s, (int)strlen(s));
}

static void read_shell_output(void)
{
    if (pty_fd < 0) return;
    char buf[4096];
    for (;;) {
        ssize_t n = read(pty_fd, buf, sizeof(buf));
        if (n > 0) {
            term_feed(buf, (int)n);
        } else if (n == 0) {
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EIO) {
                const char *msg = "\r\n[shell exited - tap ENTER to restart]\r\n";
                term_feed(msg, (int)strlen(msg));
                close(pty_fd);
                pty_fd = -1;
                if (sh_pid > 0) { waitpid(sh_pid, NULL, WNOHANG); sh_pid = -1; }
                break;
            }
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* On-screen keyboard                                                  */
/* ------------------------------------------------------------------ */
enum {
    KA_CHAR = 1, KA_SHIFT, KA_BKSP, KA_ENTER, KA_SPACE, KA_LAYER,
    KA_CTRL, KA_TAB, KA_ESC, KA_UP, KA_DOWN, KA_HIDE, KA_CLEAR,
    KA_EXIT, KA_ROW, KA_END
};
static void layout_term(void);
struct kdef {
    const char *label;
    int act;
    float weight;
};
static const struct kdef lay0[] = {
    {"q",KA_CHAR,1},{"w",KA_CHAR,1},{"e",KA_CHAR,1},{"r",KA_CHAR,1},{"t",KA_CHAR,1},
    {"y",KA_CHAR,1},{"u",KA_CHAR,1},{"i",KA_CHAR,1},{"o",KA_CHAR,1},{"p",KA_CHAR,1},{NULL,KA_ROW,0},
    {"a",KA_CHAR,1},{"s",KA_CHAR,1},{"d",KA_CHAR,1},{"f",KA_CHAR,1},{"g",KA_CHAR,1},
    {"h",KA_CHAR,1},{"j",KA_CHAR,1},{"k",KA_CHAR,1},{"l",KA_CHAR,1},{NULL,KA_ROW,0},
    {"SHIFT",KA_SHIFT,1.5},{"z",KA_CHAR,1},{"x",KA_CHAR,1},{"c",KA_CHAR,1},
    {"v",KA_CHAR,1},{"b",KA_CHAR,1},{"n",KA_CHAR,1},{"m",KA_CHAR,1},{"BKSP",KA_BKSP,1.5},{NULL,KA_ROW,0},
    {"?123",KA_LAYER,1.2},{"CTRL",KA_CTRL,1.1},{"TAB",KA_TAB,1.0},
    {"SPACE",KA_SPACE,3.6},{"ENTER",KA_ENTER,1.8},{NULL,KA_END,0}
};
static const struct kdef lay1[] = {
    {"1",KA_CHAR,1},{"2",KA_CHAR,1},{"3",KA_CHAR,1},{"4",KA_CHAR,1},{"5",KA_CHAR,1},
    {"6",KA_CHAR,1},{"7",KA_CHAR,1},{"8",KA_CHAR,1},{"9",KA_CHAR,1},{"0",KA_CHAR,1},{NULL,KA_ROW,0},
    {"-",KA_CHAR,1},{"_",KA_CHAR,1},{"=",KA_CHAR,1},{"+",KA_CHAR,1},{"/",KA_CHAR,1},
    {":",KA_CHAR,1},{".",KA_CHAR,1},{",",KA_CHAR,1},{";",KA_CHAR,1},{"'",KA_CHAR,1},{NULL,KA_ROW,0},
    {"(",KA_CHAR,1},{")",KA_CHAR,1},{"[",KA_CHAR,1},{"]",KA_CHAR,1},{"{",KA_CHAR,1},
    {"}",KA_CHAR,1},{"\"",KA_CHAR,1},{"|",KA_CHAR,1},{"\\",KA_CHAR,1},{"BKSP",KA_BKSP,1.5},{NULL,KA_ROW,0},
    {"ABC",KA_LAYER,1.2},{"CTRL",KA_CTRL,1.1},{"TAB",KA_TAB,1.0},
    {"SPACE",KA_SPACE,3.6},{"ENTER",KA_ENTER,1.8},{NULL,KA_END,0}
};
static const struct kdef *cur_lay = lay0;
static int layer = 0;
static int shift_on = 0, ctrl_on = 0;
static int kb_visible = 1;

#define MAXKEYS 64
struct key {
    int x, y, w, h;
    int act;
    char label[16];
};
static struct key keys[MAXKEYS];
static int nkeys;

#define KB_MARGIN 12
#define KB_GAP 8
#define KB_TOOLBAR_H 74
#define KB_KEY_H 112
#define KB_ROWS 4

static int kb_height(void)
{
    return KB_MARGIN + KB_TOOLBAR_H + KB_GAP + KB_ROWS * (KB_KEY_H + KB_GAP);
}

static void layout_keys(void)
{
    nkeys = 0;
    int y = fb.h - kb_height() + KB_MARGIN;
    int x0 = KB_MARGIN, avail = fb.w - 2 * KB_MARGIN;

    /* toolbar */
    static const struct kdef tb[] = {
        {"Hide",KA_HIDE,1},{"Ctrl",KA_CTRL,1},{"Tab",KA_TAB,1},{"Esc",KA_ESC,1},
        {"UP",KA_UP,1},{"DN",KA_DOWN,1},{"Clear",KA_CLEAR,1},{"Exit",KA_EXIT,1},
        {NULL,KA_END,0}
    };
    int ntb = 0;
    for (int i = 0; tb[i].act != KA_END; i++) ntb++;
    int tw = (avail - (ntb - 1) * KB_GAP) / ntb;
    int tx = x0;
    for (int i = 0; tb[i].act != KA_END; i++) {
        if (nkeys < MAXKEYS) {
            struct key *k = &keys[nkeys++];
            k->x = tx; k->y = y; k->w = tw; k->h = KB_TOOLBAR_H;
            k->act = tb[i].act;
            snprintf(k->label, sizeof(k->label), "%s", tb[i].label);
        }
        tx += tw + KB_GAP;
    }
    y += KB_TOOLBAR_H + KB_GAP;

    /* parse flattened rows */
    const struct kdef *p = cur_lay;
    int row_idx = 0;
    while (p->act != KA_END && row_idx < KB_ROWS) {
        const struct kdef *start = p;
        float wsum = 0;
        while (p->act != KA_ROW && p->act != KA_END) { wsum += p->weight; p++; }
        float total_w = (float)avail - (float)KB_GAP * (p - start - 1);
        int kx = x0;
        for (const struct kdef *q = start; q < p; q++) {
            int kw = (int)(total_w * q->weight / wsum);
            if (nkeys < MAXKEYS) {
                struct key *k = &keys[nkeys++];
                k->x = kx; k->y = y; k->w = kw; k->h = KB_KEY_H;
                k->act = q->act;
                snprintf(k->label, sizeof(k->label), "%s", q->label);
            }
            kx += kw + KB_GAP;
        }
        y += KB_KEY_H + KB_GAP;
        row_idx++;
        if (p->act == KA_ROW) p++;
    }
}

static char shift_char(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    switch (c) {
    case '1': return '!'; case '2': return '@'; case '3': return '#';
    case '4': return '$'; case '5': return '%'; case '6': return '^';
    case '7': return '&'; case '8': return '*'; case '9': return '(';
    case '0': return ')'; case '-': return '_'; case '=': return '+';
    case '/': return '?'; case '.': return '>'; case ',': return '<';
    case ';': return ':'; case '\'': return '"'; case '[': return '{';
    case ']': return '}'; case '\\': return '|';
    default: return c;
    }
}

static void send_key_act(int act, char label)
{
    char c;
    if (act == KA_CHAR) {
        c = label;
        if (shift_on) c = shift_char(c);
        if (ctrl_on && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 1);
        else if (ctrl_on && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 1);
        shell_write(&c, 1);
        if (ctrl_on) ctrl_on = 0;
        if (shift_on) shift_on = 0;
        dirty = 1;
        return;
    }
    switch (act) {
    case KA_SHIFT: shift_on = !shift_on; dirty = 1; break;
    case KA_BKSP: c = 0x7f; shell_write(&c, 1); break;
    case KA_ENTER: c = '\r'; shell_write(&c, 1); break;
    case KA_SPACE: c = ' '; shell_write(&c, 1); break;
    case KA_TAB: c = '\t'; shell_write(&c, 1); break;
    case KA_ESC: c = 0x1b; shell_write(&c, 1); break;
    case KA_UP: shell_write_str("\x1b[A"); break;
    case KA_DOWN: shell_write_str("\x1b[B"); break;
    case KA_CTRL: ctrl_on = !ctrl_on; dirty = 1; break;
    case KA_CLEAR: shell_write_str("\x0c"); break;
    case KA_LAYER:
        layer = !layer;
        cur_lay = layer ? lay1 : lay0;
        layout_keys();
        dirty = 1;
        break;
    case KA_HIDE:
        kb_visible = 0;
        layout_term();
        dirty = 1;
        break;
    case KA_EXIT:
        if (sh_pid > 0) kill(sh_pid, SIGKILL);
        if (pty_fd >= 0) close(pty_fd);
        exit(0);
    default: break;
    }
}

/* ------------------------------------------------------------------ */
/* Layout + drawing                                                    */
/* ------------------------------------------------------------------ */
static int term_pad_top = 88;

static void layout_term(void)
{
    int bottom = kb_visible ? (fb.h - kb_height()) : (fb.h - 64);
    term_y0 = term_pad_top;
    term_y1 = bottom;
    int new_rows = (term_y1 - term_y0 - 8) / LH;
    if (new_rows < 4) new_rows = 4;
    if (new_rows > 200) new_rows = 200;
    cols = (fb.w - 2 * PAD_X) / CW;
    if (cols > MAXC) cols = MAXC;
    if (cols < 8) cols = 8;
    if (new_rows != rows) {
        rows = new_rows;
        update_winsize();
    }
    if (kb_visible) layout_keys();
}

static void draw_header(void)
{
    fill_rect(0, 0, fb.w, 84, C_PANEL);
    fill_rect(0, 83, fb.w, 1, C_BORDER);
    text(24, 24, 3, C_ACCENT, "Fastboot Shell");
    const char *rt = "NovaLinux - violet";
    text(fb.w - 24 - text_w(2, rt), 28, 2, C_DIM, rt);
}

static void draw_terminal(void)
{
    fill_rect(0, term_y0, fb.w, term_y1 - term_y0, C_BG);
    int maxlines = (term_y1 - term_y0 - 6) / LH;
    if (maxlines < 1) maxlines = 1;
    int end = cur_l - view_offset;
    if (end < 0) end = 0;
    if (end >= MAXL) end = MAXL - 1;
    int start = end - maxlines + 1;
    if (start < 0) start = 0;
    int y = term_y0 + 6;
    for (int i = start; i <= end; i++) {
        int len = tlen[i];
        if (len > cols) len = cols;
        char tmp[MAXC + 1];
        memcpy(tmp, tlines[i], (size_t)len);
        tmp[len] = 0;
        text(PAD_X, y, TSCALE, C_TEXT, tmp);
        y += LH;
    }
    /* cursor */
    if (view_offset == 0 && pty_fd >= 0) {
        int cy = term_y0 + 6 + (cur_l - start) * LH;
        int cx = PAD_X + cur_c * CW;
        if (cy + CH <= term_y1) {
            fill_rect(cx, cy, CW, CH, C_ACCENT);
            if (cur_c < tlen[cur_l]) {
                char ch = tlines[cur_l][cur_c];
                if (ch >= 32 && ch <= 126) {
                    /* draw dark glyph over block */
                    unsigned char c = (unsigned char)ch;
                    const unsigned char *g = font8x16 + (size_t)c * 16;
                    for (int row = 0; row < 16; row++) {
                        unsigned char bits = g[row];
                        for (int col = 0; col < 8; col++)
                            if (bits & (0x80 >> col))
                                fill_rect(cx + col * TSCALE, cy + row * TSCALE,
                                          TSCALE, TSCALE, C_BG);
                    }
                }
            }
        }
    }
    if (view_offset > 0) {
        char sb[64];
        snprintf(sb, sizeof(sb), "scroll -%d lines (tap DN to follow)", view_offset);
        int tw = text_w(2, sb);
        fill_rect(fb.w - tw - 24, term_y0 + 8, tw + 16, 40, C_PANEL2);
        text(fb.w - tw - 16, term_y0 + 14, 2, C_WARN, sb);
    }
}

static void draw_keyboard(void)
{
    int kb_y = fb.h - kb_height();
    fill_rect(0, kb_y, fb.w, kb_height(), C_PANEL);
    fill_rect(0, kb_y, fb.w, 2, C_BORDER);
    for (int i = 0; i < nkeys; i++) {
        struct key *k = &keys[i];
        int active = 0;
        if (k->act == KA_SHIFT && shift_on) active = 1;
        if (k->act == KA_CTRL && ctrl_on) active = 1;
        if (k->act == KA_LAYER) active = 0;
        uint32_t bg = active ? C_KEY_ON : C_KEY;
        uint32_t fg = C_TEXT;
        if (k->act == KA_ENTER) { bg = C_ACCENT; fg = C_BG; }
        else if (k->act == KA_HIDE) { bg = C_PANEL2; fg = C_DIM; }
        else if (k->act == KA_BKSP) { bg = C_PANEL2; fg = C_WARN; }
        else if (k->act == KA_EXIT) { bg = C_PANEL2; fg = C_DANGER; }
        else if (k->act == KA_LAYER || k->act == KA_CTRL ||
                 k->act == KA_TAB || k->act == KA_ESC ||
                 k->act == KA_UP || k->act == KA_DOWN || k->act == KA_CLEAR) {
            bg = C_PANEL2; fg = C_ACCENT;
        }
        fill_rect(k->x, k->y, k->w, k->h, bg);
        frame_rect(k->x, k->y, k->w, k->h, 2,
                   (k->act == KA_ENTER) ? C_ACCENT : C_BORDER);
        int ts = (k->h >= 100) ? 2 : 2;
        int tw = text_w(ts, k->label);
        if (tw > k->w - 8) {
            ts = 1;
            tw = text_w(ts, k->label);
        }
        int tx = k->x + (k->w - tw) / 2;
        int ty = k->y + (k->h - 16 * ts) / 2;
        text(tx, ty, ts, fg, k->label);
    }
}

static void draw_hidden_bar(void)
{
    int y = fb.h - 64;
    fill_rect(0, y, fb.w, 64, C_PANEL);
    fill_rect(0, y, fb.w, 2, C_BORDER);
    text_center(y + 16, 2, C_ACCENT, "Keyboard hidden - tap here to show");
}

static void draw_ui(void)
{
    fill_rect(0, 0, fb.w, fb.h, C_BG);
    draw_header();
    draw_terminal();
    if (kb_visible) draw_keyboard();
    else draw_hidden_bar();
    ui_present();
    dirty = 0;
}

/* ------------------------------------------------------------------ */
/* Input handling                                                      */
/* ------------------------------------------------------------------ */
static void handle_tap(int x, int y)
{
    if (!kb_visible) {
        if (y >= fb.h - 64) {
            kb_visible = 1;
            layout_term();
            dirty = 1;
            return;
        }
    } else {
        for (int i = 0; i < nkeys; i++) {
            struct key *k = &keys[i];
            if (x >= k->x && x < k->x + k->w && y >= k->y && y < k->y + k->h) {
                if (k->act == KA_CHAR) send_key_act(KA_CHAR, k->label[0]);
                else send_key_act(k->act, 0);
                return;
            }
        }
    }
    /* tapping terminal: if view is scrolled, jump back to bottom */
    if (y >= term_y0 && y < term_y1 && view_offset > 0) {
        view_offset = 0;
        dirty = 1;
    }
}

static void scroll_view(int delta)
{
    view_offset += delta;
    if (view_offset < 0) view_offset = 0;
    int maxoff = cur_l - (rows - 2);
    if (maxoff < 0) maxoff = 0;
    if (view_offset > maxoff) view_offset = maxoff;
    dirty = 1;
}

/* physical keyboard map (US layout) */
static void handle_kbd_key(int code, int shift)
{
    static const char map_normal[128] = {
        [2]='1',[3]='2',[4]='3',[5]='4',[6]='5',[7]='6',[8]='7',[9]='8',[10]='9',[11]='0',
        [12]='-',[13]='=',[14]=127,[15]='\t',
        [16]='q',[17]='w',[18]='e',[19]='r',[20]='t',[21]='y',[22]='u',[23]='i',[24]='o',[25]='p',
        [26]='[',[27]=']',[28]='\r',
        [30]='a',[31]='s',[32]='d',[33]='f',[34]='g',[35]='h',[36]='j',[37]='k',[38]='l',
        [39]=';',[40]='\'',[41]='`',
        [43]='\\',[44]='z',[45]='x',[46]='c',[47]='v',[48]='b',[49]='n',[50]='m',
        [51]=',',[52]='.',[53]='/'
    };
    static const char map_shift[128] = {
        [2]='!',[3]='@',[4]='#',[5]='$',[6]='%',[7]='^',[8]='&',[9]='*',[10]='(',[11]=')',
        [12]='_',[13]='+',[14]=127,[15]='\t',
        [16]='Q',[17]='W',[18]='E',[19]='R',[20]='T',[21]='Y',[22]='U',[23]='I',[24]='O',[25]='P',
        [26]='{',[27]='}',[28]='\r',
        [30]='A',[31]='S',[32]='D',[33]='F',[34]='G',[35]='H',[36]='J',[37]='K',[38]='L',
        [39]=':',[40]='"',[41]='~',
        [43]='|',[44]='Z',[45]='X',[46]='C',[47]='V',[48]='B',[49]='N',[50]='M',
        [51]='<',[52]='>',[53]='?'
    };
    if (code == KEY_UP) { shell_write_str("\x1b[A"); return; }
    if (code == KEY_DOWN) { shell_write_str("\x1b[B"); return; }
    if (code == KEY_LEFT) { shell_write_str("\x1b[D"); return; }
    if (code == KEY_RIGHT) { shell_write_str("\x1b[C"); return; }
    if (code == KEY_PAGEUP) { scroll_view(rows / 2); return; }
    if (code == KEY_PAGEDOWN) { scroll_view(-(rows / 2)); return; }
    if (code == KEY_ESC) { char c = 0x1b; shell_write(&c, 1); return; }
    if (code >= 0 && code < 128) {
        char c = shift ? map_shift[code] : map_normal[code];
        if (c) {
            if (ctrl_on) {
                if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 1);
                else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 1);
                ctrl_on = 0;
                dirty = 1;
            }
            shell_write(&c, 1);
        }
    }
}

#ifndef FB_HOST
#define MAX_FD 8
static int in_fd[MAX_FD];
static int in_touch[MAX_FD];
static int in_n;
static int tcur_x, tcur_y, tactive, tdown, t_moved;
static int t_x0, t_y0, t_last_y;
static int kbd_shift;

static int is_touch_name(const char *n)
{
    return strstr(n, "NVT") || strstr(n, "touch") || strstr(n, "Touch") ||
           strstr(n, "ts") || strstr(n, "fts");
}

static void input_scan(void)
{
    in_n = 0;
    for (int i = 0; i < 12 && in_n < MAX_FD; i++) {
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

static void poll_input(void)
{
    for (int i = 0; i < in_n; i++) {
        struct input_event ev;
        while (read(in_fd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_MT_TRACKING_ID) {
                    if (ev.value == -1) {
                        if (tactive) {
                            tactive = 0; tdown = 0;
                            if (!t_moved) handle_tap(tcur_x, tcur_y);
                            dirty = 1;
                        }
                    } else {
                        tactive = 1; tdown = 1; t_moved = 0;
                        t_x0 = tcur_x;
                        t_y0 = tcur_y;
                        t_last_y = tcur_y;
                    }
                } else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                    tcur_x = ev.value;
                    if (ev.code == ABS_X) {
                        if (!tdown) { t_x0 = tcur_x; t_moved = 0; t_last_y = tcur_y; }
                        tactive = 1; tdown = 1;
                    }
                } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                    tcur_y = ev.value;
                    if (tdown && tcur_y >= term_y0 && tcur_y < term_y1) {
                        int dy = tcur_y - t_last_y;
                        if (abs(dy) >= LH) {
                            scroll_view(dy / LH);
                            t_last_y = tcur_y;
                        }
                        if (abs(tcur_y - t_y0) > 24) t_moved = 1;
                    }
                }
            } else if (ev.type == EV_KEY) {
                if (ev.code == BTN_TOUCH) {
                    if (ev.value == 0 && tactive) {
                        tactive = 0; tdown = 0;
                        if (!t_moved) handle_tap(tcur_x, tcur_y);
                        dirty = 1;
                    } else if (ev.value == 1) {
                        tactive = 1; tdown = 1; t_moved = 0;
                        t_x0 = tcur_x; t_y0 = tcur_y; t_last_y = tcur_y;
                    }
                } else if (ev.value == 1 || ev.value == 0) {
                    if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) {
                        kbd_shift = (ev.value == 1);
                    } else if (ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) {
                        ctrl_on = (ev.value == 1);
                        dirty = 1;
                    } else if (ev.value == 1) {
                        handle_kbd_key(ev.code, kbd_shift);
                    }
                }
            }
        }
    }
}
#endif

/* ------------------------------------------------------------------ */
/* Host self-test (no DRM): scripted taps/typing, PPM + text dumps     */
/* ------------------------------------------------------------------ */
/* ------------------------------------------------------------------ */
/* Frame dump (host self-test + live capture via SIGUSR1)              */
/* ------------------------------------------------------------------ */
static void fb_dump_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", fb.w, fb.h);
    for (int y = 0; y < fb.h; y++) {
        if (fb.rgb565) {
            uint8_t *row = fb.mem + (size_t)y * fb.stride;
            for (int x = 0; x < fb.w; x++) {
                uint16_t v = ((uint16_t *)row)[x];
                unsigned char rgb[3] = {
                    (unsigned char)(((v >> 11) & 0x1f) << 3),
                    (unsigned char)(((v >> 5) & 0x3f) << 2),
                    (unsigned char)((v & 0x1f) << 3)
                };
                fwrite(rgb, 1, 3, f);
            }
        } else {
            uint32_t *row = (uint32_t *)(fb.mem + (size_t)y * fb.stride);
            for (int x = 0; x < fb.w; x++) {
                uint32_t p = row[x];
                unsigned char rgb[3] = {
                    (unsigned char)((p >> 16) & 0xff),
                    (unsigned char)((p >> 8) & 0xff),
                    (unsigned char)(p & 0xff)
                };
                fwrite(rgb, 1, 3, f);
            }
        }
    }
    fclose(f);
}

static void sigusr1_dump(int sig)
{
    (void)sig;
    fb_dump_ppm("/tmp/fastboot-shell-frame.ppm");
}

#ifdef FB_HOST
static void dump_ppm(const char *path)
{
    fb_dump_ppm(path);
}

static void dump_text(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (int i = 0; i <= cur_l && i < MAXL; i++) {
        int len = tlen[i];
        if (len > MAXC) len = MAXC;
        fwrite(tlines[i], 1, (size_t)len, f);
        fputc('\n', f);
    }
    fclose(f);
}

static int host_find_key(const char *label)
{
    for (int i = 0; i < nkeys; i++)
        if (!strcmp(keys[i].label, label)) return i;
    return -1;
}

static void host_run_script(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "cannot open script %s\n", path); return; }
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        if (!strncmp(line, "wait ", 5)) {
            int ms = atoi(line + 5);
            struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
            for (int i = 0; i < ms; i += 20) {
                nanosleep(&(struct timespec){0, 20 * 1000000L}, NULL);
                read_shell_output();
                if (dirty) draw_ui();
            }
            (void)ts;
        } else if (!strncmp(line, "type ", 5)) {
            const char *s = line + 5;
            shell_write(s, (int)strlen(s));
            shell_write("\r", 1);
        } else if (!strncmp(line, "raw ", 4)) {
            const char *s = line + 4;
            shell_write(s, (int)strlen(s));
        } else if (!strncmp(line, "tap ", 4)) {
            int x = 0, y = 0;
            if (sscanf(line + 4, "%d %d", &x, &y) == 2) handle_tap(x, y);
        } else if (!strncmp(line, "tapkey ", 7)) {
            int ki = host_find_key(line + 7);
            if (ki < 0) { fprintf(stderr, "key not found: %s\n", line + 7); continue; }
            handle_tap(keys[ki].x + keys[ki].w / 2, keys[ki].y + keys[ki].h / 2);
        } else if (!strncmp(line, "key ", 4)) {
            int code = atoi(line + 4);
            handle_kbd_key(code, 0);
        } else if (!strncmp(line, "shot ", 5)) {
            draw_ui();
            dump_ppm(line + 5);
        } else if (!strncmp(line, "dumptext ", 9)) {
            dump_text(line + 9);
        } else if (!strcmp(line, "scrollup")) {
            scroll_view(rows / 2);
        } else if (!strcmp(line, "scrolldn")) {
            scroll_view(-(rows / 2));
        } else if (!strcmp(line, "quit")) {
            break;
        }
    }
    fclose(f);
}
#endif

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGUSR1, sigusr1_dump);
    if (fb_init() < 0) {
#ifndef FB_HOST
        fprintf(stderr, "fastboot-shell: framebuffer unavailable\n");
#endif
        return 1;
    }
    term_clear_screen();
    term_banner();
    kb_visible = 1;
    layout_term();
    dirty = 1;
    draw_ui();

    if (spawn_shell() < 0) {
        const char *e = "\r\n[failed to start /bin/sh]\r\n";
        term_feed(e, (int)strlen(e));
        draw_ui();
    }
#ifndef FB_HOST
    input_scan();
#endif

#ifdef FB_HOST
    const char *script = getenv("FB_HOST_SCRIPT");
    if (script) {
        host_run_script(script);
    } else {
        const char *shot = getenv("FB_HOST_SHOT");
        if (shot) dump_ppm(shot);
    }
    if (pty_fd >= 0) close(pty_fd);
    if (sh_pid > 0) kill(sh_pid, SIGKILL);
    return 0;
#else
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        int maxfd = -1;
        int ptyset = pty_fd;
        if (pty_fd >= 0) {
            FD_SET(pty_fd, &set);
            if (pty_fd > maxfd) maxfd = pty_fd;
        }
        for (int i = 0; i < in_n; i++) {
            FD_SET(in_fd[i], &set);
            if (in_fd[i] > maxfd) maxfd = in_fd[i];
        }
        struct timeval tv = { 0, 120000 };
        int r = (maxfd >= 0) ? select(maxfd + 1, &set, NULL, NULL, &tv) : 0;
        if (r > 0) {
            if (pty_fd >= 0 && FD_ISSET(pty_fd, &set))
                read_shell_output();
            poll_input();
        }
        if (ptyset >= 0 && pty_fd < 0) {
            /* shell gone; wait for ENTER tap to respawn */
            if (dirty) draw_ui();
        }
        if (dirty) draw_ui();
        else ui_present();
    }
    return 0;
#endif
}
