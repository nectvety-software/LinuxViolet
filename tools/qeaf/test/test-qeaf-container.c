/* Unit tests for the VQEAF Container Format v1.0 shared header (Phase 0).
 *
 * Covers the little-endian wire helpers (including unaligned access, which is
 * what trips aarch64), the fixed 64-byte header and trailer layouts against
 * byte-for-byte golden vectors, the defaults, the magic probes and the status
 * code table. Build through tools/qeaf/test-container.sh so it also runs
 * freestanding-compiled for aarch64 with -mstrict-align.
 */
#include <stdio.h>
#include <string.h>

#include "qeaf_container.h"

static int failures;
static int checks;

#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            failures++;                                                \
        }                                                              \
    } while (0)

#define CHECK_BYTES(got, want, n)                                      \
    do {                                                               \
        checks++;                                                      \
        if (memcmp((got), (want), (n)) != 0) {                          \
            printf("FAIL %s:%d: bytes differ at %s\n", __FILE__,        \
                   __LINE__, #got);                                    \
            failures++;                                                \
        }                                                              \
    } while (0)

/* ------------------------------------------------ little-endian helpers --- */

static void test_endian_vectors(void)
{
    uint8_t b[16];

    memset(b, 0xAA, sizeof b);
    qeaf_put_u16le(b, 0x1234u);
    {
        static const uint8_t want[2] = { 0x34, 0x12 };
        CHECK_BYTES(b, want, 2);
    }
    CHECK(qeaf_get_u16le(b) == 0x1234u);
    CHECK(b[2] == 0xAA); /* must not write past the field */

    memset(b, 0xAA, sizeof b);
    qeaf_put_u32le(b, 0x12345678u);
    {
        static const uint8_t want[4] = { 0x78, 0x56, 0x34, 0x12 };
        CHECK_BYTES(b, want, 4);
    }
    CHECK(qeaf_get_u32le(b) == 0x12345678u);
    CHECK(b[4] == 0xAA);

    memset(b, 0xAA, sizeof b);
    qeaf_put_u64le(b, 0x0102030405060708ull);
    {
        static const uint8_t want[8] = { 0x08, 0x07, 0x06, 0x05,
                                         0x04, 0x03, 0x02, 0x01 };
        CHECK_BYTES(b, want, 8);
    }
    CHECK(qeaf_get_u64le(b) == 0x0102030405060708ull);
    CHECK(b[8] == 0xAA);

    /* Reading a big-endian-reported byte string still yields little-endian. */
    {
        static const uint8_t raw[8] = { 0xEF, 0xBE, 0xAD, 0xDE,
                                        0x0D, 0xF0, 0xAD, 0x0B };
        CHECK(qeaf_get_u16le(raw) == 0xBEEFu);
        CHECK(qeaf_get_u32le(raw) == 0xDEADBEEFu);
        CHECK(qeaf_get_u32le(raw + 4) == 0x0BADF00Du);
        CHECK(qeaf_get_u64le(raw) == 0x0BADF00DDEADBEEFull);
    }
}

static void test_endian_unaligned(void)
{
    /* Same values at every byte offset 1..7: a strict-alignment CPU rejects a
     * direct u32/u64 load here, so this is the guard for the memcpy helpers. */
    static const uint16_t v16[] = { 0u, 1u, 0x00FFu, 0xFFFFu, 0x1234u };
    static const uint32_t v32[] = { 0u, 1u, 0x7FFFFFFFu, 0xFFFFFFFFu, 0x12345678u };
    static const uint64_t v64[] = { 0u, 1u, 0xFFFFFFFFull, 0x0123456789ABCDEFull };
    uint8_t buf[32];

    for (size_t off = 0; off < 8; off++) {
        for (size_t i = 0; i < sizeof v16 / sizeof v16[0]; i++) {
            memset(buf, 0x5A, sizeof buf);
            qeaf_put_u16le(buf + off, v16[i]);
            CHECK(qeaf_get_u16le(buf + off) == v16[i]);
            CHECK(buf[off + 2] == 0x5A);
        }
        for (size_t i = 0; i < sizeof v32 / sizeof v32[0]; i++) {
            memset(buf, 0x5A, sizeof buf);
            qeaf_put_u32le(buf + off, v32[i]);
            CHECK(qeaf_get_u32le(buf + off) == v32[i]);
            CHECK(buf[off + 4] == 0x5A);
        }
        for (size_t i = 0; i < sizeof v64 / sizeof v64[0]; i++) {
            memset(buf, 0x5A, sizeof buf);
            qeaf_put_u64le(buf + off, v64[i]);
            CHECK(qeaf_get_u64le(buf + off) == v64[i]);
            CHECK(buf[off + 8] == 0x5A);
        }
    }
}

/* ------------------------------------------------------ header 64 B layout --- */

static qeaf_container_header_t sample_header(void)
{
    qeaf_container_header_t hdr;

    qeaf_container_header_init(&hdr, QEAF_CONTAINER_TYPE_APP);
    hdr.flags = QEAF_CONTAINER_FLAG_HAS_TRAILER | QEAF_CONTAINER_FLAG_STREAM_VERIFIED;
    hdr.header_crc32 = 0xA1B2C3D4u;
    hdr.manifest_len = 0x00000123u;
    hdr.payload_offset = 4096u;
    hdr.payload_size = 0x123456u;
    return hdr;
}

static void test_header_golden(void)
{
    static const uint8_t want[QEAF_CONTAINER_HEADER_SIZE] = {
        'V', 'Q', 'F', 'A',              /* 0  magic */
        0x01, 0x00,                      /* 4  format_major */
        0x00, 0x00,                      /* 6  format_minor */
        0x01, 0x00, 0x00, 0x00,          /* 8  type_id APP */
        0x09, 0x00, 0x00, 0x00,          /* 12 flags HAS_TRAILER|STREAM_VERIFIED */
        0x40, 0x00, 0x00, 0x00,          /* 16 header_size 64 */
        0xD4, 0xC3, 0xB2, 0xA1,          /* 20 header_crc32 */
        0x23, 0x01, 0x00, 0x00,          /* 24 manifest_len */
        0x00, 0x00, 0x00, 0x00,          /* 28 manifest_encoding JSON */
        0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* 32 payload_offset 4096 */
        0x56, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, /* 40 payload_size */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* 48 reserved0 */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  /* 56 reserved1 */
    };
    uint8_t buf[QEAF_CONTAINER_HEADER_SIZE];
    qeaf_container_header_t hdr = sample_header();

    memset(buf, 0xEE, sizeof buf);
    qeaf_container_header_pack(buf, &hdr);
    CHECK_BYTES(buf, want, sizeof want);
    CHECK(qeaf_container_has_magic(buf, sizeof buf));
}

static void test_header_unaligned(void)
{
    static const size_t offsets[] = { 1u, 3u, 5u, 7u };
    uint8_t scratch[QEAF_CONTAINER_HEADER_SIZE + 8];
    qeaf_container_header_t in = sample_header();

    for (size_t i = 0; i < sizeof offsets / sizeof offsets[0]; i++) {
        size_t off = offsets[i];
        qeaf_container_header_t out;
        memset(scratch, 0, sizeof scratch);
        memset(&out, 0, sizeof out);
        qeaf_container_header_pack(scratch + off, &in);
        qeaf_container_header_unpack(scratch + off, &out);
        CHECK(out.format_major == in.format_major);
        CHECK(out.format_minor == in.format_minor);
        CHECK(out.type_id == in.type_id);
        CHECK(out.flags == in.flags);
        CHECK(out.header_size == in.header_size);
        CHECK(out.header_crc32 == in.header_crc32);
        CHECK(out.manifest_len == in.manifest_len);
        CHECK(out.manifest_encoding == in.manifest_encoding);
        CHECK(out.payload_offset == in.payload_offset);
        CHECK(out.payload_size == in.payload_size);
        CHECK(out.reserved0 == in.reserved0);
        CHECK(out.reserved1 == in.reserved1);
    }
}

static void test_header_roundtrip_extremes(void)
{
    uint8_t buf[QEAF_CONTAINER_HEADER_SIZE];
    qeaf_container_header_t in;
    qeaf_container_header_t out;

    qeaf_container_header_init(&in, QEAF_CONTAINER_TYPE_MODULE);
    in.format_minor = 0xFFFFu;
    in.flags = 0xFFFFFFFFu;
    in.header_crc32 = 0xFFFFFFFFu;
    in.manifest_len = QEAF_CONTAINER_MAX_MANIFEST;
    in.manifest_encoding = QEAF_CONTAINER_ENC_CBOR;
    in.payload_offset = 0xFFFFFFFFFFFFFFFFull;
    in.payload_size = 0xFFFFFFFFFFFFFFFFull;
    in.reserved0 = 0x0102030405060708ull;
    in.reserved1 = 0xDEADBEEFull;

    qeaf_container_header_pack(buf, &in);
    memset(&out, 0, sizeof out);
    qeaf_container_header_unpack(buf, &out);

    CHECK(out.format_major == QEAF_CONTAINER_FORMAT_MAJOR);
    CHECK(out.format_minor == 0xFFFFu);
    CHECK(out.type_id == (uint32_t)QEAF_CONTAINER_TYPE_MODULE);
    CHECK(out.flags == 0xFFFFFFFFu);
    CHECK(out.header_size == QEAF_CONTAINER_HEADER_SIZE);
    CHECK(out.header_crc32 == 0xFFFFFFFFu);
    CHECK(out.manifest_len == QEAF_CONTAINER_MAX_MANIFEST);
    CHECK(out.manifest_encoding == (uint32_t)QEAF_CONTAINER_ENC_CBOR);
    CHECK(out.payload_offset == 0xFFFFFFFFFFFFFFFFull);
    CHECK(out.payload_size == 0xFFFFFFFFFFFFFFFFull);
    CHECK(out.reserved0 == 0x0102030405060708ull);
    CHECK(out.reserved1 == 0xDEADBEEFull);
}

/* ----------------------------------------------------- trailer 64 B layout --- */

static qeaf_container_trailer_t sample_trailer(void)
{
    qeaf_container_trailer_t trl;

    qeaf_container_trailer_init(&trl);
    trl.payload_crc32 = 0xDEADBEEFu;
    for (size_t i = 0; i < QEAF_CONTAINER_SHA256_SIZE; i++)
        trl.archive_sha256[i] = (uint8_t)i;
    trl.trailer_crc32 = 0x0BADF00Du;
    return trl;
}

static void test_trailer_golden(void)
{
    static const uint8_t want[QEAF_CONTAINER_TRAILER_SIZE] = {
        'V', 'Q', 'F', 'T',              /* 0  magic */
        0x01, 0x00, 0x00, 0x00,          /* 4  trailer_version */
        0xEF, 0xBE, 0xAD, 0xDE,          /* 8  payload_crc32 */
        0x00, 0x00, 0x00, 0x00,          /* 12 reserved0 */
        0x00, 0x01, 0x02, 0x03,          /* 16 archive_sha256 */
        0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B,
        0x0C, 0x0D, 0x0E, 0x0F,
        0x10, 0x11, 0x12, 0x13,
        0x14, 0x15, 0x16, 0x17,
        0x18, 0x19, 0x1A, 0x1B,
        0x1C, 0x1D, 0x1E, 0x1F,
        0x0D, 0xF0, 0xAD, 0x0B,          /* 48 trailer_crc32 */
        0x00, 0x00, 0x00, 0x00,          /* 52 flags */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 /* 56 reserved1 */
    };
    uint8_t buf[QEAF_CONTAINER_TRAILER_SIZE];
    qeaf_container_trailer_t trl = sample_trailer();

    memset(buf, 0xEE, sizeof buf);
    qeaf_container_trailer_pack(buf, &trl);
    CHECK_BYTES(buf, want, sizeof want);
    CHECK(qeaf_container_has_trailer_magic(buf, sizeof buf));
    CHECK(!qeaf_container_has_magic(buf, sizeof buf));
}

static void test_trailer_roundtrip(void)
{
    uint8_t scratch[QEAF_CONTAINER_TRAILER_SIZE + 4];
    qeaf_container_trailer_t in = sample_trailer();
    qeaf_container_trailer_t out;

    memset(scratch, 0, sizeof scratch);
    memset(&out, 0, sizeof out);
    qeaf_container_trailer_pack(scratch + 1, &in);
    qeaf_container_trailer_unpack(scratch + 1, &out);

    CHECK(out.trailer_version == QEAF_CONTAINER_TRAILER_VERSION);
    CHECK(out.payload_crc32 == in.payload_crc32);
    CHECK(out.trailer_crc32 == in.trailer_crc32);
    CHECK(out.flags == 0u);
    CHECK(out.reserved0 == 0u);
    CHECK(out.reserved1 == 0u);
    CHECK_BYTES(out.archive_sha256, in.archive_sha256, QEAF_CONTAINER_SHA256_SIZE);
}

/* ------------------------------------------------------------- magic probes --- */

static void test_magic_probes(void)
{
    static const uint8_t vqfa[4] = { 'V', 'Q', 'F', 'A' };
    static const uint8_t vqft[4] = { 'V', 'Q', 'F', 'T' };
    static const uint8_t qen1[8] = { 'Q', 'E', 'A', 'F', '-', 'Q', 'E', 'N' };
    uint8_t buf[8];

    CHECK(qeaf_container_has_magic(vqfa, 4));
    CHECK(!qeaf_container_has_magic(vqfa, 3));   /* short buffer */
    CHECK(!qeaf_container_has_magic(vqft, 4));   /* trailer magic is not VQFA */
    CHECK(qeaf_container_has_trailer_magic(vqft, 4));
    CHECK(!qeaf_container_has_trailer_magic(vqft, 3));
    CHECK(!qeaf_container_has_magic(qen1, sizeof qen1)); /* legacy .qen */
    CHECK(!qeaf_container_has_magic(buf, 0));

    memset(buf, 0, sizeof buf);
    qeaf_container_put_magic(buf);
    CHECK_BYTES(buf, vqfa, 4);
    qeaf_container_put_trailer_magic(buf);
    CHECK_BYTES(buf, vqft, 4);
}

/* ---------------------------------------------------------------- defaults --- */

static void test_defaults(void)
{
    qeaf_container_header_t hdr;
    qeaf_container_trailer_t trl;

    qeaf_container_header_init(&hdr, QEAF_CONTAINER_TYPE_ASSET);
    CHECK(hdr.format_major == 1u);
    CHECK(hdr.format_minor == 0u);
    CHECK(hdr.type_id == (uint32_t)QEAF_CONTAINER_TYPE_ASSET);
    CHECK(hdr.header_size == QEAF_CONTAINER_HEADER_SIZE);
    CHECK(hdr.header_crc32 == 0u);
    CHECK(hdr.manifest_len == 0u);
    CHECK(hdr.manifest_encoding == (uint32_t)QEAF_CONTAINER_ENC_JSON);
    CHECK(hdr.payload_offset == 0u);
    CHECK(hdr.payload_size == 0u);
    CHECK(hdr.flags == 0u);
    CHECK(hdr.reserved0 == 0u);
    CHECK(hdr.reserved1 == 0u);

    qeaf_container_trailer_init(&trl);
    CHECK(trl.trailer_version == QEAF_CONTAINER_TRAILER_VERSION);
    CHECK(trl.payload_crc32 == 0u);
    CHECK(trl.trailer_crc32 == 0u);
    CHECK(trl.flags == 0u);
    {
        static const uint8_t zero[QEAF_CONTAINER_SHA256_SIZE] = { 0 };
        CHECK_BYTES(trl.archive_sha256, zero, QEAF_CONTAINER_SHA256_SIZE);
    }
}

/* ------------------------------------------------------------ status codes --- */

static void test_status_names(void)
{
    static const struct {
        int code;
        const char *name;
    } table[] = {
        { QEAF_CONTAINER_OK, "OK" },
        { QEAF_CONTAINER_E_HEADER, "E_HEADER" },
        { QEAF_CONTAINER_E_MANIFEST, "E_MANIFEST" },
        { QEAF_CONTAINER_E_LAYOUT, "E_LAYOUT" },
        { QEAF_CONTAINER_E_ENTRY, "E_ENTRY" },
        { QEAF_CONTAINER_E_TRAILER, "E_TRAILER" },
        { QEAF_CONTAINER_E_INTEGRITY, "E_INTEGRITY" },
        { QEAF_CONTAINER_E_UNSUPPORTED, "E_UNSUPPORTED" },
        { QEAF_CONTAINER_E_TYPE, "E_TYPE" },
        { QEAF_CONTAINER_E_FORMAT_MAJOR, "E_FORMAT_MAJOR" },
        { QEAF_CONTAINER_E_SPEC_MAJOR, "E_SPEC_MAJOR" },
        { QEAF_CONTAINER_E_RUNTIME_OLD, "E_RUNTIME_OLD" },
        { QEAF_CONTAINER_E_FEATURE_REQUIRED, "E_FEATURE_REQUIRED" },
        { QEAF_CONTAINER_E_LEGACY_UNVERIFIED, "E_LEGACY_UNVERIFIED" },
        { QEAF_CONTAINER_SAI_ARCH, "SAI_ARCH" },
        { QEAF_CONTAINER_SAI_GPU_FORMAT, "SAI_GPU_FORMAT" },
        { QEAF_CONTAINER_THIEU_RAM, "THIEU_RAM" },
        { QEAF_CONTAINER_SAI_RUNTIME, "SAI_RUNTIME" },
        { QEAF_CONTAINER_SAI_PERM, "SAI_PERM" }
    };

    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        CHECK(strcmp(qeaf_container_status_name(table[i].code), table[i].name) == 0);
        /* every code must be unique so a loader can compare numerically */
        for (size_t j = i + 1; j < sizeof table / sizeof table[0]; j++)
            CHECK(table[i].code != table[j].code);
    }
    CHECK(QEAF_CONTAINER_OK == 0);
    for (size_t i = 1; i < sizeof table / sizeof table[0]; i++)
        CHECK(table[i].code < 0);
    CHECK(strcmp(qeaf_container_status_name(-999), "E_UNKNOWN") == 0);
}

/* ----------------------------------------------------- declared constants --- */

static void test_constants(void)
{
    CHECK(QEAF_CONTAINER_HEADER_SIZE == 64u);
    CHECK(QEAF_CONTAINER_TRAILER_SIZE == 64u);
    CHECK(QEAF_CONTAINER_MAGIC_SIZE == 4u);
    CHECK(sizeof(QEAF_CONTAINER_MAGIC) == 5u);          /* "VQFA" + NUL */
    CHECK(sizeof(QEAF_CONTAINER_TRAILER_MAGIC) == 5u);
    CHECK(QEAF_CONTAINER_MAX_MANIFEST == 1048576u);
    CHECK(QEAF_CONTAINER_MAX_MANIFEST_DEPTH == 32u);
    CHECK(QEAF_CONTAINER_ALIGN_STREAM == 64u);
    CHECK(QEAF_CONTAINER_ALIGN_MMAP == 4096u);
    CHECK(QEAF_CONTAINER_ALIGN_MMAP % QEAF_CONTAINER_ALIGN_STREAM == 0u);
    CHECK(QEAF_CONTAINER_ED25519_SIGNATURE_SIZE == 64u);
    CHECK(QEAF_CONTAINER_FLAG_KNOWN_MASK == 0x0Fu);
    CHECK(QEAF_CONTAINER_FLAG_RESERVED_FIRST == 8u);
    CHECK((int)QEAF_CONTAINER_TYPE_APP == 1);
    CHECK((int)QEAF_CONTAINER_TYPE_ASSET == 2);
    CHECK((int)QEAF_CONTAINER_TYPE_MODULE == 3);
    CHECK((int)QEAF_CONTAINER_ENC_JSON == 0);
    CHECK((int)QEAF_CONTAINER_ENC_CBOR == 1);
    CHECK(sizeof(uint16_t) == 2u);
    CHECK(sizeof(uint32_t) == 4u);
    CHECK(sizeof(uint64_t) == 8u);
}

int main(void)
{
    test_endian_vectors();
    test_endian_unaligned();
    test_header_golden();
    test_header_unaligned();
    test_header_roundtrip_extremes();
    test_trailer_golden();
    test_trailer_roundtrip();
    test_magic_probes();
    test_defaults();
    test_status_names();
    test_constants();

    if (failures != 0) {
        printf("QEAF_CONTAINER_TEST_FAIL %d/%d\n", failures, checks);
        return 1;
    }
    printf("QEAF_CONTAINER_TEST_PASS %d checks\n", checks);
    return 0;
}
