/* qeaf-run: QEAF native ABI v2-v11 runtime for NovaLinux (aarch64).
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
#include <drm/drm.h>
#include <drm/drm_mode.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-gesture.h"
#include "nova-home-indicator.h"
#include "qeaf_host.h"
#include "qeaf_gpu_ipc.h"
#include "qeaf_perf.h"
#include "pkg_container.h"
#include "pkg_select.h"
#include "qen_loader.h"

#define QEAF_EXPORT_MAX 32
#define QEAF_DEFAULT_TICK_MS 16

/* Set when a v1.0 container named the payload this machine should run; the
 * legacy ZIP path leaves it empty and resolve_entry() reads manifest.json. */
static qeaf_selection_t g_selection;

static volatile sig_atomic_t g_exit;
/* Where the shell should go after we suspend: "control", "home" or
 * "recents". Empty = no handoff pending. */
static char g_handoff_dest[16];
static int g_input_allowed = 1;

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t monotonic_us(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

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
    /* Manifests/signatures are small text/JSON; this cap only prevents a
     * malformed manifest from exhausting memory (not a package size limit). */
    if (n <= 0 || n > (16 << 20)) { fclose(f); return NULL; }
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
    /* A v1.0 container already chose the payload for this hardware. */
    if (g_selection.selected && g_selection.path[0] != '\0') {
        char chosen[700];
        snprintf(chosen, sizeof(chosen), "%s/%s", dir, g_selection.path);
        if (file_exists(chosen)) {
            snprintf(out, out_len, "%s", chosen);
            return 0;
        }
    }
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

/* A manifest may opt into the 1560x720 landscape canvas. The API table stays
 * the same; only the logical canvas and the display rotation change. */
static int manifest_landscape(const char *dir)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    char *json = read_whole_text(path, NULL);
    if (json == NULL) return 0;
    char orientation[32] = "";
    int landscape = json_string(json, "orientation", orientation,
                                sizeof(orientation)) == 0 &&
                    strcmp(orientation, "landscape") == 0;
    free(json);
    return landscape;
}

/* Optional boolean manifest key. A missing key keeps the historical
 * behaviour, so every existing app manifest stays valid unchanged. */
static int manifest_flag(const char *dir, const char *key)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    char *json = read_whole_text(path, NULL);
    if (json == NULL) return 0;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    int on = 0;
    const char *p = strstr(json, pat);
    if (p != NULL) {
        p += strlen(pat);
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ':') {
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            on = strncmp(p, "true", 4) == 0 || *p == '1';
        }
    }
    free(json);
    return on;
}

static void manifest_name(const char *dir, char *out, size_t out_len)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    size_t len = 0;
    char *json = read_whole_text(path, &len);
    if (json != NULL) {
        if (json_string(json, "name", out, out_len) == 0 && out[0] != 0) {
            free(json);
            return;
        }
        free(json);
    }
    const char *base = strrchr(dir, '/');
    base = base ? base + 1 : dir;
    snprintf(out, out_len, "%s", base[0] ? base : "QEAF");
}

static int g_cleanup_armed;
static int g_cleanup_display_up;
static int g_cleanup_rotated;
static int g_cleanup_prev_rot;

/* exit() from inside a QEAF module (e.g. a game quitting through Back) skips
 * run_app()'s return path. Restore the pre-app rotation and release the
 * display/media marker here so the shell takes over upright. */
static void qeaf_exit_cleanup(void)
{
    if (!g_cleanup_armed) return;
    g_cleanup_armed = 0;
    nv_volume_set_active(NV_VOL_STREAM_MEDIA, 0);
    if (g_cleanup_display_up) {
        g_cleanup_display_up = 0;
        nv_ui_release();
    }
    if (g_cleanup_rotated) {
        g_cleanup_rotated = 0;
        nv_set_rotation(g_cleanup_prev_rot);
    }
}

static void close_display(int display_up, int rotated, int previous_rotation)
{
    (void)display_up;
    (void)rotated;
    (void)previous_rotation;
    if (g_cleanup_armed) {
        qeaf_exit_cleanup();
        return;
    }
    if (!display_up) return;
    nv_ui_release();
    if (rotated) nv_set_rotation(previous_rotation);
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

/* ---------- .vqea verification ---------- */

/* SHA-256 of a file, hex encoded. The bundle manifest names the payload hash,
 * and the device must not run a payload that does not match it. */
typedef struct {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
} sha256_t;

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t rotr32(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

static void sha256_block(sha256_t *ctx, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void sha256_init(sha256_t *ctx)
{
    static const uint32_t init[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    memcpy(ctx->h, init, sizeof(ctx->h));
    ctx->bits = 0;
    ctx->used = 0;
}

static void sha256_update(sha256_t *ctx, const uint8_t *data, size_t len)
{
    ctx->bits += (uint64_t)len * 8u;
    while (len > 0) {
        size_t take = sizeof(ctx->buf) - ctx->used;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->used, data, take);
        ctx->used += take;
        data += take;
        len -= take;
        if (ctx->used == sizeof(ctx->buf)) {
            sha256_block(ctx, ctx->buf);
            ctx->used = 0;
        }
    }
}

static void sha256_final(sha256_t *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->bits;
    uint8_t pad = 0x80;
    sha256_update(ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx->used != 56) sha256_update(ctx, &zero, 1);
    uint8_t tail[8];
    for (int i = 0; i < 8; i++) tail[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(ctx, tail, sizeof(tail));
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->h[i];
    }
}

static int sha256_file_hex(const char *path, char out[65])
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return -1;
    sha256_t ctx;
    sha256_init(&ctx);
    uint8_t buf[8192];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) sha256_update(&ctx, buf, got);
    int failed = ferror(f);
    fclose(f);
    if (failed) return -1;
    uint8_t digest[32];
    sha256_final(&ctx, digest);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    out[64] = 0;
    return 0;
}

/* The SDK writes manifest.vqea.json with a fixed shape, so a field search is
 * enough here; the device never has to parse arbitrary JSON. The search must
 * stay scoped: `asset_library.size` and `fonts[].size` are not the payload's
 * size, and `json_value()` used to pick whichever `"size"` came first. */
static const char *json_skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *json_skip_string(const char *p)
{
    if (p == NULL || *p != '"') return NULL;
    for (p++; *p; p++) {
        if (*p == '\\') {
            if (p[1] == 0) return NULL;
            p++;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

static const char *json_matching_brace(const char *open)
{
    if (open == NULL || *open != '{') return NULL;
    int depth = 0;
    for (const char *p = open; *p; ) {
        if (*p == '"') {
            p = json_skip_string(p);
            if (p == NULL) return NULL;
            continue;
        }
        if (*p == '{') depth++;
        else if (*p == '}') {
            depth--;
            if (depth == 0) return p + 1;
        }
        p++;
    }
    return NULL;
}

static int json_key_is(const char *start, const char *end, const char *key)
{
    size_t n = (size_t)(end - start);
    return n == strlen(key) && memcmp(start, key, n) == 0;
}

/* Finds a direct child object of the root, e.g. "package". Strings are skipped
 * so a key name inside a font path cannot be mistaken for a manifest key. */
static int json_child_object(const char *json, const char *key,
                             const char **start, const char **end)
{
    int depth = 0;
    for (const char *p = json; *p; ) {
        if (*p == '"') {
            const char *q = json_skip_string(p);
            if (q == NULL) return -1;
            if (depth == 1 && json_key_is(p + 1, q - 1, key)) {
                const char *v = json_skip_ws(q);
                if (*v != ':') return -1;
                v = json_skip_ws(v + 1);
                if (*v != '{') return -1;
                const char *close = json_matching_brace(v);
                if (close == NULL) return -1;
                *start = v;
                *end = close;
                return 0;
            }
            p = q;
            continue;
        }
        if (*p == '{') depth++;
        else if (*p == '}') {
            depth--;
            if (depth < 0) return -1;
        }
        p++;
    }
    return -1;
}

/* Value of a direct key inside one object; nested `asset_library`/font values
 * are ignored because only depth 1 is considered. */
static const char *json_value_in(const char *start, const char *end,
                                 const char *key)
{
    int depth = 0;
    for (const char *p = start; p < end; ) {
        if (*p == '"') {
            const char *q = json_skip_string(p);
            if (q == NULL || q > end) return NULL;
            if (depth == 1 && json_key_is(p + 1, q - 1, key)) {
                const char *v = json_skip_ws(q);
                if (v >= end || *v != ':') return NULL;
                v = json_skip_ws(v + 1);
                return v < end ? v : NULL;
            }
            p = q;
            continue;
        }
        if (*p == '{') depth++;
        else if (*p == '}') depth--;
        p++;
    }
    return NULL;
}

static int json_string_in(const char *start, const char *end, const char *key,
                          char *out, size_t out_len)
{
    const char *v = json_value_in(start, end, key);
    if (v == NULL || *v != '"') return -1;
    const char *q = v + 1;
    size_t n = 0;
    while (q < end && *q != '"') {
        if (*q == '\\' && q + 1 < end) q++;
        if (n + 1 < out_len) out[n++] = *q;
        q++;
    }
    if (q >= end) return -1;
    out[n] = 0;
    return 0;
}

static int json_root_object(const char *json, const char **start,
                            const char **end)
{
    const char *p = json_skip_ws(json);
    if (*p != '{') return -1;
    const char *close = json_matching_brace(p);
    if (close == NULL) return -1;
    *start = p;
    *end = close;
    return 0;
}

/* Returns the manifest abi_version, or 0 when absent/unparseable. The runtime
 * still validates the module header; this catches a manifest/module mismatch
 * before create() is called. */
static int manifest_abi_version(const char *dir)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    char *json = read_whole_text(path, NULL);
    if (json == NULL) return 0;
    const char *start = NULL, *end = NULL;
    int abi = 0;
    if (json_root_object(json, &start, &end) == 0) {
        const char *v = json_value_in(start, end, "abi_version");
        if (v != NULL) abi = (int)strtol(v, NULL, 10);
    }
    free(json);
    return abi;
}

static const char *json_value(const char *json, const char *key)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (p == NULL) return NULL;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int is_hex64(const char *s)
{
    size_t n = strlen(s);
    if (n != 64) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F')))
            return 0;
    }
    return 1;
}

static int same_hex64(const char *a, const char *b)
{
    for (size_t i = 0; i < 64; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'F') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'F') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return 1;
}

/* Checks the parts of a .vqea the device can check on its own: format, the
 * payload the manifest names, its size and SHA-256, and that a signature
 * shipped. The HMAC key stays in the SDK, so the signature itself is checked
 * by `vqea.py validate`, not here. */
static int verify_vqea(const char *unpack, const char *payload,
                       char *err, size_t errlen)
{
    char path[400];
    snprintf(path, sizeof(path), "%s/manifest.vqea.json", unpack);
    char *json = read_whole_text(path, NULL);
    if (json == NULL) {
        snprintf(err, errlen, "no manifest.vqea.json");
        return -1;
    }
    int rc = -1;
    const char *format = json_value(json, "format");
    if (format == NULL || strncmp(format, "\"vqea\"", 6) != 0) {
        snprintf(err, errlen, "manifest format is not vqea");
        goto done;
    }
    const char *version = json_value(json, "format_version");
    if (version == NULL || strtol(version, NULL, 10) != 1) {
        snprintf(err, errlen, "unsupported format_version");
        goto done;
    }
    char entry[400];
    if (json_string(json, "entry", entry, sizeof(entry)) != 0) {
        snprintf(err, errlen, "manifest has no entry");
        goto done;
    }
    if (strlen(payload) <= strlen(unpack) + 1 ||
        strcmp(payload + strlen(unpack) + 1, entry) != 0) {
        snprintf(err, errlen, "payload does not match manifest entry");
        goto done;
    }
    const char *scope_start = NULL;
    const char *scope_end = NULL;
    const char *size_field = NULL;
    char want_sha[80];
    memset(want_sha, 0, sizeof(want_sha));
    if (json_child_object(json, "package", &scope_start, &scope_end) == 0) {
        char pkg_path[400];
        if (json_string_in(scope_start, scope_end, "path", pkg_path,
                           sizeof(pkg_path)) == 0 &&
            strcmp(pkg_path, entry) != 0) {
            snprintf(err, errlen, "manifest package path does not match entry");
            goto done;
        }
        size_field = json_value_in(scope_start, scope_end, "size");
        if (size_field == NULL ||
            json_string_in(scope_start, scope_end, "sha256", want_sha,
                           sizeof(want_sha)) != 0) {
            snprintf(err, errlen, "manifest package has no size/hash");
            goto done;
        }
    } else {
        /* Older bundles put size/sha256 at top level. Scope the fallback to the
         * root object so a nested font/asset value is never selected. */
        if (json_root_object(json, &scope_start, &scope_end) != 0) {
            snprintf(err, errlen, "manifest is not a JSON object");
            goto done;
        }
        size_field = json_value_in(scope_start, scope_end, "size");
        if (size_field == NULL ||
            json_string_in(scope_start, scope_end, "sha256", want_sha,
                           sizeof(want_sha)) != 0) {
            snprintf(err, errlen, "manifest has no package size/hash");
            goto done;
        }
    }
    struct stat st;
    if (stat(payload, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, errlen, "payload is missing");
        goto done;
    }
    if ((unsigned long long)st.st_size != strtoull(size_field, NULL, 10)) {
        snprintf(err, errlen, "payload size does not match manifest");
        goto done;
    }
    if (!is_hex64(want_sha)) {
        snprintf(err, errlen, "manifest package sha256 is malformed");
        goto done;
    }
    char got_sha[65];
    if (sha256_file_hex(payload, got_sha) != 0) {
        snprintf(err, errlen, "cannot hash payload");
        goto done;
    }
    if (!same_hex64(want_sha, got_sha)) {
        snprintf(err, errlen, "payload sha256 does not match manifest");
        goto done;
    }
    char sig_path[400];
    snprintf(sig_path, sizeof(sig_path), "%s/SIGNATURE", unpack);
    char *sig = read_whole_text(sig_path, NULL);
    if (sig != NULL) {
        size_t n = strlen(sig);
        while (n > 0 && (sig[n - 1] == '\n' || sig[n - 1] == '\r' ||
                         sig[n - 1] == ' '))
            sig[--n] = 0;
    }
    if (sig == NULL || !is_hex64(sig)) {
        free(sig);
        snprintf(err, errlen, "bundle has no valid SIGNATURE");
        goto done;
    }
    free(sig);
    rc = 0;

done:
    free(json);
    return rc;
}

/* Unpacks a .qeapp or .vqea container into /tmp and returns the app dir. */
static int extract_package(const char *path, char *dir, size_t dir_len)
{
    char base[256], cmd[1400], inner[700], unpack[300];
    snprintf(base, sizeof(base), "/tmp/qeaf-pkg.%d", (int)getpid());
    snprintf(unpack, sizeof(unpack), "%s/unpack", base);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", base, unpack);
    if (run_shell(cmd) != 0) return -1;

    /* VQEAF Container Format v1.0 (.qeapp/.vqea/.vqe from Phase 2 on): the
     * reader verifies the archive and unpacks the payload itself, so the same
     * command runs a v1.0 package and a legacy ZIP. */
    pkg_container_t pkg;
    char perr[240];
    int state = pkg_container_open(path, &pkg, perr, sizeof perr);
    if (state == 0) {
        /* Pick the payload this machine can actually run (spec 7.3) before
         * anything is written to disk, so an incompatible package leaves no
         * half-extracted app behind. */
        qeaf_runtime_caps_t caps;
        if (pkg.has_delta) {
            fprintf(stderr, "qeaf-run: container rejected: delta container; apply "
                            "it against its base package first (qeaf-verify "
                            "--apply-delta)\n");
            pkg_container_close(&pkg);
            return -1;
        }
        qeaf_caps_detect(&caps);
        char fallback[PKG_CONTAINER_PATH_MAX] = "";
        pkg_container_manifest_string(&pkg, "entry", fallback, sizeof fallback);
        memset(&g_selection, 0, sizeof g_selection);
        if (qeaf_select_variant((const char *)pkg.manifest, pkg.manifest_len,
                                fallback, &caps, &g_selection) != 0) {
            fprintf(stderr, "qeaf-run: %s: %s\n",
                    g_selection.error != NULL ? g_selection.error : "E_UNSUPPORTED",
                    g_selection.message);
            pkg_container_close(&pkg);
            return -1;
        }
        fprintf(stderr,
                "qeaf-run: variant=%s path=%s render=%s priority=%d "
                "arch=%s gpu=%s ram=%dKB\n",
                g_selection.variant_id, g_selection.path, g_selection.render,
                g_selection.priority, caps.arch,
                caps.gpu_count > 0 ? caps.gpu[0] : "none", caps.ram_kb);

        char container_dir[300];
        snprintf(container_dir, sizeof(container_dir), "%s/app", base);
        int rc = pkg_container_extract(&pkg, container_dir, perr, sizeof perr);
        pkg_container_close(&pkg);
        if (rc != 0) {
            fprintf(stderr, "qeaf-run: container rejected: %s\n", perr);
            return -1;
        }
        char manifest[400];
        snprintf(manifest, sizeof(manifest), "%s/manifest.json", container_dir);
        if (!file_exists(manifest)) return -1;
        snprintf(dir, dir_len, "%s", container_dir);
        return 0;
    }
    if (state < 0) {
        fprintf(stderr, "qeaf-run: container rejected: %s\n", perr);
        return -1;
    }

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
    char verr[160];
    if (verify_vqea(unpack, inner, verr, sizeof(verr)) != 0) {
        fprintf(stderr, "qeaf-run: .vqea rejected: %s\n", verr);
        return -1;
    }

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
static int g_ax_min[MAX_DEV], g_ax_max[MAX_DEV];
static int g_ay_min[MAX_DEV], g_ay_max[MAX_DEV];

/* Per-contact multi-touch tracking (MT protocol B).  The panel exposes 10
 * slots; each physical finger keeps its slot from down to up and receives
 * its own QEAF pointer id (ev.code) so a second finger never moves, steals
 * or releases the joystick finger.  Only one finger at a time may own a
 * NovaGesture sequence (g_sys_idx); a second contact cancels it. */
#define MT_SLOTS 10
#define MT_FINGERS (MAX_DEV * MT_SLOTS)

enum {
    F_NONE = 0,
    F_APP,       /* touch owned by the app; pointer id delivered in ev.code */
    F_SYS,       /* NovaGesture candidate owned by this single finger */
    F_OVERLAY,   /* OS overlay pill (v10) */
    F_IME,       /* shared OS keyboard */
    F_IGNORE     /* cancelled system finger swallowed until it lifts */
};

struct mt_finger {
    int hw_down;     /* kernel currently reports a contact on this slot */
    int hw_tid;      /* last non-negative ABS_MT_TRACKING_ID */
    int seq_active;  /* we are tracking a contact sequence for this slot */
    int seq_tid;     /* contact id this sequence belongs to */
    int owner;       /* F_APP / F_SYS / F_OVERLAY / F_IME / F_IGNORE */
    int pid;         /* pointer id passed as qeaf_input_event_t.code */
    int rx, ry;      /* scaled physical panel coords */
    int lx, ly;      /* latest logical coords */
    int ex, ey;      /* last logical coords sent to the app */
    int pos_fresh;   /* position reported since last TRACKING_ID change */
};

static struct mt_finger g_f[MT_FINGERS];
static int g_cur_slot[MAX_DEV];  /* current ABS_MT_SLOT per open input fd */
static int g_is_mt[MAX_DEV];     /* device reports ABS_MT_TRACKING_ID */
static int g_pid_busy[MT_FINGERS];
static int g_sys_idx = -1;       /* index in g_f[] of the F_SYS finger */
static int g_sys_touch;          /* a NovaGesture system sequence is active */
static int g_sys_zone;           /* zone captured at touch-down */
static int g_nav_fired;          /* live Recent Apps already triggered on hold */
static int g_manifest_landscape; /* manifest asked for landscape orientation */

#ifdef QEAF_INPUT_TEST
static int g_test_pw, g_test_ph, g_test_fw, g_test_fh, g_test_rot;
void qeaf_test_screen(int pw, int ph, int rot)
{
    g_test_pw = pw;
    g_test_ph = ph;
    g_test_rot = rot;
    g_test_fw = (rot == 90 || rot == 270) ? ph : pw;
    g_test_fh = (rot == 90 || rot == 270) ? pw : ph;
}
#endif

/* QEAF_PERF=1: on_tick cost, present cost, the real frame period and how
 * late each tick ran against its deadline. */
static struct qeaf_pm pm_run[] = {
    { "on_tick", {0}, 0, 0 },
    { "period", {0}, 0, 0 },
    { "present", {0}, 0, 0 },
    { "late", {0}, 0, 0 },
};
static uint64_t pm_last_ms;
static uint64_t pm_last_present_us;

typedef void (*input_cb_fn)(void *handle, const qeaf_input_event_t *event);

static void read_abs_range(int fd, int code, int *mn, int *mx)
{
    struct input_absinfo ai;
    memset(&ai, 0, sizeof(ai));
    if (ioctl(fd, EVIOCGABS(code), &ai) == 0 && ai.maximum > ai.minimum) {
        *mn = ai.minimum;
        *mx = ai.maximum;
    } else {
        *mn = 0;
        *mx = 0;
    }
}

static int axis_scale(int v, int mn, int mx, int out_sz)
{
    if (mx <= mn || out_sz <= 1) return v;
    if (v < mn) v = mn;
    if (v > mx) v = mx;
    return (int)(((long long)(v - mn) * (out_sz - 1) +
                  (mx - mn) / 2) / (mx - mn));
}

static void panel_dims_q(int *pw, int *ph)
{
    const struct nv_fb *fb = nv_fb();
#ifdef QEAF_INPUT_TEST
    if (g_test_pw > 0 && g_test_ph > 0) {
        *pw = g_test_pw;
        *ph = g_test_ph;
        return;
    }
#endif
    int w = fb->pw > 0 ? fb->pw
        : ((fb->rot == 90 || fb->rot == 270) ? fb->h : fb->w);
    int h = fb->ph > 0 ? fb->ph
        : ((fb->rot == 90 || fb->rot == 270) ? fb->w : fb->h);
    if (w <= 0) w = 1080;
    if (h <= 0) h = 2340;
    *pw = w;
    *ph = h;
}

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
        int k = g_ndev;
        read_abs_range(fd, ABS_MT_POSITION_X, &g_ax_min[k], &g_ax_max[k]);
        if (g_ax_max[k] <= g_ax_min[k])
            read_abs_range(fd, ABS_X, &g_ax_min[k], &g_ax_max[k]);
        read_abs_range(fd, ABS_MT_POSITION_Y, &g_ay_min[k], &g_ay_max[k]);
        if (g_ay_max[k] <= g_ay_min[k])
            read_abs_range(fd, ABS_Y, &g_ay_min[k], &g_ay_max[k]);
        struct input_absinfo tid_ai;
        memset(&tid_ai, 0, sizeof(tid_ai));
        g_is_mt[k] = (ioctl(fd, EVIOCGABS(ABS_MT_TRACKING_ID), &tid_ai) == 0 &&
                      tid_ai.maximum > tid_ai.minimum) ? 1 : 0;
        g_cur_slot[k] = 0;
        g_fd[g_ndev++] = fd;
    }
}

static void input_close(void)
{
    for (int i = 0; i < g_ndev; i++) close(g_fd[i]);
    g_ndev = 0;
}

static void input_reset_gesture_state(void)
{
    memset(g_f, 0, sizeof(g_f));
    memset(g_pid_busy, 0, sizeof(g_pid_busy));
    memset(g_cur_slot, 0, sizeof(g_cur_slot));
    g_sys_idx = -1;
    g_sys_touch = 0;
    g_sys_zone = NG_ZONE_NONE;
    g_nav_fired = 0;
    ng_cancel();
    ng_set_multitouch(0);
}

/* Same letterbox as qeaf_host_present()'s canvas_view(): the canvas fills
 * the logical panel and the status bar / Home Indicator are drawn as
 * overlays above it.  Touch-to-canvas mapping must use this exact rect or
 * touches land tens of pixels away from the drawn buttons/joystick. */
static void view_rect(int *ox, int *oy, int *vw, int *vh)
{
    const struct nv_fb *fb = nv_fb();
    int fw = fb->w > 0 ? fb->w : 1080, fh = fb->h > 0 ? fb->h : 2340;
#ifdef QEAF_INPUT_TEST
    if (g_test_fw > 0 && g_test_fh > 0) {
        fw = g_test_fw;
        fh = g_test_fh;
    }
#endif
    int cw = qeaf_host_canvas_w();
    int ch = qeaf_host_canvas_h();
    if (cw < 1) cw = 720;
    if (ch < 1) ch = 1560;
    *vw = fw;
    *vh = (int)((int64_t)ch * fw / cw);
    if (*vh > fh) {
        *vh = fh;
        *vw = (int)((int64_t)cw * fh / ch);
    }
    if (*vw < 1) *vw = 1;
    if (*vh < 1) *vh = 1;
    *ox = (fw - *vw) / 2;
    *oy = (fh - *vh) / 2;
}

static int to_canvas_x(int lx)
{
    int ox, oy, vw, vh;
    view_rect(&ox, &oy, &vw, &vh);
    int cw = qeaf_host_canvas_w();
    int v = (lx - ox) * cw / vw;
    if (v < 0) v = 0;
    if (v >= cw) v = cw - 1;
    return v;
}

static int to_canvas_y(int ly)
{
    int ox, oy, vw, vh;
    view_rect(&ox, &oy, &vw, &vh);
    int ch = qeaf_host_canvas_h();
    int v = (ly - oy) * ch / vh;
    if (v < 0) v = 0;
    if (v >= ch) v = ch - 1;
    return v;
}

/* ---------- lifecycle + event loop ---------- */

typedef void *(*create_fn)(const qeaf_app_api_v2 *api);
typedef int (*life_fn)(void *handle);
typedef void (*destroy_fn)(void *handle);
typedef int (*tick_fn)(void *handle, uint64_t now_ms, uint32_t dt_ms);

struct input_ctx {
    void *handle;
    input_cb_fn on_input;
    int dirty;
};

static void emit_event(struct input_ctx *ctx, uint32_t type, uint32_t code,
                       int x, int y, uint32_t pressed)
{
    if (ctx->on_input == NULL || !g_input_allowed) return;
    qeaf_input_event_t ev;
    ev.type = type;
    ev.code = code;
    ev.x = x;
    ev.y = y;
    ev.pressed = pressed;
    ctx->on_input(ctx->handle, &ev);
    ctx->dirty = 1;
}

static void request_handoff(const char *dest)
{
    if (g_handoff_dest[0] == 0)
        snprintf(g_handoff_dest, sizeof(g_handoff_dest), "%s", dest);
}

static void logical_dims(int *lw, int *lh)
{
    const struct nv_fb *f = nv_fb();
#ifdef QEAF_INPUT_TEST
    if (g_test_fw > 0 && g_test_fh > 0) {
        *lw = g_test_fw;
        *lh = g_test_fh;
        return;
    }
#endif
    *lw = f->w > 0 ? f->w : 1080;
    *lh = f->h > 0 ? f->h : 2340;
}

/* Rotate scaled physical panel coordinates (rx, ry) into logical screen
 * coordinates.  Mirrors nv_touch_map() for the live fb.rot/fb.w/fb.h. */
static void finger_map_pos(struct mt_finger *fp)
{
    int lw, lh, pw, ph;
    logical_dims(&lw, &lh);
    panel_dims_q(&pw, &ph);
#ifdef QEAF_INPUT_TEST
    int rot = g_test_rot;
#else
    int rot = nv_fb()->rot;
#endif
    int rx = fp->rx, ry = fp->ry;
    if (rx < 0) rx = 0;
    if (rx >= pw) rx = pw - 1;
    if (ry < 0) ry = 0;
    if (ry >= ph) ry = ph - 1;
    switch (rot) {
    case 90:  fp->lx = ry;          fp->ly = lh - 1 - rx; break;
    case 180: fp->lx = lw - 1 - rx; fp->ly = lh - 1 - ry; break;
    case 270: fp->lx = lw - 1 - ry; fp->ly = rx;          break;
    default:  fp->lx = rx;          fp->ly = ry;          break;
    }
    if (fp->lx < 0) fp->lx = 0;
    if (fp->lx >= lw) fp->lx = lw - 1;
    if (fp->ly < 0) fp->ly = 0;
    if (fp->ly >= lh) fp->ly = lh - 1;
}

static int is_landscape_now(void)
{
    int lw, lh;
    logical_dims(&lw, &lh);
    if (lw > 0 && lh > 0) return lw > lh;
    return g_manifest_landscape;
}

/* Landscape bottom navigation is claimed ONLY inside the Home Indicator
 * safe-area strip at the very bottom edge AND within a narrow horizontal
 * band around the centred pill (pill width + 25% margin on each side).
 * Touches starting anywhere else on the bottom edge — including the whole
 * game canvas above the safe strip — belong to the app immediately and can
 * never arm a Home/Recents/App-switch gesture. */
static int landscape_pill_zone(int x, int y)
{
    int lw, lh;
    logical_dims(&lw, &lh);
    nv_hi_config_t cfg;
    nv_hi_metrics_t m;
    nv_hi_config_default(&cfg);
    nv_hi_metrics(&cfg, lw, lh, &m);
    int margin = m.bar_w / 4;
    int x0 = m.bar_x - margin;
    int x1 = m.bar_x + m.bar_w + margin;
    int safe_top = m.safe_bottom > 0 ? lh - m.safe_bottom : lh;
    int inset_top = lh - ng_bottom_height();
    int top = safe_top > inset_top ? safe_top : inset_top;
    return y >= top && y < lh && x >= x0 && x <= x1;
}

static void live_gesture_peek(void)
{
    if (g_sys_idx < 0 || g_sys_idx >= MT_FINGERS) return;
    const struct mt_finger *fp = &g_f[g_sys_idx];
    if (!fp->seq_active || fp->owner != F_SYS || !g_sys_touch ||
        g_nav_fired)
        return;
    if (g_sys_zone != NG_ZONE_BOTTOM || ng_zone() != NG_ZONE_BOTTOM)
        return;
    if (ng_peek((long long)monotonic_ms()) == NG_RECENTS) {
        g_nav_fired = 1;
        request_handoff("recents");
    }
}

static void dispatch_nav_action(struct input_ctx *ctx, int act)
{
    if (act == NG_NOTIF) {
        fprintf(stderr, "qeaf-run: control handoff\n");
        request_handoff("control");
    } else if (act == NG_HOME) {
        fprintf(stderr, "qeaf-run: home handoff\n");
        request_handoff("home");
    } else if (act == NG_RECENTS) {
        fprintf(stderr, "qeaf-run: recents handoff\n");
        request_handoff("recents");
    } else if (act == NG_PREV_APP) {
        fprintf(stderr, "qeaf-run: prev app handoff\n");
        request_handoff("prev");
    } else if (act == NG_NEXT_APP) {
        fprintf(stderr, "qeaf-run: next app handoff\n");
        request_handoff("next");
    } else if (act == NG_BACK) {
        /* Back stays inside the app: it decides what to do. */
        emit_event(ctx, QEAF_INPUT_KEY, KEY_BACK, 0, 0, 1u);
        emit_event(ctx, QEAF_INPUT_KEY, KEY_BACK, 0, 0, 0u);
        fprintf(stderr, "qeaf-run: back gesture\n");
    }
}

static void seq_end(struct input_ctx *ctx, struct mt_finger *fp, long long now)
{
    if (fp->owner == F_APP) {
        emit_event(ctx, QEAF_INPUT_TOUCH, (uint32_t)fp->pid,
                   to_canvas_x(fp->lx), to_canvas_y(fp->ly), 0u);
    } else if (fp->owner == F_SYS) {
        if (g_sys_idx >= 0 && &g_f[g_sys_idx] == fp && !g_nav_fired)
            dispatch_nav_action(ctx, ng_end(fp->lx, fp->ly, now));
        else
            ng_cancel();
        if (g_sys_idx >= 0 && &g_f[g_sys_idx] == fp) {
            g_sys_idx = -1;
            g_sys_touch = 0;
            g_sys_zone = NG_ZONE_NONE;
            g_nav_fired = 0;
        }
    } else if (fp->owner == F_OVERLAY) {
        qeaf_host_overlay_touch(to_canvas_x(fp->lx),
                                to_canvas_y(fp->ly), 0);
        ctx->dirty = 1;
    }
    if (fp->pid >= 0 && fp->pid < MT_FINGERS)
        g_pid_busy[fp->pid] = 0;
    fp->seq_active = 0;
    fp->seq_tid = -1;
    fp->owner = F_NONE;
    fp->pid = -1;
}

static void seq_begin(struct input_ctx *ctx, struct mt_finger *fp, long long now,
                      int n_hw_active)
{
    int pid = -1;
    for (int i = 0; i < MT_FINGERS; i++) {
        if (!g_pid_busy[i]) {
            pid = i;
            break;
        }
    }
    if (pid < 0) {
        fp->seq_active = 1;
        fp->seq_tid = fp->hw_tid;
        fp->owner = F_IGNORE;
        fp->pid = -1;
        return;
    }
    g_pid_busy[pid] = 1;
    fp->seq_active = 1;
    fp->seq_tid = fp->hw_tid;
    fp->owner = F_APP;
    fp->pid = pid;
    fp->ex = fp->lx;
    fp->ey = fp->ly;

    /* The shared OS keyboard overlay owns touches inside it. */
    if (qeaf_host_ime_touch(fp->lx, fp->ly)) {
        fp->owner = F_IME;
        ctx->dirty = 1;
        return;
    }
    if (n_hw_active == 1 &&
        qeaf_host_overlay_touch(to_canvas_x(fp->lx), to_canvas_y(fp->ly), 1)) {
        fp->owner = F_OVERLAY;
        ctx->dirty = 1;
        return;
    }

    /* Only a single-contact touch that begins inside an activation zone is
     * a NovaGesture candidate.  Landscape bottom candidates outside the
     * centred pill strip are app touches right from touch-down (no replay
     * lag and no chance of becoming a gesture later). */
    if (n_hw_active == 1) {
        ng_set_multitouch(0);
        ng_begin(fp->lx, fp->ly, now, 1);
        int z = ng_zone();
        if (z == NG_ZONE_BOTTOM && is_landscape_now() &&
            !landscape_pill_zone(fp->lx, fp->ly)) {
            ng_cancel();
            z = NG_ZONE_NONE;
        }
        if (z != NG_ZONE_NONE) {
            fp->owner = F_SYS;
            g_sys_idx = (int)(fp - g_f);
            g_sys_touch = 1;
            g_sys_zone = z;
            g_nav_fired = 0;
            return;
        }
        ng_cancel();
    }

    fp->owner = F_APP;
    emit_event(ctx, QEAF_INPUT_TOUCH, (uint32_t)fp->pid,
               to_canvas_x(fp->lx), to_canvas_y(fp->ly), 1u);
}

/* Called on SYN_REPORT once all slot updates of a frame are known. */
static void sync_fingers(struct input_ctx *ctx, long long now)
{
    /* 1. Releases / tracking-id changes for previously tracked sequences. */
    for (int i = 0; i < MT_FINGERS; i++) {
        struct mt_finger *fp = &g_f[i];
        if (fp->seq_active &&
            (!fp->hw_down || fp->hw_tid != fp->seq_tid))
            seq_end(ctx, fp, now);
    }

    int n_hw_active = 0;
    for (int i = 0; i < MT_FINGERS; i++)
        if (g_f[i].hw_down) n_hw_active++;

    /* 2. New contacts (a simultaneous 2-finger touch is gameplay, never a
     * system gesture: n_hw_active > 1 routes straight to the app). */
    for (int i = 0; i < MT_FINGERS; i++) {
        struct mt_finger *fp = &g_f[i];
        if (fp->hw_down && !fp->seq_active)
            seq_begin(ctx, fp, now, n_hw_active);
    }

    /* 3. Moves for already-tracked contacts, each with its own pointer id. */
    for (int i = 0; i < MT_FINGERS; i++) {
        struct mt_finger *fp = &g_f[i];
        if (!fp->hw_down || !fp->seq_active) continue;
        if (fp->owner == F_APP) {
            if (fp->lx != fp->ex || fp->ly != fp->ey) {
                emit_event(ctx, QEAF_INPUT_TOUCH, (uint32_t)fp->pid,
                           to_canvas_x(fp->lx), to_canvas_y(fp->ly), 1u);
                fp->ex = fp->lx;
                fp->ey = fp->ly;
            }
        } else if (fp->owner == F_SYS) {
            if (&g_f[g_sys_idx] == fp && !g_nav_fired)
                ng_move(fp->lx, fp->ly, now);
        } else if (fp->owner == F_OVERLAY) {
            if (fp->lx != fp->ex || fp->ly != fp->ey) {
                qeaf_host_overlay_touch(to_canvas_x(fp->lx),
                                        to_canvas_y(fp->ly), 2);
                fp->ex = fp->lx;
                fp->ey = fp->ly;
                ctx->dirty = 1;
            }
        }
    }

    /* 4. >=2 fingers down cancel any in-flight navigation gesture (same
     * arbitration rule as NovaGesture docs: multi-touch yields to the app
     * and never turns a joystick/aim second finger into Home or Recents). */
    if (n_hw_active > 1 && g_sys_idx >= 0) {
        struct mt_finger *sf = &g_f[g_sys_idx];
        if (sf->seq_active && sf->owner == F_SYS) {
            ng_cancel();
            ng_set_multitouch(1);
            sf->owner = F_IGNORE;
        }
        g_sys_idx = -1;
        g_sys_touch = 0;
        g_sys_zone = NG_ZONE_NONE;
        g_nav_fired = 0;
    }
}

static void handle_events(struct input_ctx *ctx, int idx, int fd)
{
    if (idx < 0 || idx >= MAX_DEV) return;
    struct input_event ev;
    int pw, ph;
    panel_dims_q(&pw, &ph);
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_SLOT) {
                if (ev.value >= 0 && ev.value < MT_SLOTS)
                    g_cur_slot[idx] = ev.value;
            } else if (ev.code == ABS_MT_TRACKING_ID) {
                int s = g_cur_slot[idx];
                if (s < 0 || s >= MT_SLOTS) s = 0;
                struct mt_finger *fp = &g_f[idx * MT_SLOTS + s];
                fp->hw_down = (ev.value != -1) ? 1 : 0;
                fp->hw_tid = ev.value;
                fp->pos_fresh = 0;
            } else if (ev.code == ABS_MT_POSITION_X ||
                       (!g_is_mt[idx] && ev.code == ABS_X)) {
                int s = g_is_mt[idx] ? g_cur_slot[idx] : 0;
                if (s < 0 || s >= MT_SLOTS) s = 0;
                struct mt_finger *fp = &g_f[idx * MT_SLOTS + s];
                fp->rx = axis_scale(ev.value, g_ax_min[idx], g_ax_max[idx], pw);
                finger_map_pos(fp);
                fp->pos_fresh = 1;
            } else if (ev.code == ABS_MT_POSITION_Y ||
                       (!g_is_mt[idx] && ev.code == ABS_Y)) {
                int s = g_is_mt[idx] ? g_cur_slot[idx] : 0;
                if (s < 0 || s >= MT_SLOTS) s = 0;
                struct mt_finger *fp = &g_f[idx * MT_SLOTS + s];
                fp->ry = axis_scale(ev.value, g_ay_min[idx], g_ay_max[idx], ph);
                finger_map_pos(fp);
                fp->pos_fresh = 1;
            }
        } else if (ev.type == EV_KEY) {
            if (ev.code == BTN_TOUCH) {
                /* MT protocol B uses TRACKING_ID per slot; BTN_TOUCH is an
                 * aggregate across fingers and must not touch slot state. */
                if (!g_is_mt[idx]) {
                    g_f[idx * MT_SLOTS].hw_down = ev.value != 0 ? 1 : 0;
                    if (ev.value) g_f[idx * MT_SLOTS].hw_tid = 0;
                }
            } else if (ev.code == KEY_POWER && ev.value == 1) {
                fprintf(stderr, "qeaf-run: power key, exiting\n");
                g_exit = 1;
            } else if (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) {
                /* Shared OS volume keys: drive the central state/HUD and
                 * keep them away from the .qeapp/game input. */
                nv_volume_key(ev.code, ev.value != 0 ? 1 : 0);
                ctx->dirty = 1;
            } else {
                emit_event(ctx, QEAF_INPUT_KEY, (uint32_t)ev.code, 0, 0,
                           ev.value ? 1u : 0u);
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            long long now = (long long)monotonic_ms();
            sync_fingers(ctx, now);
        }
    }
}

/* Test-only input injection: `QEAF_TEST_TOUCHES=x,y,down;...` sends canvas
 * touch events after start(), before the snapshot. It lets the host/device
 * tests exercise joystick movement without a physical finger or uinput. */
static void inject_test_touches(void *handle, input_cb_fn on_input)
{
    const char *script = getenv("QEAF_TEST_TOUCHES");
    if (script == NULL || script[0] == 0 || on_input == NULL) return;
    struct input_ctx ctx = { handle, on_input, 0 };
    const char *p = script;
    while (*p != 0) {
        int x = 0, y = 0, down = 0, used = 0;
        if (sscanf(p, "%d,%d,%d%n", &x, &y, &down, &used) != 3) break;
        emit_event(&ctx, QEAF_INPUT_TOUCH, 0, x, y, down ? 1u : 0u);
        p += used;
        while (*p == ';' || *p == ' ' || *p == '\t') p++;
    }
}

/* WSI W2 smoke test: when /opt/state/wsi_test exists, ask the GPU helper for
 * a dma-buf, fill it with GPU jobs in distinct solid colours, and page-flip
 * each onto the live panel through nv_flip_dmabuf(). Writes `DONE <seq>`
 * lines to /opt/state/debug/wsi.log as evidence. Strictly opt-in and never
 * touches the normal CPU present path; the flag is consumed on first use. */
static void wsi_test_run(void)
{
    const char *flag = "/opt/state/wsi_test";
    if (access(flag, F_OK) != 0)
        return;
    unlink(flag);
    FILE *log = fopen("/opt/state/debug/wsi.log", "w");
    const struct nv_fb *f = nv_fb();
    int pw = f ? f->pw : 0, ph = f ? f->ph : 0;
    int fd = -1;
    uint32_t sz = 0;
    char cmd[128], reply[192];
    if (log) fprintf(log, "START pw=%d ph=%d\n", pw, ph);
    if (pw <= 0 || ph <= 0) {
        if (log) fprintf(log, "ERR no-panel\n");
        goto out;
    }
    snprintf(cmd, sizeof(cmd), "BUFFER %u", pw * ph * 4u);
    int rc = qeaf_gpu_ipc_request_fd(cmd, &fd, &sz);
    if (log) fprintf(log, "BUFFER rc=%d fd=%d size=%u\n", rc, fd, sz);
    if (rc != 0 || fd < 0)
        goto out;
    static const uint32_t colors[3] = { 0xffcc6633u, 0xff3366ccu, 0xff33cc66u };
    for (uint32_t seq = 1; seq <= 3; seq++) {
        snprintf(cmd, sizeof(cmd), "FILL_EXPORT %u", colors[seq - 1]);
        rc = qeaf_gpu_ipc_request(cmd, reply, sizeof(reply));
        int frc = nv_flip_dmabuf(fd, (uint32_t)pw, (uint32_t)ph,
                                 (uint32_t)pw * 4u);
        uint32_t wsi_id = nv_wsi_fb_id();
        uint32_t crtc_fb = 0;
        struct drm_mode_crtc crt;
        memset(&crt, 0, sizeof(crt));
        crt.crtc_id = f->pf_crtc;
        if (ioctl(f->fd, DRM_IOCTL_MODE_GETCRTC, &crt) == 0)
            crtc_fb = crt.fb_id;
        if (log)
            fprintf(log, "seq=%u fill=%s(%s) flip=%d wsi_fb=%u crtc_fb=%u "
                         "match=%d DONE %u\n", seq,
                    rc == 0 ? "ok" : "err", reply, frc, wsi_id, crtc_fb,
                    crtc_fb == wsi_id && wsi_id != 0, seq);
        if (log) fflush(log);
        usleep(1500000);
    }
    (void)qeaf_gpu_ipc_request("RELEASE", reply, sizeof(reply));
    if (fd >= 0) close(fd);
out:
    qeaf_gpu_ipc_shutdown();
    if (log) { fprintf(log, "END\n"); fclose(log); }
}

static int run_app(const char *dir)
{
    char entry[700];
    if (resolve_entry(dir, entry, sizeof(entry)) != 0) {
        fprintf(stderr, "qeaf-run: %s has no arm64 module entry\n", dir);
        return 3;
    }
    uint32_t granted = qeaf_host_permissions(dir);
    g_input_allowed = (granted & QEAF_PERM_INPUT_RECEIVE) != 0u;
    int landscape = manifest_landscape(dir);
    g_manifest_landscape = landscape;
    char app_name[128] = "";
    manifest_name(dir, app_name, sizeof(app_name));
    int fullscreen = manifest_flag(dir, "fullscreen");
    qeaf_host_init(dir, granted);
    if (landscape) qeaf_host_set_canvas(QEAF_LANDSCAPE_W, QEAF_LANDSCAPE_H);
    qeaf_host_set_fullscreen(fullscreen);
    fprintf(stderr, "qeaf-run: dir=%s perms=0x%x entry=%s canvas=%dx%d%s%s\n",
            dir, granted, entry, qeaf_host_canvas_w(), qeaf_host_canvas_h(),
            landscape ? " landscape" : "", fullscreen ? " fullscreen" : "");

    int headless = getenv("QEAF_HEADLESS") != NULL;
    int previous_rotation = 0;
    int rotated = 0;
    int display_up = 0;
    if (!headless) {
        previous_rotation = nv_read_int("/opt/state/rotation", 0);
        if (nv_ui_init() != 0) {
            fprintf(stderr, "qeaf-run: no DRM/fbdev display (set QEAF_HEADLESS=1)\n");
            return 4;
        }
        display_up = 1;
        if (landscape) {
            nv_set_rotation(90);
            rotated = 1;
        }
        g_cleanup_prev_rot = previous_rotation;
        g_cleanup_display_up = 1;
        g_cleanup_rotated = rotated;
        g_cleanup_armed = 1;
        atexit(qeaf_exit_cleanup);
        /* Cheap OS splash before module load/create/start so opening any
         * QEAF app (including slow legacy modules) never shows white. */
        nv_splash_draw(app_name, "Đang tải ứng dụng...", 0, 12);
    }

    qen_module_t mod;
    char err[160];
    if (qen_load(entry, &mod, err, sizeof(err)) != 0) {
        fprintf(stderr, "qeaf-run: load failed: %s\n", err);
        close_display(display_up, rotated, previous_rotation);
        return 3;
    }
    fprintf(stderr, "qeaf-run: abi=%u code=%zu exports=%d\n",
            mod.abi_version, mod.code_size, mod.export_count);

    int manifest_abi = manifest_abi_version(dir);
    if (manifest_abi != 0 && manifest_abi != (int)mod.abi_version) {
        fprintf(stderr, "qeaf-run: manifest abi=%d does not match module abi=%u\n",
                manifest_abi, mod.abi_version);
        qen_unload(&mod);
        close_display(display_up, rotated, previous_rotation);
        return 3;
    }

    create_fn create = (create_fn)qen_export(&mod, "create");
    life_fn start = (life_fn)qen_export(&mod, "start");
    life_fn stop = (life_fn)qen_export(&mod, "stop");
    destroy_fn destroy = (destroy_fn)qen_export(&mod, "destroy");
    input_cb_fn on_input = (input_cb_fn)qen_export(&mod, "on_input");
    tick_fn on_tick = mod.abi_version >= 7
                          ? (tick_fn)qen_export(&mod, "on_tick") : NULL;
    if (create == NULL || start == NULL || destroy == NULL) {
        fprintf(stderr, "qeaf-run: module misses create/start/destroy\n");
        qen_unload(&mod);
        close_display(display_up, rotated, previous_rotation);
        return 3;
    }

    if (!headless)
        nv_splash_draw(app_name, "Đang khởi động...", 0, 42);
    /* Headless host preview has no system keyboard: qeaf_ime_request fails. */
    qeaf_host_ime_set_ui(!headless);

    const void *api = mod.abi_version >= 12
                          ? (const void *)qeaf_host_api_v12()
                          : mod.abi_version >= 11
                          ? (const void *)qeaf_host_api_v11()
                          : mod.abi_version >= 10
                          ? (const void *)qeaf_host_api_v10()
                          : mod.abi_version >= 9
                          ? (const void *)qeaf_host_api_v9()
                          : mod.abi_version >= 8
                                ? (const void *)qeaf_host_api_v8()
                                : mod.abi_version >= 7
                                      ? (const void *)qeaf_host_api_v7()
                                      : (const void *)qeaf_host_api_v6();
    void *handle = create((const qeaf_app_api_v2 *)api);
    if (handle == NULL) {
        fprintf(stderr, "qeaf-run: create() returned NULL\n");
        qen_unload(&mod);
        close_display(display_up, rotated, previous_rotation);
        return 5;
    }
    int started = start(handle);
    fprintf(stderr, "qeaf-run: start() = %d\n", started);
    inject_test_touches(handle, on_input);

    /* Deterministic headless timer exercise. Each test tick uses a synthetic
     * monotonic stamp so v7 apps can be snapshotted without wall-clock waits. */
    const char *test_ticks = getenv("QEAF_TEST_TICKS");
    if (on_tick != NULL && test_ticks != NULL && test_ticks[0] != 0) {
        int count = atoi(test_ticks);
        int tick_ms = QEAF_DEFAULT_TICK_MS;
        const char *tick_env = getenv("QEAF_TICK_MS");
        if (tick_env != NULL && atoi(tick_env) > 0) tick_ms = atoi(tick_env);
        if (tick_ms < 1) tick_ms = 1;
        if (tick_ms > 999) tick_ms = 999;
        uint64_t base = monotonic_ms();
        if (count > 0) {
            for (int i = 0; i < count; i++) {
                (void)on_tick(handle, base + (uint64_t)(i + 1) * (uint64_t)tick_ms,
                              (uint32_t)tick_ms);
                /* Let real host-brokered socket I/O make progress while the
                 * synthetic clock advances; otherwise a 2.5 s network timeout
                 * can elapse in a few milliseconds of wall time before a
                 * local test server has answered. Does not affect snapshots. */
                if ((i & 63) == 63) usleep(1000);
            }
        }
        fprintf(stderr, "qeaf-run: test ticks=%d dt=%d\n", count, tick_ms);
    }

    if (!headless)
        nv_volume_set_active(NV_VOL_STREAM_MEDIA, 1);
    if (headless || qeaf_host_has_frame()) {
        qeaf_host_present();
        pm_last_present_us = qeaf_perf_us();
    }
    if (!headless)
        wsi_test_run();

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
        int last_min = -1;
        int tick_ms = QEAF_DEFAULT_TICK_MS;
        const char *tick_env = getenv("QEAF_TICK_MS");
        int tick_forced = tick_env != NULL && atoi(tick_env) > 0;
        if (tick_forced) tick_ms = atoi(tick_env);
        if (tick_ms < 1) tick_ms = 1;
        if (tick_ms > 999) tick_ms = 999;
        /* Pace to the panel, not to a guess: the splash present above already
         * waited on a flip, so the measured vblank interval is known. A fixed
         * 16 ms tick against a 60.00 Hz panel (16.67 ms) slips a whole frame
         * every ~24 frames — that beat is visible as periodic judder. */
        uint64_t tick_us = (uint64_t)tick_ms * 1000u;
        if (!tick_forced) {
            int iv = nv_vblank_interval_us();
            tick_us = (iv >= 4000 && iv <= 40000) ? (uint64_t)iv : 16667u;
        }
        input_open();
        uint64_t last_tick_us = monotonic_us();
        uint64_t deadline_us = last_tick_us + tick_us;
        uint64_t last_wall = 0;
        while (!g_exit) {
            fd_set rf;
            FD_ZERO(&rf);
            int maxfd = -1;
            for (int i = 0; i < g_ndev; i++) {
                FD_SET(g_fd[i], &rf);
                if (g_fd[i] > maxfd) maxfd = g_fd[i];
            }
            /* Sleep only until the frame is due. The draw and present below
             * belong to the frame, so a fixed tick_ms timeout turns every
             * cycle into tick_ms + work; deadlines keep the cadence at
             * tick_ms whether the frame took 2 ms or 12 ms. */
            uint64_t loop_us = monotonic_us();
            int wait_ms = 250;
            if (on_tick != NULL) {
                if (!tick_forced) {
                    int iv = nv_vblank_interval_us();
                    if (iv >= 4000 && iv <= 40000) tick_us = (uint64_t)iv;
                }
                wait_ms = deadline_us > loop_us
                              ? (int)((deadline_us - loop_us + 999u) / 1000u)
                              : 0;
            }
            /* Bottom hold needs a short timeout so 350 ms fires promptly. */
            if (g_sys_idx >= 0 && g_sys_touch &&
                !g_nav_fired && g_sys_zone == NG_ZONE_BOTTOM && wait_ms > 20)
                wait_ms = 20;
            if (nv_volume_holding() && wait_ms > 20)
                wait_ms = 20;
            else if (nv_volume_active() && wait_ms > 40)
                wait_ms = 40;
            struct timeval tv = { 0, wait_ms * 1000 };
            int rc;
            if (maxfd >= 0)
                rc = select(maxfd + 1, &rf, NULL, NULL, &tv);
            else
                /* No evdev nodes: still sleep, or the loop would busy-spin. */
                rc = select(0, NULL, NULL, NULL, &tv);
            if (rc < 0) {
                if (errno == EINTR) continue;
                usleep(1000);
                continue;
            }
            if (rc > 0) {
                for (int i = 0; i < g_ndev; i++)
                    if (FD_ISSET(g_fd[i], &rf)) handle_events(&ctx, i, g_fd[i]);
            }
            live_gesture_peek();

            if (g_handoff_dest[0] != 0) {
                char dest[16];
                snprintf(dest, sizeof(dest), "%s", g_handoff_dest);
                g_handoff_dest[0] = 0;
                /* System gesture handoff: freeze state, optionally snapshot
                 * the exact frame for the Control Center overlay, release
                 * DRM and SIGSTOP. The same process/handle resumes when the
                 * shell closes Control Center, returns Home or reopens the
                 * app from Recents; Home/Recents/Control never kill the app. */
                if (strcmp(dest, "control") == 0)
                    nv_save_backdrop();
                FILE *af = fopen("/opt/state/after_app", "w");
                if (af) {
                    fprintf(af, "%s\n", dest);
                    fclose(af);
                }
                sync();
                qeaf_host_audio_reset();
                nv_volume_set_active(NV_VOL_STREAM_MEDIA, 0);
                input_close();
                nv_ui_release();
                /* The shell re-inits the display from /opt/state/rotation
                 * when it takes over (Home, Recents, Control Center). Put
                 * the user's pre-game rotation back before SIGSTOP, or a
                 * landscape game would leave Home/Recents rotated sideways.
                 * On resume below the landscape canvas is applied again. */
                if (rotated) nv_set_rotation(previous_rotation);
                g_cleanup_display_up = 0;
                g_cleanup_rotated = 0;
                raise(SIGSTOP);
                int ok = 0;
                for (int k = 0; k < 60; k++) {
                    if (nv_ui_init() == 0) {
                        ok = 1;
                        break;
                    }
                    usleep(100 * 1000);
                }
                if (!ok) {
                    g_exit = 1;
                } else {
                    if (landscape) {
                        nv_set_rotation(90);
                        rotated = 1;
                    }
                    g_cleanup_display_up = 1;
                    g_cleanup_rotated = rotated;
                    /* ng_set_screen(fb.w, fb.h) ran inside nv_ui_init(), so
                     * zone axes and thresholds now match the rotated screen. */
                    input_reset_gesture_state();
                    input_open();
                    nv_volume_set_active(NV_VOL_STREAM_MEDIA, 1);
                    last_tick_us = monotonic_us();
                    deadline_us = last_tick_us + tick_us;
                    if (qeaf_host_has_frame())
                        qeaf_host_present();
                    else
                        nv_splash_draw(app_name, "Đang khởi động...", 0, 42);
                }
            }

            uint64_t now_us = monotonic_us();
            uint64_t now = now_us / 1000u;
            if (on_tick != NULL && now_us >= deadline_us) {
                uint64_t delta = (now_us - last_tick_us + 500u) / 1000u;
                if (delta > 100) delta = 100;
                qeaf_pm_add(&pm_run[3], now_us - deadline_us);
                uint64_t tick0 = qeaf_perf_us();
                (void)on_tick(handle, now, (uint32_t)delta);
                qeaf_pm_add(&pm_run[0], qeaf_perf_us() - tick0);
                /* Keep the cadence on the deadline so the next frame is not
                 * stretched by however long this one took, but never fire the
                 * frames missed while stalled (suspend, a slow frame) back to
                 * back: restart the schedule from now when we are behind. */
                last_tick_us = deadline_us;
                deadline_us = last_tick_us + tick_us;
                if (deadline_us <= now_us) {
                    last_tick_us = now_us;
                    deadline_us = now_us + tick_us;
                }
            }

            /* The status bar only shows minutes: read the clock at 1 Hz
             * instead of once per loop iteration. */
            int minute_changed = 0;
            if (now - last_wall >= 1000) {
                last_wall = now;
                time_t wall = time(NULL);
                struct tm tm;
                localtime_r(&wall, &tm);
                if (tm.tm_min != last_min) {
                    last_min = tm.tm_min;
                    minute_changed = 1;
                }
            }
            if (nv_volume_tick())
                ctx.dirty = 1;
            if (qeaf_host_ime_tick())
                ctx.dirty = 1;
            int dirty = ctx.dirty || qeaf_host_take_dirty();
            if (dirty || minute_changed) {
                ctx.dirty = 0;
                uint64_t p0 = qeaf_perf_us();
                if (qeaf_host_has_frame())
                    qeaf_host_present();
                uint64_t p1 = qeaf_perf_us();
                qeaf_pm_add(&pm_run[2], p1 - p0);
                if (pm_last_present_us != 0)
                    qeaf_pm_add(&pm_run[1], p1 - pm_last_present_us);
                pm_last_present_us = p1;
            }
            qeaf_pm_report("qeaf-run", &pm_last_ms, pm_run, 4);
        }
        input_close();
    }

    if (stop != NULL) stop(handle);
    destroy(handle);
    qeaf_host_audio_reset();
    qeaf_host_overlay_reset();
    qeaf_host_ime_set_ui(0);
    qen_unload(&mod);
    if (!headless) {
        if (g_cleanup_armed) {
            qeaf_exit_cleanup();
        } else {
            nv_volume_set_active(NV_VOL_STREAM_MEDIA, 0);
            nv_ui_release();
            if (rotated) nv_set_rotation(previous_rotation);
        }
    }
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

