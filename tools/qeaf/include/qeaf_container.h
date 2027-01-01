/* qeaf_container.h - VQEAF Container Format v1.0 shared layout.
 *
 * One container covers the whole .qeapp/.vqea/.vqe family: a fixed 64-byte
 * binary header, a JSON or CBOR manifest, a payload and an optional fixed
 * 64-byte trailer. The type_id in the header selects how the rest is
 * interpreted; the file extension is only a naming convention.
 *
 *   offset  size  field
 *   0       4     magic "VQFA"
 *   ...           see qeaf_container_header_t / QEAF_CONTAINER_HDR_*
 *
 * Every integer is little-endian and every access goes through
 * qeaf_get_u16le()/qeaf_get_u32le()/qeaf_get_u64le() and the matching
 * qeaf_put_* helpers. They memcpy through a byte-wise temporary, so neither
 * the header nor the trailer ever needs the buffer to be aligned: on aarch64
 * a plain struct cast over an mmap offset (or a packed manifest byte) would
 * raise an alignment fault, and payload offsets are only guaranteed to be
 * 64-byte aligned on embedded targets.
 *
 * This header carries layout, flags, status codes and the wire helpers only.
 * Magic/CRC/version/alignment validation belongs to the readers: the Rust
 * validator (crates/qeaf-format) and the C loader (tools/qeaf/src).
 *
 * The file is mirrored byte-for-byte between VQEAFEngine
 * (framework/application_api) and LinuxViolet (tools/qeaf/include);
 * tools/qeaf/check-headers.sh enforces that.
 */
#ifndef QEAF_CONTAINER_H
#define QEAF_CONTAINER_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---------------------------------------------------------------- constants */

#define QEAF_CONTAINER_MAGIC "VQFA"
#define QEAF_CONTAINER_TRAILER_MAGIC "VQFT"
#define QEAF_CONTAINER_MAGIC_SIZE 4u

#define QEAF_CONTAINER_FORMAT_MAJOR 1u
#define QEAF_CONTAINER_FORMAT_MINOR 0u
#define QEAF_CONTAINER_HEADER_SIZE 64u
#define QEAF_CONTAINER_TRAILER_SIZE 64u
#define QEAF_CONTAINER_TRAILER_VERSION 1u
#define QEAF_CONTAINER_SHA256_SIZE 32u
#define QEAF_CONTAINER_ED25519_SIGNATURE_SIZE 64u

/* Manifest must stay small enough for a RAM-constrained embedded loader. */
#define QEAF_CONTAINER_MAX_MANIFEST (1024u * 1024u)
#define QEAF_CONTAINER_MAX_MANIFEST_DEPTH 32u

/* payload_offset must be a multiple of one of these: an embedded loader only
 * needs 64 (streaming), a mmap/page-cache runtime writes 4096. Writers should
 * emit 4096 whenever the target is not embedded. */
#define QEAF_CONTAINER_ALIGN_STREAM 64u
#define QEAF_CONTAINER_ALIGN_MMAP 4096u

typedef enum {
    QEAF_CONTAINER_TYPE_APP = 1,   /* .qeapp: code + assets + permissions */
    QEAF_CONTAINER_TYPE_ASSET = 2, /* .vqea: resource/data archive */
    QEAF_CONTAINER_TYPE_MODULE = 3 /* .vqe: module, bytecode, patch, plugin */
} qeaf_container_type_t;

typedef enum {
    QEAF_CONTAINER_ENC_JSON = 0,
    QEAF_CONTAINER_ENC_CBOR = 1
} qeaf_container_encoding_t;

/* Header flags. Bits 8..31 are reserved: a reader must ignore them unless the
 * manifest lists the feature in required_features. */
#define QEAF_CONTAINER_FLAG_HAS_TRAILER (1u << 0)
#define QEAF_CONTAINER_FLAG_SIGNED (1u << 1)
#define QEAF_CONTAINER_FLAG_DELTA (1u << 2)
#define QEAF_CONTAINER_FLAG_STREAM_VERIFIED (1u << 3)
#define QEAF_CONTAINER_FLAG_KNOWN_MASK 0x0000000Fu
#define QEAF_CONTAINER_FLAG_RESERVED_FIRST 8u

/* Spec section 6: where the optional Ed25519 signature and the optional delta
 * patch live inside the payload. Both are ordinary entries, but their paths are
 * fixed so every reader finds them without knowing extra manifest keys. */
#define QEAF_CONTAINER_SIGNATURE_ENTRY "signature/ed25519.sig"
#define QEAF_CONTAINER_DELTA_ENTRY "delta/patch.bin"
#define QEAF_CONTAINER_DELTA_ALGORITHM "copy-range/1"

/* Copy-range patch ("VQDP") stored at QEAF_CONTAINER_DELTA_ENTRY:
 *
 *   "VQDP" u32 version u64 target_size u32 op_count
 *   op := u8 kind (0 copy from base, 1 literal) u64 offset u64 length
 *         [literal bytes when kind == 1]
 */
#define QEAF_CONTAINER_PATCH_MAGIC "VQDP"
#define QEAF_CONTAINER_PATCH_MAGIC_SIZE 4u
#define QEAF_CONTAINER_PATCH_VERSION 1u
#define QEAF_CONTAINER_PATCH_HEADER_SIZE 20u
#define QEAF_CONTAINER_PATCH_OP_SIZE 17u
#define QEAF_CONTAINER_PATCH_LIMIT (1ull << 34)

/* ------------------------------------------------------------ field offsets */

/* Fixed 64-byte header. */
enum {
    QEAF_CONTAINER_HDR_MAGIC = 0,            /* u8[4]  "VQFA" */
    QEAF_CONTAINER_HDR_FORMAT_MAJOR = 4,     /* u16 */
    QEAF_CONTAINER_HDR_FORMAT_MINOR = 6,     /* u16 */
    QEAF_CONTAINER_HDR_TYPE_ID = 8,          /* u32 */
    QEAF_CONTAINER_HDR_FLAGS = 12,           /* u32 */
    QEAF_CONTAINER_HDR_HEADER_SIZE = 16,     /* u32, always 64 */
    QEAF_CONTAINER_HDR_HEADER_CRC32 = 20,    /* u32, CRC of the header with
                                              * this field set to 0 */
    QEAF_CONTAINER_HDR_MANIFEST_LEN = 24,    /* u32 */
    QEAF_CONTAINER_HDR_MANIFEST_ENCODING = 28, /* u32, 0 JSON, 1 CBOR */
    QEAF_CONTAINER_HDR_PAYLOAD_OFFSET = 32,  /* u64, from start of file */
    QEAF_CONTAINER_HDR_PAYLOAD_SIZE = 40,    /* u64 */
    QEAF_CONTAINER_HDR_RESERVED0 = 48,       /* u64, 0 */
    QEAF_CONTAINER_HDR_RESERVED1 = 56,       /* u64, 0 */
    QEAF_CONTAINER_HDR_END = 64
};

/* Fixed 64-byte trailer, present only when FLAG_HAS_TRAILER is set and the
 * file's last 4 bytes are "VQFT". */
enum {
    QEAF_CONTAINER_TRL_MAGIC = 0,           /* u8[4] "VQFT" */
    QEAF_CONTAINER_TRL_VERSION = 4,         /* u32, always 1 */
    QEAF_CONTAINER_TRL_PAYLOAD_CRC32 = 8,   /* u32, CRC of the whole payload */
    QEAF_CONTAINER_TRL_RESERVED0 = 12,      /* u32, 0 */
    QEAF_CONTAINER_TRL_ARCHIVE_SHA256 = 16, /* u8[32], header(CRC=0) +
                                             * manifest + payload */
    QEAF_CONTAINER_TRL_TRAILER_CRC32 = 48,  /* u32, CRC of the trailer with
                                             * this field set to 0 */
    QEAF_CONTAINER_TRL_FLAGS = 52,          /* u32, reserved */
    QEAF_CONTAINER_TRL_RESERVED1 = 56,      /* u64, 0 */
    QEAF_CONTAINER_TRL_END = 64
};

#if defined(__cplusplus)
#define QEAF_CONTAINER_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define QEAF_CONTAINER_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#define QEAF_CONTAINER_STATIC_ASSERT_CAT_(a, b) a##b
#define QEAF_CONTAINER_STATIC_ASSERT_CAT(a, b) QEAF_CONTAINER_STATIC_ASSERT_CAT_(a, b)
#define QEAF_CONTAINER_STATIC_ASSERT(cond, msg)                   \
    typedef char QEAF_CONTAINER_STATIC_ASSERT_CAT(                \
        qeaf_container_static_assert_, __LINE__)[(cond) ? 1 : -1]
#endif

QEAF_CONTAINER_STATIC_ASSERT(QEAF_CONTAINER_HEADER_SIZE == QEAF_CONTAINER_HDR_END,
                             "header layout ends at 64 bytes");
QEAF_CONTAINER_STATIC_ASSERT(QEAF_CONTAINER_TRAILER_SIZE == QEAF_CONTAINER_TRL_END,
                             "trailer layout ends at 64 bytes");
QEAF_CONTAINER_STATIC_ASSERT(QEAF_CONTAINER_TRL_ARCHIVE_SHA256 % 4 == 0,
                             "archive sha256 stays word aligned in the trailer");

/* ------------------------------------------------------- little-endian access
 *
 * memcpy into a local keeps the load/store legal for any alignment, and the
 * shifts keep the wire format little-endian on a big-endian host too.
 * Pointer arguments are void* so callers can pass a struct member, a manifest
 * span or an mmap offset without casting. */
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
    __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define QEAF_CONTAINER_BIG_ENDIAN 1
#else
#define QEAF_CONTAINER_BIG_ENDIAN 0
#endif

static inline uint16_t qeaf_container_bswap16(uint16_t v)
{
    return (uint16_t)((uint16_t)(v >> 8) | (uint16_t)(v << 8));
}

static inline uint32_t qeaf_container_bswap32(uint32_t v)
{
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
}

static inline uint64_t qeaf_container_bswap64(uint64_t v)
{
    return ((uint64_t)qeaf_container_bswap32((uint32_t)(v & 0xFFFFFFFFu)) << 32) |
           (uint64_t)qeaf_container_bswap32((uint32_t)(v >> 32));
}

static inline uint16_t qeaf_get_u16le(const void *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof v);
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap16(v);
#endif
    return v;
}

static inline uint32_t qeaf_get_u32le(const void *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof v);
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap32(v);
#endif
    return v;
}

static inline uint64_t qeaf_get_u64le(const void *p)
{
    uint64_t v;
    memcpy(&v, p, sizeof v);
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap64(v);
#endif
    return v;
}

static inline void qeaf_put_u16le(void *p, uint16_t v)
{
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap16(v);
#endif
    memcpy(p, &v, sizeof v);
}

static inline void qeaf_put_u32le(void *p, uint32_t v)
{
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap32(v);
#endif
    memcpy(p, &v, sizeof v);
}

static inline void qeaf_put_u64le(void *p, uint64_t v)
{
#if QEAF_CONTAINER_BIG_ENDIAN
    v = qeaf_container_bswap64(v);
#endif
    memcpy(p, &v, sizeof v);
}

/* Magic checks never assume alignment and never read past 4 bytes. */
static inline int qeaf_container_has_magic(const uint8_t *buf, size_t len)
{
    return len >= QEAF_CONTAINER_MAGIC_SIZE &&
           buf[0] == 'V' && buf[1] == 'Q' && buf[2] == 'F' && buf[3] == 'A';
}

static inline int qeaf_container_has_trailer_magic(const uint8_t *buf, size_t len)
{
    return len >= QEAF_CONTAINER_MAGIC_SIZE &&
           buf[0] == 'V' && buf[1] == 'Q' && buf[2] == 'F' && buf[3] == 'T';
}

static inline void qeaf_container_put_magic(uint8_t *dst)
{
    dst[0] = (uint8_t)'V';
    dst[1] = (uint8_t)'Q';
    dst[2] = (uint8_t)'F';
    dst[3] = (uint8_t)'A';
}

static inline void qeaf_container_put_trailer_magic(uint8_t *dst)
{
    dst[0] = (uint8_t)'V';
    dst[1] = (uint8_t)'Q';
    dst[2] = (uint8_t)'F';
    dst[3] = (uint8_t)'T';
}

/* ------------------------------------------------------------- status codes
 *
 * Negative so a reader can `return QEAF_CONTAINER_E_HEADER;` and keep 0 as
 * success. qeaf_container_status_name() returns the spec token ("E_HEADER",
 * "SAI_ARCH", ...) for tool and loader output. */
typedef enum {
    QEAF_CONTAINER_OK = 0,
    QEAF_CONTAINER_E_HEADER = -1,
    QEAF_CONTAINER_E_MANIFEST = -2,
    QEAF_CONTAINER_E_LAYOUT = -3,
    QEAF_CONTAINER_E_ENTRY = -4,
    QEAF_CONTAINER_E_TRAILER = -5,
    QEAF_CONTAINER_E_INTEGRITY = -6,
    QEAF_CONTAINER_E_UNSUPPORTED = -7,
    QEAF_CONTAINER_E_TYPE = -8,
    QEAF_CONTAINER_E_FORMAT_MAJOR = -9,
    QEAF_CONTAINER_E_SPEC_MAJOR = -10,
    QEAF_CONTAINER_E_RUNTIME_OLD = -11,
    QEAF_CONTAINER_E_FEATURE_REQUIRED = -12,
    QEAF_CONTAINER_E_LEGACY_UNVERIFIED = -13,
    /* target selection (spec 7.3) */
    QEAF_CONTAINER_SAI_ARCH = -14,
    QEAF_CONTAINER_SAI_GPU_FORMAT = -15,
    QEAF_CONTAINER_THIEU_RAM = -16,
    QEAF_CONTAINER_SAI_RUNTIME = -17,
    QEAF_CONTAINER_SAI_PERM = -18
} qeaf_container_status_t;

static inline const char *qeaf_container_status_name(int status)
{
    switch (status) {
    case QEAF_CONTAINER_OK: return "OK";
    case QEAF_CONTAINER_E_HEADER: return "E_HEADER";
    case QEAF_CONTAINER_E_MANIFEST: return "E_MANIFEST";
    case QEAF_CONTAINER_E_LAYOUT: return "E_LAYOUT";
    case QEAF_CONTAINER_E_ENTRY: return "E_ENTRY";
    case QEAF_CONTAINER_E_TRAILER: return "E_TRAILER";
    case QEAF_CONTAINER_E_INTEGRITY: return "E_INTEGRITY";
    case QEAF_CONTAINER_E_UNSUPPORTED: return "E_UNSUPPORTED";
    case QEAF_CONTAINER_E_TYPE: return "E_TYPE";
    case QEAF_CONTAINER_E_FORMAT_MAJOR: return "E_FORMAT_MAJOR";
    case QEAF_CONTAINER_E_SPEC_MAJOR: return "E_SPEC_MAJOR";
    case QEAF_CONTAINER_E_RUNTIME_OLD: return "E_RUNTIME_OLD";
    case QEAF_CONTAINER_E_FEATURE_REQUIRED: return "E_FEATURE_REQUIRED";
    case QEAF_CONTAINER_E_LEGACY_UNVERIFIED: return "E_LEGACY_UNVERIFIED";
    case QEAF_CONTAINER_SAI_ARCH: return "SAI_ARCH";
    case QEAF_CONTAINER_SAI_GPU_FORMAT: return "SAI_GPU_FORMAT";
    case QEAF_CONTAINER_THIEU_RAM: return "THIEU_RAM";
    case QEAF_CONTAINER_SAI_RUNTIME: return "SAI_RUNTIME";
    case QEAF_CONTAINER_SAI_PERM: return "SAI_PERM";
    default: return "E_UNKNOWN";
    }
}

/* ------------------------------------------------------- decoded containers
 *
 * Native host structs: field order and padding are the compiler's business,
 * which is exactly why nothing here is ever cast onto a buffer. */
typedef struct {
    uint16_t format_major;
    uint16_t format_minor;
    uint32_t type_id;
    uint32_t flags;
    uint32_t header_size;
    uint32_t header_crc32;
    uint32_t manifest_len;
    uint32_t manifest_encoding;
    uint64_t payload_offset;
    uint64_t payload_size;
    uint64_t reserved0;
    uint64_t reserved1;
} qeaf_container_header_t;

typedef struct {
    uint32_t trailer_version;
    uint32_t payload_crc32;
    uint32_t trailer_crc32;
    uint32_t flags;
    uint8_t archive_sha256[QEAF_CONTAINER_SHA256_SIZE];
    uint32_t reserved0;
    uint64_t reserved1;
} qeaf_container_trailer_t;

/* Pure field encoding: no validation beyond the field widths. header_crc32 and
 * trailer_crc32 are written as given, so a writer fills the struct, packs it,
 * computes the CRC over the packed bytes (with the CRC field zeroed), packs
 * again. Callers must supply a QEAF_CONTAINER_HEADER_SIZE byte buffer. */
static inline void qeaf_container_header_pack(uint8_t *out,
                                              const qeaf_container_header_t *hdr)
{
    qeaf_container_put_magic(out + QEAF_CONTAINER_HDR_MAGIC);
    qeaf_put_u16le(out + QEAF_CONTAINER_HDR_FORMAT_MAJOR, hdr->format_major);
    qeaf_put_u16le(out + QEAF_CONTAINER_HDR_FORMAT_MINOR, hdr->format_minor);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_TYPE_ID, hdr->type_id);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_FLAGS, hdr->flags);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_HEADER_SIZE, hdr->header_size);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_HEADER_CRC32, hdr->header_crc32);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_MANIFEST_LEN, hdr->manifest_len);
    qeaf_put_u32le(out + QEAF_CONTAINER_HDR_MANIFEST_ENCODING,
                   hdr->manifest_encoding);
    qeaf_put_u64le(out + QEAF_CONTAINER_HDR_PAYLOAD_OFFSET, hdr->payload_offset);
    qeaf_put_u64le(out + QEAF_CONTAINER_HDR_PAYLOAD_SIZE, hdr->payload_size);
    qeaf_put_u64le(out + QEAF_CONTAINER_HDR_RESERVED0, hdr->reserved0);
    qeaf_put_u64le(out + QEAF_CONTAINER_HDR_RESERVED1, hdr->reserved1);
}

/* Unpacks fields only; the bytes at `in` stay untouched. The magic is not
 * verified here so a caller can probe the first 4 bytes once and then unpack
 * legacy or v1.0 layouts. */
static inline void qeaf_container_header_unpack(const uint8_t *in,
                                                qeaf_container_header_t *hdr)
{
    hdr->format_major =
        qeaf_get_u16le(in + QEAF_CONTAINER_HDR_FORMAT_MAJOR);
    hdr->format_minor =
        qeaf_get_u16le(in + QEAF_CONTAINER_HDR_FORMAT_MINOR);
    hdr->type_id = qeaf_get_u32le(in + QEAF_CONTAINER_HDR_TYPE_ID);
    hdr->flags = qeaf_get_u32le(in + QEAF_CONTAINER_HDR_FLAGS);
    hdr->header_size = qeaf_get_u32le(in + QEAF_CONTAINER_HDR_HEADER_SIZE);
    hdr->header_crc32 = qeaf_get_u32le(in + QEAF_CONTAINER_HDR_HEADER_CRC32);
    hdr->manifest_len = qeaf_get_u32le(in + QEAF_CONTAINER_HDR_MANIFEST_LEN);
    hdr->manifest_encoding =
        qeaf_get_u32le(in + QEAF_CONTAINER_HDR_MANIFEST_ENCODING);
    hdr->payload_offset =
        qeaf_get_u64le(in + QEAF_CONTAINER_HDR_PAYLOAD_OFFSET);
    hdr->payload_size = qeaf_get_u64le(in + QEAF_CONTAINER_HDR_PAYLOAD_SIZE);
    hdr->reserved0 = qeaf_get_u64le(in + QEAF_CONTAINER_HDR_RESERVED0);
    hdr->reserved1 = qeaf_get_u64le(in + QEAF_CONTAINER_HDR_RESERVED1);
}

static inline void qeaf_container_trailer_pack(uint8_t *out,
                                               const qeaf_container_trailer_t *trl)
{
    qeaf_container_put_trailer_magic(out + QEAF_CONTAINER_TRL_MAGIC);
    qeaf_put_u32le(out + QEAF_CONTAINER_TRL_VERSION, trl->trailer_version);
    qeaf_put_u32le(out + QEAF_CONTAINER_TRL_PAYLOAD_CRC32, trl->payload_crc32);
    qeaf_put_u32le(out + QEAF_CONTAINER_TRL_RESERVED0, trl->reserved0);
    memcpy(out + QEAF_CONTAINER_TRL_ARCHIVE_SHA256, trl->archive_sha256,
           QEAF_CONTAINER_SHA256_SIZE);
    qeaf_put_u32le(out + QEAF_CONTAINER_TRL_TRAILER_CRC32, trl->trailer_crc32);
    qeaf_put_u32le(out + QEAF_CONTAINER_TRL_FLAGS, trl->flags);
    qeaf_put_u64le(out + QEAF_CONTAINER_TRL_RESERVED1, trl->reserved1);
}

static inline void qeaf_container_trailer_unpack(const uint8_t *in,
                                                 qeaf_container_trailer_t *trl)
{
    trl->trailer_version =
        qeaf_get_u32le(in + QEAF_CONTAINER_TRL_VERSION);
    trl->payload_crc32 =
        qeaf_get_u32le(in + QEAF_CONTAINER_TRL_PAYLOAD_CRC32);
    trl->reserved0 = qeaf_get_u32le(in + QEAF_CONTAINER_TRL_RESERVED0);
    memcpy(trl->archive_sha256, in + QEAF_CONTAINER_TRL_ARCHIVE_SHA256,
           QEAF_CONTAINER_SHA256_SIZE);
    trl->trailer_crc32 =
        qeaf_get_u32le(in + QEAF_CONTAINER_TRL_TRAILER_CRC32);
    trl->flags = qeaf_get_u32le(in + QEAF_CONTAINER_TRL_FLAGS);
    trl->reserved1 = qeaf_get_u64le(in + QEAF_CONTAINER_TRL_RESERVED1);
}

/* Convenience for writers: a header with the v1.0 defaults filled in. The
 * caller still sets type_id, manifest_len and payload_offset/size. */
static inline void qeaf_container_header_init(qeaf_container_header_t *hdr,
                                              uint32_t type_id)
{
    memset(hdr, 0, sizeof *hdr);
    hdr->format_major = QEAF_CONTAINER_FORMAT_MAJOR;
    hdr->format_minor = QEAF_CONTAINER_FORMAT_MINOR;
    hdr->type_id = type_id;
    hdr->header_size = QEAF_CONTAINER_HEADER_SIZE;
    hdr->manifest_encoding = QEAF_CONTAINER_ENC_JSON;
}

static inline void qeaf_container_trailer_init(qeaf_container_trailer_t *trl)
{
    memset(trl, 0, sizeof *trl);
    trl->trailer_version = QEAF_CONTAINER_TRAILER_VERSION;
}

#endif /* QEAF_CONTAINER_H */
