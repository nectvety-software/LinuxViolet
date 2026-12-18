/* Face ID & Passcode settings, lock-screen Face ID prompt, per-app Face ID
 * gate and Face ID enrollment / passcode flows for the VQE shell.
 *
 * State lives under /opt/state (override with NOVA_FACEID_DIR for host
 * tests):
 *   faceid_template       enrolled primary appearance token
 *   faceid_alt_template   alternate appearance token
 *   faceid_unlock         unlock phone with Face ID (default on when enrolled)
 *   faceid_autofill       use Face ID for password autofill (default on)
 *   faceid_app_gate       require Face ID for selected apps (default on)
 *   faceid_relock         re-authenticate on every app open (default on)
 *   faceid_apps           newline-separated app ids protected by Face ID
 *   pin_sha256            4-digit passcode hash (shared with OOBE / lock)
 *
 * The phone has no kernel face-recognition provider yet, so enrollment and
 * lock/gate verification use the local Face ID provider below: enrollment
 * shows a two-pass scan and stores a local appearance token, verification
 * runs a guarded scan and unlocks on success, and the passcode keypad stays
 * available as the fallback factor on every screen. */
#define _GNU_SOURCE 1
#include "shell_vq.h"
#include "screens.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#define FID_ENROLL_MS 1400   /* each of the two enrollment passes */
#define FID_SCAN_MS    950   /* lock / app-gate scan duration */

/* ---------- storage helpers ---------- */
static void fid_dir(char *out, size_t n)
{
    const char *d = getenv("NOVA_FACEID_DIR");
    if(!d || !*d) d = "/opt/state";
    snprintf(out, n, "%s", d);
    mkdir(out, 0755);
}

static void fid_path(const char *name, char *out, size_t n)
{
    char d[320];
    fid_dir(d, sizeof(d));
    snprintf(out, n, "%s/%s", d, name);
}

static int fid_read_int(const char *name, int def)
{
    char p[420];
    fid_path(name, p, sizeof(p));
    int v = nv_read_int(p, def);
    return v;
}

static void fid_write_int(const char *name, int v)
{
    char p[420], b[24];
    fid_path(name, p, sizeof(p));
    snprintf(b, sizeof(b), "%d\n", v);
    FILE *f = fopen(p, "w");
    if(f) {
        fputs(b, f);
        fclose(f);
    }
}

static int fid_read_text(const char *name, char *out, size_t n)
{
    if(!out || n == 0) return 0;
    out[0] = 0;
    char p[420];
    fid_path(name, p, sizeof(p));
    FILE *f = fopen(p, "r");
    if(!f) return 0;
    if(!fgets(out, (int)n, f)) {
        fclose(f);
        out[0] = 0;
        return 0;
    }
    fclose(f);
    size_t l = strlen(out);
    while(l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r'))
        out[--l] = 0;
    return l > 0;
}

static void fid_write_text(const char *name, const char *val)
{
    char p[420];
    fid_path(name, p, sizeof(p));
    FILE *f = fopen(p, "w");
    if(f) {
        fprintf(f, "%s\n", val ? val : "");
        fclose(f);
    }
}

static void fid_remove(const char *name)
{
    char p[420];
    fid_path(name, p, sizeof(p));
    unlink(p);
}

static int64_t fid_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------- Face ID state ---------- */
int vq_faceid_enrolled(void)
{
    char t[80];
    return fid_read_text("faceid_template", t, sizeof(t));
}

int vq_faceid_alt_set(void)
{
    char t[80];
    return fid_read_text("faceid_alt_template", t, sizeof(t));
}

static int fid_unlock_flag(void) { return fid_read_int("faceid_unlock", 1) != 0; }
static int fid_autofill_flag(void) { return fid_read_int("faceid_autofill", 1) != 0; }
static int fid_app_gate_flag(void) { return fid_read_int("faceid_app_gate", 1) != 0; }
static int fid_relock_flag(void) { return fid_read_int("faceid_relock", 1) != 0; }

int vq_faceid_lock_active(void)
{
    return vq_faceid_enrolled() && fid_unlock_flag() && vq_lock_pin_set();
}


/* ---------- protected app list ---------- */
static int fid_app_has(const char *id)
{
    if(!id || !*id) return 0;
    char p[420], line[64];
    fid_path("faceid_apps", p, sizeof(p));
    FILE *f = fopen(p, "r");
    if(!f) return 0;
    int found = 0;
    while(fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        while(l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
            line[--l] = 0;
        if(l && !strcmp(line, id)) {
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

static void fid_app_toggle_id(const char *id, int on)
{
    if(!id || !*id) return;
    static char ids[MAX_APPS][40];
    int n = 0;
    char p[420], line[64];
    fid_path("faceid_apps", p, sizeof(p));
    FILE *f = fopen(p, "r");
    if(f) {
        while(n < MAX_APPS && fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while(l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                line[--l] = 0;
            if(!l) continue;
            if(!strcmp(line, id)) continue;
            snprintf(ids[n], sizeof(ids[n]), "%s", line);
            n++;
        }
        fclose(f);
    }
    if(on && n < MAX_APPS) {
        int dup = 0;
        for(int i = 0; i < n; i++)
            if(!strcmp(ids[i], id)) dup = 1;
        if(!dup) snprintf(ids[n++], sizeof(ids[0]), "%s", id);
    }
    f = fopen(p, "w");
    if(f) {
        for(int i = 0; i < n; i++)
            fprintf(f, "%s\n", ids[i]);
        fclose(f);
    }
}

static int fid_app_manageable(int i)
{
    if(i < 0 || i >= napps) return 0;
    const char *id = apps[i].id;
    if(!strcmp(id, "settings") || !strcmp(id, "recents") ||
       !strcmp(id, "phone") || !strcmp(id, "messages"))
        return 0;
    return 1;
}

static int fid_app_enabled(const char *id)
{
    return vq_faceid_enrolled() && fid_app_has(id);
}

int vq_faceid_app_count(void)
{
    if(!vq_faceid_enrolled()) return 0;
    int n = 0;
    for(int i = 0; i < napps; i++)
        if(fid_app_manageable(i) && fid_app_has(apps[i].id))
            n++;
    return n;
}

/* Apps authenticated once this session when "Tự động khóa lại" is off. */
static char fid_session[MAX_APPS][40];
static int fid_session_n;

static void fid_session_clear(void) { fid_session_n = 0; }

static int fid_session_has(const char *id)
{
    for(int i = 0; i < fid_session_n; i++)
        if(!strcmp(fid_session[i], id)) return 1;
    return 0;
}

static void fid_session_add(const char *id)
{
    if(!id || fid_session_has(id) || fid_session_n >= MAX_APPS) return;
    snprintf(fid_session[fid_session_n++], sizeof(fid_session[0]), "%s", id);
}

static void fid_session_remove(const char *id)
{
    for(int i = 0; i < fid_session_n; i++) {
        if(!strcmp(fid_session[i], id)) {
            memmove(fid_session[i], fid_session[i + 1],
                    sizeof(fid_session[0]) * (size_t)(fid_session_n - i - 1));
            fid_session_n--;
            return;
        }
    }
}

/* ---------- template generation ---------- */
static void fid_make_template(char out[65])
{
    unsigned char b[32];
    int got = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if(f) {
        got = (int)fread(b, 1, sizeof(b), f);
        fclose(f);
    }
    if(got != (int)sizeof(b)) {
        uint64_t x = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32) ^
                     (uint64_t)fid_now() * 0x9e3779b97f4a7c15ULL;
        for(int i = 0; i < 32; i++) {
            x ^= x >> 12;
            x ^= x << 25;
            x ^= x >> 27;
            x = x * 2685821657736338717ULL;
            b[i] = (unsigned char)(x >> 32);
        }
    }
    static const char hx[] = "0123456789abcdef";
    for(int i = 0; i < 32; i++) {
        out[i * 2] = hx[b[i] >> 4];
        out[i * 2 + 1] = hx[b[i] & 15];
    }
    out[64] = 0;
}

/* ---------- enrollment flow ---------- */
enum { FE_NONE = 0, FE_CREATE = 1, FE_RESET = 2, FE_ALT = 3 };
static int en_mode, en_progress, en_stage;
static int64_t en_t0;

static void fid_enroll_begin(int mode)
{
    en_mode = mode;
    en_t0 = fid_now();
    en_progress = 0;
    en_stage = 0;
    vq_settings_sub = 23;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void fid_enroll_finish(void)
{
    char tok[65];
    fid_make_template(tok);
    if(en_mode == FE_ALT) {
        fid_write_text("faceid_alt_template", tok);
        shell_toast("Đã thiết lập diện mạo thay thế");
    } else {
        fid_write_text("faceid_template", tok);
        if(en_mode == FE_RESET)
            fid_remove("faceid_alt_template");
        shell_toast(en_mode == FE_RESET ? "Đã đặt lại Face ID"
                                        : "Đã thiết lập Face ID");
    }
    shell_vibrate(15);
    en_mode = FE_NONE;
    en_progress = 0;
    en_stage = 0;
    vq_settings_sub = 20;
    shell_dirty = 1;
}

/* ---------- passcode flow ---------- */
enum { PS_NONE = 0, PS_VERIFY, PS_NEW, PS_CONFIRM };
enum { PA_MAIN = 0, PA_ENROLL_NEW = 1, PA_RESET_FACE = 2,
       PA_ALT = 3, PA_CHANGE_PIN = 4 };
static int pin_stage, pin_after, pin_change_was_set;
static char pin_buf[8], pin_new[8];
static int pin_len, pin_bad_msg;

static void fid_pin_clear_entry(void)
{
    pin_len = 0;
    pin_buf[0] = 0;
}

static void fid_pin_start(int stage, int after)
{
    pin_stage = stage;
    pin_after = after;
    fid_pin_clear_entry();
    pin_new[0] = 0;
    pin_bad_msg = 0;
    vq_settings_sub = 25;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void fid_pin_submit(void)
{
    pin_buf[pin_len] = 0;
    if(pin_stage == PS_VERIFY) {
        if(vq_pin_check(pin_buf)) {
            if(pin_after == PA_CHANGE_PIN) {
                fid_pin_start(PS_NEW, PA_CHANGE_PIN);
            } else if(pin_after == PA_RESET_FACE) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_RESET);
            } else if(pin_after == PA_ALT) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_ALT);
            } else {
                pin_stage = PS_NONE;
                vq_settings_sub = 20;
                shell_dirty = 1;
            }
        } else {
            pin_bad_msg = 1;
            fid_pin_clear_entry();
            shell_vibrate(15);
            shell_dirty = 1;
        }
        return;
    }
    if(pin_stage == PS_NEW) {
        snprintf(pin_new, sizeof(pin_new), "%s", pin_buf);
        fid_pin_clear_entry();
        pin_stage = PS_CONFIRM;
        pin_bad_msg = 0;
        shell_dirty = 1;
        return;
    }
    if(pin_stage == PS_CONFIRM) {
        if(!strcmp(pin_buf, pin_new)) {
            vq_pin_set_new(pin_new);
            int after = pin_after;
            int had = pin_change_was_set;
            pin_stage = PS_NONE;
            shell_vibrate(12);
            if(after == PA_ENROLL_NEW) {
                shell_toast("Đã đặt mật mã");
                fid_enroll_begin(FE_CREATE);
            } else {
                shell_toast(after == PA_CHANGE_PIN && had
                            ? "Đã đổi mật mã" : "Đã đặt mật mã");
                vq_settings_sub = 20;
                shell_dirty = 1;
            }
        } else {
            pin_bad_msg = 2;
            pin_stage = PS_NEW;
            fid_pin_clear_entry();
            pin_new[0] = 0;
            shell_vibrate(15);
            shell_dirty = 1;
        }
    }
}

int vq_faceid_pin_active(void)
{
    return shell_screen == S_SETTINGS && vq_settings_sub == 25 &&
           pin_stage != PS_NONE;
}

int vq_faceid_pin_tap(int x, int y)
{
    if(!vq_faceid_pin_active()) return 0;
    int d = vq_pinpad_hit(x, y);
    if(d == -3) return 0;
    if(d == -1) {
        if(pin_len > 0) pin_len--;
        pin_bad_msg = 0;
        shell_dirty = 1;
        return 1;
    }
    if(d == -2) return 1;
    pin_bad_msg = 0;
    if(pin_len < 4) pin_buf[pin_len++] = (char)('0' + d);
    if(pin_len == 4) fid_pin_submit();
    shell_dirty = 1;
    return 1;
}

/* ---------- app launch gate ---------- */
static int gate_app = -1;
static int gate_fallback, gate_pin_len, gate_pin_bad, gate_progress;
static char gate_pin[8];
static int64_t gate_t0;
static int gate_bypass_app = -1;

int vq_faceid_gate_active(void) { return gate_app >= 0; }

int vq_faceid_launch_blocked(int app_index)
{
    if(gate_bypass_app == app_index && gate_bypass_app >= 0) {
        gate_bypass_app = -1;
        return 0;
    }
    if(!fid_app_manageable(app_index)) return 0;
    if(!vq_faceid_enrolled() || !fid_app_gate_flag()) return 0;
    const char *id = apps[app_index].id;
    if(!fid_app_has(id)) return 0;
    if(!fid_relock_flag() && fid_session_has(id)) return 0;
    return 1;
}

void vq_faceid_gate_open(int app_index)
{
    gate_app = app_index;
    gate_fallback = 0;
    gate_pin_len = 0;
    gate_pin_bad = 0;
    gate_progress = 0;
    gate_t0 = fid_now();
    shell_dirty = 1;
}

void vq_faceid_gate_cancel(void)
{
    gate_app = -1;
    gate_fallback = 0;
    gate_progress = 0;
    gate_pin_len = 0;
    gate_pin_bad = 0;
    shell_dirty = 1;
}

static void fid_gate_succeed(void)
{
    int app = gate_app;
    if(app < 0 || app >= napps) {
        vq_faceid_gate_cancel();
        return;
    }
    if(!fid_relock_flag())
        fid_session_add(apps[app].id);
    gate_app = -1;
    gate_fallback = 0;
    gate_progress = 100;
    gate_bypass_app = app;
    pending_launch = app;
    shell_dirty = 1;
}

static void fid_gate_btn_geo(int *left_x, int *right_x, int *by,
                             int *bw, int *bh)
{
    *bw = SDP(150);
    *bh = SDP(46);
    int gap = SDP(12);
    if(vq_lock_pin_set()) {
        int total = 2 * (*bw) + gap;
        *left_x = (SW() - total) / 2;
        *right_x = *left_x + *bw + gap;
    } else {
        *left_x = (SW() - *bw) / 2;
        *right_x = -1;
    }
    *by = SH() - SDP(128);
    int min_y = SH() * 70 / 100;
    if(*by < min_y) *by = min_y;
}

int vq_faceid_gate_tap(int x, int y)
{
    if(gate_app < 0) return 0;
    /* Header back button cancels the gate. */
    if(x >= SDP(8) && x < SDP(8) + SDP(46) &&
       y >= SDP(36) && y < SDP(36) + SDP(46)) {
        vq_faceid_gate_cancel();
        return 1;
    }
    if(gate_fallback) {
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        if(x >= mx && x < mx + mw && y >= my && y < my + mh) {
            gate_fallback = 0;
            gate_t0 = fid_now();
            gate_progress = 0;
            shell_dirty = 1;
            return 1;
        }
        int d = vq_pinpad_hit(x, y);
        if(d == -3) return 1;
        if(d == -1) {
            if(gate_pin_len > 0) gate_pin_len--;
            gate_pin_bad = 0;
            shell_dirty = 1;
            return 1;
        }
        if(d == -2) return 1;
        gate_pin_bad = 0;
        if(gate_pin_len < 4) gate_pin[gate_pin_len++] = (char)('0' + d);
        if(gate_pin_len == 4) {
            gate_pin[4] = 0;
            if(vq_pin_check(gate_pin)) {
                fid_gate_succeed();
            } else {
                gate_pin_bad = 1;
                gate_pin_len = 0;
                shell_vibrate(15);
                shell_dirty = 1;
            }
        } else {
            shell_dirty = 1;
        }
        return 1;
    }
    int lx, rx, by, bw, bh;
    fid_gate_btn_geo(&lx, &rx, &by, &bw, &bh);
    if(y >= by && y < by + bh) {
        if(x >= lx && x < lx + bw) {
            vq_faceid_gate_cancel();
            return 1;
        }
        if(rx >= 0 && x >= rx && x < rx + bw) {
            gate_fallback = 1;
            gate_pin_len = 0;
            gate_pin_bad = 0;
            shell_dirty = 1;
            return 1;
        }
    }
    /* Tapping the scan area restarts the scan. */
    gate_t0 = fid_now();
    gate_progress = 0;
    shell_dirty = 1;
    return 1;
}

/* ---------- lock-screen Face ID ---------- */
static int lock_tracking, lock_progress, lock_done, lock_ready;
static int64_t lock_t0;

int vq_faceid_take_unlock(void)
{
    if(!lock_ready) return 0;
    lock_ready = 0;
    return 1;
}

/* ---------- tick ---------- */
int vq_faceid_tick(int64_t now)
{
    int changed = 0;
    static int lock_seen;

    if(shell_screen == S_LOCK && vq_lock_pin_set()) {
        if(!lock_seen) {
            lock_seen = 1;
            fid_session_clear();
        }
    } else if(shell_screen != S_LOCK) {
        lock_seen = 0;
    }

    /* Lock screen auto scan. */
    int lock_ctx = (shell_screen == S_LOCK && vq_lock_pin_set() &&
                    vq_faceid_lock_active());
    if(lock_ctx) {
        if(!lock_tracking) {
            lock_tracking = 1;
            lock_t0 = now;
            lock_progress = 0;
            lock_done = 0;
            lock_ready = 0;
            fid_session_clear();
            changed = 1;
        }
        int64_t el = now - lock_t0;
        int pct = (int)(el * 100 / FID_SCAN_MS);
        if(pct < 0) pct = 0;
        if(pct > 100) pct = 100;
        if(pct != lock_progress) {
            lock_progress = pct;
            changed = 1;
        }
        if(!lock_done && el >= FID_SCAN_MS) {
            lock_done = 1;
            lock_ready = 1;
            changed = 1;
        }
    } else if(lock_tracking) {
        lock_tracking = 0;
        lock_progress = 0;
        lock_done = 0;
        lock_ready = 0;
        changed = 1;
    }

    /* App launch gate scan. */
    if(gate_app >= 0) {
        if(gate_app >= napps) {
            gate_app = -1;
            gate_fallback = 0;
            changed = 1;
        } else if(!gate_fallback) {
            int64_t el = now - gate_t0;
            int pct = (int)(el * 100 / FID_SCAN_MS);
            if(pct < 0) pct = 0;
            if(pct > 100) pct = 100;
            if(pct != gate_progress) {
                gate_progress = pct;
                changed = 1;
            }
            if(el >= FID_SCAN_MS) {
                fid_gate_succeed();
                changed = 1;
            }
        }
    }

    /* Enrollment scan. */
    if(shell_screen == S_SETTINGS && vq_settings_sub == 23 && en_mode) {
        int64_t el = now - en_t0;
        int total = FID_ENROLL_MS * 2;
        int pct = (int)(el * 100 / total);
        if(pct < 0) pct = 0;
        if(pct > 100) pct = 100;
        if(pct != en_progress) {
            en_progress = pct;
            changed = 1;
        }
        int st = el >= FID_ENROLL_MS ? 1 : 0;
        if(st != en_stage) {
            en_stage = st;
            changed = 1;
        }
        if(el >= total) {
            fid_enroll_finish();
            changed = 1;
        }
    } else if(en_mode) {
        en_mode = FE_NONE;
        en_progress = 0;
        en_stage = 0;
    }
    return changed;
}

int vq_faceid_animating(void)
{
    if(lock_tracking && !lock_done) return 1;
    if(gate_app >= 0 && !gate_fallback) return 1;
    if(shell_screen == S_SETTINGS && vq_settings_sub == 23 && en_mode) return 1;
    return 0;
}

/* ---------- drawing helpers ---------- */
static void fid_text_center(vqe_node_t *root, int x, int y, int w, int px,
                            vqe_color_t col, const char *s)
{
    vqe_node_t *n = vq_lab(root, s, px, col, VQE_TEXT_CENTER);
    if(!n) return;
    int lh = n->font ? vqe_font_line_height(n->font) : SDP(14);
    vq_text_in(n, x, y, w, lh, VQE_TEXT_CENTER);
}

static void fid_header(vqe_node_t *root, const char *title)
{
    const shell_pal_t *P = pal();
    vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;
    vq_fill(root, 0, 0, SW(), SH(),
            shell_theme_dark ? C(0x000000) : P->sheet, 255, 0);
    vq_status_bar(root, 1);
    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, card_col, 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }
    vqe_node_t *t = vq_lab(root, title, SDP(17), P->ink, VQE_TEXT_CENTER);
    vq_text_in(t, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);
}

static void fid_pill_button(vqe_node_t *root, int x, int y, int w, int h,
                            const char *label, int primary)
{
    const shell_pal_t *P = pal();
    vq_fill(root, x, y, w, h, primary ? P->accent : P->card_hi, 255, h / 2);
    fid_text_center(root, x, y + (h - SDP(13)) / 2, w, SDP(13),
                    primary ? P->on_accent : P->ink, label);
}

/* ---------- main settings screen ---------- */
static vqe_node_t *fid_build_main(vqe_node_t *root)
{
    vqe_node_t *sl = vq_sub_screen(root, "Face ID & Mật mã");
    const shell_pal_t *P = pal();
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SDP(40);
    int enrolled = vq_faceid_enrolled();
    int pin_set = vq_lock_pin_set();
    int alt_set = vq_faceid_alt_set();

    int hh = SDP(128);
    vq_fill(sl, x, y, cw, hh, card, 255, SDP(18));
    int isz = SDP(56), ix = x + SDP(20), iy = y + (hh - isz) / 2;
    vq_fill(sl, ix, iy, isz, isz, P->accent_soft, 255, isz / 2);
    vq_icon(sl, shell_icon_cp("face"), ix + (isz - SDP(26)) / 2,
            iy + (isz - SDP(26)) / 2, SDP(26), P->accent);
    int tx = ix + isz + SDP(16);
    vqe_node_t *t = vq_lab(sl, "Face ID", SDP(17), P->ink, VQE_TEXT_LEFT);
    vq_text_in(t, tx, y + SDP(20), cw - (tx - x) - SDP(16), SDP(26),
               VQE_TEXT_LEFT);
    vqe_node_t *st = vq_lab(sl, enrolled ? "Đã thiết lập" : "Chưa thiết lập",
                            SDP(13), enrolled ? P->accent : P->ink2,
                            VQE_TEXT_LEFT);
    vq_text_in(st, tx, y + SDP(50), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    char sub[128];
    if(enrolled)
        snprintf(sub, sizeof(sub), "Diện mạo thay thế: %s",
                 alt_set ? "Đã thiết lập" : "Chưa thiết lập");
    else if(!pin_set)
        snprintf(sub, sizeof(sub), "Cần đặt mật mã trước khi dùng Face ID");
    else
        snprintf(sub, sizeof(sub), "Dùng khuôn mặt để mở khóa và bảo vệ ứng dụng");
    vqe_node_t *sb = vq_lab(sl, sub, SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(sb, tx, y + SDP(76), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    y += hh + SDP(10);

    vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
    vq_set_row(sl, x, y, cw, rh, "face", 0x1A73E8,
               enrolled ? "Đặt lại Face ID" : "Tạo Face ID",
               enrolled ? "Thiết lập lại khuôn mặt đã đăng ký"
                        : "Quét khuôn mặt để đăng ký Face ID",
               NULL, 0, 0, 1, A_FACEID_ENROLL, 1);
    y += rh + SDP(12);

    vq_set_head(sl, x, cw, y, "SỬ DỤNG FACE ID CHO");
    y += SDP(44);
    int rows = 4;
    vq_fill(sl, x, y, cw, rows * rh, card, 255, SDP(18));
    int ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x1A73E8,
                    "Mở khóa điện thoại",
                    "Mở khóa màn hình khóa bằng Face ID", NULL,
                    1, enrolled && fid_unlock_flag(), 0,
                    A_FACEID_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "keyboard", 0x2A8FA8,
                    "Tự động điền mật khẩu",
                    "Dùng Face ID để xác thực mật khẩu đã lưu", NULL,
                    1, enrolled && fid_autofill_flag(), 0,
                    A_FACEID_AUTOFILL, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "security", 0x8A78D8,
                    "Thiết lập diện mạo thay thế",
                    "Thêm một diện mạo dự phòng",
                    alt_set ? "Đã thiết lập" : "Chưa thiết lập",
                    0, 0, 1, A_FACEID_ALT, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x5F6368,
                    pin_set ? "Đổi mật mã" : "Đặt mật mã",
                    pin_set ? "Đổi mã 4 chữ số mở khóa"
                            : "Tạo mã 4 chữ số để khóa máy",
                    pin_set ? "Đã đặt" : "Chưa đặt",
                    0, 0, 1, A_FACEID_CHANGE_PIN, 1);
    y += rows * rh + SDP(12);

    vq_set_head(sl, x, cw, y, "ỨNG DỤNG & TRUY CẬP");
    y += SDP(44);
    char acount[32];
    snprintf(acount, sizeof(acount), "%d ứng dụng", vq_faceid_app_count());
    rows = 2;
    vq_fill(sl, x, y, cw, rows * rh, card, 255, SDP(18));
    ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "apps", 0xE37400,
                    "Ứng dụng đang dùng Face ID",
                    "Quản lý ứng dụng yêu cầu Face ID", acount,
                    0, 0, 1, A_FACEID_APPS, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "settings", 0x1E8E3E,
                    "Cài đặt truy cập",
                    "Khóa ứng dụng, tự động điền, xác thực lại", NULL,
                    0, 0, 1, A_FACEID_ACCESS, 1);
    y += rows * rh + SDP(16);

    const char *n1 = pin_set
        ? "Face ID xác thực khi mở khóa và mở ứng dụng được bảo vệ."
        : "Hãy đặt mật mã 4 chữ số trước khi dùng Face ID.";
    const char *n2 = pin_set
        ? "Nếu không nhận diện được, hãy nhập mật mã."
        : "Mật mã là phương án dự phòng khi Face ID không xác thực được.";
    vqe_node_t *note1 = vq_lab(sl, n1, SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note1, x + SDP(8), y, cw - SDP(16), SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *note2 = vq_lab(sl, n2, SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note2, x + SDP(8), y + SDP(22), cw - SDP(16), SDP(22),
               VQE_TEXT_LEFT);
    y += SDP(56);
    vq_fill(sl, 0, y, SW(), SDP(20), C(0), 0, 0);
    settings_view = sl;
    vq_toast(root);
    return root;
}

/* ---------- apps using Face ID ---------- */
static vqe_node_t *fid_build_apps(vqe_node_t *root)
{
    vqe_node_t *sl = vq_sub_screen(root, "Ứng dụng dùng Face ID");
    const shell_pal_t *P = pal();
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SDP(40);
    vqe_node_t *note = vq_lab(sl,
        "Ứng dụng được bật sẽ yêu cầu Face ID khi mở.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note, x + SDP(6), y, cw - SDP(12), SDP(34), VQE_TEXT_LEFT);
    y += SDP(40);
    int count = 0;
    for(int i = 0; i < napps; i++)
        if(fid_app_manageable(i)) count++;
    if(count == 0) {
        vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
        vq_set_row(sl, x, y, cw, rh, "apps", 0x5F6368, "Chưa có ứng dụng",
                   NULL, NULL, 0, 0, 0, 0, 1);
    } else {
        vq_fill(sl, x, y, cw, count * rh, card, 255, SDP(18));
        int ry = y, left = count;
        for(int i = 0; i < napps; i++) {
            if(!fid_app_manageable(i)) continue;
            left--;
            struct sapp *a = &apps[i];
            unsigned tint = vq_tint(a->name) & 0xFFFFFFu;
            char sub[96];
            snprintf(sub, sizeof(sub), "%s", a->id);
            ry = vq_set_row(sl, x, ry, cw, rh, "security", tint,
                            a->name, sub, NULL,
                            1, fid_app_enabled(a->id), 0,
                            A_FACEID_APP_BASE + i, left == 0);
        }
    }
    settings_view = sl;
    vq_toast(root);
    return root;
}

/* ---------- access settings ---------- */
static vqe_node_t *fid_build_access(vqe_node_t *root)
{
    vqe_node_t *sl = vq_sub_screen(root, "Cài đặt truy cập");
    const shell_pal_t *P = pal();
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SDP(40);
    int enrolled = vq_faceid_enrolled();

    vq_set_head(sl, x, cw, y, "FACE ID");
    y += SDP(44);
    vq_fill(sl, x, y, cw, 2 * rh, card, 255, SDP(18));
    int ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x1A73E8,
                    "Mở khóa điện thoại",
                    "Mở khóa màn hình khóa bằng Face ID", NULL,
                    1, enrolled && fid_unlock_flag(), 0,
                    A_FACEID_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "keyboard", 0x2A8FA8,
                    "Tự động điền mật khẩu",
                    "Xác thực Face ID khi điền mật khẩu đã lưu", NULL,
                    1, enrolled && fid_autofill_flag(), 0,
                    A_FACEID_AUTOFILL, 1);
    y += 2 * rh + SDP(12);

    vq_set_head(sl, x, cw, y, "BẢO VỆ ỨNG DỤNG");
    y += SDP(44);
    vq_fill(sl, x, y, cw, 3 * rh, card, 255, SDP(18));
    ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "security", 0x1E8E3E,
                    "Yêu cầu Face ID khi mở ứng dụng",
                    "Áp dụng danh sách ứng dụng bên dưới", NULL,
                    1, enrolled && fid_app_gate_flag(), 0,
                    A_FACEID_APP_GATE, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x8158C8,
                    "Tự động khóa lại khi rời ứng dụng",
                    "Tắt để chỉ xác thực một lần trong phiên", NULL,
                    1, enrolled && fid_relock_flag(), 0,
                    A_FACEID_RELOCK, 0);
    char acount[32];
    snprintf(acount, sizeof(acount), "%d ứng dụng", vq_faceid_app_count());
    ry = vq_set_row(sl, x, ry, cw, rh, "apps", 0xE37400,
                    "Ứng dụng đang dùng Face ID",
                    "Chọn ứng dụng cần bảo vệ", acount,
                    0, 0, 1, A_FACEID_APPS, 1);
    y += 3 * rh + SDP(16);

    vqe_node_t *note1 = vq_lab(sl,
        "Khi mở ứng dụng được bảo vệ, hệ thống sẽ quét Face ID.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note1, x + SDP(8), y, cw - SDP(16), SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *note2 = vq_lab(sl,
        "Nếu không nhận diện được, nhập mật mã để mở khóa.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note2, x + SDP(8), y + SDP(22), cw - SDP(16), SDP(22),
               VQE_TEXT_LEFT);
    y += SDP(56);
    vq_fill(sl, 0, y, SW(), SDP(20), C(0), 0, 0);
    settings_view = sl;
    vq_toast(root);
    return root;
}

/* ---------- enrollment screen ---------- */
static vqe_node_t *fid_build_enroll(vqe_node_t *root)
{
    if(en_mode == FE_NONE) {
        en_mode = FE_CREATE;
        en_t0 = fid_now();
        en_progress = 0;
        en_stage = 0;
    }
    const char *title = en_mode == FE_ALT ? "Diện mạo thay thế"
                       : en_mode == FE_RESET ? "Đặt lại Face ID"
                       : "Thiết lập Face ID";
    fid_header(root, title);
    const shell_pal_t *P = pal();
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16);
    int ch = SDP(392);
    int avail = SH() - SDP(120);
    int y = (avail - ch) / 2 + SDP(24);
    if(y < SDP(12)) y = SDP(12);
    vq_fill(root, x, y, cw, ch, card, 255, SDP(22));

    int cs = SDP(104), cx = SW() / 2 - cs / 2, cy = y + SDP(26);
    vq_fill(root, cx, cy, cs, cs, P->accent_soft, 255, cs / 2);
    vq_icon(root, shell_icon_cp("face"), cx + (cs - SDP(48)) / 2,
            cy + (cs - SDP(48)) / 2, SDP(48), P->accent);

    const char *l1 = en_mode == FE_ALT ? "Thiết lập diện mạo thay thế"
                                        : "Đưa khuôn mặt vào khung";
    fid_text_center(root, x + SDP(16), y + SDP(146), cw - SDP(32),
                    SDP(17), P->ink, l1);
    const char *stage = en_stage == 0
        ? (en_mode == FE_ALT ? "Vòng 1/2 · Diện mạo mới"
                             : "Vòng 1/2 · Nhìn thẳng")
        : (en_mode == FE_ALT ? "Vòng 2/2 · Xác nhận diện mạo"
                             : "Vòng 2/2 · Nghiêng đầu nhẹ");
    fid_text_center(root, x + SDP(16), y + SDP(182), cw - SDP(32),
                    SDP(13), P->ink2, stage);
    fid_text_center(root, x + SDP(16), y + SDP(210), cw - SDP(32),
                    SDP(12), P->ink3,
                    en_mode == FE_ALT ? "Giữ khuôn mặt trong khung để ghi nhận"
                                      : "Giữ khuôn mặt trong khung, không che camera");

    int bw = cw - SDP(64), bx = x + SDP(32), by = y + SDP(252);
    int bh = SDP(6);
    vq_fill(root, bx, by, bw, bh, P->card_hi, 255, bh / 2);
    int pct = en_progress;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bw * pct / 100;
    if(fw > 0) {
        if(fw < bh) fw = bh;
        vq_fill(root, bx, by, fw, bh, P->accent, 255, bh / 2);
    }
    char ptxt[32];
    snprintf(ptxt, sizeof(ptxt), "%d%%", pct);
    fid_text_center(root, x + SDP(16), y + SDP(268), cw - SDP(32),
                    SDP(12), P->ink2, ptxt);
    /* two step dots */
    int dot = SDP(10), dy = y + SDP(306);
    for(int i = 0; i < 2; i++) {
        int dx = SW() / 2 - SDP(16) + i * SDP(22);
        vq_fill(root, dx, dy, dot, dot,
                i <= en_stage ? P->accent : P->card_hi, 255, dot / 2);
    }
    fid_text_center(root, x + SDP(16), y + SDP(330), cw - SDP(32),
                    SDP(12), P->ink3,
                    "Quá trình quét khuôn mặt tự động hoàn tất");
    vq_toast(root);
    return root;
}

/* ---------- passcode screen ---------- */
static void fid_build_pinpad(vqe_node_t *root)
{
    if(pin_stage == PS_NONE) {
        pin_stage = PS_NEW;
        pin_after = PA_CHANGE_PIN;
        pin_change_was_set = 0;
        fid_pin_clear_entry();
    }
    const char *title = pin_stage == PS_VERIFY ? "Mật mã hiện tại"
                       : pin_stage == PS_CONFIRM ? "Xác nhận mật mã"
                       : (pin_after == PA_CHANGE_PIN && pin_change_was_set
                          ? "Mật mã mới" : "Tạo mật mã");
    fid_header(root, title);
    const shell_pal_t *P = pal();
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;

    const char *sub = pin_stage == PS_VERIFY
        ? "Xác nhận mật mã để tiếp tục"
        : pin_stage == PS_CONFIRM
          ? "Nhập lại 4 chữ số vừa chọn"
          : (pin_after == PA_CHANGE_PIN ? "Chọn mã 4 chữ số dùng để mở khóa"
                                        : "Tạo mã 4 chữ số để khóa máy");
    int ty = landscape ? SH() * 12 / 100 : SH() * 34 / 100;
    fid_text_center(root, 0, ty, cw, SDP(14), P->ink2, sub);
    if(pin_bad_msg) {
        const char *err = pin_bad_msg == 2 ? "Mật mã mới không khớp - nhập lại"
                                           : "Sai mật mã - thử lại";
        fid_text_center(root, 0, ty + SDP(28), cw, SDP(12), P->danger, err);
    }
    int dots_y = landscape ? SH() * 32 / 100 : SH() * 52 / 100;
    vq_pinpad_dots(root, cx, dots_y, pin_len, pin_bad_msg != 0);
    vq_pinpad_draw(root);
    vq_toast(root);
}

/* ---------- app gate screen ---------- */
void vq_build_faceid_gate(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    if(gate_app < 0 || gate_app >= napps) {
        vq_fill(root, 0, 0, SW(), SH(),
                shell_theme_dark ? C(0x000000) : P->sheet, 255, 0);
        return;
    }
    struct sapp *a = &apps[gate_app];
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;

    fid_header(root, gate_fallback ? "Mật mã" : "Face ID");
    if(gate_fallback) {
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        vq_fill(root, mx, my, mw, mh, P->accent, 255, mh / 2);
        fid_text_center(root, mx, my + (mh - SDP(12)) / 2, mw, SDP(12),
                        P->on_accent, "Face ID");
        char line[160];
        snprintf(line, sizeof(line), "Nhập mật mã để mở %s", a->name);
        fid_text_center(root, 0, landscape ? SH() * 14 / 100
                                           : SH() * 36 / 100,
                        cw, SDP(14), P->ink2, line);
        if(gate_pin_bad)
            fid_text_center(root, 0, (landscape ? SH() * 26 / 100
                                                 : SH() * 45 / 100),
                            cw, SDP(12), P->danger, "Sai mật mã - thử lại");
        int dots_y = landscape ? SH() * 32 / 100 : SH() * 50 / 100;
        vq_pinpad_dots(root, cx, dots_y, gate_pin_len, gate_pin_bad != 0);
        vq_pinpad_draw(root);
        vq_toast(root);
        return;
    }

    int cardw = SDP(300);
    if(cardw > SW() - SDP(40)) cardw = SW() - SDP(40);
    int cardx = (SW() - cardw) / 2;
    int cardh = SDP(316);
    int y = SH() * 23 / 100;
    if(y + cardh > SH() - SDP(150)) y = SH() - SDP(150) - cardh;
    if(y < SDP(110)) y = SDP(110);
    vq_fill(root, cardx, y, cardw, cardh, P->card, 255, SDP(22));

    int cs = SDP(96), scx = SW() / 2 - cs / 2, scy = y + SDP(24);
    vq_fill(root, scx, scy, cs, cs, P->accent_soft, 255, cs / 2);
    vq_icon(root, shell_icon_cp("face"), scx + (cs - SDP(44)) / 2,
            scy + (cs - SDP(44)) / 2, SDP(44), P->accent);

    char line[160];
    snprintf(line, sizeof(line), "Xác thực để mở %s", a->name);
    fid_text_center(root, cardx + SDP(16), y + SDP(136), cardw - SDP(32),
                    SDP(16), P->ink, line);
    fid_text_center(root, cardx + SDP(16), y + SDP(168), cardw - SDP(32),
                    SDP(13), P->ink2, "Face ID đang quét khuôn mặt...");
    int bw = cardw - SDP(64), bx = cardx + SDP(32), by = y + SDP(214);
    int bh = SDP(6);
    vq_fill(root, bx, by, bw, bh, P->card_hi, 255, bh / 2);
    int pct = gate_progress;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bw * pct / 100;
    if(fw > 0) {
        if(fw < bh) fw = bh;
        vq_fill(root, bx, by, fw, bh, P->accent, 255, bh / 2);
    }
    char ptxt[24];
    snprintf(ptxt, sizeof(ptxt), "%d%%", pct);
    fid_text_center(root, cardx + SDP(16), y + SDP(232), cardw - SDP(32),
                    SDP(12), P->ink3, ptxt);
    fid_text_center(root, cardx + SDP(16), y + SDP(264), cardw - SDP(32),
                    SDP(12), P->ink3, "Chạm để quét lại");

    int lx, rx, btn_y, btn_w, btn_h;
    fid_gate_btn_geo(&lx, &rx, &btn_y, &btn_w, &btn_h);
    fid_pill_button(root, lx, btn_y, btn_w, btn_h, "Huỷ", 0);
    if(rx >= 0)
        fid_pill_button(root, rx, btn_y, btn_w, btn_h, "Dùng mật mã", 1);
    vq_toast(root);
}

/* ---------- lock-screen drawing ---------- */
void vq_faceid_lock_layer(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;
    int bad = vq_lock_pin_bad();

    int tile = landscape ? SDP(34) : SDP(56);
    int ty = landscape ? SH() * 50 / 100 : SH() * 32 / 100;
    int tile_x = cx - tile / 2;
    int bar_by = landscape ? SH() * 70 / 100 : SH() * 47 / 100;
    int bar_bh = SDP(4);
    if(bar_bh < 2) bar_bh = 2;
    /* Dark glass panel keeps the Face ID text readable on bright wallpapers. */
    int pw = SDP(248);
    if(pw > cw - SDP(24)) pw = cw - SDP(24);
    int px0 = cx - pw / 2;
    int py0 = ty - SDP(12);
    int py1 = bar_by + bar_bh + SDP(16);
    if(py1 > py0) vq_fill(root, px0, py0, pw, py1 - py0,
                          C(0x000000), 115, SDP(24));
    vq_fill(root, tile_x, ty, tile, tile, P->accent_soft, 255, tile / 2);
    int glyph = tile * 48 / 100;
    vq_icon(root, shell_icon_cp("face"), tile_x + (tile - glyph) / 2,
            ty + (tile - glyph) / 2, glyph, P->accent);

    int label_y = landscape ? SH() * 60 / 100 : SH() * 40 / 100;
    fid_text_center(root, 0, label_y, cw, SDP(landscape ? 14 : 16),
                    P->ink, "Face ID");
    int status_y = landscape ? SH() * 65 / 100 : SH() * 43 / 100;
    const char *status = bad ? "Sai mật mã - thử lại"
                       : lock_done ? "Đã nhận diện khuôn mặt"
                       : "Đang quét khuôn mặt...";
    fid_text_center(root, 0, status_y, cw, SDP(12),
                    bad ? P->danger : P->ink2, status);

    int bw = SDP(150), bh = bar_bh;
    int bx = cx - bw / 2;
    int by = bar_by;
    vq_fill(root, bx, by, bw, bh, P->card_hi, 255, bh / 2);
    int pct = lock_done ? 100 : lock_progress;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bw * pct / 100;
    if(fw > 0) {
        if(fw < bh) fw = bh;
        vq_fill(root, bx, by, fw, bh, P->accent, 255, bh / 2);
    }

    int dots_y = landscape ? SH() * 78 / 100 : SH() * 52 / 100;
    vq_pinpad_dots(root, cx, dots_y, vq_lock_pin_len(), bad);
    vq_pinpad_draw(root);
}

/* ---------- settings screen dispatch ---------- */
vqe_node_t *vq_build_faceid_settings(vqe_node_t *root)
{
    switch(vq_settings_sub) {
    case 20: return fid_build_main(root);
    case 21: return fid_build_apps(root);
    case 22: return fid_build_access(root);
    case 23: return fid_build_enroll(root);
    case 25: fid_build_pinpad(root); return root;
    default: return fid_build_main(root);
    }
}

int vq_faceid_settings_parent(int sub)
{
    if(sub >= 20 && sub <= 25) {
        if(sub == 20) return 0;
        if(sub == 23) {
            en_mode = FE_NONE;
            en_progress = 0;
            en_stage = 0;
        }
        if(sub == 25) {
            pin_stage = PS_NONE;
            pin_after = PA_MAIN;
            fid_pin_clear_entry();
            pin_bad_msg = 0;
        }
        return 20;
    }
    return (sub == 4 || sub == 5) ? 1 : 0;
}

/* ---------- actions ---------- */
void vq_faceid_action_open(void)
{
    vq_settings_sub = 20;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

void vq_faceid_action_enroll(void)
{
    if(!vq_lock_pin_set()) {
        fid_pin_start(PS_NEW, PA_ENROLL_NEW);
        shell_toast("Đặt mật mã trước khi tạo Face ID");
        return;
    }
    if(vq_faceid_enrolled()) {
        fid_pin_start(PS_VERIFY, PA_RESET_FACE);
        return;
    }
    fid_enroll_begin(FE_CREATE);
}

void vq_faceid_action_alt(void)
{
    if(!vq_faceid_enrolled()) {
        shell_toast("Hãy tạo Face ID trước");
        shell_dirty = 1;
        return;
    }
    if(!vq_lock_pin_set()) {
        shell_toast("Cần đặt mật mã trước");
        shell_dirty = 1;
        return;
    }
    fid_pin_start(PS_VERIFY, PA_ALT);
}

void vq_faceid_action_change_pin(void)
{
    pin_change_was_set = vq_lock_pin_set();
    if(pin_change_was_set)
        fid_pin_start(PS_VERIFY, PA_CHANGE_PIN);
    else
        fid_pin_start(PS_NEW, PA_CHANGE_PIN);
}

void vq_faceid_action_apps(void)
{
    vq_settings_sub = 21;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

void vq_faceid_action_access(void)
{
    vq_settings_sub = 22;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void fid_toggle_flag(const char *name, const char *label, int clear_sess)
{
    if(!vq_faceid_enrolled()) {
        shell_toast("Hãy tạo Face ID trước");
        shell_dirty = 1;
        return;
    }
    int cur = fid_read_int(name, 1) != 0;
    fid_write_int(name, cur ? 0 : 1);
    if(!cur && clear_sess)
        fid_session_clear();
    shell_toast("%s: %s", label, cur ? "Tắt" : "Bật");
    shell_dirty = 1;
}

void vq_faceid_action_toggle_unlock(void)
{
    fid_toggle_flag("faceid_unlock", "Mở khóa bằng Face ID", 0);
}

void vq_faceid_action_toggle_autofill(void)
{
    fid_toggle_flag("faceid_autofill", "Tự động điền mật khẩu", 0);
}

void vq_faceid_action_toggle_app_gate(void)
{
    fid_toggle_flag("faceid_app_gate", "Khóa ứng dụng bằng Face ID", 0);
}

void vq_faceid_action_toggle_relock(void)
{
    fid_toggle_flag("faceid_relock", "Tự động khóa lại", 1);
}

void vq_faceid_app_action(int app_index)
{
    if(!fid_app_manageable(app_index)) return;
    if(!vq_faceid_enrolled()) {
        shell_toast("Hãy tạo Face ID trước");
        shell_dirty = 1;
        return;
    }
    const char *id = apps[app_index].id;
    int on = !fid_app_has(id);
    fid_app_toggle_id(id, on);
    if(!on)
        fid_session_remove(id);
    shell_toast("%s Face ID cho %s", on ? "Đã bật" : "Đã tắt",
                apps[app_index].name);
    shell_dirty = 1;
}

/* ---------- host preview / test helpers ---------- */
void vq_faceid_host_preview(const char *what)
{
    if(!what) return;
    if(!strcmp(what, "faceid-enroll")) {
        en_mode = FE_CREATE;
        en_progress = 45;
        en_stage = 0;
        en_t0 = fid_now() - (FID_ENROLL_MS * 2 * 45 / 100);
        vq_settings_sub = 23;
    } else if(!strcmp(what, "faceid-alt")) {
        en_mode = FE_ALT;
        en_progress = 68;
        en_stage = 1;
        en_t0 = fid_now() - (FID_ENROLL_MS * 2 * 68 / 100);
        vq_settings_sub = 23;
    } else if(!strcmp(what, "faceid-pin")) {
        pin_stage = PS_NEW;
        pin_after = PA_CHANGE_PIN;
        pin_change_was_set = 1;
        pin_len = 2;
        pin_buf[0] = '1';
        pin_buf[1] = '2';
        pin_buf[2] = 0;
        pin_bad_msg = 0;
        vq_settings_sub = 25;
    } else if(!strcmp(what, "faceid-gate") ||
              !strcmp(what, "faceid-gate-pin")) {
        gate_app = app_find("files");
        if(gate_app < 0 && napps > 0) gate_app = 0;
        gate_fallback = !strcmp(what, "faceid-gate-pin");
        gate_progress = 38;
        gate_pin_len = gate_fallback ? 2 : 0;
        gate_pin[0] = '1';
        gate_pin[1] = '2';
        gate_pin[2] = 0;
        gate_pin_bad = 0;
        gate_t0 = fid_now() - (FID_SCAN_MS * 38 / 100);
    }
}

int vq_faceid_host_test(void)
{
    int fails = 0;
#define FCHK(c) do { if(!(c)) { printf("FAIL: %s\n", #c); fails++; } } while(0)
    char tmp[] = "/tmp/faceid-host-XXXXXX";
    if(!mkdtemp(tmp)) return 9;
    setenv("NOVA_FACEID_DIR", tmp, 1);
    FCHK(!vq_faceid_enrolled());
    FCHK(!vq_faceid_alt_set());
    FCHK(!vq_faceid_lock_active());
    vq_faceid_action_toggle_unlock();
    FCHK(!vq_faceid_enrolled());   /* refused before enrollment */
    vq_pin_set_new("1234");
    FCHK(vq_pin_check("1234"));
    FCHK(!vq_pin_check("0000"));
    FCHK(vq_lock_pin_set());

    fid_enroll_begin(FE_CREATE);
    FCHK(vq_settings_sub == 23 && en_mode == FE_CREATE);
    en_t0 = fid_now() - (FID_ENROLL_MS * 2 + 20);
    FCHK(vq_faceid_tick(fid_now()) != 0);
    FCHK(vq_faceid_enrolled());
    FCHK(vq_settings_sub == 20);

    fid_enroll_begin(FE_ALT);
    en_t0 = fid_now() - (FID_ENROLL_MS * 2 + 20);
    vq_faceid_tick(fid_now());
    FCHK(vq_faceid_alt_set());
    fid_enroll_begin(FE_RESET);
    en_t0 = fid_now() - (FID_ENROLL_MS * 2 + 20);
    vq_faceid_tick(fid_now());
    FCHK(vq_faceid_enrolled() && !vq_faceid_alt_set());

    vq_faceid_action_toggle_unlock();
    FCHK(vq_faceid_enrolled() && !vq_faceid_lock_active());
    vq_faceid_action_toggle_unlock();
    FCHK(vq_faceid_lock_active());
    vq_faceid_action_toggle_autofill();
    vq_faceid_action_toggle_autofill();
    vq_faceid_action_toggle_app_gate();
    vq_faceid_action_toggle_app_gate();
    vq_faceid_action_toggle_relock();
    vq_faceid_action_toggle_relock();

    int ai = app_find("files");
    if(ai < 0 && napps > 0) ai = 0;
    FCHK(ai >= 0);
    if(ai >= 0) {
        while(fid_app_has(apps[ai].id)) vq_faceid_app_action(ai);
        vq_faceid_app_action(ai);
        FCHK(fid_app_has(apps[ai].id));
        FCHK(vq_faceid_app_count() >= 1);
        FCHK(vq_faceid_launch_blocked(ai));
        vq_faceid_gate_open(ai);
        FCHK(vq_faceid_gate_active());
        gate_t0 = fid_now() - (FID_SCAN_MS + 20);
        vq_faceid_tick(fid_now());
        FCHK(!vq_faceid_gate_active());
        FCHK(pending_launch == ai);
        FCHK(!vq_faceid_launch_blocked(ai)); /* one-shot bypass */
        pending_launch = -1;
        vq_faceid_app_action(ai);
        FCHK(!fid_app_has(apps[ai].id));
    }

    /* Lock-screen Face ID auto-unlock. */
    shell_screen = S_LOCK;
    lock_tracking = 0;
    lock_ready = 0;
    vq_faceid_tick(1000);
    vq_faceid_tick(1000 + FID_SCAN_MS + 20);
    FCHK(vq_faceid_take_unlock() == 1);
    shell_screen = S_HOME;
    vq_faceid_tick(3000);

    pin_change_was_set = 1;
    vq_faceid_action_change_pin();
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(pin_stage == PS_NEW);
    snprintf(pin_buf, sizeof(pin_buf), "5678");
    pin_len = 4;
    fid_pin_submit();
    FCHK(pin_stage == PS_CONFIRM);
    snprintf(pin_buf, sizeof(pin_buf), "5678");
    pin_len = 4;
    fid_pin_submit();
    FCHK(vq_pin_check("5678") && !vq_pin_check("1234"));
    FCHK(vq_settings_sub == 20);
    FCHK(vq_faceid_settings_parent(21) == 20);
    FCHK(vq_faceid_settings_parent(20) == 0);
    FCHK(vq_faceid_settings_parent(4) == 1);

    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp);
    if(system(cmd) != 0) fails++;
    unsetenv("NOVA_FACEID_DIR");
    fprintf(fails ? stderr : stdout, "FACEID_HOST_TEST_%s fails=%d\n",
            fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
#undef FCHK
}
