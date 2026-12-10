/* qeaf-run: QEAF native ABI v6 runtime for NovaLinux (aarch64).
 *
 *   qeaf-run <app-dir>            run an extracted app directory
 *   qeaf-run <file.qeapp|.vqea>   unpack (busybox unzip) and run
 *   app.vqea-run                  self-extracting bundle (tar.gz footer)
 *
 * The canvas is 720x1560 RGB565, scaled 1.5x onto 1080x2340 XRGB8888 DRM.
 * QEAF_SNAPSHOT=/tmp/x.ppm dumps the first frame; QEAF_HEADLESS=1 skips DRM
 * (useful over SSH while the launcher owns the display master).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>
#include <sys/ioctl.h>

#include "nova-ui.h"
#include "qeaf_host.h"
#include "qen_loader.h"

#define QEAF_EXPORT_MAX 32

static volatile sig_atomic_t g_exit;

static void on_signal(int sig)
{
    (void)sig;
    g_exit = 1;
}

static int file_exists(const char *path)
{
    return access(path, R_OK) == 0;
}

static char *read_whole_text(const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || n > (1 << 20)) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (buf == NULL) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (len_out) *len_out = got;
    return buf;
}

/* Finds "key": "value" in a flat JSON manifest. The manifests written by the
 * VQEAF SDK keep entry/permissions/name on one line, so no JSON parser. */
static int json_string(const char *json, const char *key, char *out, size_t out_len)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return -1;
    p = strchr(p + strlen(pat), ':');
    if (p == NULL) return -1;
    p = strchr(p, '"');
    if (p == NULL) return -1;
    const char *q = strchr(p + 1, '"');
    if (q == NULL) return -1;
    size_t n = (size_t)(q - p - 1);
    if (n >= out_len) n = out_len - 1;
    memcpy(out, p + 1, n);
    out[n] = 0;
    return 0;
}

static int resolve_entry(const char *dir, char *out, size_t out_len)
{
    char manifest[600];
    snprintf(manifest, sizeof(manifest), "%s/manifest.json", dir);
    char entry[256] = "";
    size_t len = 0;
    char *json = read_whole_text(manifest, &len);
    if (json != NULL) {
        if (json_string(json, "entry", entry, sizeof(entry)) != 0)
            entry[0] = 0;
        free(json);
    }
    static const char *fallbacks[] = {
        "native/arm64/app.qen", "native/aarch64/app.qen", "native/arm64v8/app.qen", NULL };
    char path[700];
    if (entry[0] != 0) {
        snprintf(path, sizeof(path), "%s/%s", dir, entry);
        if (file_exists(path)) { snprintf(out, out_len, "%s", path); return 0; }
    }
    for (int i = 0; fallbacks[i]; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, fallbacks[i]);
        if (file_exists(path)) { snprintf(out, out_len, "%s", path); return 0; }
    }
    return -1;
}

/* ---------- package extraction (busybox unzip/tar) ---------- */

static int run_shell(const char *cmd)
{
    int rc = system(cmd);
    if (rc == -1) return -1;
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd64le(const uint8_t *p)
{
    return (uint64_t)rd32le(p) | ((uint64_t)rd32le(p + 4) << 32);
}

/* Footer appended by tools/qeaf-bundle: 8+8+8+4+4 bytes at end of file. */
static int has_bundle_footer(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0;
    if (fseek(f, -32, SEEK_END) != 0) { fclose(f); return 0; }
    uint8_t foot[32];
    size_t n = fread(foot, 1, sizeof(foot), f);
    fclose(f);
    return n == sizeof(foot) && memcmp(foot, "QEAFBNDL", 8) == 0;
}

static int extract_bundle(const char *path, char *dir, size_t dir_len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long size = ftell(f);
    if (size < 32) { fclose(f); return -1; }
    if (fseek(f, -32, SEEK_END) != 0) { fclose(f); return -1; }
    uint8_t foot[32];
    if (fread(foot, 1, sizeof(foot), f) != sizeof(foot) ||
        memcmp(foot, "QEAFBNDL", 8) != 0) {
        fclose(f);
        return -1;
    }
    uint64_t off = rd64le(foot + 8);
    uint64_t len = rd64le(foot + 16);
    if (off + len > (uint64_t)size) { fclose(f); return -1; }

    char base[256], tgz[300], cmd[700];
    snprintf(base, sizeof(base), "/tmp/qeaf-bundle.%d", (int)getpid());
    snprintf(tgz, sizeof(tgz), "%s/payload.tgz", base);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", base, base);
    if (run_shell(cmd) != 0) { fclose(f); return -1; }
    FILE *out = fopen(tgz, "wb");
    if (out == NULL) { fclose(f); return -1; }
    if (fseek(f, (long)off, SEEK_SET) != 0) { fclose(f); fclose(out); return -1; }
    uint8_t buf[65536];
    uint64_t left = len;
    while (left > 0) {
        size_t chunk = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
        size_t got = fread(buf, 1, chunk, f);
        if (got == 0) { fclose(f); fclose(out); return -1; }
        if (fwrite(buf, 1, got, out) != got) { fclose(f); fclose(out); return -1; }
        left -= got;
    }
    fclose(f);
    fclose(out);
    snprintf(cmd, sizeof(cmd), "tar -xzf '%s' -C '%s' 2>/dev/null", tgz, base);
    if (run_shell(cmd) != 0) return -1;
    snprintf(dir, dir_len, "%s", base);
    return 0;
}

/* Scans one directory level for a file ending in `suffix`. */
static int find_file(const char *dir, const char *suffix, char *out, size_t out_len)
{
    DIR *d = opendir(dir);
    if (d == NULL) return -1;
    struct dirent *de;
    size_t sl = strlen(suffix);
    int found = -1;
    while ((de = readdir(d)) != NULL) {
        size_t nl = strlen(de->d_name);
        if (nl <= sl || strcmp(de->d_name + nl - sl, suffix) != 0) continue;
        snprintf(out, out_len, "%s/%s", dir, de->d_name);
        found = 0;
        break;
    }
    closedir(d);
    return found;
}

/* Unpacks a .qeapp or .vqea container into /tmp and returns the app dir. */
static int extract_package(const char *path, char *dir, size_t dir_len)
{
    char base[256], cmd[1400], inner[700], unpack[300];
    snprintf(base, sizeof(base), "/tmp/qeaf-pkg.%d", (int)getpid());
    snprintf(unpack, sizeof(unpack), "%s/unpack", base);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", base, unpack);
    if (run_shell(cmd) != 0) return -1;
    snprintf(cmd, sizeof(cmd), "unzip -q -o '%s' -d '%s' 2>/dev/null", path, unpack);
    if (run_shell(cmd) != 0) return -1;

    char manifest[400];
    snprintf(manifest, sizeof(manifest), "%s/manifest.json", unpack);
    if (file_exists(manifest)) {
        snprintf(dir, dir_len, "%s", unpack);
        return 0;
    }
    /* .vqea: manifest.vqea.json points at payload/<arch>.qeapp */
    char payload_dir[350];
    snprintf(payload_dir, sizeof(payload_dir), "%s/payload", unpack);
    int found = find_file(payload_dir, ".qeapp", inner, sizeof(inner));
    if (found != 0)
        found = find_file(unpack, ".qeapp", inner, sizeof(inner));
    if (found != 0) return -1;

    char appdir[300];
    snprintf(appdir, sizeof(appdir), "%s/app", base);
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s' && unzip -q -o '%s' -d '%s' 2>/dev/null",
             appdir, inner, appdir);
    if (run_shell(cmd) != 0) return -1;
    snprintf(manifest, sizeof(manifest), "%s/manifest.json", appdir);
    if (!file_exists(manifest)) return -1;
    snprintf(dir, dir_len, "%s", appdir);
    return 0;
}

/* ---------- input ---------- */

#define MAX_DEV 8
static int g_fd[MAX_DEV];
static int g_ndev;
static int g_tx, g_ty;
static int g_touch_active;
static int g_sent_down;

typedef void (*input_cb_fn)(void *handle, const qeaf_input_event_t *event);

static void input_open(void)
{
    g_ndev = 0;
    for (int i = 0; i < 10 && g_ndev < MAX_DEV; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[128] = "";
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        fprintf(stderr, "qeaf-run: input %s (%s)\n", path, name);
        g_fd[g_ndev++] = fd;
    }
}

static void input_close(void)
{
    for (int i = 0; i < g_ndev; i++) close(g_fd[i]);
    g_ndev = 0;
}

static int to_canvas_x(int raw)
{
    static int maxx = 1080;
    int v = raw * QEAF_CANVAS_W / maxx;
    if (v < 0) v = 0;
    if (v >= QEAF_CANVAS_W) v = QEAF_CANVAS_W - 1;
    return v;
}

static int to_canvas_y(int raw)
{
    static int maxy = 2340;
    int v = raw * QEAF_CANVAS_H / maxy;
    if (v < 0) v = 0;
    if (v >= QEAF_CANVAS_H) v = QEAF_CANVAS_H - 1;
    return v;
}

/* ---------- lifecycle + event loop ---------- */

typedef void *(*create_fn)(const qeaf_app_api_v2 *api);
typedef int (*life_fn)(void *handle);
typedef void (*destroy_fn)(void *handle);

struct input_ctx {
    void *handle;
    input_cb_fn on_input;
    int dirty;
};

static void emit_event(struct input_ctx *ctx, uint32_t type, uint32_t code,
                       int x, int y, uint32_t pressed)
{
    if (ctx->on_input == NULL) return;
    qeaf_input_event_t ev;
    ev.type = type;
    ev.code = code;
    ev.x = x;
    ev.y = y;
    ev.pressed = pressed;
    ctx->on_input(ctx->handle, &ev);
    ctx->dirty = 1;
}

static void handle_events(struct input_ctx *ctx, int fd)
{
    struct input_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_TRACKING_ID)
                g_touch_active = ev.value != -1;
            else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X)
                g_tx = ev.value;
            else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y)
                g_ty = ev.value;
        } else if (ev.type == EV_KEY) {
            if (ev.code == BTN_TOUCH) {
                g_touch_active = ev.value != 0;
            } else if (ev.code == KEY_POWER && ev.value == 1) {
                fprintf(stderr, "qeaf-run: power key, exiting\n");
                g_exit = 1;
            } else {
                emit_event(ctx, QEAF_INPUT_KEY, (uint32_t)ev.code, 0, 0,
                           ev.value ? 1u : 0u);
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            if (g_touch_active && !g_sent_down) {
                emit_event(ctx, QEAF_INPUT_TOUCH, 0, to_canvas_x(g_tx),
                           to_canvas_y(g_ty), 1u);
                g_sent_down = 1;
            } else if (!g_touch_active && g_sent_down) {
                emit_event(ctx, QEAF_INPUT_TOUCH, 0, to_canvas_x(g_tx),
                           to_canvas_y(g_ty), 0u);
                g_sent_down = 0;
            }
        }
    }
}

static int run_app(const char *dir)
{
    char entry[700];
    if (resolve_entry(dir, entry, sizeof(entry)) != 0) {
        fprintf(stderr, "qeaf-run: %s has no arm64 module entry\n", dir);
        return 3;
    }
    uint32_t granted = qeaf_host_permissions(dir);
    qeaf_host_init(dir, granted);
    fprintf(stderr, "qeaf-run: dir=%s perms=0x%x entry=%s\n", dir, granted, entry);

    qen_module_t mod;
    char err[160];
    if (qen_load(entry, &mod, err, sizeof(err)) != 0) {
        fprintf(stderr, "qeaf-run: load failed: %s\n", err);
        return 3;
    }
    fprintf(stderr, "qeaf-run: abi=%u code=%zu exports=%d\n",
            mod.abi_version, mod.code_size, mod.export_count);

    create_fn create = (create_fn)qen_export(&mod, "create");
    life_fn start = (life_fn)qen_export(&mod, "start");
    life_fn stop = (life_fn)qen_export(&mod, "stop");
    destroy_fn destroy = (destroy_fn)qen_export(&mod, "destroy");
    input_cb_fn on_input = (input_cb_fn)qen_export(&mod, "on_input");
    if (create == NULL || start == NULL || destroy == NULL) {
        fprintf(stderr, "qeaf-run: module misses create/start/destroy\n");
        qen_unload(&mod);
        return 3;
    }

    int headless = getenv("QEAF_HEADLESS") != NULL;
    if (!headless && nv_ui_init() != 0) {
        fprintf(stderr, "qeaf-run: no DRM/fbdev display (set QEAF_HEADLESS=1)\n");
        qen_unload(&mod);
        return 4;
    }

    const qeaf_app_api_v6 *api = qeaf_host_api();
    void *handle = create((const qeaf_app_api_v2 *)api);
    if (handle == NULL) {
        fprintf(stderr, "qeaf-run: create() returned NULL\n");
        if (!headless) nv_ui_release();
        qen_unload(&mod);
        return 5;
    }
    int started = start(handle);
    fprintf(stderr, "qeaf-run: start() = %d\n", started);
    qeaf_host_present();

    const char *snap = getenv("QEAF_SNAPSHOT");
    if (snap != NULL && snap[0] != 0) {
        if (qeaf_host_snapshot(snap) == 0)
            fprintf(stderr, "qeaf-run: snapshot %s\n", snap);
        else
            fprintf(stderr, "qeaf-run: snapshot failed: %s\n", strerror(errno));
    }

    if (headless) {
        usleep(200 * 1000);
    } else {
        struct input_ctx ctx = { handle, on_input, 0 };
        input_open();
        while (!g_exit) {
            fd_set rf;
            FD_ZERO(&rf);
            int maxfd = -1;
            for (int i = 0; i < g_ndev; i++) {
                FD_SET(g_fd[i], &rf);
                if (g_fd[i] > maxfd) maxfd = g_fd[i];
            }
            struct timeval tv = { 0, 250 * 1000 };
            int rc = maxfd >= 0 ? select(maxfd + 1, &rf, NULL, NULL, &tv) : 0;
            if (rc > 0) {
                for (int i = 0; i < g_ndev; i++)
                    if (FD_ISSET(g_fd[i], &rf)) handle_events(&ctx, g_fd[i]);
                if (ctx.dirty) qeaf_host_present();
            }
        }
        input_close();
    }

    if (stop != NULL) stop(handle);
    destroy(handle);
    qen_unload(&mod);
    if (!headless) nv_ui_release();
    fprintf(stderr, "qeaf-run: exit\n");
    return 0;
}

int main(int argc, char **argv)
{
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGQUIT, on_signal);

    char dir[640];
    const char *arg = argc > 1 ? argv[1] : NULL;
    if (arg == NULL) {
        if (has_bundle_footer(argv[0]) && extract_bundle(argv[0], dir, sizeof(dir)) == 0)
            return run_app(dir);
        return run_app(".");
    }
    struct stat st;
    if (stat(arg, &st) == 0 && S_ISDIR(st.st_mode))
        return run_app(arg);
    if (has_bundle_footer(arg)) {
        if (extract_bundle(arg, dir, sizeof(dir)) == 0)
            return run_app(dir);
        fprintf(stderr, "qeaf-run: bad bundle footer in %s\n", arg);
        return 2;
    }
    if (extract_package(arg, dir, sizeof(dir)) == 0)
        return run_app(dir);
    fprintf(stderr, "qeaf-run: cannot run %s\n", arg);
    return 2;
}

