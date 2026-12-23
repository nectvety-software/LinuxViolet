/* pkg_container.c - see pkg_container.h.
 *
 * Every integer on disk is little-endian and read through the byte-wise
 * helpers in qeaf_container.h, so nothing here depends on struct layout or
 * buffer alignment (the device is aarch64).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "qeaf_container.h"
#include "qeaf_crypto.h"
#include "qeaf_json.h"
#include "pkg_container.h"

#define QCN_IO_CHUNK (64u * 1024u)
#define QCN_ALIGN QEAF_CONTAINER_ALIGN_STREAM
#define QCN_HEADER QEAF_CONTAINER_HEADER_SIZE
#define QCN_TRAILER QEAF_CONTAINER_TRAILER_SIZE

static void set_err(char *err, size_t errlen, const char *msg)
{
    if (err != NULL && errlen > 0) snprintf(err, errlen, "%s", msg);
}

static void set_errf(char *err, size_t errlen, const char *fmt, ...)
{
    if (err == NULL || errlen == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------- primitives */

static int pread_full(int fd, void *buf, size_t len, uint64_t off)
{
    unsigned char *out = buf;
    size_t done = 0;
    while (done < len) {
        ssize_t got = pread(fd, out + done, len - done, (off_t)(off + done));
        if (got < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (got == 0) return -1;
        done += (size_t)got;
    }
    return 0;
}

static uint32_t crc32_table[256];
static int crc32_ready;

static uint32_t crc32_of(const void *data, size_t len)
{
    if (!crc32_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t crc = i;
            for (int bit = 0; bit < 8; bit++)
                crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
            crc32_table[i] = crc;
        }
        crc32_ready = 1;
    }
    const unsigned char *p = data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++)
        crc = crc32_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

/* Streams [off, off+len) through `sha` and/or a running CRC32. `crc_seed`
 * carries the running value in and out so callers can hash a concatenation. */
static int stream_range(int fd, uint64_t off, uint64_t len,
                        sha256_ctx *sha, uint32_t *crc,
                        char *err, size_t errlen)
{
    unsigned char *buf = malloc(QCN_IO_CHUNK);
    if (buf == NULL) { set_err(err, errlen, "out of memory"); return -1; }
    uint32_t running = crc != NULL ? 0xFFFFFFFFu : 0;
    int rc = 0;
    while (len > 0) {
        size_t take = len > QCN_IO_CHUNK ? QCN_IO_CHUNK : (size_t)len;
        if (pread_full(fd, buf, take, off) != 0) {
            set_err(err, errlen, "package read failed");
            rc = -1;
            break;
        }
        if (sha != NULL) sha256_update(sha, buf, take);
        if (crc != NULL) {
            for (size_t i = 0; i < take; i++)
                running = crc32_table[(running ^ buf[i]) & 0xFFu] ^ (running >> 8);
        }
        off += take;
        len -= take;
    }
    free(buf);
    if (crc != NULL) *crc = ~running;
    return rc;
}

static void crc32_init_tables(void)
{
    if (crc32_ready) return;
    (void)crc32_of("", 0);
}

int pkg_container_is(const unsigned char *data, size_t size)
{
    return data != NULL && size >= QEAF_CONTAINER_MAGIC_SIZE &&
           qeaf_container_has_magic(data, size);
}

/* ------------------------------------------------------------- manifest */

static uint64_t json_u64(const qeaf_json_doc *doc, const char *text, int index)
{
    char buffer[32];
    if (qeaf_json_number_text(doc, text, index, buffer, sizeof buffer) < 0)
        return UINT64_MAX;
    uint64_t value = 0;
    for (const char *p = buffer; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') return UINT64_MAX;
        uint64_t digit = (uint64_t)(*p - '0');
        if (value > (UINT64_MAX - digit) / 10u) return UINT64_MAX;
        value = value * 10u + digit;
    }
    return value;
}

static int parse_hex_sha256(const char *hex, uint8_t out[QEAF_CONTAINER_SHA256_SIZE])
{
    for (size_t i = 0; i < QEAF_CONTAINER_SHA256_SIZE; i++) {
        int hi = -1, lo = -1;
        char a = hex[i * 2], b = hex[i * 2 + 1];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static int safe_entry_path(const char *path)
{
    if (path[0] == '\0' || path[0] == '/' || path[0] == '\\') return 0;
    if (strchr(path, '\\') != NULL) return 0;
    if (path[1] == ':') return 0;
    size_t len = strlen(path);
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)path[i] < 0x20) return 0;
        if (path[i] == '/' && (i + 1 == len || path[i + 1] == '/')) return 0;
        if (path[i] == '.' && (i == 0 || path[i - 1] == '/')) {
            if ((i + 1 == len || path[i + 1] == '/') ||
                (path[i + 1] == '.' && (i + 2 == len || path[i + 2] == '/')))
                return 0;
        }
    }
    return 1;
}

static int parse_manifest(pkg_container_t *pkg, char *err, size_t errlen)
{
    qeaf_json_value *nodes = calloc(PKG_CONTAINER_JSON_VALUES, sizeof *nodes);
    if (nodes == NULL) { set_err(err, errlen, "out of memory for manifest"); return -1; }
    qeaf_json_doc doc = { nodes, PKG_CONTAINER_JSON_VALUES, 0 };
    qeaf_json_error jerr;
    const char *text = (const char *)pkg->manifest;
    int rc = -1;

    if (qeaf_json_parse(&doc, text, pkg->manifest_len, &jerr) != 0) {
        set_errf(err, errlen, "manifest is not valid JSON (line %u: %s)",
                 jerr.line, jerr.message != NULL ? jerr.message : "error");
        goto done;
    }
    int root = qeaf_json_root(&doc);

    char spec[32];
    int spec_index = qeaf_json_object_get(&doc, text, root, "spec");
    if (spec_index < 0 || qeaf_json_string(&doc, text, spec_index, spec, sizeof spec) < 0 ||
        strncmp(spec, "vqeaf/1.", 8) != 0) {
        set_err(err, errlen, "manifest spec is not vqeaf/1.x");
        goto done;
    }

    int entries_index = qeaf_json_object_get(&doc, text, root, "entries");
    if (entries_index < 0) { rc = 0; goto done; }   /* optional table */
    if (qeaf_json_type_of(&doc, entries_index) != QEAF_JSON_ARRAY) {
        set_err(err, errlen, "manifest entries must be an array");
        goto done;
    }
    int count = qeaf_json_array_size(&doc, entries_index);
    if (count > PKG_CONTAINER_MAX_ENTRIES) {
        set_errf(err, errlen, "package has %d entries, the limit is %d",
                 count, PKG_CONTAINER_MAX_ENTRIES);
        goto done;
    }
    if (count == 0) { rc = 0; goto done; }

    pkg->entries = calloc((size_t)count, sizeof *pkg->entries);
    if (pkg->entries == NULL) { set_err(err, errlen, "out of memory for entries"); goto done; }

    uint64_t payload_start = pkg->header.payload_offset;
    uint64_t payload_end = payload_start + pkg->header.payload_size;
    pkg->entry_count = count;

    for (int slot = 0; slot < count; slot++) {
        int item = qeaf_json_array_at(&doc, entries_index, slot);
        pkg_entry_t *entry = &pkg->entries[slot];
        if (item < 0 || qeaf_json_type_of(&doc, item) != QEAF_JSON_OBJECT) {
            set_errf(err, errlen, "entries[%d] is not an object", slot);
            goto done;
        }
        int path_index = qeaf_json_object_get(&doc, text, item, "path");
        if (path_index < 0 ||
            qeaf_json_string(&doc, text, path_index, entry->path, sizeof entry->path) < 0) {
            set_errf(err, errlen, "entries[%d] has no readable path", slot);
            goto done;
        }
        if (!safe_entry_path(entry->path)) {
            set_errf(err, errlen, "entry path %s escapes the package", entry->path);
            goto done;
        }
        entry->offset = json_u64(&doc, text, qeaf_json_object_get(&doc, text, item, "offset"));
        entry->size = json_u64(&doc, text, qeaf_json_object_get(&doc, text, item, "size"));
        if (entry->offset == UINT64_MAX || entry->size == UINT64_MAX ||
            entry->offset < payload_start || entry->offset + entry->size > payload_end ||
            entry->offset + entry->size < entry->offset) {
            set_errf(err, errlen, "entry %s lies outside the payload", entry->path);
            goto done;
        }
        int sha_index = qeaf_json_object_get(&doc, text, item, "sha256");
        if (sha_index >= 0) {
            char hex[QEAF_CONTAINER_SHA256_SIZE * 2 + 1];
            if (qeaf_json_string(&doc, text, sha_index, hex, sizeof hex) !=
                (int)(QEAF_CONTAINER_SHA256_SIZE * 2) ||
                parse_hex_sha256(hex, entry->sha256) != 0) {
                set_errf(err, errlen, "entry %s has a malformed sha256", entry->path);
                goto done;
            }
            entry->has_sha256 = 1;
        }
        int stream_index = qeaf_json_object_get(&doc, text, item, "stream");
        entry->stream = stream_index >= 0 && qeaf_json_bool(&doc, stream_index);
        qeaf_json_string(&doc, text, qeaf_json_object_get(&doc, text, item, "profile"),
                         entry->profile, sizeof entry->profile);
        qeaf_json_string(&doc, text,
                         qeaf_json_object_get(&doc, text, item, "variant_of"),
                         entry->variant_of, sizeof entry->variant_of);
        for (int other = 0; other < slot; other++) {
            if (strcmp(pkg->entries[other].path, entry->path) == 0) {
                set_errf(err, errlen, "duplicate entry path %s", entry->path);
                goto done;
            }
            const pkg_entry_t *o = &pkg->entries[other];
            if (entry->offset < o->offset + o->size && o->offset < entry->offset + entry->size) {
                set_errf(err, errlen, "entries %s and %s overlap", o->path, entry->path);
                goto done;
            }
        }
    }
    rc = 0;
done:
    free(nodes);
    return rc;
}

/* ------------------------------------------------------- signature + delta */

static int manifest_object(qeaf_json_doc *doc, const char *text, const char *key)
{
    int index = qeaf_json_object_get(doc, text, qeaf_json_root(doc), key);
    if (index < 0 || qeaf_json_type_of(doc, index) != QEAF_JSON_OBJECT) return -1;
    return index;
}

/* Decoded length of an object field, or -1 when it is missing/not a string. */
static int manifest_field_string(qeaf_json_doc *doc, const char *text, int object,
                                 const char *key, char *out, size_t outlen)
{
    int index = qeaf_json_object_get(doc, text, object, key);
    if (index < 0) return -1;
    return qeaf_json_string(doc, text, index, out, outlen);
}

/* Verify the Ed25519 signature over `digest` (the archive SHA-256). */
static int verify_signature(pkg_container_t *pkg, const uint8_t digest[32],
                            char *err, size_t errlen)
{
    if ((pkg->header.flags & QEAF_CONTAINER_FLAG_SIGNED) == 0) {
        /* A manifest that carries a signature block must set the flag, else a
         * reader could be handed an unsigned claim. */
        qeaf_json_value *nodes = calloc(PKG_CONTAINER_JSON_VALUES, sizeof *nodes);
        if (nodes == NULL) { set_err(err, errlen, "out of memory"); return -1; }
        qeaf_json_doc doc = { nodes, PKG_CONTAINER_JSON_VALUES, 0 };
        qeaf_json_error jerr;
        const char *text = (const char *)pkg->manifest;
        int rc = 0;
        if (qeaf_json_parse(&doc, text, pkg->manifest_len, &jerr) == 0 &&
            manifest_object(&doc, text, "signature") >= 0) {
            set_err(err, errlen, "manifest declares a signature but FLAG_SIGNED is clear");
            rc = -1;
        }
        free(nodes);
        return rc;
    }

    qeaf_json_value *nodes = calloc(PKG_CONTAINER_JSON_VALUES, sizeof *nodes);
    if (nodes == NULL) { set_err(err, errlen, "out of memory"); return -1; }
    qeaf_json_doc doc = { nodes, PKG_CONTAINER_JSON_VALUES, 0 };
    qeaf_json_error jerr;
    const char *text = (const char *)pkg->manifest;
    int rc = -1;
    char scheme[16];
    char hex[65];
    uint8_t public_key[32];

    if (qeaf_json_parse(&doc, text, pkg->manifest_len, &jerr) != 0) {
        set_err(err, errlen, "manifest is not valid JSON");
        goto done;
    }
    int block = manifest_object(&doc, text, "signature");
    if (block < 0) {
        set_err(err, errlen, "FLAG_SIGNED is set but the manifest has no signature block");
        goto done;
    }
    if (manifest_field_string(&doc, text, block, "scheme", scheme, sizeof scheme) < 0 ||
        strcmp(scheme, "ed25519") != 0) {
        set_err(err, errlen, "only ed25519 signatures are supported");
        goto done;
    }
    if (manifest_field_string(&doc, text, block, "public_key", hex, sizeof hex) != 64 ||
        parse_hex_sha256(hex, public_key) != 0) {
        set_err(err, errlen, "signature public_key is not 32 hex-encoded bytes");
        goto done;
    }
    if (!pkg->has_trailer) {
        set_err(err, errlen, "a signed container needs a trailer holding archive_sha256");
        goto done;
    }
    const pkg_entry_t *entry = pkg_container_find(pkg, PKG_CONTAINER_SIGNATURE_ENTRY);
    if (entry == NULL || entry->size != QEAF_CONTAINER_ED25519_SIGNATURE_SIZE) {
        set_err(err, errlen, "signature entry signature/ed25519.sig is missing");
        goto done;
    }
    unsigned char *signature = NULL;
    size_t signature_len = 0;
    if (pkg_container_read_entry(pkg, entry, &signature, &signature_len,
                                 err, errlen) != 0) {
        goto done;
    }
    if (signature_len != QEAF_CONTAINER_ED25519_SIGNATURE_SIZE ||
        !ed25519_verify(public_key, digest, 32, signature)) {
        free(signature);
        set_err(err, errlen, "Ed25519 signature does not cover this archive");
        goto done;
    }
    free(signature);
    memcpy(pkg->signature_public_key, hex, sizeof pkg->signature_public_key);
    manifest_field_string(&doc, text, block, "fingerprint",
                          pkg->signature_fingerprint, sizeof pkg->signature_fingerprint);
    pkg->has_signature = 1;
    rc = 0;
done:
    free(nodes);
    return rc;
}

/* Read the delta block (spec 6.3) and check FLAG_DELTA agrees with it. */
static int parse_delta(pkg_container_t *pkg, char *err, size_t errlen)
{
    int flagged = (pkg->header.flags & QEAF_CONTAINER_FLAG_DELTA) != 0;
    qeaf_json_value *nodes = calloc(PKG_CONTAINER_JSON_VALUES, sizeof *nodes);
    if (nodes == NULL) { set_err(err, errlen, "out of memory"); return -1; }
    qeaf_json_doc doc = { nodes, PKG_CONTAINER_JSON_VALUES, 0 };
    qeaf_json_error jerr;
    const char *text = (const char *)pkg->manifest;
    int rc = -1;

    if (qeaf_json_parse(&doc, text, pkg->manifest_len, &jerr) != 0) {
        set_err(err, errlen, "manifest is not valid JSON");
        goto done;
    }
    int base_index = qeaf_json_object_get(&doc, text, qeaf_json_root(&doc), "base_sha256");
    if (!flagged) {
        if (base_index >= 0) {
            set_err(err, errlen, "manifest has base_sha256 but FLAG_DELTA is clear");
            goto done;
        }
        rc = 0;
        goto done;
    }
    if (base_index < 0 ||
        qeaf_json_string(&doc, text, base_index, pkg->base_sha256,
                         sizeof pkg->base_sha256) != 64) {
        set_err(err, errlen, "delta container has no usable base_sha256");
        goto done;
    }
    int block = manifest_object(&doc, text, "delta");
    if (block < 0) {
        set_err(err, errlen, "FLAG_DELTA is set but the manifest has no delta block");
        goto done;
    }
    char algorithm[24];
    if (manifest_field_string(&doc, text, block, "algorithm", algorithm,
                              sizeof algorithm) < 0 ||
        strcmp(algorithm, PKG_CONTAINER_DELTA_ALGORITHM) != 0) {
        set_errf(err, errlen, "unsupported delta algorithm (only %s)",
                 PKG_CONTAINER_DELTA_ALGORITHM);
        goto done;
    }
    if (manifest_field_string(&doc, text, block, "target_sha256",
                              pkg->delta_target_sha256,
                              sizeof pkg->delta_target_sha256) != 64) {
        set_err(err, errlen, "delta block has no target_sha256");
        goto done;
    }
    int size_index = qeaf_json_object_get(&doc, text, block, "target_size");
    uint64_t target_size = json_u64(&doc, text, size_index);
    if (target_size == UINT64_MAX || target_size == 0) {
        set_err(err, errlen, "delta block has no usable target_size");
        goto done;
    }
    if (pkg_container_find(pkg, PKG_CONTAINER_DELTA_ENTRY) == NULL) {
        set_errf(err, errlen, "delta entry %s is missing", PKG_CONTAINER_DELTA_ENTRY);
        goto done;
    }
    pkg->delta_target_size = target_size;
    pkg->has_delta = 1;
    rc = 0;
done:
    free(nodes);
    return rc;
}

/* ------------------------------------------------------------------ open */

int pkg_container_open(const char *path, pkg_container_t *pkg,
                       char *err, size_t errlen)
{
    memset(pkg, 0, sizeof *pkg);
    pkg->fd = -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { set_err(err, errlen, "cannot open package"); return -1; }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        set_err(err, errlen, "package is not a regular file");
        return -1;
    }
    pkg->size = (uint64_t)st.st_size;
    pkg->fd = fd;

    unsigned char head[QCN_HEADER];
    size_t head_len = pkg->size < QCN_HEADER ? (size_t)pkg->size : (size_t)QCN_HEADER;
    if (head_len < QEAF_CONTAINER_MAGIC_SIZE) {
        pkg_container_close(pkg);
        return 1;                                   /* too short to be either */
    }
    if (pread_full(fd, head, head_len, 0) != 0) {
        set_err(err, errlen, "package read failed");
        pkg_container_close(pkg);
        return -1;
    }
    if (!qeaf_container_has_magic(head, head_len)) {
        pkg_container_close(pkg);
        return 1;                                   /* legacy ZIP */
    }
    if (pkg->size < QCN_HEADER) {
        set_err(err, errlen, "container is shorter than its 64-byte header");
        pkg_container_close(pkg);
        return -1;
    }
    qeaf_container_header_unpack(head, &pkg->header);

    if (pkg->header.header_size != QCN_HEADER) {
        set_err(err, errlen, "bad header_size");
        pkg_container_close(pkg);
        return -1;
    }
    {
        uint8_t copy[QCN_HEADER];
        memcpy(copy, head, QCN_HEADER);
        memset(copy + QEAF_CONTAINER_HDR_HEADER_CRC32, 0, 4);
        if (crc32_of(copy, QCN_HEADER) != pkg->header.header_crc32) {
            set_err(err, errlen, "header CRC32 mismatch");
            pkg_container_close(pkg);
            return -1;
        }
    }
    if (pkg->header.format_major != QEAF_CONTAINER_FORMAT_MAJOR) {
        set_errf(err, errlen, "container format_major %u is unsupported",
                 (unsigned)pkg->header.format_major);
        pkg_container_close(pkg);
        return -1;
    }
    if (pkg->header.type_id < QEAF_CONTAINER_TYPE_APP ||
        pkg->header.type_id > QEAF_CONTAINER_TYPE_MODULE) {
        set_errf(err, errlen, "unknown type_id %u", (unsigned)pkg->header.type_id);
        pkg_container_close(pkg);
        return -1;
    }
    if (pkg->header.manifest_encoding != QEAF_CONTAINER_ENC_JSON) {
        set_err(err, errlen, "CBOR manifests are not supported by the device loader yet");
        pkg_container_close(pkg);
        return -1;
    }
    if (pkg->header.manifest_len == 0 ||
        pkg->header.manifest_len > QEAF_CONTAINER_MAX_MANIFEST) {
        set_err(err, errlen, "manifest_len out of range");
        pkg_container_close(pkg);
        return -1;
    }
    uint64_t manifest_end = QCN_HEADER + (uint64_t)pkg->header.manifest_len;
    if (manifest_end > pkg->size) {
        set_err(err, errlen, "manifest runs past the end of the file");
        pkg_container_close(pkg);
        return -1;
    }
    if (pkg->header.payload_offset < manifest_end ||
        pkg->header.payload_offset % QCN_ALIGN != 0 ||
        pkg->header.payload_offset + pkg->header.payload_size < pkg->header.payload_offset ||
        pkg->header.payload_offset + pkg->header.payload_size > pkg->size) {
        set_err(err, errlen, "payload layout is invalid");
        pkg_container_close(pkg);
        return -1;
    }

    crc32_init_tables();
    uint64_t payload_start = pkg->header.payload_offset;
    uint64_t payload_len = pkg->header.payload_size;
    uint64_t payload_end = payload_start + payload_len;

    /* The manifest is read before the archive digest: a signed container names
     * its signature slot there, and that slot is hashed as zeros (a signature
     * cannot cover itself — spec 6.2). */
    pkg->manifest = malloc((size_t)pkg->header.manifest_len);
    if (pkg->manifest == NULL) {
        set_err(err, errlen, "out of memory for the manifest");
        pkg_container_close(pkg);
        return -1;
    }
    pkg->manifest_len = pkg->header.manifest_len;
    if (pread_full(fd, pkg->manifest, pkg->manifest_len, QCN_HEADER) != 0) {
        set_err(err, errlen, "manifest read failed");
        pkg_container_close(pkg);
        return -1;
    }
    if (parse_manifest(pkg, err, errlen) != 0) {
        pkg_container_close(pkg);
        return -1;
    }

    if (pkg->header.flags & QEAF_CONTAINER_FLAG_HAS_TRAILER) {
        if (pkg->size < QCN_HEADER + QCN_TRAILER) {
            set_err(err, errlen, "HAS_TRAILER is set but the file has no trailer");
            pkg_container_close(pkg);
            return -1;
        }
        uint64_t trailer_off = pkg->size - QCN_TRAILER;
        if (payload_end != trailer_off) {
            set_err(err, errlen, "payload does not end at the trailer");
            pkg_container_close(pkg);
            return -1;
        }
        uint8_t raw[QCN_TRAILER];
        if (pread_full(fd, raw, QCN_TRAILER, trailer_off) != 0 ||
            !qeaf_container_has_trailer_magic(raw, QCN_TRAILER)) {
            set_err(err, errlen, "trailer magic is missing");
            pkg_container_close(pkg);
            return -1;
        }
        qeaf_container_trailer_unpack(raw, &pkg->trailer);
        pkg->has_trailer = 1;
        if (pkg->trailer.trailer_version != QEAF_CONTAINER_TRAILER_VERSION) {
            set_err(err, errlen, "unsupported trailer_version");
            pkg_container_close(pkg);
            return -1;
        }
        uint8_t copy[QCN_TRAILER];
        memcpy(copy, raw, QCN_TRAILER);
        memset(copy + QEAF_CONTAINER_TRL_TRAILER_CRC32, 0, 4);
        if (crc32_of(copy, QCN_TRAILER) != pkg->trailer.trailer_crc32) {
            set_err(err, errlen, "trailer CRC32 mismatch");
            pkg_container_close(pkg);
            return -1;
        }
        /* payload CRC first: it is the cheap check that catches truncation or
         * a swapped payload before the full archive digest is computed. */
        uint32_t payload_crc = 0;
        if (stream_range(fd, payload_start, payload_len, NULL, &payload_crc,
                         err, errlen) != 0) {
            pkg_container_close(pkg);
            return -1;
        }
        if (payload_crc != pkg->trailer.payload_crc32) {
            set_err(err, errlen, "payload CRC32 mismatch");
            pkg_container_close(pkg);
            return -1;
        }
        sha256_ctx sha;
        sha256_init(&sha);
        uint8_t zeroed[QCN_HEADER];
        memcpy(zeroed, head, QCN_HEADER);
        memset(zeroed + QEAF_CONTAINER_HDR_HEADER_CRC32, 0, 4);
        sha256_update(&sha, zeroed, QCN_HEADER);
        if (stream_range(fd, QCN_HEADER, (uint64_t)pkg->header.manifest_len,
                         &sha, NULL, err, errlen) != 0) {
            pkg_container_close(pkg);
            return -1;
        }
        const pkg_entry_t *sig_entry = pkg_container_find(
            pkg, PKG_CONTAINER_SIGNATURE_ENTRY);
        int signed_slot = (pkg->header.flags & QEAF_CONTAINER_FLAG_SIGNED) != 0 &&
                          sig_entry != NULL &&
                          sig_entry->size == QEAF_CONTAINER_ED25519_SIGNATURE_SIZE;
        if (signed_slot) {
            uint64_t slot_off = sig_entry->offset;
            uint8_t zeros[QEAF_CONTAINER_ED25519_SIGNATURE_SIZE];
            memset(zeros, 0, sizeof zeros);
            if (slot_off < payload_start ||
                slot_off + sig_entry->size > payload_end ||
                stream_range(fd, payload_start, slot_off - payload_start,
                             &sha, NULL, err, errlen) != 0) {
                set_err(err, errlen, "signature slot lies outside the payload");
                pkg_container_close(pkg);
                return -1;
            }
            sha256_update(&sha, zeros, sizeof zeros);
            if (stream_range(fd, slot_off + sig_entry->size,
                             payload_end - (slot_off + sig_entry->size),
                             &sha, NULL, err, errlen) != 0) {
                pkg_container_close(pkg);
                return -1;
            }
        } else if (stream_range(fd, payload_start, payload_len,
                                &sha, NULL, err, errlen) != 0) {
            pkg_container_close(pkg);
            return -1;
        }
        uint8_t digest[QEAF_CONTAINER_SHA256_SIZE];
        sha256_final(&sha, digest);
        if (memcmp(digest, pkg->trailer.archive_sha256, sizeof digest) != 0) {
            set_err(err, errlen, "archive SHA-256 mismatch");
            pkg_container_close(pkg);
            return -1;
        }
        if (verify_signature(pkg, digest, err, errlen) != 0) {
            pkg_container_close(pkg);
            return -1;
        }
    } else {
        pkg->legacy = 1;                 /* trailerless: unverified archive */
    }

    if (parse_delta(pkg, err, errlen) != 0) {
        pkg_container_close(pkg);
        return -1;
    }
    return 0;
}

void pkg_container_close(pkg_container_t *pkg)
{
    if (pkg == NULL) return;
    if (pkg->fd >= 0) close(pkg->fd);
    free(pkg->manifest);
    free(pkg->entries);
    memset(pkg, 0, sizeof *pkg);
    pkg->fd = -1;
}

/* --------------------------------------------------------------- accessors */

int pkg_container_manifest_string(const pkg_container_t *pkg, const char *key,
                                  char *out, size_t outlen)
{
    if (pkg == NULL || pkg->manifest == NULL) return -1;
    qeaf_json_value *nodes = calloc(PKG_CONTAINER_JSON_VALUES, sizeof *nodes);
    if (nodes == NULL) return -1;
    qeaf_json_doc doc = { nodes, PKG_CONTAINER_JSON_VALUES, 0 };
    qeaf_json_error jerr;
    const char *text = (const char *)pkg->manifest;
    int rc = -1;
    if (qeaf_json_parse(&doc, text, pkg->manifest_len, &jerr) == 0) {
        int index = qeaf_json_object_get(&doc, text, qeaf_json_root(&doc), key);
        if (index >= 0 && qeaf_json_string(&doc, text, index, out, outlen) >= 0) rc = 0;
    }
    free(nodes);
    return rc;
}

const pkg_entry_t *pkg_container_find(const pkg_container_t *pkg, const char *path)
{
    if (pkg == NULL || path == NULL) return NULL;
    for (int i = 0; i < pkg->entry_count; i++)
        if (strcmp(pkg->entries[i].path, path) == 0) return &pkg->entries[i];
    return NULL;
}

int pkg_container_read_entry(const pkg_container_t *pkg, const pkg_entry_t *entry,
                            unsigned char **data, size_t *len,
                            char *err, size_t errlen)
{
    if (pkg == NULL || entry == NULL || data == NULL || len == NULL) return -1;
    if (entry->size > (uint64_t)SIZE_MAX) { set_err(err, errlen, "entry too large"); return -1; }
    unsigned char *buffer = malloc((size_t)entry->size + 1u);
    if (buffer == NULL) { set_err(err, errlen, "out of memory for entry"); return -1; }
    if (pread_full(pkg->fd, buffer, (size_t)entry->size, entry->offset) != 0) {
        free(buffer);
        set_err(err, errlen, "entry read failed");
        return -1;
    }
    buffer[entry->size] = 0;
    if (entry->has_sha256) {
        sha256_ctx sha;
        uint8_t digest[QEAF_CONTAINER_SHA256_SIZE];
        sha256_init(&sha);
        sha256_update(&sha, buffer, (size_t)entry->size);
        sha256_final(&sha, digest);
        if (memcmp(digest, entry->sha256, sizeof digest) != 0) {
            free(buffer);
            set_errf(err, errlen, "entry %s SHA-256 mismatch", entry->path);
            return -1;
        }
    }
    *data = buffer;
    *len = (size_t)entry->size;
    return 0;
}

int pkg_container_read_range(const pkg_container_t *pkg, const pkg_entry_t *entry,
                             uint64_t offset, void *out, size_t len,
                             char *err, size_t errlen)
{
    if (pkg == NULL || entry == NULL || out == NULL) return -1;
    if (offset > entry->size || len > entry->size - offset) {
        set_errf(err, errlen, "read past the end of %s", entry->path);
        return -1;
    }
    if (pread_full(pkg->fd, out, len, entry->offset + offset) != 0) {
        set_errf(err, errlen, "read failed for %s", entry->path);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------- delta patch */

#define QCN_PATCH_HEADER QEAF_CONTAINER_PATCH_HEADER_SIZE
#define QCN_PATCH_OP QEAF_CONTAINER_PATCH_OP_SIZE
#define QCN_PATCH_VERSION QEAF_CONTAINER_PATCH_VERSION
#define QCN_PATCH_LIMIT QEAF_CONTAINER_PATCH_LIMIT

static uint32_t patch_u32(const unsigned char *at)
{
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8) |
           ((uint32_t)at[2] << 16) | ((uint32_t)at[3] << 24);
}

static uint64_t patch_u64(const unsigned char *at)
{
    uint64_t value = 0;
    for (int i = 7; i >= 0; i--) value = (value << 8) | at[i];
    return value;
}

int pkg_container_apply_patch(const unsigned char *base, size_t base_len,
                              const unsigned char *patch, size_t patch_len,
                              unsigned char **out, size_t *out_len,
                              char *err, size_t errlen)
{
    if (base == NULL || patch == NULL || out == NULL || out_len == NULL) return -1;
    if (patch_len < QCN_PATCH_HEADER ||
        memcmp(patch, QEAF_CONTAINER_PATCH_MAGIC, QEAF_CONTAINER_PATCH_MAGIC_SIZE) != 0) {
        set_err(err, errlen, "patch does not start with the VQDP magic");
        return -1;
    }
    if (patch_u32(patch + 4) != QCN_PATCH_VERSION) {
        set_err(err, errlen, "unsupported patch version");
        return -1;
    }
    uint64_t target_size = patch_u64(patch + 8);
    uint32_t count = patch_u32(patch + 16);
    if (target_size == 0 || target_size > QCN_PATCH_LIMIT ||
        target_size > (uint64_t)SIZE_MAX) {
        set_err(err, errlen, "patch target_size is out of range");
        return -1;
    }
    unsigned char *buffer = malloc((size_t)target_size + 1u);
    if (buffer == NULL) { set_err(err, errlen, "out of memory for the patch"); return -1; }

    size_t filled = 0;
    size_t pos = QCN_PATCH_HEADER;
    for (uint32_t index = 0; index < count; index++) {
        if (pos + QCN_PATCH_OP > patch_len) {
            set_errf(err, errlen, "patch is truncated at op %u", (unsigned)index);
            free(buffer);
            return -1;
        }
        uint8_t kind = patch[pos];
        uint64_t offset = patch_u64(patch + pos + 1);
        uint64_t length = patch_u64(patch + pos + 9);
        pos += QCN_PATCH_OP;
        if (kind == 0) {
            if (offset > base_len || length > base_len - offset ||
                length > target_size - filled) {
                set_errf(err, errlen, "copy op %u reads past the base", (unsigned)index);
                free(buffer);
                return -1;
            }
            memcpy(buffer + filled, base + (size_t)offset, (size_t)length);
            filled += (size_t)length;
        } else if (kind == 1) {
            if (length > patch_len - pos || length > target_size - filled) {
                set_errf(err, errlen, "literal op %u is truncated", (unsigned)index);
                free(buffer);
                return -1;
            }
            memcpy(buffer + filled, patch + pos, (size_t)length);
            filled += (size_t)length;
            pos += (size_t)length;
        } else {
            set_errf(err, errlen, "unknown patch op %u", (unsigned)kind);
            free(buffer);
            return -1;
        }
    }
    if ((uint64_t)filled != target_size) {
        set_errf(err, errlen, "patch rebuilt %llu bytes, expected %llu",
                 (unsigned long long)filled, (unsigned long long)target_size);
        free(buffer);
        return -1;
    }
    buffer[filled] = 0;
    *out = buffer;
    *out_len = filled;
    return 0;
}

int pkg_container_apply_delta(const pkg_container_t *pkg, const char *base_path,
                              unsigned char **out, size_t *out_len,
                              char *err, size_t errlen)
{
    if (pkg == NULL || base_path == NULL || out == NULL || out_len == NULL) return -1;
    if (!pkg->has_delta) {
        set_err(err, errlen, "container is not a delta");
        return -1;
    }

    int fd = open(base_path, O_RDONLY);
    if (fd < 0) { set_err(err, errlen, "cannot open the base package"); return -1; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)SIZE_MAX) {
        close(fd);
        set_err(err, errlen, "base package is not a readable file");
        return -1;
    }
    size_t base_len = (size_t)st.st_size;
    unsigned char *base = malloc(base_len + 1u);
    if (base == NULL) {
        close(fd);
        set_err(err, errlen, "out of memory for the base package");
        return -1;
    }
    if (pread_full(fd, base, base_len, 0) != 0) {
        close(fd);
        free(base);
        set_err(err, errlen, "base package read failed");
        return -1;
    }
    close(fd);

    sha256_ctx sha;
    uint8_t base_digest[QEAF_CONTAINER_SHA256_SIZE];
    sha256_init(&sha);
    sha256_update(&sha, base, base_len);
    sha256_final(&sha, base_digest);
    char base_hex[65];
    for (unsigned i = 0; i < QEAF_CONTAINER_SHA256_SIZE; i++)
        snprintf(base_hex + i * 2, 3, "%02x", base_digest[i]);
    if (strcmp(base_hex, pkg->base_sha256) != 0) {
        free(base);
        set_err(err, errlen, "base package does not match base_sha256");
        return -1;
    }

    const pkg_entry_t *entry = pkg_container_find(pkg, PKG_CONTAINER_DELTA_ENTRY);
    unsigned char *patch = NULL;
    size_t patch_len = 0;
    int rc = pkg_container_read_entry(pkg, entry, &patch, &patch_len, err, errlen);
    if (rc != 0) {
        free(base);
        return -1;
    }
    unsigned char *rebuilt = NULL;
    size_t rebuilt_len = 0;
    rc = pkg_container_apply_patch(base, base_len, patch, patch_len,
                                   &rebuilt, &rebuilt_len, err, errlen);
    free(base);
    free(patch);
    if (rc != 0) return -1;

    uint8_t target_digest[QEAF_CONTAINER_SHA256_SIZE];
    char target_hex[65];
    sha256_init(&sha);
    sha256_update(&sha, rebuilt, rebuilt_len);
    sha256_final(&sha, target_digest);
    for (unsigned i = 0; i < QEAF_CONTAINER_SHA256_SIZE; i++)
        snprintf(target_hex + i * 2, 3, "%02x", target_digest[i]);
    if ((uint64_t)rebuilt_len != pkg->delta_target_size ||
        strcmp(target_hex, pkg->delta_target_sha256) != 0) {
        free(rebuilt);
        set_err(err, errlen, "rebuilt package does not match target_sha256");
        return -1;
    }
    *out = rebuilt;
    *out_len = rebuilt_len;
    return 0;
}

int pkg_container_verify_entries(const pkg_container_t *pkg,
                                 char *err, size_t errlen)
{
    crc32_init_tables();
    for (int i = 0; i < pkg->entry_count; i++) {
        const pkg_entry_t *entry = &pkg->entries[i];
        if (!entry->has_sha256) {
            /* Only the signature entry may omit its digest: the archive digest
             * covers the manifest that would hold it, and Ed25519 proves the
             * entry instead (spec 6.2). */
            if (strcmp(entry->path, PKG_CONTAINER_SIGNATURE_ENTRY) == 0) continue;
            set_errf(err, errlen, "entry %s has no sha256", entry->path);
            return -1;
        }
        sha256_ctx sha;
        uint8_t digest[QEAF_CONTAINER_SHA256_SIZE];
        sha256_init(&sha);
        if (stream_range(pkg->fd, entry->offset, entry->size, &sha, NULL,
                         err, errlen) != 0)
            return -1;
        sha256_final(&sha, digest);
        if (memcmp(digest, entry->sha256, sizeof digest) != 0) {
            set_errf(err, errlen, "entry %s SHA-256 mismatch", entry->path);
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ extract */

static int mkdir_p(const char *path)
{
    char buffer[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof buffer) return -1;
    memcpy(buffer, path, len + 1);
    for (size_t i = 1; i < len; i++) {
        if (buffer[i] != '/') continue;
        buffer[i] = '\0';
        if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return -1;
        buffer[i] = '/';
    }
    if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

/* Empty profile list means "everything"; otherwise the entry must be
 * profile-neutral or name a requested profile. */
static int profile_wanted(const char *profile, const char *profiles)
{
    if (profile == NULL || profile[0] == '\0') return 1;
    if (profiles == NULL || profiles[0] == '\0') return 1;
    size_t len = strlen(profile);
    const char *p = profiles;
    while (*p != '\0') {
        const char *comma = strchr(p, ',');
        size_t chunk = comma != NULL ? (size_t)(comma - p) : strlen(p);
        if (chunk == len && strncmp(p, profile, len) == 0) return 1;
        if (comma == NULL) break;
        p = comma + 1;
    }
    return 0;
}

int pkg_container_extract(const pkg_container_t *pkg, const char *dir,
                          char *err, size_t errlen)
{
    return pkg_container_extract_profiles(pkg, dir, NULL, NULL, NULL, err, errlen);
}

int pkg_container_extract_profiles(const pkg_container_t *pkg, const char *dir,
                                   const char *profiles,
                                   uint64_t *written_bytes,
                                   uint64_t *skipped_bytes,
                                   char *err, size_t errlen)
{
    if (written_bytes != NULL) *written_bytes = 0;
    if (skipped_bytes != NULL) *skipped_bytes = 0;
    if (pkg == NULL || dir == NULL) return -1;
    if (mkdir_p(dir) != 0) { set_errf(err, errlen, "cannot create %s", dir); return -1; }
    unsigned char *buffer = malloc(QCN_IO_CHUNK);
    if (buffer == NULL) { set_err(err, errlen, "out of memory"); return -1; }
    int rc = 0;
    for (int i = 0; i < pkg->entry_count && rc == 0; i++) {
        const pkg_entry_t *entry = &pkg->entries[i];
        if (!profile_wanted(entry->profile, profiles)) {
            if (skipped_bytes != NULL) *skipped_bytes += entry->size;
            continue;
        }
        if (written_bytes != NULL) *written_bytes += entry->size;
        char target[1200];
        snprintf(target, sizeof target, "%s/%s", dir, entry->path);
        /* create the parent chain */
        char parent[1200];
        snprintf(parent, sizeof parent, "%s", target);
        char *slash = strrchr(parent, '/');
        if (slash != NULL) { *slash = '\0'; if (mkdir_p(parent) != 0) { rc = -1; break; } }
        int fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            set_errf(err, errlen, "cannot write %s", entry->path);
            rc = -1;
            break;
        }
        sha256_ctx sha;
        uint8_t digest[QEAF_CONTAINER_SHA256_SIZE];
        sha256_init(&sha);
        uint64_t off = entry->offset, left = entry->size;
        while (left > 0) {
            size_t take = left > QCN_IO_CHUNK ? QCN_IO_CHUNK : (size_t)left;
            if (pread_full(pkg->fd, buffer, take, off) != 0) {
                set_errf(err, errlen, "read failed for %s", entry->path);
                rc = -1;
                break;
            }
            if (write(fd, buffer, take) != (ssize_t)take) {
                set_errf(err, errlen, "write failed for %s", entry->path);
                rc = -1;
                break;
            }
            if (entry->has_sha256) sha256_update(&sha, buffer, take);
            off += take;
            left -= take;
        }
        close(fd);
        if (rc == 0 && entry->has_sha256) {
            sha256_final(&sha, digest);
            if (memcmp(digest, entry->sha256, sizeof digest) != 0) {
                set_errf(err, errlen, "entry %s SHA-256 mismatch", entry->path);
                rc = -1;
            }
        }
    }
    free(buffer);
    return rc;
}
