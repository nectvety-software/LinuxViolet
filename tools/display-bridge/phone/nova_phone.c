/* NovaBrowser phone UI host — dùng bàn phím + thành phần giao diện của OS.
 *
 * Thay cho matchbox-keyboard/layout tự vẽ trước đây, tiến trình này dùng
 * đúng các thành phần dùng chung của NovaLinux:
 *   - Bàn phím hệ thống: tools/ui-kit/nova-kb.c (kb_rows/kb_layout/
 *     kb_key_box/kb_hit/kb_tool_hit/kb_draw/kb_draw_toolbar/kb_clip_draw,
 *     Telex kb_telex_*), clipboard OS nova-clipboard.c (/opt/state/clipboard.d),
 *     font Roboto + Material Icons của OS (/usr/share/fonts), theme
 *     (/opt/state/theme), cỡ chữ (/opt/state/font_scale), trạng thái VI
 *     (/opt/state/kb_vi) — giống hệt bàn phím trong launcher/browser OS.
 *   - Thanh trạng thái hệ thống: nova-status.c (nv_status_collect/bar).
 *   - Thanh cử chỉ Home: nova-home-indicator.c (nv_hi_metrics + pill
 *     nv_hi_draw_xrgb, dải an toàn 24dp).
 * Các file OS trên được biên dịch nguyên bản; nova_ui_x11.c chỉ cài lại các
 * hàm vẽ của nova-ui.c lên bộ đệm pixel.
 *
 * Cửa sổ X11 (không WM, override-redirect, 1080x2340):
 *   statusw  1080x72  tại (0,0)       thanh trạng thái OS
 *   bottomw  1080x72  tại (0,2268)    dải an toàn + pill Home
 *   kbdw     1080x792 tại (0,1476)    bàn phím OS (map khi ô nhập focus)
 * Firefox luôn nằm giữa: (0,72) 1080x2196, khi bàn phím hiện còn 1080x1404
 * để trang reflow như trên điện thoại.
 *
 * Hiện/ẩn bàn phím: GTK_IM_MODULE=matchbox-im-invoker trong Firefox gửi
 * ClientMessage _MB_IM_INVOKER_COMMAND tới root (1 Show, 2 Hide, 3 Toggle)
 * khi ô nhập nhận/mất focus — cùng tín hiệu matchbox-keyboard từng dùng.
 * Phím chạm -> state machine của bàn phím OS -> chèn chữ vào Firefox bằng
 * XTest (keycode trống ánh xạ keysym Unicode/keysym đặc biệt).
 *
 * Build (trong chroot geckoroot, xem build.sh):
 *   clang -O2 -I/opt/state/novabrowser-gecko/os \
 *       -o /opt/state/novabrowser-gecko/nova-phone \
 *       nova_phone.c nova_ui_x11.c nova-kb.c nova-clipboard.c \
 *       nova-status.c nova-home-indicator.c -lX11 /usr/lib/libXtst.so.6
 * Chạy: DISPLAY=:0 nova-phone <stopfile> <logfile>
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <time.h>
#include <sys/select.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>

#include "nova-ui.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-status.h"
#include "nova-home-indicator.h"
#include "nova_ui_x11.h"

/* geckoroot chỉ có runtime libXtst.so.6 (không header -dev). */
extern int XTestFakeKeyEvent(Display *dpy, unsigned int keycode,
                            Bool is_press, unsigned long delay);

#define SW 1080
#define SH 2340
#define MAX_KEYBUF 512

static Display *d;
static Window root, statusw, bottomw, kbdw;
static GC gc;
static XImage *img_status, *img_bottom, *img_kbd;
static int sw = SW, sh = SH, status_h, safe_bottom;
static int kb_y, kb_h;
static uint32_t *pix;
static Atom atom_invoker;
static const char *lg = "";
static const char *stopfile = "";

static Window ffwin = None;
static int kbd_visible;
static int ff_geom_logged;

/* trạng thái bàn phím OS */
static int kb_page, kb_shift, kb_vi, kb_clip_open, kb_clip_offset;
static struct kb_telex ktl;
static char kbuf[MAX_KEYBUF];
static int klen;
static char kmsg[160];

/* pool keycode trống cho XTest keysym */
static int free_kc[256];
static int nfree;
struct kslot { unsigned ks; int kc; unsigned long last; };
static struct kslot kslots[200];
static int nkslots;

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

static unsigned long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000UL +
           (unsigned long)ts.tv_nsec / 1000000UL;
}

/* ---------------- XTest: gõ chữ vào Firefox ---------------- */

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
    glog("phone: keycodes %d..%d, spare=%d", min_kc, max_kc, nfree);
}

/* Trả keycode đang mang keysym `ks`; nếu chưa có thì cấp keycode trống
 * (hoặc tái dùng slot cũ nhất sau khi chờ Firefox xử lý xong phím trước). */
static int kc_for_keysym(unsigned ks)
{
    for (int i = 0; i < nkslots; i++)
        if (kslots[i].ks == ks) {
            kslots[i].last = now_ms();
            return kslots[i].kc;
        }
    int kc = 0, slot = -1;
    if (nfree > 0) {
        kc = free_kc[--nfree];
        slot = nkslots < 200 ? nkslots++ : -1;
        if (slot < 0) {
            unsigned long oldest = ~0UL;
            for (int i = 0; i < nkslots; i++)
                if (kslots[i].last < oldest) {
                    oldest = kslots[i].last;
                    slot = i;
                }
            kc = kslots[slot].kc;
            usleep(150000);
        }
    } else {
        unsigned long oldest = ~0UL;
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

static void tap_kc(int kc)
{
    if (!kc)
        return;
    XTestFakeKeyEvent(d, (unsigned int)kc, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)kc, False, 0);
    XSync(d, False);
}

static void send_ksym(unsigned ks)
{
    int kc = XKeysymToKeycode(d, (KeySym)ks);
    if (!kc)
        kc = kc_for_keysym(ks);
    tap_kc(kc);
}

/* Chữ hoa: XKB tạo kiểu phím hai mức [thường, HOA] cho keycode ánh xạ ký
 * tự chữ, nên phải giữ Shift khi phát phím mới ra chữ hoa (nếu không XKB
 * trả về mức 0 = chữ thường). */
static int is_upper_cp(unsigned cp)
{
    if (cp >= 'A' && cp <= 'Z')
        return 1;
    if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7)
        return 1;
    if (cp >= 0x100 && cp <= 0x17F)
        return (cp & 1) == 0;
    if (cp >= 0x1E00 && cp <= 0x1EFF)
        return (cp & 1) == 0;
    return 0;
}

/* Một codepoint Unicode -> keysym X11 (Latin-1 giữ nguyên, còn lại
 * 0x01000000 | cp) rồi phát phím qua keycode trống. */
static void send_cp(unsigned cp)
{
    if (cp == '\n' || cp == '\r') {
        send_ksym(XK_Return);
        return;
    }
    if (cp == '\t') {
        send_ksym(XK_Tab);
        return;
    }
    if (cp < 0x20)
        return;
    unsigned ks = cp < 0x100 ? cp : (0x01000000u | cp);
    int kc = kc_for_keysym(ks);
    if (!kc)
        return;
    if (is_upper_cp(cp)) {
        int sh = XKeysymToKeycode(d, XK_Shift_L);
        if (!sh)
            sh = kc_for_keysym(XK_Shift_L);
        if (sh) {
            XTestFakeKeyEvent(d, (unsigned int)sh, True, 0);
            XTestFakeKeyEvent(d, (unsigned int)kc, True, 0);
            XTestFakeKeyEvent(d, (unsigned int)kc, False, 0);
            XTestFakeKeyEvent(d, (unsigned int)sh, False, 0);
            XSync(d, False);
            return;
        }
    }
    tap_kc(kc);
}

/* Back của trình duyệt (cử chỉ vuốt cạnh): Alt+Left của Firefox. */
static void send_back(void)
{
    int alt = XKeysymToKeycode(d, XK_Alt_L);
    if (!alt)
        alt = kc_for_keysym(XK_Alt_L);
    int left = XKeysymToKeycode(d, XK_Left);
    if (!left)
        left = kc_for_keysym(XK_Left);
    if (!alt || !left)
        return;
    XTestFakeKeyEvent(d, (unsigned int)alt, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)left, True, 0);
    XTestFakeKeyEvent(d, (unsigned int)left, False, 0);
    XTestFakeKeyEvent(d, (unsigned int)alt, False, 0);
    XSync(d, False);
}

static int utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    int cp = *p++;
    if (cp >= 0xF0) {
        cp = ((cp & 7) << 18) | ((p[0] & 0x3f) << 12) |
             ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        p += 3;
    } else if (cp >= 0xE0) {
        cp = ((cp & 0xf) << 12) | ((p[0] & 0x3f) << 6) | (p[1] & 0x3f);
        p += 2;
    } else if (cp >= 0xC0) {
        cp = ((cp & 0x1f) << 6) | (p[0] & 0x3f);
        p += 1;
    }
    *pp = (const char *)p;
    return cp;
}

/* Đồng bộ phần văn bản bàn phím vừa soạn (kbuf) sang ô nhập của Firefox:
 * xoá phần đuôi khác nhau bằng BackSpace rồi gõ phần mới. */
static void inject_diff(const char *old, int oldlen)
{
    int p = 0;
    while (p < oldlen && p < klen && old[p] == kbuf[p])
        p++;
    int del = 0;
    for (int i = p; i < oldlen; i++)
        if (((unsigned char)old[i] & 0xC0) != 0x80)
            del++;
    for (int i = 0; i < del; i++)
        send_ksym(XK_BackSpace);
    const char *q = kbuf + p;
    while (q < kbuf + klen) {
        int cp = utf8_next(&q);
        send_cp((unsigned)cp);
    }
}

static void buf_add(const char *s)
{
    for (const char *p = s; p && *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n' || c == '\r' || c == '\t')
            c = ' ';
        if (c < 32)
            continue;
        if (klen < MAX_KEYBUF - 1) {
            kbuf[klen++] = (char)c;
            kbuf[klen] = 0;
        }
    }
}

/* ---------------- bàn phím OS: trạng thái + vẽ ---------------- */

static void kb_reset_state(void)
{
    kb_page = 0;
    kb_shift = 0;
    kb_clip_open = 0;
    kb_clip_offset = 0;
    klen = 0;
    kbuf[0] = 0;
    kmsg[0] = 0;
    memset(&ktl, 0, sizeof(ktl));
}

static void kb_geo(struct kb_geo *g)
{
    kb_layout(kb_page, safe_bottom, 1, g);
}

static void draw_kbd(void)
{
    struct kb_geo g;
    kb_geo(&g);
    if (kb_clip_open) {
        kb_clip_draw(&g, kb_clip_offset);
    } else {
        nv_fill(0, g.y, sw, g.h, NV_BG);
        kb_draw_toolbar(&g, NULL);
        kb_draw(&g, kb_page, kb_shift, kb_vi, NULL);
        if (kmsg[0]) {
            char msg[80];
            snprintf(msg, sizeof(msg), "%s", kmsg);
            int pw = sw - 32;
            int py = g.y - 46;
            if (py < status_h + 8)
                py = status_h + 8;
            nv_rrect(16, py, pw, 38, 19, NV_PANEL2);
            int tw = nv_textw(2, msg);
            if (tw > pw - 28) {
                int cut = (pw - 36) / 16;
                if (cut < (int)sizeof(msg))
                    msg[cut > 3 ? cut : 3] = 0;
            }
            tw = nv_textw(2, msg);
            nv_text(16 + (pw - tw) / 2, py + (38 - 32) / 2, 2, NV_TEXT, msg);
        }
    }
    nv_fill(0, g.y, sw, 2, NV_PANEL2);
    XPutImage(d, kbdw, gc, img_kbd, 0, 0, 0, 0, sw, kb_h);
    XSync(d, False);
}

static void draw_status(void)
{
    nv_fill(0, 0, sw, status_h, NV_BG);
    struct nv_status_info si;
    nv_status_collect(&si);
    nv_status_bar(&si, NV_TEXT, NV_DIM);
    XPutImage(d, statusw, gc, img_status, 0, 0, 0, 0, sw, status_h);
    XSync(d, False);
}

static void draw_bottom(void)
{
    nv_fill(0, sh - safe_bottom, sw, safe_bottom, NV_BG);
    nv_hi_config_t cfg;
    nv_hi_config_default(&cfg);
    nv_hi_draw_xrgb(pix, sw, sh, sw, &cfg, 1);
    XPutImage(d, bottomw, gc, img_bottom, 0, 0, 0, 0, sw, safe_bottom);
    XSync(d, False);
}

static void kb_save_vi(void)
{
    FILE *f = fopen("/opt/state/kb_vi", "w");
    if (!f)
        return;
    fprintf(f, "%d\n", kb_vi);
    fclose(f);
}

static void phone_tap(int x, int y)
{
    struct kb_geo g;
    kb_geo(&g);
    if (y < g.y || y >= g.y + g.h)
        return;
    if (kb_clip_open) {
        int rows = kb_clip_rows(&g);
        int r = kb_clip_tap(&g, kb_clip_offset, x, y);
        if (r >= 0) {
            char payload[4096];
            if (kb_clip_payload(r, payload, sizeof(payload)) == 0) {
                char old[MAX_KEYBUF];
                int oldlen = klen;
                memcpy(old, kbuf, (size_t)klen + 1);
                kb_telex_end(&ktl);
                buf_add(payload);
                inject_diff(old, oldlen);
                glog("phone: clip paste idx=%d buf=[%s]", r, kbuf);
            }
            kb_clip_open = 0;
        } else if (r == KB_CLIP_PREV) {
            kb_clip_offset = kb_clip_offset > rows ? kb_clip_offset - rows : 0;
        } else if (r == KB_CLIP_NEXT) {
            if (kb_clip_offset + rows < kb_clip_total())
                kb_clip_offset += rows;
        } else if (r == KB_CLIP_CLOSE) {
            kb_clip_open = 0;
        }
        return;
    }
    int tool = kb_tool_hit(&g, x, y);
    if (tool >= 0) {
        if (tool == 5) {
            kb_clip_open = 1;
            kb_clip_offset = 0;
            glog("phone: tool clipboard total=%d", kb_clip_total());
        } else if (tool == 6) {
            int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
            if (vr < 0)
                snprintf(kmsg, sizeof(kmsg),
                         "Thiếu nova-kb-voice hoặc không mở được mic");
            else if (vr == 1)
                snprintf(kmsg, sizeof(kmsg), "Đang nghe… chạm mic để dừng");
            glog("phone: tool mic vr=%d", vr);
        } else {
            glog("phone: tool %d ignored", tool);
        }
        return;
    }
    const struct kb_key *k = kb_hit(&g, kb_page, x, y);
    if (!k)
        return;
    char old[MAX_KEYBUF];
    int oldlen = klen;
    memcpy(old, kbuf, (size_t)klen + 1);
    int inject = 1;
    switch (k->code) {
    case K_CHAR: {
        char lb[2] = { k->label[0], 0 };
        if (lb[0] >= 'a' && lb[0] <= 'z' && kb_shift) {
            lb[0] = (char)(lb[0] - 32);
            kb_shift = 0;
        }
        int alpha = ((lb[0] | 32) >= 'a' && (lb[0] | 32) <= 'z');
        if (kb_vi && alpha)
            kb_telex_key(&ktl, kbuf, &klen, MAX_KEYBUF, lb[0]);
        else {
            kb_telex_end(&ktl);
            buf_add(lb);
        }
        break;
    }
    case K_SHIFT:
        kb_shift = !kb_shift;
        inject = 0;
        break;
    case K_BACK:
        if (kb_vi && ktl.active) {
            kb_telex_backspace(&ktl, kbuf, &klen, MAX_KEYBUF);
        } else {
            kb_telex_end(&ktl);
            if (klen > 0) {
                int n = klen - 1;
                while (n > 0 && ((unsigned char)kbuf[n] & 0xC0) == 0x80)
                    n--;
                klen = n;
                kbuf[klen] = 0;
            } else {
                /* chưa có chữ nào do bàn phím gõ: xoá ký tự trong ô nhập */
                send_ksym(XK_BackSpace);
                inject = 0;
            }
        }
        break;
    case K_PAGE:
        kb_telex_end(&ktl);
        kb_page = !kb_page;
        inject = 0;
        break;
    case K_LANG:
        kb_telex_end(&ktl);
        kb_vi = !kb_vi;
        kb_save_vi();
        snprintf(kmsg, sizeof(kmsg),
                 kb_vi ? "Telex: tiếng Việt bật" : "Telex: tiếng Việt tắt");
        inject = 0;
        break;
    case K_SPACE:
        kb_telex_end(&ktl);
        buf_add(" ");
        break;
    case K_ENTER:
        kb_telex_end(&ktl);
        send_ksym(XK_Return);
        klen = 0;
        kbuf[0] = 0;
        inject = 0;
        break;
    case K_EMOJI:
        snprintf(kmsg, sizeof(kmsg), "Bàn phím OS không có emoji");
        inject = 0;
        break;
    case K_GLOBE:
        snprintf(kmsg, sizeof(kmsg), "Chỉ có tiếng Anh và tiếng Việt (Telex)");
        inject = 0;
        break;
    default:
        inject = 0;
        break;
    }
    if (kmsg[0] && k->code != K_EMOJI && k->code != K_GLOBE &&
        k->code != K_LANG)
        kmsg[0] = 0;
    if (inject)
        inject_diff(old, oldlen);
    glog("phone: key label=%s code=%d page=%d shift=%d vi=%d buf=[%s]",
         k->label ? k->label : "", k->code, kb_page, kb_shift, kb_vi, kbuf);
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
        if (w == statusw || w == bottomw || w == kbdw)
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

/* Không có WM nên X input focus mặc định là PointerRoot (1); XTest key mà
 * bàn phím phát ra phải tới Firefox chứ không theo con trỏ sang cửa sổ bàn
 * phím. Giữ input focus luôn ở cửa sổ Firefox. */
static void focus_firefox(void)
{
    if (!ffwin)
        return;
    Window f = None;
    int rev = 0;
    XGetInputFocus(d, &f, &rev);
    if (f == ffwin)
        return;
    XSetInputFocus(d, ffwin, RevertToParent, CurrentTime);
    XSync(d, False);
    glog("phone: focus 0x%lx -> firefox 0x%lx", (unsigned long)f,
         (unsigned long)ffwin);
}

static int want_ff_h(void)
{
    int bottom = kbd_visible ? kb_y : sh - safe_bottom;
    int h = bottom - status_h;
    return h < 200 ? 200 : h;
}

static void fit_firefox(void)
{
    if (!ffwin)
        ffwin = find_firefox();
    if (!ffwin)
        return;
    XWindowAttributes a;
    if (!XGetWindowAttributes(d, ffwin, &a) || a.map_state != IsViewable) {
        ffwin = None;
        ffwin = find_firefox();
        if (!ffwin)
            return;
        if (!XGetWindowAttributes(d, ffwin, &a))
            return;
    }
    int h = want_ff_h();
    if (a.x != 0 || a.y != status_h || a.width != sw || a.height != h) {
        XMoveResizeWindow(d, ffwin, 0, status_h, sw, h);
        XSync(d, False);
        glog("phone: firefox 0x%lx -> 0,%d %dx%d", (unsigned long)ffwin,
             status_h, sw, h);
        ff_geom_logged = 1;
    } else if (!ff_geom_logged) {
        glog("phone: firefox 0x%lx at 0,%d %dx%d", (unsigned long)ffwin,
             status_h, sw, h);
        ff_geom_logged = 1;
    }
    focus_firefox();
}

static void kbd_show(void)
{
    if (kbd_visible)
        return;
    kb_reset_state();
    kbd_visible = 1;
    XMapRaised(d, kbdw);
    draw_kbd();
    fit_firefox();
    focus_firefox();
    glog("phone: kbd show at y=%d h=%d", kb_y, kb_h);
}

static void kbd_hide(void)
{
    if (!kbd_visible)
        return;
    kbd_visible = 0;
    XUnmapWindow(d, kbdw);
    XSync(d, False);
    fit_firefox();
    focus_firefox();
    glog("phone: kbd hide");
}

static void send_osk(int op)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = root;
    ev.xclient.message_type = atom_invoker;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = op;
    XSendEvent(d, root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XSync(d, False);
}

static int stop_requested(void)
{
    return stopfile && *stopfile && access(stopfile, F_OK) == 0;
}

int main(int argc, char **argv)
{
    stopfile = argc > 1 ? argv[1] : "/opt/state/novabrowser-gecko/run.stop";
    lg = argc > 2 ? argv[2] : "";

    d = XOpenDisplay(NULL);
    if (!d) {
        fprintf(stderr, "nova_phone: cannot open display\n");
        return 1;
    }
    int scr = DefaultScreen(d);
    root = RootWindow(d, scr);
    sw = DisplayWidth(d, scr);
    sh = DisplayHeight(d, scr);
    int depth = DefaultDepth(d, scr);

    nvx_init(sw, sh);
    pix = nvx_pixels();
    status_h = nv_status_height();
    safe_bottom = nv_hi_default_safe_bottom(sw, sh);
    struct kb_geo kg;
    kb_geo(&kg);
    kb_y = kg.y;
    kb_h = kg.h;
    kb_vi = nv_read_int("/opt/state/kb_vi", 0) != 0;
    kb_reset_state();
    find_free_keycodes();

    atom_invoker = XInternAtom(d, "_MB_IM_INVOKER_COMMAND", False);

    XSetWindowAttributes wa;
    memset(&wa, 0, sizeof(wa));
    wa.override_redirect = True;
    wa.background_pixel = NV_BG & 0xffffff;
    wa.event_mask = ExposureMask;
    statusw = XCreateWindow(d, root, 0, 0, sw, status_h, 0, depth,
                            InputOutput, DefaultVisual(d, scr),
                            CWOverrideRedirect | CWBackPixel | CWEventMask,
                            &wa);
    bottomw = XCreateWindow(d, root, 0, sh - safe_bottom, sw, safe_bottom, 0,
                            depth, InputOutput, DefaultVisual(d, scr),
                            CWOverrideRedirect | CWBackPixel | CWEventMask,
                            &wa);
    wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask;
    kbdw = XCreateWindow(d, root, 0, kb_y, sw, kb_h, 0, depth, InputOutput,
                         DefaultVisual(d, scr),
                         CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    XStoreName(d, statusw, "nova-statusbar");
    XStoreName(d, bottomw, "nova-home-indicator");
    XStoreName(d, kbdw, "nova-keyboard");
    gc = XCreateGC(d, statusw, 0, NULL);

    img_status = XCreateImage(d, DefaultVisual(d, scr), depth, ZPixmap, 0,
                              (char *)pix, sw, status_h, 32, sw * 4);
    img_bottom = XCreateImage(d, DefaultVisual(d, scr), depth, ZPixmap, 0,
                              (char *)(pix + (size_t)(sh - safe_bottom) * sw),
                              sw, safe_bottom, 32, sw * 4);
    img_kbd = XCreateImage(d, DefaultVisual(d, scr), depth, ZPixmap, 0,
                           (char *)(pix + (size_t)kb_y * sw), sw, kb_h, 32,
                           sw * 4);

    XSelectInput(d, root, SubstructureNotifyMask | StructureNotifyMask);
    XMapWindow(d, statusw);
    XMapWindow(d, bottomw);
    XSync(d, False);
    draw_status();
    draw_bottom();
    glog("phone: start %dx%d status=%d bottom=%d kbd=%dx%d@%d vi=%d",
         sw, sh, status_h, safe_bottom, sw, kb_h, kb_y, kb_vi);

    int xfd = ConnectionNumber(d);
    unsigned long last_status = now_ms();
    unsigned long last_poll = 0;
    while (!stop_requested()) {
        while (XPending(d)) {
            XEvent ev;
            XNextEvent(d, &ev);
            switch (ev.type) {
            case Expose:
                if (ev.xexpose.window == statusw && ev.xexpose.count == 0)
                    draw_status();
                else if (ev.xexpose.window == bottomw && ev.xexpose.count == 0)
                    draw_bottom();
                else if (ev.xexpose.window == kbdw && ev.xexpose.count == 0 &&
                         kbd_visible)
                    draw_kbd();
                break;
            case ClientMessage:
                if (ev.xclient.message_type == atom_invoker) {
                    long op = ev.xclient.data.l[0];
                    glog("phone: invoker op=%ld", op);
                    if (op == 1)
                        kbd_show();
                    else if (op == 2)
                        kbd_hide();
                    else if (op == 3) {
                        if (kbd_visible)
                            kbd_hide();
                        else
                            kbd_show();
                    }
                }
                break;
            case MapNotify:
                if (ev.xmap.window != statusw && ev.xmap.window != bottomw &&
                    ev.xmap.window != kbdw) {
                    ffwin = None;
                    ff_geom_logged = 0;
                    fit_firefox();
                }
                break;
            case ButtonPress:
                if (ev.xbutton.window == kbdw && ev.xbutton.button == 1) {
                    phone_tap(ev.xbutton.x, ev.xbutton.y + kb_y);
                    draw_kbd();
                }
                break;
            default:
                break;
            }
        }
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(xfd, &fds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 100000;
        int rv = select(xfd + 1, &fds, NULL, NULL, &tv);
        (void)rv;
        unsigned long t = now_ms();
        if (t - last_poll >= 100) {
            last_poll = t;
            fit_firefox();
            if (t - last_status >= 5000) {
                last_status = t;
                draw_status();
            }
        }
    }
    glog("phone: stop");
    return 0;
}
