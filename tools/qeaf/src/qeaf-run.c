/* qeaf-run: QEAF native ABI v6/v7 runtime for NovaLinux (aarch64).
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
#define QEAF_DEFAULT_TICK_MS 16

static volatile sig_atomic_t g_exit;
static int g_input_allowed = 1;

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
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
static int g_tx, g_ty;
static int g_rx, g_ry;       /* raw panel position */
static int g_tx0, g_ty0;     /* touch down position, for system gestures */
static int g_touch_active;
static int g_sent_down;
static int g_last_tx, g_last_ty; /* last canvas point delivered while held */
static int g_swallow;        /* touch began in the shared status band */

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

/* same letterbox as qeaf_host_present(): below the reserved status band */
static void view_rect(int *ox, int *oy, int *vw, int *vh)
{
    const struct nv_fb *fb = nv_fb();
    int fw = fb->w > 0 ? fb->w : 1080, fh = fb->h > 0 ? fb->h : 2340;
    int top = nv_status_height();
    int ah = fh - top;
    if (ah < 1) {
        top = 0;
        ah = fh;
    }
    int cw = qeaf_host_canvas_w();
    int ch = qeaf_host_canvas_h();
    *vh = ah;
    *vw = (int)((int64_t)cw * ah / ch);
    if (*vw > fw) {
        *vw = fw;
        *vh = (int)((int64_t)ch * fw / cw);
    }
    if (*vw < 1) *vw = 1;
    if (*vh < 1) *vh = 1;
    *ox = (fw - *vw) / 2;
    *oy = top + (ah - *vh) / 2;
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

static void handle_events(struct input_ctx *ctx, int fd)
{
    struct input_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_TRACKING_ID) {
                g_touch_active = ev.value != -1;
            } else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                g_rx = ev.value;
                g_tx = g_rx;
                g_ty = g_ry;
                nv_touch_map(&g_tx, &g_ty);
            } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                g_ry = ev.value;
                g_tx = g_rx;
                g_ty = g_ry;
                nv_touch_map(&g_tx, &g_ty);
            }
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
                g_tx0 = g_tx;
                g_ty0 = g_ty;
                /* The status band belongs to the system, not the app. */
                if (g_ty < nv_status_height())
                    g_swallow = 1;
                /* The system keyboard overlay owns touches below its top. */
                if (!g_swallow && qeaf_host_ime_touch(g_tx, g_ty)) {
                    g_swallow = 1;
                    ctx->dirty = 1;
                }
                if (!g_swallow) {
                    emit_event(ctx, QEAF_INPUT_TOUCH, 0, to_canvas_x(g_tx),
                               to_canvas_y(g_ty), 1u);
                    g_sent_down = 1;
                    g_last_tx = g_tx;
                    g_last_ty = g_ty;
                }
            } else if (g_touch_active && g_sent_down) {
                /* A finger that moves while held is a pointer move, not a new
                 * press: the joystick needs this to follow a drag. */
                if (g_tx != g_last_tx || g_ty != g_last_ty) {
                    emit_event(ctx, QEAF_INPUT_TOUCH, 0, to_canvas_x(g_tx),
                               to_canvas_y(g_ty), 1u);
                    g_last_tx = g_tx;
                    g_last_ty = g_ty;
                }
            } else if (!g_touch_active && g_sent_down) {
                /* Report the release first: a gesture must never leave the app
                 * holding a finger that is already gone. */
                emit_event(ctx, QEAF_INPUT_TOUCH, 0, to_canvas_x(g_tx),
                           to_canvas_y(g_ty), 0u);
                g_sent_down = 0;
                /* system gestures: bottom swipe-up = home, edge swipe = back */
                int dx = g_tx - g_tx0, dy = g_ty - g_ty0;
                int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
                const struct nv_fb *fb = nv_fb();
                int sw = fb->w > 0 ? fb->w : 1080;
                int sh = fb->h > 0 ? fb->h : 2340;
                if (g_ty0 >= sh - 170 && dy <= -260 && ady > 2 * adx) {
                    /* Home belongs to the launcher: tell the app, then leave. */
                    emit_event(ctx, QEAF_INPUT_KEY, KEY_HOME, 0, 0, 1u);
                    emit_event(ctx, QEAF_INPUT_KEY, KEY_HOME, 0, 0, 0u);
                    fprintf(stderr, "qeaf-run: home gesture, exiting\n");
                    g_exit = 1;
                } else if ((g_tx0 < 90 && dx >= 220 && adx > 2 * ady) ||
                           (g_tx0 > sw - 90 && dx <= -220 && adx > 2 * ady)) {
                    /* Back stays inside the app: it decides what to do. */
                    emit_event(ctx, QEAF_INPUT_KEY, KEY_BACK, 0, 0, 1u);
                    emit_event(ctx, QEAF_INPUT_KEY, KEY_BACK, 0, 0, 0u);
                    fprintf(stderr, "qeaf-run: back gesture\n");
                }
            } else if (!g_touch_active) {
                g_swallow = 0;
            }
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
    qeaf_host_init(dir, granted);
    if (landscape) qeaf_host_set_canvas(QEAF_LANDSCAPE_W, QEAF_LANDSCAPE_H);
    fprintf(stderr, "qeaf-run: dir=%s perms=0x%x entry=%s canvas=%dx%d%s\n",
            dir, granted, entry, qeaf_host_canvas_w(), qeaf_host_canvas_h(),
            landscape ? " landscape" : "");

    qen_module_t mod;
    char err[160];
    if (qen_load(entry, &mod, err, sizeof(err)) != 0) {
        fprintf(stderr, "qeaf-run: load failed: %s\n", err);
        return 3;
    }
    fprintf(stderr, "qeaf-run: abi=%u code=%zu exports=%d\n",
            mod.abi_version, mod.code_size, mod.export_count);

    int manifest_abi = manifest_abi_version(dir);
    if (manifest_abi != 0 && manifest_abi != (int)mod.abi_version) {
        fprintf(stderr, "qeaf-run: manifest abi=%d does not match module abi=%u\n",
                manifest_abi, mod.abi_version);
        qen_unload(&mod);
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
        return 3;
    }

    int headless = getenv("QEAF_HEADLESS") != NULL;
    int previous_rotation = 0;
    int rotated = 0;
    if (!headless) {
        previous_rotation = nv_read_int("/opt/state/rotation", 0);
        if (nv_ui_init() != 0) {
            fprintf(stderr, "qeaf-run: no DRM/fbdev display (set QEAF_HEADLESS=1)\n");
            qen_unload(&mod);
            return 4;
        }
        if (landscape) {
            /* nv_ui_init() has the display open; reinitialise it rotated. */
            nv_set_rotation(90);
            rotated = 1;
        }
    }
    /* Headless host preview has no system keyboard: qeaf_ime_request fails. */
    qeaf_host_ime_set_ui(!headless);

    const void *api = mod.abi_version >= 8
                          ? (const void *)qeaf_host_api_v8()
                          : mod.abi_version >= 7
                                ? (const void *)qeaf_host_api_v7()
                                : (const void *)qeaf_host_api_v6();
    void *handle = create((const qeaf_app_api_v2 *)api);
    if (handle == NULL) {
        fprintf(stderr, "qeaf-run: create() returned NULL\n");
        if (!headless) {
            nv_ui_release();
            if (rotated) nv_set_rotation(previous_rotation);
        }
        qen_unload(&mod);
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
            }
        }
        fprintf(stderr, "qeaf-run: test ticks=%d dt=%d\n", count, tick_ms);
    }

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
        int last_min = -1;
        uint64_t last_tick = monotonic_ms();
        int tick_ms = QEAF_DEFAULT_TICK_MS;
        const char *tick_env = getenv("QEAF_TICK_MS");
        if (tick_env != NULL && atoi(tick_env) > 0) tick_ms = atoi(tick_env);
        if (tick_ms < 1) tick_ms = 1;
        if (tick_ms > 999) tick_ms = 999;
        input_open();
        while (!g_exit) {
            fd_set rf;
            FD_ZERO(&rf);
            int maxfd = -1;
            for (int i = 0; i < g_ndev; i++) {
                FD_SET(g_fd[i], &rf);
                if (g_fd[i] > maxfd) maxfd = g_fd[i];
            }
            struct timeval tv = { 0, (on_tick != NULL ? tick_ms : 250) * 1000 };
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
                    if (FD_ISSET(g_fd[i], &rf)) handle_events(&ctx, g_fd[i]);
            }

            uint64_t now = monotonic_ms();
            if (on_tick != NULL && now - last_tick >= (uint64_t)tick_ms) {
                uint64_t delta = now - last_tick;
                if (delta > 100) delta = 100;
                (void)on_tick(handle, now, (uint32_t)delta);
                last_tick = now;
            }

            time_t wall = time(NULL);
            struct tm tm;
            localtime_r(&wall, &tm);
            int dirty = ctx.dirty || qeaf_host_take_dirty();
            if (dirty || tm.tm_min != last_min) {
                ctx.dirty = 0;
                last_min = tm.tm_min;
                qeaf_host_present();
            }
        }
        input_close();
    }

    if (stop != NULL) stop(handle);
    destroy(handle);
    qeaf_host_ime_set_ui(0);
    qen_unload(&mod);
    if (!headless) {
        nv_ui_release();
        if (rotated) nv_set_rotation(previous_rotation);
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

