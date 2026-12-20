/* NovaBrowser — cảm ứng -> thành phần điều hướng/cuộn của OS + XTest (X11).
 *
 * Trên X11 không có WM/desktop, Firefox nhận màn hình cảm ứng qua evdev như
 * một con trỏ chuột tuyệt đối: chạm = click trái, kéo = bôi đen văn bản chứ
 * không cuộn trang. Daemon này đọc trực tiếp touchscreen (EVIOCGRAB để Xorg
 * không nhận trùng) rồi dùng đúng các thành phần dùng chung của NovaLinux:
 *   - nova-gesture.c (ng_begin/ng_move/ng_end/ng_peek): vùng cử chỉ (cạnh
 *     trái/phải 30dp = Back, đỉnh 50dp = Control Center, đáy 57dp = Home/
 *     Recents/đổi app), ngưỡng commit, hold 350ms, đọc /opt/state/gesture.conf
 *     như mọi app OS.
 *   - nova-home-indicator.c (được nova-gesture dùng): dải cử chỉ đáy + commit.
 *   - nova-scroll.c (nv_scroll_*): slop 24px, khoá trục, lấy mẫu vận tốc,
 *     quán tính giảm tốc 4.2/s, dừng khi < 40px/s.
 * Cảm ứng bắt đầu NGOÀI vùng hệ thống:
 *   - trên trang (cửa sổ Firefox): chạm = click; kéo dọc = cuộn trang (offset
 *     của nv_scroll đổi thành bánh xe 4/5, mỗi nấc 150px ngón tay, kèm fling).
 *   - trên giao diện (bàn phím OS, thanh trạng thái/pill): phát lại chuột
 *     trái nhấn/giữ/thả để cửa sổ đó xử lý.
 * Cảm ứng trong vùng hệ thống: chuyển cho ng_*; nhả ra:
 *   NG_HOME/NG_RECENTS/NG_NOTIF/NG_PREV_APP/NG_NEXT_APP -> ghi
 *   /opt/state/after_app (home/recents/control/prev/next — hợp đồng thoát app
 *   của shell OS) rồi ghi $BASE/run.stop để harness dọn và trả DRM cho shell;
 *   NG_BACK -> Alt+Left (Back của Firefox); tap không thành cử chỉ -> vẫn
 *   chuyển thành click như OS (bàn phím ở dải đáy vẫn bấm được).
 *
 * Toạ độ cảm ứng thô lấy theo ABS_MT_POSITION_X/Y (ioctl EVIOCGABS) rồi quy
 * đổi về 0..screenW-1 / 0..screenH-1. Chỉ theo dõi slot 0 (một ngón).
 *
 * Build (trong chroot geckoroot, xem build.sh):
 *   clang -O2 -I/opt/state/novabrowser-gecko/os \
 *       -o /opt/state/novabrowser-gecko/nova-touch \
 *       nova_touch.c nova-gesture.c nova-home-indicator.c nova-scroll.c \
 *       -lX11 /usr/lib/libXtst.so.6 -lm
 * Chạy: DISPLAY=:0 nova-touch [dev] [logfile] [stopfile]
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/Xfixes.h>

#include "nova-gesture.h"
#include "nova-scroll.h"

/* geckoroot chỉ có runtime libXtst.so.6 (không header/symlink -dev) nên
 * khai báo trực tiếp các hàm XTest dùng ở đây; link với /usr/lib/libXtst.so.6. */
extern int XTestFakeMotionEvent(Display *dpy, int screen, int x, int y,
                                unsigned long delay);
extern int XTestFakeButtonEvent(Display *dpy, unsigned int button,
                                int is_press, unsigned long delay);
extern int XTestFakeKeyEvent(Display *dpy, unsigned int keycode,
                             int is_press, unsigned long delay);

#define TAP_DIST     24      /* px thiết bị */
#define TAP_TIME     700     /* ms */
#define PX_PER_NOTCH 150.0   /* px offset/ngón tay cho 1 nấc bánh xe */
#define FLING_MAX_MS 1600    /* chặn trên vòng fling */

enum { T_NONE = 0, T_APP, T_SYS };

static Display *d;
static Window root;
static int sw = 1080, sh = 2340;
static int mx = -1, my = -1;
static const char *lg = "";
static const char *stopfile = "/opt/state/novabrowser-gecko/run.stop";

static nv_scroll_t sc;
static nv_scroll_config_t sc_cfg;

static void glog(const char *fmt, ...)
{
    if (!lg || !*lg)
        return;
    FILE *f = fopen(lg, "a");
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void move_ptr(int x, int y)
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= sw) x = sw - 1;
    if (y >= sh) y = sh - 1;
    if (x == mx && y == my)
        return;
    XTestFakeMotionEvent(d, -1, x, y, 0);
    mx = x;
    my = y;
}

static void btn(int b, int down)
{
    XTestFakeButtonEvent(d, b, down ? True : False, 0);
}

static void wheel(int b)
{
    XTestFakeButtonEvent(d, b, True, 0);
    XTestFakeButtonEvent(d, b, False, 0);
    XSync(d, False);
}

/* Điểm (x,y) có nằm trên cửa sổ trang Firefox không? (không WM: mọi cửa sổ
 * đều là con trực tiếp của root, thứ tự XQueryTree là từ dưới lên trên.) */
static int is_content(int x, int y)
{
    Window r, parent, *kids = NULL;
    unsigned int n = 0;
    int res = 0;
    if (!XQueryTree(d, root, &r, &parent, &kids, &n))
        return 0;
    for (int i = (int)n - 1; i >= 0; i--) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(d, kids[i], &a))
            continue;
        if (a.map_state != IsViewable || a.class != InputOutput)
            continue;
        if (x < a.x || x >= a.x + a.width || y < a.y || y >= a.y + a.height)
            continue;
        XClassHint ch;
        ch.res_name = NULL;
        ch.res_class = NULL;
        if (a.width > 300 && a.height > 300 && XGetClassHint(d, kids[i], &ch)) {
            if ((ch.res_class && strstr(ch.res_class, "firefox")) ||
                (ch.res_name && strstr(ch.res_name, "Navigator")))
                res = 1;
            if (ch.res_name) XFree(ch.res_name);
            if (ch.res_class) XFree(ch.res_class);
        }
        break; /* cửa sổ trên cùng tại điểm này quyết định */
    }
    if (kids)
        XFree(kids);
    return res;
}

static void click_at(int x, int y)
{
    move_ptr(x, y);
    XSync(d, False);
    btn(1, 1);
    XSync(d, False);
    usleep(25000);
    btn(1, 0);
    XSync(d, False);
}

/* Chạm ngắn vào vùng giao diện (bàn phím OS/thanh): nhấn + nhả chuột trái. */
static void ui_click(int x, int y)
{
    move_ptr(x, y);
    XSync(d, False);
    btn(1, 1);
    XSync(d, False);
    usleep(20000);
    btn(1, 0);
    XSync(d, False);
}

/* Thoát app theo hợp đồng của shell OS: after_app (home/recents/control/
 * prev/next) rồi run.stop để harness dọn Xorg/Firefox và trả DRM. */
static void exit_app(const char *dest, const char *why)
{
    FILE *f = fopen("/opt/state/after_app", "w");
    if (f) {
        fprintf(f, "%s\n", dest);
        fclose(f);
    }
    int fd = open(stopfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ssize_t w1 = write(fd, dest, strlen(dest));
        ssize_t w2 = write(fd, "\n", 1);
        (void)w1;
        (void)w2;
        close(fd);
    }
    glog("touch: gesture %s -> exit app (%s)", dest, why);
}

/* Cử chỉ Back (vuốt từ cạnh trái/phải): Back của Firefox = Alt+Left. */
static void send_back(void)
{
    KeyCode alt = XKeysymToKeycode(d, XK_Alt_L);
    KeyCode left = XKeysymToKeycode(d, XK_Left);
    if (!alt || !left) {
        glog("touch: back skipped (no Alt/Left keycode)");
        return;
    }
    XTestFakeKeyEvent(d, alt, True, 0);
    XTestFakeKeyEvent(d, left, True, 0);
    XTestFakeKeyEvent(d, left, False, 0);
    XTestFakeKeyEvent(d, alt, False, 0);
    XSync(d, False);
    glog("touch: gesture back -> Alt+Left");
}

/* Phát bánh xe theo phần offset nv_scroll mới (px -> nấc).
 * nv_scroll: vuốt ngón lên -> offset tăng (nội dung cuộn xuống) -> nấc 5
 * (xuống); offset giảm -> nấc 4 (lên). */
static void emit_notches(int *emitted, int *notch_count)
{
    int off = nv_scroll_offset(&sc);
    double delta = (double)(off - *emitted);
    while (delta >= PX_PER_NOTCH) {
        wheel(5);
        *emitted += (int)PX_PER_NOTCH;
        delta -= PX_PER_NOTCH;
        (*notch_count)++;
    }
    while (delta <= -PX_PER_NOTCH) {
        wheel(4);
        *emitted -= (int)PX_PER_NOTCH;
        delta += PX_PER_NOTCH;
        (*notch_count)++;
    }
}

/* Vòng quán tính sau khi nhấc ngón: tick theo nhịp 60Hz của nv_scroll. */
static void run_fling(int *emitted, int *notch_count)
{
    long long t0 = now_ms(), last = t0;
    int guard = 0;
    while (guard++ < 400) {
        usleep(12000);
        long long t = now_ms();
        int dt = (int)(t - last);
        last = t;
        int active = nv_scroll_tick(&sc, dt);
        emit_notches(emitted, notch_count);
        if (!active || nv_scroll_state(&sc) == NV_SCROLL_STATE_IDLE)
            break;
        if (t - t0 > FLING_MAX_MS)
            break;
    }
}

/* Ẩn con trỏ chuột ảo: điện thoại chỉ dùng cử chỉ, XTest chỉ là đường điều
 * khiển nội bộ nên không cần mũi tên chuột hiện trên màn hình. */
static void hide_cursor(Display *dpy, Window r)
{
    XFixesHideCursor(dpy, r);
    Pixmap pm = XCreatePixmap(dpy, r, 1, 1, 1);
    XColor c;
    memset(&c, 0, sizeof(c));
    Cursor cur = XCreatePixmapCursor(dpy, pm, pm, &c, &c, 0, 0);
    XFreePixmap(dpy, pm);
    XDefineCursor(dpy, r, cur);
    XFlush(dpy);
}

int main(int argc, char **argv)
{
    const char *dev = argc > 1 ? argv[1] : "/dev/input/event1";
    lg = argc > 2 ? argv[2] : "";
    if (argc > 3 && argv[3][0])
        stopfile = argv[3];

    int fd = open(dev, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "nova_touch: open %s: %s\n", dev, strerror(errno));
        return 1;
    }
    int xmin = 0, xmax = 1079, ymin = 0, ymax = 2339;
    struct input_absinfo xi, yi;
    memset(&xi, 0, sizeof(xi));
    memset(&yi, 0, sizeof(yi));
    int hx = ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &xi) == 0;
    int hy = ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &yi) == 0;
    if (hx && xi.maximum > xi.minimum) {
        xmin = xi.minimum; xmax = xi.maximum;
    }
    if (hy && yi.maximum > yi.minimum) {
        ymin = yi.minimum; ymax = yi.maximum;
    }
    char nm[80] = "";
    ioctl(fd, EVIOCGNAME(sizeof(nm)), nm);

    d = XOpenDisplay(NULL);
    if (!d) {
        fprintf(stderr, "nova_touch: cannot open display\n");
        return 1;
    }
    int scr = DefaultScreen(d);
    root = RootWindow(d, scr);
    sw = DisplayWidth(d, scr);
    sh = DisplayHeight(d, scr);
    hide_cursor(d, root);

    ng_set_screen(sw, sh);
    nv_scroll_config_default(&sc_cfg);
    sc_cfg.axis = NV_SCROLL_AXIS_VERTICAL;
    sc_cfg.min_offset = 0;
    sc_cfg.max_offset = 1 << 28;
    sc_cfg.bounce = 0;
    nv_scroll_init(&sc, &sc_cfg);

    if (ioctl(fd, EVIOCGRAB, 1) < 0) {
        glog("touch: EVIOCGRAB %s failed: %s", dev, strerror(errno));
        fprintf(stderr, "nova_touch: EVIOCGRAB failed: %s\n", strerror(errno));
        return 1;
    }
    glog("touch: dev=%s name=%s x=%d..%d y=%d..%d screen=%dx%d grabbed",
         dev, nm, xmin, xmax, ymin, ymax, sw, sh);
    glog("touch: os gesture zones edge=%d top=%d bottom=%d commit_bot=%d "
         "hold=%dms scroll slop=%d friction=%d/1000 minv=%d stopv=%d",
         ng_edge_width(), ng_top_height(), ng_bottom_height(),
         ng_commit_distance(NG_ZONE_BOTTOM), ng_hold_ms(),
         sc_cfg.touch_slop, sc_cfg.friction_x1000,
         sc_cfg.min_fling_velocity, sc_cfg.stop_velocity);

    int cur_slot = 0, slot0 = 1;
    int saw_tracking = 0;
    int tracking0 = -1;
    int btn_touch = 0;
    int rawx = xmin, rawy = ymin;

    /* trạng thái cử chỉ hiện tại */
    int down = 0, mode = T_NONE, zone = 0, content = 0;
    int sx = 0, sy = 0, lx = 0, ly = 0;
    int scrolling = 0, btn_held = 0;
    int emitted = 0, notch_count = 0;
    long long t0 = 0, tlast = 0;

    struct input_event ev;
    for (;;) {
        ssize_t n = read(fd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) {
                usleep(5000);
                continue;
            }
            glog("touch: read error: %s", strerror(errno));
            break;
        }
        if (n != (ssize_t)sizeof(ev))
            continue;
        if (ev.type == EV_ABS) {
            switch (ev.code) {
            case ABS_MT_SLOT:
                cur_slot = ev.value;
                break;
            case ABS_MT_TRACKING_ID:
                saw_tracking = 1;
                if (cur_slot == 0 || slot0)
                    tracking0 = ev.value;
                break;
            case ABS_MT_POSITION_X:
                if (cur_slot == 0) rawx = ev.value;
                break;
            case ABS_MT_POSITION_Y:
                if (cur_slot == 0) rawy = ev.value;
                break;
            case ABS_X:
                if (!hx) rawx = ev.value;
                break;
            case ABS_Y:
                if (!hy) rawy = ev.value;
                break;
            default:
                break;
            }
        } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            btn_touch = ev.value;
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            int pressed;
            if (saw_tracking)
                pressed = tracking0 >= 0;
            else
                pressed = btn_touch != 0;

            int x = (int)(((long long)(rawx - xmin) * (sw - 1)) / (xmax - xmin));
            int y = (int)(((long long)(rawy - ymin) * (sh - 1)) / (ymax - ymin));

            if (pressed && !down) {
                down = 1;
                sx = x; sy = y; lx = x; ly = y;
                t0 = tlast = now_ms();
                scrolling = 0;
                btn_held = 0;
                emitted = 0;
                notch_count = 0;
                /* OS gesture engine owns touches starting in its zones */
                ng_begin(x, y, t0, 1);
                zone = ng_zone();
                if (zone != NG_ZONE_NONE) {
                    mode = T_SYS;
                    content = 0;
                    glog("touch: sys zone=%d (%d,%d)", zone, x, y);
                } else {
                    mode = T_APP;
                    content = is_content(x, y);
                    if (content) {
                        /* bánh xe XTest đi tới cửa sổ dưới con trỏ → đặt con
                         * trỏ vào điểm bắt đầu vuốt (không nhấn chuột) */
                        move_ptr(x, y);
                        XSync(d, False);
                        nv_scroll_set_offset(&sc, 0);
                        nv_scroll_touch_down(&sc, x, y, t0);
                    } else {
                        move_ptr(x, y);
                        XSync(d, False);
                        btn(1, 1);
                        XSync(d, False);
                        btn_held = 1;
                    }
                }
            } else if (pressed && down && mode != T_NONE) {
                if (x != lx || y != ly) {
                    long long t = now_ms();
                    if (mode == T_SYS) {
                        ng_move(x, y, t);
                        if (ng_peek(t) == NG_RECENTS) {
                            exit_app("recents", "hold");
                            mode = T_NONE;
                        }
                    } else if (content) {
                        if (nv_scroll_touch_move(&sc, x, y, t)) {
                            if (!scrolling) {
                                scrolling = 1;
                                glog("touch: scroll start (%d,%d)", sx, sy);
                            }
                            emit_notches(&emitted, &notch_count);
                        }
                    } else {
                        move_ptr(x, y);
                    }
                    lx = x; ly = y; tlast = t;
                }
            } else if (!pressed && down) {
                down = 0;
                long long t = now_ms();
                long long dur = t - t0;
                int dist = abs(lx - sx) + abs(ly - sy);
                if (mode == T_SYS) {
                    int act = ng_end(x, y, t);
                    int tap = dist <= TAP_DIST && dur <= TAP_TIME;
                    switch (act) {
                    case NG_HOME:
                        exit_app("home", "swipe up");
                        mode = T_NONE;
                        break;
                    case NG_RECENTS:
                        exit_app("recents", "swipe+hold");
                        mode = T_NONE;
                        break;
                    case NG_NOTIF:
                        exit_app("control", "top swipe");
                        mode = T_NONE;
                        break;
                    case NG_PREV_APP:
                        exit_app("prev", "bar swipe right");
                        mode = T_NONE;
                        break;
                    case NG_NEXT_APP:
                        exit_app("next", "bar swipe left");
                        mode = T_NONE;
                        break;
                    case NG_BACK:
                        send_back();
                        mode = T_NONE;
                        break;
                    default:
                        if (tap) {
                            int c = is_content(sx, sy);
                            if (c) {
                                click_at(sx, sy);
                                glog("touch: tap (%d,%d) dur=%lldms "
                                     "content=1 zone=%d", sx, sy, dur, zone);
                            } else {
                                ui_click(sx, sy);
                                glog("touch: ui (%d,%d)->(%d,%d) dur=%lldms "
                                     "content=0 zone=%d", sx, sy, x, y, dur,
                                     zone);
                            }
                        } else {
                            glog("touch: sys cancel zone=%d (%d,%d)->(%d,%d) "
                                 "dur=%lldms", zone, sx, sy, x, y, dur);
                        }
                        mode = T_NONE;
                        break;
                    }
                } else if (mode == T_APP) {
                    if (content) {
                        if (scrolling) {
                            nv_scroll_touch_up(&sc, x, y, t);
                            emit_notches(&emitted, &notch_count);
                            int vy = nv_scroll_velocity(&sc);
                            glog("touch: scroll end dy=%d notches=%d "
                                 "dur=%lldms vy=%dpx/s", ly - sy, notch_count,
                                 dur, vy);
                            run_fling(&emitted, &notch_count);
                        } else {
                            nv_scroll_touch_cancel(&sc);
                            if (dist <= TAP_DIST && dur <= TAP_TIME) {
                                click_at(sx, sy);
                                glog("touch: tap (%d,%d) dur=%lldms content=1",
                                     sx, sy, dur);
                            } else {
                                glog("touch: ignore drag (%d,%d) dist=%d "
                                     "dur=%lldms", sx, sy, dist, dur);
                            }
                        }
                    } else {
                        move_ptr(x, y);
                        XSync(d, False);
                        if (btn_held) {
                            btn(1, 0);
                            XSync(d, False);
                            btn_held = 0;
                        }
                        glog("touch: ui (%d,%d)->(%d,%d) dur=%lldms content=0",
                             sx, sy, x, y, dur);
                    }
                    mode = T_NONE;
                }
            }
        }
    }
    (void)slot0;
    return 0;
}
