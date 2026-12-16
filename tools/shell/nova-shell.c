#define _GNU_SOURCE 1
#include "shell_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/reboot.h>

static void handle_event(int ev, int x, int y);

#define APPS_TOP SDP(104)

static uint32_t *shadow;
static uint32_t *drawn; /* buffer VQE rendered into last (for debug frame) */
static vqe_display_t *disp;
static int screen_off;
static time_t last_input;
static int drag_last = -1;
static int vol_hold;        /* held volume key code, 0 = none */
static long long vol_next;  /* mono ms of the next repeat */
static int64_t mono_ms(void);

int shell_tap_x = -1, shell_tap_y = -1;

static void present(void *user, const vqe_area_t *area, const uint32_t *fb)
{
    (void)user;
    drawn = (uint32_t *)fb;
    const struct nv_fb *f = nv_fb();
    if(f->bpp != 32 || f->rgb565) return;

    /* VQE draws straight into the scanout buffer with its padded pitch, so
     * only copy when the flush source is a separate linear surface. */
    if(fb != (const uint32_t *)f->mem) {
        int w = SW(), h = SH();
        int x1 = area->x1 < 0 ? 0 : area->x1;
        int y1 = area->y1 < 0 ? 0 : area->y1;
        int x2 = area->x2 >= w ? w - 1 : area->x2;
        int y2 = area->y2 >= h ? h - 1 : area->y2;
        if(x1 > x2 || y1 > y2) return;

        size_t row = (size_t)(x2 - x1 + 1) * 4;
        for(int y = y1; y <= y2; y++)
            memcpy(f->mem + (size_t)y * (size_t)f->stride + (size_t)x1 * 4,
                   fb + (size_t)y * (size_t)w + (size_t)x1, row);
    }

    nv_volume_draw();
    nv_present();
}

static void redraw(void)
{
    const struct nv_fb *f = nv_fb();
    vqe_display_set_fb_stride(disp, (uint32_t *)f->mem, f->stride / 4);
    vqe_display_refresh(disp);
}

static void sync_capture(void)
{
    if(shell_screen == S_APPS)
        nv_capture_region(0, APPS_TOP, SW(), SH() - APPS_TOP - SDP(24));
    else if(shell_screen == S_CONTROL)
        nv_capture_region(bright_x - SDP(12), bright_y - SDP(8),
                          bright_w + SDP(24), bright_h + SDP(16));
    else
        nv_capture_region(0, 0, 0, 0);
}

static void go(int screen)
{
    if(shell_screen == screen) return;
    shell_screen = screen;
    shell_dirty = 1;
}

static void scroll_apps(int dy)
{
    if(!apps_view) return;
    apps_view->scroll_y -= dy;
    if(apps_view->scroll_y < 0) apps_view->scroll_y = 0;

    int view_h = apps_view->h;
    int max = apps_view->content_h - view_h;
    if(max < 0) max = 0;
    if(apps_view->scroll_y > max) apps_view->scroll_y = max;

    redraw();
}

static void brightness_from_x(int x)
{
    int v = 40 + (x - bright_x) * (4095 - 40) / (bright_w > 1 ? bright_w : 1);
    shell_set_brightness(v);
    shell_dirty = 1;
}

static void gesture(int g)
{
    switch(g) {
    case NV_GESTURE_HOME:
        if(shell_screen == S_LOCK) break;
        go(S_HOME);
        break;
    case NV_GESTURE_RECENTS:
        go(S_RECENTS);
        break;
    case NV_GESTURE_NOTIF:
        go(S_CONTROL);
        break;
    case NV_GESTURE_SCROLL_UP:
        if(shell_screen == S_LOCK) go(S_HOME);
        else if(shell_screen == S_HOME) go(S_APPS);
        else if(shell_screen == S_CONTROL) go(S_HOME);
        break;
    case NV_GESTURE_SCROLL_DOWN:
        if(shell_screen == S_HOME) go(S_CONTROL);
        else if(shell_screen != S_LOCK) go(S_HOME);
        break;
    case NV_GESTURE_BACK:
        if(shell_screen != S_HOME && shell_screen != S_LOCK) go(S_HOME);
        break;
    case NV_GESTURE_PAGE_NEXT:
        if(shell_screen == S_HOME) {
            int pages = (napps + 11) / 12;
            if(home_page + 1 < pages) { home_page++; shell_dirty = 1; }
        }
        break;
    case NV_GESTURE_PAGE_PREV:
        if(shell_screen == S_HOME && home_page > 0) {
            home_page--;
            shell_dirty = 1;
        }
        break;
    default:
        break;
    }
}

#ifndef NOVA_SHELL_HOST
/* Debug channel over /opt/state/debug: "tap X Y", "swipe up|down|left|right|
 * back|home|recents|notif", "screen lock|home|apps|control|recents|settings";
 * touching "want_frame" dumps the current shadow frame to frame.ppm. */
static void debug_poll(void);
static void debug_perf(void);

static void debug_cmd(const char *cmd)
{
    if(!strncmp(cmd, "perf", 4)) {
        debug_perf();
        return;
    }
    if(!strncmp(cmd, "tap ", 4)) {
        int x = 0, y = 0;
        if(sscanf(cmd + 4, "%d %d", &x, &y) == 2)
            handle_event(NV_EV_TAP, x, y);
        return;
    }
    if(!strncmp(cmd, "key ", 4)) {
        int c = 0;
        if(sscanf(cmd + 4, "%d", &c) == 1)
            handle_event(NV_EV_KEY, c, 0);
        return;
    }
    if(!strncmp(cmd, "screen ", 7)) {
        const char *s = cmd + 7;
        if(!strcmp(s, "lock")) go(S_LOCK);
        else if(!strcmp(s, "home")) go(S_HOME);
        else if(!strcmp(s, "apps")) go(S_APPS);
        else if(!strcmp(s, "control")) go(S_CONTROL);
        else if(!strcmp(s, "recents")) go(S_RECENTS);
        else if(!strcmp(s, "settings")) go(S_SETTINGS);
        return;
    }
    if(!strncmp(cmd, "swipe ", 6)) {
        const char *s = cmd + 6;
        if(!strcmp(s, "up")) gesture(NV_GESTURE_SCROLL_UP);
        else if(!strcmp(s, "down")) gesture(NV_GESTURE_SCROLL_DOWN);
        else if(!strcmp(s, "left")) gesture(NV_GESTURE_PAGE_NEXT);
        else if(!strcmp(s, "right")) gesture(NV_GESTURE_PAGE_PREV);
        else if(!strcmp(s, "back")) gesture(NV_GESTURE_BACK);
        else if(!strcmp(s, "home")) gesture(NV_GESTURE_HOME);
        else if(!strcmp(s, "recents")) gesture(NV_GESTURE_RECENTS);
        else if(!strcmp(s, "notif")) gesture(NV_GESTURE_NOTIF);
    }
}

static void debug_poll(void)
{
    static int ready;
    if(!ready) {
        mkdir("/opt/state/debug", 0755);
        ready = 1;
    }

    FILE *f = fopen("/opt/state/debug/cmd", "r");
    if(f) {
        char buf[128];
        if(fgets(buf, sizeof(buf), f)) {
            char *nl = strchr(buf, '\n');
            if(nl) *nl = 0;
            fclose(f);
            unlink("/opt/state/debug/cmd");
            last_input = time(NULL);
            int woke = 0;
            if(screen_off) {
                screen_off = 0;
                nv_backlight(shell_bright);
                woke = 1;
            }
            if(!woke) debug_cmd(buf);
            shell_dirty = 1;
        } else {
            fclose(f);
        }
    }

    if(access("/opt/state/debug/want_frame", F_OK) == 0) {
        if(!drawn) return; /* wait for the first presented frame */
        unlink("/opt/state/debug/want_frame");
        int w = SW(), h = SH();
        int stride = nv_fb()->stride / 4;
        if(stride < w) stride = w;
        const uint32_t *src = drawn;
        {
            int nz = 0;
            for(int i = 0; i < w * h; i += 997)
                if(src[(size_t)(i / w) * (size_t)stride + (i % w)]) nz++;
            fprintf(stderr, "shot src=%p stride=%d first=%08x nz=%d\n",
                    (const void *)src, stride, src[0], nz);
            fflush(stderr);
        }
        FILE *o = fopen("/opt/state/debug/frame.ppm.tmp", "wb");
        if(o) {
            fprintf(o, "P6\n%d %d\n255\n", w, h);
            for(int y = 0; y < h; y++) {
                const uint32_t *row = src + (size_t)y * (size_t)stride;
                for(int x = 0; x < w; x++) {
                    unsigned char rgb[3] = {
                        (unsigned char)((row[x] >> 16) & 0xFF),
                        (unsigned char)((row[x] >> 8) & 0xFF),
                        (unsigned char)(row[x] & 0xFF)
                    };
                    fwrite(rgb, 1, 3, o);
                }
            }
            fclose(o);
            rename("/opt/state/debug/frame.ppm.tmp",
                   "/opt/state/debug/frame.ppm");
        }
    }
}
#else
static void debug_poll(void) { }
#endif

static void handle_event(int ev, int x, int y)
{
    if(ev == NV_EV_TAP) {
        /* The lock screen forwards taps so its flashlight/camera shortcuts
         * work; swiping up still unlocks through the gesture path. */
        if(shell_screen == S_CONTROL && y >= bright_y && y < bright_y + bright_h) {
            brightness_from_x(x);
            return;
        }
        shell_tap_x = x;
        shell_tap_y = y;
        vqe_input_pointer(disp, x, y, true);
        vqe_input_pointer(disp, x, y, false);
    }
    else if(ev == NV_EV_LONG) {
        if(shell_screen != S_CONTROL) return;
        if(x >= wifi_tile_x && x < wifi_tile_x + wifi_tile_w &&
           y >= wifi_tile_y && y < wifi_tile_y + wifi_tile_h) {
            /* long-press opens the full Wi-Fi app; the tile itself toggles */
            shell_tap_x = x;
            shell_tap_y = y;
            pending_launch = app_find("wifi");
            shell_screen = S_HOME;
            shell_dirty = 1;
        } else if(x >= bt_tile_x && x < bt_tile_x + bt_tile_w &&
                  y >= bt_tile_y && y < bt_tile_y + bt_tile_h) {
            shell_toast(shell_bt_on() ? "Bluetooth đang bật" : "Bluetooth đang tắt");
            shell_dirty = 1;
        }
    }
    else if(ev == NV_EV_DRAG) {
        if(shell_screen == S_APPS) {
            if(drag_last >= 0) scroll_apps(y - drag_last);
            drag_last = y;
        }
        else if(shell_screen == S_CONTROL) {
            if(y >= bright_y - SDP(8) && y < bright_y + bright_h + SDP(8))
                brightness_from_x(x);
        }
    }
    else if(ev == NV_EV_DROP) {
        drag_last = -1;
    }
    else if(ev == NV_EV_GESTURE) {
        gesture(nv_gesture_kind());
    }
    else if(ev == NV_EV_KEY) {
        if(x == 116) {
            /* KEY_POWER: short press blanks/wakes the panel. Shutdown is in
             * the control centre so a pocket press cannot power the phone off. */
            if(screen_off) {
                screen_off = 0;
                nv_backlight(shell_bright);
            } else {
                screen_off = 1;
                nv_backlight(0);
            }
            shell_dirty = 1;
        } else if(x == 115 || x == 114) {
            /* KEY_VOLUMEUP / KEY_VOLUMEDOWN: shared OS volume overlay */
            nv_volume_key(x, 1);
            shell_vibrate(8);
            nv_volume_draw();
            nv_present();
        }
    }
    else if(ev == NV_EV_KEYUP) {
        if(x == 114 || x == 115) nv_volume_key(x, 0);
    }
}

/* ---------- launch transition ---------- */
/* A white rounded card grows out of the tapped icon over a frozen copy of the
 * current screen (Homo-OS style) and shrinks back into it when the app closes.
 * Frames are composed straight into the scanout back buffer and flipped with
 * nv_present(), so the VQE node tree is not rebuilt per frame. */
static uint32_t *tsnap;
static int tsnap_w, tsnap_h;

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#ifndef NOVA_SHELL_HOST
/* Rebuild + refresh each screen N times and write timings to
 * /opt/state/debug/perf.txt; the host benchmark cannot measure the real
 * device, so this is how frame cost is validated after flashing. */
static void debug_perf(void)
{
    static const int screens[] = { S_HOME, S_APPS, S_CONTROL, S_RECENTS };
    static const char *names[] = { "home", "apps", "control", "recents" };
    enum { N = 30 };
    FILE *o = fopen("/opt/state/debug/perf.txt", "w");
    if(!o) return;
    int saved = shell_screen;

    for(int s = 0; s < 4; s++) {
        shell_screen = screens[s];
        shell_rebuild();
        if(apps_view) apps_view->scroll_y = 0;
        redraw();
        int64_t t0 = mono_ms();
        for(int i = 0; i < N; i++) redraw();
        int64_t dt = mono_ms() - t0;
        fprintf(o, "%s %.2f\n", names[s], (double)dt / N);
    }

    shell_screen = S_APPS;
    shell_rebuild();
    if(apps_view) apps_view->scroll_y = 0;
    redraw();
    int64_t t0 = mono_ms();
    for(int i = 0; i < N; i++) scroll_apps(i & 1 ? -24 : 24);
    int64_t dt = mono_ms() - t0;
    fprintf(o, "apps-scroll %.2f\n", (double)dt / N);

    if(apps_view) apps_view->scroll_y = 0;
    shell_screen = saved;
    shell_dirty = 1;
    fflush(o);
    fclose(o);
}
#else
static void debug_perf(void) { }
#endif

static uint32_t *front_buffer(size_t *stride)
{
    const struct nv_fb *f = nv_fb();
    if(!f || !f->mem) return NULL;
    *stride = (size_t)(f->stride / 4);
    return (uint32_t *)((f->dbl && f->mem2) ? f->mem2 : f->mem);
}

static uint32_t *back_buffer(size_t *stride)
{
    const struct nv_fb *f = nv_fb();
    if(!f || !f->mem) return NULL;
    *stride = (size_t)(f->stride / 4);
    return (uint32_t *)f->mem;
}

static void fill_card(uint32_t *dst, size_t stride, int x, int y, int w, int h,
                      int r)
{
    if(w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > SW() ? SW() : x + w;
    int y1 = y + h > SH() ? SH() : y + h;
    if(x0 >= x1 || y0 >= y1) return;
    if(r * 2 > w) r = w / 2;
    if(r * 2 > h) r = h / 2;

    for(int yy = y0; yy < y1; yy++) {
        int inset = 0;
        if(r > 0) {
            int dy = -1;
            if(yy < y + r) dy = (y + r) - yy - 1;
            else if(yy >= y + h - r) dy = yy - (y + h - r);
            if(dy >= 0) {
                int d2 = r * r - dy * dy;
                int d = d2 > 0 ? (int)sqrtf((float)d2) : 0;
                inset = r - d;
            }
        }
        int lx = x + inset, rx = x + w - inset;
        if(lx < x0) lx = x0;
        if(rx > x1) rx = x1;
        uint32_t *row = dst + (size_t)yy * stride;
        for(int xx = lx; xx < rx; xx++) row[xx] = 0x00FFFFFF;
    }
}

static void anim_step(float e, int shrink, int cx, int cy)
{
    size_t stride;
    uint32_t *dst = back_buffer(&stride);
    if(!dst || !tsnap) return;

    for(int y = 0; y < tsnap_h; y++)
        memcpy(dst + (size_t)y * stride, tsnap + (size_t)y * tsnap_w,
               (size_t)tsnap_w * 4);

    int icon = SW() * 60 / 390;
    if(icon < SDP(40)) icon = SDP(40);
    float p = shrink ? 1.0f - e : e;
    float sx = (float)cx - icon / 2.0f;
    float sy = (float)cy - icon / 2.0f;
    float x = sx + (0.0f - sx) * p;
    float y = sy + (0.0f - sy) * p;
    float w = icon + ((float)SW() - icon) * p;
    float h = icon + ((float)SH() - icon) * p;
    float r = icon * 0.22f * (1.0f - p);

    fill_card(dst, stride, (int)x, (int)y, (int)w, (int)h, (int)r);
}

static void anim_run(int shrink, int cx, int cy, int dur)
{
    if(!tsnap) return;
    int64_t t0 = mono_ms();
    int64_t last = 0;
    for(;;) {
        int64_t el = mono_ms() - t0;
        float t = dur > 0 ? (float)el / (float)dur : 1.0f;
        if(t > 1.0f) t = 1.0f;
        float u = 1.0f - t;
        float ease = 1.0f - u * u * u;

        anim_step(ease, shrink, cx, cy);
        nv_present();

        if(t >= 1.0f) break;
        int64_t n = mono_ms();
        if(last && n - last < 16)
            usleep((useconds_t)(16 - (n - last)) * 1000);
        last = mono_ms();
    }
}

void shell_anim_open(int cx, int cy)
{
    int w = SW(), h = SH();
    if(cx < 0 || cy < 0) { cx = w / 2; cy = h / 2; }

    size_t stride;
    uint32_t *src = front_buffer(&stride);
    if(!src) return;

    if(!tsnap || tsnap_w != w || tsnap_h != h) {
        free(tsnap);
        tsnap = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        tsnap_w = w;
        tsnap_h = h;
    }
    if(!tsnap) return;

    for(int y = 0; y < h; y++)
        memcpy(tsnap + (size_t)y * w, src + (size_t)y * stride,
               (size_t)w * 4);

    anim_run(0, cx, cy, 220);
}

void shell_anim_close(int cx, int cy)
{
    if(!tsnap || tsnap_w != SW() || tsnap_h != SH()) return;
    if(cx < 0 || cy < 0) { cx = SW() / 2; cy = SH() / 2; }
    anim_run(1, cx, cy, 200);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    setenv("TZ", getenv("TZ") ? getenv("TZ") : "ICT-7", 1);
    tzset();

    if(nv_ui_init() < 0) {
        fprintf(stderr, "nova-shell: display init failed\n");
        return 2;
    }

    shell_init_state();

    int w = SW(), h = SH();
    shadow = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    if(!shadow) {
        fprintf(stderr, "nova-shell: out of memory\n");
        return 3;
    }

    disp = vqe_display_create(w, h, shadow);
    if(!disp) return 4;
    vqe_display_set_flush(disp, present, NULL);
    shell_attach(disp);

#ifdef NOVA_SHELL_HOST
    const char *want = getenv("SHELL_SCREEN");
    if(want) {
        if(!strcmp(want, "lock")) shell_screen = S_LOCK;
        else if(!strcmp(want, "home")) shell_screen = S_HOME;
        else if(!strcmp(want, "apps")) shell_screen = S_APPS;
        else if(!strcmp(want, "control")) shell_screen = S_CONTROL;
        else if(!strcmp(want, "recents")) {
            shell_screen = S_RECENTS;
            recent_push("browser");
            recent_push("camera");
            recent_push("settings");
        }
        else if(!strcmp(want, "settings")) shell_screen = S_SETTINGS;
    }
#endif

    shell_dirty = 1;
    last_input = time(NULL);

    time_t last_draw = 0;
    time_t last_batt = 0;
    int last_min = -1;
    drag_last = -1;

    while(!shell_quit) {
        int x = 0, y = 0;
        debug_poll();
        sync_capture();

        int ev = nv_poll(&x, &y);
        time_t now = time(NULL);

        if(ev) {
            last_input = now;
            if(screen_off) {
                screen_off = 0;
                nv_backlight(shell_bright);
                shell_dirty = 1;
                /* The first event only wakes the panel; a touch that woke the
                 * phone must not also activate the control underneath it. */
                ev = 0;
            }
        }

        if(ev) handle_event(ev, x, y);

        if(pending_launch >= 0) {
            int i = pending_launch;
            pending_launch = -1;
#ifdef NOVA_SHELL_HOST
            (void)i;
#else
            shell_launch(i);
            /* The app may have run for a long time; without this the idle
             * timer fires on the next tick and blanks the panel right after
             * the user comes back from the app. */
            last_input = time(NULL);
            shell_dirty = 1;
#endif
        }

        now = time(NULL);
        /* Held volume key: slide after the initial delay, then repeat fast. */
        if(nv_volume_tick()) {
            nv_volume_draw();
            nv_present();
            last_input = now;
        }
        shell_async_tick();
        int timeout_s = nv_read_int("/opt/state/screentimeout", 60);
        if(!screen_off && timeout_s > 0 && now - last_input >= timeout_s) {
            screen_off = 1;
            nv_backlight(0);
        }

        struct tm tm;
        localtime_r(&now, &tm);

        if(!screen_off && (tm.tm_min != last_min || now >= last_batt + 30)) {
            shell_dirty = 1;
            last_min = tm.tm_min;
            last_batt = now;
        }

        if(!screen_off && shell_dirty) {
            int keep_scroll = apps_view ? apps_view->scroll_y : 0;
            shell_rebuild();
            if(apps_view) apps_view->scroll_y = keep_scroll;
            redraw();
            last_draw = now;
        }

        (void)last_draw;

        if(shell_quit) break;
        nv_wait(screen_off ? 300 : ((nv_volume_holding() || nv_volume_active()) ? 40 : 120));
    }

    shell_job_cleanup();
    nv_ui_release();
    return 0;
}
