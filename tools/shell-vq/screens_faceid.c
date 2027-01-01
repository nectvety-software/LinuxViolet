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

/* ---------- fingerprint provider bridge (nova-fingerprint) ----------
 * Daemon nova-fingerprint sở hữu cảm biến FPC1020 (trustlet fpctzapp); shell
 * chỉ gọi CLI. Hợp đồng tiến trình:
 *   status              -> dòng đầu "READY enrolled=N", exit 0 (sau đó là UNAVAILABLE)
 *   verify --timeout ms -> 0 khớp, 1 không khớp (hết lượt), 3 hết giờ chờ ngón
 *                          tay, 2 không sẵn sàng
 *   enroll --progress F -> ghi "remaining status" vào F mỗi lần ghi nhận;
 *                          exit 0 = đã thêm (in "OK <id>"), khác 0 = thất bại
 *   remove <id|all>     -> exit 0
 * Env NOVA_FINGERPRINT_BIN (test host), NOVA_FP_FAIL / NOVA_FP_TIMEOUT (mock). */
#define FID_FP_VERIFY_MS     30000   /* CLI chờ ngón tay */
#define FID_FP_JOB_TMO_MS    40000
#define FID_FP_ENROLL_TMO_MS 170000
#define FID_FP_FAIL_TMO_MS   35000   /* hết giờ chờ ngón tay: chạy lại job */

static const char *fid_finger_bin(void)
{
    const char *b = getenv("NOVA_FINGERPRINT_BIN");
    return (b && *b) ? b : "/usr/bin/nova-fingerprint";
}

int vq_fingerprint_count(void)
{
    int n = fid_read_int("fingerprint_count", 0);
    return n < 0 ? 0 : n;
}

int vq_fingerprint_enrolled(void) { return vq_fingerprint_count() > 0; }

static int fid_finger_unlock_flag(void)
{
    return fid_read_int("fingerprint_unlock", 1) != 0;
}

/* `nova-fingerprint status`: READY khi daemon + TA sẵn sàng. Cache 4 s; số
 * template trong câu trả lời đồng bộ lại fingerprint_count. */
static int fid_finger_ready(int force)
{
    static int valid, ready;
    static int64_t cached_at;
    int64_t now = fid_now();
    if(force || !valid || now < cached_at || now - cached_at > 4000) {
        valid = 1;
        cached_at = now;
        ready = 0;
        char cmd[640];
        snprintf(cmd, sizeof(cmd), "%s status 2>/dev/null", fid_finger_bin());
        FILE *p = popen(cmd, "r");
        if(p) {
            char line[160];
            ready = fgets(line, sizeof(line), p) && !strncmp(line, "READY", 5);
            int n = -1;
            if(ready && sscanf(line, "READY enrolled=%d", &n) == 1 && n >= 0 &&
               n != vq_fingerprint_count())
                fid_write_int("fingerprint_count", n);
            if(pclose(p) != 0) ready = 0;
        }
    }
    return ready;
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
/* Một job nền = một tiến trình provider (nova-faceid hoặc nova-fingerprint).
 * Hai slot để camera và cảm biến vân tay có thể chờ song song trong cùng một
 * ngữ cảnh quét; fid_job_* là wrapper cho slot camera (mã cũ giữ nguyên). */
typedef struct {
    int mode, active, status;
    pid_t pid;
    int64_t t0;
    int tmo;
    char tmp[420];
} fid_job_t;
static fid_job_t fid_job;   /* camera provider */
static fid_job_t fp_job;    /* fingerprint provider */

static void job_reset(fid_job_t *j)
{
    memset(j, 0, sizeof(*j));
    j->pid = -1;
    j->status = -1;
    j->tmo = FID_JOB_TIMEOUT_MS;
}

static void job_cancel(fid_job_t *j)
{
    if(j->active && j->pid > 0) {
        kill(j->pid, SIGKILL);
        int st;
        while(waitpid(j->pid, &st, 0) < 0 && errno == EINTR) { }
    }
    if(j->tmp[0]) unlink(j->tmp);
    job_reset(j);
}

static void job_cancel_mode(int mode)
{
    if(fid_job.mode == mode) job_cancel(&fid_job);
    if(fp_job.mode == mode) job_cancel(&fp_job);
}

static int job_spawn(fid_job_t *j, int mode, int tmo, char *const argv[],
                     const char *tmp)
{
    job_cancel(j);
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
    j->mode = mode;
    j->active = 1;
    j->pid = pid;
    j->status = -1;
    j->t0 = fid_now();
    j->tmo = tmo;
    if(tmp) snprintf(j->tmp, sizeof(j->tmp), "%s", tmp);
    return 1;
}

static int job_poll(fid_job_t *j)
{
    if(!j->active) return 1;
    int st = 0;
    pid_t r = waitpid(j->pid, &st, WNOHANG);
    if(r == 0) return 0;
    j->active = 0;
    if(r == j->pid && WIFEXITED(st))
        j->status = WEXITSTATUS(st);
    else
        j->status = -2;
    return 1;
}

static int job_timed_out(fid_job_t *j, int64_t now)
{
    return j->active && now - j->t0 > j->tmo;
}

static void fid_job_cancel(void) { job_cancel(&fid_job); }
static int fid_job_spawn(int mode, char *const argv[], const char *tmp)
{
    return job_spawn(&fid_job, mode, FID_JOB_TIMEOUT_MS, argv, tmp);
}
static int fid_job_poll(void) { return job_poll(&fid_job); }
static int fid_job_timed_out(int64_t now) { return job_timed_out(&fid_job, now); }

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

/* Job verify vân tay cho một ngữ cảnh; provider không sẵn sàng → 0. */
static int fp_start_verify(int mode)
{
    if(!vq_fingerprint_enrolled()) return 0;
    if(!fid_finger_ready(1)) return 0;
    static char tmo[16];
    snprintf(tmo, sizeof(tmo), "%d", FID_FP_VERIFY_MS);
    char *argv[6];
    int n = 0;
    argv[n++] = (char *)fid_finger_bin();
    argv[n++] = (char *)"verify";
    argv[n++] = (char *)"--timeout";
    argv[n++] = tmo;
    argv[n] = NULL;
    return job_spawn(&fp_job, mode, FID_FP_JOB_TMO_MS, argv, NULL);
}

/* ---------- quét sinh trắc dùng chung (khóa màn hình / cổng ứng dụng / lá chắn) ----------
 * Provider đã thất bại trong ngữ cảnh hiện tại bị tắt tới lần thử lại
 * (fid_scan_reset), để job camera không tự khởi động lại mỗi tick trong lúc
 * cảm biến vẫn đang chờ ngón tay. */
enum { FSCAN_NONE = 0, FSCAN_OK = 1, FSCAN_FAIL = 2, FSCAN_UNAVAIL = 3 };
static int scan_face_off, scan_finger_off;
static int fid_unlock_flag(void);

static void fid_scan_reset(void)
{
    scan_face_off = 0;
    scan_finger_off = 0;
}

/* lock: chỉ provider có công tắc "Mở khóa điện thoại" bật. */
static int scan_face_on(int lock)
{
    return !scan_face_off && vq_faceid_real_enrolled() &&
           (!lock || fid_unlock_flag());
}

static int scan_finger_on(int lock)
{
    return !scan_finger_off && vq_fingerprint_enrolled() &&
           (!lock || fid_finger_unlock_flag());
}

/* Một bước quét: bật job của provider đang bật, gom kết quả.
 * OK = khớp; FAIL = không khớp và không còn provider nào chờ; UNAVAIL = không
 * có provider nào chạy được; NONE = vẫn đang chờ. */
static int fid_scan_step(int mode, int64_t now, int *face_on, int *finger_on)
{
    int res = FSCAN_NONE, start_failed = 0;

    if(*face_on) {
        if(!(fid_job.active && fid_job.mode == mode)) {
            if(fid_start_verify(mode) <= 0) {
                *face_on = 0;
                scan_face_off = 1;
                start_failed = 1;
            }
        } else if(fid_job_poll()) {
            *face_on = 0;
            scan_face_off = 1;
            if(fid_job.status == 0) return FSCAN_OK;
            res = fid_job.status == 1 ? FSCAN_FAIL : FSCAN_UNAVAIL;
        } else if(fid_job_timed_out(now)) {
            fid_job_cancel();
            *face_on = 0;
            scan_face_off = 1;
            res = FSCAN_FAIL;
        }
    }
    if(*finger_on) {
        if(!(fp_job.active && fp_job.mode == mode)) {
            if(!fp_start_verify(mode)) {
                *finger_on = 0;
                scan_finger_off = 1;
                start_failed = 1;
            }
        } else if(job_poll(&fp_job)) {
            int st = fp_job.status;

            job_reset(&fp_job);
            if(st == 0) return FSCAN_OK;
            if(st == 3) {
                /* Hết giờ chờ ngón tay: tick sau chạy lại, không tính thất bại. */
            } else if(st == 1) {
                *finger_on = 0;
                scan_finger_off = 1;
                res = FSCAN_FAIL;
            } else {
                *finger_on = 0;
                scan_finger_off = 1;
                if(res == FSCAN_NONE) res = FSCAN_UNAVAIL;
            }
        } else if(job_timed_out(&fp_job, now)) {
            job_cancel(&fp_job);
        }
    }
    if(res == FSCAN_FAIL && *finger_on) res = FSCAN_NONE;
    if(res == FSCAN_UNAVAIL && (*finger_on || *face_on)) res = FSCAN_NONE;
    /* Không provider nào khởi động được (driver thiếu, template mô phỏng cũ). */
    if(res == FSCAN_NONE && start_failed && !*face_on && !*finger_on)
        res = FSCAN_UNAVAIL;
    if(res != FSCAN_NONE) job_cancel_mode(mode);
    return res;
}

/* Tiến trình hiển thị: camera theo thời gian (tối đa 92%); vân tay không có
 * tiến trình nên thanh "thở" nhẹ 3..6% cho biết vẫn đang chờ ngón tay. */
static int fid_scan_progress(int mode, int64_t t0, int64_t now, int face_on,
                             int finger_on, int cur)
{
    if(face_on && fid_job.active && fid_job.mode == mode) {
        int pct = (int)((now - t0) * 100 / FID_REAL_VERIFY_MS);
        if(pct < 0) pct = 0;
        if(pct > 92) pct = 92;
        return pct;
    }
    if(finger_on && fp_job.active && fp_job.mode == mode)
        return (now / 700) % 2 ? 6 : 3;
    return cur;
}

/* Tiêu đề/icon của thẻ quét theo provider đang tham gia. */
static const char *fid_bio_title(int both_face, int finger)
{
    if(finger && both_face) return "Face ID · Vân tay";
    return finger ? "Vân tay" : "Face ID";
}

/* ---------- Kho bảo mật (nova-vault): mã trạng thái và khai báo trước ----------
 * Thân hàm ở cuối phần actions; định nghĩa lên đây vì fid_pin_submit và màn
 * hình chính dùng trước. */
#define VAULT_NONE   -1
#define VAULT_INIT    4
#define VAULT_LOCKED  3
#define VAULT_OPEN    0
#define VAULT_SYNC_TMO_MS 8000
static void fid_vault_create(const char *pin);
static void fid_vault_destroy(void);
static void fid_vault_rewrap(const char *old, const char *nw);

/* ---------- Face ID state ---------- */
int vq_faceid_face_enrolled(void)
{
    char t[80];
    return fid_read_text("faceid_template", t, sizeof(t));
}

/* "Đã đăng ký sinh trắc": Face ID (thật hoặc mô phỏng cũ) hoặc vân tay. Mọi
 * cổng bảo vệ (khóa màn hình, ứng dụng, lá chắn) dùng predicate này. */
int vq_faceid_enrolled(void)
{
    return vq_faceid_face_enrolled() || vq_fingerprint_enrolled();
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
    if(!vq_lock_pin_set()) return 0;
    return (vq_faceid_face_enrolled() && fid_unlock_flag()) ||
           (vq_fingerprint_enrolled() && fid_finger_unlock_flag());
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
enum { FE_NONE = 0, FE_CREATE = 1, FE_RESET = 2, FE_ALT = 3, FE_FINGER = 4 };
static int en_mode, en_progress, en_stage, en_real;
static int64_t en_t0;
/* Vân tay: en_progress = (tổng - còn lại)/tổng; en_stage = 1 khi có ít nhất
 * một lần chạm được ghi nhận; en_fp_bad = lần chạm vừa rồi kém chất lượng. */
static int en_fp_total, en_fp_remaining, en_fp_bad;
static char en_fp_prog[420];
static int en_fp_preview;   /* host preview: giữ trạng thái staged, không kết thúc */

static void fid_enroll_reset_state(void)
{
    en_mode = FE_NONE;
    en_progress = 0;
    en_stage = 0;
    en_real = 0;
    en_fp_total = 0;
    en_fp_remaining = 0;
    en_fp_bad = 0;
    en_fp_preview = 0;
    if(en_fp_prog[0]) unlink(en_fp_prog);
    en_fp_prog[0] = 0;
}

static void fid_enroll_begin_finger(void)
{
    if(!fid_finger_ready(1)) {
        shell_toast("Cảm biến vân tay không sẵn sàng");
        shell_dirty = 1;
        return;
    }
    char dir[320];
    fid_dir(dir, sizeof(dir));
    snprintf(en_fp_prog, sizeof(en_fp_prog), "%s/.fingerprint-progress-XXXXXX", dir);
    int fd = mkstemp(en_fp_prog);
    if(fd < 0) {
        en_fp_prog[0] = 0;
        shell_toast("Không tạo được tệp tiến trình");
        shell_dirty = 1;
        return;
    }
    close(fd);
    char *argv[5];
    argv[0] = (char *)fid_finger_bin();
    argv[1] = (char *)"enroll";
    argv[2] = (char *)"--progress";
    argv[3] = en_fp_prog;
    argv[4] = NULL;
    if(!job_spawn(&fp_job, FJ_ENROLL, FID_FP_ENROLL_TMO_MS, argv, NULL)) {
        fid_enroll_reset_state();
        shell_toast("Không chạy được nova-fingerprint");
        shell_dirty = 1;
        return;
    }
    en_mode = FE_FINGER;
    en_t0 = fid_now();
    en_progress = 0;
    en_stage = 0;
    en_real = 1;
    en_fp_total = 0;
    en_fp_remaining = 0;
    en_fp_bad = 0;
    vq_settings_sub = 23;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void fid_enroll_finish_finger(int ok, int status)
{
    if(fp_job.mode == FJ_ENROLL) job_cancel(&fp_job);
    if(ok) {
        fid_finger_ready(1); /* đồng bộ lại số template từ status */
        shell_toast("Đã thêm vân tay (%d ngón)", vq_fingerprint_count());
        shell_vibrate(15);
    } else if(status == 2) {
        shell_toast("Hết giờ chờ - thử lại và chạm cảm biến");
    } else if(status == 1) {
        shell_toast("Không ghi nhận được vân tay - thử lại");
        shell_vibrate(15);
    } else if(status >= 4 || status == -1) {
        shell_toast("Cảm biến vân tay không sẵn sàng");
    }
    fid_enroll_reset_state();
    vq_settings_sub = 20;
    shell_dirty = 1;
}

/* Đọc tệp tiến trình "remaining status" và chờ job enroll vân tay. */
static void fid_enroll_finger_tick(int64_t now, int *changed)
{
    if(en_fp_preview) return;
    FILE *f = fopen(en_fp_prog, "r");
    int remaining = -2, status = 0;
    if(f) {
        if(fscanf(f, "%d %d", &remaining, &status) != 1) remaining = -2;
        fclose(f);
    }
    if(remaining == -1) {
        /* -1 <status>: lần chạm kém (2 quá lâu, 3 quá nhanh, 4 chất lượng kém). */
        if(!en_fp_bad) {
            en_fp_bad = 1;
            *changed = 1;
        }
    } else if(remaining >= 0) {
        if(en_fp_bad) {
            en_fp_bad = 0;
            *changed = 1;
        }
        if(en_fp_total <= 0) en_fp_total = remaining + 1;
        en_fp_remaining = remaining;
        if(!en_stage) {
            en_stage = 1;
            *changed = 1;
        }
        int pct = (en_fp_total - remaining) * 100 / en_fp_total;
        if(pct < 0) pct = 0;
        if(pct > 99) pct = 99;
        if(pct != en_progress) {
            en_progress = pct;
            *changed = 1;
        }
    }
    if(fp_job.active && fp_job.mode == FJ_ENROLL) {
        if(job_poll(&fp_job)) {
            fid_enroll_finish_finger(fp_job.status == 0, fp_job.status);
            *changed = 1;
        } else if(job_timed_out(&fp_job, now)) {
            fid_enroll_finish_finger(0, 2);
            *changed = 1;
        }
    } else {
        fid_enroll_finish_finger(0, -1);
        *changed = 1;
    }
}

static void fid_enroll_begin(int mode)
{
    if(mode == FE_FINGER) {
        fid_enroll_begin_finger();
        return;
    }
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
       PA_REMOVE_PIN = 6, PA_ENROLL_FINGER = 7, PA_ENROLL_NEW_FINGER = 8,
       PA_REMOVE_FINGER = 9, PA_VAULT_CREATE = 10, PA_VAULT_DESTROY = 11 };
static char pin_verified[8]; /* PIN vừa xác minh ở PS_VERIFY (dùng bọc lại khoá kho) */
static int pin_stage, pin_after, pin_change_was_set;
static void fid_remove_finger(void);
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
            snprintf(pin_verified, sizeof(pin_verified), "%s", pin_buf);
            vq_pin_ok_hook(pin_buf);
            if(pin_after == PA_CHANGE_PIN) {
                fid_pin_start(PS_NEW, PA_CHANGE_PIN);
            } else if(pin_after == PA_RESET_FACE) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_RESET);
            } else if(pin_after == PA_ALT) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_ALT);
            } else if(pin_after == PA_ENROLL_FINGER) {
                pin_stage = PS_NONE;
                fid_enroll_begin(FE_FINGER);
            } else if(pin_after == PA_REMOVE_FACE) {
                pin_stage = PS_NONE;
                fid_remove_faceid();
            } else if(pin_after == PA_REMOVE_FINGER) {
                pin_stage = PS_NONE;
                fid_remove_finger();
            } else if(pin_after == PA_VAULT_CREATE) {
                char pin[8];
                snprintf(pin, sizeof(pin), "%s", pin_buf);
                pin_stage = PS_NONE;
                fid_vault_create(pin);
            } else if(pin_after == PA_VAULT_DESTROY) {
                pin_stage = PS_NONE;
                fid_vault_destroy();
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
            vq_pin_set_new(pin_new);
            if(pin_after == PA_CHANGE_PIN && pin_change_was_set)
                fid_vault_rewrap(pin_verified, pin_new);
            int after = pin_after;
            int had = pin_change_was_set;
            pin_stage = PS_NONE;
            shell_vibrate(12);
            if(after == PA_ENROLL_NEW) {
                shell_toast("Đã đặt mật mã");
                fid_enroll_begin(FE_CREATE);
            } else if(after == PA_ENROLL_NEW_FINGER) {
                shell_toast("Đã đặt mật mã");
                fid_enroll_begin(FE_FINGER);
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
static int gate_failed, gate_unavail;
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
    job_cancel_mode(FJ_GATE);
    fid_scan_reset();
    gate_app = app_index;
    gate_fallback = 0;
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
    job_cancel_mode(FJ_GATE);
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
            fid_scan_reset();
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
                vq_pin_ok_hook(gate_pin);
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
    job_cancel_mode(FJ_GATE);
    fid_scan_reset();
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
    return vq_shield_enabled() && vq_faceid_enrolled() && vq_lock_pin_set();
}

int vq_shield_active(void) { return shield_active; }

void vq_shield_drop(void)
{
    if(!shield_active) return;
    job_cancel_mode(FJ_SHIELD);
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
    shield_fallback = 0;
    shield_pin_len = 0;
    shield_pin_bad = 0;
    shield_progress = 0;
    shield_failed = 0;
    shield_unavail = 0;
    shield_t0 = fid_now();
    job_cancel_mode(FJ_SHIELD);
    fid_scan_reset();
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
            fid_scan_reset();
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
                vq_pin_ok_hook(shield_pin);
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
            vq_vault_lock_on_lock();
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
    job_cancel_mode(FJ_SHIELD);
    fid_scan_reset();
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
    if(!vq_faceid_lock_active()) return 0;
    if(!vq_faceid_real_enrolled() && !vq_fingerprint_enrolled()) return 0;
    int landscape = SW() > SH();
    int cw = landscape ? SW() / 2 : SW();
    int cx = cw / 2;
    int tile = landscape ? SDP(34) : SDP(56);
    int ty = landscape ? SH() * 50 / 100 : SH() * 32 / 100;
    int y0 = ty - SDP(74), y1 = ty + tile + SDP(74);
    if(x < cx - SDP(170) || x > cx + SDP(170) || y < y0 || y > y1)
        return 0;
    job_cancel_mode(FJ_LOCK);
    fid_scan_reset();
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
            job_cancel_mode(FJ_LOCK);
            fid_scan_reset();
            fid_session_clear();
            changed = 1;
        }
        int face_on = scan_face_on(1), finger_on = scan_finger_on(1);
        if(face_on || finger_on) {
            if(!lock_done && !lock_failed && !lock_unavail) {
                int r = fid_scan_step(FJ_LOCK, now, &face_on, &finger_on);
                if(r == FSCAN_OK) {
                    lock_done = 1;
                    lock_ready = 1;
                    lock_progress = 100;
                } else if(r == FSCAN_FAIL) {
                    lock_failed = 1;
                    lock_progress = 0;
                    shell_vibrate(15);
                } else if(r == FSCAN_UNAVAIL) {
                    lock_unavail = 1;
                    lock_progress = 0;
                }
                if(r != FSCAN_NONE) changed = 1;
                int pct = fid_scan_progress(FJ_LOCK, lock_t0, now, face_on,
                                            finger_on, lock_progress);
                if(pct != lock_progress) {
                    lock_progress = pct;
                    changed = 1;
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
        job_cancel_mode(FJ_LOCK);
        changed = 1;
    }

    /* App launch gate scan. */
    if(gate_app >= 0) {
        if(gate_app >= napps) {
            gate_app = -1;
            gate_fallback = 0;
            changed = 1;
        } else if(!gate_fallback) {
            int face_on = scan_face_on(0), finger_on = scan_finger_on(0);
            if(face_on || finger_on) {
                if(!gate_failed && !gate_unavail) {
                    int r = fid_scan_step(FJ_GATE, now, &face_on, &finger_on);
                    if(r == FSCAN_OK) {
                        gate_progress = 100;
                        fid_gate_succeed();
                    } else if(r == FSCAN_FAIL) {
                        gate_failed = 1;
                        gate_progress = 0;
                        gate_t0 = now;
                        shell_vibrate(15);
                    } else if(r == FSCAN_UNAVAIL) {
                        gate_unavail = 1;
                        gate_progress = 0;
                    }
                    if(r != FSCAN_NONE) changed = 1;
                    if(r != FSCAN_OK) {
                        int pct = fid_scan_progress(FJ_GATE, gate_t0, now, face_on,
                                                    finger_on, gate_progress);
                        if(pct != gate_progress) {
                            gate_progress = pct;
                            changed = 1;
                        }
                    }
                }
            } else {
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
    }

    /* Security shield scan. */
    if(shield_active && !shield_fallback) {
        int face_on = scan_face_on(0), finger_on = scan_finger_on(0);
        if(face_on || finger_on) {
            if(!shield_failed && !shield_unavail) {
                int r = fid_scan_step(FJ_SHIELD, now, &face_on, &finger_on);
                if(r == FSCAN_OK) {
                    shield_progress = 100;
                    vq_shield_drop();
                } else if(r == FSCAN_FAIL) {
                    shield_failed = 1;
                    shield_progress = 0;
                    shield_t0 = now;
                    shell_vibrate(15);
                } else if(r == FSCAN_UNAVAIL) {
                    shield_unavail = 1;
                    shield_progress = 0;
                }
                if(r != FSCAN_NONE) changed = 1;
                if(r != FSCAN_OK) {
                    int pct = fid_scan_progress(FJ_SHIELD, shield_t0, now, face_on,
                                                finger_on, shield_progress);
                    if(pct != shield_progress) {
                        shield_progress = pct;
                        changed = 1;
                    }
                }
            }
        } else {
            int64_t el = now - shield_t0;
            int pct = (int)(el * 100 / FID_SCAN_MS);
            if(pct < 0) pct = 0;
            if(pct > 100) pct = 100;
            if(pct != shield_progress) {
                shield_progress = pct;
                changed = 1;
            }
            if(el >= FID_SCAN_MS) {
                vq_shield_drop();
                changed = 1;
            }
        }
    }

    /* Enrollment scan. */
    if(shell_screen == S_SETTINGS && vq_settings_sub == 23 && en_mode) {
        int64_t el = now - en_t0;
        if(en_mode == FE_FINGER) {
            fid_enroll_finger_tick(now, &changed);
        } else if(en_real) {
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
    int enrolled = vq_faceid_enrolled();   /* Face ID hoặc vân tay */
    int face_set = vq_faceid_face_enrolled();
    int fp_n = vq_fingerprint_count();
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
    vqe_node_t *st = vq_lab(sl, face_set ? "Đã thiết lập" : "Chưa thiết lập",
                            SDP(13), face_set ? P->accent : P->ink2,
                            VQE_TEXT_LEFT);
    vq_text_in(st, tx, y + SDP(50), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    char sub[128];
    if(face_set)
        snprintf(sub, sizeof(sub), "Diện mạo thay thế: %s",
                 alt_set ? "Đã thiết lập" : "Chưa thiết lập");
    else if(!pin_set)
        snprintf(sub, sizeof(sub), "Cần đặt mật mã trước khi dùng Face ID");
    else
        snprintf(sub, sizeof(sub), "Dùng khuôn mặt để mở khóa và bảo vệ ứng dụng");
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
               face_set ? "Đặt lại Face ID" : "Tạo Face ID",
               face_set ? "Thiết lập lại khuôn mặt đã đăng ký"
                        : "Quét khuôn mặt để đăng ký Face ID",
               NULL, 0, 0, 1, A_FACEID_ENROLL, 1);
    y += rh + SDP(12);

    /* Vân tay (cảm biến FPC1020 qua nova-fingerprint) */
    int fp_ready = fid_finger_ready(0);
    vq_fill(sl, x, y, cw, hh, card, 255, SDP(18));
    iy = y + (hh - isz) / 2;
    vq_fill(sl, ix, iy, isz, isz, P->accent_soft, 255, isz / 2);
    vq_icon(sl, shell_icon_cp("fingerprint"), ix + (isz - SDP(26)) / 2,
            iy + (isz - SDP(26)) / 2, SDP(26), P->accent);
    t = vq_lab(sl, "Vân tay", SDP(17), P->ink, VQE_TEXT_LEFT);
    vq_text_in(t, tx, y + SDP(20), cw - (tx - x) - SDP(16), SDP(26),
               VQE_TEXT_LEFT);
    char fps[48];
    if(fp_n) snprintf(fps, sizeof(fps), "Đã thêm %d ngón tay", fp_n);
    else snprintf(fps, sizeof(fps), "Chưa thiết lập");
    st = vq_lab(sl, fps, SDP(13), fp_n ? P->accent : P->ink2, VQE_TEXT_LEFT);
    vq_text_in(st, tx, y + SDP(50), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    snprintf(sub, sizeof(sub), "%s",
             !pin_set ? "Cần đặt mật mã trước khi dùng vân tay"
             : fp_n   ? "Dùng ngón tay để mở khóa và bảo vệ ứng dụng"
                      : "Chạm cảm biến dưới màn hình để đăng ký ngón tay");
    sb = vq_lab(sl, sub, SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(sb, tx, y + SDP(76), cw - (tx - x) - SDP(16), SDP(20),
               VQE_TEXT_LEFT);
    snprintf(prov, sizeof(prov), "Nhà cung cấp: %s",
             fp_ready ? "Cảm biến FPC1020 · TrustZone"
                      : "Cảm biến vân tay không sẵn sàng");
    pl = vq_lab(sl, prov, SDP(11), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(pl, tx, y + SDP(98), cw - (tx - x) - SDP(16), SDP(18),
               VQE_TEXT_LEFT);
    y += hh + SDP(10);

    int fp_rows = fp_n ? 2 : 1;
    vq_fill(sl, x, y, cw, fp_rows * rh, card, 255, SDP(18));
    int ry3 = vq_set_row(sl, x, y, cw, rh, "fingerprint", 0x1A73E8,
                         fp_n ? "Thêm ngón tay" : "Thêm vân tay",
                         "Chạm cảm biến nhiều lần để ghi nhận ngón tay",
                         NULL, 0, 0, 1, A_FP_ENROLL, fp_n == 0);
    if(fp_n)
        vq_set_row(sl, x, ry3, cw, rh, "delete", 0xC62828, "Gỡ vân tay",
                   "Xoá toàn bộ ngón tay đã đăng ký", NULL, 0, 0, 0,
                   A_FP_REMOVE, 1);
    y += fp_rows * rh + SDP(12);

    int rm_rows = (face_set ? 1 : 0) + (pin_set ? 1 : 0);
    if(rm_rows > 0) {
        vq_fill(sl, x, y, cw, rm_rows * rh, card, 255, SDP(18));
        int ry2 = y, done = 0;
        if(face_set) {
            done++;
            ry2 = vq_set_row(sl, x, ry2, cw, rh, "delete", 0xC62828,
                             "Gỡ Face ID",
                             "Xoá khuôn mặt, diện mạo thay thế và danh sách ứng dụng",
                             NULL, 0, 0, 0, A_FACEID_REMOVE,
                             done == rm_rows);
        }
        if(pin_set) {
            done++;
            ry2 = vq_set_row(sl, x, ry2, cw, rh, "delete", 0xC62828,
                             "Gỡ mật mã",
                             enrolled ? "Gỡ Face ID/vân tay trước khi gỡ mật mã"
                                      : "Xoá mã 4 chữ số bảo vệ máy",
                             NULL, 0, 0, 0, A_FACEID_REMOVE_PIN,
                             done == rm_rows);
        }
        y += rm_rows * rh + SDP(12);
    }

    vq_set_head(sl, x, cw, y, "SỬ DỤNG FACE ID / VÂN TAY CHO");
    y += SDP(44);
    int rows = 5;
    vq_fill(sl, x, y, cw, rows * rh, card, 255, SDP(18));
    int ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x1A73E8,
                    "Mở khóa điện thoại",
                    "Mở khóa màn hình khóa bằng Face ID", NULL,
                    1, face_set && fid_unlock_flag(), 0,
                    A_FACEID_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "fingerprint", 0x1A73E8,
                    "Mở khóa bằng vân tay",
                    "Chạm cảm biến để mở khóa màn hình khóa", NULL,
                    1, fp_n && fid_finger_unlock_flag(), 0,
                    A_FP_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "keyboard", 0x2A8FA8,
                    "Tự động điền mật khẩu",
                    "Dùng Face ID/vân tay để xác thực mật khẩu đã lưu", NULL,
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
                    "Ứng dụng dùng Face ID / vân tay",
                    "Quản lý ứng dụng yêu cầu xác thực sinh trắc", acount,
                    0, 0, 1, A_FACEID_APPS, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "settings", 0x1E8E3E,
                    "Cài đặt truy cập",
                    "Khóa ứng dụng, tự động điền, xác thực lại", NULL,
                    0, 0, 1, A_FACEID_ACCESS, 1);
    y += rows * rh + SDP(16);

    vq_set_head(sl, x, cw, y, "KHO BẢO MẬT");
    y += SDP(44);
    int vc = 0;
    int vst = vq_vault_status(0, &vc);
    const char *vsub;
    if(vst == VAULT_NONE)
        vsub = "nova-vault không có trên máy";
    else if(vst == VAULT_INIT)
        vsub = pin_set ? "Mã hoá tệp, ảnh, video bằng mật mã máy"
                       : "Cần đặt mật mã trước khi tạo kho";
    else if(vst == VAULT_LOCKED)
        vsub = "Đang khoá · nhập mật mã để mở";
    else
        vsub = "Đã mở · mở Files › Kho để xem";
    int vrows = vst == VAULT_INIT ? 1 : vst == VAULT_NONE ? 0 : vst == VAULT_LOCKED ? 2 : 3;
    if(vrows > 0) {
        vq_fill(sl, x, y, cw, vrows * rh, card, 255, SDP(18));
        int ry4 = y, vleft = vrows;
        if(vst == VAULT_INIT) {
            vleft--;
            vq_set_row(sl, x, ry4, cw, rh, "lock", 0x1A73E8, "Tạo kho bảo mật",
                       vsub, NULL, 0, 0, 1, A_VAULT_CREATE, vleft == 0);
        } else {
            vleft--;
            ry4 = vq_set_row(sl, x, ry4, cw, rh, "lock", 0x1A73E8,
                             vst == VAULT_LOCKED ? "Khoá kho bảo mật" : "Khoá kho bảo mật",
                             vst == VAULT_LOCKED ? "Đang khoá · mở lại bằng mật mã"
                                                 : "Khoá ngay; mở lại bằng mật mã",
                             vst == VAULT_LOCKED ? "Đang khoá" : NULL,
                             0, 0, 1, A_VAULT_LOCK, vleft == 0);
            vleft--;
            vq_set_row(sl, x, ry4, cw, rh, "delete", 0xC62828, "Dỡ kho bảo mật",
                       vc > 0 ? "Xuất hết mục trong kho ra Files trước khi dỡ"
                              : "Xoá khoá và khoá trống",
                       NULL, 0, 0, 0, A_VAULT_DESTROY, vleft == 0);
        }
        y += vrows * rh + SDP(12);
    }

    const char *n1 = pin_set
        ? "Face ID và vân tay xác thực khi mở khóa và mở ứng dụng được bảo vệ."
        : "Hãy đặt mật mã 4 chữ số trước khi dùng Face ID hoặc vân tay.";
    const char *n2 = pin_set
        ? "Nếu không nhận diện được, hãy nhập mật mã."
        : "Mật mã là phương án dự phòng khi sinh trắc học không xác thực được.";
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

    vq_set_head(sl, x, cw, y, "FACE ID & VÂN TAY");
    y += SDP(44);
    vq_fill(sl, x, y, cw, 3 * rh, card, 255, SDP(18));
    int ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "lock", 0x1A73E8,
                    "Mở khóa điện thoại",
                    "Mở khóa màn hình khóa bằng Face ID", NULL,
                    1, vq_faceid_face_enrolled() && fid_unlock_flag(), 0,
                    A_FACEID_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "fingerprint", 0x1A73E8,
                    "Mở khóa bằng vân tay",
                    "Chạm cảm biến để mở khóa màn hình khóa", NULL,
                    1, vq_fingerprint_enrolled() && fid_finger_unlock_flag(), 0,
                    A_FP_UNLOCK, 0);
    ry = vq_set_row(sl, x, ry, cw, rh, "keyboard", 0x2A8FA8,
                    "Tự động điền mật khẩu",
                    "Xác thực Face ID/vân tay khi điền mật khẩu đã lưu", NULL,
                    1, enrolled && fid_autofill_flag(), 0,
                    A_FACEID_AUTOFILL, 1);
    y += 3 * rh + SDP(12);

    vq_set_head(sl, x, cw, y, "BẢO VỆ ỨNG DỤNG");
    y += SDP(44);
    vq_fill(sl, x, y, cw, 5 * rh, card, 255, SDP(18));
    ry = y;
    ry = vq_set_row(sl, x, ry, cw, rh, "security", 0x1E8E3E,
                    "Yêu cầu sinh trắc học khi mở ứng dụng",
                    "Face ID hoặc vân tay cho ứng dụng bên dưới", NULL,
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
                    "Ứng dụng dùng Face ID / vân tay",
                    "Chọn ứng dụng cần bảo vệ", acount,
                    0, 0, 1, A_FACEID_APPS, 0);
    int shield_ok = enrolled && vq_lock_pin_set();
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
    y += 5 * rh + SDP(16);

    vqe_node_t *note0 = vq_lab(sl,
        "Lá chắn bảo mật phủ kín màn hình sau thời gian chờ.",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note0, x + SDP(8), y, cw - SDP(16), SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *note1 = vq_lab(sl,
        "Camera hoặc cảm biến vân tay xác thực để mở; không khớp thì dùng mật mã.",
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
    int is_fp = en_mode == FE_FINGER;
    const char *title = is_fp ? "Thêm vân tay"
                       : en_mode == FE_ALT ? "Diện mạo thay thế"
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
    vq_icon(root, shell_icon_cp(is_fp ? "fingerprint" : "face"),
            cx + (cs - SDP(48)) / 2, cy + (cs - SDP(48)) / 2, SDP(48), P->accent);

    const char *l1 = is_fp ? "Đặt ngón tay lên cảm biến"
                   : en_mode == FE_ALT ? "Thiết lập diện mạo thay thế"
                                        : "Đưa khuôn mặt vào khung";
    fid_text_center(root, x + SDP(16), y + SDP(146), cw - SDP(32),
                    SDP(17), P->ink, l1);
    const char *stage = is_fp
        ? (en_stage ? "Đang ghi nhận · giữ rồi nhấc ngón tay"
                    : "Chạm, giữ ~1 giây rồi nhấc")
        : en_stage == 0
          ? (en_mode == FE_ALT ? "Vòng 1/2 · Diện mạo mới"
                               : "Vòng 1/2 · Nhìn thẳng")
          : (en_mode == FE_ALT ? "Vòng 2/2 · Xác nhận diện mạo"
                               : "Vòng 2/2 · Nghiêng đầu nhẹ");
    fid_text_center(root, x + SDP(16), y + SDP(182), cw - SDP(32),
                    SDP(13), P->ink2, stage);
    const char *hint = is_fp
        ? (en_fp_bad ? "Lần chạm chưa tốt - giữ yên ngón tay rồi chạm lại"
                     : "Máy rung mỗi lần ghi nhận · lặp lại tới khi xong")
        : (en_mode == FE_ALT ? "Giữ khuôn mặt trong khung để ghi nhận"
                             : "Giữ khuôn mặt trong khung, không che camera");
    fid_text_center(root, x + SDP(16), y + SDP(210), cw - SDP(32),
                    SDP(12), en_fp_bad ? P->danger : P->ink3, hint);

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
    char ptxt[48];
    if(is_fp && en_fp_total > 0)
        snprintf(ptxt, sizeof(ptxt), "%s",
                 en_fp_remaining > 0 ? "" : "Hoàn tất");
    else
        snprintf(ptxt, sizeof(ptxt), "%d%%", pct);
    if(is_fp && en_fp_total > 0 && en_fp_remaining > 0)
        snprintf(ptxt, sizeof(ptxt), "Còn %d lần chạm", en_fp_remaining);
    else if(is_fp && en_fp_total <= 0)
        snprintf(ptxt, sizeof(ptxt), "Chờ chạm cảm biến");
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
                    is_fp ? "Cảm biến FPC1020 · template lưu trong TrustZone"
                    : en_real ? "Camera thật · quét khuôn mặt + kiểm tra chuyển động"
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

    const char *sub = pin_stage == PS_VERIFY
        ? "Xác nhận mật mã để tiếp tục"
        : pin_stage == PS_CONFIRM
          ? "Nhập lại 4 chữ số vừa chọn"
          : (pin_after == PA_CHANGE_PIN ? "Chọn mã 4 chữ số dùng để mở khóa"
                                        : "Tạo mã 4 chữ số để khóa máy");
    int ty = landscape ? SH() * 16 / 100 : SDP(145);
    fid_text_center(root, 0, ty, cw, SDP(14), C(0x6E6E6E), sub);
    if(pin_bad_msg) {
        const char *err = pin_bad_msg == 2 ? "Mật mã mới không khớp - nhập lại"
                                           : "Sai mật mã - thử lại";
        fid_text_center(root, 0, ty + SDP(30), cw, SDP(12),
                        C(0xD9433E), err);
    }
    int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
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

    if(gate_fallback) {
        fid_light_header(root, "Mật mã");
        int mw = SDP(92), mh = SDP(30);
        int mx = SW() - SDP(16) - mw, my = SDP(44);
        vq_fill(root, mx, my, mw, mh, C(0x2E9B4B), 255, mh / 2);
        fid_text_center(root, mx, my + (mh - SDP(12)) / 2, mw, SDP(12),
                        C(0xFFFFFF), "Sinh trắc");
        char line[160];
        snprintf(line, sizeof(line), "Nhập mật mã để mở %s", a->name);
        int text_y = landscape ? SH() * 16 / 100 : SDP(145);
        fid_text_center(root, 0, text_y, cw, SDP(14), C(0x6E6E6E), line);
        if(gate_pin_bad)
            fid_text_center(root, 0, text_y + SDP(30), cw, SDP(12),
                            C(0xD9433E), "Sai mật mã - thử lại");
        int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
        vq_pinpad_dots(root, cx, dots_y, gate_pin_len, gate_pin_bad != 0);
        vq_pinpad_draw(root);
        vq_toast(root);
        return;
    }
    int g_face = scan_face_on(0), g_finger = scan_finger_on(0);
    int g_wait_finger = g_finger && !(g_face && fid_job.active &&
                                      fid_job.mode == FJ_GATE);
    fid_header(root, fid_bio_title(g_face, g_finger));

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
    vq_icon(root, shell_icon_cp(g_finger && !g_face ? "fingerprint" : "face"),
            scx + (cs - SDP(44)) / 2, scy + (cs - SDP(44)) / 2, SDP(44), P->accent);

    char line[160];
    snprintf(line, sizeof(line), "Xác thực để mở %s", a->name);
    fid_text_center(root, cardx + SDP(16), y + SDP(136), cardw - SDP(32),
                    SDP(16), P->ink, line);
    const char *gmsg = gate_unavail
        ? "Sinh trắc học không sẵn sàng - dùng mật mã"
        : gate_failed ? "Không khớp - chạm để thử lại"
                      : g_wait_finger ? "Chạm ngón tay lên cảm biến..."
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
                    SDP(12), P->ink3,
                    g_finger ? "Chạm cảm biến hoặc chạm màn hình để thử lại"
                             : "Chạm để quét lại");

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
                        C(0xFFFFFF), "Sinh trắc");
        int text_y = landscape ? SH() * 16 / 100 : SDP(145);
        fid_text_center(root, 0, text_y, cw, SDP(14), C(0x6E6E6E),
                        "Nhập mật mã để xem tiếp");
        if(shield_pin_bad)
            fid_text_center(root, 0, text_y + SDP(30), cw, SDP(12),
                            C(0xD9433E), "Sai mật mã - thử lại");
        int dots_y = landscape ? SH() * 38 / 100 : SDP(305);
        vq_pinpad_dots(root, cx, dots_y, shield_pin_len, shield_pin_bad != 0);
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
    int s_face = scan_face_on(0), s_finger = scan_finger_on(0);
    int s_wait_finger = s_finger && !(s_face && fid_job.active &&
                                      fid_job.mode == FJ_SHIELD);
    vq_icon(root, shell_icon_cp(s_finger && !s_face ? "fingerprint" : "face"),
            scx + (cs - SDP(44)) / 2, scy + (cs - SDP(44)) / 2, SDP(44), P->accent);

    fid_text_center(root, cardx + SDP(16), y + SDP(132), cardw - SDP(32),
                    SDP(17), P->ink, "Nội dung được bảo vệ");
    fid_text_center(root, cardx + SDP(16), y + SDP(164), cardw - SDP(32),
                    SDP(13), P->ink2, "Xác thực để xem tiếp");
    const char *msg = shield_unavail
        ? "Sinh trắc học không sẵn sàng - dùng mật mã"
        : shield_failed ? "Không khớp - chạm để thử lại"
                        : s_wait_finger ? "Chạm ngón tay lên cảm biến..."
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

    int l_face = scan_face_on(1), l_finger = scan_finger_on(1);
    int l_wait_finger = l_finger && !(l_face && fid_job.active &&
                                      fid_job.mode == FJ_LOCK);
    int tile = landscape ? SDP(38) : SDP(48);
    int ty = landscape ? SH() * 18 / 100 : SH() * 22 / 100;
    int tile_x = cx - tile / 2;
    vq_fill(root, tile_x, ty, tile, tile, C(0xDCEBFF), 255, tile / 2);
    int glyph = tile * 48 / 100;
    vq_icon(root, shell_icon_cp(l_finger && !l_face ? "fingerprint" : "face"),
            tile_x + (tile - glyph) / 2, ty + (tile - glyph) / 2, glyph,
            C(0x2563EB));

    int label_y = landscape ? SH() * 40 / 100 : SH() * 30 / 100;
    fid_text_center(root, 0, label_y, cw, SDP(landscape ? 14 : 17),
                    C(0x171717), fid_bio_title(l_face, l_finger));
    int status_y = landscape ? SH() * 46 / 100 : SH() * 34 / 100;
    const char *status = bad ? "Sai mật mã - thử lại"
                       : lock_unavail ? "Sinh trắc học không sẵn sàng - nhập mật mã"
                       : lock_failed ? "Không khớp - chạm để thử lại"
                       : lock_done ? (l_finger && !l_face ? "Đã nhận diện ngón tay"
                                                          : "Đã nhận diện khuôn mặt")
                       : l_wait_finger ? "Chạm ngón tay lên cảm biến..."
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
            if(fid_job.mode == FJ_ENROLL) fid_job_cancel();
            if(fp_job.mode == FJ_ENROLL) job_cancel(&fp_job);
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
    if(!vq_lock_pin_set()) {
        fid_pin_start(PS_NEW, PA_ENROLL_NEW);
        shell_toast("Đặt mật mã trước khi tạo Face ID");
        return;
    }
    if(vq_faceid_face_enrolled()) {
        fid_pin_start(PS_VERIFY, PA_RESET_FACE);
        return;
    }
    fid_enroll_begin(FE_CREATE);
}

/* Chạy một lệnh ngoài (nova-fingerprint/nova-vault) và đợi kết quả; `in` là
 * dữ liệu stdin (mật mã — chỉ đi qua pipe, không bao giờ qua argv/tệp). Timeout
 * để UI không bao giờ treo nếu tiến trình treo. */
static int fid_run_sync(char *const argv[], const char *in, int timeout_ms)
{
    int fd[2];

    if(pipe(fd) < 0)
        return -1;
    pid_t pid = fork();
    if(pid == 0) {
        dup2(fd[0], 0);
        close(fd[0]);
        close(fd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if(dn >= 0) {
            dup2(dn, 1);
            dup2(dn, 2);
            if(dn > 2) close(dn);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    close(fd[0]);
    if(in && *in)
        (void)!write(fd[1], in, strlen(in));
    close(fd[1]);
    if(pid < 0) return -1;
    int64_t deadline = fid_now() + timeout_ms;
    int st = 0;
    for(;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if(r == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : -2;
        if(r < 0 && errno != EINTR) return -1;
        if(fid_now() > deadline) {
            kill(pid, SIGKILL);
            while(waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
            return -2;
        }
        usleep(10000);
    }
}

static void fid_remove_finger(void)
{
    char *argv[4];
    argv[0] = (char *)fid_finger_bin();
    argv[1] = (char *)"remove";
    argv[2] = (char *)"all";
    argv[3] = NULL;
    int rc = fid_run_sync(argv, NULL, 4000);
    if(rc != 0 && vq_fingerprint_enrolled()) {
        shell_toast("Không gỡ được vân tay (%d)", rc);
        shell_dirty = 1;
        return;
    }
    fid_write_int("fingerprint_count", 0);
    fid_session_clear();
    shell_toast("Đã gỡ vân tay");
    shell_vibrate(15);
    vq_settings_sub = 20;
    shell_dirty = 1;
}

void vq_fingerprint_action_enroll(void)
{
    if(!vq_lock_pin_set()) {
        pin_change_was_set = 0;
        fid_pin_start(PS_NEW, PA_ENROLL_NEW_FINGER);
        shell_toast("Đặt mật mã trước khi thêm vân tay");
        return;
    }
    if(vq_fingerprint_enrolled()) {
        /* Thêm ngón thứ hai: xác minh mật mã như khi đặt lại Face ID. */
        fid_pin_start(PS_VERIFY, PA_ENROLL_FINGER);
        return;
    }
    fid_enroll_begin(FE_FINGER);
}

void vq_fingerprint_action_remove(void)
{
    if(!vq_fingerprint_enrolled()) {
        shell_toast("Chưa có vân tay để gỡ");
        shell_dirty = 1;
        return;
    }
    if(!vq_lock_pin_set()) {
        fid_remove_finger();
        return;
    }
    fid_pin_start(PS_VERIFY, PA_REMOVE_FINGER);
}

void vq_fingerprint_action_toggle_unlock(void)
{
    if(!vq_fingerprint_enrolled()) {
        shell_toast("Hãy thêm vân tay trước");
        shell_dirty = 1;
        return;
    }
    int cur = fid_finger_unlock_flag();
    fid_write_int("fingerprint_unlock", cur ? 0 : 1);
    shell_toast("Mở khóa bằng vân tay: %s", cur ? "Tắt" : "Bật");
    shell_dirty = 1;
}

/* ---------- Kho bảo mật (nova-vault) ----------
 * Tệp mã hoá ChaCha20-Poly1305, khoá chính bọc bằng PBKDF2 từ mật mã máy.
 * Sau khi khởi động kho đang khoá: shell chạy `nova-vault unlock` trong nền ngay
 * khi người dùng nhập đúng PIN (màn hình khóa, cổng ứng dụng, lá chắn, Cài đặt);
 * đổi mật mã thì `changepin` bọc lại; gỡ mật mã bị chặn khi kho còn mục. */

static const char *fid_vault_bin(void)
{
    const char *b = getenv("NOVA_VAULT_BIN");
    return (b && *b) ? b : "/usr/bin/nova-vault";
}

/* `nova-vault status`: "INIT n=%u" (4) | "LOCKED n=%u" (3) | "UNLOCKED n=%u" (0). */
int vq_vault_status(int force, int *count)
{
    static int valid, st, cnt;
    static int64_t cached_at;
    int64_t now = fid_now();
    if(force || !valid || now < cached_at || now - cached_at > 4000) {
        valid = 1;
        cached_at = now;
        st = VAULT_NONE;
        cnt = 0;
        char cmd[640];
        snprintf(cmd, sizeof(cmd), "%s status 2>/dev/null", fid_vault_bin());
        FILE *p = popen(cmd, "r");
        if(p) {
            char line[160];
            int n = -1;
            if(fgets(line, sizeof(line), p)) {
                if(!strncmp(line, "UNLOCKED", 8))
                    st = VAULT_OPEN;
                else if(!strncmp(line, "LOCKED", 6))
                    st = VAULT_LOCKED;
                else if(!strncmp(line, "INIT", 4))
                    st = VAULT_INIT;
                if(sscanf(line, "%*s n=%d", &n) == 1 && n >= 0)
                    cnt = n;
            }
            pclose(p);
        }
    }
    if(count)
        *count = cnt;
    return st;
}

/* Chạy nền, không chờ (mở khoá/bọc lại khoá): fork hai lần để không để lại
 * zombie cho waitpid của shell. Mật mã chỉ đi qua pipe. */
static void fid_spawn_detached(char *const argv[], const char *in)
{
    int fd[2];

    if(pipe(fd) < 0)
        return;
    pid_t a = fork();
    if(a == 0) {
        setsid();
        pid_t b = fork();
        if(b == 0) {
            dup2(fd[0], 0);
            close(fd[0]);
            close(fd[1]);
            int dn = open("/dev/null", O_WRONLY);
            if(dn >= 0) {
                dup2(dn, 1);
                dup2(dn, 2);
                if(dn > 2) close(dn);
            }
            execv(argv[0], argv);
            _exit(127);
        }
        close(fd[0]);
        if(in && *in)
            (void)!write(fd[1], in, strlen(in));
        close(fd[1]);
        _exit(0);
    }
    close(fd[0]);
    close(fd[1]);
    if(a > 0) {
        int st;
        while(waitpid(a, &st, 0) < 0 && errno == EINTR) { }
    }
}

void vq_pin_ok_hook(const char *pin)
{
    if(!pin || !*pin || vq_vault_status(0, NULL) != VAULT_LOCKED)
        return;
    char in[24];
    snprintf(in, sizeof(in), "%s\n", pin);
    char *argv[3] = { (char *)fid_vault_bin(), (char *)"unlock", NULL };
    fid_spawn_detached(argv, in);
}

/* Máy khoá màn hình (hoặc ngủ) → khoá lại kho bảo mật: khoá giải mã master
 * chỉ nên sống trong phiên đã mở khoá; lần mở sau cần mật mã (hoặc vân tay
 * chỉ là cổng phụ — khoá thật vẫn là mật mã bao bọc master key). */
void vq_vault_lock_on_lock(void)
{
    int c;
    if(vq_vault_status(0, &c) != VAULT_OPEN)
        return;
    char *argv[3] = { (char *)fid_vault_bin(), (char *)"lock", NULL };
    fid_spawn_detached(argv, NULL);
    vq_vault_status(1, NULL);
}

static void fid_vault_rewrap(const char *old, const char *nw)
{
    int c;
    if(!old || !*old || !nw || !*nw || vq_vault_status(0, &c) == VAULT_NONE)
        return; /* không có nova-vault / chưa tạo kho: không có gì để bọc lại */
    char in[40];
    snprintf(in, sizeof(in), "%s\n%s\n", old, nw);
    char *argv[3] = { (char *)fid_vault_bin(), (char *)"changepin", NULL };
    fid_spawn_detached(argv, in);
}

static void fid_vault_create(const char *pin)
{
    char in[24];
    snprintf(in, sizeof(in), "%s\n", pin);
    char *argv[3] = { (char *)fid_vault_bin(), (char *)"init", NULL };
    int rc = fid_run_sync(argv, in, VAULT_SYNC_TMO_MS);
    vq_vault_status(1, NULL);
    if(rc == 0)
        shell_toast("Đã tạo kho bảo mật");
    else
        shell_toast("Không tạo được kho bảo mật (%d)", rc);
    shell_vibrate(rc == 0 ? 12 : 15);
    vq_settings_sub = 20;
    shell_dirty = 1;
}

static void fid_vault_destroy(void)
{
    char *argv[3] = { (char *)fid_vault_bin(), (char *)"destroy", NULL };
    int rc = fid_run_sync(argv, NULL, VAULT_SYNC_TMO_MS);
    vq_vault_status(1, NULL);
    if(rc == 0)
        shell_toast("Đã dỡ kho bảo mật");
    else
        shell_toast("Không dỡ được kho bảo mật (%d)", rc);
    vq_settings_sub = 20;
    shell_dirty = 1;
}

void vq_vault_action_create(void)
{
    int c;
    int st = vq_vault_status(1, &c);
    if(st == VAULT_NONE) {
        shell_toast("nova-vault không có trên máy");
        shell_dirty = 1;
        return;
    }
    if(st != VAULT_INIT) {
        shell_toast("Kho bảo mật đã được tạo");
        shell_dirty = 1;
        return;
    }
    if(!vq_lock_pin_set()) {
        shell_toast("Đặt mật mã trước khi tạo kho bảo mật");
        shell_dirty = 1;
        return;
    }
    fid_pin_start(PS_VERIFY, PA_VAULT_CREATE);
}

void vq_vault_action_lock(void)
{
    int c;
    int st = vq_vault_status(1, &c);
    if(st == VAULT_NONE) {
        shell_toast("nova-vault không có trên máy");
    } else if(st == VAULT_INIT) {
        shell_toast("Chưa có kho bảo mật");
    } else if(st == VAULT_LOCKED) {
        shell_toast("Kho bảo mật đang khoá");
    } else {
        char *argv[3] = { (char *)fid_vault_bin(), (char *)"lock", NULL };
        int rc = fid_run_sync(argv, NULL, VAULT_SYNC_TMO_MS);
        vq_vault_status(1, NULL);
        if(rc == 0)
            shell_toast("Đã khoá kho bảo mật");
        else
            shell_toast("Không khoá được kho (%d)", rc);
        shell_vibrate(12);
    }
    shell_dirty = 1;
}

void vq_vault_action_destroy(void)
{
    int c;
    int st = vq_vault_status(1, &c);
    if(st == VAULT_NONE) {
        shell_toast("nova-vault không có trên máy");
    } else if(st == VAULT_INIT) {
        shell_toast("Chưa có kho bảo mật");
    } else if(st == VAULT_LOCKED) {
        shell_toast("Mở khoá trước khi dỡ kho bảo mật");
    } else if(c > 0) {
        shell_toast("Kho còn %d mục - xuất hết ra Files trước khi dỡ", c);
    } else if(!vq_lock_pin_set()) {
        fid_vault_destroy();
        return;
    } else {
        fid_pin_start(PS_VERIFY, PA_VAULT_DESTROY);
        return;
    }
    shell_dirty = 1;
}

void vq_faceid_action_alt(void)
{
    if(!vq_faceid_face_enrolled()) {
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

void vq_faceid_action_remove(void)
{
    if(!vq_faceid_face_enrolled()) {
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
    if(vq_faceid_enrolled() || vq_faceid_alt_set()) {
        shell_toast("Hãy gỡ Face ID/vân tay trước khi gỡ mật mã");
        shell_dirty = 1;
        return;
    }
    int vc = 0;
    int vst = vq_vault_status(0, &vc);
    if((vst == VAULT_OPEN || vst == VAULT_LOCKED) && vc > 0) {
        shell_toast("Kho bảo mật còn %d mục - xuất hết trước khi gỡ mật mã", vc);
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
    if(!vq_faceid_enrolled()) {
        shell_toast("Hãy tạo Face ID hoặc thêm vân tay trước");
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
    fid_toggle_flag("faceid_app_gate", "Khóa ứng dụng bằng sinh trắc học", 0);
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
    shell_toast("%s bảo vệ sinh trắc cho %s", on ? "Đã bật" : "Đã tắt",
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
    } else if(!strcmp(what, "fingerprint-enroll")) {
        fid_write_int("fingerprint_count", 1);
        en_mode = FE_FINGER;
        en_real = 1;
        en_fp_preview = 1;
        en_progress = 60;
        en_stage = 1;
        en_fp_total = 10;
        en_fp_remaining = 4;
        en_fp_bad = 0;
        vq_settings_sub = 23;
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
    vq_faceid_action_remove_pin();
    FCHK(pin_stage == PS_NONE && vq_lock_pin_set());  /* blocked first */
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

    vq_faceid_action_remove_pin();
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
         pin_after == PA_REMOVE_PIN);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(!vq_lock_pin_set());

    /* ---- fingerprint provider (mock nova-fingerprint; không có Face ID) ---- */
    char fscript[520], ffail[520], ftime[520];
    snprintf(fscript, sizeof(fscript), "%s/mock-fingerprint.sh", rtmp);
    snprintf(ffail, sizeof(ffail), "%s/fpfail", rtmp);
    snprintf(ftime, sizeof(ftime), "%s/fptimeout", rtmp);
    FILE *ff = fopen(fscript, "w");
    if(ff) {
        fputs("#!/bin/sh\n"
              "dir=\"$NOVA_FACEID_DIR\"\n"
              "cnt=0; [ -f \"$dir/fingerprint_count\" ] && cnt=$(cat \"$dir/fingerprint_count\")\n"
              "cmd=\"$1\"; shift\n"
              "case \"$cmd\" in\n"
              "  status) echo \"READY enrolled=$cnt\"; exit 0;;\n"
              "  enroll)\n"
              "    prog=\"\"\n"
              "    while [ $# -gt 0 ]; do\n"
              "      if [ \"$1\" = \"--progress\" ]; then prog=\"$2\"; shift 2; else shift; fi\n"
              "    done\n"
              "    [ -f \"$NOVA_FP_FAIL\" ] && exit 1\n"
              "    echo \"10 6\" > \"$prog\"; sleep 0.03\n"
              "    echo \"4 6\" > \"$prog\"; sleep 0.03\n"
              "    echo \"0 0\" > \"$prog\"\n"
              "    echo $((cnt + 1)) > \"$dir/fingerprint_count\"\n"
              "    echo \"OK 1\"; exit 0;;\n"
              "  verify)\n"
              "    [ -f \"$NOVA_FP_TIMEOUT\" ] && exit 3\n"
              "    [ -f \"$NOVA_FP_FAIL\" ] && exit 1\n"
              "    exit 0;;\n"
              "  remove) echo 0 > \"$dir/fingerprint_count\"; exit 0;;\n"
              "esac\n"
              "exit 2\n", ff);
        fclose(ff);
        chmod(fscript, 0755);
    } else fails++;
    setenv("NOVA_FINGERPRINT_BIN", fscript, 1);
    setenv("NOVA_FP_FAIL", ffail, 1);
    setenv("NOVA_FP_TIMEOUT", ftime, 1);
    fid_write_int("fingerprint_count", 0);
    vq_pin_set_new("1234");
    FCHK(!vq_faceid_enrolled() && !vq_faceid_lock_active());
    vq_fingerprint_action_toggle_unlock();     /* từ chối khi chưa có vân tay */
    FCHK(fid_finger_unlock_flag());
    vq_fingerprint_action_enroll();            /* đã có PIN → thêm thẳng */
    FCHK(vq_settings_sub == 23 && en_mode == FE_FINGER);
    FCHK(en_progress == 0 && en_fp_total == 0);
    for(int i = 0; i < 800 && en_mode; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(en_mode == FE_NONE && vq_settings_sub == 20);
    FCHK(vq_fingerprint_enrolled() && vq_fingerprint_count() == 1);
    FCHK(vq_faceid_enrolled() && !vq_faceid_real_enrolled());
    FCHK(vq_faceid_lock_active());
    vq_fingerprint_action_enroll();            /* ngón thứ hai: phải qua PIN */
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
         pin_after == PA_ENROLL_FINGER);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(vq_settings_sub == 23 && en_mode == FE_FINGER);
    for(int i = 0; i < 800 && en_mode; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(vq_fingerprint_count() == 2);
    vq_fingerprint_action_toggle_unlock();
    FCHK(!fid_finger_unlock_flag() && !vq_faceid_lock_active());
    vq_fingerprint_action_toggle_unlock();
    FCHK(vq_faceid_lock_active());

    /* Cổng ứng dụng chỉ với vân tay: sai → thử lại → khớp. */
    FILE *tf;
    int ai3 = app_find("files");
    if(ai3 < 0 && napps > 0) ai3 = 0;
    if(ai3 >= 0) {
        gate_bypass_app = -1;                   /* bỏ bypass một lần còn sót */
        while(fid_app_has(apps[ai3].id)) vq_faceid_app_action(ai3);
        vq_faceid_app_action(ai3);
        FCHK(fid_app_has(apps[ai3].id) && vq_faceid_launch_blocked(ai3));
        tf = fopen(ffail, "w");
        if(tf) fclose(tf);
        vq_faceid_gate_open(ai3);
        for(int i = 0; i < 800 && vq_faceid_gate_active() && !gate_failed; i++) {
            vq_faceid_tick(fid_now());
            usleep(5000);
        }
        FCHK(gate_failed && vq_faceid_gate_active());
        FCHK(remove(ffail) == 0);
        vq_faceid_gate_tap(SW() / 2, SH() / 2); /* chạm vùng quét = thử lại */
        FCHK(!gate_failed);
        for(int i = 0; i < 800 && vq_faceid_gate_active(); i++) {
            vq_faceid_tick(fid_now());
            usleep(5000);
        }
        FCHK(!vq_faceid_gate_active() && pending_launch == ai3);
        pending_launch = -1;
        vq_faceid_app_action(ai3);
        FCHK(!fid_app_has(apps[ai3].id));
    }

    /* Màn hình khóa: hết giờ chờ ngón tay không tính là thất bại; sau đó khớp. */
    tf = fopen(ftime, "w");
    if(tf) fclose(tf);
    shell_screen = S_LOCK;
    lock_tracking = 0; lock_ready = 0; lock_done = 0;
    lock_failed = 0; lock_unavail = 0;
    for(int i = 0; i < 60; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(!lock_failed && !lock_unavail && !lock_done);
    FCHK(vq_faceid_take_unlock() == 0);
    FCHK(remove(ftime) == 0);
    int unlocked2 = 0;
    for(int i = 0; i < 800 && !unlocked2; i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
        unlocked2 = vq_faceid_take_unlock();
    }
    FCHK(unlocked2 == 1);
    shell_screen = S_HOME;
    vq_faceid_tick(fid_now());

    /* Lá chắn chỉ với vân tay. */
    fid_write_int("faceid_shield", 1);
    vq_shield_raise();
    FCHK(vq_shield_active());
    for(int i = 0; i < 800 && vq_shield_active(); i++) {
        vq_faceid_tick(fid_now());
        usleep(5000);
    }
    FCHK(!vq_shield_active());
    fid_write_int("faceid_shield", 0);

    /* ---- Kho bảo mật (mock nova-vault; mật mã qua stdin) ---- */
    char vscript[520], vlast[600];
    snprintf(vscript, sizeof(vscript), "%s/mock-vault.sh", rtmp);
    snprintf(vlast, sizeof(vlast), "%s/vault_lastpin", rtmp);
    FILE *vfile = fopen(vscript, "w");
    if(vfile) {
        fputs("#!/bin/sh\n"
              "d=\"$NOVA_FACEID_DIR\"\n"
              "state=INIT; [ -f \"$d/vault_state\" ] && state=$(cat \"$d/vault_state\")\n"
              "count=0; [ -f \"$d/vault_count\" ] && count=$(cat \"$d/vault_count\")\n"
              "case \"$1\" in\n"
              "  status) echo \"$state n=$count\"; [ \"$state\" = UNLOCKED ] && exit 0; [ \"$state\" = LOCKED ] && exit 3; exit 4;;\n"
              "  init) read pin; echo \"$pin\" > \"$d/vault_lastpin\"; echo UNLOCKED > \"$d/vault_state\"; exit 0;;\n"
              "  unlock) read pin; echo \"$pin\" > \"$d/vault_lastpin\"; [ \"$pin\" = \"$NOVA_VAULT_PIN\" ] || exit 1; echo UNLOCKED > \"$d/vault_state\"; exit 0;;\n"
              "  lock) echo LOCKED > \"$d/vault_state\"; exit 0;;\n"
              "  changepin) read old; read new; echo \"$old/$new\" > \"$d/vault_lastpin\"; exit 0;;\n"
              "  destroy) echo INIT > \"$d/vault_state\"; rm -f \"$d/vault_count\"; exit 0;;\n"
              "esac\n"
              "exit 2\n", vfile);
        fclose(vfile);
        chmod(vscript, 0755);
    } else fails++;
    setenv("NOVA_VAULT_BIN", vscript, 1);
    setenv("NOVA_VAULT_PIN", "1234", 1);
    {
        int c = -1;
        FCHK(vq_vault_status(1, &c) == VAULT_INIT && c == 0);
        vq_vault_action_lock();
        vq_vault_action_destroy();
        FCHK(vq_settings_sub == 20);      /* chưa tạo → từ chối, không rời màn hình */
        vq_vault_action_create();         /* cần mật mã */
        FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
             pin_after == PA_VAULT_CREATE);
        snprintf(pin_buf, sizeof(pin_buf), "1234");
        pin_len = 4;
        fid_pin_submit();
        FCHK(vq_settings_sub == 20);
        FCHK(vq_vault_status(1, &c) == VAULT_OPEN && c == 0);
        vq_vault_action_lock();
        FCHK(vq_vault_status(1, &c) == VAULT_LOCKED);
        vq_pin_ok_hook("1234");           /* như vừa nhập PIN đúng */
        int opened = 0;
        for(int i = 0; i < 400 && !opened; i++) {
            usleep(5000);
            opened = vq_vault_status(1, &c) == VAULT_OPEN;
        }
        FCHK(opened);
        /* còn mục → chặn dỡ kho và chặn gỡ mật mã */
        {
            char cpath[600];
            snprintf(cpath, sizeof(cpath), "%s/vault_count", rtmp);
            vfile = fopen(cpath, "w");
            if(vfile) {
                fputs("2\n", vfile);
                fclose(vfile);
            }
        }
        FCHK(vq_vault_status(1, &c) == VAULT_OPEN && c == 2);
        vq_vault_action_destroy();
        FCHK(vq_settings_sub == 20);
        vq_faceid_action_remove_pin();
        FCHK(vq_settings_sub == 20 && vq_lock_pin_set());
        /* đổi mật mã → bọc lại khoá kho trong nền */
        vq_faceid_action_change_pin();
        FCHK(pin_stage == PS_VERIFY && pin_after == PA_CHANGE_PIN);
        snprintf(pin_buf, sizeof(pin_buf), "1234");
        pin_len = 4;
        fid_pin_submit();
        FCHK(pin_stage == PS_NEW);
        snprintf(pin_buf, sizeof(pin_buf), "4321");
        pin_len = 4;
        fid_pin_submit();
        FCHK(pin_stage == PS_CONFIRM);
        snprintf(pin_buf, sizeof(pin_buf), "4321");
        pin_len = 4;
        fid_pin_submit();
        FCHK(vq_pin_check("4321"));
        char want[32];
        snprintf(want, sizeof(want), "1234/4321\n");
        int rewrapped = 0;
        for(int i = 0; i < 400 && !rewrapped; i++) {
            usleep(5000);
            vfile = fopen(vlast, "r");
            if(vfile) {
                char got[64] = { 0 };
                if(fgets(got, sizeof(got), vfile))
                    rewrapped = !strcmp(got, want);
                fclose(vfile);
            }
        }
        FCHK(rewrapped);
        /* khoá máy → khoá lại kho; mật mã mới mở lại được */
        setenv("NOVA_VAULT_PIN", "4321", 1);
        vq_vault_lock_on_lock();
        {
            int locked = 0;
            for(int i = 0; i < 400 && !locked; i++) {
                usleep(5000);
                locked = vq_vault_status(1, &c) == VAULT_LOCKED;
            }
            FCHK(locked);
        }
        vq_pin_ok_hook("4321");
        {
            int opened = 0;
            for(int i = 0; i < 400 && !opened; i++) {
                usleep(5000);
                opened = vq_vault_status(1, &c) == VAULT_OPEN;
            }
            FCHK(opened);
        }
        /* kho rỗng → dỡ được (cần mật mã mới) */
        {
            char cpath[600];
            snprintf(cpath, sizeof(cpath), "%s/vault_count", rtmp);
            vfile = fopen(cpath, "w");
            if(vfile) {
                fputs("0\n", vfile);
                fclose(vfile);
            }
        }
        vq_vault_status(1, &c);
        vq_vault_action_destroy();
        FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
             pin_after == PA_VAULT_DESTROY);
        snprintf(pin_buf, sizeof(pin_buf), "4321");
        pin_len = 4;
        fid_pin_submit();
        FCHK(vq_vault_status(1, &c) == VAULT_INIT);
        vq_pin_set_new("1234");           /* pha sau dùng lại 1234 */
        unsetenv("NOVA_VAULT_BIN");
        unsetenv("NOVA_VAULT_PIN");
    }

    /* Gỡ vân tay cần mật mã; gỡ xong không còn khóa bằng sinh trắc. */
    shell_screen = S_SETTINGS;
    vq_settings_sub = 20;
    pin_stage = PS_NONE;
    vq_faceid_action_remove_pin();
    FCHK(pin_stage == PS_NONE && vq_lock_pin_set()); /* còn vân tay → chặn */
    vq_fingerprint_action_remove();
    FCHK(vq_settings_sub == 25 && pin_stage == PS_VERIFY &&
         pin_after == PA_REMOVE_FINGER);
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(!vq_fingerprint_enrolled() && !vq_faceid_enrolled());
    FCHK(!vq_faceid_lock_active() && !vq_shield_armed());
    FCHK(vq_settings_sub == 20);
    vq_faceid_action_remove_pin();
    snprintf(pin_buf, sizeof(pin_buf), "1234");
    pin_len = 4;
    fid_pin_submit();
    FCHK(!vq_lock_pin_set());
    unsetenv("NOVA_FINGERPRINT_BIN");
    unsetenv("NOVA_FP_FAIL");
    unsetenv("NOVA_FP_TIMEOUT");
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
