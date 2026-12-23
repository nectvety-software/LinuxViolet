/* QEAF native ABI v2-v11 host: canvas drawing, frozen v6-v11 function
 * tables, app-private storage, shared OS services, host-brokered sockets,
 * system overlay and the OS audio service (nova-audiod, PCM streams). */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#define QEAF_PRESENT_NEON 1
#else
#define QEAF_PRESENT_NEON 0
#endif

#include "nova-clipboard.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-ui.h"
#include "nova-status.h"
#include "nova-home-indicator.h"
#include "qeaf_host.h"
#include "qeaf_gpu_ipc.h"
#include "qeaf_perf.h"
#include "font8x8.h"

#if defined(QEAF_HAVE_VULKAN)
#include <dlfcn.h>
#include <vulkan/vulkan.h>
#endif

static uint16_t g_canvas[720 * 1560];
static int g_canvas_w = 720;
static int g_canvas_h = 1560;
static int g_fullscreen;
static uint32_t g_granted;
static char g_dir[512];
static char g_data_dir[600];
static int g_dirty;
static int g_has_frame;
static int g_ime_ui;
static int g_ime_open;
static int g_ime_done;
static int g_ime_cancelled;
static int g_ime_kind;
static unsigned g_ime_id;
static char g_ime_buf[256];
static int g_ime_len;
static int g_kb_page, g_kb_shift, g_kb_vi;
static int g_kb_clip_open, g_kb_clip_offset;
static struct kb_telex g_kb_tl;
static int g_kb_voice_last = -1;
static char g_kb_voice_msg[160];

/* QEAF_PERF=1: present breakdown (all in microseconds). */
static struct qeaf_pm pm_host[] = {
    { "present", {0}, 0, 0 },
    { "clear", {0}, 0, 0 },
    { "scale", {0}, 0, 0 },
    { "status", {0}, 0, 0 },
};
static uint64_t pm_host_last_ms;

static void net_reset_all(void);

/* ---------- raw canvas primitives (RGB565) ---------- */

static void cfill(int x, int y, int w, int h, uint16_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x >= g_canvas_w || y >= g_canvas_h) return;
    if (x + w > g_canvas_w) w = g_canvas_w - x;
    if (y + h > g_canvas_h) h = g_canvas_h - y;
    if (w <= 0 || h <= 0) return;
    g_dirty = 1;
    g_has_frame = 1;
    for (int j = 0; j < h; j++) {
        uint16_t *row = g_canvas + (size_t)(y + j) * g_canvas_w + x;
        for (int i = 0; i < w; i++) row[i] = color;
    }
}

static void crounded(int x, int y, int w, int h, int radius, uint16_t color)
{
    if (w <= 0 || h <= 0) return;
    if (radius <= 0) { cfill(x, y, w, h, color); return; }
    for (int py = y; py < y + h; py++) {
        int left = 0, right = 0;
        if (qeaf_rounded_rect_row(x, y, w, h, radius, py, &left, &right) != 0)
            continue;
        cfill(left, py, right - left, 1, color);
    }
}

static void cglyph(int x, int y, int scale, const unsigned char *g,
                   uint16_t fg, int bold)
{
    for (int row = 0; row < 8; row++) {
        unsigned bits = g[row];
        for (int col = 0; col < 8; col++) {
            if (!(bits & (0x80u >> col))) continue;
            cfill(x + col * scale, y + row * scale, scale, scale, fg);
            if (bold) cfill(x + col * scale + 1, y + row * scale, scale, scale, fg);
        }
    }
}

/* Draws one line of text; has_bg fills every 8x8*scale cell with bg first so
 * a redraw cannot ghost over the previous frame. Non-printable bytes render
 * as '?', matching qeaf_text_metrics_compute() counting them as one cell. */
static int text_core(int x, int y, const char *s, uint32_t size_px,
                     uint32_t weight, uint16_t fg, int has_bg, uint16_t bg)
{
    if (s == NULL) return -1;
    if (weight > QEAF_TEXT_WEIGHT_BOLD) return -1;
    if (!(g_granted & QEAF_PERM_UI_DISPLAY)) return -1;
    uint32_t scale = size_px / 8u;
    if (scale == 0u) scale = 1u;
    int adv = (int)(8u * scale);
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c < 32 || c > 126) c = '?';
        if (has_bg) cfill(cx, y, adv, adv, bg);
        cglyph(cx, y, (int)scale, qeaf_font8x8[c - 32], fg,
               weight == QEAF_TEXT_WEIGHT_BOLD);
        cx += adv;
    }
    return 0;
}

/* ---------- permissions ---------- */

static char *read_whole(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    /* No artificial read_file ceiling: large packages (assets, WADs, media)
     * may legitimately be much larger than the old 32 MiB cap. Only guard the
     * allocation arithmetic; malloc failure still fails cleanly. */
    if (n < 0 || (uint64_t)n > (uint64_t)(SIZE_MAX - 1u)) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (buf == NULL) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (len) *len = got;
    return buf;
}

uint32_t qeaf_host_permissions(const char *app_dir)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.json", app_dir);
    uint32_t mask = 0;
    size_t len = 0;
    char *json = read_whole(path, &len);
    if (json != NULL) {
        char *key = strstr(json, "\"permissions\"");
        char *open = key ? strchr(key, '[') : NULL;
        char *close = open ? strchr(open, ']') : NULL;
        if (open && close && close > open) {
            char *p = open;
            while ((p = strchr(p, '"')) != NULL && p < close) {
                char *q = strchr(p + 1, '"');
                if (q == NULL || q >= close) break;
                char name[64];
                size_t n = (size_t)(q - p - 1);
                if (n >= sizeof(name)) n = sizeof(name) - 1;
                memcpy(name, p + 1, n);
                name[n] = 0;
                mask |= qeaf_permission_bit(name);
                p = q + 1;
            }
        }
        free(json);
    }
    if (mask == 0)
        mask = QEAF_PERM_UI_DISPLAY | QEAF_PERM_INPUT_RECEIVE;
    return mask;
}

/* ---------- state ---------- */

void qeaf_host_clear(void)
{
    memset(g_canvas, 0, sizeof(g_canvas));
    g_dirty = 1;
    g_has_frame = 0;
}

/* Builds the app-private write root. Installed apps keep data next to the
 * package so qeaf-install can preserve it; direct .qeapp/.vqea runs use a
 * temporary directory and therefore do not persist across runs. */
static void set_data_dir(const char *app_dir)
{
    const char *override = getenv("QEAF_APP_DATA");
    if (override != NULL && override[0] != 0) {
        snprintf(g_data_dir, sizeof(g_data_dir), "%s", override);
        return;
    }
    snprintf(g_data_dir, sizeof(g_data_dir), "%s/data", app_dir ? app_dir : ".");
}

void qeaf_host_init(const char *app_dir, uint32_t granted)
{
    net_reset_all();
    qeaf_host_audio_reset();
    snprintf(g_dir, sizeof(g_dir), "%s", app_dir ? app_dir : ".");
    set_data_dir(g_dir);
    g_granted = granted;
    g_canvas_w = QEAF_CANVAS_W;
    g_canvas_h = QEAF_CANVAS_H;
    g_dirty = 1;
    qeaf_host_clear();
}

void qeaf_host_set_fullscreen(int on)
{
    g_fullscreen = on != 0;
    g_dirty = 1;
}

int qeaf_host_take_dirty(void)
{
    int was = g_dirty;
    g_dirty = 0;
    return was;
}

int qeaf_host_has_frame(void)
{
    return g_has_frame;
}

void qeaf_host_set_canvas(int width, int height)
{
    if (width <= 0 || height <= 0) return;
    if ((int64_t)width * height > (int64_t)QEAF_CANVAS_W * QEAF_CANVAS_H)
        return;
    g_canvas_w = width;
    g_canvas_h = height;
    qeaf_host_clear();
}

int qeaf_host_canvas_w(void) { return g_canvas_w; }
int qeaf_host_canvas_h(void) { return g_canvas_h; }

/* ---------- v6 function table ---------- */

static void QEAF_APP_CALL api_log_utf8(const char *message)
{
    fprintf(stderr, "[app] %s\n", message ? message : "(null)");
}

static int QEAF_APP_CALL api_draw_text(int x, int y, const char *utf8)
{
    return text_core(x, y, utf8, QEAF_TEXT_SIZE_BODY, QEAF_TEXT_WEIGHT_REGULAR,
                     0xFFFF, 0, 0);
}

static int QEAF_APP_CALL api_request_permission(const char *permission)
{
    uint32_t bit = qeaf_permission_bit(permission);
    int ok = bit != 0u && (g_granted & bit) != 0u;
    fprintf(stderr, "[app] permission %s: %s\n", permission ? permission : "(null)",
            ok ? "granted" : "denied");
    return ok ? 1 : 0;
}

static int sandbox_path(const char *path, char *out, size_t out_len)
{
    if (path == NULL || path[0] == 0 || path[0] == '/') return -1;
    if (strstr(path, "..") != NULL || strchr(path, '\\') != NULL) return -1;
    size_t dl = strlen(g_dir), pl = strlen(path);
    if (dl + pl + 2 > out_len) return -1;
    memcpy(out, g_dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, path, pl + 1);
    return 0;
}

/* Paths for write/list/remove are relative to the app data directory. An empty
 * path is allowed only for listing the data root. */
static int data_path(const char *path, char *out, size_t out_len, int allow_empty)
{
    if (path == NULL) return -1;
    if (path[0] == 0 && !allow_empty) return -1;
    if (path[0] == '/' || strstr(path, "..") != NULL || strchr(path, '\\') != NULL)
        return -1;
    size_t dl = strlen(g_data_dir), pl = strlen(path);
    if (dl + pl + 2 > out_len) return -1;
    memcpy(out, g_data_dir, dl);
    if (pl > 0) {
        out[dl] = '/';
        memcpy(out + dl + 1, path, pl + 1);
    } else {
        out[dl] = 0;
    }
    return 0;
}

static int make_dirs(const char *path)
{
    char tmp[700];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p != 0; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int make_parents(const char *path)
{
    char parent[700];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(parent)) return -1;
    memcpy(parent, path, len + 1);
    char *slash = strrchr(parent, '/');
    if (slash == NULL) return -1;
    *slash = 0;
    return make_dirs(parent);
}

/* read_file keeps its package-root semantics, except for the reserved data/
 * prefix which resolves to the v7 app-private directory. */
static int read_path(const char *path, char *out, size_t out_len)
{
    static const char prefix[] = "data/";
    size_t prefix_len = sizeof(prefix) - 1u;
    if (path != NULL && strncmp(path, prefix, prefix_len) == 0)
        return data_path(path + prefix_len, out, out_len, 0);
    return sandbox_path(path, out, out_len);
}

static int QEAF_APP_CALL api_read_file(const char *path, void **out, size_t *size)
{
    if (out == NULL || size == NULL) return -1;
    *out = NULL;
    *size = 0;
    if (!(g_granted & QEAF_PERM_STORAGE_READ)) return -1;
    /* Host-side endpoint override for VQEAF Store: with VQEAF_STORE_ADDR set
     * (tests, LAN/PC server), the packaged assets/store.conf resolves to that
     * host:port. Device builds without the env var read the package file. */
    if (path != NULL && strcmp(path, "assets/store.conf") == 0) {
        const char *addr = getenv("VQEAF_STORE_ADDR");
        if (addr != NULL && addr[0] != '\0') {
            size_t n = strlen(addr);
            char *override = (char *)malloc(n + 7);
            if (override == NULL) return -1;
            memcpy(override, "addr=", 5);
            memcpy(override + 5, addr, n);
            override[5 + n] = '\n';
            override[6 + n] = '\0';
            *out = override;
            *size = n + 6;
            return 0;
        }
    }
    char real[700];
    if (read_path(path, real, sizeof(real)) != 0) return -1;
    size_t len = 0;
    char *buf = read_whole(real, &len);
    if (buf == NULL) return -1;
    *out = buf;
    *size = len;
    return 0;
}

static void QEAF_APP_CALL api_free(void *ptr)
{
    free(ptr);
}

static int QEAF_APP_CALL api_blit_pixels(int x, int y, int w, int h, int stride,
                                         const uint16_t *rgb565)
{
    if (rgb565 == NULL || w <= 0 || h <= 0 || stride < w) return -1;
    if (!(g_granted & QEAF_PERM_UI_DISPLAY)) return -1;
    g_dirty = 1;
    g_has_frame = 1;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_canvas_w) x1 = g_canvas_w;
    if (y1 > g_canvas_h) y1 = g_canvas_h;
    for (int j = y0; j < y1; j++) {
        const uint16_t *src = rgb565 + (size_t)(j - y) * (size_t)stride + (x0 - x);
        uint16_t *dst = g_canvas + (size_t)j * g_canvas_w + x0;
        memcpy(dst, src, (size_t)(x1 - x0) * sizeof(uint16_t));
    }
    return 0;
}

static int QEAF_APP_CALL api_read_file_part(const char *path, uint32_t offset,
                                            size_t size, void *out)
{
    if (out == NULL) return -1;
    if (!(g_granted & QEAF_PERM_STORAGE_READ)) return -1;
    char real[700];
    if (read_path(path, real, sizeof(real)) != 0) return -1;
    FILE *f = fopen(real, "rb");
    if (f == NULL) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long len = ftell(f);
    if (len < 0 || (uint64_t)offset + size > (uint64_t)len) { fclose(f); return -1; }
    if (fseek(f, (long)offset, SEEK_SET) != 0) { fclose(f); return -1; }
    size_t got = fread(out, 1, size, f);
    fclose(f);
    return got == size ? 0 : -1;
}

static uint64_t QEAF_APP_CALL api_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int QEAF_APP_CALL api_write_file(const char *path, const void *data,
                                        size_t size)
{
    if (path == NULL || (data == NULL && size != 0)) return -1;
    if (!(g_granted & QEAF_PERM_STORAGE_WRITE_APP)) return -1;
    if (size > (size_t)(1 << 20)) return -1;

    char real[700];
    if (data_path(path, real, sizeof(real), 0) != 0) return -1;
    if (make_parents(real) != 0) return -1;

    char temporary[740];
    if (snprintf(temporary, sizeof(temporary), "%s.tmp.%ld", real, (long)getpid())
        >= (int)sizeof(temporary))
        return -1;
    int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    size_t written = 0;
    while (written < size) {
        ssize_t n = write(fd, (const uint8_t *)data + written, size - written);
        if (n <= 0) {
            close(fd);
            unlink(temporary);
            return -1;
        }
        written += (size_t)n;
    }
    if (fsync(fd) != 0) {
        close(fd);
        unlink(temporary);
        return -1;
    }
    if (close(fd) != 0) {
        unlink(temporary);
        return -1;
    }
    if (rename(temporary, real) != 0) {
        unlink(temporary);
        return -1;
    }
    return (int)written;
}

static int QEAF_APP_CALL api_list_dir(const char *path, char *buffer,
                                      uint32_t capacity)
{
    if (buffer == NULL || capacity == 0) return -1;
    if (!(g_granted & QEAF_PERM_STORAGE_READ)) return -1;
    char real[700];
    if (data_path(path, real, sizeof(real), 1) != 0) return -1;

    DIR *dir = opendir(real);
    if (dir == NULL) return -1;
    size_t used = 0;
    buffer[0] = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        char child[900];
        if (snprintf(child, sizeof(child), "%s/%s", real, entry->d_name)
            >= (int)sizeof(child))
            continue;
        struct stat st;
        int is_dir = stat(child, &st) == 0 && S_ISDIR(st.st_mode);
        size_t name_len = strlen(entry->d_name);
        size_t need = name_len + (is_dir ? 1u : 0u) + 1u;
        if (used + need >= capacity) break;
        memcpy(buffer + used, entry->d_name, name_len);
        used += name_len;
        if (is_dir) buffer[used++] = '/';
        buffer[used++] = '\n';
        buffer[used] = 0;
    }
    closedir(dir);
    return (int)used;
}

static int QEAF_APP_CALL api_remove_file(const char *path)
{
    if (!(g_granted & QEAF_PERM_STORAGE_WRITE_APP)) return -1;
    char real[700];
    if (data_path(path, real, sizeof(real), 0) != 0) return -1;
    if (unlink(real) == 0) return 0;
    if (errno == EISDIR && rmdir(real) == 0) return 0;
    return -1;
}

/* ---------- ABI v8 shared OS services ---------- */

static int QEAF_APP_CALL api_clip_set_text(const char *utf8)
{
    if (utf8 == NULL || utf8[0] == 0) return -1;
    return nv_clip_add_text(utf8);
}

static int QEAF_APP_CALL api_clip_set_uri(const char *uri)
{
    if (uri == NULL || uri[0] == 0) return -1;
    return nv_clip_add_uri(uri);
}

static int QEAF_APP_CALL api_clip_set_file(const char *path)
{
    if (path == NULL || path[0] == 0 || !(g_granted & QEAF_PERM_STORAGE_READ))
        return -1;
    char real[700];
    if (path[0] == '/') {
        if (strlen(path) >= sizeof(real)) return -1;
        snprintf(real, sizeof(real), "%s", path);
    } else if (sandbox_path(path, real, sizeof(real)) != 0) {
        return -1;
    }
    struct stat st;
    if (stat(real, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return nv_clip_add_file(real);
}

static int QEAF_APP_CALL api_clip_peek(int want_kind, char *out, size_t cap)
{
    if (out == NULL || cap == 0 || want_kind < 0 || want_kind > NV_CLIP_URI)
        return -1;
    out[0] = 0;
    int count = nv_clip_count();
    for (int i = 0; i < count; i++) {
        int kind = nv_clip_kind(i);
        if (kind < NV_CLIP_TEXT || kind > NV_CLIP_URI ||
            (want_kind != 0 && kind != want_kind))
            continue;
        if (kind == NV_CLIP_TEXT || kind == NV_CLIP_URI) {
            if (nv_clip_text(i, out, cap) < 0) return -1;
        } else {
            char paths[4096];
            if (nv_clip_paths(i, paths, sizeof(paths)) != 0) return -1;
            char *end = strchr(paths, '\n');
            if (end != NULL) *end = 0;
            snprintf(out, cap, "%s", paths);
        }
        return kind;
    }
    return 0;
}

static int QEAF_APP_CALL api_clip_count(void)
{
    return nv_clip_count();
}

static void QEAF_APP_CALL api_clip_clear(void)
{
    nv_clip_clear();
}

static void ime_append_char(char c)
{
    if (g_ime_len < (int)sizeof(g_ime_buf) - 1) {
        g_ime_buf[g_ime_len++] = c;
        g_ime_buf[g_ime_len] = 0;
    }
}

static void ime_backspace(void)
{
    if (g_ime_len <= 0) return;
    do {
        g_ime_len--;
    } while (g_ime_len > 0 &&
             ((unsigned char)g_ime_buf[g_ime_len] & 0xC0) == 0x80);
    g_ime_buf[g_ime_len] = 0;
}

static void ime_commit(void)
{
    kb_telex_end(&g_kb_tl);
    if (kb_voice_active()) kb_voice_cancel();
    g_kb_voice_msg[0] = 0;
    g_ime_open = 0;
    g_ime_done = 1;
    g_kb_clip_open = 0;
    g_dirty = 1;
}

void qeaf_host_ime_set_ui(int enabled)
{
    g_ime_ui = enabled ? 1 : 0;
    if (!enabled) {
        if (kb_voice_active()) kb_voice_cancel();
        g_ime_open = 0;
        g_ime_done = 0;
        g_ime_cancelled = 0;
        g_kb_clip_open = 0;
        g_kb_voice_msg[0] = 0;
    } else {
        g_kb_vi = nv_read_int("/opt/state/kb_vi", 0) != 0;
    }
}

int qeaf_host_ime_active(void)
{
    return g_ime_ui && g_ime_open;
}

static int QEAF_APP_CALL api_ime_request(qeaf_ime_kind_t kind,
                                        const char *initial_utf8)
{
    if (!g_ime_ui || !(g_granted & QEAF_PERM_INPUT_RECEIVE) ||
        kind < QEAF_IME_TEXT || kind > QEAF_IME_PASSWORD || g_ime_open)
        return -1;
    g_ime_kind = (int)kind;
    g_ime_done = 0;
    g_ime_cancelled = 0;
    size_t len = initial_utf8 ? strlen(initial_utf8) : 0;
    if (len > sizeof(g_ime_buf) - 1) len = sizeof(g_ime_buf) - 1;
    memcpy(g_ime_buf, initial_utf8 ? initial_utf8 : "", len);
    g_ime_buf[len] = 0;
    g_ime_len = (int)len;
    g_kb_page = (kind == QEAF_IME_NUMERIC) ? 1 : 0;
    g_kb_shift = 0;
    g_kb_clip_open = 0;
    g_kb_clip_offset = 0;
    g_kb_voice_msg[0] = 0;
    g_kb_voice_last = -1;
    memset(&g_kb_tl, 0, sizeof(g_kb_tl));
    g_ime_open = 1;
    g_dirty = 1;
    if (++g_ime_id == 0) ++g_ime_id;
    return (int)g_ime_id;
}

static int QEAF_APP_CALL api_ime_poll(char *out, size_t cap)
{
    if (out == NULL || cap == 0) return -1;
    out[0] = 0;
    if (g_ime_cancelled) {
        g_ime_cancelled = 0;
        return -1;
    }
    if (!g_ime_done) {
        if (g_ime_open) return 0;
        return -1;
    }
    snprintf(out, cap, "%s", g_ime_buf);
    g_ime_done = 0;
    g_ime_len = 0;
    g_ime_buf[0] = 0;
    return 1;
}

static void QEAF_APP_CALL api_ime_cancel(void)
{
    if (g_ime_open) g_ime_cancelled = 1;
    if (kb_voice_active()) kb_voice_cancel();
    g_kb_voice_msg[0] = 0;
    g_ime_open = 0;
    g_ime_done = 0;
    g_kb_clip_open = 0;
    g_ime_len = 0;
    g_ime_buf[0] = 0;
    g_dirty = 1;
}

static void ime_key_tap(const struct kb_key *k)
{
    if (k == NULL) return;
    switch (k->code) {
    case K_CHAR: {
        char ch = k->label[0];
        if (ch >= 'a' && ch <= 'z' && g_kb_shift) ch = (char)(ch - 32);
        if (g_ime_kind == QEAF_IME_TEXT && g_kb_vi &&
            ((ch | 32) >= 'a' && (ch | 32) <= 'z')) {
            kb_telex_key(&g_kb_tl, g_ime_buf, &g_ime_len,
                         (int)sizeof(g_ime_buf), ch);
        } else {
            kb_telex_end(&g_kb_tl);
            ime_append_char(ch);
        }
        break;
    }
    case K_SHIFT:
        g_kb_shift = !g_kb_shift;
        break;
    case K_BACK:
        if (g_ime_kind == QEAF_IME_TEXT && g_kb_vi && g_kb_tl.active)
            kb_telex_backspace(&g_kb_tl, g_ime_buf, &g_ime_len,
                               (int)sizeof(g_ime_buf));
        else {
            kb_telex_end(&g_kb_tl);
            ime_backspace();
        }
        break;
    case K_PAGE:
        kb_telex_end(&g_kb_tl);
        g_kb_page = !g_kb_page;
        break;
    case K_LANG:
        kb_telex_end(&g_kb_tl);
        if (g_ime_kind == QEAF_IME_TEXT) {
            g_kb_vi = !g_kb_vi;
            FILE *f = fopen("/opt/state/kb_vi", "w");
            if (f) {
                fprintf(f, "%d\n", g_kb_vi);
                fclose(f);
            }
        }
        break;
    case K_SPACE:
        kb_telex_end(&g_kb_tl);
        ime_append_char(' ');
        break;
    case K_ENTER:
        ime_commit();
        break;
    default:
        break;
    }
    g_dirty = 1;
}

int qeaf_host_ime_touch(int x, int y)
{
    if (!qeaf_host_ime_active()) return 0;
    struct kb_geo g;
    kb_layout(g_kb_page, 0, 1, &g);
    if (y < g.y) return 0;
    if (g_kb_clip_open) {
        int rows = kb_clip_rows(&g);
        int r = kb_clip_tap(&g, g_kb_clip_offset, x, y);
        if (r >= 0) {
            char payload[4096];
            if (kb_clip_payload(r, payload, sizeof(payload)) == 0) {
                kb_telex_end(&g_kb_tl);
                for (const char *p = payload; *p; p++) {
                    if (g_ime_len < (int)sizeof(g_ime_buf) - 1)
                        g_ime_buf[g_ime_len++] = *p;
                }
                g_ime_buf[g_ime_len] = 0;
            }
            g_kb_clip_open = 0;
        } else if (r == KB_CLIP_PREV) {
            g_kb_clip_offset = g_kb_clip_offset > rows
                ? g_kb_clip_offset - rows : 0;
        } else if (r == KB_CLIP_NEXT) {
            if (g_kb_clip_offset + rows < kb_clip_total())
                g_kb_clip_offset += rows;
        } else if (r == KB_CLIP_CLOSE) {
            g_kb_clip_open = 0;
        }
        g_dirty = 1;
        return 1;
    }
    int tool = kb_tool_hit(&g, x, y);
    if (tool >= 0) {
        if (tool == 5 && g_ime_kind == QEAF_IME_TEXT) {
            g_kb_clip_open = 1;
            g_kb_clip_offset = 0;
        } else if (tool == 6) {
            if (g_ime_kind != QEAF_IME_TEXT) {
                snprintf(g_kb_voice_msg, sizeof(g_kb_voice_msg),
                         "Không dùng giọng nói cho mật khẩu hoặc số");
            } else {
                int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
                if (vr < 0)
                    snprintf(g_kb_voice_msg, sizeof(g_kb_voice_msg),
                             "Thiếu nova-kb-voice hoặc không mở được mic");
                else if (vr == 1)
                    snprintf(g_kb_voice_msg, sizeof(g_kb_voice_msg),
                             "Đang nghe… chạm mic để dừng");
            }
        }
        g_dirty = 1;
        return 1;
    }
    ime_key_tap(kb_hit(&g, g_kb_page, x, y));
    return 1;
}

/* Poll keyboard voice dictation from the runtime loop. Returns 1 when the
 * IME text or status overlay changed (so the caller repaints). */
int qeaf_host_ime_tick(void)
{
    if (!g_ime_ui || !g_ime_open) return 0;
    int changed = 0;
    char msg[160];
    int vs = kb_voice_ui_state(msg, sizeof(msg));
    if (vs != g_kb_voice_last) {
        g_kb_voice_last = vs;
        changed = 1;
        if (vs == KB_VOICE_LISTENING || vs == KB_VOICE_TRANSCRIBING)
            snprintf(g_kb_voice_msg, sizeof(g_kb_voice_msg), "%s",
                     msg[0] ? msg : "Đang nghe…");
        else if (vs == KB_VOICE_IDLE)
            g_kb_voice_msg[0] = 0;
    }
    char text[512], err[160];
    int vr = kb_voice_poll(text, sizeof(text), err, sizeof(err));
    if (vr == 1) {
        kb_telex_end(&g_kb_tl);
        if (g_ime_kind == QEAF_IME_TEXT) {
            for (const char *q = text; q && *q; q++) {
                unsigned char c = (unsigned char)*q;
                if (c == '\n' || c == '\r' || c == '\t')
                    c = ' ';
                if (c < 32)
                    continue;
                if (g_ime_len < (int)sizeof(g_ime_buf) - 1) {
                    g_ime_buf[g_ime_len++] = (char)c;
                    g_ime_buf[g_ime_len] = 0;
                }
            }
        }
        g_kb_voice_msg[0] = 0;
        changed = 1;
    } else if (vr < 0) {
        snprintf(g_kb_voice_msg, sizeof(g_kb_voice_msg), "%s",
                 err[0] ? err : "Không nhận dạng được giọng nói.");
        changed = 1;
    }
    if (changed) g_dirty = 1;
    return changed;
}

static int QEAF_APP_CALL api_font_scale_percent(void)
{
    int percent = nv_read_int("/opt/state/font_scale", 100);
    if (percent < 85) percent = 85;
    if (percent > 150) percent = 150;
    return percent;
}

static int QEAF_APP_CALL api_draw_text_weighted(int x, int y, const char *utf8,
                                                uint32_t weight)
{
    return text_core(x, y, utf8, QEAF_TEXT_SIZE_BODY, weight, 0xFFFF, 0, 0);
}

static int QEAF_APP_CALL api_layout_split_weighted(int x, int y, int w, int h,
                                                  uint32_t axis,
                                                  const uint32_t *weights,
                                                  uint32_t n, uint32_t gap,
                                                  qeaf_rect_t *out)
{
    return qeaf_layout_split_rect(x, y, w, h, axis, weights, n, gap, out);
}

static int QEAF_APP_CALL api_measure_text(const char *utf8, uint32_t size_px,
                                          qeaf_text_metrics_t *out)
{
    return qeaf_text_metrics_compute(utf8, size_px, out);
}

static int QEAF_APP_CALL api_draw_text_ex(int x, int y, const char *utf8,
                                          uint32_t size_px, uint32_t weight,
                                          uint16_t fg, uint16_t bg)
{
    return text_core(x, y, utf8, size_px, weight, fg, 1, bg);
}

static int QEAF_APP_CALL api_fill_rounded_rect(int x, int y, int w, int h,
                                               int radius, uint16_t color)
{
    if (!(g_granted & QEAF_PERM_UI_DISPLAY)) return -1;
    if (w <= 0 || h <= 0) return -1;
    crounded(x, y, w, h, radius, color);
    return 0;
}

static int QEAF_APP_CALL api_draw_elevation(int x, int y, int w, int h,
                                            int radius, uint32_t level)
{
    if (!(g_granted & QEAF_PERM_UI_DISPLAY)) return -1;
    if (level > QEAF_ELEVATION_HIGH) return -1;
    static const uint16_t shade[4] = { 0x0000, 0x18E3, 0x2104, 0x2945 };
    for (uint32_t i = 1; i <= level; i++) {
        int off = (int)(3u * (level - i + 1u));
        crounded(x - off / 2, y + off / 2, w + off, h, radius + off,
                 shade[level - i + 1u]);
    }
    return 0;
}

/* ---------- ABI v9: internet connectivity (host-brokered sockets) ---------- */

/* A module has no libc and no syscall, so it cannot open a socket itself.
 * The host owns up to QEAF_NET_MAX_SOCKETS non-blocking IPv4 sockets per app
 * and checks net.internet on every call. Handles are 1-based slot indexes.
 * A TCP connect has a 10 s budget; the error is sticky until net_close(). */
#define QEAF_NET_SLOTS ((int)QEAF_NET_MAX_SOCKETS)
#define QEAF_NET_CONNECT_TIMEOUT_MS 10000u

typedef struct {
    int used;
    int fd;
    int kind;
    int state;          /* QEAF_NET_CONNECTING / QEAF_NET_OPEN / negative */
    uint64_t opened_ms;
} qeaf_net_slot_t;

static qeaf_net_slot_t g_net[QEAF_NET_SLOTS];

static uint64_t host_monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void net_reset_all(void)
{
    for (int i = 0; i < QEAF_NET_SLOTS; i++) {
        if (g_net[i].used && g_net[i].fd >= 0) close(g_net[i].fd);
        memset(&g_net[i], 0, sizeof(g_net[i]));
        g_net[i].fd = -1;
    }
}

static int net_errno(int err)
{
    switch (err) {
    case EAGAIN:
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
        return QEAF_NET_ERR_AGAIN;
    case ECONNREFUSED: return QEAF_NET_ERR_REFUSED;
    case ETIMEDOUT: return QEAF_NET_ERR_TIMEOUT;
    case ENETUNREACH:
    case EHOSTUNREACH:
    case EHOSTDOWN:
    case ENETDOWN:
        return QEAF_NET_ERR_UNREACH;
    case ECONNRESET:
    case EPIPE:
    case ENOTCONN:
        return QEAF_NET_ERR_CLOSED;
    default:
        return QEAF_NET_ERR_GENERIC;
    }
}

static int net_lookup(const char *host, struct in_addr *out)
{
    if (inet_pton(AF_INET, host, out) == 1) return 0;
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || res == NULL)
        return -1;
    const struct sockaddr_in *sin = (const struct sockaddr_in *)res->ai_addr;
    if (sin == NULL) {
        freeaddrinfo(res);
        return -1;
    }
    *out = sin->sin_addr;
    freeaddrinfo(res);
    return 0;
}

static qeaf_net_slot_t *net_slot(int sock)
{
    if (sock < 1 || sock > QEAF_NET_SLOTS) return NULL;
    qeaf_net_slot_t *s = &g_net[sock - 1];
    return s->used ? s : NULL;
}

static int QEAF_APP_CALL api_net_resolve(const char *host, char *out,
                                         size_t cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_NET_ERR_PERM;
    if (host == NULL || host[0] == 0 || out == NULL || cap < 16 ||
        strlen(host) > 255)
        return QEAF_NET_ERR_ARG;
    struct in_addr addr;
    if (net_lookup(host, &addr) != 0) return QEAF_NET_ERR_RESOLVE;
    socklen_t len = (socklen_t)(cap > 64 ? 64 : cap);
    if (inet_ntop(AF_INET, &addr, out, len) == NULL)
        return QEAF_NET_ERR_ARG;
    return (int)strlen(out);
}

static int QEAF_APP_CALL api_net_open(int kind, const char *host,
                                      uint16_t port)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_NET_ERR_PERM;
    if ((kind != QEAF_NET_TCP && kind != QEAF_NET_UDP) || host == NULL ||
        host[0] == 0 || strlen(host) > 255 || port == 0)
        return QEAF_NET_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < QEAF_NET_SLOTS; i++) {
        if (!g_net[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_NET_ERR_LIMIT;

    struct in_addr addr;
    if (net_lookup(host, &addr) != 0) return QEAF_NET_ERR_RESOLVE;

    int fd = socket(AF_INET, kind == QEAF_NET_TCP ? SOCK_STREAM : SOCK_DGRAM, 0);
    if (fd < 0) return QEAF_NET_ERR_GENERIC;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(fd);
        return QEAF_NET_ERR_GENERIC;
    }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr = addr;

    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    int state = QEAF_NET_OPEN;
    if (rc != 0) {
        if (errno == EINPROGRESS) {
            state = QEAF_NET_CONNECTING;
        } else {
            int err = net_errno(errno);
            close(fd);
            return err;
        }
    }
    g_net[slot].used = 1;
    g_net[slot].fd = fd;
    g_net[slot].kind = kind;
    g_net[slot].state = state;
    g_net[slot].opened_ms = host_monotonic_ms();
    return slot + 1;
}

static int QEAF_APP_CALL api_net_state(int sock)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_NET_ERR_PERM;
    qeaf_net_slot_t *s = net_slot(sock);
    if (s == NULL) return QEAF_NET_ERR_ARG;
    if (s->state != QEAF_NET_CONNECTING) return s->state;
    uint64_t now = host_monotonic_ms();
    if (now - s->opened_ms > QEAF_NET_CONNECT_TIMEOUT_MS) {
        close(s->fd);
        s->fd = -1;
        s->state = QEAF_NET_ERR_TIMEOUT;
        return s->state;
    }
    struct pollfd pfd;
    pfd.fd = s->fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    int rc = poll(&pfd, 1, 0);
    if (rc <= 0) return s->state;
    if (pfd.revents & (POLLOUT | POLLERR | POLLHUP)) {
        int soerr = 0;
        socklen_t len = sizeof(soerr);
        if (getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0)
            soerr = errno;
        if (soerr == 0) {
            s->state = QEAF_NET_OPEN;
        } else {
            close(s->fd);
            s->fd = -1;
            s->state = net_errno(soerr);
        }
    }
    return s->state;
}

static int QEAF_APP_CALL api_net_send(int sock, const void *data, size_t len)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_NET_ERR_PERM;
    qeaf_net_slot_t *s = net_slot(sock);
    if (s == NULL) return QEAF_NET_ERR_ARG;
    if (s->state < 0) return s->state;
    if (s->state != QEAF_NET_OPEN) return QEAF_NET_ERR_STATE;
    if (len == 0) return 0;
    if (data == NULL) return QEAF_NET_ERR_ARG;
    if (len > QEAF_NET_MAX_IO) len = QEAF_NET_MAX_IO;
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
    ssize_t n = send(s->fd, data, len, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EINTR) return QEAF_NET_ERR_AGAIN;
        return net_errno(errno);
    }
    return (int)n;
}

static int QEAF_APP_CALL api_net_recv(int sock, void *buffer, size_t cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_NET_ERR_PERM;
    qeaf_net_slot_t *s = net_slot(sock);
    if (s == NULL) return QEAF_NET_ERR_ARG;
    if (s->state < 0) return s->state;
    if (s->state != QEAF_NET_OPEN) return QEAF_NET_ERR_STATE;
    if (cap == 0) return 0;
    if (buffer == NULL) return QEAF_NET_ERR_ARG;
    if (cap > QEAF_NET_MAX_IO) cap = QEAF_NET_MAX_IO;
    ssize_t n = recv(s->fd, buffer, cap, 0);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            return QEAF_NET_ERR_AGAIN;
        return net_errno(errno);
    }
    return (int)n;
}

static int QEAF_APP_CALL api_net_close(int sock)
{
    qeaf_net_slot_t *s = net_slot(sock);
    if (s == NULL) return QEAF_NET_ERR_ARG;
    if (s->fd >= 0) close(s->fd);
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    return 0;
}

/* ---------- system overlay (ABI v10) ----------
 * The OS owns the pill: the app only sends metadata, the host draws it into
 * the canvas above the app and below the IME, and routes touches inside the
 * pill rect before the app sees them. Slots are freed on hide, auto-hide and
 * qeaf_host_overlay_reset() at app exit. */
#define OS_OVERLAY_MAX 3
#define OS_OVERLAY_X 16
#define OS_OVERLAY_Y 12
#define OS_OVERLAY_W 688
#define OS_OVERLAY_H 64
#define OS_OVERLAY_H_EXPANDED 100
#define OS_OVERLAY_GAP 8
#define OS_OVERLAY_HIDE_MS 2200u

typedef struct {
    int used;
    uint32_t id;
    uint32_t progress;
    uint32_t flags;
    uint32_t actions;
    uint8_t state;
    char title[QEAF_OVERLAY_TITLE_MAX];
    char detail[QEAF_OVERLAY_DETAIL_MAX];
    uint64_t hide_at;
    int expanded;
} os_overlay_t;

static os_overlay_t g_overlays[OS_OVERLAY_MAX];
static uint32_t g_overlay_next_id = 1;
static int g_overlay_touch_id = -1;
static int g_overlay_touch_y0;
static int g_overlay_saved_n;
static struct { int x, y, w, h; } g_overlay_saved_rect[OS_OVERLAY_MAX];
static uint16_t g_overlay_saved[OS_OVERLAY_MAX]
                              [OS_OVERLAY_W * OS_OVERLAY_H_EXPANDED];

static void overlay_copy_text(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (src != NULL) {
        for (; i + 1 < cap && src[i] != 0; i++) dst[i] = src[i];
    }
    dst[i] = 0;
}

static os_overlay_t *overlay_find(uint32_t id)
{
    for (int i = 0; i < OS_OVERLAY_MAX; i++)
        if (g_overlays[i].used && g_overlays[i].id == id) return &g_overlays[i];
    return NULL;
}

static void overlay_expire(void)
{
    uint64_t now = host_monotonic_ms();
    for (int i = 0; i < OS_OVERLAY_MAX; i++) {
        os_overlay_t *o = &g_overlays[i];
        if (!o->used || o->hide_at == 0) continue;
        if (now < o->hide_at) continue;
        o->actions |= QEAF_OVERLAY_ACTION_DISMISS;
        memset(o, 0, sizeof(*o));
    }
}

static int QEAF_APP_CALL api_overlay_show(const qeaf_overlay_info_t *info,
                                          uint32_t *out_id)
{
    if (!(g_granted & QEAF_PERM_UI_OVERLAY)) return QEAF_OVERLAY_ERR_PERM;
    if (info == NULL || info->size < sizeof(qeaf_overlay_info_t))
        return QEAF_OVERLAY_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < OS_OVERLAY_MAX; i++)
        if (!g_overlays[i].used) { slot = i; break; }
    if (slot < 0) return QEAF_OVERLAY_ERR_LIMIT;
    os_overlay_t *o = &g_overlays[slot];
    memset(o, 0, sizeof(*o));
    o->used = 1;
    o->id = info->id != 0 && overlay_find(info->id) == NULL ? info->id
                                                           : g_overlay_next_id++;
    if (g_overlay_next_id <= o->id) g_overlay_next_id = o->id + 1;
    o->progress = info->progress;
    o->flags = info->flags;
    o->state = info->state;
    overlay_copy_text(o->title, sizeof(o->title), info->title);
    overlay_copy_text(o->detail, sizeof(o->detail), info->detail);
    if (o->title[0] == 0) overlay_copy_text(o->title, sizeof(o->title), "Thong bao");
    if (o->flags & QEAF_OVERLAY_TRANSIENT)
        o->hide_at = host_monotonic_ms() + OS_OVERLAY_HIDE_MS;
    g_dirty = 1;
    if (out_id != NULL) *out_id = o->id;
    return 0;
}

static int QEAF_APP_CALL api_overlay_update(uint32_t id,
                                            const qeaf_overlay_info_t *info)
{
    if (!(g_granted & QEAF_PERM_UI_OVERLAY)) return QEAF_OVERLAY_ERR_PERM;
    if (info == NULL || info->size < sizeof(qeaf_overlay_info_t))
        return QEAF_OVERLAY_ERR_ARG;
    os_overlay_t *o = overlay_find(id);
    if (o == NULL) return QEAF_OVERLAY_ERR_ID;
    o->progress = info->progress;
    o->flags = info->flags;
    o->state = info->state;
    overlay_copy_text(o->title, sizeof(o->title), info->title);
    overlay_copy_text(o->detail, sizeof(o->detail), info->detail);
    if (o->state != QEAF_OVERLAY_RUNNING && !(o->flags & QEAF_OVERLAY_STICKY))
        o->hide_at = host_monotonic_ms() + OS_OVERLAY_HIDE_MS;
    else if (o->state == QEAF_OVERLAY_RUNNING &&
             !(o->flags & QEAF_OVERLAY_TRANSIENT))
        o->hide_at = 0;
    g_dirty = 1;
    return 0;
}

static int QEAF_APP_CALL api_overlay_hide(uint32_t id)
{
    if (!(g_granted & QEAF_PERM_UI_OVERLAY)) return QEAF_OVERLAY_ERR_PERM;
    os_overlay_t *o = overlay_find(id);
    if (o == NULL) return QEAF_OVERLAY_ERR_ID;
    memset(o, 0, sizeof(*o));
    g_dirty = 1;
    return 0;
}

static int QEAF_APP_CALL api_overlay_poll(uint32_t id, uint32_t *action_bits)
{
    if (action_bits != NULL) *action_bits = 0;
    if (!(g_granted & QEAF_PERM_UI_OVERLAY)) return QEAF_OVERLAY_ERR_PERM;
    os_overlay_t *o = overlay_find(id);
    if (o == NULL) return QEAF_OVERLAY_ERR_ID;
    if (action_bits != NULL) {
        *action_bits = o->actions;
        o->actions = 0;
    }
    return 0;
}

void qeaf_host_overlay_reset(void)
{
    memset(g_overlays, 0, sizeof(g_overlays));
    g_overlay_touch_id = -1;
}

static void overlay_geom(int *x, int *w)
{
    int ow = g_canvas_w - 32;
    if (ow > OS_OVERLAY_W) ow = OS_OVERLAY_W;
    if (ow < 64) ow = g_canvas_w;
    *w = ow;
    *x = (g_canvas_w - ow) / 2;
}

static int overlay_rect(int idx, int *x, int *y, int *w, int *h)
{
    int ox, ow;
    overlay_geom(&ox, &ow);
    int cy = OS_OVERLAY_Y;
    for (int i = 0; i < OS_OVERLAY_MAX; i++) {
        if (!g_overlays[i].used) continue;
        int ch = g_overlays[i].expanded ? OS_OVERLAY_H_EXPANDED
                                        : OS_OVERLAY_H;
        if (i == idx) {
            *x = ox;
            *y = cy;
            *w = ow;
            *h = ch;
            return 1;
        }
        cy += ch + OS_OVERLAY_GAP;
    }
    return 0;
}

static uint16_t overlay_state_color(uint8_t state)
{
    if (state == QEAF_OVERLAY_DONE) return 0x362B;      /* green */
    if (state == QEAF_OVERLAY_FAILED) return 0xFA27;    /* red */
    if (state == QEAF_OVERLAY_CANCELLED) return 0x8C72; /* gray */
    return 0x4C7E;                                     /* accent blue */
}

static void overlay_draw_one(int idx, int x, int y, int w, int h)
{
    os_overlay_t *o = &g_overlays[idx];
    uint16_t accent = overlay_state_color(o->state);
    crounded(x, y, w, h, 20, 0x2105);
    crounded(x, y, 6, h, 3, accent);
    text_core(x + 18, y + 8, o->title, 16, QEAF_TEXT_WEIGHT_REGULAR,
              0xFFFF, 0, 0);
    if (o->detail[0])
        text_core(x + 18, y + 30, o->detail, 8, QEAF_TEXT_WEIGHT_REGULAR,
                  0xB5B8, 0, 0);
    int bar_x = x + 18, bar_y = y + h - 12, bar_w = w - 36;
    if (o->expanded) bar_w -= 88;
    crounded(bar_x, bar_y, bar_w, 5, 2, 0x39C8);
    uint32_t p = o->progress;
    if (p == QEAF_OVERLAY_PROGRESS_INDETERMINATE) {
        int seg = 72;
        int span = bar_w > seg ? bar_w - seg : 1;
        int pos = (int)((host_monotonic_ms() / 3u) % (uint32_t)span);
        crounded(bar_x + pos, bar_y, seg, 5, 2, accent);
    } else {
        if (p > 1000u) p = 1000u;
        int fill = (int)((uint64_t)bar_w * p / 1000u);
        if (fill > 0) crounded(bar_x, bar_y, fill, 5, 2, accent);
    }
    if (o->expanded && (o->flags & QEAF_OVERLAY_CANCELLABLE)) {
        int bx = x + w - 88, by = y + 16, bw = 72, bh = 30;
        crounded(bx, by, bw, bh, 15, 0x4C7E);
        text_core(bx + 20, by + 7, "Huy", 16, QEAF_TEXT_WEIGHT_REGULAR,
                  0xFFFF, 0, 0);
    }
}

static void overlay_draw_canvas(int save)
{
    overlay_expire();
    int ox, ow;
    overlay_geom(&ox, &ow);
    int n = 0;
    int cy = OS_OVERLAY_Y;
    for (int i = 0; i < OS_OVERLAY_MAX; i++) {
        if (!g_overlays[i].used) continue;
        int ch = g_overlays[i].expanded ? OS_OVERLAY_H_EXPANDED
                                        : OS_OVERLAY_H;
        if (save) {
            g_overlay_saved_rect[n].x = ox;
            g_overlay_saved_rect[n].y = cy;
            g_overlay_saved_rect[n].w = ow;
            g_overlay_saved_rect[n].h = ch;
            for (int r = 0; r < ch; r++)
                memcpy(g_overlay_saved[n] + (size_t)r * OS_OVERLAY_W,
                       g_canvas + (size_t)(cy + r) * g_canvas_w + ox,
                       (size_t)ow * 2);
        }
        overlay_draw_one(i, ox, cy, ow, ch);
        n++;
        cy += ch + OS_OVERLAY_GAP;
    }
    if (save) g_overlay_saved_n = n;
}

static void overlay_restore_canvas(void)
{
    for (int k = 0; k < g_overlay_saved_n; k++) {
        int x = g_overlay_saved_rect[k].x, y = g_overlay_saved_rect[k].y;
        int w = g_overlay_saved_rect[k].w, h = g_overlay_saved_rect[k].h;
        for (int r = 0; r < h; r++)
            memcpy(g_canvas + (size_t)(y + r) * g_canvas_w + x,
                   g_overlay_saved[k] + (size_t)r * w, (size_t)w * 2);
    }
    g_overlay_saved_n = 0;
}

/* Input routing: 1 = down, 2 = move, 0 = up. Returns non-zero when the
 * overlay consumed the touch, so the app never sees it. */
int qeaf_host_overlay_touch(int x, int y, int phase)
{
    if (phase == 1) {
        for (int i = 0; i < OS_OVERLAY_MAX; i++) {
            int rx, ry, rw, rh;
            if (!g_overlays[i].used || !overlay_rect(i, &rx, &ry, &rw, &rh))
                continue;
            if (x < rx || x >= rx + rw || y < ry || y >= ry + rh) continue;
            g_overlay_touch_id = i;
            g_overlay_touch_y0 = y;
            return 1;
        }
        return 0;
    }
    if (g_overlay_touch_id < 0) return 0;
    if (phase == 2) {
        if (y < g_overlay_touch_y0 - 40) {
            memset(&g_overlays[g_overlay_touch_id], 0,
                   sizeof(g_overlays[0]));
            g_overlay_touch_id = -1;
            g_dirty = 1;
        }
        return 1;
    }
    int i = g_overlay_touch_id;
    g_overlay_touch_id = -1;
    if (i < 0 || !g_overlays[i].used) return 1;
    os_overlay_t *o = &g_overlays[i];
    int rx, ry, rw, rh;
    overlay_rect(i, &rx, &ry, &rw, &rh);
    if (o->expanded && (o->flags & QEAF_OVERLAY_CANCELLABLE) &&
        x >= rx + rw - 88 && x < rx + rw - 16 && y >= ry + 16 && y < ry + 46) {
        o->actions |= QEAF_OVERLAY_ACTION_CANCEL;
        memset(o, 0, sizeof(*o));
    } else {
        o->expanded = !o->expanded;
    }
    g_dirty = 1;
    return 1;
}

/* ---------- ABI v11: OS-brokered PCM audio service ----------
 * A module is freestanding and never opens /dev/snd. nova-audiod owns the
 * sm6150 LPASS/ADSP card (WCD9375 + TAS2563); each playback/capture stream is
 * a non-blocking Unix socket to /run/nova/audio.sock and controls use short
 * request/reply connections. Permission bits are checked on every call.
 * Streams close on qeaf_host_audio_reset() at exit/handoff so the next app
 * can open the device. */
#define QEAF_AUDIO_SLOTS ((int)QEAF_AUDIO_MAX_STREAMS)

typedef struct {
    int used;
    int fd;
    uint32_t direction;
    uint32_t rate;
    uint32_t channels;
    size_t frame_bytes;
} qeaf_audio_slot_t;

static qeaf_audio_slot_t g_audio[QEAF_AUDIO_SLOTS];

static void audio_close_slot(qeaf_audio_slot_t *s)
{
    if (s == NULL) return;
    if (s->used && s->fd >= 0) close(s->fd);
    memset(s, 0, sizeof(*s));
    s->fd = -1;
}

void qeaf_host_audio_reset(void)
{
    for (int i = 0; i < QEAF_AUDIO_SLOTS; i++)
        audio_close_slot(&g_audio[i]);
}

static int audio_has_any_perm(void)
{
    return (g_granted & (QEAF_PERM_AUDIO_PLAYBACK | QEAF_PERM_AUDIO_CAPTURE))
           != 0u;
}

static const char *audio_socket_path(void)
{
    const char *p = getenv("NOVA_AUDIO_SOCKET");
    return (p != NULL && p[0] != 0) ? p : "/run/nova/audio.sock";
}

/* Connects to nova-audiod with a 10 s control timeout (routing can update
 * dozens of mixer controls on the real WCD9375/LPASS card). */
static int audio_connect(void)
{
    const char *path = audio_socket_path();
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(sa.sun_path)) {
        close(fd);
        return -1;
    }
    strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static int audio_send_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int audio_recv_line(int fd, char *out, size_t cap)
{
    if (out == NULL || cap < 2) return -1;
    size_t n = 0;
    for (;;) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r == 0) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (c == '\n') break;
        if (c == '\r') continue;
        if (n + 1 >= cap) return -1;
        out[n++] = c;
    }
    out[n] = 0;
    return n > 0 ? (int)n : -1;
}

/* Returns 0 for an OK line, the numeric ERR code, or -1 for a malformed
 * line; sets *payload to the text after "OK " when non-NULL. */
static int audio_reply_code(const char *line, const char **payload)
{
    if (strncmp(line, "OK", 2) == 0 && (line[2] == 0 || line[2] == ' ')) {
        if (payload != NULL) {
            const char *p = line + 2;
            if (*p == ' ') p++;
            *payload = p;
        }
        return 0;
    }
    if (strncmp(line, "ERR", 3) == 0) {
        const char *p = line + 3;
        while (*p == ' ') p++;
        char *end = NULL;
        long code = strtol(p, &end, 10);
        if (end != p && code < 0 && code >= -64) return (int)code;
        return QEAF_AUDIO_ERR_GENERIC;
    }
    return QEAF_AUDIO_ERR_GENERIC;
}

static int audio_control(const char *cmd, char *payload, size_t cap)
{
    int fd = audio_connect();
    if (fd < 0) return QEAF_AUDIO_ERR_NOT_READY;
    char line[512];
    int rc = QEAF_AUDIO_ERR_IO;
    if (audio_send_all(fd, cmd, strlen(cmd)) == 0 &&
        audio_send_all(fd, "\n", 1) == 0 &&
        audio_recv_line(fd, line, sizeof(line)) > 0) {
        const char *p = NULL;
        rc = audio_reply_code(line, &p);
        if (rc == 0 && payload != NULL && cap > 0)
            snprintf(payload, cap, "%s", p != NULL ? p : "");
    }
    close(fd);
    return rc;
}

static int QEAF_APP_CALL api_audio_open(uint32_t direction, uint32_t rate,
                                        uint32_t channels)
{
    if (direction == QEAF_AUDIO_PLAYBACK) {
        if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK))
            return QEAF_AUDIO_ERR_PERM;
    } else if (direction == QEAF_AUDIO_CAPTURE) {
        if (!(g_granted & QEAF_PERM_AUDIO_CAPTURE))
            return QEAF_AUDIO_ERR_PERM;
    } else {
        return QEAF_AUDIO_ERR_ARG;
    }
    if (rate < QEAF_AUDIO_RATE_MIN || rate > QEAF_AUDIO_RATE_MAX ||
        channels < QEAF_AUDIO_CHANNELS_MIN ||
        channels > QEAF_AUDIO_CHANNELS_MAX)
        return QEAF_AUDIO_ERR_ARG;

    int slot = -1;
    for (int i = 0; i < QEAF_AUDIO_SLOTS; i++) {
        if (!g_audio[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_AUDIO_ERR_LIMIT;

    int fd = audio_connect();
    if (fd < 0) return QEAF_AUDIO_ERR_NOT_READY;
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "OPEN %s %u %u\n",
             direction == QEAF_AUDIO_PLAYBACK ? "playback" : "capture",
             rate, channels);
    char line[128];
    if (audio_send_all(fd, cmd, strlen(cmd)) != 0 ||
        audio_recv_line(fd, line, sizeof(line)) <= 0) {
        close(fd);
        return QEAF_AUDIO_ERR_IO;
    }
    int rc = audio_reply_code(line, NULL);
    if (rc != 0) {
        close(fd);
        return rc;
    }
    /* Stream I/O is non-blocking and must not inherit the control timeout. */
    struct timeval zero;
    memset(&zero, 0, sizeof(zero));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof(zero));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &zero, sizeof(zero));
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    qeaf_audio_slot_t *s = &g_audio[slot];
    s->used = 1;
    s->fd = fd;
    s->direction = direction;
    s->rate = rate;
    s->channels = channels;
    s->frame_bytes = (size_t)channels * 2u;
    return slot + 1;
}

static int QEAF_APP_CALL api_audio_write(int stream, const void *pcm,
                                         size_t bytes)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > QEAF_AUDIO_SLOTS) return QEAF_AUDIO_ERR_ID;
    qeaf_audio_slot_t *s = &g_audio[stream - 1];
    if (!s->used || s->direction != QEAF_AUDIO_PLAYBACK)
        return QEAF_AUDIO_ERR_ID;
    if (bytes == 0) return 0;
    if (pcm == NULL) return QEAF_AUDIO_ERR_ARG;
    size_t limit = (QEAF_AUDIO_MAX_IO / s->frame_bytes) * s->frame_bytes;
    if (bytes > limit) bytes = limit;
    if (bytes == 0 || bytes % s->frame_bytes != 0)
        return QEAF_AUDIO_ERR_ARG;
    ssize_t n = send(s->fd, pcm, bytes, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n >= 0) return (int)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return QEAF_AUDIO_ERR_AGAIN;
    audio_close_slot(s);
    return QEAF_AUDIO_ERR_IO;
}

static int QEAF_APP_CALL api_audio_read(int stream, void *pcm, size_t cap)
{
    if (!(g_granted & QEAF_PERM_AUDIO_CAPTURE)) return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > QEAF_AUDIO_SLOTS) return QEAF_AUDIO_ERR_ID;
    qeaf_audio_slot_t *s = &g_audio[stream - 1];
    if (!s->used || s->direction != QEAF_AUDIO_CAPTURE)
        return QEAF_AUDIO_ERR_ID;
    if (pcm == NULL) return QEAF_AUDIO_ERR_ARG;
    cap = (cap / s->frame_bytes) * s->frame_bytes;
    size_t limit = (QEAF_AUDIO_MAX_IO / s->frame_bytes) * s->frame_bytes;
    if (cap > limit) cap = limit;
    if (cap == 0) return QEAF_AUDIO_ERR_ARG;
    ssize_t n = recv(s->fd, pcm, cap, MSG_DONTWAIT);
    if (n > 0) return (int)n;
    if (n == 0) {
        audio_close_slot(s);
        return QEAF_AUDIO_ERR_STATE;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return QEAF_AUDIO_ERR_AGAIN;
    audio_close_slot(s);
    return QEAF_AUDIO_ERR_IO;
}

static int QEAF_APP_CALL api_audio_close(int stream)
{
    if (!audio_has_any_perm()) return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > QEAF_AUDIO_SLOTS) return QEAF_AUDIO_ERR_ID;
    qeaf_audio_slot_t *s = &g_audio[stream - 1];
    if (!s->used) return QEAF_AUDIO_ERR_ID;
    if (s->direction == QEAF_AUDIO_PLAYBACK &&
        !(g_granted & QEAF_PERM_AUDIO_PLAYBACK))
        return QEAF_AUDIO_ERR_PERM;
    if (s->direction == QEAF_AUDIO_CAPTURE &&
        !(g_granted & QEAF_PERM_AUDIO_CAPTURE))
        return QEAF_AUDIO_ERR_PERM;
    audio_close_slot(s);
    return 0;
}

static int QEAF_APP_CALL api_audio_set_volume(uint32_t level)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    if (level > 100u) return QEAF_AUDIO_ERR_ARG;
    char cmd[48];
    snprintf(cmd, sizeof(cmd), "VOLUME SET %u", level);
    return audio_control(cmd, NULL, 0);
}

static int QEAF_APP_CALL api_audio_get_volume(void)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    char payload[64];
    int rc = audio_control("VOLUME GET", payload, sizeof(payload));
    if (rc != 0) return rc;
    char *end = NULL;
    long v = strtol(payload, &end, 10);
    if (end == payload || v < 0 || v > 100 || (end != NULL && *end != 0))
        return QEAF_AUDIO_ERR_GENERIC;
    return (int)v;
}

static int QEAF_APP_CALL api_audio_set_route(uint32_t route)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    static const char *names[] = { "auto", "speaker", "headphone", "mic",
                                   "voice" };
    if (route >= sizeof(names) / sizeof(names[0])) return QEAF_AUDIO_ERR_ARG;
    char cmd[48];
    snprintf(cmd, sizeof(cmd), "ROUTE %s", names[route]);
    return audio_control(cmd, NULL, 0);
}

static int QEAF_APP_CALL api_audio_status(char *out, size_t cap)
{
    if (!audio_has_any_perm()) return QEAF_AUDIO_ERR_PERM;
    if (out == NULL || cap == 0) return QEAF_AUDIO_ERR_ARG;
    char payload[256];
    int rc = audio_control("STATUS", payload, sizeof(payload));
    if (rc != 0) return rc;
    snprintf(out, cap, "%s", payload);
    return (int)strlen(out);
}

static const qeaf_app_api_v6 g_api_v6 = {
    sizeof(qeaf_app_api_v6),
    VQEAF_APP_API_V6_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
};

static const qeaf_app_api_v7 g_api_v7 = {
    sizeof(qeaf_app_api_v7),
    VQEAF_APP_API_V7_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
    api_write_file,
    api_list_dir,
    api_remove_file,
    api_now_ms,
};

static const qeaf_app_api_v8 g_api_v8 = {
    sizeof(qeaf_app_api_v8),
    VQEAF_APP_API_V8_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
    api_write_file,
    api_list_dir,
    api_remove_file,
    api_now_ms,
    api_clip_set_text,
    api_clip_set_uri,
    api_clip_set_file,
    api_clip_peek,
    api_clip_count,
    api_clip_clear,
    api_ime_request,
    api_ime_poll,
    api_ime_cancel,
    api_font_scale_percent,
};

static const qeaf_app_api_v9 g_api_v9 = {
    sizeof(qeaf_app_api_v9),
    VQEAF_APP_API_V9_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
    api_write_file,
    api_list_dir,
    api_remove_file,
    api_now_ms,
    api_clip_set_text,
    api_clip_set_uri,
    api_clip_set_file,
    api_clip_peek,
    api_clip_count,
    api_clip_clear,
    api_ime_request,
    api_ime_poll,
    api_ime_cancel,
    api_font_scale_percent,
    api_net_resolve,
    api_net_open,
    api_net_state,
    api_net_send,
    api_net_recv,
    api_net_close,
};

static const qeaf_app_api_v10 g_api_v10 = {
    sizeof(qeaf_app_api_v10),
    VQEAF_APP_API_V10_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
    api_write_file,
    api_list_dir,
    api_remove_file,
    api_now_ms,
    api_clip_set_text,
    api_clip_set_uri,
    api_clip_set_file,
    api_clip_peek,
    api_clip_count,
    api_clip_clear,
    api_ime_request,
    api_ime_poll,
    api_ime_cancel,
    api_font_scale_percent,
    api_net_resolve,
    api_net_open,
    api_net_state,
    api_net_send,
    api_net_recv,
    api_net_close,
    api_overlay_show,
    api_overlay_update,
    api_overlay_hide,
    api_overlay_poll,
};

static const qeaf_app_api_v11 g_api_v11 = {
    sizeof(qeaf_app_api_v11),
    VQEAF_APP_API_V11_VERSION,
    api_log_utf8,
    api_draw_text,
    api_request_permission,
    api_read_file,
    api_free,
    api_blit_pixels,
    api_read_file_part,
    api_draw_text_weighted,
    api_layout_split_weighted,
    api_measure_text,
    api_draw_text_ex,
    api_fill_rounded_rect,
    api_draw_elevation,
    api_write_file,
    api_list_dir,
    api_remove_file,
    api_now_ms,
    api_clip_set_text,
    api_clip_set_uri,
    api_clip_set_file,
    api_clip_peek,
    api_clip_count,
    api_clip_clear,
    api_ime_request,
    api_ime_poll,
    api_ime_cancel,
    api_font_scale_percent,
    api_net_resolve,
    api_net_open,
    api_net_state,
    api_net_send,
    api_net_recv,
    api_net_close,
    api_overlay_show,
    api_overlay_update,
    api_overlay_hide,
    api_overlay_poll,
    api_audio_open,
    api_audio_write,
    api_audio_read,
    api_audio_close,
    api_audio_set_volume,
    api_audio_get_volume,
    api_audio_set_route,
    api_audio_status,
};

const qeaf_app_api_v6 *qeaf_host_api_v6(void)
{
    return &g_api_v6;
}

const qeaf_app_api_v7 *qeaf_host_api_v7(void)
{
    return &g_api_v7;
}

const qeaf_app_api_v8 *qeaf_host_api_v8(void)
{
    return &g_api_v8;
}

const qeaf_app_api_v9 *qeaf_host_api_v9(void)
{
    return &g_api_v9;
}

const qeaf_app_api_v10 *qeaf_host_api_v10(void)
{
    return &g_api_v10;
}

const qeaf_app_api_v11 *qeaf_host_api_v11(void)
{
    return &g_api_v11;
}

/* ---------- v12: OS-owned GPU service (Turnip/KGSL) ---------- */
#if defined(QEAF_HAVE_VULKAN)
static struct {
    int tried, ok;
    VkInstance inst;
    PFN_vkGetInstanceProcAddr gipa;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties props;
    VkDevice dev;
    VkQueue queue;
    uint32_t qf;
    VkCommandPool pool;
} g_vk;

static int vk_init(void)
{
    if (g_vk.tried)
        return g_vk.ok;
    g_vk.tried = 1;
    void *h = dlopen("/usr/lib/libvulkan_freedreno.so", RTLD_NOW | RTLD_LOCAL);
    if (h == NULL)
        return 0;
    PFN_vkGetInstanceProcAddr gipa =
        (PFN_vkGetInstanceProcAddr)dlsym(h, "vk_icdGetInstanceProcAddr");
    if (gipa == NULL)
        gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (gipa == NULL)
        return 0;
    g_vk.gipa = gipa;
    VkApplicationInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    ai.pApplicationName = "qeaf-gpu";
    ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &ai;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    if (create == NULL || create(&ci, NULL, &g_vk.inst) != VK_SUCCESS)
        return 0;
    PFN_vkEnumeratePhysicalDevices epd = (PFN_vkEnumeratePhysicalDevices)
        gipa(g_vk.inst, "vkEnumeratePhysicalDevices");
    uint32_t n = 1;
    if (epd == NULL || epd(g_vk.inst, &n, &g_vk.phys) != VK_SUCCESS || n == 0)
        return 0;
    PFN_vkGetPhysicalDeviceProperties gpp = (PFN_vkGetPhysicalDeviceProperties)
        gipa(g_vk.inst, "vkGetPhysicalDeviceProperties");
    gpp(g_vk.phys, &g_vk.props);
    PFN_vkGetPhysicalDeviceQueueFamilyProperties gqf =
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)
            gipa(g_vk.inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t qn = 0;
    gqf(g_vk.phys, &qn, NULL);
    VkQueueFamilyProperties qp[8];
    if (qn > 8)
        qn = 8;
    gqf(g_vk.phys, &qn, qp);
    g_vk.qf = ~0u;
    for (uint32_t i = 0; i < qn; i++)
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            g_vk.qf = i;
            break;
        }
    if (g_vk.qf == ~0u)
        return 0;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci;
    memset(&qci, 0, sizeof(qci));
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = g_vk.qf;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    PFN_vkCreateDevice create_dev = (PFN_vkCreateDevice)
        gipa(g_vk.inst, "vkCreateDevice");
    if (create_dev == NULL ||
        create_dev(g_vk.phys, &dci, NULL, &g_vk.dev) != VK_SUCCESS)
        return 0;
    PFN_vkGetDeviceQueue gq = (PFN_vkGetDeviceQueue)
        gipa(g_vk.inst, "vkGetDeviceQueue");
    gq(g_vk.dev, g_vk.qf, 0, &g_vk.queue);
    VkCommandPoolCreateInfo pci;
    memset(&pci, 0, sizeof(pci));
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.queueFamilyIndex = g_vk.qf;
    PFN_vkCreateCommandPool ccp = (PFN_vkCreateCommandPool)
        gipa(g_vk.inst, "vkCreateCommandPool");
    if (ccp == NULL || ccp(g_vk.dev, &pci, NULL, &g_vk.pool) != VK_SUCCESS)
        return 0;
    g_vk.ok = 1;
    return 1;
}
#else
static int vk_init(void) { return 0; }
#endif

static int api_gpu_info(qeaf_gpu_info_t *out)
{
    if (!out || out->size < sizeof(*out))
        return QEAF_GPU_ERR_ARG;
    if (!(g_granted & QEAF_PERM_GPU_USE))
        return QEAF_GPU_ERR_PERM;
    /* Preferred path: the dynamic-musl helper owns the GPU (works with the
     * static runtime). Falls back to the in-process Turnip path below when
     * the helper is not shipped. */
    {
        char ipc_reply[192];
        if (qeaf_gpu_ipc_request("INFO", ipc_reply, sizeof(ipc_reply)) == 0) {
            memset(out, 0, sizeof(*out));
            out->size = sizeof(*out);
            unsigned vendor = 0, api_v = 0, drv_v = 0;
            char name[64] = "";
            if (sscanf(ipc_reply, "OK %u %u %u %63[^\n]", &vendor, &api_v,
                       &drv_v, name) >= 3) {
                out->vendor_id = vendor;
                out->api_version = api_v;
                out->driver_version = drv_v;
                snprintf(out->device_name, sizeof(out->device_name), "%s", name);
                snprintf(out->driver_name, sizeof(out->driver_name), "Turnip/KGSL");
            }
            return 0;
        }
    }
    if (!vk_init())
        return QEAF_GPU_ERR_UNSUPPORTED;
    memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
#if defined(QEAF_HAVE_VULKAN)
    out->vendor_id = g_vk.props.vendorID;
    out->device_id = g_vk.props.deviceID;
    out->api_version = g_vk.props.apiVersion;
    out->driver_version = g_vk.props.driverVersion;
    snprintf(out->device_name, sizeof(out->device_name), "%s",
             g_vk.props.deviceName);
    snprintf(out->driver_name, sizeof(out->driver_name), "Turnip/KGSL");
#endif
    return 0;
}

static int api_gpu_fill_test(uint32_t size, uint32_t pattern, uint32_t *out_first)
{
    if (out_first)
        *out_first = 0;
    if (!(g_granted & QEAF_PERM_GPU_USE))
        return QEAF_GPU_ERR_PERM;
    {
        char ipc_cmd[96], ipc_reply[128];
        snprintf(ipc_cmd, sizeof(ipc_cmd), "FILL %u %u", size, pattern);
        if (qeaf_gpu_ipc_request(ipc_cmd, ipc_reply, sizeof(ipc_reply)) == 0) {
            unsigned first = 0;
            if (sscanf(ipc_reply, "OK 0x%x", &first) == 1 && out_first)
                *out_first = first;
            return 0;
        }
    }
    if (!vk_init())
        return QEAF_GPU_ERR_UNSUPPORTED;
#if defined(QEAF_HAVE_VULKAN)
    if (size < 4)
        size = 4;
    if (size > 1024 * 1024)
        return QEAF_GPU_ERR_LIMIT;
    size &= ~3u;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_vk.gipa(g_vk.inst, "vkGetDeviceProcAddr");
    if (gdpa == NULL)
        return QEAF_GPU_ERR_UNSUPPORTED;
    PFN_vkGetPhysicalDeviceMemoryProperties gpmp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)
            g_vk.gipa(g_vk.inst, "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkCreateBuffer cb = (PFN_vkCreateBuffer)gdpa(g_vk.dev, "vkCreateBuffer");
    PFN_vkGetBufferMemoryRequirements gbmr = (PFN_vkGetBufferMemoryRequirements)
        gdpa(g_vk.dev, "vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory am = (PFN_vkAllocateMemory)gdpa(g_vk.dev, "vkAllocateMemory");
    PFN_vkBindBufferMemory bbm = (PFN_vkBindBufferMemory)
        gdpa(g_vk.dev, "vkBindBufferMemory");
    PFN_vkAllocateCommandBuffers acb = (PFN_vkAllocateCommandBuffers)
        gdpa(g_vk.dev, "vkAllocateCommandBuffers");
    PFN_vkBeginCommandBuffer bcb = (PFN_vkBeginCommandBuffer)
        gdpa(g_vk.dev, "vkBeginCommandBuffer");
    PFN_vkCmdFillBuffer cfb = (PFN_vkCmdFillBuffer)gdpa(g_vk.dev, "vkCmdFillBuffer");
    PFN_vkEndCommandBuffer ecb = (PFN_vkEndCommandBuffer)
        gdpa(g_vk.dev, "vkEndCommandBuffer");
    PFN_vkCreateFence cf = (PFN_vkCreateFence)gdpa(g_vk.dev, "vkCreateFence");
    PFN_vkQueueSubmit qs = (PFN_vkQueueSubmit)gdpa(g_vk.dev, "vkQueueSubmit");
    PFN_vkWaitForFences wff = (PFN_vkWaitForFences)gdpa(g_vk.dev, "vkWaitForFences");
    PFN_vkMapMemory mm = (PFN_vkMapMemory)gdpa(g_vk.dev, "vkMapMemory");
    PFN_vkUnmapMemory um = (PFN_vkUnmapMemory)gdpa(g_vk.dev, "vkUnmapMemory");
    PFN_vkDestroyFence df = (PFN_vkDestroyFence)gdpa(g_vk.dev, "vkDestroyFence");
    PFN_vkFreeCommandBuffers fcb = (PFN_vkFreeCommandBuffers)
        gdpa(g_vk.dev, "vkFreeCommandBuffers");
    PFN_vkDestroyBuffer db = (PFN_vkDestroyBuffer)gdpa(g_vk.dev, "vkDestroyBuffer");
    PFN_vkFreeMemory fm = (PFN_vkFreeMemory)gdpa(g_vk.dev, "vkFreeMemory");
    if (!cb || !gbmr || !am || !bbm || !acb || !bcb || !cfb || !ecb || !cf ||
        !qs || !wff || !mm || !um || !gpmp)
        return QEAF_GPU_ERR_UNSUPPORTED;

    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buf = VK_NULL_HANDLE;
    if (cb(g_vk.dev, &bci, NULL, &buf) != VK_SUCCESS)
        return QEAF_GPU_ERR_IO;
    VkMemoryRequirements mr;
    gbmr(g_vk.dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    gpmp(g_vk.phys, &mp);
    int mt = -1;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if (!(mr.memoryTypeBits & (1u << i)))
            continue;
        VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        if ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            mt = (int)i;
            break;
        }
        if (mt < 0 && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            mt = (int)i;
    }
    if (mt < 0)
        return QEAF_GPU_ERR_UNSUPPORTED;
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (am(g_vk.dev, &mai, NULL, &mem) != VK_SUCCESS)
        return QEAF_GPU_ERR_IO;
    bbm(g_vk.dev, buf, mem, 0);
    VkCommandBufferAllocateInfo cbi;
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = g_vk.pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    acb(g_vk.dev, &cbi, &cmd);
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bcb(cmd, &bi);
    cfb(cmd, buf, 0, size, pattern);
    ecb(cmd);
    VkFenceCreateInfo fci;
    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    cf(g_vk.dev, &fci, NULL, &fence);
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    int rc = QEAF_GPU_ERR_IO;
    if (qs(g_vk.queue, 1, &si, fence) == VK_SUCCESS &&
        wff(g_vk.dev, 1, &fence, VK_TRUE, 2000000000ull) == VK_SUCCESS) {
        void *map = NULL;
        if (mm(g_vk.dev, mem, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS) {
            if (out_first)
                *out_first = *(const uint32_t *)map;
            um(g_vk.dev, mem);
            rc = 0;
        }
    }
    if (df) df(g_vk.dev, fence, NULL);
    if (fcb) fcb(g_vk.dev, g_vk.pool, 1, &cmd);
    if (db) db(g_vk.dev, buf, NULL);
    if (fm) fm(g_vk.dev, mem, NULL);
    return rc;
#else
    (void)size;
    (void)pattern;
    return QEAF_GPU_ERR_UNSUPPORTED;
#endif
}

static qeaf_app_api_v12 g_api_v12 = {
    .size = sizeof(qeaf_app_api_v12),
    .abi_version = VQEAF_APP_API_V12_VERSION,
    .gpu_info = api_gpu_info,
    .gpu_fill_test = api_gpu_fill_test,
};

const qeaf_app_api_v12 *qeaf_host_api_v12(void)
{
    static int done;
    if (!done) {
        done = 1;
        memcpy(&g_api_v12, &g_api_v11, sizeof(g_api_v11));
        g_api_v12.size = sizeof(qeaf_app_api_v12);
        g_api_v12.abi_version = VQEAF_APP_API_V12_VERSION;
        g_api_v12.gpu_info = api_gpu_info;
        g_api_v12.gpu_fill_test = api_gpu_fill_test;
    }
    return &g_api_v12;
}

/* ---------- presentation ---------- */

/* Full-bleed, like the shell: the QEAPP canvas is 720x1560 and the panel is
 * 1080x2340 (exactly 1.5x), so reserving the status bar and home indicator
 * here only shrank every app. Those system strips are painted on top of the
 * app, not cut out of it. Mismatched canvases are still letterboxed. */
static void canvas_view(int fw, int fh, int *ox, int *oy, int *vw, int *vh)
{
    *vw = fw;
    *vh = (int)((int64_t)g_canvas_h * fw / g_canvas_w);
    if (*vh > fh) {
        *vh = fh;
        *vw = (int)((int64_t)g_canvas_w * fh / g_canvas_h);
    }
    if (*vw < 1) *vw = 1;
    if (*vh < 1) *vh = 1;
    *ox = (fw - *vw) / 2;
    *oy = (fh - *vh) / 2;
}

/* Largest side the canvas or the panel can take (2340 on violet). */
#define PRESENT_MAX_DIM 2400

/* dx -> source column, dy -> source row. Rebuilt only when the canvas or the
 * panel geometry changes, so the 1.5x path costs one table lookup per pixel
 * instead of a 64-bit division. */
static int g_map_x[PRESENT_MAX_DIM];
static int g_map_y[PRESENT_MAX_DIM];
static int g_map_vw, g_map_vh, g_map_cw, g_map_ch, g_map_fw, g_map_fh;

static int present_maps_dirty(const struct nv_fb *fb, int vw, int vh)
{
    return g_map_vw != vw || g_map_vh != vh || g_map_cw != g_canvas_w ||
           g_map_ch != g_canvas_h || g_map_fw != fb->w || g_map_fh != fb->h;
}

static void present_maps_build(const struct nv_fb *fb, int vw, int vh)
{
    for (int dx = 0; dx < vw; dx++) {
        int sx = (int)((int64_t)dx * g_canvas_w / vw);
        g_map_x[dx] = sx >= g_canvas_w ? g_canvas_w - 1 : sx;
    }
    for (int dy = 0; dy < vh; dy++) {
        int sy = (int)((int64_t)dy * g_canvas_h / vh);
        g_map_y[dy] = sy >= g_canvas_h ? g_canvas_h - 1 : sy;
    }
    g_map_vw = vw;
    g_map_vh = vh;
    g_map_cw = g_canvas_w;
    g_map_ch = g_canvas_h;
    g_map_fw = fb->w;
    g_map_fh = fb->h;
}

/* The letterbox bands are the only pixels present() has to erase: the scaled
 * canvas overwrites every other pixel. Erasing them again on a buffer that
 * already holds them is wasted bandwidth, and a second scanout buffer (page
 * flip) needs its own erase, so both are remembered per buffer pointer. */
struct present_clear {
    uint8_t *mem;
    int w, h, vw, vh, ox, oy;
};
static struct present_clear g_clear[2];
static int g_clear_next;

static void present_clear_borders(const struct nv_fb *fb, int ox, int oy,
                                  int vw, int vh)
{
    if (ox <= 0 && oy <= 0 && vw >= fb->w && vh >= fb->h) return;
    for (int i = 0; i < 2; i++) {
        const struct present_clear *c = &g_clear[i];
        if (c->mem == fb->mem && c->w == fb->w && c->h == fb->h &&
            c->vw == vw && c->vh == vh && c->ox == ox && c->oy == oy)
            return;
    }
    size_t bpp = fb->rgb565 ? 2 : 4;
    for (int dy = 0; dy < fb->h; dy++) {
        uint8_t *row = fb->mem + (size_t)dy * fb->stride;
        if (dy >= oy && dy < oy + vh) {
            if (ox > 0) memset(row, 0, (size_t)ox * bpp);
            int right = fb->w - (ox + vw);
            if (right > 0)
                memset(row + (size_t)(ox + vw) * bpp, 0, (size_t)right * bpp);
        } else {
            memset(row, 0, (size_t)fb->w * bpp);
        }
    }
    g_clear[g_clear_next & 1] =
        (struct present_clear){ fb->mem, fb->w, fb->h, vw, vh, ox, oy };
    g_clear_next++;
}

#if QEAF_PRESENT_NEON
/* Eight RGB565 pixels -> eight XRGB8888 pixels in one go. */
static inline void present_xrgb8(uint32_t *dst, uint16x8_t v)
{
    uint16x8_t r5 = vshrq_n_u16(v, 11);
    uint16x8_t g6 = vandq_u16(vshrq_n_u16(v, 5), vdupq_n_u16(0x3F));
    uint16x8_t b5 = vandq_u16(v, vdupq_n_u16(0x1F));
    uint32x4_t r8[2], g8[2], b8[2];
    for (int h = 0; h < 2; h++) {
        uint16x4_t r = h ? vget_high_u16(r5) : vget_low_u16(r5);
        uint16x4_t g = h ? vget_high_u16(g6) : vget_low_u16(g6);
        uint16x4_t b = h ? vget_high_u16(b5) : vget_low_u16(b5);
        r8[h] = vorrq_u32(vshll_n_u16(r, 3), vshrq_n_u32(vmovl_u16(r), 2));
        g8[h] = vorrq_u32(vshll_n_u16(g, 2), vshrq_n_u32(vmovl_u16(g), 4));
        b8[h] = vorrq_u32(vshll_n_u16(b, 3), vshrq_n_u32(vmovl_u16(b), 2));
        vst1q_u32(dst + h * 4,
                  vorrq_u32(vdupq_n_u32(0xFF000000u),
                            vorrq_u32(vorrq_u32(vshlq_n_u32(r8[h], 16),
                                                vshlq_n_u32(g8[h], 8)),
                                      b8[h])));
    }
}
#endif

/* One canvas row -> `n` XRGB8888 pixels. `map` is NULL when the canvas is
 * already 1:1 with the panel, which lets the loader read the row directly. */
static void present_row_xrgb(uint32_t *dst, const uint16_t *src, int n,
                             const int *map)
{
    int i = 0;
#if QEAF_PRESENT_NEON
    for (; i + 8 <= n; i += 8) {
        uint16x8_t v;
        if (map != NULL) {
            uint16_t gather[8];
            for (int k = 0; k < 8; k++) gather[k] = src[map[i + k]];
            v = vld1q_u16(gather);
        } else {
            v = vld1q_u16(src + i);
        }
        present_xrgb8(dst + i, v);
    }
#endif
    for (; i < n; i++) {
        uint16_t v = src[map != NULL ? map[i] : i];
        uint32_t r5 = (v >> 11) & 0x1F, g6 = (v >> 5) & 0x3F, b5 = v & 0x1F;
        dst[i] = 0xFF000000u | (((r5 << 3) | (r5 >> 2)) << 16) |
                 (((g6 << 2) | (g6 >> 4)) << 8) | ((b5 << 3) | (b5 >> 2));
    }
}

void qeaf_host_present(void)
{
    uint64_t t_all = qeaf_perf_us();
    const struct nv_fb *fb = nv_fb();
    if (fb == NULL || fb->mem == NULL || fb->w <= 0 || fb->h <= 0) return;
    int ox, oy, vw, vh;
    canvas_view(fb->w, fb->h, &ox, &oy, &vw, &vh);
    /* System overlay sits above the app canvas and below the IME. */
    int draw_overlay = !qeaf_host_ime_active();
    if (draw_overlay) overlay_draw_canvas(1);
    uint64_t t0 = qeaf_perf_us();
    present_clear_borders(fb, ox, oy, vw, vh);
    qeaf_pm_add(&pm_host[1], qeaf_perf_us() - t0);

    t0 = qeaf_perf_us();
    int one_to_one = (vw == g_canvas_w && vh == g_canvas_h);
    if (!one_to_one && present_maps_dirty(fb, vw, vh))
        present_maps_build(fb, vw, vh);
    const int *map_x = one_to_one ? NULL : g_map_x;
    /* Vertical upscaling reuses each source row for several output rows:
     * convert once and memcpy the repeats (no visual change). */
    static uint32_t row_cache_x[2048];
    static uint16_t row_cache_565[2048];
    int cached_sy = -1;
    int cache_ok = vw > 0 && vw <= (int)(sizeof(row_cache_x) / sizeof(row_cache_x[0]));
    for (int dy = 0; dy < vh; dy++) {
        int sy = one_to_one ? dy : g_map_y[dy];
        uint8_t *row = fb->mem + (size_t)(oy + dy) * fb->stride;
        if (cache_ok && sy == cached_sy) {
            if (fb->rgb565)
                memcpy((uint16_t *)row + ox, row_cache_565, (size_t)vw * 2);
            else
                memcpy((uint32_t *)row + ox, row_cache_x, (size_t)vw * 4);
            continue;
        }
        const uint16_t *src = g_canvas + (size_t)sy * g_canvas_w;
        if (fb->rgb565) {
            uint16_t *dst = (uint16_t *)row + ox;
            for (int dx = 0; dx < vw; dx++)
                dst[dx] = src[map_x != NULL ? map_x[dx] : dx];
            if (cache_ok)
                memcpy(row_cache_565, dst, (size_t)vw * 2);
        } else {
            present_row_xrgb((uint32_t *)row + ox, src, vw, map_x);
            if (cache_ok)
                memcpy(row_cache_x, (uint32_t *)row + ox, (size_t)vw * 4);
        }
        cached_sy = sy;
    }
    if (draw_overlay) overlay_restore_canvas();
    qeaf_pm_add(&pm_host[2], qeaf_perf_us() - t0);

    /* System status bar lives in the reserved top band, above the app, unless
     * the manifest asked for fullscreen: the app then owns those pixels and
     * only the Home Indicator, HUD and IME are drawn over it. */
    t0 = qeaf_perf_us();
    int top = g_fullscreen ? 0 : nv_status_height();
    if (top > fb->h) top = fb->h;
    if (top > 0) {
        nv_fill(0, 0, fb->w, top, NV_BG);
        /* The status sources (battery, thermal, radios) change slowly, so
         * sample them at most once a second and repaint the cached values
         * every frame: the bar itself must still land on whichever buffer is
         * being drawn. */
        static struct nv_status_info g_si;
        static uint64_t g_si_ms;
        uint64_t si_now = qeaf_perf_us() / 1000u;
        if (g_si_ms == 0 || si_now - g_si_ms >= 1000u) {
            nv_status_collect(&g_si);
            g_si_ms = si_now;
        }
        nv_status_bar(&g_si, NV_TEXT, NV_DIM);
    }
    qeaf_pm_add(&pm_host[3], qeaf_perf_us() - t0);

    if (qeaf_host_ime_active()) {
        struct kb_geo g;
        kb_layout(g_kb_page, 0, 1, &g);
        if (g_kb_clip_open) {
            kb_clip_draw(&g, g_kb_clip_offset);
        } else {
            nv_fill(0, g.y, fb->w, g.h, NV_BG);
            kb_draw_toolbar(&g, NULL);
            kb_draw(&g, g_kb_page, g_kb_shift,
                    g_ime_kind == QEAF_IME_TEXT ? g_kb_vi : 0, NULL);
            if (g_kb_voice_msg[0]) {
                char msg[80];
                snprintf(msg, sizeof(msg), "%s", g_kb_voice_msg);
                int pw = fb->w - 32;
                int py = g.y - 46;
                if (py < top + 8) py = top + 8;
                nv_rrect(16, py, pw, 38, 19, NV_PANEL2);
                int tw = nv_textw(2, msg);
                if (tw > pw - 28) {
                    int cut = (pw - 36) / 16;
                    if (cut < (int)sizeof(msg)) msg[cut > 3 ? cut : 3] = 0;
                }
                tw = nv_textw(2, msg);
                nv_text(16 + (pw - tw) / 2, py + (38 - 32) / 2, 2,
                        NV_TEXT, msg);
            }
        }
        nv_fill(0, g.y, fb->w, 2, NV_PANEL2);
    }

    nv_present();
    qeaf_pm_add(&pm_host[0], qeaf_perf_us() - t_all);
    qeaf_pm_report("qeaf_host", &pm_host_last_ms, pm_host, 4);
}

int qeaf_host_snapshot(const char *path)
{
    /* Host tests snapshot the canvas: include the OS overlay so the pill is
     * verifiable offline (present() draws and restores around the scale). */
    if (!qeaf_host_ime_active()) overlay_draw_canvas(0);
    FILE *f = fopen(path, "wb");
    if (f == NULL) return -1;
    fprintf(f, "P6\n%d %d\n255\n", g_canvas_w, g_canvas_h);
    uint8_t row[g_canvas_w * 3];
    for (int y = 0; y < g_canvas_h; y++) {
        const uint16_t *src = g_canvas + (size_t)y * g_canvas_w;
        for (int x = 0; x < g_canvas_w; x++) {
            uint16_t v = src[x];
            uint32_t r5 = (v >> 11) & 0x1F, g6 = (v >> 5) & 0x3F, b5 = v & 0x1F;
            row[x * 3 + 0] = (uint8_t)(((r5 << 3) | (r5 >> 2)) & 0xFF);
            row[x * 3 + 1] = (uint8_t)(((g6 << 2) | (g6 >> 4)) & 0xFF);
            row[x * 3 + 2] = (uint8_t)(((b5 << 3) | (b5 >> 2)) & 0xFF);
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
    return 0;
}
