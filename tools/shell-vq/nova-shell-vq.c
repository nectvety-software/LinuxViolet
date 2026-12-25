#define _GNU_SOURCE 1
#include "shell_vq.h"
#include "screens.h"
#include "datetime_vq.h"
#include "nova-kb.h"
#include "nova-gesture.h"
#include "nova-scroll.h"
#include "feedback_vq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/reboot.h>

static void handle_event(int ev, int x, int y);
static int home_press_ai = -1, home_press_x, home_press_y, home_press_moved;
static int home_press_wid = -1;
static int64_t last_empty_tap;
static int last_empty_x, last_empty_y;
static int64_t mono_ms(void);
static void apply_capture(void);
static void cc_begin(int reveal);
static void anim_clear_origin(void);

static uint32_t *shadow;
static uint32_t *drawn;
static int fb_redrawing;
static int disp_w, disp_h;   /* logical size of disp/shadow */
static vqe_display_t *disp;
static int screen_off;
static int64_t last_input_ms;   /* monotonic: wall clock jumps must not
                                   * look like hours of idle time */
static int unlock_swallowed;   /* rest of the unlocking swipe is not UI input */
static int64_t unlock_swallowed_until;

int shell_tap_x = -1, shell_tap_y = -1;

static void present(void *user, const vqe_area_t *area, const uint32_t *fb)
{
    (void)user;
    drawn = (uint32_t *)fb;
    if(fb_redrawing && fb != NULL)
        vq_feedback_paint((uint32_t *)fb, SW(), SH(),
                          (uint32_t)mono_ms());
    const struct nv_fb *f = nv_fb();
    if(!f || !f->mem || f->bpp != 32 || f->rgb565 ||
       f->w <= 0 || f->h <= 0) return;

    if(fb != (const uint32_t *)f->mem) {
        int w = SW(), h = SH();
        int x1 = area->x1 < 0 ? 0 : area->x1;
        int y1 = area->y1 < 0 ? 0 : area->y1;
        int x2 = area->x2 >= w ? w - 1 : area->x2;
        int y2 = area->y2 >= h ? h - 1 : area->y2;
        if(x1 > x2 || y1 > y2) return;

        /* True Tone warms the frame on the way to the panel; the drawn
         * buffer is a shadow so tinting it in place is safe. */
        uint8_t rt[256], gt[256], bt[256];
        int tint = shell_true_tone_lut(rt, gt, bt);
        size_t row = (size_t)(x2 - x1 + 1) * 4;
        for(int y = y1; y <= y2; y++) {
            uint8_t *dst = f->mem + (size_t)y * (size_t)f->stride +
                           (size_t)x1 * 4;
            const uint32_t *src = fb + (size_t)y * (size_t)w + (size_t)x1;
            if(tint) {
                uint32_t *d32 = (uint32_t *)dst;
                int n = x2 - x1 + 1;
                for(int i = 0; i < n; i++) {
                    uint32_t p = src[i];
                    d32[i] = (p & 0xFF000000u) |
                             ((uint32_t)rt[(p >> 16) & 255u] << 16) |
                             ((uint32_t)gt[(p >> 8) & 255u] << 8) |
                             (uint32_t)bt[p & 255u];
                }
            } else {
                memcpy(dst, src, row);
            }
        }
    }

    nv_present();
}

static void redraw(void)
{
    fb_redrawing = 1;
    vqe_display_refresh(disp);
    fb_redrawing = 0;
}

int vq_shell_view_id(void)
{
    int id = shell_screen * 1000 + vq_settings_sub;
    if(shell_screen == S_APPINFO) id += (vq_appinfo_ai + 1) * 100000;
    return id;
}

#ifndef NOVA_SHELL_HOST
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
#endif

/* ---------- shared list scrolling (org.novalinux.scrolling) ---------- */
static int app_drag, app_oy, app_y0, app_vel, app_fling;
static vqe_node_t *drag_view;
static nv_scroll_t list_scroll;
static int list_scroll_ready;
static vqe_node_t *list_scroll_view;
static int list_scroll_vp = -1, list_scroll_content = -1;
static int list_touch_active;
static int list_tap_suppressed;

static int view_max_scroll(vqe_node_t *v)
{
    if(!v) return 0;
    int m = v->content_h - v->h;
    return m < 0 ? 0 : m;
}

static void view_scroll_to(vqe_node_t *v, int pos)
{
    if(!v) return;
    int m = view_max_scroll(v);
    if(pos < 0) pos = 0;
    if(pos > m) pos = m;
    if(pos == v->scroll_y) return;
    v->scroll_y = pos;
    redraw();
}

/* Prepare the shared scrolling engine for the active VQE list view.  The
 * engine owns touch slop/axis lock, fling deceleration and touch-down
 * cancellation; view->scroll_y remains the rendering offset. */
static int list_scroll_prepare(vqe_node_t *v, int sync_offset)
{
    if(!v) return 0;
    if(!list_scroll_ready || list_scroll_view != v) {
        nv_scroll_config_t c;
        nv_scroll_config_default(&c);
        c.axis = NV_SCROLL_AXIS_VERTICAL;
        c.touch_slop = SDP(8);
        c.bounce = 0; /* VQE clamps scroll_y; direct-draw apps can enable */
        c.refresh_hz = 60;
        nv_scroll_init(&list_scroll, &c);
        list_scroll_ready = 1;
        list_scroll_view = v;
        list_scroll_vp = -1;
        list_scroll_content = -1;
        sync_offset = 1;
    }
    if(list_scroll_vp != v->h || list_scroll_content != v->content_h) {
        nv_scroll_set_metrics(&list_scroll, v->h, v->content_h);
        list_scroll_vp = v->h;
        list_scroll_content = v->content_h;
        sync_offset = 1;
    }
    if(sync_offset && !list_touch_active && !nv_scroll_is_animating(&list_scroll))
        nv_scroll_set_offset(&list_scroll, v->scroll_y);
    return 1;
}

static void app_fling_step(int dt)
{
    vqe_node_t *v = drag_view;
    if(!app_fling || !v) return;
    if(list_scroll_view != v) {
        app_fling = 0;
        return;
    }
    if(dt < 1) dt = 1;
    int before = v->scroll_y;
    (void)nv_scroll_tick(&list_scroll, dt);
    int pos = nv_scroll_offset(&list_scroll);
    if(pos != before)
        view_scroll_to(v, pos);
    if(!nv_scroll_is_animating(&list_scroll))
        app_fling = 0;
}

/* Let the input layer stream drags from the regions this screen owns:
 * the top strip on home (sheet pull), the grid on apps, and the whole
 * panel on the control sheet (tiles, sliders and pull-to-close). */
static void apply_capture(void)
{
    if(screen_off) {
        nv_capture_long_press(0);
        nv_capture_down_event(0);
        nv_capture_region(0, 0, 0, 0);
        return;
    }
    /* Control Center tiles need NV_EV_LONG while the whole sheet captures
     * drags; every other screen keeps the old silent-hold behavior. */
    nv_capture_long_press(shell_screen == S_CONTROL ? 1 : 0);
    nv_capture_down_event(shell_screen == S_APPS ||
                          shell_screen == S_SETTINGS);
    if(shell_screen == S_CONTROL) {
        /* The sheet owns the whole screen while open (including the side
         * edges) so the brightness/volume knobs near the right edge can be
         * dragged; edge-back and pull-to-close are handled in handle_event. */
        nv_capture_region(0, 0, SW(), SH());
    } else if(shell_screen == S_LOCK) {
        /* stream the unlock swipe so it reacts while the finger moves */
        nv_capture_region(0, 0, SW(), SH());
    } else if(shell_screen == S_HOME) {
        nv_capture_region(0, 0, SW(), nv_status_strip_height());
    } else if(shell_screen == S_APPS && apps_view) {
        int bx = nv_back_strip_width();
        int h = apps_view->h - nv_gesture_strip_height();
        if(h < apps_view->h / 2) h = apps_view->h;
        nv_capture_region(bx, apps_view->y, SW() - 2 * bx, h);
    } else if(shell_screen == S_SETTINGS && settings_view) {
        int bx = nv_back_strip_width();
        int h = settings_view->h - nv_gesture_strip_height();
        if(h < settings_view->h / 2) h = settings_view->h;
        nv_capture_region(bx, settings_view->y, SW() - 2 * bx, h);
    } else {
        nv_capture_region(0, 0, 0, 0);
    }
}

/* Leave the lock screen from an upward swipe; the remaining motion of that
 * same touch belongs to the unlock, not to the home screen behind it. */
static void unlock_home(void)
{
    shell_screen = S_HOME;
    unlock_swallowed = 1;
    unlock_swallowed_until = mono_ms() + 1500;
    shell_dirty = 1;
    apply_capture();
}

/* ---------- control sheet backdrop ---------- */
/* Soft violet sheet background: diagonal gradient with a highlight and a
 * darker bottom, dithered so the 8-bit buffer does not band. Built once;
 * a fixed backdrop also keeps drag frames to plain image blits. */
static uint32_t *cc_bg;
static int cc_bg_w, cc_bg_h;

const uint32_t *shell_cc_backdrop(int *w, int *h)
{
    int W = SW(), H = SH();
    if(!cc_bg || cc_bg_w != W || cc_bg_h != H) {
        free(cc_bg);
        cc_bg = (uint32_t *)malloc((size_t)W * (size_t)H * 4);
        if(!cc_bg) return NULL;
        cc_bg_w = W;
        cc_bg_h = H;

        static const int bayer[16] = {
            0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5
        };
        int grx = W * 22 / 100, gry = H * 8 / 100, grr = W * 48 / 100;
        for(int y = 0; y < H; y++) {
            uint32_t *row = cc_bg + (size_t)y * (size_t)W;
            for(int x = 0; x < W; x++) {
                int t = (x * 100 / (W > 1 ? W : 1)) * 3 / 8 +
                        (y * 100 / (H > 1 ? H : 1)) * 5 / 8;
                int r = (0x6D * (100 - t) + 0x93 * t) / 100;
                int g = (0x5D * (100 - t) + 0x86 * t) / 100;
                int b = (0xA4 * (100 - t) + 0xC8 * t) / 100;

                int dx = x - grx, dy = y - gry;
                int d2 = dx * dx + dy * dy;
                if(d2 < grr * grr) {
                    int k = (grr * grr - d2) * 40 / (grr * grr);
                    r += k;
                    g += k;
                    b += k * 4 / 5;
                }
                if(y > H * 8 / 10) {
                    int den = H / 5 > 0 ? H / 5 : 1;
                    int k = (y - H * 8 / 10) * 26 / den;
                    r -= k;
                    g -= k;
                    b -= k;
                }

                int dith = bayer[(y & 3) * 4 + (x & 3)] * 5 / 16 - 2;
                r += dith;
                g += dith;
                b += dith;
                if(r < 0) r = 0;
                else if(r > 255) r = 255;
                if(g < 0) g = 0;
                else if(g > 255) g = 255;
                if(b < 0) b = 0;
                else if(b > 255) b = 255;
                row[x] = 0xFF000000u | ((uint32_t)r << 16) |
                         ((uint32_t)g << 8) | (uint32_t)b;
            }
        }
    }
    if(w) *w = cc_bg_w;
    if(h) *h = cc_bg_h;
    return cc_bg;
}

/* ---------- control sheet pull ---------- */
static int cc_session;   /* sheet exists over the current frame */
static int cc_opening;   /* finger pulling the sheet down from home */
static int cc_dragging;  /* finger dragging the open sheet */
static int cc_anim;      /* settle animation running */
static int cc_reveal;    /* 0..sheet height */
static int cc_from, cc_to, cc_dur;
static int64_t cc_t0;
static int cc_prev_screen = S_HOME;   /* screen to restore when closing */
static int cc_app_idx = -1;   /* suspended app under the overlay, -1 = shell */
#define CC_OPEN_VEL   500   /* px/s: a flick this fast opens the shade */
#define CC_CLOSE_VEL  500   /* px/s: a flick this fast closes the shade */

/* Cached fully-open Control Center frame + opaque backdrop. Sliding the sheet
 * then becomes two row-range memcpys + present (~2-4 ms) instead of a full
 * VQE relayout/redraw (~66 ms), keeping touch drags at 60 fps. */
static uint32_t *cc_frame;
static int cc_frame_w, cc_frame_h;
static int cc_cache_gen = -1;
static int cc_shadow_split = -1;   /* last reveal composed into shadow */
static int cc_shadow_gen = -1;

static int cc_cache_valid(void)
{
    return cc_frame && cc_frame_w == SW() && cc_frame_h == SH() &&
           cc_cache_gen == vq_cc_generation();
}

static void cc_cache_drop(void)
{
    cc_cache_gen = -1;
    cc_shadow_gen = -1;
    cc_shadow_split = -1;
}

static void cc_cache_capture(void)
{
    int w = SW(), h = SH();
    if(w <= 0 || h <= 0) return;
    if(!cc_frame || cc_frame_w != w || cc_frame_h != h) {
        free(cc_frame);
        cc_frame = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        cc_frame_w = cc_frame ? w : 0;
        cc_frame_h = cc_frame ? h : 0;
    }
    if(!cc_frame) {
        cc_cache_gen = -1;
        return;
    }
    memcpy(cc_frame, shadow, (size_t)w * (size_t)h * 4);
    cc_cache_gen = vq_cc_generation();
    cc_shadow_gen = cc_cache_gen;
    cc_shadow_split = h;
}

/* Render the full-open sheet once offscreen (without flushing to DRM) so the
 * cache is complete regardless of the current reveal. */
static void cc_cache_build(void)
{
    int w = SW(), h = SH();
    if(w <= 0 || h <= 0) return;
    if(!cc_frame || cc_frame_w != w || cc_frame_h != h) {
        free(cc_frame);
        cc_frame = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        cc_frame_w = cc_frame ? w : 0;
        cc_frame_h = cc_frame ? h : 0;
    }
    if(!cc_frame) {
        cc_cache_gen = -1;
        return;
    }
    int top = 0, ph = 0, opa = 0;
    vq_cc_geometry(&top, &ph, &opa);
    int saved = cc_reveal;
    vqe_display_set_flush(disp, NULL, NULL);
    vq_cc_set_reveal(ph);
    vqe_display_refresh(disp);
    vqe_display_set_flush(disp, present, NULL);
    memcpy(cc_frame, shadow, (size_t)w * (size_t)h * 4);
    cc_frame_w = w;
    cc_frame_h = h;
    cc_cache_gen = vq_cc_generation();
    /* shadow already holds the full-open render, so the first partial frame
     * only has to restore the backdrop below the new edge. */
    cc_shadow_gen = cc_cache_gen;
    cc_shadow_split = h;
    cc_reveal = saved;
    vq_cc_set_reveal(saved);
}

static int cc_present_reveal(int reveal)
{
    if(!cc_cache_valid()) return 0;
    int w = SW(), h = SH();
    int top = 0, ph = 0, opa = 0;
    vq_cc_geometry(&top, &ph, &opa);
    if(reveal < 0) reveal = 0;
    if(reveal > ph) reveal = ph;
    int split = top + reveal;
    if(split < 0) split = 0;
    if(split > h) split = h;
    vqe_area_t area = { 0, 0, w - 1, h - 1 };
    if(split >= h) {
        /* Fully open: present the cached frame directly (one fb copy). */
        cc_shadow_gen = -1;
        present(NULL, &area, cc_frame);
        return 1;
    }
    int bw = 0, bh = 0;
    const uint32_t *base = vq_cc_base_pixels(&bw, &bh);
    if(!base || bw != w || bh != h) return 0;
    if(cc_shadow_gen != cc_cache_gen || cc_shadow_split < 0 ||
       cc_shadow_split > h) {
        /* First partial frame: compose the whole canvas once. */
        if(split > 0)
            memcpy(shadow, cc_frame, (size_t)split * (size_t)w * 4);
        memcpy(shadow + (size_t)split * (size_t)w,
               base + (size_t)split * (size_t)w,
               (size_t)(h - split) * (size_t)w * 4);
        cc_shadow_split = split;
        cc_shadow_gen = cc_cache_gen;
    } else if(split > cc_shadow_split) {
        /* Sheet grew: expose cc_frame rows below the previous edge. */
        memcpy(shadow + (size_t)cc_shadow_split * (size_t)w,
               cc_frame + (size_t)cc_shadow_split * (size_t)w,
               (size_t)(split - cc_shadow_split) * (size_t)w * 4);
        cc_shadow_split = split;
    } else if(split < cc_shadow_split) {
        /* Sheet retracted: restore backdrop rows above the new edge. */
        memcpy(shadow + (size_t)split * (size_t)w,
               base + (size_t)split * (size_t)w,
               (size_t)(cc_shadow_split - split) * (size_t)w * 4);
        cc_shadow_split = split;
    }
    present(NULL, &area, shadow);
    return 1;
}

static void cc_build_and_show(int reveal)
{
    int ph = vq_cc_height();
    if(reveal < 0) reveal = 0;
    if(reveal > ph) reveal = ph;
    if(!cc_cache_valid()) cc_cache_build();
    cc_reveal = reveal;
    vq_cc_set_reveal(reveal);
    if(!cc_present_reveal(reveal)) redraw();
}

static void cc_fast_slider_changed(int id, int pct)
{
    if(cc_cache_valid() &&
       vq_cc_slider_fast_update(id, pct, cc_frame, cc_frame_w, cc_frame_h) &&
       cc_present_reveal(cc_reveal))
        return;
    redraw();
}

static void cc_set(int reveal)
{
    int h = vq_cc_height();
    if(reveal < 0) reveal = 0;
    if(reveal > h) reveal = h;
    cc_reveal = reveal;
    vq_cc_set_reveal(reveal);
    if(!cc_present_reveal(reveal)) redraw();
}

static void cc_begin(int reveal)
{
    if(shell_screen != S_CONTROL)
        cc_prev_screen = shell_screen;
    /* Opened from a shell screen: the violet gradient backdrop is used, not
     * a leftover app snapshot. */
    cc_app_idx = -1;
    vq_cc_backdrop_clear();
    shell_cc_backdrop(NULL, NULL);
    cc_session = 1;
    cc_opening = 0;
    cc_dragging = 0;
    cc_anim = 0;
    shell_screen = S_CONTROL;
    shell_rebuild();
    cc_build_and_show(reveal);
    apply_capture();
}

static void cc_settle(int to)
{
    int h = vq_cc_height();
    if(to < 0) to = 0;
    if(to > h) to = h;
    cc_from = cc_reveal;
    cc_to = to;
    cc_t0 = mono_ms();
    cc_dur = 200;
    cc_anim = 1;
}

static void cc_anim_step(void)
{
    if(!cc_anim) return;
    int el = (int)(mono_ms() - cc_t0);
    if(el >= cc_dur) {
        cc_anim = 0;
        cc_reveal = cc_to;
        vq_cc_set_reveal(cc_to);
        if(cc_to == 0) {
            cc_session = 0;
            cc_opening = 0;
            cc_dragging = 0;
            int app = cc_app_idx;
            cc_app_idx = -1;
            if(app >= 0 && shell_job_stopped_app(app)) {
                /* Overlay dismissed: bring the app that was under the sheet
                 * straight back (its process/state were never closed). The
                 * final frame shows the opaque backdrop until it resumes. */
                if(!cc_present_reveal(0)) redraw();
                shell_launch_no_anim = 1;
                pending_launch = app;
                shell_dirty = 0;
                return;
            }
            vq_cc_backdrop_clear();
            cc_cache_drop();
            int back = cc_prev_screen;
            if(back == S_CONTROL || back < S_LOCK || back > S_PHONE)
                back = S_HOME;
            shell_screen = back;
            shell_dirty = 1;
            apply_capture();
            redraw();
            return;
        }
        if(!cc_present_reveal(cc_to)) redraw();
        return;
    }
    float t = (float)el / (float)cc_dur;
    float u = 1.0f - t;
    float e = 1.0f - u * u * u;
    int r = cc_from + (int)((float)(cc_to - cc_from) * e);
    cc_reveal = r;
    vq_cc_set_reveal(r);
    if(!cc_present_reveal(r)) redraw();
}

static void cc_open_now(void)
{
    if(shell_screen == S_CONTROL && !cc_anim) return;
    if(shell_screen != S_CONTROL || !cc_session)
        cc_begin(shell_screen == S_CONTROL ? cc_reveal : 0);
    cc_settle(vq_cc_height());
}

static int vol_drag_pending; /* CC slider changed state; push mixer on drop */

static void volume_from_x(int x, int apply)
{
    int v = (x - vol_x) * 100 / (vol_w > 1 ? vol_w : 1);
    if(v < 0) v = 0;
    if(v > 100) v = 100;
    int s = nv_volume_selected_stream();
    if(v == nv_volume_stream_level(s)) {
        if(apply && vol_drag_pending) vol_drag_pending = 0;
        return;
    }
    /* The CC slider is the visible indicator while dragging; persist to the
     * central state on every move and push the mixer on release (avoid
     * forking volume-set/tinymix for every touch sample). */
    shell_volume = nv_volume_set_stream_ex(s, v, apply ? NV_VOL_SET_APPLY : 0);
    vol_drag_pending = apply ? 0 : 1;
    vq_cc_slider_set(1, shell_volume);
    cc_fast_slider_changed(1, shell_volume);
}

static void volume_commit_drag(void)
{
    if(!vol_drag_pending) return;
    vol_drag_pending = 0;
    int s = nv_volume_selected_stream();
    nv_volume_set_stream_ex(s, shell_volume, NV_VOL_SET_APPLY);
}

static void brightness_from_x(int x)
{
    int v = 40 + (x - bright_x) * (4095 - 40) / (bright_w > 1 ? bright_w : 1);
    if(v < 40) v = 40;
    if(v > 4095) v = 4095;
    if(v == shell_bright) return;
    shell_set_brightness(v);
    int pct = (shell_bright - 40) * 100 / (4095 - 40);
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    vq_cc_slider_set(0, pct);
    cc_fast_slider_changed(0, pct);
}

static int y_in_band(int y, int top, int h)
{
    return y >= top - SDP(6) && y < top + h + SDP(6);
}

/* A slider gesture must start over that slider's card, not merely at the
 * same height somewhere else on the sheet (landscape puts tiles beside the
 * sliders, so a y-only test would hijack taps on those tiles). */
static int slider_hit(int x, int y, int sx, int sy, int sw, int sh)
{
    return y_in_band(y, sy, sh) &&
           x >= sx - SDP(56) && x < sx + sw + SDP(18);
}

static void go(int screen)
{
    if(shell_screen == screen) return;
    if(screen == S_CONTROL) {
        if(shell_screen != S_CONTROL)
            cc_prev_screen = shell_screen;
        cc_session = 1;
    } else {
        cc_session = 0;
        cc_opening = 0;
        cc_dragging = 0;
        cc_anim = 0;
    }
    shell_screen = screen;
    if(screen == S_SETTINGS) vq_settings_sub = 0;
    shell_dirty = 1;
}

static void gesture(int g)
{
    if(vq_faceid_gate_active()) {
        if(g == NV_GESTURE_BACK) vq_faceid_gate_cancel();
        return;
    }
    if(shell_screen == S_OOBE) {
        if(g == NV_GESTURE_BACK) vq_oobe_back();
        return;
    }
    if(shell_screen == S_LOCK && vq_lock_pin_set()) return;
    if(shell_screen == S_HOME && vq_home_edit_active() &&
       g == NV_GESTURE_BACK) {
        vq_home_edit_exit();
        return;
    }
    if(shell_screen == S_SETTINGS && vq_oobe_wifi &&
       (g == NV_GESTURE_BACK || g == NV_GESTURE_HOME)) {
        vq_oobe_wifi = 0;
        shell_screen = S_OOBE;
        shell_dirty = 1;
        return;
    }
    /* A scroll gesture on a scrollable settings/app-info page scrolls the
     * list instead of leaving the screen. */
    if(g == NV_GESTURE_SCROLL_UP || g == NV_GESTURE_SCROLL_DOWN) {
        vqe_node_t *v = shell_screen == S_SETTINGS ? settings_view :
                        shell_screen == S_APPINFO ? appinfo_view : NULL;
        if(v) {
            int dir = g == NV_GESTURE_SCROLL_UP ? 1 : -1;
            view_scroll_to(v, v->scroll_y + dir * SH() / 2);
            return;
        }
    }
    switch(g) {
    case NV_GESTURE_HOME:
        go(S_HOME);   /* bottom-edge swipe up also unlocks */
        break;
    case NV_GESTURE_RECENTS:
        go(shell_screen == S_LOCK ? S_HOME : S_RECENTS);
        break;
    case NV_GESTURE_NOTIF:
        cc_open_now();
        break;
    case NV_GESTURE_APP_SWITCH:
        /* Edge swipe inward and hold: app switcher, nothing is killed. */
        go(S_RECENTS);
        break;
    case NV_GESTURE_APP_NEXT:
        if(shell_screen == S_RECENTS) {
            vq_rec_page++;
            shell_dirty = 1;
        }
        break;
    case NV_GESTURE_APP_PREV:
        if(shell_screen == S_RECENTS) {
            if(vq_rec_page > 0) vq_rec_page--;
            shell_dirty = 1;
        }
        break;
    case NV_GESTURE_SCROLL_UP:
        if(shell_screen == S_LOCK) go(S_HOME);
        else if(shell_screen == S_HOME) go(S_APPS);
        else if(shell_screen == S_CONTROL) cc_settle(0);
        break;
    case NV_GESTURE_SCROLL_DOWN:
        if(shell_screen == S_HOME) cc_open_now();
        else if(shell_screen != S_LOCK) go(S_HOME);
        break;
    case NV_GESTURE_BACK:
        if(shell_screen == S_CONTROL) cc_settle(0);
        else if(shell_screen == S_SETTINGS) {
            if(vq_settings_sub)
                vq_settings_sub = vq_faceid_settings_parent(vq_settings_sub);
            else {
                int to = vq_settings_from;
                if(to == S_SETTINGS || to == S_LOCK) to = S_HOME;
                go(to);
            }
            shell_dirty = 1;
        }
        else if(shell_screen != S_HOME && shell_screen != S_LOCK) go(S_HOME);
        break;
    case NV_GESTURE_PAGE_NEXT:
        if(shell_screen == S_HOME) {
            int pages = vq_home_pages();
            if(home_page + 1 < pages) { home_page++; shell_dirty = 1; }
        } else if(shell_screen == S_CONTROL) {
            vq_cc_page_step(1);
        } else if(shell_screen == S_RECENTS) {
            vq_rec_page++;
            shell_dirty = 1;
        }
        break;
    case NV_GESTURE_PAGE_PREV:
        if(shell_screen == S_HOME && home_page > 0) {
            home_page--;
            shell_dirty = 1;
        } else if(shell_screen == S_CONTROL) {
            vq_cc_page_step(-1);
        } else if(shell_screen == S_RECENTS) {
            if(vq_rec_page > 0) vq_rec_page--;
            shell_dirty = 1;
        }
        break;
    default:
        break;
    }
}

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#ifndef NOVA_SHELL_HOST
static void debug_poll(void);

/* Rebuild + refresh each screen N times, then a scroll pass, and write the
 * measured per-frame cost to /opt/state/debug/perf.txt. */
static void debug_perf(void)
{
    static const int screens[] = { S_HOME, S_APPS, S_CONTROL, S_RECENTS, S_SETTINGS };
    static const char *names[] = { "home", "apps", "control", "recents", "settings" };
    enum { N = 10 };
    FILE *o = fopen("/opt/state/debug/perf.txt", "w");
    if(!o) return;
    int saved = shell_screen;

    for(int s = 0; s < 5; s++) {
        shell_screen = screens[s];
        int64_t tr0 = mono_ms();
        shell_rebuild();
        int64_t trb = mono_ms() - tr0;
        if(apps_view) apps_view->scroll_y = 0;
        redraw();
        int64_t t0 = mono_ms();
        for(int i = 0; i < N; i++) redraw();
        int64_t dt = mono_ms() - t0;
        fprintf(o, "%s %.2f rebuild %.2f\n", names[s], (double)dt / N,
                (double)trb);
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

static void debug_cmd(const char *cmd)
{
    if(!strncmp(cmd, "perf", 4)) {
        debug_perf();
        return;
    }
    if(!strncmp(cmd, "proftime", 8)) {
        static const char *kn[] = { "plain", "label", "bar", "slider",
                                    "switch", "check", "arc", "chart",
                                    "textarea", "picker", "image", "path",
                                    "c-fill", "c-rectS", "c-rectB", "c-img" };
        shell_rebuild();
        redraw();
        vqe_prof_reset();
        vqe_prof_enable(1);
        redraw();
        vqe_prof_enable(0);
        FILE *o = fopen("/opt/state/debug/prof.txt", "w");
        if(o) {
            for(int k = 0; k < 16; k++) {
                int64_t us = 0;
                uint64_t n = 0;
                vqe_prof_get(k, &us, &n);
                if(n) fprintf(o, "%s %lldus %llu\n", kn[k],
                               (long long)us, (unsigned long long)n);
            }
            for(int i = 0; i < 10; i++) {
                int64_t us = 0;
                int32_t w = 0, h = 0, kind = 0, img = 0;
                int32_t opa = 0, rad = 0;
                vqe_prof_slow_get(i, &us, &w, &h, &kind, &img);
                vqe_prof_slow_get2(i, &opa, &rad);
                if(us > 0)
                    fprintf(o, "slow %dx%d kind=%d img=%d opa=%d r=%d %lldus\n",
                            w, h, kind, img, opa, rad, (long long)us);
            }
            for(int c = 0; c < 8; c++) {
                char p[80];
                snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d"
                         "/cpufreq/scaling_cur_freq", c);
                FILE *f = fopen(p, "r");
                if(f) {
                    int v = 0;
                    if(fscanf(f, "%d", &v) == 1)
                        fprintf(o, "freq%d %d\n", c, v);
                    fclose(f);
                }
            }
            fclose(o);
        }
        shell_toast("prof done");
        shell_dirty = 1;
        return;
    }
    if(!strncmp(cmd, "flush ", 6)) {
        int on = !strcmp(cmd + 6, "on");
        vqe_display_set_flush(disp, on ? present : NULL, NULL);
        shell_toast(on ? "flush on" : "flush off");
        shell_dirty = 1;
        return;
    }
    if(!strncmp(cmd, "swipehold", 9)) {
        /* Synthetic bottom-edge swipe that stops past the commit distance and
         * rests for 400 ms: exercises the real NovaGesture engine. */
        if(shell_screen != S_HOME) go(S_HOME);
        long long t = mono_ms();
        int x = SW() / 2, y0 = SH() - SDP(10);
        int commit = ng_commit_distance(NG_ZONE_BOTTOM);
        if(commit <= 0) commit = 260;
        int ytop = y0 - commit * 3 / 2;
        ng_begin(x, y0, t, 1);
        for(int i = 1; i <= 10; i++)
            ng_move(x, y0 + (ytop - y0) * i / 10, t + 20 * i);
        int k = ng_end(x, ytop, t + 200 + 400);
        {
            FILE *gl = fopen("/opt/state/debug/gest.log", "a");
            if(gl) {
                fprintf(gl, "swipehold k=%d zone=%d from=%d,%d to=%d,%d\n", k,
                        ng_zone(), x, y0, x, ytop);
                fclose(gl);
            }
        }
        if(k == NG_RECENTS) gesture(NV_GESTURE_RECENTS);
        else if(k == NG_HOME) gesture(NV_GESTURE_HOME);
        else shell_toast("swipehold: gesture=%d", k);
        shell_dirty = 1;
        return;
    }
    if(!strncmp(cmd, "tap ", 4)) {
        int x = 0, y = 0;
        if(sscanf(cmd + 4, "%d %d", &x, &y) == 2)
            handle_event(NV_EV_TAP, x, y);
        return;
    }
    if(!strncmp(cmd, "scroll ", 7)) {
        int dy = 0;
        if(sscanf(cmd + 7, "%d", &dy) == 1) {
            vqe_node_t *v = shell_screen == S_APPS ? apps_view
                                                   : settings_view;
            if(v) view_scroll_to(v, v->scroll_y + dy);
            FILE *o = fopen("/opt/state/debug/scroll.txt", "w");
            if(o) {
                if(v)
                    fprintf(o, "scroll=%d content=%d h=%d\n",
                            v->scroll_y, v->content_h, v->h);
                else
                    fprintf(o, "scroll=no-view\n");
                fclose(o);
            }
        }
        return;
    }
    if(!strncmp(cmd, "key ", 4)) {
        int c = 0;
        if(sscanf(cmd + 4, "%d", &c) == 1) {
            if(c == 114 || c == 115) {
                /* synthetic volume keys bypass nv_poll, so drive the
                 * shared HUD directly here (real keys are intercepted
                 * inside nv_poll for every app) */
                nv_volume_key(c, 1);
                nv_volume_key(c, 0);
                shell_volume = nv_volume_stream_level(nv_volume_selected_stream());
                shell_volume_sync(shell_volume);
                if(shell_screen == S_CONTROL) {
                    nv_volume_set_override(nv_volume_selected_stream());
                    vq_cc_slider_set(1, shell_volume);
                    cc_fast_slider_changed(1, shell_volume);
                }
                shell_dirty = 1;
                return;
            }
            handle_event(NV_EV_KEY, c, 0);
        }
        return;
    }
    if(!strcmp(cmd, "volexpand")) {
        nv_volume_expand();
        shell_dirty = 1;
        return;
    }
    if(!strcmp(cmd, "usbsheet")) {
        vq_usb_open_sheet();
        return;
    }
    if(!strcmp(cmd, "usbrsa")) {
        vq_usb_open_rsa();
        return;
    }
    if(!strncmp(cmd, "long ", 5)) {
        int x = 0, y = 0;
        if(sscanf(cmd + 5, "%d %d", &x, &y) == 2)
            handle_event(NV_EV_LONG, x, y);
        return;
    }
    if(!strncmp(cmd, "drag ", 5)) {
        int x = 0, y = 0;
        if(sscanf(cmd + 5, "%d %d", &x, &y) == 2)
            handle_event(NV_EV_DRAG, x, y);
        return;
    }
    if(!strncmp(cmd, "drop ", 5)) {
        int x = 0, y = 0;
        if(sscanf(cmd + 5, "%d %d", &x, &y) == 2)
            handle_event(NV_EV_DROP, x, y);
        return;
    }
    if(!strncmp(cmd, "sub ", 4)) {
        int v = 0;
        if(sscanf(cmd + 4, "%d", &v) == 1) {
            vq_settings_sub = v;
            shell_screen = S_SETTINGS;
            shell_dirty = 1;
        }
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
        else if(!strcmp(s, "phone")) vq_phone_open();
        else if(!strcmp(s, "oobe")) vq_oobe_begin();
        return;
    }
    if(!strcmp(cmd, "oobe")) {
        unlink("/opt/state/oobe_done");
        vq_oobe_begin();
        shell_dirty = 1;
        return;
    }
    if(!strcmp(cmd, "rotate")) {
        extern void shell_rotate(void);
        shell_rotate();
        shell_dirty = 1;
        return;
    }
    if(!strcmp(cmd, "state")) {
        FILE *o = fopen("/opt/state/debug/state.txt", "w");
        if(o) {
            fprintf(o, "screen=%d apps=%d\n", shell_screen, napps);
            fprintf(o, "oobe=%d step=%d lp=%d\n", vq_oobe_active(),
                    vq_oobe_step(), vq_lock_pin_set());
            for(int i = 0; i < napps; i++)
                fprintf(o, "%d %s %.40s %s\n", i, apps[i].id,
                        apps[i].name, apps[i].exec);
            extern int vq_settings_sub, vq_settings_from;
            fprintf(o, "settings_sub=%d from=%d rot=%d off=%d\n",
                    vq_settings_sub, vq_settings_from, nv_rotation(),
                    screen_off);
            extern void vq_kb_metrics(int *, int *, int *, int *);
            int kx0 = 0, kw = 0, ktop = 0, kh = 0;
            vq_kb_metrics(&kx0, &kw, &ktop, &kh);
            fprintf(o, "kb x0=%d w=%d top=%d keyh=%d\n", kx0, kw, ktop, kh);
            if(settings_view)
                fprintf(o, "settings_scroll=%d content=%d h=%d\n",
                        settings_view->scroll_y, settings_view->content_h,
                        settings_view->h);
            if(apps_view)
                fprintf(o, "apps_scroll=%d content=%d h=%d\n",
                        apps_view->scroll_y, apps_view->content_h,
                        apps_view->h);
            int cgx = 0, cgy = 0, cgw = 0, cgh = 0, ccw = 0, cch = 0;
            int cpg = 0, cpgs = 0, ced = 0;
            vq_cc_debug_geom(&cgx, &cgy, &cgw, &cgh, &ccw, &cch,
                             &cpg, &cpgs, &ced);
            fprintf(o, "cc grid=%d,%d,%d,%d cell=%d,%d page=%d pages=%d edit=%d\n",
                    cgx, cgy, cgw, cgh, ccw, cch, cpg, cpgs, ced);
            fclose(o);
        }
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
            last_input_ms = mono_ms();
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
        if(!drawn) return;
        unlink("/opt/state/debug/want_frame");
        int w = SW(), h = SH();
        /* drawn is the VQE shadow canvas; its rows are exactly w wide, unlike
         * the DRM buffer whose pitch is 64-byte aligned. */
        int stride = w;
        if(stride < w) stride = w;
        const uint32_t *src = drawn;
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
    if(vq_shield_active()) {
        if(ev == NV_EV_TAP)
            vq_shield_tap(x, y);
        return;
    }
    if(vq_faceid_gate_active()) {
        if(ev == NV_EV_TAP) {
            shell_tap_x = x;
            shell_tap_y = y;
            vq_faceid_gate_tap(x, y);
        } else if(ev == NV_EV_GESTURE &&
                  nv_gesture_kind() == NV_GESTURE_BACK) {
            vq_faceid_gate_cancel();
        }
        return;
    }
    if(vq_dt_active()) {
        if(ev == NV_EV_TAP) {
            if(vq_dt_tap(x, y)) shell_dirty = 1;
        } else if(ev == NV_EV_GESTURE &&
                  nv_gesture_kind() == NV_GESTURE_BACK) {
            vq_dt_back();
        }
        return;
    }
    if(vq_dlg_active()) {
        if(ev == NV_EV_TAP) {
            shell_tap_x = x;
            shell_tap_y = y;
            vqe_input_pointer(disp, x, y, true);
            vqe_input_pointer(disp, x, y, false);
            shell_dirty = 1;
        } else if(ev == NV_EV_GESTURE &&
                  nv_gesture_kind() == NV_GESTURE_BACK) {
            vq_dlg_close();
        }
        return;
    }
    if(vq_app_menu_active()) {
        if(ev == NV_EV_TAP) {
            shell_tap_x = x;
            shell_tap_y = y;
            vqe_input_pointer(disp, x, y, true);
            vqe_input_pointer(disp, x, y, false);
            shell_dirty = 1;
        } else if(ev == NV_EV_GESTURE &&
                  nv_gesture_kind() == NV_GESTURE_BACK) {
            vq_app_menu_close();
        }
        return;
    }
    if(ev == NV_EV_TAP) {
        {
            vqe_node_t *fbn = vq_root() ?
                              vqe_node_hit(vq_root(), x, y) : NULL;
            if(fbn)
                vq_feedback_tap(fbn, x, y, (uint32_t)mono_ms(),
                                vq_shell_view_id());
        }
        if(shell_screen == S_APPS) {
            vqe_node_t *hit = vq_root() ? vqe_node_hit(vq_root(), x, y) : NULL;
            FILE *th = fopen("/opt/state/debug/taphit", "a");
            if(th) {
                fprintf(th, "tap=%d,%d hit=%p kind=%d rect=%d,%d,%d,%d click=%d\n",
                        x, y, (void *)hit, hit ? hit->kind : -1,
                        hit ? hit->x : -1, hit ? hit->y : -1,
                        hit ? hit->w : -1, hit ? hit->h : -1,
                        hit ? ((hit->flags & VQE_FLAG_CLICKABLE) ? 1 : 0) : -1);
                fclose(th);
            }
        }
        if(shell_screen == S_APPS || shell_screen == S_SETTINGS) {
            if(list_touch_active) {
                nv_scroll_touch_cancel(&list_scroll);
                list_touch_active = 0;
                app_drag = 0;
            }
            if(list_tap_suppressed) {
                list_tap_suppressed = 0;
                return;
            }
        }
        if(vq_usb_tap(x, y))
            return;
        if(vq_clip_picker_active()) {
            vq_clip_picker_tap(x, y);
            shell_dirty = 1;
            return;
        }
        unlock_swallowed = 0;
        if(shell_screen == S_PHONE) {
            vq_phone_tap(x, y);
            return;
        }
        if(shell_screen == S_OOBE) {
            vq_oobe_tap(x, y);
            return;
        }
        if(shell_screen == S_SETTINGS && vq_faceid_pin_active()) {
            if(vq_faceid_pin_tap(x, y)) {
                shell_dirty = 1;
                return;
            }
        }
        if(shell_screen == S_LOCK && vq_lock_pin_set()) {
            if(vq_faceid_lock_tap(x, y)) return;
            int r = vq_lock_pin_tap(x, y);
            if(r == 2) unlock_home();
            if(r) return;
        }
        if(shell_screen == S_CONTROL) {
            /* Ignore touches on the clipped/off-screen part of the sheet. */
            if(cc_anim || !vq_cc_touchable(x, y)) return;
            if(vq_cc_edit_active()) {
                /* Edit mode: taps on tiles do nothing; Xong or an outside tap
                 * leaves jiggle mode (Home Screen edit semantics). */
                if(vq_cc_edit_done_hit(x, y) || !vq_cc_grid_hit(x, y))
                    vq_cc_edit_exit();
                return;
            }
            if(slider_hit(x, y, bright_x, bright_y, bright_w, bright_h)) {
                brightness_from_x(x);
                return;
            }
            if(slider_hit(x, y, vol_x, vol_y, vol_w, vol_h)) {
                volume_from_x(x, 1);
                return;
            }
        }
        if(shell_screen == S_FOLDER &&
           (vq_folder_pin_active() || vq_folder_rename_active())) {
            static int was_pin;
            int pin_now = !vq_folder_rename_active() && vq_folder_pin_active();
            if(pin_now && !was_pin)
                vq_folder_kb_reset_pin();
            was_pin = pin_now;
            int page = vq_folder_kb_page();
            struct kb_geo kg;
            kb_layout(page, SDP(24), vq_folder_rename_active() ? 1 : 0, &kg);
            if(y >= kg.y) {
                if(vq_folder_rename_active() && kg.tool_h > 0 &&
                   y < kg.row_y0) {
                    int tool = vq_kb_tool_hit(&kg, x, y);
                    if(tool == 5)
                        vq_clip_picker_open(vq_folder_clip_apply);
                    else if(tool == 6)
                        vq_kb_voice_toggle();
                    shell_dirty = 1;
                    return;
                }
                const struct kb_key *k = kb_hit(&kg, page, x, y);
                if(k)
                    vq_folder_kb_key(k);
                return;
            }
        }
        if(shell_screen == S_HOME && vq_home_edit_active()) {
            if(vq_home_edit_done_hit(x, y) ||
               (vq_icon_at(x, y) < 0 && vq_folder_at(x, y) < 0))
                vq_home_edit_exit();
            return;
        }
        shell_tap_x = x;
        shell_tap_y = y;
        anim_clear_origin();
        vqe_input_pointer(disp, x, y, true);
        vqe_input_pointer(disp, x, y, false);
        if(vq_ctx_open) {
            /* Tapped outside the menu: the scrim already dismissed itself. */
            vq_ctx_open = 0;
            shell_dirty = 1;
        }
        /* Double tap on empty home space locks the panel. */
        if(shell_screen == S_HOME && !vq_ctx_open &&
           nv_read_int("/opt/state/home_dtap", 0) &&
           !vqe_node_hit(vq_root(), x, y)) {
            int64_t nowm = mono_ms();
            {
                FILE *dl = fopen("/opt/state/debug/dtap.log", "a");
                if(dl) {
                    fprintf(dl, "home tap x=%d y=%d gap=%lld ybot=%d\n",
                            x, y, (long long)(last_empty_tap ?
                            nowm - last_empty_tap : -1),
                            SH() - nv_gesture_strip_height());
                    fclose(dl);
                }
            }
            if(last_empty_tap && nowm - last_empty_tap < 400 &&
               abs(x - last_empty_x) < SDP(40) &&
               abs(y - last_empty_y) < SDP(40)) {
                screen_off = 1;
                nv_backlight(0);
                last_empty_tap = 0;
            } else {
                last_empty_tap = nowm;
                last_empty_x = x;
                last_empty_y = y;
            }
        }
    }
    else if(ev == NV_EV_LONG) {
        if(shell_screen == S_HOME) {
            int ws = vq_widget_folder_slot_at(x, y);
            if(ws >= 0) {
                home_press_wid = ws;
                home_press_x = x;
                home_press_y = y;
                home_press_moved = 0;
                shell_vibrate(10);
                return;
            }
            int ai = vq_icon_at(x, y);
            FILE *df = fopen("/opt/state/debug/longhit", "w");
            if(df) {
                fprintf(df, "ai=%d x=%d y=%d\n", ai, x, y);
                fclose(df);
            }
            if(ai >= 0) {
                home_press_ai = ai;
                home_press_x = x;
                home_press_y = y;
                home_press_moved = 0;
                shell_vibrate(10);
                return;
            }
            /* Folder tile or empty space: context menu. */
            vq_home_long(x, y);
            return;
        }
        if(shell_screen == S_APPS) {
            vq_home_long(x, y);
            return;
        }
        if(shell_screen != S_CONTROL) return;
        if(cc_anim || !vq_cc_touchable(x, y)) return;
        /* Holding a feature tile enters jiggle/edit mode; movement then
         * drags that tile (handled by NV_EV_DRAG below). */
        vq_cc_long_press(x, y);
    }
    else if(ev == NV_EV_DOWN) {
        if((shell_screen == S_APPS && apps_view) ||
           (shell_screen == S_SETTINGS && settings_view)) {
            vqe_node_t *v = shell_screen == S_APPS ? apps_view : settings_view;
            list_scroll_prepare(v, 1);
            int was_anim = app_fling || nv_scroll_is_animating(&list_scroll);
            if(nv_scroll_touch_down(&list_scroll, x, y, mono_ms())) {
                list_touch_active = 1;
                list_tap_suppressed = was_anim ? 1 : 0;
                app_fling = 0;   /* touch_down already cancelled the fling */
                app_drag = 0;
                drag_view = v;
            } else {
                list_touch_active = 0;
                list_tap_suppressed = 0;
            }
        }
    }
    else if(ev == NV_EV_DRAG) {
        int ox = 0, oy = 0;
        nv_drag_origin(&ox, &oy);

        /* A held home icon turns into a drag of that icon. */
        if(home_press_wid >= 0) {
            int ddx = x - home_press_x, ddy = y - home_press_y;
            if(!home_press_moved &&
               ddx * ddx + ddy * ddy > SDP(16) * SDP(16)) {
                home_press_moved = 1;
                vq_widget_drag_begin(home_press_wid, x, y);
            } else if(home_press_moved) {
                vq_widget_drag_move(x, y);
            }
            return;
        }
        if(home_press_ai >= 0) {
            int ddx = x - home_press_x, ddy = y - home_press_y;
            if(!home_press_moved &&
               ddx * ddx + ddy * ddy > SDP(16) * SDP(16)) {
                home_press_moved = 1;
                home_drag_begin(home_press_ai, x, y);
            } else if(home_press_moved) {
                home_drag_move(x, y);
            }
            return;
        }

        if(unlock_swallowed) {
            if(mono_ms() < unlock_swallowed_until) return;
            unlock_swallowed = 0;
        }
        if(shell_screen == S_LOCK) {
            if(vq_lock_pin_set()) return;
            if(oy - y >= SDP(48)) unlock_home();
            return;
        }
        if(cc_opening) {
            cc_set((y - oy) - 8);
            return;
        }
        if(shell_screen == S_CONTROL) {
            if(!vq_cc_touchable(ox, oy)) return;
            if(vq_cc_press_active()) {
                vq_cc_press_move(x, y);
                return;
            }
            int dx = x - ox, dy = y - oy;
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            /* In edit mode a tile can be dragged immediately without waiting
             * for another long-press (Home jiggle behavior). */
            if(vq_cc_edit_active() &&
               vq_cc_edit_drag_handle(ox, oy, x, y))
                return;
            /* Side-edge Back takes priority over sliders: in landscape the
             * full-width slider rows can overlap the Back strip, but a swipe
             * that starts within the edge zone and travels past the commit
             * distance must always close the sheet (rules 1 & 2). */
            int edge = nv_back_strip_width();
            int cm = ng_commit_distance(NG_ZONE_LEFT);
            if(cm <= 0) cm = 220;
            if(adx >= cm && adx > 2 * ady &&
               (ox < edge || ox >= SW() - edge)) {
                cc_dragging = 0;
                cc_settle(0);
                return;
            }
            if(!cc_anim && slider_hit(ox, oy, bright_x, bright_y,
                                      bright_w, bright_h)) {
                brightness_from_x(x);
                return;
            }
            if(!cc_anim && slider_hit(ox, oy, vol_x, vol_y,
                                      vol_w, vol_h)) {
                volume_from_x(x, 0);
                return;
            }
            if(vq_cc_swipe_drag(ox, oy, x, y))
                return;
            if(cc_anim) return;
            cc_dragging = 1;
            cc_set(vq_cc_height() + dy);
        }
        else if(shell_screen == S_HOME && !cc_anim) {
            int dx = x - ox, dy = y - oy;
            int adx = dx < 0 ? -dx : dx;
            if(dy > 8 && dy > adx) {
                if(!cc_session) cc_begin(dy - 8);
                else cc_set(dy - 8);
                cc_opening = 1;
            }
        }
        else if((shell_screen == S_APPS && apps_view) ||
                (shell_screen == S_SETTINGS && settings_view)) {
            vqe_node_t *v = shell_screen == S_APPS ? apps_view : settings_view;
            if(!list_touch_active) {
                /* Fallback when no NV_EV_DOWN was delivered: synthesize the
                 * down at the gesture origin, then feed the current point. */
                list_scroll_prepare(v, 1);
                if(nv_scroll_touch_down(&list_scroll, ox, oy, mono_ms())) {
                    list_touch_active = 1;
                    app_fling = 0;
                    drag_view = v;
                }
            }
            if(list_touch_active) {
                int before = v->scroll_y;
                (void)nv_scroll_touch_move(&list_scroll, x, y, mono_ms());
                int pos = nv_scroll_offset(&list_scroll);
                if(pos != before)
                    view_scroll_to(v, pos);
            }
        }
    }
    else if(ev == NV_EV_DROP) {
        volume_commit_drag();
        if(home_press_wid >= 0) {
            if(home_press_moved)
                vq_widget_drag_end(x, y);
            home_press_wid = -1;
            home_press_moved = 0;
            return;
        }
        if(home_press_ai >= 0) {
            FILE *df = fopen("/opt/state/debug/dropinfo", "w");
            if(df) {
                fprintf(df, "ai=%d moved=%d x=%d y=%d\n",
                        home_press_ai, home_press_moved, x, y);
                fclose(df);
            }
            if(home_press_moved)
                home_drag_end(x, y);
            else
                vq_ctx_open_at(home_press_ai, home_press_x, home_press_y);
            home_press_ai = -1;
            home_press_moved = 0;
            return;
        }
        if(shell_screen == S_CONTROL) {
            vq_cc_swipe_end();
            if(vq_cc_touch_drop(x, y))
                return;
        }
        if(unlock_swallowed) {
            unlock_swallowed = 0;
            if(mono_ms() < unlock_swallowed_until) return;
        }
        if(shell_screen == S_LOCK) {
            if(vq_lock_pin_set()) return;
            int ox = 0, oy = 0;
            nv_drag_origin(&ox, &oy);
            if(oy - y >= SDP(36)) {
                unlock_home();
                unlock_swallowed = 0;   /* finger is already up */
            }
            return;
        }
        int vx = 0, vy = 0;
        nv_drag_velocity(&vx, &vy);
        (void)vx;

        if(cc_opening) {
            cc_opening = 0;
            int h = vq_cc_height();
            /* Use the actual release point too: when the overlay rendering
             * coalesces DRAG samples, cc_reveal can still be near the start
             * of a fast top-edge pull even though the finger ended far down. */
            int ox = 0, oy = 0;
            nv_drag_origin(&ox, &oy);
            int fin = y - oy - 8;
            if(fin < 0) fin = 0;
            if(fin > h) fin = h;
            cc_reveal = fin;
            vq_cc_set_reveal(fin);
            int open;
            if(vy < -CC_CLOSE_VEL) open = 0;
            else if(vy > CC_OPEN_VEL) open = 1;
            else open = fin > h * 30 / 100;
            cc_settle(open ? h : 0);
        } else if(shell_screen == S_CONTROL) {
            /* Side-edge Back always has priority over sheet drag/slider
             * settle, evaluated from origin -> release so it works even when
             * intermediate DRAG samples were coalesced (rules 1 & 2, any
             * rotation). Otherwise finish a panel drag with velocity/reveal. */
            int ox = 0, oy = 0;
            nv_drag_origin(&ox, &oy);
            int dx = x - ox, dy = y - oy;
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            int edge = nv_back_strip_width();
            int cm = ng_commit_distance(NG_ZONE_LEFT);
            if(cm <= 0) cm = 220;
            if(adx >= cm && adx > 2 * ady &&
               (ox < edge || ox >= SW() - edge)) {
                cc_dragging = 0;
                cc_settle(0);
            } else if(cc_dragging) {
                cc_dragging = 0;
                int h = vq_cc_height();
                int open;
                if(vy < -CC_CLOSE_VEL) open = 0;
                else if(vy > CC_OPEN_VEL) open = 1;
                else open = cc_reveal > h / 2;
                cc_settle(open ? h : 0);
            }
        } else if(shell_screen == S_HOME) {
            /* Home top-strip pulls stream as DRAGs; if a fast swipe was
             * coalesced into a single DROP, still open Control Center when
             * the origin was in the top zone and the swipe passed the
             * NovaGesture commit distance (rule 5). */
            int ox = 0, oy = 0;
            nv_drag_origin(&ox, &oy);
            int dx = x - ox, dy = y - oy;
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            (void)adx;
            int top = nv_status_strip_height();
            int cm = ng_commit_distance(NG_ZONE_TOP);
            if(cm <= 0) cm = 240;
            if(!cc_anim && oy < top && dy >= cm && ady > 2 * adx)
                cc_open_now();
        } else if((shell_screen == S_APPS || shell_screen == S_SETTINGS) &&
                  list_touch_active) {
            vqe_node_t *v = drag_view ? drag_view :
                            (shell_screen == S_APPS ? apps_view : settings_view);
            int before = v ? v->scroll_y : 0;
            (void)nv_scroll_touch_up(&list_scroll, x, y, mono_ms());
            list_touch_active = 0;
            app_drag = 0;
            if(v) {
                int pos = nv_scroll_offset(&list_scroll);
                if(pos != before)
                    view_scroll_to(v, pos);
            }
            if(v && nv_scroll_is_animating(&list_scroll)) {
                app_fling = 1;
                drag_view = v;
            } else {
                app_fling = 0;
                drag_view = NULL;
            }
        } else if(shell_screen == S_APPS || shell_screen == S_SETTINGS) {
            /* Coalesced vertical swipe without a DOWN event: feed the
             * displacement through the same clamped scroll engine. */
            int ox = 0, oy = 0;
            nv_drag_origin(&ox, &oy);
            int dx = x - ox, dy = y - oy;
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            if(ady > adx) {
                vqe_node_t *v = shell_screen == S_APPS ? apps_view : settings_view;
                if(v) {
                    list_scroll_prepare(v, 1);
                    nv_scroll_scroll_by(&list_scroll, -dy);
                    view_scroll_to(v, nv_scroll_offset(&list_scroll));
                    shell_dirty = 1;
                }
            }
        }
    }
    else if(ev == NV_EV_GESTURE) {
        unlock_swallowed = 0;
        int g = nv_gesture_kind();
        {
            FILE *gl = fopen("/opt/state/debug/gest.log", "a");
            if(gl) {
                fprintf(gl, "gest=%d screen=%d\n", g, shell_screen);
                fclose(gl);
            }
        }
        if(shell_screen == S_OOBE ||
           (shell_screen == S_LOCK && vq_lock_pin_set())) {
            gesture(g);
            return;
        }
        if(g == NV_GESTURE_NOTIF ||
           (g == NV_GESTURE_SCROLL_DOWN && shell_screen == S_HOME)) {
            cc_open_now();
            return;
        }
        gesture(g);
        /* A navigation gesture ends the touch: it must never pair with an
         * earlier empty-space tap and trip the double-tap panel lock. */
        last_empty_tap = 0;
    }
    else if(ev == NV_EV_KEY) {
        if(x == 116) {
            /* Short power press toggles the screen; a long press
             * (>= 2 s, measured in the main loop) opens the power
             * menu instead. The press-down instant is stamped in
             * the loop below, so nothing happens here yet. */
        } else if(x == 115 || x == 114) {
            /* Handled inside nv_poll() now (the shared OS volume HUD in
             * nova-ui); nothing reaches the shell for volume keys. */
        }
    }
}

/* ---------- launch transition ---------- */
/* Homo-OS-inspired app/game launch transition.
 * Open: a rounded card in the active theme background grows from the tapped
 * icon's exact rectangle to the full display in 320 ms with a cubic ease-out.
 * The corner radius stays at the icon radius until the card is close to the
 * screen edges, then squares off as it fills the display. The card uses the
 * same theme background as the app's first splash frame so opening an app
 * never flashes white.
 * Close: the same card shrinks back into that icon in 250 ms, restoring the
 * corners early (the reverse curve). The home snapshot stays behind it. */
#define ANIM_OPEN_MS 320
#define ANIM_CLOSE_MS 250
#define ANIM_EASE_MAX 1024
#define ANIM_CORNER_EDGE 160

static uint32_t *tsnap;
static int tsnap_w, tsnap_h;
static int anim_icon_x, anim_icon_y, anim_icon_w, anim_icon_h;
static int anim_icon_valid;
static int anim_origin_x, anim_origin_y, anim_origin_w, anim_origin_h;
static int anim_origin_valid;

void shell_anim_origin(int x, int y, int w, int h)
{
    if(w <= 0 || h <= 0) return;
    anim_origin_x = x;
    anim_origin_y = y;
    anim_origin_w = w;
    anim_origin_h = h;
    anim_origin_valid = 1;
    shell_tap_x = x + w / 2;
    shell_tap_y = y + h / 2;
}

static void anim_clear_origin(void)
{
    anim_origin_valid = 0;
}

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

static uint32_t blend_card(uint32_t bg, uint32_t card, int alpha)
{
    if(alpha <= 0) return bg;
    if(alpha >= 255) return card;
    int ia = 255 - alpha;
    int r = (int)((bg >> 16) & 0xFF);
    int g = (int)((bg >> 8) & 0xFF);
    int b = (int)(bg & 0xFF);
    int cr = (int)((card >> 16) & 0xFF);
    int cg = (int)((card >> 8) & 0xFF);
    int cb = (int)(card & 0xFF);
    r = (r * ia + cr * alpha + 127) / 255;
    g = (g * ia + cg * alpha + 127) / 255;
    b = (b * ia + cb * alpha + 127) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Antialiased rounded launch card (same horizontal coverage math as Homo-OS
 * fb_transition.c:fill_card_row, but blending XRGB8888 directly). */
static void fill_card(uint32_t *dst, size_t stride, int x, int y, int w, int h,
                      int r, uint32_t card)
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
        float edge = 0.0f;
        int row = yy - y;
        int corner_y = row < r ? row : (row >= h - r ? h - row - 1 : -1);
        if(corner_y >= 0 && r > 0) {
            float dy = (float)r - ((float)corner_y + 0.5f);
            float inside = (float)r * (float)r - dy * dy;
            if(inside < 0.0f) inside = 0.0f;
            edge = (float)r - sqrtf(inside);
        }
        float left = (float)x + edge;
        float right = (float)(x + w) - edge;
        if(right <= (float)x0 || left >= (float)x1) continue;

        uint32_t *rowp = dst + (size_t)yy * stride;
        int left_px = (int)floorf(left);
        int right_px = (int)floorf(right);
        int lx = (int)ceilf(left);
        if(lx < left_px + 1) lx = left_px + 1;
        if(lx < x0) lx = x0;
        int rx = (int)floorf(right);
        if(rx > x1) rx = x1;

        if(left_px >= x0 && left_px < x1 && left_px < rx) {
            float cov = right - left;
            if(cov > 1.0f) cov = 1.0f;
            if(cov > 0.0f)
                rowp[left_px] = blend_card(rowp[left_px], card,
                                           (int)(cov * 255.0f + 0.5f));
        }
        for(int xx = lx; xx < rx; xx++) rowp[xx] = card;
        if(right_px >= x0 && right_px < x1 && right_px != left_px) {
            float cov = right - (float)right_px;
            if(cov > 1.0f) cov = 1.0f;
            if(cov > 0.0f)
                rowp[right_px] = blend_card(rowp[right_px], card,
                                            (int)(cov * 255.0f + 0.5f));
        }
    }
}

static void anim_step(int progress, int opening)
{
    size_t stride;
    uint32_t *dst = back_buffer(&stride);
    if(!dst || !tsnap) return;

    for(int y = 0; y < tsnap_h; y++)
        memcpy(dst + (size_t)y * stride, tsnap + (size_t)y * tsnap_w,
               (size_t)tsnap_w * 4);

    /* The final closing frame reveals the home snapshot (and its real icon)
     * directly instead of flashing one more card, like Homo-OS
     * direct_draw(..., reveal_target=true). */
    if(!opening && progress >= ANIM_EASE_MAX)
        return;

    int ix = anim_icon_x, iy = anim_icon_y, iw = anim_icon_w, ih = anim_icon_h;
    if(!anim_icon_valid || iw <= 0 || ih <= 0) {
        int icon = SW() * 60 / 390;
        if(icon < SDP(40)) icon = SDP(40);
        ix = SW() / 2 - icon / 2;
        iy = SH() / 2 - icon / 2;
        iw = ih = icon;
    }

    float p = (float)progress / (float)ANIM_EASE_MAX;
    float fx = opening ? (float)ix : 0.0f;
    float fy = opening ? (float)iy : 0.0f;
    float fw = opening ? (float)iw : (float)SW();
    float fh = opening ? (float)ih : (float)SH();
    float tx = opening ? 0.0f : (float)ix;
    float ty = opening ? 0.0f : (float)iy;
    float tw = opening ? (float)SW() : (float)iw;
    float th = opening ? (float)SH() : (float)ih;
    float x = fx + (tx - fx) * p;
    float y = fy + (ty - fy) * p;
    float w = fw + (tw - fw) * p;
    float h = fh + (th - fh) * p;

    int maxr = (int)(iw * 22 / 100);
    if(maxr < 1) maxr = 1;
    int edge_distance = opening ? ANIM_EASE_MAX - progress : progress;
    int radius = edge_distance * maxr / ANIM_CORNER_EDGE;
    if(radius < 0) radius = 0;
    if(radius > maxr) radius = maxr;

    /* Same background as nv_theme()->bg (nova-ui) so the launch card
     * matches the app splash on both host preview and device. */
    uint32_t card = shell_theme_dark ? 0x0f1317u : 0xf4f6f7u;
    fill_card(dst, stride, (int)(x + 0.5f), (int)(y + 0.5f),
              (int)(w + 0.5f), (int)(h + 0.5f), radius, card);
}

static void anim_run(int opening, int dur)
{
    if(!tsnap) return;
    int64_t t0 = mono_ms();
    int64_t last = 0;
    for(;;) {
        int64_t el = mono_ms() - t0;
        int t = dur > 0 ? (int)(el * ANIM_EASE_MAX / dur) : ANIM_EASE_MAX;
        if(t > ANIM_EASE_MAX) t = ANIM_EASE_MAX;
        if(t < 0) t = 0;
        int rem = ANIM_EASE_MAX - t;
        int eased = ANIM_EASE_MAX -
                    (int)((int64_t)rem * rem * rem /
                          ((int64_t)ANIM_EASE_MAX * ANIM_EASE_MAX));

        anim_step(eased, opening);
        nv_present();

        if(t >= ANIM_EASE_MAX) break;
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

    if(anim_origin_valid) {
        anim_icon_x = anim_origin_x;
        anim_icon_y = anim_origin_y;
        anim_icon_w = anim_origin_w;
        anim_icon_h = anim_origin_h;
        anim_origin_valid = 0;
    } else {
        int icon = w * 60 / 390;
        if(icon < SDP(40)) icon = SDP(40);
        anim_icon_x = cx - icon / 2;
        anim_icon_y = cy - icon / 2;
        anim_icon_w = anim_icon_h = icon;
    }
    anim_icon_valid = 1;
    anim_run(1, ANIM_OPEN_MS);
}

void shell_anim_close(int cx, int cy)
{
    if(!tsnap || tsnap_w != SW() || tsnap_h != SH()) return;
    if(!anim_icon_valid) {
        int icon = SW() * 60 / 390;
        if(icon < SDP(40)) icon = SDP(40);
        if(cx < 0 || cy < 0) { cx = SW() / 2; cy = SH() / 2; }
        anim_icon_x = cx - icon / 2;
        anim_icon_y = cy - icon / 2;
        anim_icon_w = anim_icon_h = icon;
    }
    anim_run(0, ANIM_CLOSE_MS);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    setenv("TZ", getenv("TZ") ? getenv("TZ") : "ICT-7", 1);
    tzset();

    /* Headless passcode tooling: nova-shell --pin set|check|clear|status.
     * Runs before the framebuffer is opened so it works over SSH while the
     * shell itself owns the display. */
    if(argc >= 2 && !strcmp(argv[1], "--pin")) {
        const char *what = argc >= 3 ? argv[2] : "status";
        int tier = 1;
        int argi = 3;
        if(argc >= 5 && strlen(argv[3]) == 1 && argv[3][0] >= '1' &&
           argv[3][0] <= '3') {
            tier = argv[3][0] - '0';
            argi = 4;
        }
        if(!strcmp(what, "set") && argc > argi) {
            vq_pin_tier_set_new(tier, argv[argi]);
            printf("pin tier=%d set ok len=%d stored=%d\n", tier,
                   vq_pin_length(tier), vq_pin_tier_set(tier));
            return vq_pin_tier_set(tier) ? 0 : 1;
        }
        if(!strcmp(what, "check") && argc > argi) {
            int ok = vq_pin_tier_check(tier, argv[argi]);
            printf("pin tier=%d check %s\n", tier, ok ? "ok" : "fail");
            return ok ? 0 : 1;
        }
        if(!strcmp(what, "len") && argc >= 4) {
            int want = atoi(argv[3]);
            char p[512];
            snprintf(p, sizeof(p), "%s/pin_len", getenv("NOVA_FACEID_DIR")
                     ? getenv("NOVA_FACEID_DIR") : "/opt/state");
            FILE *f = fopen(p, "w");
            if(f) {
                fprintf(f, "%d\n", want);
                fclose(f);
            }
            printf("pin len=%d\n", vq_pin_length(1));
            return 0;
        }
        if(!strcmp(what, "clear")) {
            vq_pin_tier_clear(tier);
            printf("pin tier=%d cleared set=%d\n", tier, vq_pin_tier_set(tier));
            return 0;
        }
        if(!strcmp(what, "secure")) {
            if(argc >= 4 && (!strcmp(argv[3], "on") || !strcmp(argv[3], "off"))) {
                int on = !strcmp(argv[3], "on");
                char sp[512];
                snprintf(sp, sizeof(sp), "%s/pin_tiers",
                         getenv("NOVA_FACEID_DIR") ? getenv("NOVA_FACEID_DIR")
                                                   : "/opt/state");
                FILE *sf = fopen(sp, "w");
                if(sf) {
                    fprintf(sf, "%d\n", on);
                    fclose(sf);
                }
            }
            printf("pin secure=%d tiers=%d\n", vq_pin_secure_tiers(),
                   vq_pin_tiers());
            return 0;
        }
        printf("pin set=%d len=%d tiers=%d len2=%d len3=%d\n",
               vq_lock_pin_set(), vq_pin_length(1), vq_pin_tiers(),
               vq_pin_length(2), vq_pin_length(3));
        return 0;
    }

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
    disp_w = w;
    disp_h = h;
    vqe_display_set_flush(disp, present, NULL);
    /* every shell screen paints a full-screen background as its first node */
    vqe_display_set_clear(disp, false);

    qeaf_font_dir(getenv("NOVA_FONT_DIR") ? getenv("NOVA_FONT_DIR")
                                          : "/usr/share/fonts");
    qeaf_scale(150);
    qeaf_animations(false);
    vqg_begin();
    vq_apply_theme();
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
        else if(!strcmp(want, "widgets")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 16;
        }
        else if(!strcmp(want, "power")) shell_screen = S_POWER;
        else if(!strcmp(want, "phone")) shell_screen = S_PHONE;
        else if(!strcmp(want, "phone-dial")) {
            vq_phone_host_number("0912345678");
            shell_screen = S_PHONE;
        }
        else if(!strcmp(want, "wifi")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 1;
        }
        else if(!strncmp(want, "wifi-", 5)) {
            shell_screen = S_SETTINGS;
            vq_wifi_host_setup(atoi(want + 5));
        }
        else if(!strcmp(want, "faceid")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 20;
        }
        else if(!strcmp(want, "font")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 17;
        }
        else if(!strcmp(want, "font-menu")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 17;
            vq_dt_open_font();
        }
        else if(!strcmp(want, "datetime")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 11;
        }
        else if(!strncmp(want, "datetime-", 9)) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 11;
            vq_dt_host_preview(want + 9);
        }
        else if(!strcmp(want, "faceid-apps")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 21;
        }
        else if(!strcmp(want, "faceid-access")) {
            shell_screen = S_SETTINGS;
            vq_settings_sub = 22;
        }
        else if(!strcmp(want, "oobe-pin")) {
            vq_oobe_host_pin(0);
        }
        else if(!strcmp(want, "oobe-pin-confirm")) {
            vq_oobe_host_pin(1);
        }
        else if(!strcmp(want, "faceid-enroll") ||
                !strcmp(want, "faceid-alt") ||
                !strcmp(want, "faceid-pin")) {
            shell_screen = S_SETTINGS;
            vq_faceid_host_preview(want);
        }
        else if(!strcmp(want, "faceid-gate") ||
                !strcmp(want, "faceid-gate-pin")) {
            shell_screen = S_HOME;
            vq_faceid_host_preview(want);
        }
        else if(!strcmp(want, "shield") || !strcmp(want, "shield-pin")) {
            shell_screen = S_HOME;
            vq_faceid_host_preview(want);
        }
    }
#endif

#ifdef NOVA_SHELL_HOST
    const char *dttest = getenv("SHELL_DT_TEST");
    if(dttest && *dttest) {
        int rc = vq_dt_host_test();
        fprintf(rc ? stderr : stdout, "DATETIME_PICKER_TEST_%s fails=%d\n",
                rc ? "FAIL" : "PASS", rc);
        return rc ? 1 : 0;
    }

    const char *phonetest = getenv("SHELL_PHONE_TEST");
    if(phonetest && *phonetest) {
        int rc = vq_phone_host_test();
        fprintf(rc ? stderr : stdout, "PHONE_HOST_TEST_%s fails=%d\n",
                rc ? "FAIL" : "PASS", rc);
        return rc ? 1 : 0;
    }

    const char *rmtest = getenv("SHELL_REMOVE_TEST");
    if(rmtest && *rmtest) {
        int rc = vq_remove_host_test();
        fprintf(rc ? stderr : stdout, "REMOVE_HOST_TEST_%s fails=%d\n",
                rc ? "FAIL" : "PASS", rc);
        return rc ? 1 : 0;
    }

    const char *fidtest = getenv("SHELL_FACEID_TEST");
    if(fidtest && *fidtest)
        return vq_faceid_host_test();

    const char *walltest = getenv("SHELL_WALL_TEST");
    if(walltest && *walltest) {
        int rc = vq_home_host_wallpaper_test();
        fprintf(rc ? stderr : stdout, "WALLPAPER_WIDGET_TEST_%s fails=%d\n",
                rc ? "FAIL" : "PASS", rc);
        return rc ? 1 : 0;
    }

    const char *docktest = getenv("SHELL_DOCK_TEST");
    if(docktest && *docktest) {
        int rc = vq_home_host_dock_test();
        fprintf(rc ? stderr : stdout, "HOME_DOCK_TEST_%s fails=%d\n",
                rc ? "FAIL" : "PASS", rc);
        return rc ? 1 : 0;
    }

    const char *cctest = getenv("SHELL_CC_TEST");
    if(cctest && *cctest) {
        /* Host-only layout state-machine smoke test (no touch device):
         * same-page move + drag to right edge to create/enter page 2 + drop. */
        int fails = 0;
        shell_screen = S_CONTROL;
        shell_rebuild();
        int gx = 0, gy = 0, gw = 0, gh = 0, cw = 0, ch = 0;
        int pg = 0, pgs = 0, ed = 0;
        vq_cc_debug_geom(&gx, &gy, &gw, &gh, &cw, &ch, &pg, &pgs, &ed);
        if(!cw || !ch) { fprintf(stderr, "CC_TEST no grid\n"); return 9; }
        int x0 = gx + cw / 2, y0 = gy + ch / 2;
        int x5 = gx + cw + cw / 2, y5 = gy + ch + ch / 2;
        if(!vq_cc_long_press(x0, y0)) fails++;
        if(!vq_cc_edit_active()) fails++;
        vq_cc_press_move(x0 + SDP(20), y0);
        vq_cc_press_move(x5, y5);
        int moved = vq_cc_touch_drop(x5, y5);
        if(!moved) fails++;
        FILE *lf = fopen(getenv("NOVA_CC_LAYOUT") ? getenv("NOVA_CC_LAYOUT")
                                                 : "/opt/state/cc_layout", "r");
        char ltxt[4096] = "";
        if(lf) { size_t n = fread(ltxt, 1, sizeof(ltxt) - 1, lf); ltxt[n] = 0; fclose(lf); }
        else fails++;
        if(!strstr(ltxt, "0 1 1 wifi")) fails++;
        if(!strstr(ltxt, "0 0 0 bluetooth")) fails++;
        /* lock is shifted to row1 col0 (cell 4); drag it to the right edge
         * long enough to append page 1, then drop at its row0 col0. */
        int x4 = gx + cw / 2, y4 = gy + ch + ch / 2;
        if(!vq_cc_long_press(x4, y4)) fails++;
        vq_cc_press_move(x4 + SDP(20), y4);
        vq_cc_press_move(SW() - 2, y4);
        usleep(520 * 1000);
        vq_cc_anim_tick();
        int npg = 0, npgs = 0;
        vq_cc_debug_geom(&gx, &gy, &gw, &gh, &cw, &ch, &npg, &npgs, &ed);
        if(npg != 1 || npgs != 2) fails++;
        vq_cc_press_move(gx + cw / 2, gy + ch / 2);
        vq_cc_touch_drop(gx + cw / 2, gy + ch / 2);
        memset(ltxt, 0, sizeof(ltxt));
        lf = fopen(getenv("NOVA_CC_LAYOUT") ? getenv("NOVA_CC_LAYOUT")
                                            : "/opt/state/cc_layout", "r");
        if(lf) { size_t n = fread(ltxt, 1, sizeof(ltxt) - 1, lf); ltxt[n] = 0; fclose(lf); }
        if(!strstr(ltxt, "1 0 0 lock")) fails++;
        vq_cc_edit_exit();
        if(vq_cc_edit_active()) fails++;
        fprintf(fails ? stderr : stdout, "CC_HOST_TEST_%s fails=%d\n",
                fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    const char *ccedit = getenv("SHELL_CC_EDIT");
    if(ccedit && *ccedit && shell_screen == S_CONTROL) {
        /* Host-preview helper: enter jiggle mode at the first grid cell so
         * the edit visuals can be reviewed without a touch device. */
        shell_rebuild();
        int gx = 0, gy = 0, gw = 0, gh = 0, cw = 0, ch = 0;
        int pg = 0, pgs = 0, ed = 0;
        vq_cc_debug_geom(&gx, &gy, &gw, &gh, &cw, &ch, &pg, &pgs, &ed);
        if(cw > 0 && ch > 0)
            vq_cc_long_press(gx + cw / 2, gy + ch / 2);
    }

    const char *ctx = getenv("SHELL_CTX");
    if(ctx && *ctx && (shell_screen == S_HOME || shell_screen == S_APPS)) {
        /* Host-preview helper: open the long-press menu at x,y. The optional
         * third field "empty" forces the empty-space menu. */
        int cx = 0, cy = 0;
        char mode[16] = "";
        sscanf(ctx, "%d,%d,%15s", &cx, &cy, mode);
        shell_rebuild();
        if(!strcmp(mode, "empty")) {
            vq_ctx_empty_open(cx, cy);
        } else {
            int ai = vq_icon_at(cx, cy);
            if(ai >= 0)
                vq_ctx_open_at(ai, cx, cy);
            else
                vq_ctx_empty_open(cx, cy);
        }
    }

    const char *dlg = getenv("SHELL_DLG");
    if(dlg && *dlg && (shell_screen == S_HOME || shell_screen == S_APPS)) {
        /* Host-preview helper: open the app removal action sheet. The value
         * is an app index or a substring of the app id/name. */
        shell_rebuild();
        int ai = -1;
        if(dlg[0] >= '0' && dlg[0] <= '9') {
            ai = atoi(dlg);
        } else {
            for(int i = 0; i < napps; i++)
                if(strstr(apps[i].id, dlg) || strstr(apps[i].name, dlg)) {
                    ai = i;
                    break;
                }
        }
        if(ai >= 0 && ai < napps)
            vq_remove_sheet_open(ai);
        else
            for(int i = 0; i < napps; i++)
                if(strcmp(apps[i].exec, "@builtin") &&
                   !shell_app_is_system(apps[i].id)) {
                    vq_remove_sheet_open(i);
                    break;
                }
    }

    const char *amenu = getenv("SHELL_APP_MENU");
    if(amenu && *amenu && (shell_screen == S_HOME || shell_screen == S_APPS)) {
        /* Host-preview helper: open the long-press app context menu. */
        shell_rebuild();
        int ai = -1;
        if(amenu[0] >= '0' && amenu[0] <= '9') {
            ai = atoi(amenu);
        } else {
            for(int i = 0; i < napps; i++)
                if(strstr(apps[i].id, amenu) || strstr(apps[i].name, amenu)) {
                    ai = i;
                    break;
                }
        }
        if(ai >= 0 && ai < napps)
            vq_ctx_open_at(ai, 0, 0);
        else
            for(int i = 0; i < napps; i++)
                if(strcmp(apps[i].exec, "@builtin") &&
                   !shell_app_is_system(apps[i].id)) {
                    vq_ctx_open_at(i, 0, 0);
                    break;
                }
    }
#endif

    const char *fbtap = getenv("SHELL_FEEDBACK_TAP");
    if(fbtap && *fbtap) {
        /* Host-preview helper: render once (first present skipped by the
         * shim), synthesize a tap on the node under x,y, wait the requested
         * animation time and render the frame with the visual feedback. */
        shell_rebuild();
        redraw();
        int tx = 0, ty = 0;
        if(sscanf(fbtap, "%d,%d", &tx, &ty) == 2) {
            vqe_node_t *hit = vq_root() ?
                              vqe_node_hit(vq_root(), tx, ty) : NULL;
            const char *ms = getenv("SHELL_FEEDBACK_MS");
            int wait_ms = ms ? atoi(ms) : 140;
            if(hit)
                vq_feedback_tap(hit, tx, ty, (uint32_t)mono_ms(),
                                vq_shell_view_id());
            else if(shell_screen == S_PHONE) {
                vq_phone_tap(tx, ty);
                shell_rebuild();
            }
            if(wait_ms > 0)
                usleep((useconds_t)wait_ms * 1000);
            redraw();
        }
        return 0;
    }

    const char *fbreg = getenv("SHELL_FEEDBACK_REGION");
    if(fbreg && *fbreg) {
        /* Host-preview helper for custom-drawn controls: synthesize a tap
         * feedback on an explicit rect (x,y,w,h,radius[,base_rgb]) and render
         * the animated frame. */
        shell_rebuild();
        redraw();
        int rx = 0, ry = 0, rw = 0, rh = 0, rr = 0;
        unsigned base = 0xFCFCFAu;
        if(sscanf(fbreg, "%d,%d,%d,%d,%d,%x", &rx, &ry, &rw, &rh, &rr,
                  &base) >= 4) {
            const char *ms = getenv("SHELL_FEEDBACK_MS");
            int wait_ms = ms ? atoi(ms) : 140;
            vq_feedback_region(rx, ry, rw, rh, rr, (uint32_t)base,
                               rx + rw / 2, ry + rh / 2,
                               (uint32_t)mono_ms(), vq_shell_view_id());
            if(wait_ms > 0)
                usleep((useconds_t)wait_ms * 1000);
            redraw();
        }
        return 0;
    }

    const char *frames = getenv("SHELL_FRAMES");
    if(frames) {
        shell_rebuild();
        redraw();
        int n = atoi(frames);
        for(int i = 0; i < n; i++) redraw();
        return 0;
    }

#ifndef NOVA_SHELL_HOST
    if(access("/opt/state/oobe_done", F_OK) != 0) {
        vq_oobe_begin();
    } else if(vq_lock_pin_set()) {
        /* PIN/Face ID configured: open the security lock screen. */
        shell_screen = S_LOCK;
    } else {
        /* No device security configured: go straight to the home screen. */
        shell_screen = S_HOME;
    }
#endif

    shell_dirty = 1;
    last_input_ms = mono_ms();

    time_t last_draw = 0;
    time_t last_batt = 0;
    int last_min = -1;
    int64_t tick = mono_ms();

    while(!shell_quit) {
        int x = 0, y = 0;
        debug_poll();

        int64_t nowt = mono_ms();
        int dt = (int)(nowt - tick);
        tick = nowt;
        if(dt > 40) dt = 40;

        int ev = nv_poll(&x, &y);
        time_t now = time(NULL);

        /* USB plug edge: offer the mode sheet (charge/MTP/PTP/debug). */
        {
            static int64_t last_usb_poll;
            static int prev_online = -1;
            if(nowt - last_usb_poll >= 1000) {
                last_usb_poll = nowt;
                int online = nv_read_int("/sys/class/power_supply/usb/online", 0);
                if(prev_online < 0) {
                    prev_online = online;
                } else {
                    if(online && !prev_online && !vq_oobe_active())
                        vq_usb_open_sheet();
                    if(!online && (vq_usb_sheet_open || vq_usb_rsa_open)) {
                        vq_usb_sheet_open = 0;
                        vq_usb_rsa_open = 0;
                        shell_dirty = 1;
                    }
                    prev_online = online;
                }
            }
        }

        if(ev) {
            last_input_ms = nowt;
            if(screen_off) {
                /* A power-key press while blanked must NOT be swallowed
                 * here: it is the wake-up press (and the start of a
                 * possible long-press). Let it through to the timing
                 * logic below. */
                if(!(ev == NV_EV_KEY && x == 116)) {
                    screen_off = 0;
                    nv_backlight(shell_bright);
                    shell_dirty = 1;
                    if(!(ev == NV_EV_KEY && (x == 114 || x == 115)))
                        ev = 0;
                }
            }
        }

        /* Power-key timing: stamp key-down, open the power menu after
         * a 2 s hold, and only toggle the screen on a short release.
         * Previously every key-down toggled the backlight instantly,
         * so a long press could never reach a power menu (and holding
         * the key ran into the PMIC hard-off at ~10 s, which looks
         * exactly like "reboots instead of powering off"). */
        {
            static int64_t pwr_down_ms;
            static int pwr_menu_open;
            static int pwr_was_off;
            if(ev == NV_EV_KEY && x == 116) {
                pwr_down_ms = nowt;
                pwr_menu_open = 0;
                pwr_was_off = screen_off;
                if(screen_off) {
                    screen_off = 0;
                    nv_backlight(shell_bright);
                    shell_dirty = 1;
                }
            } else if(pwr_down_ms && ev == NV_EV_KEYUP && x == 116) {
                int held = (int)(nowt - pwr_down_ms >= 2000);
                pwr_down_ms = 0;
                /* A wake-up press (started while blanked) must not
                 * toggle the screen straight back off on release. */
                if(!held && !pwr_menu_open && !pwr_was_off) {
                    screen_off = !screen_off;
                    nv_backlight(screen_off ? 0 : shell_bright);
                    /* With a passcode set, blanking the screen also locks the
                     * phone, so waking it demands the passcode. */
                    if(screen_off && vq_lock_pin_set() &&
                       !vq_oobe_active() && shell_screen != S_LOCK)
                        go(S_LOCK);
                    apply_capture();
                    shell_dirty = 1;
                }
            }
            if(pwr_down_ms && !pwr_menu_open &&
               nowt - pwr_down_ms >= 2000 && !screen_off) {
                pwr_menu_open = 1;
                shell_screen = S_POWER;
                shell_vibrate(25);
                shell_dirty = 1;
            }
        }

        if(ev) handle_event(ev, x, y);
        /* handle_event may have blocked for minutes in shell_launch while
         * an app ran; count the return as activity or the idle check below
         * locks the screen the instant the app closes. */
        if(ev) last_input_ms = mono_ms();

        /* The shared OS volume HUD lives in nova-ui (nv_poll/nv_present):
         * tick it for hold-to-slide and HUD redraws, keep the Control
         * Center slider in step, and let a volume press wake the screen. */
        {
            int vol_changed = nv_volume_tick();
            int vs = nv_volume_selected_stream();
            int lv = nv_volume_stream_level(vs);
            if(lv != shell_volume) vol_changed = 1;
            if(vol_changed) {
                shell_volume = lv;
                shell_volume_sync(shell_volume);
                if(shell_screen == S_CONTROL && !screen_off) {
                    /* Keep hardware-key routing, the slider and HUD on the
                     * exact same selected stream/level in real time. */
                    nv_volume_set_override(vs);
                    vq_cc_slider_set(1, shell_volume);
                    cc_fast_slider_changed(1, shell_volume);
                }
                shell_dirty = 1;
            }
        }
        if(shell_torch_poll()) shell_dirty = 1;
        /* True Tone: follow ambient light in coarse buckets so the tint
         * updates about once per second without redrawing on every lux. */
        {
            static int tt_bucket = -2;
            int lux = nv_ambient_lux();
            int bucket = lux < 0 ? -1 : lux < 10 ? 0 : lux < 50 ? 1 :
                         lux < 200 ? 2 : lux < 1000 ? 3 : lux < 5000 ? 4 : 5;
            if(bucket != tt_bucket) {
                tt_bucket = bucket;
                if(nv_true_tone_enabled()) shell_dirty = 1;
            }
        }
        shell_async_tick();
        if(shell_screen == S_CONTROL && !screen_off && !cc_anim &&
           !cc_opening && !cc_dragging && vq_cc_media_poll())
            shell_dirty = 1;
        if(screen_off && nv_volume_active()) {
            screen_off = 0;
            nv_backlight(shell_bright);
            last_input_ms = nowt;
            shell_dirty = 1;
        }

        /* Actions can switch screens directly; keep the sheet session state
         * in step so a stale panel pointer is never moved after rebuild. */
        static int last_screen = -1;
        if(shell_screen != last_screen) {
            if(last_screen == S_HOME && shell_screen != S_HOME &&
               vq_home_edit_active())
                vq_home_edit_exit();
            if(last_screen >= 0) {
                list_scroll_ready = 0;
                list_scroll_view = NULL;
                list_scroll_vp = list_scroll_content = -1;
                list_touch_active = 0;
                list_tap_suppressed = 0;
                app_fling = 0;
                drag_view = NULL;
            }
            if(last_screen == S_CONTROL && shell_screen != S_CONTROL) {
                vq_cc_swipe_end();
                vq_cc_edit_exit();
            }
            if(shell_screen == S_CONTROL) {
                cc_session = 1;
                shell_volume = nv_volume_stream_level(nv_volume_selected_stream());
                nv_volume_set_override(nv_volume_selected_stream());
            } else {
                nv_volume_set_override(-1);
                cc_session = 0;
                cc_opening = 0;
                cc_dragging = 0;
                cc_anim = 0;
                if(last_screen == S_CONTROL) {
                    /* Leaving Control Center for another shell screen (e.g.
                     * Settings): drop the overlay backdrop and app link. */
                    cc_app_idx = -1;
                    vq_cc_backdrop_clear();
                    cc_cache_drop();
                }
            }
            last_screen = shell_screen;
        }

        if(!screen_off) {
            if(vq_faceid_tick(nowt))
                shell_dirty = 1;
            if(vq_faceid_take_unlock())
                unlock_home();
        }

        if(pending_launch >= 0) {
            int i = pending_launch;
            pending_launch = -1;
            if(vq_faceid_launch_blocked(i)) {
                vq_faceid_gate_open(i);
                shell_dirty = 1;
            } else {
#ifdef NOVA_SHELL_HOST
                (void)i;
#else
                int prev_screen = shell_screen;
                shell_launch(i);
                /* An app session can last far longer than the screen timeout;
                 * the last input sample is the tap that launched it, so the
                 * idle check right below would blank the panel the instant the
                 * app returns Home. The return itself counts as activity. */
                last_input_ms = mono_ms();
                if(shell_screen == S_CONTROL) {
                    if(prev_screen != S_CONTROL)
                        cc_prev_screen = prev_screen;
                    cc_session = 1;
                    cc_opening = 0;
                    cc_dragging = 0;
                    cc_anim = 0;
                    int from_app = shell_cc_handoff_app;
                    shell_cc_handoff_app = -1;
                    if(from_app >= 0) {
                        cc_app_idx = from_app;
                        if(vq_cc_backdrop_load() != 0)
                            vq_cc_backdrop_clear();
                    } else {
                        cc_app_idx = -1;
                        vq_cc_backdrop_clear();
                    }
                    /* Build the sheet at reveal 0 and slide it down over the
                     * app-styled backdrop: the app never appears to close. */
                    shell_rebuild();
                    cc_build_and_show(0);
                    apply_capture();
                    cc_settle(vq_cc_height());
                    shell_dirty = 0;
                } else {
                    cc_app_idx = -1;
                    vq_cc_backdrop_clear();
                    shell_dirty = 1;
                }
#endif
            }
        }

        now = time(NULL);
        /* Optional suspend after the screen blanks ("Ngủ sâu" in Settings).
         * DWC3 refuses to suspend while a gadget is bound (-16, seen in
         * /tmp/shell.log as `a600000.ssusb failed to suspend`), so unbind
         * the UDC first and rebind the saved USB mode after resume. */
        static int slept;
        /* Keep the USB gadget bound and skip system suspend while the phone
         * is plugged into a USB host (RNDIS/SSH, MTP/PTP, ACM console).
         * Unbinding the UDC for DWC3 suspend used to drop RNDIS/SSH after
         * the screen timeout and the device stayed unreachable. */
        char ds_udc[64] = "";
        (void)nv_read_str("/sys/kernel/config/usb_gadget/g1/UDC",
                          ds_udc, sizeof(ds_udc));
        int ds_usb_online = nv_read_int("/sys/class/power_supply/usb/online", 0) ||
                            nv_read_int("/sys/class/power_supply/usb/present", 0);
        if(screen_off && shell_deepsleep && !slept &&
           !(ds_usb_online && ds_udc[0])) {
            slept = 1;
            char udcbuf[64] = "";
            (void)nv_read_str("/sys/kernel/config/usb_gadget/g1/UDC",
                              udcbuf, sizeof(udcbuf));
            int had_udc = udcbuf[0] != 0;
            if(had_udc) {
                int ufd = open("/sys/kernel/config/usb_gadget/g1/UDC",
                               O_WRONLY);
                /* A zero-length write is a no-op: sysfs only runs the
                 * unbind store when at least the trailing newline is
                 * written. Without this the UDC stayed bound and DWC3
                 * aborted every suspend with -EBUSY (-16). */
                if(ufd >= 0) {
                    (void)!write(ufd, "\n", 1);
                    close(ufd);
                }
                udcbuf[0] = 0;
                (void)nv_read_str("/sys/kernel/config/usb_gadget/g1/UDC",
                                  udcbuf, sizeof(udcbuf));
            }
            if(!had_udc || !udcbuf[0]) {
                int pfd = open("/sys/power/state", O_WRONLY);
                if(pfd >= 0) {
                    ssize_t wr = write(pfd, "mem", 3);
                    (void)wr;
                    close(pfd);
                }
            }
            /* Resume: rebind the saved USB mode only when we actually
             * unbound the UDC (and it is still empty). */
            if(had_udc) {
                udcbuf[0] = 0;
                (void)nv_read_str("/sys/kernel/config/usb_gadget/g1/UDC",
                                  udcbuf, sizeof(udcbuf));
                if(!udcbuf[0])
                    shell_run_bg("sh /usr/bin/usb-mode boot >/dev/null 2>&1");
            }
        } else if(!screen_off) {
            slept = 0;
        }
        /* Security shield: after the configured idle time, cover the UI
         * until Face ID or the passcode authenticates again. The lock
         * screen supersedes it. */
        if(shell_screen == S_LOCK && vq_shield_active())
            vq_shield_drop();
        if(!screen_off && !vq_oobe_active() && shell_screen != S_LOCK &&
           vq_shield_should_raise(nowt - last_input_ms))
            vq_shield_raise();

        int timeout_s = nv_read_int("/opt/state/screentimeout", 60);
        if(!screen_off && !vq_oobe_active() && timeout_s > 0 &&
           nowt - last_input_ms >= (int64_t)timeout_s * 1000) {
            screen_off = 1;
            nv_backlight(0);
            apply_capture();   /* blanked: release every touch to the system */
            if((vq_lock_pin_set() ||
                nv_read_int("/opt/state/home_lockon", 0)) &&
               shell_screen != S_LOCK)
                go(S_LOCK);
        }

        static int pin_bad_seen;
        int pin_bad = shell_screen == S_LOCK ? vq_lock_pin_bad() : 0;
        if(pin_bad != pin_bad_seen) {
            pin_bad_seen = pin_bad;
            if(shell_screen == S_LOCK) shell_dirty = 1;
        }

        struct tm tm;
        localtime_r(&now, &tm);

        if(!screen_off && shell_screen == S_HOME && vq_conn_notif_poll())
            shell_dirty = 1;

        if(!screen_off && vq_kb_voice_poll())
            shell_dirty = 1;

        vq_wifi_tick();

        if(!screen_off && (tm.tm_min != last_min || now >= last_batt + 30)) {
            shell_time_save();
            if(!cc_opening && !cc_dragging && !cc_anim) shell_dirty = 1;
            last_min = tm.tm_min;
            last_batt = now;
        }

        /* Wi-Fi pages re-scan the air every 5 s so the nearby list and the
         * live connection details stay current without a manual refresh. */
        static time_t last_wifi_scan;
        if(!screen_off && shell_screen == S_SETTINGS &&
           vq_settings_sub >= 1 && vq_settings_sub <= 3 &&
           now >= last_wifi_scan + 5) {
            vq_wifi_poll();
            last_wifi_scan = now;
            shell_dirty = 1;
        }

        cc_anim_step();
        app_fling_step(dt);

        /* Rotation re-inits DRM with new logical dimensions; the VQE canvas
         * and its shadow buffer must follow, or frames stay stale-sized. */
        if(disp_w != SW() || disp_h != SH()) {
            int nw = SW(), nh = SH();
            if(nw > 0 && nh > 0) {
                uint32_t *nb = (uint32_t *)malloc((size_t)nw * (size_t)nh * 4);
                vqe_display_t *nd = nb ? vqe_display_create(nw, nh, nb) : NULL;
                if(nd) {
                    free(shadow);
                    shadow = nb;
                    drawn = NULL;
                    vqe_display_free(disp);
                    disp = nd;
                    disp_w = nw;
                    disp_h = nh;
                    vqe_display_set_flush(disp, present, NULL);
                    vqe_display_set_clear(disp, false);
                    shell_attach(disp);
                    shell_dirty = 1;
                } else {
                    free(nb);
                }
            }
        }

        if(!screen_off && vq_home_anim_tick())
            shell_dirty = 1;

        if(!screen_off && shell_screen == S_CONTROL && !cc_anim &&
           !cc_opening && vq_cc_anim_tick())
            shell_dirty = 1;

        if(!screen_off && !cc_opening && !cc_dragging && !cc_anim &&
           (shell_screen == S_HOME || shell_screen == S_LOCK) &&
           shell_livewall_active() && shell_livewall_tick())
            shell_dirty = 1;

        /* Wallpaper app/CLI applies can land while shell caches are warm;
         * keep widget preview + home/lock backgrounds synchronized. */
        if(!screen_off && (shell_screen == S_HOME || shell_screen == S_LOCK) &&
           vq_wallpaper_poll())
            shell_dirty = 1;

        int did_redraw = 0;
        if(!screen_off && (!cc_opening && !cc_dragging && !cc_anim) &&
           shell_dirty) {
            int keep_scroll = apps_view ? apps_view->scroll_y : 0;
            int keep_sscroll = settings_view ? settings_view->scroll_y : 0;
            shell_rebuild();
            if(apps_view) apps_view->scroll_y = keep_scroll;
            /* Settings and Wi-Fi pages rebuild on every periodic scan; keep
             * the user's place in the list across those rebuilds. */
            if(settings_view) settings_view->scroll_y = keep_sscroll;
            if(shell_screen == S_CONTROL && !cc_anim)
                cc_reveal = vq_cc_height();
            redraw();
            if(shell_screen == S_CONTROL) cc_cache_capture();
            /* Layout has just computed apps_view/settings_view bounds, which
             * apply_capture() needs; calling it before redraw used stale/zero
             * geometry and disabled scroll/slider capture on those screens. */
            apply_capture();
            last_draw = now;
            did_redraw = 1;
        }

        (void)last_draw;

        static int was_fb_active;
        uint32_t fb_now = (uint32_t)mono_ms();
        int fb_active = !screen_off && !cc_opening && !cc_dragging &&
                        !cc_anim && vq_feedback_active(fb_now);
        if(!shell_quit && !did_redraw &&
           (fb_active || was_fb_active)) {
            redraw();
            did_redraw = 1;
        }
        was_fb_active = fb_active;

        if(shell_quit) break;
        int live_wait = !screen_off && (shell_screen == S_HOME || shell_screen == S_LOCK) &&
                        shell_livewall_active();
        int home_anim = !screen_off && shell_screen == S_HOME &&
                        (vq_home_drag_active() || vq_home_edit_active());
        /* Volume keys/HUD and Control Center need short loop ticks so the
         * slider, hold-repeat and cross-process state updates stay live. */
        int vol_loop = shell_screen == S_CONTROL ||
                       nv_volume_holding() || nv_volume_active();
        int fid_anim = !screen_off && vq_faceid_animating();
        int fb_live = vq_feedback_active((uint32_t)mono_ms()) || was_fb_active;
        nv_wait((cc_anim || cc_opening || cc_dragging || app_fling) ? 6 :
                (screen_off ? 300 : ((live_wait || home_anim || fid_anim) ? 40 :
                 (fb_live ? 12 : (vol_loop ? 20 : 120)))));
    }

    shell_job_cleanup();
    nv_ui_release();
    return 0;
}
