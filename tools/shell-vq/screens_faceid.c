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
 * Two providers are supported:
 *   - real camera provider: /usr/bin/nova-faceid (nova-camera --faceid) when
 *     a camera backend is ready (UVC or configured internal capture command);
 *     templates start with the NOVAFACE magic and verification actually
 *     captures/detects/compares a face (2D camera face unlock);
 *   - simulated local provider: used only when no camera driver is ready and
 *     no real template exists (legacy enrollment), clearly labelled in UI.
 * The passcode keypad remains the fallback factor on every screen. */
#define _GNU_SOURCE 1
#include "shell_vq.h"
#include "screens.h"
#include "feedback_vq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define FID_ENROLL_MS 1400   /* each simulated enrollment pass */
#define FID_SCAN_MS    950   /* simulated lock / app-gate scan duration */
#define FID_REAL_ENROLL_MS 2600
#define FID_REAL_VERIFY_MS 1600
#define FID_JOB_TIMEOUT_MS 10000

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

/* ---------- real camera provider bridge (nova-faceid) ---------- */
static const char *fid_provider_bin(void)
{
    const char *b = getenv("NOVA_FACEID_BIN");
    return (b && *b) ? b : "/usr/bin/nova-faceid";
}

static int fid_real_magic_path(const char *path)
{
    FILE *f = fopen(path, "rb");
    if(!f) return 0;
    char m[8];
    size_t n = fread(m, 1, sizeof(m), f);
    fclose(f);
    return n == 8 && !memcmp(m, "NOVAFACE", 8);
}

static int fid_template_real_name(const char *name)
{
    char p[420];
    fid_path(name, p, sizeof(p));
    return fid_real_magic_path(p);
}

int vq_faceid_real_enrolled(void)
{
    return fid_template_real_name("faceid_template");
}

/* Probe the provider (`nova-faceid status`). Cached for 4 s unless forced. */
static int fid_provider_ready(int force, char *detail, size_t dn)
{
    static int valid, ready;
    static int64_t cached_at;
    static char info[96];
    int64_t now = fid_now();
    if(force || !valid || now < cached_at || now - cached_at > 4000) {
        valid = 1;
        cached_at = now;
        ready = 0;
        info[0] = 0;
        char cmd[640];
        snprintf(cmd, sizeof(cmd), "%s status 2>/dev/null", fid_provider_bin());
        FILE *p = popen(cmd, "r");
        if(p) {
            char line[160];
            if(fgets(line, sizeof(line), p)) {
                size_t l = strlen(line);
                while(l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                    line[--l] = 0;
                if(!strncmp(line, "READY", 5)) {
                    ready = 1;
                    snprintf(info, sizeof(info), "%s", line);
                }
            }
            int rc = pclose(p);
            if(rc != 0) ready = 0;
        }
    }
    if(detail && dn) snprintf(detail, dn, "%s", info);
    return ready;
}

enum { FJ_NONE = 0, FJ_ENROLL = 1, FJ_GATE = 2, FJ_LOCK = 3, FJ_SHIELD = 4 };
static struct {
    int mode, active, status;
    pid_t pid;
    int64_t t0;
    char tmp[420];
} fid_job;

static void fid_job_reset(void)
{
    memset(&fid_job, 0, sizeof(fid_job));
    fid_job.pid = -1;
    fid_job.status = -1;
}

static void fid_job_cancel(void)
{
    if(fid_job.active && fid_job.pid > 0) {
        kill(fid_job.pid, SIGKILL);
        int st;
        while(waitpid(fid_job.pid, &st, 0) < 0 && errno == EINTR) { }
    }
    if(fid_job.tmp[0]) unlink(fid_job.tmp);
    fid_job_reset();
}

static int fid_job_spawn(int mode, char *const argv[], const char *tmp)
{
    fid_job_cancel();
    pid_t pid = fork();
    if(pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        if(dn >= 0) {
            dup2(dn, 0);
            dup2(dn, 1);
            dup2(dn, 2);
            if(dn > 2) close(dn);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    if(pid < 0) return 0;
    fid_job.mode = mode;
    fid_job.active = 1;
    fid_job.pid = pid;
    fid_job.status = -1;
    fid_job.t0 = fid_now();
    if(tmp) snprintf(fid_job.tmp, sizeof(fid_job.tmp), "%s", tmp);
    return 1;
}

static int fid_job_poll(void)
{
    if(!fid_job.active) return 1;
    int st = 0;
    pid_t r = waitpid(fid_job.pid, &st, WNOHANG);
    if(r == 0) return 0;
    fid_job.active = 0;
    if(r == fid_job.pid && WIFEXITED(st))
        fid_job.status = WEXITSTATUS(st);
    else
        fid_job.status = -2;
    return 1;
}

static int fid_job_timed_out(int64_t now)
{
    return fid_job.active && now - fid_job.t0 > FID_JOB_TIMEOUT_MS;
}

/* Start a real verify job for the enrolled template. Returns 1 started,
 * 0 provider unavailable/error, -1 template is legacy simulated. */
static int fid_start_verify(int mode)
{
    char primary[420], alt[420];
    fid_path("faceid_template", primary, sizeof(primary));
    if(!fid_real_magic_path(primary)) return -1;
    if(!fid_provider_ready(1, NULL, 0)) return 0;
    char *argv[8];
    int n = 0;
    argv[n++] = (char *)fid_provider_bin();
    argv[n++] = (char *)"verify";
    argv[n++] = (char *)"--template";
    argv[n++] = primary;
    fid_path("faceid_alt_template", alt, sizeof(alt));
    if(fid_real_magic_path(alt)) {
        argv[n++] = (char *)"--alt";
        argv[n++] = alt;
    }
    argv[n] = NULL;
    return fid_job_spawn(mode, argv, NULL) ? 1 : 0;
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
    return vq_lock_pin_set() && fid_app_has(id);
}

int vq_faceid_app_count(void)
{
    if(!vq_lock_pin_set()) return 0;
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
static int en_mode, en_progress, en_stage, en_real;
static int64_t en_t0;

static void fid_enroll_reset_state(void)
{
    en_mode = FE_NONE;
    en_progress = 0;
    en_stage = 0;
    en_real = 0;
}

static void fid_enroll_begin(int mode)
{
    fid_job_cancel();
    int real_mode = vq_faceid_real_enrolled();
    int ready = fid_provider_ready(1, NULL, 0);
    if(real_mode && !ready) {
        shell_toast("Face ID thật cần driver camera - không thể đặt lại");
        shell_dirty = 1;
        return;
    }
    en_mode = mode;
    en_t0 = fid_now();
    en_progress = 0;
    en_stage = 0;
    en_real = 0;
    vq_settings_sub = 23;
    shell_screen = S_SETTINGS;
    if(ready) {
        char dir[320], tmp[420];
        fid_dir(dir, sizeof(dir));
        snprintf(tmp, sizeof(tmp), "%s/.faceid-enroll-XXXXXX", dir);
        int fd = mkstemp(tmp);
        if(fd < 0) {
            shell_toast("Không tạo được tệp tạm Face ID");
            fid_enroll_reset_state();
            shell_dirty = 1;
            return;
        }
        close(fd);
        chmod(tmp, 0600);
        char *argv[5];
        argv[0] = (char *)fid_provider_bin();
        argv[1] = (char *)"enroll";
        argv[2] = (char *)"--out";
        argv[3] = tmp;
        argv[4] = NULL;
        if(!fid_job_spawn(FJ_ENROLL, argv, tmp)) {
            unlink(tmp);
            shell_toast("Không chạy được Face ID provider");
            fid_enroll_reset_state();
            shell_dirty = 1;
            return;
        }
        en_real = 1;
    }
    shell_dirty = 1;
}

static void fid_enroll_finish_real(int ok)
{
    int mode = en_mode;
    char tmp[420];
    snprintf(tmp, sizeof(tmp), "%s", fid_job.tmp);
    if(ok && tmp[0]) {
        char dst[420], name[32];
        snprintf(name, sizeof(name), "%s",
                 mode == FE_ALT ? "faceid_alt_template" : "faceid_template");
        fid_path(name, dst, sizeof(dst));
        if(rename(tmp, dst) != 0) {
            ok = 0;
        } else {
            chmod(dst, 0600);
            fid_job.tmp[0] = 0;
        }
    }
    if(ok) {
        if(mode == FE_ALT) {
            shell_toast("Đã thiết lập diện mạo thay thế");
        } else {
            if(mode == FE_RESET)
                fid_remove("faceid_alt_template");
            shell_toast(mode == FE_RESET ? "Đã đặt lại Face ID"
                                         : "Đã thiết lập Face ID");
        }
        shell_vibrate(15);
    } else {
        shell_toast("Không nhận diện được khuôn mặt - thử lại");
        shell_vibrate(15);
    }
    fid_job_cancel();
    fid_enroll_reset_state();
    vq_settings_sub = 20;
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
    fid_enroll_reset_state();
    vq_settings_sub = 20;
    shell_dirty = 1;
}

static void fid_remove_faceid(void)
{
    fid_job_cancel();
    fid_remove("faceid_template");
    fid_remove("faceid_alt_template");
    fid_remove("faceid_apps");
    fid_session_clear();
    shell_toast("Đã gỡ Face ID");
    shell_vibrate(15);
    vq_settings_sub = 20;
    shell_dirty = 1;
}

/* ---------- passcode flow ---------- */
enum { PS_NONE = 0, PS_VERIFY, PS_NEW, PS_CONFIRM };
enum { PA_MAIN = 0, PA_ENROLL_NEW = 1, PA_RESET_FACE = 2,
       PA_ALT = 3, PA_CHANGE_PIN = 4, PA_REMOVE_FACE = 5,
       PA_REMOVE_PIN = 6, PA_LENGTH = 7, PA_TIER = 8 };
static int pin_stage, pin_after, pin_change_was_set;
static char pin_buf[12], pin_new[12];
static int pin_len, pin_bad_msg;
/* Which passcode tier this flow edits: 1 = device passcode, 2 and 3 are the
 * extra layers a high-security app can demand. */
static int pin_tier = 1;

static void fid_pin_start(int stage, int after);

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
            } else if(pin_after == PA_LENGTH) {
                int next = vq_pin_length_cycle();
                shell_toast("Độ dài mật mã mới: %d chữ số", next);
                fid_pin_start(PS_NEW, PA_LENGTH);
            } else if(pin_after == PA_RESET_FACE) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_RESET);
            } else if(pin_after == PA_ALT) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_ALT);
            } else if(pin_after == PA_REMOVE_FACE) {
                pin_stage = PS_NONE;
                fid_remove_faceid();
            } else if(pin_after == PA_REMOVE_PIN) {
                pin_stage = PS_NONE;
                vq_pin_clear();
                shell_toast("Đã gỡ mật mã");
                shell_vibrate(15);
                vq_settings_sub = 20;
                shell_dirty = 1;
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
            vq_pin_tier_set_new(pin_tier, pin_new);
            int after = pin_after;
            int had = pin_change_was_set;
            pin_stage = PS_NONE;
            shell_vibrate(12);
            if(after == PA_ENROLL_NEW) {
                /* Setting a passcode never enrolls a face: Face ID is a
                 * separate, optional factor the user turns on later. */
                shell_toast("Đã đặt mật mã");
                vq_settings_sub = 20;
                shell_dirty = 1;
            } else if(after == PA_TIER) {
                shell_toast("Đã tạo mật mã tầng %d", pin_tier);
                vq_settings_sub = 20;
                shell_dirty = 1;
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
    int need = vq_pin_length(pin_tier);
    if(pin_len < need) pin_buf[pin_len++] = (char)('0' + d);
    if(pin_len == need) fid_pin_submit();
    shell_dirty = 1;
    return 1;
}

/* ---------- app launch gate ---------- */
static int gate_app = -1;
static int gate_tier = 1;

int vq_pin_secure_tiers(void) { return fid_read_int("pin_tiers", 0) != 0; }

static int gate_tier_needed(void)
{
    if(!vq_pin_secure_tiers()) return 1;
    return vq_pin_tiers();
}
static int gate_fallback, gate_pin_len, gate_pin_bad, gate_progress;
static int gate_failed, gate_unavail;
static char gate_pin[12];
static int64_t gate_t0;
static int gate_bypass_app = -1;

int vq_faceid_gate_active(void) { return gate_app >= 0; }

int vq_faceid_gate_pin_mode(void) { return gate_app >= 0 && gate_fallback; }

int vq_faceid_launch_blocked(int app_index)
{
    if(gate_bypass_app == app_index && gate_bypass_app >= 0) {
        gate_bypass_app = -1;
        return 0;
    }
    if(!fid_app_manageable(app_index)) return 0;
    if(!vq_lock_pin_set() || !fid_app_gate_flag()) return 0;
    const char *id = apps[app_index].id;
    if(!fid_app_has(id)) return 0;
    if(!fid_relock_flag() && fid_session_has(id)) return 0;
    return 1;
}

void vq_faceid_gate_open(int app_index)
{
    if(fid_job.mode == FJ_GATE) fid_job_cancel();
    gate_app = app_index;
    gate_tier = 1;
    /* A passcode alone protects apps: when no camera-backed face is
     * enrolled the gate opens straight into the PIN pad. */
    gate_fallback = !vq_faceid_real_enrolled() && vq_lock_pin_set();
    gate_pin_len = 0;
    gate_pin_bad = 0;
    gate_progress = 0;
    gate_failed = 0;
    gate_unavail = 0;
    gate_t0 = fid_now();
    shell_dirty = 1;
}

void vq_faceid_gate_cancel(void)
{
    if(fid_job.mode == FJ_GATE) fid_job_cancel();
    gate_app = -1;
    gate_fallback = 0;
    gate_progress = 0;
    gate_pin_len = 0;
    gate_pin_bad = 0;
    gate_failed = 0;
    gate_unavail = 0;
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
    gate_failed = 0;
    gate_unavail = 0;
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
        int need = vq_pin_length(gate_tier);
        if(gate_pin_len < need) gate_pin[gate_pin_len++] = (char)('0' + d);
        if(gate_pin_len == need) {
            gate_pin[gate_pin_len] = 0;
            if(vq_pin_tier_check(gate_tier, gate_pin)) {
                /* High-security apps climb through every configured tier
                 * before they open. */
                if(gate_tier < gate_tier_needed()) {
                    gate_tier++;
                    gate_pin_len = 0;
                    gate_pin_bad = 0;
                    shell_vibrate(8);
                    shell_dirty = 1;
                    return 1;
                }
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
    if(fid_job.mode == FJ_GATE) fid_job_cancel();
    gate_failed = 0;
    gate_unavail = 0;
    gate_t0 = fid_now();
    gate_progress = 0;
    shell_dirty = 1;
    return 1;
}

/* ---------- security shield (privacy overlay) ----------
 * Covers the whole screen after the idle timeout and only lifts after the
 * enrolled face (or the passcode) authenticates again. The screen underneath
 * is not changed, so dismissing returns exactly where the user left off. */
static int shield_active, shield_fallback, shield_pin_len, shield_pin_bad;
static int shield_progress, shield_failed, shield_unavail;
static char shield_pin[8];
static int64_t shield_t0, shield_hold_until;

int vq_shield_enabled(void) { return fid_read_int("faceid_shield", 0) != 0; }

int vq_shield_timeout_s(void)
{
    int t = fid_read_int("shield_timeout", 30);
    return t < 15 ? 15 : t > 600 ? 600 : t;
}

int vq_shield_armed(void)
{
    /* The shield is a passcode surface first: it arms whenever a passcode
     * exists, with the face (when enrolled) as a shortcut. */
    return vq_shield_enabled() && vq_lock_pin_set();
}

int vq_shield_active(void) { return shield_active; }

void vq_shield_drop(void)
{
    if(!shield_active) return;
    if(fid_job.mode == FJ_SHIELD) fid_job_cancel();
    shield_active = 0;
    shield_fallback = 0;
    shield_pin_len = 0;
    shield_pin_bad = 0;
    shield_progress = 0;
    shield_failed = 0;
    shield_unavail = 0;
    /* Do not raise again immediately after a successful unlock. */
    shield_hold_until = fid_now() + (int64_t)vq_shield_timeout_s() * 1000;
    shell_dirty = 1;
}

void vq_shield_raise(void)
{
    if(shield_active || !vq_shield_armed()) return;
    shield_active = 1;
    shield_fallback = !vq_faceid_real_enrolled() && vq_lock_pin_set();
    shield_pin_len = 0;
    shield_pin_bad = 0;
    shield_progress = 0;
    shield_failed = 0;
    shield_unavail = 0;
    shield_t0 = fid_now();
    if(fid_job.mode == FJ_SHIELD) fid_job_cancel();
    vq_feedback_cancel_all();
    shell_dirty = 1;
}

int vq_shield_should_raise(int64_t idle_ms)
{
    if(shield_active || fid_now() < shield_hold_until) return 0;
    return vq_shield_armed() && idle_ms >= (int64_t)vq_shield_timeout_s() * 1000;
}

void vq_shield_toggle(void)
{
    int on = vq_shield_enabled();
    fid_write_int("faceid_shield", on ? 0 : 1);
    if(on) vq_shield_drop();
}

void vq_shield_timeout_cycle(void)
{
    int t = vq_shield_timeout_s();
    t = t <= 30 ? 60 : t <= 60 ? 300 : 30;
    fid_write_int("shield_timeout", t);
}

static void shield_btn_geo(int *left_x, int *right_x, int *by,
                           int *bw, int *bh)
{
    *bw = SDP(150);
    *bh = SDP(46);
    int gap = SDP(12);
    int total = 2 * (*bw) + gap;
    *left_x = (SW() - total) / 2;
    *right_x = *left_x + *bw + gap;
    *by = SH() - SDP(128);
    int min_y = SH() * 70 / 100;
    if(*by < min_y) *by = min_y;
}

int vq_shield_tap(int x, int y)
{
    if(!shield_active) return 0;
    if(shield_fallback) {
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        if(x >= mx && x < mx + mw && y >= my && y < my + mh) {
            shield_fallback = 0;
            shield_t0 = fid_now();
            shield_progress = 0;
            shell_dirty = 1;
            return 1;
        }
        int d = vq_pinpad_hit(x, y);
        if(d == -3) return 1;
        if(d == -1) {
            if(shield_pin_len > 0) shield_pin_len--;
            shield_pin_bad = 0;
            shell_dirty = 1;
            return 1;
        }
        if(d == -2) return 1;
        shield_pin_bad = 0;
        if(shield_pin_len < 4) shield_pin[shield_pin_len++] = (char)('0' + d);
        if(shield_pin_len == 4) {
            shield_pin[4] = 0;
            if(vq_pin_check(shield_pin)) {
                vq_shield_drop();
            } else {
                shield_pin_bad = 1;
                shield_pin_len = 0;
                shell_vibrate(15);
                shell_dirty = 1;
            }
        } else {
            shell_dirty = 1;
        }
        return 1;
    }
    int lx, rx, by, bw, bh;
    shield_btn_geo(&lx, &rx, &by, &bw, &bh);
    if(y >= by && y < by + bh) {
        if(x >= lx && x < lx + bw) {
            vq_shield_drop();
            shell_screen = S_LOCK;
            shell_dirty = 1;
            return 1;
        }
        if(x >= rx && x < rx + bw) {
            shield_fallback = 1;
            shield_pin_len = 0;
            shield_pin_bad = 0;
            shell_dirty = 1;
            return 1;
        }
    }
    /* Tapping the scan area restarts the scan. */
    if(fid_job.mode == FJ_SHIELD) fid_job_cancel();
    shield_failed = 0;
    shield_unavail = 0;
    shield_t0 = fid_now();
    shield_progress = 0;
    shell_dirty = 1;
    return 1;
}

/* ---------- lock-screen Face ID ---------- */
static int lock_tracking, lock_progress, lock_done, lock_ready;
static int lock_failed, lock_unavail;
static int64_t lock_t0;

int vq_faceid_take_unlock(void)
{
    if(!lock_ready) return 0;
    lock_ready = 0;
    return 1;
}

int vq_faceid_lock_tap(int x, int y)
{
    if(shell_screen != S_LOCK || !vq_lock_pin_set()) return 0;
    if(!vq_faceid_lock_active() || !vq_faceid_real_enrolled()) return 0;
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;
    int tile = landscape ? SDP(34) : SDP(56);
    int ty = landscape ? SH() * 50 / 100 : SH() * 32 / 100;
    int y0 = ty - SDP(74), y1 = ty + tile + SDP(74);
    if(x < cx - SDP(170) || x > cx + SDP(170) || y < y0 || y > y1)
        return 0;
    if(fid_job.mode == FJ_LOCK) fid_job_cancel();
    lock_failed = 0;
    lock_unavail = 0;
    lock_done = 0;
    lock_ready = 0;
    lock_progress = 0;
    lock_t0 = fid_now();
    shell_dirty = 1;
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
            lock_failed = 0;
            lock_unavail = 0;
            if(fid_job.mode == FJ_LOCK) fid_job_cancel();
            fid_session_clear();
            changed = 1;
        }
        if(vq_faceid_real_enrolled()) {
            if(!lock_done && !lock_failed && !lock_unavail) {
                if(!(fid_job.active && fid_job.mode == FJ_LOCK)) {
                    int started = fid_start_verify(FJ_LOCK);
                    if(started == 0) {
                        lock_unavail = 1;
                        lock_progress = 0;
                        changed = 1;
                    }
                }
                int64_t el = now - lock_t0;
                int pct = (int)(el * 100 / FID_REAL_VERIFY_MS);
                if(pct < 0) pct = 0;
                if(pct > 92) pct = 92;
                if(pct != lock_progress) {
                    lock_progress = pct;
                    changed = 1;
                }
                if(fid_job.active && fid_job.mode == FJ_LOCK) {
                    if(fid_job_poll()) {
                        if(fid_job.status == 0) {
                            lock_done = 1;
                            lock_ready = 1;
                            lock_progress = 100;
                        } else if(fid_job.status == 1) {
                            lock_failed = 1;
                            lock_progress = 0;
                            shell_vibrate(15);
                        } else {
                            lock_unavail = 1;
                            lock_progress = 0;
                        }
                        changed = 1;
                    } else if(fid_job_timed_out(now)) {
                        fid_job_cancel();
                        lock_failed = 1;
                        lock_progress = 0;
                        changed = 1;
                    }
                }
            }
        } else {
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
        }
    } else if(lock_tracking) {
        lock_tracking = 0;
        lock_progress = 0;
        lock_done = 0;
        lock_ready = 0;
        lock_failed = 0;
        lock_unavail = 0;
        if(fid_job.mode == FJ_LOCK) fid_job_cancel();
        changed = 1;
    }

    /* App launch gate scan. */
    if(gate_app >= 0) {
        if(gate_app >= napps) {
            gate_app = -1;
            gate_fallback = 0;
            changed = 1;
        } else if(!gate_fallback) {
            if(vq_faceid_real_enrolled()) {
                if(!gate_failed && !gate_unavail) {
                    if(!(fid_job.active && fid_job.mode == FJ_GATE)) {
                        int started = fid_start_verify(FJ_GATE);
                        if(started == 0) {
                            gate_unavail = 1;
                            gate_progress = 0;
                            changed = 1;
                        }
                    }
                    int64_t el = now - gate_t0;
                    int pct = (int)(el * 100 / FID_REAL_VERIFY_MS);
                    if(pct < 0) pct = 0;
                    if(pct > 92) pct = 92;
                    if(pct != gate_progress) {
                        gate_progress = pct;
                        changed = 1;
                    }
                    if(fid_job.active && fid_job.mode == FJ_GATE) {
                        if(fid_job_poll()) {
                            if(fid_job.status == 0) {
                                gate_progress = 100;
                                fid_gate_succeed();
                            } else if(fid_job.status == 1) {
                                gate_failed = 1;
                                gate_progress = 0;
                                gate_t0 = now;
                                shell_vibrate(15);
                            } else {
                                gate_unavail = 1;
                                gate_progress = 0;
                            }
                            changed = 1;
                        } else if(fid_job_timed_out(now)) {
                            fid_job_cancel();
                            gate_failed = 1;
                            gate_progress = 0;
                            gate_t0 = now;
                            changed = 1;
                        }
                    }
                }
            } else if(!gate_failed && !gate_unavail) {
                /* No camera-backed face enrolled: a simulated template is not
                 * a credential, so fall back to the passcode instead of
                 * unlocking on a timer. */
                if(vq_lock_pin_set()) {
                    gate_fallback = 1;
                    gate_pin_len = 0;
                    gate_pin_bad = 0;
                    gate_t0 = now;
                } else {
                    gate_unavail = 1;
                }
                changed = 1;
            }
        }
    }

    /* Security shield scan. */
    if(shield_active && !shield_fallback) {
        if(vq_faceid_real_enrolled()) {
            if(!shield_failed && !shield_unavail) {
                if(!(fid_job.active && fid_job.mode == FJ_SHIELD)) {
                    int started = fid_start_verify(FJ_SHIELD);
                    if(started == 0) {
                        shield_unavail = 1;
                        shield_progress = 0;
                        changed = 1;
                    }
                }
                int64_t el = now - shield_t0;
                int pct = (int)(el * 100 / FID_REAL_VERIFY_MS);
                if(pct < 0) pct = 0;
                if(pct > 92) pct = 92;
                if(pct != shield_progress) {
                    shield_progress = pct;
                    changed = 1;
                }
                if(fid_job.active && fid_job.mode == FJ_SHIELD) {
                    if(fid_job_poll()) {
                        if(fid_job.status == 0) {
                            shield_progress = 100;
                            vq_shield_drop();
                        } else if(fid_job.status == 1) {
                            shield_failed = 1;
                            shield_progress = 0;
                            shield_t0 = now;
                            shell_vibrate(15);
                        } else {
                            shield_unavail = 1;
                            shield_progress = 0;
                        }
                        changed = 1;
                    } else if(fid_job_timed_out(now)) {
                        fid_job_cancel();
                        shield_failed = 1;
                        shield_progress = 0;
                        shield_t0 = now;
                        changed = 1;
                    }
                }
            }
        } else if(!shield_failed && !shield_unavail) {
            if(vq_lock_pin_set()) {
                shield_fallback = 1;
                shield_pin_len = 0;
                shield_pin_bad = 0;
                shield_t0 = now;
            } else {
                shield_unavail = 1;
            }
            changed = 1;
        }
    }

    /* Enrollment scan. */
    if(shell_screen == S_SETTINGS && vq_settings_sub == 23 && en_mode) {
        int64_t el = now - en_t0;
        if(en_real) {
            int pct = (int)(el * 100 / FID_REAL_ENROLL_MS);
            if(pct < 0) pct = 0;
            if(pct > 92) pct = 92;
            int st = pct >= 50 ? 1 : 0;
            if(pct != en_progress) {
                en_progress = pct;
                changed = 1;
            }
            if(st != en_stage) {
                en_stage = st;
                changed = 1;
            }
            if(fid_job.active && fid_job.mode == FJ_ENROLL) {
                if(fid_job_poll()) {
                    int ok = fid_job.status == 0 && fid_job.tmp[0] &&
                             access(fid_job.tmp, R_OK) == 0;
                    fid_enroll_finish_real(ok);
                    changed = 1;
                } else if(fid_job_timed_out(now)) {
                    fid_enroll_finish_real(0);
                    changed = 1;
                }
            } else if(en_mode) {
                fid_enroll_finish_real(0);
                changed = 1;
            }
        } else {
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
        }
    } else if(en_mode) {
        if(fid_job.mode == FJ_ENROLL) fid_job_cancel();
        fid_enroll_reset_state();
    }
    return changed;
}

int vq_faceid_animating(void)
{
    if(fid_job.active) return 1;
    if(lock_tracking && !lock_done && !lock_failed && !lock_unavail) return 1;
    if(gate_app >= 0 && !gate_fallback && !gate_failed && !gate_unavail) return 1;
    if(shield_active && !shield_fallback && !shield_failed && !shield_unavail)
        return 1;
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

static void fid_light_header(vqe_node_t *root, const char *title)
{
    vq_light_bg(root);
    vq_status_bar_light(root);
    int bd = SDP(30);
    vqe_node_t *bk = vq_fill(root, SDP(16), SDP(44), bd, bd,
                             C(0xFFFFFF), 255, bd / 2);
    if(bk) {
        bk->style.border = C(0xE2E2DE);
        bk->style.border_opa = 255;
        bk->style.border_w = 2;
        bk->style.shadow_opa = 28;
        bk->style.shadow_w = SDP(6);
        bk->style.shadow_dy = SDP(1);
    }
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), C(0x1A1A1A));
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }
    vqe_node_t *t = vq_lab(root, title, SDP(17), C(0x171717), VQE_TEXT_CENTER);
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

    int hh = SDP(148);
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
    else
        snprintf(sub, sizeof(sub),
                 "Không bắt buộc: Face ID chỉ là cách mở khóa nhanh thêm");
    vqe_node_t *sb = vq_lab(sl, sub, SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(sb, tx, y + SDP(76), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    int prov_ready = fid_provider_ready(0, NULL, 0);
    char prov[180];
    if(vq_faceid_real_enrolled())
        snprintf(prov, sizeof(prov), "Nhà cung cấp: %s",
                 prov_ready ? "Camera thật (nhận diện khuôn mặt)"
                            : "Face ID thật - driver camera chưa sẵn sàng");
    else
        snprintf(prov, sizeof(prov), "Nhà cung cấp: %s",
                 prov_ready ? "Camera thật (sẵn sàng tạo Face ID)"
                            : "Mô phỏng (chưa có driver camera)");
    vqe_node_t *pl = vq_lab(sl, prov, SDP(11), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(pl, tx, y + SDP(98), cw - (tx - x) - SDP(16), SDP(18),
               VQE_TEXT_LEFT);
    y += hh + SDP(10);

    vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
    vq_set_row(sl, x, y, cw, rh, "face", 0x1A73E8,
               enrolled ? "Đặt lại Face ID" : "Tạo Face ID",
               enrolled ? "Thiết lập lại khuôn mặt đã đăng ký"
                        : "Quét khuôn mặt để đăng ký Face ID",
               NULL, 0, 0, 1, A_FACEID_ENROLL, 1);
    y += rh + SDP(12);

    if(enrolled) {
        vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
        vq_set_row(sl, x, y, cw, rh, "delete", 0xC62828,
                   "Gỡ Face ID",
                   "Xoá khuôn mặt, diện mạo thay thế và danh sách ứng dụng",
                   NULL, 0, 0, 0, A_FACEID_REMOVE, 1);
        y += rh + SDP(12);
    }

    /* Passcode lives in its own card: it arms the lock screen, the app lock
     * and the privacy shield without any face enrolled. */
    vq_set_head(sl, x, cw, y, "MẬT MÃ KHÓA MÀN HÌNH");
    y += SDP(44);
    int len1 = vq_pin_length(1), len2 = vq_pin_length(2);
    char vlen[32], vt2[32], vt3[32];
    snprintf(vlen, sizeof(vlen), "%d chữ số", len1);
    snprintf(vt2, sizeof(vt2), vq_pin_tier_set(2) ? "Đã đặt" : "Chưa đặt");
    snprintf(vt3, sizeof(vt3), vq_pin_tier_set(3) ? "Đã đặt" : "Chưa đặt");
    char sub_pin[96];
    snprintf(sub_pin, sizeof(sub_pin), pin_set ? "Đổi mã %d chữ số mở khóa"
                                               : "Tạo mã %d chữ số để khóa máy",
             len1);
    int pin_rows = (pin_set ? 2 : 1) + 3;
    vq_fill(sl, x, y, cw, pin_rows * rh, card, 255, SDP(18));
    int py = y;
    py = vq_set_row(sl, x, py, cw, rh, "lock", 0x5F6368,
                    pin_set ? "Đổi mật mã" : "Đặt mật mã", sub_pin,
                    pin_set ? "Đã đặt" : "Chưa đặt",
                    0, 0, 1, A_FACEID_CHANGE_PIN, 0);
    py = vq_set_row(sl, x, py, cw, rh, "settings", 0x2A8FA8,
                    "Độ dài mật mã",
                    "4, 6 hoặc 8 chữ số - đổi độ dài sẽ xoá mã hiện tại",
                    vlen, 0, 0, 1, A_PIN_LENGTH, 0);
    py = vq_set_row(sl, x, py, cw, rh, "security", 0x8A78D8,
                    "Mật mã tầng 2",
                    "Lớp thứ hai cho ứng dụng cần bảo mật cấp cao",
                    vt2, 0, 0, 0, A_PIN_TIER2, 0);
    py = vq_set_row(sl, x, py, cw, rh, "security", 0x8A78D8,
                    "Mật mã tầng 3",
                    "Lớp thứ ba, dùng cùng tầng 1 và tầng 2",
                    vt3, 0, 0, 0, A_PIN_TIER3, pin_set ? 0 : 0);
    if(pin_set) {
        py = vq_set_row(sl, x, py, cw, rh, "delete", 0xC62828,
                        "Gỡ mật mã",
                        "Máy sẽ không còn khóa bằng mật mã",
                        NULL, 0, 0, 0, A_FACEID_REMOVE_PIN, 1);
    } else {
        vq_set_row(sl, x, py, cw, rh, "settings", 0x5F6368,
                   "Gỡ mật mã", "Chưa có mật mã để gỡ", NULL,
                   0, 0, 0, 0, 1);
    }
    y += pin_rows * rh + SDP(12);

    vq_set_head(sl, x, cw, y, "SỬ DỤNG FACE ID CHO");
    y += SDP(44);
    int rows = 3;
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
                    0, 0, 1, A_FACEID_ALT, 1);
    y += rows * rh + SDP(12);

    vq_set_head(sl, x, cw, y, "ỨNG DỤNG & TRUY CẬP");
    y += SDP(44);
    char acount[32];
    snprintf(acount, sizeof(acount), "%d ứng dụng", vq_faceid_app_count());
    rows = 2;
    vq_fill(sl, x, y, cw, rows * rh, card, 255, SDP(18));
    ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "apps", 0xE37400,
                    "Ứng dụng được bảo vệ",
                    "Yêu cầu mật mã (hoặc Face ID) khi mở", acount,
                    0, 0, 1, A_FACEID_APPS, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "settings", 0x1E8E3E,
                    "Cài đặt truy cập",
                    "Khóa ứng dụng, tự động điền, xác thực lại", NULL,
                    0, 0, 1, A_FACEID_ACCESS, 1);
    y += rows * rh + SDP(16);

    const char *n1 = pin_set
        ? "Mật mã bảo vệ máy và ứng dụng; Face ID chỉ là cách mở nhanh."
        : "Đặt mật mã 4 chữ số để khóa máy và bảo vệ ứng dụng.";
    const char *n2 = pin_set
        ? "Face ID không bắt buộc và có thể bật hoặc gỡ riêng."
        : "Face ID là tùy chọn riêng, không cần thiết để dùng mật mã.";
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
    vqe_node_t *sl = vq_sub_screen(root, "Ứng dụng được bảo vệ");
    const shell_pal_t *P = pal();
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SDP(40);
    vqe_node_t *note = vq_lab(sl,
        "Ứng dụng được bật sẽ yêu cầu mật mã (hoặc Face ID) khi mở.",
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
    vq_fill(sl, x, y, cw, 6 * rh, card, 255, SDP(18));
    ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "security", 0x1E8E3E,
                    "Yêu cầu mật mã khi mở ứng dụng",
                    "Áp dụng danh sách ứng dụng bên dưới", NULL,
                    1, vq_lock_pin_set() && fid_app_gate_flag(), 0,
                    A_FACEID_APP_GATE, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x8158C8,
                    "Tự động khóa lại khi rời ứng dụng",
                    "Tắt để chỉ xác thực một lần trong phiên", NULL,
                    1, vq_lock_pin_set() && fid_relock_flag(), 0,
                    A_FACEID_RELOCK, 0);
    char acount[32];
    snprintf(acount, sizeof(acount), "%d ứng dụng", vq_faceid_app_count());
    ry = vq_set_row(sl, x, ry, cw, rh, "apps", 0xE37400,
                    "Ứng dụng được bảo vệ",
                    "Chọn ứng dụng cần bảo vệ", acount,
                    0, 0, 1, A_FACEID_APPS, 0);
    int shield_ok = vq_lock_pin_set();
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x8A78D8,
                    "Bảo mật cấp cao",
                    "Ứng dụng được bảo vệ phải nhập đủ các tầng mật mã", NULL,
                    1, vq_pin_secure_tiers(), 0, A_PIN_SECURE, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "security", 0x8A78D8,
                    "Lá chắn bảo mật",
                    "Che toàn bộ nội dung khi để máy không dùng", NULL,
                    1, shield_ok && vq_shield_enabled(), 0,
                    A_FACEID_SHIELD, 0);
    int to = vq_shield_timeout_s();
    ry = vq_set_row(sl, x, ry, cw, rh, "clock", 0x2A8FA8,
                    "Tự che sau", "Thời gian không chạm trước khi che",
                    to <= 30 ? "30 giây" : to <= 60 ? "1 phút" : "5 phút",
                    0, 0, 1, A_SHIELD_TIMEOUT, 1);
    y += 6 * rh + SDP(16);

    vqe_node_t *note0 = vq_lab(sl,
        "Lá chắn bảo mật phủ kín màn hình sau thời gian chờ.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note0, x + SDP(8), y, cw - SDP(16), SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *note1 = vq_lab(sl,
        "Mở lại bằng mật mã; nếu đã tạo Face ID thì quét khuôn mặt là cách nhanh.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note1, x + SDP(8), y + SDP(22), cw - SDP(16), SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *note2 = vq_lab(sl,
        "Nội dung phía sau không bao giờ được vẽ khi lá chắn đang bật.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note2, x + SDP(8), y + SDP(44), cw - SDP(16), SDP(22),
               VQE_TEXT_LEFT);
    y += SDP(78);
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
                    en_real ? "Camera thật · quét khuôn mặt + kiểm tra chuyển động"
                            : "Mô phỏng · chưa có driver camera Face ID");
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
    fid_light_header(root, title);
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;

    int need = vq_pin_length(pin_tier);
    char sub_reenter[96], sub_choose[96], sub_create[96], sub_tier[112];
    snprintf(sub_reenter, sizeof(sub_reenter), "Nhập lại %d chữ số vừa chọn",
             need);
    snprintf(sub_choose, sizeof(sub_choose),
             "Chọn mã %d chữ số dùng để mở khóa", need);
    snprintf(sub_create, sizeof(sub_create),
             "Tạo mã %d chữ số để khóa máy", need);
    snprintf(sub_tier, sizeof(sub_tier), "Mật mã tầng %d (%d chữ số)", pin_tier,
             need);
    const char *sub = pin_stage == PS_VERIFY
        ? (pin_tier == 1 ? "Xác nhận mật mã để tiếp tục" : sub_tier)
        : pin_stage == PS_CONFIRM ? sub_reenter
        : pin_after == PA_CHANGE_PIN ? sub_choose : sub_create;
    int ty = landscape ? SH() * 16 / 100 : SDP(145);
    fid_text_center(root, 0, ty, cw, SDP(14),
                    shell_theme_dark ? C(0xA0A0A6) : C(0x6E6E6E), sub);
    if(pin_bad_msg) {
        const char *err = pin_bad_msg == 2 ? "Mật mã mới không khớp - nhập lại"
                                           : "Sai mật mã - thử lại";
        fid_text_center(root, 0, ty + SDP(30), cw, SDP(12),
                        C(0xD9433E), err);
    }
    int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
    vq_pinpad_dots(root, cx, dots_y, pin_len, pin_bad_msg != 0,
                   vq_pin_length(pin_tier));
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

    if(gate_fallback) {
        fid_light_header(root, "Mật mã");
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        vq_fill(root, mx, my, mw, mh, C(0x2E9B4B), 255, mh / 2);
        fid_text_center(root, mx, my + (mh - SDP(12)) / 2, mw, SDP(12),
                        C(0xFFFFFF), "Face ID");
        char line[160];
        if(gate_tier_needed() > 1)
            snprintf(line, sizeof(line), "Tầng %d/%d - nhập mật mã để mở %s",
                     gate_tier, gate_tier_needed(), a->name);
        else
            snprintf(line, sizeof(line), "Nhập mật mã để mở %s", a->name);
        int text_y = landscape ? SH() * 16 / 100 : SDP(145);
        fid_text_center(root, 0, text_y, cw, SDP(14), C(0x6E6E6E), line);
        if(gate_pin_bad)
            fid_text_center(root, 0, text_y + SDP(30), cw, SDP(12),
                            C(0xD9433E), "Sai mật mã - thử lại");
        int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
        vq_pinpad_dots(root, cx, dots_y, gate_pin_len, gate_pin_bad != 0,
                       vq_pin_length(gate_tier));
        vq_pinpad_draw(root);
        vq_toast(root);
        return;
    }
    fid_header(root, "Face ID");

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
    const char *gmsg = gate_unavail
        ? "Face ID không sẵn sàng - dùng mật mã"
        : gate_failed ? "Không nhận diện được - chạm để thử lại"
                      : "Face ID đang quét khuôn mặt...";
    fid_text_center(root, cardx + SDP(16), y + SDP(168), cardw - SDP(32),
                    SDP(13), (gate_unavail || gate_failed) ? P->danger : P->ink2,
                    gmsg);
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

/* ---------- security shield overlay ---------- */
void vq_build_shield(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;

    if(shield_fallback) {
        vq_light_bg(root);
        vq_status_bar_light(root);
        vqe_node_t *t = vq_lab(root, "Mật mã", SDP(17), C(0x171717),
                               VQE_TEXT_CENTER);
        vq_text_in(t, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        vq_fill(root, mx, my, mw, mh, C(0x2E9B4B), 255, mh / 2);
        fid_text_center(root, mx, my + (mh - SDP(12)) / 2, mw, SDP(12),
                        C(0xFFFFFF), "Face ID");
        int text_y = landscape ? SH() * 16 / 100 : SDP(145);
        fid_text_center(root, 0, text_y, cw, SDP(14), C(0x6E6E6E),
                        "Nhập mật mã để xem tiếp");
        if(shield_pin_bad)
            fid_text_center(root, 0, text_y + SDP(30), cw, SDP(12),
                            C(0xD9433E), "Sai mật mã - thử lại");
        int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
        vq_pinpad_dots(root, cx, dots_y, shield_pin_len, shield_pin_bad != 0,
                       vq_pin_length(1));
        vq_pinpad_draw(root);
        vq_toast(root);
        return;
    }

    /* Opaque cover: the screen underneath is never drawn while shielded. */
    vq_fill(root, 0, 0, SW(), SH(),
            shell_theme_dark ? C(0x000000) : P->sheet, 255, 0);
    vq_status_bar(root, 1);

    int cardw = SDP(300);
    if(cardw > SW() - SDP(40)) cardw = SW() - SDP(40);
    int cardx = (SW() - cardw) / 2;
    int cardh = SDP(330);
    int y = SH() * 22 / 100;
    if(y + cardh > SH() - SDP(150)) y = SH() - SDP(150) - cardh;
    if(y < SDP(110)) y = SDP(110);
    vq_fill(root, cardx, y, cardw, cardh, P->card, 255, SDP(22));

    int cs = SDP(96), scx = SW() / 2 - cs / 2, scy = y + SDP(24);
    vq_fill(root, scx, scy, cs, cs, P->accent_soft, 255, cs / 2);
    vq_icon(root, shell_icon_cp("face"), scx + (cs - SDP(44)) / 2,
            scy + (cs - SDP(44)) / 2, SDP(44), P->accent);

    fid_text_center(root, cardx + SDP(16), y + SDP(132), cardw - SDP(32),
                    SDP(17), P->ink, "Nội dung được bảo vệ");
    fid_text_center(root, cardx + SDP(16), y + SDP(164), cardw - SDP(32),
                    SDP(13), P->ink2, "Xác thực khuôn mặt để xem tiếp");
    const char *msg = shield_unavail
        ? "Face ID không sẵn sàng - dùng mật mã"
        : shield_failed ? "Không nhận diện được - chạm để thử lại"
                        : "Đang quét khuôn mặt...";
    fid_text_center(root, cardx + SDP(16), y + SDP(196), cardw - SDP(32),
                    SDP(13),
                    (shield_unavail || shield_failed) ? P->danger : P->ink2,
                    msg);
    int bw = cardw - SDP(64), bx = cardx + SDP(32), by = y + SDP(240);
    int bh = SDP(6);
    vq_fill(root, bx, by, bw, bh, P->card_hi, 255, bh / 2);
    int pct = shield_progress;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bw * pct / 100;
    if(fw > 0) {
        if(fw < bh) fw = bh;
        vq_fill(root, bx, by, fw, bh, P->accent, 255, bh / 2);
    }
    char ptxt[24];
    snprintf(ptxt, sizeof(ptxt), "%d%%", pct);
    fid_text_center(root, cardx + SDP(16), y + SDP(258), cardw - SDP(32),
                    SDP(12), P->ink3, ptxt);
    fid_text_center(root, cardx + SDP(16), y + SDP(286), cardw - SDP(32),
                    SDP(12), P->ink3, "Chạm để quét lại");

    int lx, rx, btn_y, btn_w, btn_h;
    shield_btn_geo(&lx, &rx, &btn_y, &btn_w, &btn_h);
    fid_pill_button(root, lx, btn_y, btn_w, btn_h, "Khoá máy", 0);
    fid_pill_button(root, rx, btn_y, btn_w, btn_h, "Dùng mật mã", 1);
    vq_toast(root);
}

/* ---------- lock-screen drawing (light keypad page) ---------- */
void vq_faceid_lock_layer(vqe_node_t *root)
{
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;
    int bad = vq_lock_pin_bad();

    int tile = landscape ? SDP(38) : SDP(48);
    int ty = landscape ? SH() * 18 / 100 : SH() * 22 / 100;
    int tile_x = cx - tile / 2;
    vq_fill(root, tile_x, ty, tile, tile, C(0xDCEBFF), 255, tile / 2);
    int glyph = tile * 48 / 100;
    vq_icon(root, shell_icon_cp("face"), tile_x + (tile - glyph) / 2,
            ty + (tile - glyph) / 2, glyph, C(0x2563EB));

    int label_y = landscape ? SH() * 40 / 100 : SH() * 30 / 100;
    fid_text_center(root, 0, label_y, cw, SDP(landscape ? 14 : 17),
                    C(0x171717), "Face ID");
    int status_y = landscape ? SH() * 46 / 100 : SH() * 34 / 100;
    const char *status = bad ? "Sai mật mã - thử lại"
                       : lock_unavail ? "Face ID không sẵn sàng - nhập mật mã"
                       : lock_failed ? "Không nhận diện được - chạm để thử lại"
                       : lock_done ? "Đã nhận diện khuôn mặt"
                       : "Đang quét khuôn mặt...";
    fid_text_center(root, 0, status_y, cw, SDP(12),
                    (bad || lock_unavail || lock_failed) ? C(0xD9433E)
                                                         : C(0x6E6E6E),
                    status);

    int bar_bh = SDP(4);
    if(bar_bh < 2) bar_bh = 2;
    int bw = SDP(150), bx = cx - bw / 2;
    int by = landscape ? SH() * 54 / 100 : SH() * 38 / 100;
    vq_fill(root, bx, by, bw, bar_bh, C(0xE2E2DE), 255, bar_bh / 2);
    int pct = lock_done ? 100 : lock_progress;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bw * pct / 100;
    if(fw > 0) {
        if(fw < bar_bh) fw = bar_bh;
        vq_fill(root, bx, by, fw, bar_bh, C(0x2E9B4B), 255, bar_bh / 2);
    }

    int dots_y = landscape ? SH() * 68 / 100 : SH() * 44 / 100;
    vq_pinpad_dots(root, cx, dots_y, vq_lock_pin_len(), bad,
                   vq_lock_pin_need());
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
            if(fid_job.mode == FJ_ENROLL) fid_job_cancel();
            fid_enroll_reset_state();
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
    /* Enrolling a face does not require a passcode, and a passcode does not
     * require a face: confirm with the passcode only when one already exists. */
    if(vq_faceid_enrolled()) {
        if(vq_lock_pin_set()) fid_pin_start(PS_VERIFY, PA_RESET_FACE);
        else fid_enroll_begin(FE_RESET);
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
        fid_enroll_begin(FE_ALT);
        return;
    }
    fid_pin_start(PS_VERIFY, PA_ALT);
}

void vq_faceid_action_pin_length(void)
{
    if(!vq_lock_pin_set()) {
        /* No hash yet: just pick the length the next passcode will use. */
        int next = vq_pin_length_cycle();
        shell_toast("Độ dài mật mã: %d chữ số", next);
        shell_dirty = 1;
        return;
    }
    /* Changing the length invalidates the current passcode, so confirm it
     * first and then ask for the new one. */
    pin_change_was_set = 0;
    pin_tier = 1;
    fid_pin_start(PS_VERIFY, PA_LENGTH);
}

void vq_faceid_action_pin_tier(int tier)
{
    if(tier < 2 || tier > 3) return;
    if(vq_pin_tier_set(tier)) {
        vq_pin_tier_clear(tier);
        shell_toast("Đã gỡ mật mã tầng %d", tier);
        shell_dirty = 1;
        return;
    }
    pin_tier = tier;
    fid_pin_start(PS_NEW, PA_TIER);
    shell_toast("Tạo mật mã tầng %d (%d chữ số)", tier, vq_pin_length(tier));
    shell_dirty = 1;
}

void vq_faceid_action_toggle_secure(void)
{
    if(vq_pin_tiers() < 2) {
        shell_toast("Hãy tạo mật mã tầng 2 trước");
        shell_dirty = 1;
        return;
    }
    int on = vq_pin_secure_tiers();
    fid_write_int("pin_tiers", on ? 0 : 1);
    shell_toast("Bảo mật cấp cao cho ứng dụng: %s", on ? "Tắt" : "Bật");
    shell_dirty = 1;
}

void vq_faceid_action_change_pin(void)
{
    pin_change_was_set = vq_lock_pin_set();
    if(pin_change_was_set)
        fid_pin_start(PS_VERIFY, PA_CHANGE_PIN);
    else
        fid_pin_start(PS_NEW, PA_CHANGE_PIN);
}

void vq_faceid_action_remove(void)
{
    if(!vq_faceid_enrolled()) {
        shell_toast("Chưa có Face ID để gỡ");
        shell_dirty = 1;
        return;
    }
    if(!vq_lock_pin_set()) {
        fid_remove_faceid();
        return;
    }
    fid_pin_start(PS_VERIFY, PA_REMOVE_FACE);
}

void vq_faceid_action_remove_pin(void)
{
    if(!vq_lock_pin_set()) {
        shell_toast("Chưa đặt mật mã");
        shell_dirty = 1;
        return;
    }
    fid_pin_start(PS_VERIFY, PA_REMOVE_PIN);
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
    if(!vq_lock_pin_set()) {
        shell_toast("Hãy đặt mật mã trước");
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
    fid_toggle_flag("faceid_app_gate", "Khóa ứng dụng", 0);
}

void vq_faceid_action_toggle_relock(void)
{
    fid_toggle_flag("faceid_relock", "Tự động khóa lại", 1);
}

void vq_faceid_app_action(int app_index)
{
    if(!fid_app_manageable(app_index)) return;
    if(!vq_lock_pin_set()) {
        shell_toast("Hãy đặt mật mã trước");
        shell_dirty = 1;
        return;
    }
    const char *id = apps[app_index].id;
    int on = !fid_app_has(id);
    fid_app_toggle_id(id, on);
    if(!on)
        fid_session_remove(id);
    shell_toast("%s bảo vệ cho %s", on ? "Đã bật" : "Đã tắt",
                apps[app_index].name);
    shell_dirty = 1;
}

/* ---------- host preview / test helpers ---------- */
void vq_faceid_host_preview(const char *what)
{
    if(!what) return;
    if(!strcmp(what, "faceid-enroll")) {
        en_real = 0;
        en_mode = FE_CREATE;
        en_progress = 45;
        en_stage = 0;
        en_t0 = fid_now() - (FID_ENROLL_MS * 2 * 45 / 100);
        vq_settings_sub = 23;
    } else if(!strcmp(what, "faceid-alt")) {
        en_real = 0;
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
        gate_failed = 0;
        gate_unavail = 0;
        gate_progress = 38;
        gate_pin_len = gate_fallback ? 2 : 0;
        gate_pin[0] = '1';
        gate_pin[1] = '2';
        gate_pin[2] = 0;
        gate_pin_bad = 0;
        gate_t0 = fid_now() - (FID_SCAN_MS * 38 / 100);
    } else if(!strcmp(what, "shield") || !strcmp(what, "shield-pin")) {
        shield_active = 1;
        shield_fallback = !strcmp(what, "shield-pin");
        shield_progress = shield_fallback ? 0 : 38;
        shield_failed = 0;
        shield_unavail = 0;
        shield_pin_len = shield_fallback ? 2 : 0;
        shield_pin[0] = '1';
        shield_pin[1] = '2';
        shield_pin[2] = 0;
        shield_pin_bad = 0;
        shield_t0 = fid_now() - (FID_SCAN_MS * 38 / 100);
    }
}

int vq_faceid_host_test(void)
{
    int fails = 0;
#define FCHK(c) do { if(!(c)) { printf("FAIL: %s\n", #c); fails++; } } while(0)
    char tmp[] = "/tmp/faceid-host-XXXXXX";
    if(!mkdtemp(tmp)) return 9;
    setenv("NOVA_FACEID_DIR", tmp, 1);
    setenv("NOVA_FACEID_BIN", "/nonexistent/nova-faceid", 1);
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
        /* The simulated template is not a credential: no timer-based unlock,
         * the gate lands on the passcode pad instead. */
        FCHK(vq_faceid_gate_pin_mode());
        gate_t0 = fid_now() - (FID_SCAN_MS + 20);
        vq_faceid_tick(fid_now());
        FCHK(vq_faceid_gate_active() && pending_launch < 0);
        vq_faceid_gate_cancel();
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

    /* ---- real camera provider (mock nova-faceid binary) ---- */
    char rtmp[] = "/tmp/faceid-real-XXXXXX";
    if(!mkdtemp(rtmp)) fails++;
    char script[520], failflag[520];
    snprintf(script, sizeof(script), "%s/mock-faceid.sh", rtmp);
    snprintf(failflag, sizeof(failflag), "%s/fail", rtmp);
    FILE *sf = fopen(script, "w");
    if(sf) {
        fputs("#!/bin/sh\n"
              "cmd=\"$1\"; shift\n"
              "case \"$cmd\" in\n"
              "  status) echo \"READY backend=mock\"; exit 0;;\n"
              "  enroll)\n"
              "    out=\"\"\n"
              "    while [ $# -gt 0 ]; do\n"
              "      if [ \"$1\" = \"--out\" ]; then out=\"$2\"; shift 2; else shift; fi\n"
              "    done\n"
              "    if [ -f \"$NOVA_FACEID_MOCK_FAIL\" ]; then exit 1; fi\n"
              "    printf 'NOVAFACE\\001\\024\\370\\002\\000\\000\\000\\000' > \"$out\"\n"
              "    head -c 400 /dev/zero >> \"$out\"\n"
              "    exit 0;;\n"
              "  verify)\n"
              "    if [ -f \"$NOVA_FACEID_MOCK_FAIL\" ]; then exit 1; fi\n"
              "    exit 0;;\n"
              "esac\n"
              "exit 2\n", sf);
        fclose(sf);
        chmod(script, 0755);
    } else fails++;
    setenv("NOVA_FACEID_DIR", rtmp, 1);
    setenv("NOVA_FACEID_BIN", script, 1);
    setenv("NOVA_FACEID_MOCK_FAIL", failflag, 1);
    vq_pin_set_new("1234");
    FCHK(fid_provider_ready(1, NULL, 0));
    fid_enroll_begin(FE_CREATE);
    for(int i = 0; i < 400 && en_mode; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(vq_faceid_enrolled() && vq_faceid_real_enrolled() &&
         en_mode == FE_NONE && vq_settings_sub == 20);
    fid_enroll_begin(FE_ALT);
    for(int i = 0; i < 400 && en_mode; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(vq_faceid_alt_set() && fid_template_real_name("faceid_alt_template"));

    shell_screen = S_LOCK;
    lock_tracking = 0; lock_ready = 0; lock_done = 0;
    lock_failed = 0; lock_unavail = 0;
    int unlocked = 0;
    for(int i = 0; i < 500 && !unlocked; i++) {
        vq_faceid_tick(fid_now());
        if(vq_faceid_take_unlock()) unlocked = 1;
        usleep(5000);
    }
    FCHK(unlocked);
    shell_screen = S_HOME;
    vq_faceid_tick(fid_now());

    int ai2 = app_find("files");
    if(ai2 < 0 && napps > 0) ai2 = 0;
    if(ai2 >= 0) {
        while(fid_app_has(apps[ai2].id)) vq_faceid_app_action(ai2);
        vq_faceid_app_action(ai2);
        FILE *ff = fopen(failflag, "w");
        if(ff) fclose(ff);
        vq_faceid_gate_open(ai2);
        for(int i = 0; i < 500 && !gate_failed && vq_faceid_gate_active(); i++) {
            vq_faceid_tick(fid_now());
            usleep(5000);
        }
        FCHK(vq_faceid_gate_active() && gate_failed && pending_launch < 0);
        unlink(failflag);
        vq_faceid_gate_tap(SW() / 2, SH() / 2);
        for(int i = 0; i < 500 && vq_faceid_gate_active(); i++) {
            vq_faceid_tick(fid_now());
            usleep(5000);
        }
        FCHK(!vq_faceid_gate_active() && pending_launch == ai2);
        pending_launch = -1;
    }

    /* Security shield: settings, real-provider scan and PIN fallback. */
    fid_write_int("faceid_shield", 1);
    FCHK(vq_shield_enabled());
    FCHK(vq_shield_armed());
    vq_shield_timeout_cycle();          /* 30 -> 60 */
    FCHK(vq_shield_timeout_s() == 60);
    vq_shield_timeout_cycle();          /* 60 -> 300 */
    vq_shield_timeout_cycle();          /* 300 -> 30 */
    FCHK(vq_shield_timeout_s() == 30);
    FCHK(vq_shield_should_raise(31000));
    vq_shield_raise();
    FCHK(vq_shield_active());
    for(int i = 0; i < 500 && vq_shield_active(); i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(!vq_shield_active());
    FCHK(!vq_shield_should_raise(31000));   /* hold after unlock */
    vq_shield_raise();
    FCHK(vq_shield_active());
    shield_fallback = 1;
    int kx, ky, kbw, kbh, kgx, kgy;
    vq_keypad_geo(&kx, &ky, &kbw, &kbh, &kgx, &kgy);
    for(int k = 0; k < 4; k++) {
        int cx = kx + (k % 3) * (kbw + kgx) + kbw / 2;
        int cy = ky + (k / 3) * (kbh + kgy) + kbh / 2;
        vq_shield_tap(cx, cy);          /* digits 1,2,3,4 */
    }
    FCHK(!vq_shield_active());
    fid_write_int("faceid_shield", 0);

    setenv("NOVA_FACEID_BIN", "/nonexistent/nova-faceid", 1);
    FCHK(!fid_provider_ready(1, NULL, 0));
    shell_screen = S_LOCK;
    lock_tracking = 0; lock_ready = 0; lock_done = 0;
    lock_failed = 0; lock_unavail = 0;
    for(int i = 0; i < 20; i++) {
        vq_faceid_tick(fid_now());
        usleep(2000);
    }
    FCHK(lock_unavail || lock_failed);
    FCHK(vq_faceid_take_unlock() == 0);
    shell_screen = S_HOME;
    vq_faceid_tick(fid_now());
    unsetenv("NOVA_FACEID_MOCK_FAIL");

    /* Remove Face ID / passcode flows. */
    shell_screen = S_SETTINGS;
    vq_settings_sub = 20;
    pin_stage = PS_NONE;
    /* ---- passcode lengths and multi-tier high-security apps ---- */
    FCHK(vq_pin_length(1) == 4 && vq_pin_length(2) == 6 && vq_pin_length(3) == 8);
    FCHK(vq_pin_length_cycle() == 6);
    FCHK(vq_pin_length(1) == 6);
    FCHK(vq_pin_length_cycle() == 8);
    FCHK(vq_pin_length_cycle() == 4);
    vq_pin_tier_set_new(1, "1111");
    vq_pin_tier_set_new(2, "111111");
    vq_pin_tier_set_new(3, "11111111");
    FCHK(vq_pin_tiers() == 3);
    FCHK(vq_pin_tier_check(2, "111111") && !vq_pin_tier_check(2, "1111"));
    FCHK(vq_pin_tier_check(3, "11111111"));
    fid_write_int("pin_tiers", 1);
    FCHK(vq_pin_secure_tiers());
    if(ai2 >= 0) {
        vq_faceid_app_action(ai2);
        fid_session_remove(apps[ai2].id);
        gate_bypass_app = -1;
        vq_faceid_gate_open(ai2);
        gate_fallback = 1;          /* PIN path regardless of enrollment */
        gate_tier = 1;
        FCHK(gate_tier == 1 && vq_faceid_gate_pin_mode());
        int gx2, gy2, gw2, gh2, ggx2, ggy2;
        vq_keypad_geo(&gx2, &gy2, &gw2, &gh2, &ggx2, &ggy2);
        int kx2 = gx2 + gw2 / 2, ky2 = gy2 + gh2 / 2;
        for(int i = 0; i < 4; i++) vq_faceid_gate_tap(kx2, ky2);
        FCHK(vq_faceid_gate_active() && gate_tier == 2 && !gate_pin_bad);
        for(int i = 0; i < 6; i++) vq_faceid_gate_tap(kx2, ky2);
        FCHK(vq_faceid_gate_active() && gate_tier == 3 && !gate_pin_bad);
        for(int i = 0; i < 8; i++) vq_faceid_gate_tap(kx2, ky2);
        FCHK(!vq_faceid_gate_active() && pending_launch == ai2);
        pending_launch = -1;
    }
    fid_write_int("pin_tiers", 0);
    vq_pin_tier_clear(2);
    vq_pin_tier_clear(3);
    vq_pin_tier_set_new(1, "1234");

    /* The passcode can be removed independently of Face ID. */
    vq_faceid_action_remove_pin();
    FCHK(pin_stage == PS_VERIFY && pin_after == PA_REMOVE_PIN);
    pin_stage = PS_NONE;
    FCHK(vq_lock_pin_set());
    vq_faceid_action_remove();
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
         pin_after == PA_REMOVE_FACE);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(!vq_faceid_enrolled() && !vq_faceid_alt_set() &&
         !vq_faceid_real_enrolled());
    FCHK(!vq_faceid_lock_active());
    FCHK(vq_lock_pin_set());
    if(ai2 >= 0) FCHK(!fid_app_has(apps[ai2].id));

    /* Passcode alone protects apps and the shield; no face needed. */
    fid_write_int("faceid_shield", 1);
    FCHK(!vq_faceid_enrolled() && vq_shield_armed());
    fid_write_int("faceid_shield", 0);
    if(ai2 >= 0) {
        vq_faceid_app_action(ai2);
        FCHK(fid_app_has(apps[ai2].id));
        fid_session_remove(apps[ai2].id);
        gate_bypass_app = -1;
        FCHK(vq_faceid_launch_blocked(ai2));
        vq_faceid_gate_open(ai2);
        FCHK(vq_faceid_gate_pin_mode());
        gate_pin_len = 0;
        int gx, gy, gbw, gbh, ggx, ggy;
        vq_keypad_geo(&gx, &gy, &gbw, &gbh, &ggx, &ggy);
        for(int k = 0; k < 4; k++) {
            int cx = gx + (k % 3) * (gbw + ggx) + gbw / 2;
            int cy = gy + (k / 3) * (gbh + ggy) + gbh / 2;
            vq_faceid_gate_tap(cx, cy);       /* 1234 */
        }
        FCHK(!vq_faceid_gate_active() && pending_launch == ai2);
        pending_launch = -1;
    }

    vq_faceid_action_remove_pin();
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
         pin_after == PA_REMOVE_PIN);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(!vq_lock_pin_set());
    setenv("NOVA_FACEID_DIR", tmp, 1);

    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' '%s'", tmp, rtmp);
    if(system(cmd) != 0) fails++;
    unsetenv("NOVA_FACEID_DIR");
    unsetenv("NOVA_FACEID_BIN");
    fprintf(fails ? stderr : stdout, "FACEID_HOST_TEST_%s fails=%d\n",
            fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
#undef FCHK
}
