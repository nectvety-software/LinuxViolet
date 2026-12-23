/* qeaf-verify: Android-style package verification for QEAF .qeapp/.vqea.
 *
 * Run before qeaf-install extracts anything. It reads the ZIP central
 * directory safely (no traversal/symlink/duplicate/encrypted entries), verifies
 * the development HMAC-SHA256 SIGNATURE, verifies an optional Ed25519
 * PUBLISHER.SIG, validates the manifest/architecture/icon and the .qen module
 * header, and for .vqea verifies the outer signed bundle and payload SHA-256.
 *
 * Output is line-oriented so qeaf-install/Files/Browser can show the exact
 * reason:
 *   ERROR <CODE> <message>        on failure (exit 1)
 *   VERIFY <key>=<value> ...      metadata on success
 *   PERM <permission>             requested permissions
 *   OK                            success (exit 0)
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "pkg_container.h"
#include "qeaf_crypto.h"

#define QEAF_DEV_KEY "VQEAF-QEAPP-DEV-KEY-2026"
#define QEAF_SIG_HEADER "VQEAF-QEAPP-V1"
#define QEAF_PUBLISHER_HEADER "VQEAF-PUBLISHER-V1"
#define QEAF_VQEA_SIG_HEADER "VQEAF-VQEA-V1"
#define QEAF_MAX_MANIFEST (2u * 1024u * 1024u)
#define QEAF_MAX_PUBLISHER (64u * 1024u)
#define QEAF_MAX_SIGNATURE 256u
#define QEAF_ICON_SIZE (64u * 64u * 4u)
#define QEAF_MAX_NAME 4096u

typedef struct {
    char code[48];
    char msg[320];
} verr_t;

static void set_err(verr_t *e, const char *code, const char *fmt, ...)
{
    if (e == NULL) return;
    snprintf(e->code, sizeof(e->code), "%s", code);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
    for (char *p = e->msg; *p; p++) {
        if ((unsigned char)*p < 0x20 || *p == 0x7f) *p = ' ';
    }
}

/* ----------------------------- small helpers ---------------------------- */

static int rd16le(const uint8_t *p) { return (int)(p[0] | (p[1] << 8)); }
static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_decode(const char *s, uint8_t *out, size_t out_len)
{
    size_t n = strlen(s);
    if (n != out_len * 2) return -1;
    for (size_t i = 0; i < out_len; i++) {
        int a = hex_val(s[i * 2]);
        int b = hex_val(s[i * 2 + 1]);
        if (a < 0 || b < 0) return -1;
        out[i] = (uint8_t)((a << 4) | b);
    }
    return 0;
}

static void hex_encode(const uint8_t *in, size_t n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[in[i] >> 4];
        out[i * 2 + 1] = hx[in[i] & 15];
    }
    out[n * 2] = 0;
}

static int is_hex_lower(const char *s, size_t n)
{
    if (strlen(s) != n) return 0;
    for (size_t i = 0; i < n; i++) {
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    }
    return 1;
}

static int const_eq(const char *a, const char *b, size_t n)
{
    unsigned char diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

/* Copy a JSON-like value into a clean single line for output/metadata. */
static void clean_value(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (const char *p = in; p && *p && n + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f) c = ' ';
        out[n++] = (char)c;
    }
    if (cap) out[n] = 0;
    while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
}

static int has_control(const char *s)
{
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f) return 1;
    }
    return 0;
}

/* ------------------------------- ZIP reader ----------------------------- */

typedef struct {
    char *name;
    uint16_t flags;
    uint16_t method;
    uint32_t crc;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint64_t local_off;
    uint32_t ext_attr;
} zentry_t;

typedef struct {
    FILE *f;
    char *path;
    uint64_t fsize;
    zentry_t *ents;
    size_t n;
    size_t cap;
} zip_t;

static int zip_name_cmp(const void *a, const void *b)
{
    const zentry_t *ea = (const zentry_t *)a;
    const zentry_t *eb = (const zentry_t *)b;
    return strcmp(ea->name, eb->name);
}

/* Android-style archive hygiene: relative paths only, no backslash/NUL/control,
 * no components "."/".." and no directory entries. */
static int safe_zip_name(const char *name, verr_t *err)
{
    size_t n = strlen(name);
    if (n == 0 || n >= QEAF_MAX_NAME) {
        set_err(err, "UNSAFE_ENTRY", "Tên tệp trong gói không hợp lệ");
        return -1;
    }
    if (name[0] == '/' || name[n - 1] == '/') {
        set_err(err, "UNSAFE_ENTRY", "Đường dẫn tuyệt đối/thư mục không được phép: %s", name);
        return -1;
    }
    if (strchr(name, '\\')) {
        set_err(err, "UNSAFE_ENTRY", "Đường dẫn chứa ký tự \\ không hợp lệ: %s", name);
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7f) {
            set_err(err, "UNSAFE_ENTRY", "Tên tệp chứa ký tự điều khiển");
            return -1;
        }
    }
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || name[i] == '/') {
            size_t len = i - start;
            if (len == 0 || (len == 1 && name[start] == '.') ||
                (len == 2 && name[start] == '.' && name[start + 1] == '.')) {
                set_err(err, "UNSAFE_ENTRY", "Đường dẫn thoát khỏi thư mục ứng dụng: %s", name);
                return -1;
            }
            start = i + 1;
        }
    }
    return 0;
}

static void zip_close(zip_t *z)
{
    if (z->f) fclose(z->f);
    for (size_t i = 0; i < z->n; i++) free(z->ents[i].name);
    free(z->ents);
    free(z->path);
    memset(z, 0, sizeof(*z));
}

static int zip_open(const char *path, zip_t *z, verr_t *err)
{
    memset(z, 0, sizeof(*z));
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        set_err(err, "PACKAGE_NOT_FOUND", "Không tìm thấy tệp gói");
        return -1;
    }
    z->fsize = (uint64_t)st.st_size;
    if (z->fsize < 22) {
        set_err(err, "PACKAGE_INVALID", "Gói không phải ZIP hợp lệ");
        return -1;
    }
    z->path = strdup(path);
    z->f = fopen(path, "rb");
    if (z->path == NULL || z->f == NULL) {
        set_err(err, "PACKAGE_READ_ERROR", "Không mở được tệp gói");
        return -1;
    }
    /* Read the tail (EOCD max 22 + 65535 comment) and scan backwards. */
    size_t tail_len = 22 + 65535;
    if (tail_len > z->fsize) tail_len = (size_t)z->fsize;
    uint64_t tail_off = z->fsize - tail_len;
    uint8_t *tail = malloc(tail_len);
    if (tail == NULL) {
        set_err(err, "OUT_OF_MEMORY", "Không đủ bộ nhớ đọc gói");
        return -1;
    }
    if (fseek(z->f, (long)tail_off, SEEK_SET) != 0 ||
        fread(tail, 1, tail_len, z->f) != tail_len) {
        free(tail);
        set_err(err, "PACKAGE_READ_ERROR", "Không đọc được cuối tệp gói");
        return -1;
    }
    const uint8_t *eocd = NULL;
    for (size_t i = tail_len >= 22 ? tail_len - 22 + 1 : 0;; i--) {
        if (i + 22 <= tail_len && memcmp(tail + i, "PK\x05\x06", 4) == 0 &&
            rd16le(tail + i + 20) == (int)(tail_len - i - 22)) {
            eocd = tail + i;
            break;
        }
        if (i == 0) break;
    }
    if (eocd == NULL) {
        free(tail);
        set_err(err, "PACKAGE_INVALID", "Gói không phải ZIP hợp lệ");
        return -1;
    }
    /* Copy every field out of the tail buffer before freeing it: `eocd` points
     * into that allocation. */
    int disk = rd16le(eocd + 4), cd_disk = rd16le(eocd + 6);
    int total_disk = rd16le(eocd + 8);
    int total = rd16le(eocd + 10);
    uint32_t cd_size = rd32le(eocd + 12);
    uint32_t cd_off = rd32le(eocd + 16);
    free(tail);
    if (disk != 0 || cd_disk != 0 || total < 0 || total_disk != total ||
        total == 0xffff || cd_size == 0xffffffffu || cd_off == 0xffffffffu) {
        set_err(err, "ZIP64_UNSUPPORTED", "Gói ZIP nhiều phần/ZIP64 không được hỗ trợ");
        return -1;
    }
    if ((uint64_t)cd_off + cd_size > z->fsize || cd_size < (uint32_t)total * 46u) {
        set_err(err, "PACKAGE_INVALID", "Bảng mục lục ZIP bị hỏng");
        return -1;
    }
    uint8_t *cd = malloc(cd_size ? cd_size : 1);
    if (cd == NULL) {
        set_err(err, "OUT_OF_MEMORY", "Không đủ bộ nhớ đọc ZIP");
        return -1;
    }
    if (fseek(z->f, (long)cd_off, SEEK_SET) != 0 ||
        fread(cd, 1, cd_size, z->f) != cd_size) {
        free(cd);
        set_err(err, "PACKAGE_READ_ERROR", "Không đọc được bảng mục lục ZIP");
        return -1;
    }
    z->cap = (size_t)total;
    z->ents = calloc(z->cap ? z->cap : 1, sizeof(zentry_t));
    if (z->ents == NULL) {
        free(cd);
        set_err(err, "OUT_OF_MEMORY", "Không đủ bộ nhớ cho mục lục ZIP");
        return -1;
    }
    size_t pos = 0;
    for (int i = 0; i < total; i++) {
        if (pos + 46 > cd_size || memcmp(cd + pos, "PK\x01\x02", 4) != 0) {
            free(cd);
            set_err(err, "PACKAGE_INVALID", "Mục lục ZIP bị hỏng");
            return -1;
        }
        zentry_t *e = &z->ents[z->n];
        int flags = rd16le(cd + pos + 8);
        int method = rd16le(cd + pos + 10);
        uint32_t comp = rd32le(cd + pos + 20);
        uint32_t uncomp = rd32le(cd + pos + 24);
        int name_len = rd16le(cd + pos + 28);
        int extra_len = rd16le(cd + pos + 30);
        int comment_len = rd16le(cd + pos + 32);
        int disk_start = rd16le(cd + pos + 34);
        uint32_t ext_attr = rd32le(cd + pos + 38);
        uint32_t local_off = rd32le(cd + pos + 42);
        size_t rec = (size_t)46 + name_len + extra_len + comment_len;
        if (pos + rec > cd_size || name_len <= 0) {
            free(cd);
            set_err(err, "PACKAGE_INVALID", "Mục lục ZIP bị cắt");
            return -1;
        }
        const uint8_t *name = cd + pos + 46;
        if (memchr(name, 0, (size_t)name_len) != NULL) {
            free(cd);
            set_err(err, "UNSAFE_ENTRY", "Tên tệp chứa NUL");
            return -1;
        }
        e->name = malloc((size_t)name_len + 1);
        if (e->name == NULL) {
            free(cd);
            set_err(err, "OUT_OF_MEMORY", "Không đủ bộ nhớ");
            return -1;
        }
        memcpy(e->name, name, (size_t)name_len);
        e->name[name_len] = 0;
        e->flags = (uint16_t)flags;
        e->method = (uint16_t)method;
        e->crc = rd32le(cd + pos + 16);
        e->comp_size = comp;
        e->uncomp_size = uncomp;
        e->local_off = local_off;
        e->ext_attr = ext_attr;
        z->n++;
        if (disk_start != 0) {
            free(cd);
            set_err(err, "PACKAGE_INVALID", "ZIP nhiều phần không được hỗ trợ");
            return -1;
        }
        if (flags & 0x0001) {
            free(cd);
            set_err(err, "ENCRYPTED_ENTRY", "Gói chứa tệp ZIP mã hóa không được phép: %s", e->name);
            return -1;
        }
        if (method != 0 && method != 8) {
            free(cd);
            set_err(err, "COMPRESSION_UNSUPPORTED", "Nén ZIP không hỗ trợ (method %d): %s", method, e->name);
            return -1;
        }
        unsigned mode = (ext_attr >> 16) & 0xf000u;
        if (mode == 0xa000u) {
            free(cd);
            set_err(err, "UNSAFE_ENTRY", "Gói chứa symbolic link không được phép: %s", e->name);
            return -1;
        }
        if (mode == 0x4000u || (name_len > 0 && name[name_len - 1] == '/')) {
            free(cd);
            set_err(err, "UNSAFE_ENTRY", "Gói chứa thư mục thô không được phép: %s", e->name);
            return -1;
        }
        if (mode != 0 && mode != 0x8000u) {
            free(cd);
            set_err(err, "UNSAFE_ENTRY", "Loại tệp ZIP không được phép: %s", e->name);
            return -1;
        }
        if (safe_zip_name(e->name, err) != 0) {
            free(cd);
            return -1;
        }
        pos += rec;
    }
    free(cd);
    qsort(z->ents, z->n, sizeof(zentry_t), zip_name_cmp);
    for (size_t i = 1; i < z->n; i++) {
        if (strcmp(z->ents[i - 1].name, z->ents[i].name) == 0) {
            set_err(err, "DUPLICATE_ENTRY", "Gói chứa tệp trùng tên: %s", z->ents[i].name);
            return -1;
        }
    }
    return 0;
}

static zentry_t *zip_find(zip_t *z, const char *name)
{
    size_t lo = 0, hi = z->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(z->ents[mid].name, name);
        if (c == 0) return &z->ents[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

typedef int (*zip_cb)(void *ctx, const uint8_t *data, size_t len);

static int zip_local_data(zip_t *z, const zentry_t *e, uint64_t *data_off,
                          verr_t *err)
{
    if (e->local_off + 30 > z->fsize) {
        set_err(err, "PACKAGE_INVALID", "Header cục bộ ZIP vượt quá tệp");
        return -1;
    }
    uint8_t h[30];
    if (fseek(z->f, (long)e->local_off, SEEK_SET) != 0 ||
        fread(h, 1, sizeof(h), z->f) != sizeof(h) ||
        memcmp(h, "PK\x03\x04", 4) != 0) {
        set_err(err, "PACKAGE_INVALID", "Header cục bộ ZIP bị hỏng");
        return -1;
    }
    int method = rd16le(h + 8);
    int name_len = rd16le(h + 26);
    int extra_len = rd16le(h + 28);
    if (method != e->method) {
        set_err(err, "PACKAGE_INVALID", "Phương thức nén không khớp mục lục: %s", e->name);
        return -1;
    }
    if (e->local_off + 30 + (uint64_t)name_len + (uint64_t)extra_len >
        z->fsize) {
        set_err(err, "PACKAGE_INVALID", "Tên trong header cục bộ vượt quá tệp");
        return -1;
    }
    if ((size_t)name_len != strlen(e->name)) {
        set_err(err, "PACKAGE_INVALID", "Tên header cục bộ không khớp mục lục");
        return -1;
    }
    char ln[QEAF_MAX_NAME];
    if (fread(ln, 1, (size_t)name_len, z->f) != (size_t)name_len ||
        memcmp(ln, e->name, (size_t)name_len) != 0) {
        set_err(err, "PACKAGE_INVALID", "Tên header cục bộ không khớp mục lục");
        return -1;
    }
    uint64_t off = e->local_off + 30 + (uint64_t)name_len + (uint64_t)extra_len;
    if (off + e->comp_size > z->fsize) {
        set_err(err, "PACKAGE_INVALID", "Dữ liệu ZIP vượt quá tệp");
        return -1;
    }
    *data_off = off;
    return 0;
}

static int zip_stream_entry(zip_t *z, const zentry_t *e, zip_cb cb, void *ctx,
                            uint64_t *got_len, verr_t *err)
{
    uint64_t off = 0;
    if (zip_local_data(z, e, &off, err) != 0) return -1;
    if (e->method == 0) {
        if (e->comp_size != e->uncomp_size) {
            set_err(err, "PACKAGE_INVALID", "Kích thước entry STORED không khớp: %s", e->name);
            return -1;
        }
        if (fseek(z->f, (long)off, SEEK_SET) != 0) {
            set_err(err, "PACKAGE_READ_ERROR", "Không đọc được dữ liệu ZIP");
            return -1;
        }
        uint8_t buf[32768];
        uint64_t left = e->uncomp_size, got = 0;
        while (left > 0) {
            size_t want = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
            size_t n = fread(buf, 1, want, z->f);
            if (n == 0) {
                set_err(err, "PACKAGE_READ_ERROR", "Tệp ZIP bị cắt ngắn");
                return -1;
            }
            if (cb(ctx, buf, n) != 0) return -1;
            got += n;
            left -= n;
        }
        if (got_len) *got_len = got;
        return 0;
    }
    /* DEFLATE: delegate decompression to busybox's unzip -p. Arguments are
     * passed directly (no shell), so an entry name cannot inject commands. */
    int pfd[2];
    if (pipe(pfd) != 0) {
        set_err(err, "PACKAGE_READ_ERROR", "Không tạo được pipe giải nén");
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        set_err(err, "PACKAGE_READ_ERROR", "Không fork được tiến trình giải nén");
        return -1;
    }
    if (pid == 0) {
        dup2(pfd[1], 1);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, 2);
            close(dn);
        }
        close(pfd[0]);
        close(pfd[1]);
        execlp("unzip", "unzip", "-p", z->path, e->name, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    uint8_t buf[32768];
    uint64_t got = 0;
    int bad = 0;
    for (;;) {
        ssize_t n = read(pfd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            bad = 1;
            break;
        }
        if (n == 0) break;
        got += (uint64_t)n;
        if (got > e->uncomp_size || cb(ctx, buf, (size_t)n) != 0) {
            bad = 1;
            break;
        }
    }
    /* Drain the pipe if we stopped early so the child does not block, then
     * close our read end. */
    if (bad) {
        while (read(pfd[0], buf, sizeof(buf)) > 0) {}
    }
    close(pfd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    if (bad || !WIFEXITED(st) || WEXITSTATUS(st) != 0 || got != e->uncomp_size) {
        set_err(err, "PACKAGE_READ_ERROR", "Không giải nén được entry: %s", e->name);
        return -1;
    }
    if (got_len) *got_len = got;
    return 0;
}

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
} membuf_t;

static int membuf_cb(void *ctx, const uint8_t *data, size_t len)
{
    membuf_t *m = (membuf_t *)ctx;
    if (len > m->cap - m->len) return -1;
    memcpy(m->buf + m->len, data, len);
    m->len += len;
    return 0;
}

static int zip_read_entry(zip_t *z, const zentry_t *e, size_t max,
                          uint8_t **out, size_t *out_len, verr_t *err)
{
    if (e->uncomp_size > max) {
        set_err(err, "PACKAGE_TOO_LARGE", "Entry quá lớn: %s", e->name);
        return -1;
    }
    uint8_t *buf = malloc((size_t)e->uncomp_size + 1);
    if (buf == NULL) {
        set_err(err, "OUT_OF_MEMORY", "Không đủ bộ nhớ đọc entry: %s", e->name);
        return -1;
    }
    membuf_t mb = {buf, (size_t)e->uncomp_size, 0};
    if (zip_stream_entry(z, e, membuf_cb, &mb, NULL, err) != 0) {
        free(buf);
        return -1;
    }
    buf[mb.len] = 0;
    *out = buf;
    if (out_len) *out_len = mb.len;
    return 0;
}

/* ----------------------------- JSON helpers ----------------------------- */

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
    for (const char *p = open; *p;) {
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

static int json_root(const char *json, const char **start, const char **end)
{
    const char *p = json_skip_ws(json);
    if (*p != '{') return -1;
    const char *close = json_matching_brace(p);
    if (close == NULL) return -1;
    *start = p;
    *end = close;
    return 0;
}

static int json_child_object(const char *json, const char *key,
                             const char **start, const char **end)
{
    int depth = 0;
    for (const char *p = json; *p;) {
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

static const char *json_value_in(const char *start, const char *end,
                                 const char *key)
{
    int depth = 0;
    for (const char *p = start; p < end;) {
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
        if (*q == '\n' || *q == '\r') return -1;
        if (n + 1 < out_len) out[n++] = *q;
        q++;
    }
    if (q >= end) return -1;
    out[n] = 0;
    return 0;
}

static int json_int_in(const char *start, const char *end, const char *key,
                       long *out)
{
    const char *v = json_value_in(start, end, key);
    if (v == NULL || *v < '0' || *v > '9') return -1;
    char *ep = NULL;
    long x = strtol(v, &ep, 10);
    if (ep == v || *ep < ' ' || *ep == ',' || *ep == '}' || *ep == ']') {
        if (ep == v) return -1;
        *out = x;
        return 0;
    }
    return -1;
}

/* JSON string array like ["a", "b"] -> callback for each item. */
static int json_each_array_string(const char *start, const char *end,
                                  const char *key,
                                  int (*cb)(void *, const char *), void *ctx,
                                  int *count)
{
    const char *v = json_value_in(start, end, key);
    if (v == NULL || *v != '[') return -1;
    const char *p = v + 1;
    int n = 0;
    for (;;) {
        p = json_skip_ws(p);
        if (*p == ']') break;
        if (*p != '"') return -1;
        const char *q = json_skip_string(p);
        if (q == NULL || q > end) return -1;
        char item[128];
        size_t len = (size_t)(q - p - 2); /* exclude both quotes */
        if (len >= sizeof(item)) return -1;
        memcpy(item, p + 1, len);
        item[len] = 0;
        if (cb && cb(ctx, item) != 0) return -1;
        n++;
        p = json_skip_ws(q);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == ']') break;
        return -1;
    }
    if (count) *count = n;
    return 0;
}

/* ------------------------------- security ------------------------------- */

static int validate_id(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n > 128) return -1;
    if (id[0] == '.' || id[0] == '/' || id[n - 1] == '.') return -1;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '-' || c == '_'))
            return -1;
    }
    if (strstr(id, "..") != NULL) return -1;
    return 0;
}

static int validate_version(const char *v)
{
    int parts = 0;
    const char *p = v;
    while (*p) {
        if (*p < '0' || *p > '9') return -1;
        while (*p >= '0' && *p <= '9') p++;
        parts++;
        if (parts < 3 && *p == '.') {
            p++;
            continue;
        }
        break;
    }
    return parts == 3 && *p == 0 ? 0 : -1;
}

static const char *ALLOWED_PERMS[] = {
    "ui.display", "storage.read", "storage.write.app",
    "input.receive", "media.read", "net.internet", "ui.overlay",
    "audio.playback", "audio.capture",
};

typedef struct {
    char perms[512];
    int nbits;
} perm_ctx_t;

static int add_perm(void *vctx, const char *name)
{
    perm_ctx_t *ctx = (perm_ctx_t *)vctx;
    int ok = 0;
    for (size_t i = 0; i < sizeof(ALLOWED_PERMS) / sizeof(ALLOWED_PERMS[0]); i++) {
        if (strcmp(name, ALLOWED_PERMS[i]) == 0) ok = 1;
    }
    if (!ok) return -1;
    size_t cur = strlen(ctx->perms);
    if (strlen(name) + (cur ? 1 : 0) >= sizeof(ctx->perms) - cur) return -1;
    if (cur) strcat(ctx->perms, ",");
    strcat(ctx->perms, name);
    ctx->nbits++;
    return 0;
}

static int arch_cb(void *vctx, const char *name)
{
    int *found_arm = (int *)vctx;
    if (strcmp(name, "arm64") == 0 || strcmp(name, "aarch64") == 0) *found_arm = 1;
    return 0;
}

static uint32_t fnv1a32(const uint8_t *data, size_t len)
{
    uint32_t v = 0x811C9DC5u;
    for (size_t i = 0; i < len; i++) {
        v ^= data[i];
        v *= 0x01000193u;
    }
    return v;
}

/* Validate a .qen module without mapping it. Mirrors qen_loader.c and
 * SDK/compiler/qen.py; no 8 MiB cap (module_size is a uint32 field). */
static int validate_qen(const uint8_t *m, size_t len, int manifest_abi,
                        verr_t *err)
{
    if (len < 64 || len > 0xFFFFFFFFu) {
        set_err(err, "MODULE_INVALID", "Module .qen có kích thước không hợp lệ");
        return -1;
    }
    if (memcmp(m, "QEAF-QEN1", 9) != 0) {
        set_err(err, "MODULE_INVALID", "Module .qen sai magic");
        return -1;
    }
    uint32_t module_version = m[9];
    uint32_t abi = m[10];
    uint32_t arch = m[11];
    uint32_t flags = m[12];
    uint32_t header_size = (uint32_t)rd16le(m + 13);
    uint32_t section_count = (uint32_t)rd16le(m + 15);
    uint32_t module_size = rd32le(m + 17);
    uint32_t code_size = rd32le(m + 21);
    uint32_t rodata_size = rd32le(m + 25);
    uint32_t data_size = rd32le(m + 29);
    uint32_t bss_size = rd32le(m + 33);
    uint32_t entry_off = rd32le(m + 37);
    uint32_t imports_size = rd32le(m + 41);
    uint32_t exports_size = rd32le(m + 45);
    uint32_t payload_hash = rd32le(m + 49);
    uint32_t min_api = (uint32_t)rd16le(m + 53);
    if (module_version != 1) {
        set_err(err, "MODULE_INVALID", "Module .qen sai phiên bản định dạng");
        return -1;
    }
    if (abi < 2 || abi > 11) {
        set_err(err, "ABI_UNSUPPORTED", "ABI module %u không được hỗ trợ", abi);
        return -1;
    }
    if (arch != 1) {
        const char *march = arch == 2 ? "x86_64" : "không xác định";
        set_err(err, "ARCH_UNSUPPORTED",
                "Ứng dụng có module %s; thiết bị này cần arm64", march);
        return -1;
    }
    if (flags != 0 || header_size != 64 || section_count > 16 ||
        module_size != (uint32_t)len || min_api != abi) {
        set_err(err, "MODULE_INVALID", "Header module .qen không hợp lệ");
        return -1;
    }
    if (manifest_abi > 0 && (uint32_t)manifest_abi != abi) {
        set_err(err, "MODULE_INVALID",
                "ABI module %u không khớp manifest %d", abi, manifest_abi);
        return -1;
    }
    uint64_t payload_section_sizes = (uint64_t)code_size + rodata_size +
                                     data_size + imports_size + exports_size;
    if (payload_section_sizes > (uint64_t)module_size - 64u) {
        set_err(err, "MODULE_INVALID", "Kích thước section module vượt quá module");
        return -1;
    }
    if (payload_hash != fnv1a32(m + 64, (size_t)module_size - 64u)) {
        set_err(err, "MODULE_INVALID", "Hash payload module .qen không khớp");
        return -1;
    }
    if (code_size > 0 && entry_off >= code_size) {
        set_err(err, "MODULE_INVALID", "Điểm vào module nằm ngoài code");
        return -1;
    }
    const uint8_t *payload = m + 64;
    uint32_t imports_off = code_size + rodata_size + data_size;
    uint32_t exports_off = imports_off + imports_size;
    char want_import[32];
    snprintf(want_import, sizeof(want_import), "qeaf_app_api_v%u", abi);
    int seen_import = 0;
    for (uint32_t i = 0; i < imports_size;) {
        const uint8_t *nul = memchr(payload + imports_off + i, 0,
                                    (size_t)(imports_size - i));
        if (nul == NULL) {
            set_err(err, "MODULE_INVALID", "Bảng import module bị lỗi");
            return -1;
        }
        const char *name = (const char *)(payload + imports_off + i);
        size_t n = (size_t)(nul - (const uint8_t *)name);
        if (n == 0) {
            set_err(err, "MODULE_INVALID", "Tên import rỗng");
            return -1;
        }
        if (n == strlen(want_import) && memcmp(name, want_import, n) == 0)
            seen_import = 1;
        for (uint32_t other = 2; other <= 11; other++) {
            if (other == abi) continue;
            char oname[32];
            snprintf(oname, sizeof(oname), "qeaf_app_api_v%u", other);
            if (n == strlen(oname) && memcmp(name, oname, n) == 0) {
                set_err(err, "MODULE_INVALID",
                        "Module import bảng API khác ABI khai báo");
                return -1;
            }
        }
        i += (uint32_t)n + 1u;
    }
    if (!seen_import) {
        set_err(err, "MODULE_INVALID", "Module thiếu import %s", want_import);
        return -1;
    }
    int have_create = 0, have_start = 0, have_stop = 0, have_destroy = 0;
    for (uint32_t i = 0; i < exports_size;) {
        const uint8_t *nul = memchr(payload + exports_off + i, 0,
                                    (size_t)(exports_size - i));
        if (nul == NULL) {
            set_err(err, "MODULE_INVALID", "Bảng export module bị lỗi");
            return -1;
        }
        const char *name = (const char *)(payload + exports_off + i);
        size_t n = (size_t)(nul - (const uint8_t *)name);
        size_t rec = n + 1 + 4;
        if (n == 0 || i + rec > exports_size) {
            set_err(err, "MODULE_INVALID", "Bản ghi export module không hợp lệ");
            return -1;
        }
        uint32_t off = rd32le(nul + 1);
        if (code_size > 0 && off >= code_size) {
            set_err(err, "MODULE_INVALID", "Export module nằm ngoài code");
            return -1;
        }
        if (n == 6 && memcmp(name, "create", 6) == 0) have_create = 1;
        if (n == 5 && memcmp(name, "start", 5) == 0) have_start = 1;
        if (n == 4 && memcmp(name, "stop", 4) == 0) have_stop = 1;
        if (n == 7 && memcmp(name, "destroy", 7) == 0) have_destroy = 1;
        i += (uint32_t)rec;
    }
    if (!have_create || !have_start || !have_stop || !have_destroy) {
        set_err(err, "MODULE_INVALID",
                "Module thiếu export bắt buộc (create/start/stop/destroy)");
        return -1;
    }
    (void)bss_size;
    return 0;
}

/* ----------------------------- verification ----------------------------- */

typedef struct {
    int in_hmac;
    int in_pub;
    hmac_sha256_ctx *hmac;
    sha256_ctx *pub;
} hash_ctx_t;

static int hash_entry_cb(void *vctx, const uint8_t *data, size_t len)
{
    hash_ctx_t *ctx = (hash_ctx_t *)vctx;
    if (ctx->in_hmac) hmac_sha256_update(ctx->hmac, data, len);
    if (ctx->in_pub) sha256_update(ctx->pub, data, len);
    return 0;
}

static void hash_framing(hash_ctx_t *ctx, const char *name, uint32_t len)
{
    uint8_t le[4] = {
        (uint8_t)(len & 0xffu), (uint8_t)((len >> 8) & 0xffu),
        (uint8_t)((len >> 16) & 0xffu), (uint8_t)((len >> 24) & 0xffu),
    };
    if (ctx->in_hmac) {
        hmac_sha256_update(ctx->hmac, name, strlen(name) + 1);
        hmac_sha256_update(ctx->hmac, le, 4);
    }
    if (ctx->in_pub) {
        sha256_update(ctx->pub, name, strlen(name) + 1);
        sha256_update(ctx->pub, le, 4);
    }
}

static int hash_sha256_cb(void *vctx, const uint8_t *data, size_t len)
{
    sha256_update((sha256_ctx *)vctx, data, len);
    return 0;
}

static int verify_zip_signatures(zip_t *z, int outer_vqea, char *sig_out,
                                 size_t sig_cap, char *pub_fingerprint,
                                 size_t fp_cap, char *pub_key_id, size_t kid_cap,
                                 char *pub_name, size_t name_cap,
                                 int *publisher_signed, verr_t *err)
{
    hmac_sha256_ctx hmac;
    hmac_sha256_init(&hmac, (const uint8_t *)QEAF_DEV_KEY,
                     strlen(QEAF_DEV_KEY));
    const char *sig_header = outer_vqea ? QEAF_VQEA_SIG_HEADER : QEAF_SIG_HEADER;
    hmac_sha256_update(&hmac, sig_header, strlen(sig_header) + 1);
    sha256_ctx pub_ctx;
    sha256_init(&pub_ctx);
    sha256_update(&pub_ctx, QEAF_PUBLISHER_HEADER,
                  strlen(QEAF_PUBLISHER_HEADER) + 1);
    int have_sig = 0;
    int have_pub = 0;
    for (size_t i = 0; i < z->n; i++) {
        zentry_t *e = &z->ents[i];
        int is_sig = strcmp(e->name, "SIGNATURE") == 0;
        int is_pub = strcmp(e->name, "PUBLISHER.SIG") == 0;
        if (is_sig) have_sig = 1;
        if (is_pub) have_pub = 1;
        hash_ctx_t hc;
        hc.in_hmac = !is_sig;
        hc.in_pub = !outer_vqea && !is_sig && !is_pub;
        hc.hmac = &hmac;
        hc.pub = &pub_ctx;
        if (!hc.in_hmac && !hc.in_pub) continue;
        if (e->uncomp_size > 0xffffffffu) {
            set_err(err, "PACKAGE_INVALID", "Entry quá lớn cho định dạng gói");
            return -1;
        }
        hash_framing(&hc, e->name, e->uncomp_size);
        uint64_t got = 0;
        if (zip_stream_entry(z, e, hash_entry_cb, &hc, &got, err) != 0)
            return -1;
        if (got != e->uncomp_size) {
            set_err(err, "PACKAGE_INVALID", "Kích thước entry không khớp: %s", e->name);
            return -1;
        }
    }
    if (!have_sig) {
        set_err(err, outer_vqea ? "VQEA_SIGNATURE_MISSING" : "SIGNATURE_MISSING",
                "Gói không có chữ ký SIGNATURE");
        return -1;
    }
    zentry_t *se = zip_find(z, "SIGNATURE");
    uint8_t *sb = NULL;
    size_t slen = 0;
    if (zip_read_entry(z, se, QEAF_MAX_SIGNATURE, &sb, &slen, err) != 0)
        return -1;
    /* Trim surrounding whitespace like the SDK/host checks do not, but accept
     * a trailing newline from hand-edited packages. */
    while (slen > 0 && (sb[slen - 1] == '\n' || sb[slen - 1] == '\r' ||
                        sb[slen - 1] == ' ' || sb[slen - 1] == '\t'))
        sb[--slen] = 0;
    if (!is_hex_lower((char *)sb, 64)) {
        free(sb);
        set_err(err, outer_vqea ? "VQEA_SIGNATURE_INVALID" : "SIGNATURE_INVALID",
                "Chữ ký SIGNATURE phải là 64 ký tự hex thường");
        return -1;
    }
    uint8_t hmac_out[32];
    hmac_sha256_final(&hmac, hmac_out);
    char expect[65];
    hex_encode(hmac_out, 32, expect);
    if (!const_eq(expect, (char *)sb, 64)) {
        free(sb);
        set_err(err, outer_vqea ? "VQEA_SIGNATURE_INVALID" : "SIGNATURE_INVALID",
                "Chữ ký số không hợp lệ hoặc gói đã bị sửa đổi");
        return -1;
    }
    free(sb);
    if (sig_out && sig_cap) snprintf(sig_out, sig_cap, "hmac-sha256");

    *publisher_signed = 0;
    if (pub_fingerprint && fp_cap) pub_fingerprint[0] = 0;
    if (pub_key_id && kid_cap) pub_key_id[0] = 0;
    if (pub_name && name_cap) pub_name[0] = 0;
    if (outer_vqea || !have_pub) return 0;
    zentry_t *pe = zip_find(z, "PUBLISHER.SIG");
    uint8_t *pb = NULL;
    size_t plen = 0;
    if (zip_read_entry(z, pe, QEAF_MAX_PUBLISHER, &pb, &plen, err) != 0)
        return -1;
    const char *root_s = NULL, *root_e = NULL;
    if (json_root((const char *)pb, &root_s, &root_e) != 0) {
        free(pb);
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "PUBLISHER.SIG không phải JSON hợp lệ");
        return -1;
    }
    char scheme[32] = "", key_hex[128] = "", sig_hex[256] = "";
    char fp_field[128] = "", kid_field[64] = "", pname[200] = "";
    if (json_string_in(root_s, root_e, "scheme", scheme, sizeof(scheme)) != 0 ||
        strcmp(scheme, "ed25519") != 0 ||
        json_string_in(root_s, root_e, "public_key", key_hex, sizeof(key_hex)) != 0 ||
        json_string_in(root_s, root_e, "signature", sig_hex, sizeof(sig_hex)) != 0) {
        free(pb);
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "PUBLISHER.SIG thiếu scheme/public_key/signature");
        return -1;
    }
    json_string_in(root_s, root_e, "fingerprint", fp_field, sizeof(fp_field));
    json_string_in(root_s, root_e, "key_id", kid_field, sizeof(kid_field));
    json_string_in(root_s, root_e, "name", pname, sizeof(pname));
    uint8_t pub[32], sig[64];
    if (hex_decode(key_hex, pub, sizeof(pub)) != 0 ||
        hex_decode(sig_hex, sig, sizeof(sig)) != 0) {
        free(pb);
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "PUBLISHER.SIG có public_key/signature sai độ dài");
        return -1;
    }
    free(pb);
    uint8_t pub_digest[32];
    sha256_final(&pub_ctx, pub_digest);
    if (!ed25519_verify(pub, pub_digest, sizeof(pub_digest), sig)) {
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "Chữ ký nhà phát triển (Ed25519) không hợp lệ hoặc gói đã bị sửa đổi");
        return -1;
    }
    uint8_t fpb[32];
    sha256_ctx fctx;
    sha256_init(&fctx);
    sha256_update(&fctx, pub, sizeof(pub));
    sha256_final(&fctx, fpb);
    char fp[65], kid[17];
    hex_encode(fpb, 32, fp);
    memcpy(kid, fp, 16);
    kid[16] = 0;
    if (fp_field[0] && strcmp(fp_field, fp) != 0) {
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "Fingerprint trong PUBLISHER.SIG không khớp khóa công khai");
        return -1;
    }
    if (kid_field[0] && strcmp(kid_field, kid) != 0) {
        set_err(err, "PUBLISHER_SIGNATURE_INVALID",
                "key_id trong PUBLISHER.SIG không khớp khóa công khai");
        return -1;
    }
    if (pub_fingerprint && fp_cap) snprintf(pub_fingerprint, fp_cap, "%s", fp);
    if (pub_key_id && kid_cap) snprintf(pub_key_id, kid_cap, "%s", kid);
    if (pub_name && name_cap) clean_value(pname, pub_name, name_cap);
    if (sig_out && sig_cap) snprintf(sig_out, sig_cap, "hmac-sha256+ed25519");
    *publisher_signed = 1;
    return 0;
}

static int trusted_publisher(const char *fingerprint)
{
    if (fingerprint == NULL || fingerprint[0] == 0) return 0;
    const char *path = getenv("QEAF_TRUST_FILE");
    if (path == NULL || path[0] == 0) path = "/opt/state/qeaf/trusted_publishers";
    FILE *f = fopen(path, "r");
    if (f == NULL) return 0;
    char line[256];
    int trusted = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\0') continue;
        char fp[80];
        if (sscanf(p, "%79s", fp) == 1 && strcmp(fp, fingerprint) == 0) {
            trusted = 1;
            break;
        }
    }
    fclose(f);
    return trusted;
}

/* Verify an inner .qeapp (or a plain top-level .qeapp). */
static int verify_qeapp(const char *pkg, verr_t *err)
{
    zip_t z;
    if (zip_open(pkg, &z, err) != 0) {
        zip_close(&z);
        return -1;
    }
    char sig_scheme[64] = "", fp[65] = "", kid[17] = "", pub_name[200] = "";
    int pub_signed = 0;
    if (verify_zip_signatures(&z, 0, sig_scheme, sizeof(sig_scheme), fp, sizeof(fp),
                              kid, sizeof(kid), pub_name, sizeof(pub_name),
                              &pub_signed, err) != 0) {
        zip_close(&z);
        return -1;
    }
    zentry_t *me = zip_find(&z, "manifest.json");
    if (me == NULL) {
        zip_close(&z);
        set_err(err, "MANIFEST_MISSING", "Gói thiếu manifest.json");
        return -1;
    }
    uint8_t *mb = NULL;
    size_t mlen = 0;
    if (zip_read_entry(&z, me, QEAF_MAX_MANIFEST, &mb, &mlen, err) != 0) {
        zip_close(&z);
        return -1;
    }
    const char *root_s = NULL, *root_e = NULL;
    if (json_root((const char *)mb, &root_s, &root_e) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.json không phải JSON hợp lệ");
        return -1;
    }
    char format[32] = "", id[160] = "", name[200] = "", version[64] = "";
    char entry[256] = "", icon_path[128] = "";
    long fmt_ver = 0, abi = 0;
    if (json_string_in(root_s, root_e, "format", format, sizeof(format)) != 0 ||
        strcmp(format, "qeapp") != 0 ||
        json_int_in(root_s, root_e, "format_version", &fmt_ver) != 0 ||
        json_string_in(root_s, root_e, "id", id, sizeof(id)) != 0 ||
        json_string_in(root_s, root_e, "name", name, sizeof(name)) != 0 ||
        json_string_in(root_s, root_e, "version", version, sizeof(version)) != 0 ||
        json_string_in(root_s, root_e, "entry", entry, sizeof(entry)) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.json thiếu trường bắt buộc");
        return -1;
    }
    if (fmt_ver != 2) {
        free(mb);
        zip_close(&z);
        set_err(err, "FORMAT_UNSUPPORTED", "Chỉ hỗ trợ gói QEAF format_version 2 (native)");
        return -1;
    }
    if (validate_id(id) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "id ứng dụng không hợp lệ: %s", id);
        return -1;
    }
    if (name[0] == 0 || has_control(name) || strlen(name) > 180) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "Tên ứng dụng không hợp lệ");
        return -1;
    }
    if (validate_version(version) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "Phiên bản ứng dụng không hợp lệ: %s", version);
        return -1;
    }
    if (has_control(id) || has_control(version)) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "Manifest chứa ký tự điều khiển");
        return -1;
    }
    if (json_int_in(root_s, root_e, "abi_version", &abi) != 0 ||
        abi < 2 || abi > 11) {
        free(mb);
        zip_close(&z);
        set_err(err, "ABI_UNSUPPORTED", "abi_version phải là 2..11");
        return -1;
    }
    if (entry[0] == 0 || strlen(entry) >= 128 || entry[0] == '/' ||
        strstr(entry, "..") != NULL || strchr(entry, '\\') != NULL) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "Đường dẫn entry không hợp lệ");
        return -1;
    }
    size_t elen = strlen(entry);
    if (elen < 4 || strcmp(entry + elen - 4, ".qen") != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "entry phải là tệp .qen");
        return -1;
    }
    /* architecture must be exactly arm64/aarch64. */
    int arm_ok = 0;
    int arch_count = 0;
    if (json_each_array_string(root_s, root_e, "architecture", arch_cb,
                               &arm_ok, &arch_count) != 0 ||
        arch_count != 1) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "architecture phải có đúng một kiến trúc");
        return -1;
    }
    if (!arm_ok) {
        char arch_first[64] = "x86_64";
        /* Pull the first string only for the friendly error message. */
        const char *av = json_value_in(root_s, root_e, "architecture");
        if (av != NULL && *av == '[') {
            const char *q = strchr(av, '"');
            const char *q2 = q ? strchr(q + 1, '"') : NULL;
            if (q && q2 && (size_t)(q2 - q - 1) < sizeof(arch_first)) {
                memcpy(arch_first, q + 1, (size_t)(q2 - q - 1));
                arch_first[q2 - q - 1] = 0;
            }
        }
        free(mb);
        zip_close(&z);
        set_err(err, "ARCH_UNSUPPORTED",
                "Ứng dụng chỉ hỗ trợ kiến trúc %s; thiết bị này cần arm64",
                arch_first);
        return -1;
    }
    perm_ctx_t perms;
    memset(&perms, 0, sizeof(perms));
    int perm_count = 0;
    if (json_each_array_string(root_s, root_e, "permissions", add_perm, &perms,
                               &perm_count) != 0) {
        if (strstr(json_value_in(root_s, root_e, "permissions")
                       ? json_value_in(root_s, root_e, "permissions") : "", "[")
            == NULL) {
            /* fallthrough: missing array handled below */
        }
        free(mb);
        zip_close(&z);
        set_err(err, "PERMISSION_UNKNOWN", "Manifest chứa quyền không hợp lệ/không hỗ trợ");
        return -1;
    }
    icon_path[0] = 0;
    if (json_string_in(root_s, root_e, "icon", icon_path, sizeof(icon_path)) == 0) {
        if (strcmp(icon_path, "assets/icon.rgba") != 0) {
            free(mb);
            zip_close(&z);
            set_err(err, "MANIFEST_INVALID", "icon phải là assets/icon.rgba");
            return -1;
        }
    }
    free(mb);
    zentry_t *ie = zip_find(&z, "assets/icon.rgba");
    if (ie == NULL) {
        zip_close(&z);
        set_err(err, "ICON_MISSING", "Gói thiếu assets/icon.rgba");
        return -1;
    }
    if (ie->uncomp_size != QEAF_ICON_SIZE) {
        zip_close(&z);
        set_err(err, "ICON_INVALID",
                "Icon phải có đúng 16384 byte (64x64 BGRA), gói có %u byte",
                (unsigned)ie->uncomp_size);
        return -1;
    }
    zentry_t *qe = zip_find(&z, entry);
    if (qe == NULL) {
        zip_close(&z);
        set_err(err, "ENTRY_MISSING", "Không tìm thấy module trong gói: %s", entry);
        return -1;
    }
    if (qe->uncomp_size > 0xFFFFFFFFu) {
        zip_close(&z);
        set_err(err, "MODULE_INVALID", "Module quá lớn cho định dạng QEN1");
        return -1;
    }
    uint8_t *mod = NULL;
    size_t mod_len = 0;
    /* No artificial module ceiling: QEN1 module_size is uint32 (~4 GiB) and
     * malloc failure is reported cleanly as OUT_OF_MEMORY. */
    if (zip_read_entry(&z, qe, (size_t)qe->uncomp_size, &mod, &mod_len, err) != 0) {
        zip_close(&z);
        return -1;
    }
    if (validate_qen(mod, mod_len, (int)abi, err) != 0) {
        free(mod);
        zip_close(&z);
        return -1;
    }
    free(mod);
    zip_close(&z);
    int trusted = trusted_publisher(pub_signed ? fp : "");
    char clean_name[200], clean_pname[200];
    clean_value(name, clean_name, sizeof(clean_name));
    clean_value(pub_name, clean_pname, sizeof(clean_pname));
    printf("VERIFY type=QEAPP\n");
    printf("VERIFY id=%s\n", id);
    printf("VERIFY name=%s\n", clean_name);
    printf("VERIFY version=%s\n", version);
    printf("VERIFY entry=%s\n", entry);
    printf("VERIFY abi=%ld\n", abi);
    printf("VERIFY arch=arm64\n");
    printf("VERIFY signed=1\n");
    printf("VERIFY signature=%s\n", sig_scheme);
    printf("VERIFY publisher_signed=%d\n", pub_signed);
    if (pub_signed) {
        printf("VERIFY publisher_key_id=%s\n", kid);
        printf("VERIFY publisher_name=%s\n", clean_pname);
        printf("VERIFY publisher_fingerprint=%s\n", fp);
        printf("VERIFY publisher_trusted=%d\n", trusted);
    } else {
        printf("VERIFY publisher_key_id=\n");
        printf("VERIFY publisher_name=\n");
        printf("VERIFY publisher_fingerprint=\n");
        printf("VERIFY publisher_trusted=0\n");
    }
    printf("VERIFY permissions=%s\n", perms.perms);
    /* Also emit one PERM line per permission for simple shells. */
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", perms.perms);
    char *save = NULL;
    for (char *tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
        printf("PERM %s\n", tok);
    printf("OK\n");
    return 0;
}

/* Verify a .vqea outer container and its payload SHA-256/size. */
static int verify_vqea_outer(const char *pkg, verr_t *err)
{
    zip_t z;
    if (zip_open(pkg, &z, err) != 0) {
        zip_close(&z);
        return -1;
    }
    char sig_scheme[64] = "", fp[65] = "", kid[17] = "", pub_name[200] = "";
    int pub_signed = 0;
    if (verify_zip_signatures(&z, 1, sig_scheme, sizeof(sig_scheme), fp, sizeof(fp),
                              kid, sizeof(kid), pub_name, sizeof(pub_name),
                              &pub_signed, err) != 0) {
        zip_close(&z);
        return -1;
    }
    zentry_t *me = zip_find(&z, "manifest.vqea.json");
    if (me == NULL) {
        zip_close(&z);
        set_err(err, "MANIFEST_MISSING", "Gói .vqea thiếu manifest.vqea.json");
        return -1;
    }
    uint8_t *mb = NULL;
    size_t mlen = 0;
    if (zip_read_entry(&z, me, QEAF_MAX_MANIFEST, &mb, &mlen, err) != 0) {
        zip_close(&z);
        return -1;
    }
    const char *root_s = NULL, *root_e = NULL;
    if (json_root((const char *)mb, &root_s, &root_e) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.vqea.json không phải JSON hợp lệ");
        return -1;
    }
    char format[32] = "", id[160] = "", name[200] = "", version[64] = "";
    char entry[256] = "", pkg_path[256] = "", want_sha[80] = "";
    long fmt_ver = 0;
    if (json_string_in(root_s, root_e, "format", format, sizeof(format)) != 0 ||
        strcmp(format, "vqea") != 0 ||
        json_int_in(root_s, root_e, "format_version", &fmt_ver) != 0 ||
        fmt_ver != 1 ||
        json_string_in(root_s, root_e, "id", id, sizeof(id)) != 0 ||
        json_string_in(root_s, root_e, "name", name, sizeof(name)) != 0 ||
        json_string_in(root_s, root_e, "version", version, sizeof(version)) != 0 ||
        json_string_in(root_s, root_e, "entry", entry, sizeof(entry)) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.vqea.json thiếu trường hợp lệ");
        return -1;
    }
    const char *pkg_s = NULL, *pkg_e = NULL;
    if (json_child_object((const char *)mb, "package", &pkg_s, &pkg_e) != 0 ||
        json_string_in(pkg_s, pkg_e, "path", pkg_path, sizeof(pkg_path)) != 0 ||
        json_string_in(pkg_s, pkg_e, "sha256", want_sha, sizeof(want_sha)) != 0) {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.vqea.json thiếu package path/sha256");
        return -1;
    }
    const char *szv = json_value_in(pkg_s, pkg_e, "size");
    if (szv == NULL || *szv < '0' || *szv > '9') {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "manifest.vqea.json thiếu package size");
        return -1;
    }
    char *sze = NULL;
    unsigned long long want_size = strtoull(szv, &sze, 10);
    if (sze == szv || *sze == '.') {
        free(mb);
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "package size không hợp lệ");
        return -1;
    }
    free(mb);
    if (strcmp(pkg_path, entry) != 0) {
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "package.path không khớp entry");
        return -1;
    }
    if (has_control(id) || validate_id(id) != 0 || has_control(name) ||
        has_control(version) || validate_version(version) != 0) {
        zip_close(&z);
        set_err(err, "MANIFEST_INVALID", "Thông tin ứng dụng trong manifest.vqea.json không hợp lệ");
        return -1;
    }
    zentry_t *pe = zip_find(&z, entry);
    if (pe == NULL) {
        zip_close(&z);
        set_err(err, "PAYLOAD_MISSING", "Không tìm thấy payload trong .vqea: %s", entry);
        return -1;
    }
    if (!is_hex_lower(want_sha, 64)) {
        zip_close(&z);
        set_err(err, "PAYLOAD_HASH_INVALID", "package.sha256 không hợp lệ");
        return -1;
    }
    if ((unsigned long long)pe->uncomp_size != want_size) {
        zip_close(&z);
        set_err(err, "PAYLOAD_SIZE_MISMATCH",
                "Kích thước payload không khớp manifest.vqea.json");
        return -1;
    }
    sha256_ctx sctx;
    sha256_init(&sctx);
    uint64_t got = 0;
    if (zip_stream_entry(&z, pe, hash_sha256_cb, &sctx, &got, err) != 0) {
        zip_close(&z);
        return -1;
    }
    if (got != want_size) {
        zip_close(&z);
        set_err(err, "PAYLOAD_SIZE_MISMATCH",
                "Kích thước payload không khớp manifest.vqea.json");
        return -1;
    }
    uint8_t digest[32];
    sha256_final(&sctx, digest);
    char got_hex[65];
    hex_encode(digest, 32, got_hex);
    if (!const_eq(got_hex, want_sha, 64)) {
        zip_close(&z);
        set_err(err, "PAYLOAD_HASH_INVALID",
                "SHA-256 payload không khớp manifest.vqea.json");
        return -1;
    }
    zip_close(&z);
    printf("VERIFY type=VQEA\n");
    printf("VERIFY id=%s\n", id);
    printf("VERIFY name=%.190s\n", name);
    printf("VERIFY version=%s\n", version);
    printf("VERIFY payload=%s\n", entry);
    printf("VERIFY payload_sha256=%s\n", got_hex);
    printf("OK\n");
    return 0;
}

/* VQEAF Container Format v1.0 (`.qeapp`/`.vqea`/`.vqe` written from Phase 2 on).
 *
 * pkg_container_open() already verifies the header CRC, the payload CRC and the
 * archive SHA-256 while streaming, so a package that gets past it has been
 * authenticated at archive level; the entry hashes then bind each payload file
 * to the manifest. A trailerless container is reported as legacy_unverified
 * rather than silently trusted. */
static int verify_container(const char *path, verr_t *err)
{
    pkg_container_t pkg;
    char detail[220];
    int state = pkg_container_open(path, &pkg, detail, sizeof detail);
    if (state != 0) {
        set_err(err, "CONTAINER_INVALID", "%s",
                state == 1 ? "không phải hộp VQEAF v1.0" : detail);
        return -1;
    }
    if (pkg_container_verify_entries(&pkg, detail, sizeof detail) != 0) {
        set_err(err, "ENTRY_HASH_INVALID", "%s", detail);
        pkg_container_close(&pkg);
        return -1;
    }
    char id[192] = "", name[192] = "", version[64] = "";
    char entry_name[PKG_CONTAINER_PATH_MAX] = "";
    pkg_container_manifest_string(&pkg, "id", id, sizeof id);
    pkg_container_manifest_string(&pkg, "name", name, sizeof name);
    pkg_container_manifest_string(&pkg, "version", version, sizeof version);
    pkg_container_manifest_string(&pkg, "entry", entry_name, sizeof entry_name);
    if (has_control(id) || validate_id(id) != 0) {
        set_err(err, "MANIFEST_INVALID", "id trong manifest v1.0 không hợp lệ");
        pkg_container_close(&pkg);
        return -1;
    }
    if (has_control(name) || has_control(version) || validate_version(version) != 0) {
        set_err(err, "MANIFEST_INVALID", "Tên/phiên bản trong manifest v1.0 không hợp lệ");
        pkg_container_close(&pkg);
        return -1;
    }
    const char *kind = pkg.header.type_id == QEAF_CONTAINER_TYPE_APP ? "app"
                     : pkg.header.type_id == QEAF_CONTAINER_TYPE_ASSET ? "asset"
                     : "module";
    char archive_hex[65] = "-";
    if (pkg.has_trailer) hex_encode(pkg.trailer.archive_sha256, 32, archive_hex);

    printf("VERIFY type=VQEAF1\n");
    printf("VERIFY kind=%s\n", kind);
    printf("VERIFY id=%s\n", id);
    printf("VERIFY name=%.190s\n", name);
    printf("VERIFY version=%s\n", version);
    printf("VERIFY entry=%s\n", entry_name);
    printf("VERIFY trust=%s\n", pkg.has_trailer ? "verified" : "legacy_unverified");
    printf("VERIFY entries=%d\n", pkg.entry_count);
    printf("VERIFY signed=%s\n", pkg.has_signature ? "ed25519" : "none");
    if (pkg.has_signature) {
        printf("VERIFY signature_key=%s\n", pkg.signature_public_key);
        printf("VERIFY signature_fingerprint=%.78s\n", pkg.signature_fingerprint);
    }
    if (pkg.has_delta) {
        printf("VERIFY delta=copy-range/1\n");
        printf("VERIFY delta_base_sha256=%.64s\n", pkg.base_sha256);
        printf("VERIFY delta_target_sha256=%.64s\n", pkg.delta_target_sha256);
        printf("VERIFY delta_target_size=%llu\n",
               (unsigned long long)pkg.delta_target_size);
    }
    printf("VERIFY archive_sha256=%s\n", archive_hex);
    printf("OK\n");
    pkg_container_close(&pkg);
    return 0;
}

static int is_container_file(const char *path)
{
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) return 0;
    unsigned char magic[4];
    size_t got = fread(magic, 1, sizeof magic, stream);
    fclose(stream);
    return got == sizeof magic && memcmp(magic, QEAF_CONTAINER_MAGIC, 4) == 0;
}

/* Rebuild a delta container's target from `base` and verify the result. */
static int apply_delta(const char *delta_path, const char *base_path,
                       const char *out_path)
{
    pkg_container_t pkg;
    char detail[220];
    int state = pkg_container_open(delta_path, &pkg, detail, sizeof detail);
    if (state != 0) {
        printf("ERROR CONTAINER_INVALID %s\n",
               state == 1 ? "không phải hộp VQEAF v1.0" : detail);
        return 1;
    }
    if (!pkg.has_delta) {
        pkg_container_close(&pkg);
        printf("ERROR NOT_A_DELTA hộp không đặt FLAG_DELTA\n");
        return 1;
    }
    unsigned char *rebuilt = NULL;
    size_t rebuilt_len = 0;
    if (pkg_container_apply_delta(&pkg, base_path, &rebuilt, &rebuilt_len,
                                  detail, sizeof detail) != 0) {
        pkg_container_close(&pkg);
        printf("ERROR DELTA_REJECTED %s\n", detail);
        return 1;
    }
    printf("DELTA_OK base=%s target=%zu bytes sha256=%.64s\n",
           base_path, rebuilt_len, pkg.delta_target_sha256);
    int rc = 0;
    if (out_path != NULL) {
        FILE *stream = fopen(out_path, "wb");
        if (stream == NULL) {
            printf("ERROR WRITE không ghi được %s\n", out_path);
            free(rebuilt);
            pkg_container_close(&pkg);
            return 1;
        }
        size_t wrote = fwrite(rebuilt, 1, rebuilt_len, stream);
        fclose(stream);
        if (wrote != rebuilt_len) {
            printf("ERROR WRITE ghi thiếu vào %s\n", out_path);
            rc = 1;
        } else {
            printf("DELTA_WROTE %s\n", out_path);
        }
    }
    free(rebuilt);
    pkg_container_close(&pkg);
    return rc;
}

int main(int argc, char **argv)
{
    if (argc == 2 && (strcmp(argv[1], "--help") == 0 ||
                      strcmp(argv[1], "-h") == 0)) {
        printf("usage: qeaf-verify <package.qeapp|.vqea|.vqe>\n"
               "       qeaf-verify <delta.vqea> --apply-delta <base> [-o <out>]\n");
        return 0;
    }
    if (argc >= 4 && strcmp(argv[2], "--apply-delta") == 0) {
        const char *out = argc >= 6 && strcmp(argv[4], "-o") == 0 ? argv[5] : NULL;
        return apply_delta(argv[1], argv[3], out);
    }
    if (argc != 2) {
        printf("ERROR ARG usage: qeaf-verify <package>\n");
        return 1;
    }
    verr_t err;
    memset(&err, 0, sizeof(err));
    if (is_container_file(argv[1])) {
        if (verify_container(argv[1], &err) != 0) {
            printf("ERROR %s %s\n", err.code[0] ? err.code : "PACKAGE_INVALID",
                   err.msg[0] ? err.msg : "Xác minh gói thất bại");
            return 1;
        }
        return 0;
    }
    /* Peek the type from the ZIP directory (read-only, validates paths too). */
    zip_t z;
    if (zip_open(argv[1], &z, &err) != 0) {
        printf("ERROR %s %s\n", err.code[0] ? err.code : "PACKAGE_INVALID",
               err.msg[0] ? err.msg : "Không đọc được gói");
        zip_close(&z);
        return 1;
    }
    int is_vqea = zip_find(&z, "manifest.vqea.json") != NULL;
    int is_qeapp = zip_find(&z, "manifest.json") != NULL;
    zip_close(&z);
    if (!is_vqea && !is_qeapp) {
        printf("ERROR MANIFEST_MISSING Gói không có manifest.json\n");
        return 1;
    }
    int rc = is_vqea ? verify_vqea_outer(argv[1], &err)
                     : verify_qeapp(argv[1], &err);
    if (rc != 0) {
        printf("ERROR %s %s\n", err.code[0] ? err.code : "PACKAGE_INVALID",
               err.msg[0] ? err.msg : "Xác minh gói thất bại");
        return 1;
    }
    return 0;
}
