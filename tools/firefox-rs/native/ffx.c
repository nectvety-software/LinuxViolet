/* Cầu nối X11/XTest cho UI Firefox viết bằng Rust (tools/firefox-rs).
 *
 * Chỉ giữ các việc cần struct Xlib: tạo cửa sổ override-redirect, blit bộ
 * đệm pixel, tìm/ép hình học cửa sổ Firefox, chụp nhanh nội dung trang và
 * bơm phím XTest. Toàn bộ logic giao diện/trạng thái nằm trong Rust. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/select.h>
#include <time.h>

extern int XTestFakeKeyEvent(Display *, unsigned int, Bool, unsigned long);
extern int XTestFakeButtonEvent(Display *, unsigned int, Bool, unsigned long);
extern int XTestFakeMotionEvent(Display *, int, int, int, unsigned long);

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-home-indicator.h"
#include "nova-kb-voice.h"
#include "nova-clipboard.h"
#include "nova-volume-hud.h"

#define NWIN 11
/* 0 status, 1 bottom, 2 ui, 3 top, 4 bot, 5 kbd, 6 volume HUD, 7 download card,
 * 8 selection toolbar, 9 start handle, 10 end handle */

typedef struct {
    int type;  /* 0 none, 1 button, 2 invoker, 3 expose, 4 map, 5 volume,
                  6 selection touch (op: 1 longpress, 2 move, 3 up, 4 cancel) */
    int which; /* 0..NWIN-1 or -1 */
    int x, y;
    int op;
} ffx_ev;

static Display *d;
static Window root;
static Window win[NWIN];
static int wx[NWIN], wy[NWIN], ww[NWIN], wh[NWIN], wmapped[NWIN];
static GC gc;
static int scr_w = 1080, scr_h = 2340;
static uint32_t *pixbuf;
static Atom atom_invoker;
static Atom atom_volume;
static Atom atom_selection;
static Window ffwin;
static Cursor blank_cursor;
static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

void ffx_hide_cursor(void);

int ffx_open(void)
{
    /* Giờ phải theo đúng múi giờ của OS: /opt/state/tz (mặc định ICT-7 như
     * nova-shell/nova-init). Harness chạy firefox-ui với env sạch nên thiếu
     * TZ thì localtime_r rơi về UTC và đồng hồ thanh trạng thái lệch 7 giờ. */
    if (!getenv("TZ") || !getenv("TZ")[0]) {
        char tz[64] = "";
        if (nv_read_str("/opt/state/tz", tz, sizeof(tz)) != 0 || !tz[0])
            snprintf(tz, sizeof(tz), "ICT-7");
        setenv("TZ", tz, 1);
    }
    tzset();
    d = XOpenDisplay(NULL);
    if (!d)
        return 0;
    int scr = DefaultScreen(d);
    root = RootWindow(d, scr);
    scr_w = DisplayWidth(d, scr);
    scr_h = DisplayHeight(d, scr);
    gc = XCreateGC(d, root, 0, NULL);
    atom_invoker = XInternAtom(d, "_MB_IM_INVOKER_COMMAND", False);
    atom_volume = XInternAtom(d, "NOVA_VOLUME_KEY", False);
    atom_selection = XInternAtom(d, "NOVA_SELECTION", False);
    XSelectInput(d, root, SubstructureNotifyMask | StructureNotifyMask);
    ffx_hide_cursor();
    return 1;
}

/* Ẩn con trỏ chuột ảo: chế độ điện thoại chỉ dùng cử chỉ chạm/vuốt, không
 * hiện mũi tên chuột trên màn hình. XFixesHideCursor ẩn con trỏ toàn cục
 * (kể cả khi trang tự đổi hình con trỏ); kèm con trỏ trong suốt 1x1 gán cho
 * root làm dự phòng nếu thiếu XFixes. */
void ffx_hide_cursor(void)
{
    if (!d)
        return;
    if (!blank_cursor) {
        Pixmap pm = XCreatePixmap(d, root, 1, 1, 1);
        XColor c;
        memset(&c, 0, sizeof(c));
        blank_cursor = XCreatePixmapCursor(d, pm, pm, &c, &c, 0, 0);
        XFreePixmap(d, pm);
        XDefineCursor(d, root, blank_cursor);
    }
    XFixesHideCursor(d, root);
    XFlush(d);
}

int ffx_width(void) { return scr_w; }
int ffx_height(void) { return scr_h; }
void ffx_set_pix(uint32_t *p) { pixbuf = p; }

int ffx_create(int which, int x, int y, int w, int h, const char *name,
               int interactive)
{
    if (!d || which < 0 || which >= NWIN)
        return 0;
    int scr = DefaultScreen(d);
    int depth = DefaultDepth(d, scr);
    XSetWindowAttributes wa;
    memset(&wa, 0, sizeof(wa));
    wa.override_redirect = True;
    wa.background_pixel = 0x1c1b1f;
    wa.event_mask = ExposureMask |
        (interactive ? (ButtonPressMask | ButtonReleaseMask) : 0);
    win[which] = XCreateWindow(d, root, x, y, w, h, 0, depth, InputOutput,
                               DefaultVisual(d, scr),
                               CWOverrideRedirect | CWBackPixel | CWEventMask,
                               &wa);
    wx[which] = x; wy[which] = y; ww[which] = w; wh[which] = h;
    wmapped[which] = 0;
    XStoreName(d, win[which], name);
    if (blank_cursor)
        XDefineCursor(d, win[which], blank_cursor);
    XSync(d, False);
    return 1;
}

/* Shape mask helpers: the HUD window is cut to the exact OS HUD silhouette
 * (pill + mute circle, or expanded card + button bar) so the pixels around
 * the rounded shapes show the real underlying Firefox content. Uses the same
 * rounded-rectangle inset formula as nv_rrect() in nova_ui_x11.c. */
static int ffx_shape_inset(int dy, int h, int r)
{
    if (r < 1)
        return 0;
    int dd = dy < r ? r - dy : (dy >= h - r ? dy - (h - r) + 1 : 0);
    if (dd <= 0)
        return 0;
    int rr = r;
    int v = r * r - dd * dd;
    if (v <= 0)
        return r;
    for (int i = 0; i < 16 && rr > 1; i++) {
        int nr = (rr + v / rr) / 2;
        if (nr >= rr)
            break;
        rr = nr;
    }
    while (rr * rr > v)
        rr--;
    return r - rr;
}

static void ffx_shape_rrect(Display *dd, Pixmap pm, GC gc, int x, int y,
                            int w, int h, int r)
{
    if (w <= 0 || h <= 0)
        return;
    if (r < 0)
        r = 0;
    if (r * 2 > w)
        r = w / 2;
    if (r * 2 > h)
        r = h / 2;
    for (int j = 0; j < h; j++) {
        int inset = ffx_shape_inset(j, h, r);
        int rw = w - 2 * inset;
        if (rw > 0)
            XFillRectangle(dd, pm, gc, x + inset, y + j,
                           (unsigned int)rw, 1);
    }
}

void ffx_shape_hud(int which, int expanded)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    const struct nv_fb *fb = nv_fb();
    int w = ww[which], h = wh[which];
    if (!fb || w <= 0 || h <= 0)
        return;
    int ox = wx[which], oy = wy[which];
    Pixmap pm = XCreatePixmap(d, win[which], (unsigned int)w,
                              (unsigned int)h, 1);
    if (!pm)
        return;
    GC gc = XCreateGC(d, pm, 0, NULL);
    XSetForeground(d, gc, 0);
    XFillRectangle(d, pm, gc, 0, 0, (unsigned int)w, (unsigned int)h);
    XSetForeground(d, gc, 1);
    if (!expanded) {
        nvh_rect_t pill, mute;
        nvh_pill_geo(fb, &pill, &mute);
        ffx_shape_rrect(d, pm, gc, pill.x - ox, pill.y - oy,
                        pill.w, pill.h, pill.w / 2);
        ffx_shape_rrect(d, pm, gc, mute.x - ox, mute.y - oy,
                        mute.w, mute.h, mute.w / 2);
    } else {
        int u = nvh_unit(fb);
        nvh_rect_t card, bars[NV_VOL_STREAM_COUNT], btns;
        nvh_panel_geo(fb, &card, bars, &btns);
        ffx_shape_rrect(d, pm, gc, card.x - ox, card.y - oy,
                        card.w, card.h, 28 * u);
        ffx_shape_rrect(d, pm, gc, btns.x - ox, btns.y - oy,
                        btns.w, btns.h, btns.h / 2);
    }
    XShapeCombineMask(d, win[which], ShapeBounding, 0, 0, pm, ShapeSet);
    XFreeGC(d, gc);
    XFreePixmap(d, pm);
    XSync(d, False);
}

/* Shape window to its own rounded rectangle (selection toolbar handles). */
void ffx_shape_round(int which, int radius)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    int w = ww[which], h = wh[which];
    if (w <= 0 || h <= 0)
        return;
    Pixmap pm = XCreatePixmap(d, win[which], (unsigned int)w,
                              (unsigned int)h, 1);
    if (!pm)
        return;
    GC g = XCreateGC(d, pm, 0, NULL);
    XSetForeground(d, g, 0);
    XFillRectangle(d, pm, g, 0, 0, (unsigned int)w, (unsigned int)h);
    XSetForeground(d, g, 1);
    ffx_shape_rrect(d, pm, g, 0, 0, w, h, radius);
    XShapeCombineMask(d, win[which], ShapeBounding, 0, 0, pm, ShapeSet);
    XFreeGC(d, g);
    XFreePixmap(d, pm);
    XSync(d, False);
}

void ffx_map(int which)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    XMapWindow(d, win[which]);
    wmapped[which] = 1;
    XSync(d, False);
}

void ffx_unmap(int which)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    XUnmapWindow(d, win[which]);
    wmapped[which] = 0;
    XSync(d, False);
}

void ffx_raise(int which)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    XRaiseWindow(d, win[which]);
    XSync(d, False);
}

void ffx_move(int which, int x, int y, int w, int h)
{
    if (!d || which < 0 || which >= NWIN || !win[which])
        return;
    wx[which] = x; wy[which] = y; ww[which] = w; wh[which] = h;
    XMoveResizeWindow(d, win[which], x, y, w, h);
    XSync(d, False);
}

void ffx_put(int which)
{
    if (!d || which < 0 || which >= NWIN || !win[which] || !pixbuf)
        return;
    int x = wx[which], y = wy[which], w = ww[which], h = wh[which];
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x + w > scr_w) w = scr_w - x;
    if (y + h > scr_h) h = scr_h - y;
    if (w <= 0 || h <= 0)
        return;
    int scr = DefaultScreen(d);
    int depth = DefaultDepth(d, scr);
    char *data = (char *)(pixbuf + (size_t)y * scr_w + x);
    XImage *im = XCreateImage(d, DefaultVisual(d, scr), depth, ZPixmap, 0,
                              data, w, h, 32, scr_w * 4);
    if (!im)
        return;
    XPutImage(d, win[which], gc, im, 0, 0, 0, 0, w, h);
    im->data = NULL;
    XDestroyImage(im);
    XFlush(d);
}

int ffx_poll(ffx_ev *e, int timeout_ms)
{
    if (!d)
        return 0;
    int fd = ConnectionNumber(d);
    if (!XPending(d)) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        int rv = select(fd + 1, &fds, NULL, NULL, &tv);
        if (rv <= 0 || !XPending(d))
            return 0;
    }
    while (XPending(d)) {
        XEvent ev;
        XNextEvent(d, &ev);
        if (ev.type == ButtonPress && ev.xbutton.button == 1) {
            int which = -1;
            for (int i = 0; i < NWIN; i++)
                if (win[i] && ev.xbutton.window == win[i])
                    which = i;
            if (which >= 0) {
                e->type = 1;
                e->which = which;
                e->x = ev.xbutton.x;
                e->y = ev.xbutton.y;
                e->op = 0;
                return 1;
            }
        } else if (ev.type == ClientMessage &&
                   ev.xclient.message_type == atom_invoker) {
            e->type = 2;
            e->which = -1;
            e->x = e->y = 0;
            e->op = (int)ev.xclient.data.l[0];
            return 1;
        } else if (ev.type == ClientMessage &&
                   ev.xclient.message_type == atom_volume) {
            e->type = 5;
            e->which = (int)ev.xclient.data.l[0];
            e->x = (int)ev.xclient.data.l[1];
            e->y = (int)ev.xclient.data.l[2];
            e->op = 0;
            return 1;
        } else if (ev.type == ClientMessage &&
                   ev.xclient.message_type == atom_selection) {
            e->type = 6;
            e->which = -1;
            e->op = (int)ev.xclient.data.l[0];
            e->x = (int)ev.xclient.data.l[1];
            e->y = (int)ev.xclient.data.l[2];
            return 1;
        } else if (ev.type == Expose && ev.xexpose.count == 0) {
            for (int i = 0; i < NWIN; i++)
                if (win[i] && ev.xexpose.window == win[i]) {
                    e->type = 3;
                    e->which = i;
                    e->x = e->y = e->op = 0;
                    return 1;
                }
        } else if (ev.type == MapNotify) {
            int ours = 0;
            for (int i = 0; i < NWIN; i++)
                if (win[i] && ev.xmap.window == win[i])
                    ours = 1;
            if (!ours) {
                e->type = 4;
                e->which = -1;
                e->x = e->y = e->op = 0;
                return 1;
            }
        }
    }
    return 0;
}

/* ---------------- cửa sổ Firefox ---------------- */

static Window find_firefox(void)
{
    Window r, parent, *kids = NULL;
    unsigned int n = 0;
    Window best = None;
    long best_area = 0;
    if (!XQueryTree(d, root, &r, &parent, &kids, &n))
        return None;
    for (unsigned int i = 0; i < n; i++) {
        Window w = kids[i];
        int ours = 0;
        for (int k = 0; k < NWIN; k++)
            if (win[k] && w == win[k])
                ours = 1;
        if (ours)
            continue;
        XWindowAttributes a;
        if (!XGetWindowAttributes(d, w, &a))
            continue;
        if (a.map_state != IsViewable || a.width < 300 || a.height < 300)
            continue;
        XClassHint ch;
        ch.res_name = NULL;
        ch.res_class = NULL;
        int hit = 0;
        if (XGetClassHint(d, w, &ch)) {
            char low[128];
            if (ch.res_class) {
                snprintf(low, sizeof(low), "%s", ch.res_class);
                for (char *p = low; *p; p++)
                    *p = (char)tolower((unsigned char)*p);
                if (strstr(low, "firefox"))
                    hit = 1;
                XFree(ch.res_class);
            }
            if (ch.res_name) {
                snprintf(low, sizeof(low), "%s", ch.res_name);
                for (char *p = low; *p; p++)
                    *p = (char)tolower((unsigned char)*p);
                if (strstr(low, "navigator"))
                    hit = 1;
                XFree(ch.res_name);
            }
        }
        long area = (long)a.width * a.height;
        if (hit && area > best_area) {
            best = w;
            best_area = area;
        }
    }
    if (kids)
        XFree(kids);
    return best;
}

int ffx_firefox_fit(int x, int y, int w, int h)
{
    if (!d)
        return 0;
    if (!ffwin)
        ffwin = find_firefox();
    if (!ffwin)
        return 0;
    XWindowAttributes a;
    if (!XGetWindowAttributes(d, ffwin, &a) || a.map_state != IsViewable) {
        ffwin = None;
        ffwin = find_firefox();
        if (!ffwin)
            return 0;
        if (!XGetWindowAttributes(d, ffwin, &a))
            return 0;
    }
    ffx_hide_cursor();
    if (a.x != x || a.y != y || a.width != w || a.height != h) {
        XMoveResizeWindow(d, ffwin, x, y, w, h);
        XSync(d, False);
        return 2;
    }
    return 1;
}

void ffx_focus_firefox(void)
{
    if (!d || !ffwin)
        return;
    Window f = None;
    int rev = 0;
    XGetInputFocus(d, &f, &rev);
    if (f == ffwin)
        return;
    XSetInputFocus(d, ffwin, RevertToParent, CurrentTime);
    XSync(d, False);
}

/* Chụp nội dung cửa sổ Firefox, lấy mẫu về out_w x out_h (0x00RRGGBB). */
int ffx_capture(unsigned int *out, int out_w, int out_h)
{
    if (!d || !ffwin || !out || out_w <= 0 || out_h <= 0)
        return 0;
    XWindowAttributes a;
    if (!XGetWindowAttributes(d, ffwin, &a) || a.map_state != IsViewable)
        return 0;
    XImage *im = XGetImage(d, ffwin, 0, 0, (unsigned)a.width,
                           (unsigned)a.height, AllPlanes, ZPixmap);
    if (!im || !im->data) {
        if (im)
            XDestroyImage(im);
        return 0;
    }
    unsigned int *p = (unsigned int *)im->data;
    int stride = im->bytes_per_line / 4;
    for (int j = 0; j < out_h; j++) {
        int sy = (int)((long long)j * im->height / out_h);
        for (int i = 0; i < out_w; i++) {
            int sx = (int)((long long)i * im->width / out_w);
            unsigned int v = p[(size_t)sy * stride + sx];
            out[j * out_w + i] = v & 0xFFFFFF;
        }
    }
    XDestroyImage(im);
    return 1;
}

/* ---------------- phím XTest ---------------- */

static int free_kc[256];
static int nfree;
struct kslot { unsigned long ks; int kc; long long last; };
static struct kslot kslots[200];
static int nkslots;

static void find_free_keycodes(void)
{
    int min_kc = 8, max_kc = 255;
    XDisplayKeycodes(d, &min_kc, &max_kc);
    int per = 0;
    KeySym *map = XGetKeyboardMapping(d, min_kc, max_kc - min_kc + 1, &per);
    if (!map || per < 1)
        return;
    for (int kc = max_kc; kc >= min_kc && nfree < 240; kc--) {
        int allzero = 1;
        for (int j = 0; j < per; j++)
            if (map[(kc - min_kc) * per + j] != NoSymbol) {
                allzero = 0;
                break;
            }
        if (allzero && kc >= 8)
            free_kc[nfree++] = kc;
    }
    XFree(map);
}

int ffx_kc_for_keysym(unsigned long ks)
{
    if (!d)
        return 0;
    if (!nfree && !nkslots)
        find_free_keycodes();
    int kc = XKeysymToKeycode(d, (KeySym)ks);
    if (kc)
        return kc;
    for (int i = 0; i < nkslots; i++)
        if (kslots[i].ks == ks) {
            kslots[i].last = now_ms();
            return kslots[i].kc;
        }
    int slot = -1;
    if (nfree > 0) {
        kc = free_kc[--nfree];
        slot = nkslots < 200 ? nkslots++ : -1;
        if (slot < 0) {
            long long oldest = ~0LL;
            for (int i = 0; i < nkslots; i++)
                if (kslots[i].last < oldest) {
                    oldest = kslots[i].last;
                    slot = i;
                }
            kc = kslots[slot].kc;
            usleep(150000);
        }
    } else {
        long long oldest = ~0LL;
        for (int i = 0; i < nkslots; i++)
            if (kslots[i].last < oldest) {
                oldest = kslots[i].last;
                slot = i;
            }
        if (slot < 0)
            return 0;
        kc = kslots[slot].kc;
        usleep(150000);
    }
    KeySym k = (KeySym)ks;
    XChangeKeyboardMapping(d, kc, 1, &k, 1);
    XSync(d, False);
    kslots[slot].ks = ks;
    kslots[slot].kc = kc;
    kslots[slot].last = now_ms();
    return kc;
}

void ffx_key_tap(int kc, int shift)
{
    if (!d || !kc)
        return;
    int sh = 0;
    if (shift)
        sh = XKeysymToKeycode(d, XK_Shift_L);
    if (sh)
        XTestFakeKeyEvent(d, (unsigned int)sh, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)kc, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)kc, False, 0);
    if (sh)
        XTestFakeKeyEvent(d, (unsigned int)sh, False, 0);
    XSync(d, False);
}

void ffx_shortcut(int ctrl, int alt, int shift, unsigned long ks)
{
    if (!d)
        return;
    int kc = ffx_kc_for_keysym(ks);
    if (!kc)
        return;
    int mods[3], nm = 0;
    if (ctrl)
        mods[nm++] = XKeysymToKeycode(d, XK_Control_L);
    if (alt)
        mods[nm++] = XKeysymToKeycode(d, XK_Alt_L);
    if (shift)
        mods[nm++] = XKeysymToKeycode(d, XK_Shift_L);
    for (int i = 0; i < nm; i++)
        if (mods[i])
            XTestFakeKeyEvent(d, (unsigned int)mods[i], True, 0);
    XTestFakeKeyEvent(d, (unsigned int)kc, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)kc, False, 0);
    for (int i = nm - 1; i >= 0; i--)
        if (mods[i])
            XTestFakeKeyEvent(d, (unsigned int)mods[i], False, 0);
    XSync(d, False);
}

/* ---------------- thanh trạng thái + dải Home của OS ---------------- */

/* Thanh trạng thái dùng thanh mặc định của OS (tools/ui-kit/nova-status.c)
 * với bảng màu mặc định nền tối của shell OS (status_bar_ex + palette DARK:
 * nền 0x0f1317, chữ 0xFFFFFF, chữ phụ 0xB7C7DB, pin/Wi-Fi theo màu ngữ nghĩa
 * dark_ui=1). Chrome Firefox luôn tối nên không lấy NV_BG/NV_TEXT/NV_DIM
 * theo theme OS (theme sáng sẽ thành dải trắng chữ đen trên nền tối). */
#define FFX_SB_BG  0x0f1317u
#define FFX_SB_INK 0xffffffu
#define FFX_SB_DIM 0xb7c7dbu

void ffx_draw_status(void)
{
    if (!d || !win[0])
        return;
    int status_h = nv_status_height();
    nv_fill(0, 0, scr_w, status_h, FFX_SB_BG);
    struct nv_status_info si;
    nv_status_collect(&si);
    nv_status_bar_ex(&si, FFX_SB_INK, FFX_SB_DIM, 1);
    ffx_put(0);
}

void ffx_draw_bottom(void)
{
    if (!d || !win[1])
        return;
    int safe_bottom = nv_hi_default_safe_bottom(scr_w, scr_h);
    nv_fill(0, scr_h - safe_bottom, scr_w, safe_bottom, NV_BG);
    nv_hi_config_t cfg;
    nv_hi_config_default(&cfg);
    nv_hi_draw_xrgb(pixbuf, scr_w, scr_h, scr_w, &cfg, 1);
    ffx_put(1);
}

int ffx_voice_toggle(void)
{
    return kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
}

int ffx_voice_poll(char *out, int cap)
{
    char err[64];
    return kb_voice_poll(out, cap, err, (int)sizeof(err));
}

void ffx_clip_add_text(const char *t)
{
    if (t)
        nv_clip_add_text(t);
}
