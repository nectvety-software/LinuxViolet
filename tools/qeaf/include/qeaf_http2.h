/* HTTP/2 client library (h2c, cleartext) for the QEAF native API.
 *
 * Header-only, freestanding: no libc, no allocator. Transport is the same
 * qeaf_http_io_t vtable as qeaf_http.h. One active stream per client; create a
 * new client (new connection) per request.
 *
 * Implemented from RFC 9113 (HTTP/2) and RFC 7541 (HPACK):
 *   - connection preface, SETTINGS exchange and ACK, PING ACK;
 *   - HEADERS + CONTINUATION with HPACK request encoding
 *     (indexed static fields and literals, no Huffman on encode);
 *   - HPACK response decoding: static and dynamic tables, size updates,
 *     Huffman decoding (RFC 7541 Appendix B trie);
 *   - DATA with connection/stream flow control and WINDOW_UPDATE;
 *   - RST_STREAM and GOAWAY surfaced as errors.
 *
 * Note: HTTP/2 over TLS is not available on the current QEAF ABI (no TLS);
 * this client speaks h2c (prior knowledge), which servers expose on
 * cleartext ports.
 */
#ifndef VQEAF_QEAF_HTTP2_H
#define VQEAF_QEAF_HTTP2_H

#include "qeaf_http.h"

#ifndef QEAF_H2_TX_BUFFER
#define QEAF_H2_TX_BUFFER 4096
#endif
#ifndef QEAF_H2_RX_BUFFER
#define QEAF_H2_RX_BUFFER 16384
#endif
#ifndef QEAF_H2_HPACK_TX
#define QEAF_H2_HPACK_TX 2048
#endif
#ifndef QEAF_H2_HPACK_RX
#define QEAF_H2_HPACK_RX 8192
#endif
#ifndef QEAF_H2_RECV_WINDOW
#define QEAF_H2_RECV_WINDOW (1024u * 1024u)
#endif
#ifndef QEAF_H2_DYN_ENTRIES
#define QEAF_H2_DYN_ENTRIES 64
#endif
#ifndef QEAF_H2_FIELD_MAX
#define QEAF_H2_FIELD_MAX 512
#endif

#define QEAF_H2_STATIC_COUNT 61
#define QEAF_H2_HUFFMAN_COUNT 257
#define QEAF_H2_TRIE_NODES 513

/* Frame types (RFC 9113 section 6). */
#define QEAF_H2_DATA 0x00
#define QEAF_H2_HEADERS 0x01
#define QEAF_H2_PRIORITY 0x02
#define QEAF_H2_RST_STREAM 0x03
#define QEAF_H2_SETTINGS 0x04
#define QEAF_H2_PUSH_PROMISE 0x05
#define QEAF_H2_PING 0x06
#define QEAF_H2_GOAWAY 0x07
#define QEAF_H2_WINDOW_UPDATE 0x08
#define QEAF_H2_CONTINUATION 0x09

/* Frame flags. */
#define QEAF_H2_FLAG_END_STREAM 0x01
#define QEAF_H2_FLAG_ACK 0x01
#define QEAF_H2_FLAG_END_HEADERS 0x04
#define QEAF_H2_FLAG_PADDED 0x08
#define QEAF_H2_FLAG_PRIORITY 0x20

/* Settings ids. */
#define QEAF_H2_SETTINGS_HEADER_TABLE_SIZE 0x01
#define QEAF_H2_SETTINGS_ENABLE_PUSH 0x02
#define QEAF_H2_SETTINGS_MAX_CONCURRENT_STREAMS 0x03
#define QEAF_H2_SETTINGS_INITIAL_WINDOW_SIZE 0x04
#define QEAF_H2_SETTINGS_MAX_FRAME_SIZE 0x05
#define QEAF_H2_SETTINGS_MAX_HEADER_LIST_SIZE 0x06

#define QEAF_H2_DEFAULT_WINDOW 65535
#define QEAF_H2_DEFAULT_FRAME 16384
#define QEAF_H2_MAX_WINDOW 0x7FFFFFFF

/* Error codes (RFC 9113 section 7). */
#define QEAF_H2_NO_ERROR 0x00
#define QEAF_H2_PROTOCOL_ERROR 0x01
#define QEAF_H2_INTERNAL_ERROR 0x02
#define QEAF_H2_FLOW_CONTROL_ERROR 0x03
#define QEAF_H2_STREAM_CLOSED 0x05
#define QEAF_H2_FRAME_SIZE_ERROR 0x06
#define QEAF_H2_REFUSED_STREAM 0x07
#define QEAF_H2_CANCEL 0x08
#define QEAF_H2_COMPRESSION_ERROR 0x09

/* Errors returned by the library. */
#define QEAF_H2_OK 0
#define QEAF_H2_ERR_ARG (-1)
#define QEAF_H2_ERR_IO (-2)
#define QEAF_H2_ERR_PROTOCOL (-3)
#define QEAF_H2_ERR_HPACK (-4)
#define QEAF_H2_ERR_OVERFLOW (-5)
#define QEAF_H2_ERR_STATE (-6)
#define QEAF_H2_ERR_STREAM (-7)

typedef struct {
    const char *name;
    const char *value;
} qeaf_h2_static_entry_t;

typedef struct {
    uint32_t code;
    uint8_t bits;
} qeaf_h2_huffman_code_t;

typedef struct {
    int16_t child[2];
    int16_t symbol;
} qeaf_h2_trie_node_t;

typedef struct {
    uint16_t status;
    uint8_t complete;
    uint32_t body_len;
    uint32_t header_count;
    uint32_t error_code; /* RST_STREAM or GOAWAY error */
} qeaf_h2_response_t;

typedef enum {
    QEAF_H2_IDLE = 0,
    QEAF_H2_CONNECTING,
    QEAF_H2_WORKING,
    QEAF_H2_DONE,
    QEAF_H2_FAILED
} qeaf_h2_state_t;

typedef struct {
    const char *host;
    uint16_t port;
    const char *path;
    qeaf_http_method_t method;
    const qeaf_http_header_t *headers;
    uint32_t header_count;
    const uint8_t *body;
    uint32_t body_len;
} qeaf_h2_request_t;

typedef struct {
    const qeaf_http_io_t *io;
    int socket;
    uint8_t state;
    int32_t error;

    /* outbound frames */
    uint8_t tx[QEAF_H2_TX_BUFFER];
    uint32_t tx_len;
    uint32_t tx_sent;

    /* inbound bytes + frame assembly */
    uint8_t rx[QEAF_H2_RX_BUFFER];
    uint32_t rx_len;
    uint8_t frame_header[9];
    uint32_t frame_have;
    uint32_t frame_need;
    uint8_t frame_type;
    uint8_t frame_flags;
    uint32_t frame_stream;

    /* connection */
    uint8_t preface_sent;
    uint8_t got_settings;
    uint8_t settings_acked;
    uint32_t peer_max_frame;
    int32_t conn_window;
    int32_t stream_window;
    uint32_t stream_id;

    /* request */
    const uint8_t *req_body;
    uint32_t req_body_len;
    uint32_t req_body_sent;
    uint8_t request_queued;
    uint8_t end_stream_sent;

    /* HEADERS block being sent / received */
    uint8_t hpack_tx[QEAF_H2_HPACK_TX];
    uint32_t hpack_tx_len;
    uint8_t hpack_rx[QEAF_H2_HPACK_RX];
    uint32_t hpack_rx_len;
    uint8_t hpack_pending;

    /* HPACK dynamic table (newest first) */
    uint8_t dyn_arena[4096];
    uint32_t dyn_used;
    uint32_t dyn_max;
    struct {
        uint16_t name_off, name_len, value_off, value_len;
    } dyn_entries[QEAF_H2_DYN_ENTRIES];
    uint32_t dyn_count;

    /* HPACK huffman decode trie */
    qeaf_h2_trie_node_t trie[QEAF_H2_TRIE_NODES];
    uint16_t trie_nodes;

    /* decoded headers */
    qeaf_http_header_t headers[QEAF_HTTP_MAX_HEADERS];
    char header_store[QEAF_HTTP_HEADER_STORE];
    uint32_t header_store_len;
    uint32_t header_count;

    /* body destination */
    uint8_t *body_out;
    uint32_t body_cap;
    uint32_t body_len;

    qeaf_h2_response_t response;
} qeaf_h2_client_t;

/* @generated hpack begin */
static const qeaf_h2_static_entry_t qeaf_h2_static_table[QEAF_H2_STATIC_COUNT] = {
    { ":authority", "" },
    { ":method", "GET" },
    { ":method", "POST" },
    { ":path", "/" },
    { ":path", "/index.html" },
    { ":scheme", "http" },
    { ":scheme", "https" },
    { ":status", "200" },
    { ":status", "204" },
    { ":status", "206" },
    { ":status", "304" },
    { ":status", "400" },
    { ":status", "404" },
    { ":status", "500" },
    { "accept-charset", "" },
    { "accept-encoding", "gzip, deflate" },
    { "accept-language", "" },
    { "accept-ranges", "" },
    { "accept", "" },
    { "access-control-allow-origin", "" },
    { "age", "" },
    { "allow", "" },
    { "authorization", "" },
    { "cache-control", "" },
    { "content-disposition", "" },
    { "content-encoding", "" },
    { "content-language", "" },
    { "content-length", "" },
    { "content-location", "" },
    { "content-range", "" },
    { "content-type", "" },
    { "cookie", "" },
    { "date", "" },
    { "etag", "" },
    { "expect", "" },
    { "expires", "" },
    { "from", "" },
    { "host", "" },
    { "if-match", "" },
    { "if-modified-since", "" },
    { "if-none-match", "" },
    { "if-range", "" },
    { "if-unmodified-since", "" },
    { "last-modified", "" },
    { "link", "" },
    { "location", "" },
    { "max-forwards", "" },
    { "proxy-authenticate", "" },
    { "proxy-authorization", "" },
    { "range", "" },
    { "referer", "" },
    { "refresh", "" },
    { "retry-after", "" },
    { "server", "" },
    { "set-cookie", "" },
    { "strict-transport-security", "" },
    { "transfer-encoding", "" },
    { "user-agent", "" },
    { "vary", "" },
    { "via", "" },
    { "www-authenticate", "" },
};

static const qeaf_h2_huffman_code_t qeaf_h2_huffman_table[QEAF_H2_HUFFMAN_COUNT] = {
    { 0x00001FF8u, 13 },
    { 0x007FFFD8u, 23 },
    { 0x0FFFFFE2u, 28 },
    { 0x0FFFFFE3u, 28 },
    { 0x0FFFFFE4u, 28 },
    { 0x0FFFFFE5u, 28 },
    { 0x0FFFFFE6u, 28 },
    { 0x0FFFFFE7u, 28 },
    { 0x0FFFFFE8u, 28 },
    { 0x00FFFFEAu, 24 },
    { 0x3FFFFFFCu, 30 },
    { 0x0FFFFFE9u, 28 },
    { 0x0FFFFFEAu, 28 },
    { 0x3FFFFFFDu, 30 },
    { 0x0FFFFFEBu, 28 },
    { 0x0FFFFFECu, 28 },
    { 0x0FFFFFEDu, 28 },
    { 0x0FFFFFEEu, 28 },
    { 0x0FFFFFEFu, 28 },
    { 0x0FFFFFF0u, 28 },
    { 0x0FFFFFF1u, 28 },
    { 0x0FFFFFF2u, 28 },
    { 0x3FFFFFFEu, 30 },
    { 0x0FFFFFF3u, 28 },
    { 0x0FFFFFF4u, 28 },
    { 0x0FFFFFF5u, 28 },
    { 0x0FFFFFF6u, 28 },
    { 0x0FFFFFF7u, 28 },
    { 0x0FFFFFF8u, 28 },
    { 0x0FFFFFF9u, 28 },
    { 0x0FFFFFFAu, 28 },
    { 0x0FFFFFFBu, 28 },
    { 0x00000014u, 6 },
    { 0x000003F8u, 10 },
    { 0x000003F9u, 10 },
    { 0x00000FFAu, 12 },
    { 0x00001FF9u, 13 },
    { 0x00000015u, 6 },
    { 0x000000F8u, 8 },
    { 0x000007FAu, 11 },
    { 0x000003FAu, 10 },
    { 0x000003FBu, 10 },
    { 0x000000F9u, 8 },
    { 0x000007FBu, 11 },
    { 0x000000FAu, 8 },
    { 0x00000016u, 6 },
    { 0x00000017u, 6 },
    { 0x00000018u, 6 },
    { 0x00000000u, 5 },
    { 0x00000001u, 5 },
    { 0x00000002u, 5 },
    { 0x00000019u, 6 },
    { 0x0000001Au, 6 },
    { 0x0000001Bu, 6 },
    { 0x0000001Cu, 6 },
    { 0x0000001Du, 6 },
    { 0x0000001Eu, 6 },
    { 0x0000001Fu, 6 },
    { 0x0000005Cu, 7 },
    { 0x000000FBu, 8 },
    { 0x00007FFCu, 15 },
    { 0x00000020u, 6 },
    { 0x00000FFBu, 12 },
    { 0x000003FCu, 10 },
    { 0x00001FFAu, 13 },
    { 0x00000021u, 6 },
    { 0x0000005Du, 7 },
    { 0x0000005Eu, 7 },
    { 0x0000005Fu, 7 },
    { 0x00000060u, 7 },
    { 0x00000061u, 7 },
    { 0x00000062u, 7 },
    { 0x00000063u, 7 },
    { 0x00000064u, 7 },
    { 0x00000065u, 7 },
    { 0x00000066u, 7 },
    { 0x00000067u, 7 },
    { 0x00000068u, 7 },
    { 0x00000069u, 7 },
    { 0x0000006Au, 7 },
    { 0x0000006Bu, 7 },
    { 0x0000006Cu, 7 },
    { 0x0000006Du, 7 },
    { 0x0000006Eu, 7 },
    { 0x0000006Fu, 7 },
    { 0x00000070u, 7 },
    { 0x00000071u, 7 },
    { 0x00000072u, 7 },
    { 0x000000FCu, 8 },
    { 0x00000073u, 7 },
    { 0x000000FDu, 8 },
    { 0x00001FFBu, 13 },
    { 0x0007FFF0u, 19 },
    { 0x00001FFCu, 13 },
    { 0x00003FFCu, 14 },
    { 0x00000022u, 6 },
    { 0x00007FFDu, 15 },
    { 0x00000003u, 5 },
    { 0x00000023u, 6 },
    { 0x00000004u, 5 },
    { 0x00000024u, 6 },
    { 0x00000005u, 5 },
    { 0x00000025u, 6 },
    { 0x00000026u, 6 },
    { 0x00000027u, 6 },
    { 0x00000006u, 5 },
    { 0x00000074u, 7 },
    { 0x00000075u, 7 },
    { 0x00000028u, 6 },
    { 0x00000029u, 6 },
    { 0x0000002Au, 6 },
    { 0x00000007u, 5 },
    { 0x0000002Bu, 6 },
    { 0x00000076u, 7 },
    { 0x0000002Cu, 6 },
    { 0x00000008u, 5 },
    { 0x00000009u, 5 },
    { 0x0000002Du, 6 },
    { 0x00000077u, 7 },
    { 0x00000078u, 7 },
    { 0x00000079u, 7 },
    { 0x0000007Au, 7 },
    { 0x0000007Bu, 7 },
    { 0x00007FFEu, 15 },
    { 0x000007FCu, 11 },
    { 0x00003FFDu, 14 },
    { 0x00001FFDu, 13 },
    { 0x0FFFFFFCu, 28 },
    { 0x000FFFE6u, 20 },
    { 0x003FFFD2u, 22 },
    { 0x000FFFE7u, 20 },
    { 0x000FFFE8u, 20 },
    { 0x003FFFD3u, 22 },
    { 0x003FFFD4u, 22 },
    { 0x003FFFD5u, 22 },
    { 0x007FFFD9u, 23 },
    { 0x003FFFD6u, 22 },
    { 0x007FFFDAu, 23 },
    { 0x007FFFDBu, 23 },
    { 0x007FFFDCu, 23 },
    { 0x007FFFDDu, 23 },
    { 0x007FFFDEu, 23 },
    { 0x00FFFFEBu, 24 },
    { 0x007FFFDFu, 23 },
    { 0x00FFFFECu, 24 },
    { 0x00FFFFEDu, 24 },
    { 0x003FFFD7u, 22 },
    { 0x007FFFE0u, 23 },
    { 0x00FFFFEEu, 24 },
    { 0x007FFFE1u, 23 },
    { 0x007FFFE2u, 23 },
    { 0x007FFFE3u, 23 },
    { 0x007FFFE4u, 23 },
    { 0x001FFFDCu, 21 },
    { 0x003FFFD8u, 22 },
    { 0x007FFFE5u, 23 },
    { 0x003FFFD9u, 22 },
    { 0x007FFFE6u, 23 },
    { 0x007FFFE7u, 23 },
    { 0x00FFFFEFu, 24 },
    { 0x003FFFDAu, 22 },
    { 0x001FFFDDu, 21 },
    { 0x000FFFE9u, 20 },
    { 0x003FFFDBu, 22 },
    { 0x003FFFDCu, 22 },
    { 0x007FFFE8u, 23 },
    { 0x007FFFE9u, 23 },
    { 0x001FFFDEu, 21 },
    { 0x007FFFEAu, 23 },
    { 0x003FFFDDu, 22 },
    { 0x003FFFDEu, 22 },
    { 0x00FFFFF0u, 24 },
    { 0x001FFFDFu, 21 },
    { 0x003FFFDFu, 22 },
    { 0x007FFFEBu, 23 },
    { 0x007FFFECu, 23 },
    { 0x001FFFE0u, 21 },
    { 0x001FFFE1u, 21 },
    { 0x003FFFE0u, 22 },
    { 0x001FFFE2u, 21 },
    { 0x007FFFEDu, 23 },
    { 0x003FFFE1u, 22 },
    { 0x007FFFEEu, 23 },
    { 0x007FFFEFu, 23 },
    { 0x000FFFEAu, 20 },
    { 0x003FFFE2u, 22 },
    { 0x003FFFE3u, 22 },
    { 0x003FFFE4u, 22 },
    { 0x007FFFF0u, 23 },
    { 0x003FFFE5u, 22 },
    { 0x003FFFE6u, 22 },
    { 0x007FFFF1u, 23 },
    { 0x03FFFFE0u, 26 },
    { 0x03FFFFE1u, 26 },
    { 0x000FFFEBu, 20 },
    { 0x0007FFF1u, 19 },
    { 0x003FFFE7u, 22 },
    { 0x007FFFF2u, 23 },
    { 0x003FFFE8u, 22 },
    { 0x01FFFFECu, 25 },
    { 0x03FFFFE2u, 26 },
    { 0x03FFFFE3u, 26 },
    { 0x03FFFFE4u, 26 },
    { 0x07FFFFDEu, 27 },
    { 0x07FFFFDFu, 27 },
    { 0x03FFFFE5u, 26 },
    { 0x00FFFFF1u, 24 },
    { 0x01FFFFEDu, 25 },
    { 0x0007FFF2u, 19 },
    { 0x001FFFE3u, 21 },
    { 0x03FFFFE6u, 26 },
    { 0x07FFFFE0u, 27 },
    { 0x07FFFFE1u, 27 },
    { 0x03FFFFE7u, 26 },
    { 0x07FFFFE2u, 27 },
    { 0x00FFFFF2u, 24 },
    { 0x001FFFE4u, 21 },
    { 0x001FFFE5u, 21 },
    { 0x03FFFFE8u, 26 },
    { 0x03FFFFE9u, 26 },
    { 0x0FFFFFFDu, 28 },
    { 0x07FFFFE3u, 27 },
    { 0x07FFFFE4u, 27 },
    { 0x07FFFFE5u, 27 },
    { 0x000FFFECu, 20 },
    { 0x00FFFFF3u, 24 },
    { 0x000FFFEDu, 20 },
    { 0x001FFFE6u, 21 },
    { 0x003FFFE9u, 22 },
    { 0x001FFFE7u, 21 },
    { 0x001FFFE8u, 21 },
    { 0x007FFFF3u, 23 },
    { 0x003FFFEAu, 22 },
    { 0x003FFFEBu, 22 },
    { 0x01FFFFEEu, 25 },
    { 0x01FFFFEFu, 25 },
    { 0x00FFFFF4u, 24 },
    { 0x00FFFFF5u, 24 },
    { 0x03FFFFEAu, 26 },
    { 0x007FFFF4u, 23 },
    { 0x03FFFFEBu, 26 },
    { 0x07FFFFE6u, 27 },
    { 0x03FFFFECu, 26 },
    { 0x03FFFFEDu, 26 },
    { 0x07FFFFE7u, 27 },
    { 0x07FFFFE8u, 27 },
    { 0x07FFFFE9u, 27 },
    { 0x07FFFFEAu, 27 },
    { 0x07FFFFEBu, 27 },
    { 0x0FFFFFFEu, 28 },
    { 0x07FFFFECu, 27 },
    { 0x07FFFFEDu, 27 },
    { 0x07FFFFEEu, 27 },
    { 0x07FFFFEFu, 27 },
    { 0x07FFFFF0u, 27 },
    { 0x03FFFFEEu, 26 },
    { 0x3FFFFFFFu, 30 },
};
/* @generated hpack end */

/* --------------------------------------------------------------- helpers */

static inline uint32_t qh2_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint32_t qh2_be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

static inline uint16_t qh2_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void qh2_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static inline int qh2_memeq(const char *a, const char *b)
{
    while(*a != '\0' && *b != '\0') {
        if(*a != *b) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

/* --------------------------------------------------------------- huffman */

/* Builds the Huffman decoding trie from the RFC 7541 table. */
static inline int qeaf_h2_trie_build(qeaf_h2_client_t *client)
{
    uint32_t i;
    client->trie_nodes = 1;
    client->trie[0].child[0] = -1;
    client->trie[0].child[1] = -1;
    client->trie[0].symbol = -1;
    for(i = 0; i < QEAF_H2_HUFFMAN_COUNT; i++) {
        uint32_t code = qeaf_h2_huffman_table[i].code;
        uint32_t bits = qeaf_h2_huffman_table[i].bits;
        uint32_t node = 0;
        uint32_t bit;
        for(bit = 0; bit < bits; bit++) {
            uint32_t b = (code >> (bits - 1 - bit)) & 1u;
            int16_t next = client->trie[node].child[b];
            if(next < 0) {
                if(client->trie_nodes >= QEAF_H2_TRIE_NODES) return QEAF_H2_ERR_HPACK;
                next = (int16_t)client->trie_nodes;
                client->trie_nodes++;
                client->trie[next].child[0] = -1;
                client->trie[next].child[1] = -1;
                client->trie[next].symbol = -1;
                client->trie[node].child[b] = next;
            }
            node = (uint32_t)next;
        }
        client->trie[node].symbol = (int16_t)i;
    }
    return QEAF_H2_OK;
}

/* Decodes a Huffman string into out[0..cap). Returns the length or a
 * negative QEAF_H2_ERR_*. */
static inline int qeaf_h2_huffman_decode(const qeaf_h2_client_t *client,
                                         const uint8_t *data, uint32_t length,
                                         char *out, uint32_t cap)
{
    uint32_t node = 0;
    uint32_t produced = 0;
    uint32_t pending_bits = 0;
    uint32_t pending_ones = 1;
    uint32_t i;
    for(i = 0; i < length; i++) {
        uint32_t bit;
        for(bit = 0; bit < 8; bit++) {
            uint32_t b = (data[i] >> (7 - bit)) & 1u;
            int16_t next = client->trie[node].child[b];
            if(next < 0) return QEAF_H2_ERR_HPACK;
            node = (uint32_t)next;
            pending_bits++;
            if(b == 0) pending_ones = 0;
            if(client->trie[node].symbol >= 0) {
                if(client->trie[node].symbol != 256) { /* EOS is padding only */
                    if(produced >= cap) return QEAF_H2_ERR_OVERFLOW;
                    out[produced++] = (char)client->trie[node].symbol;
                }
                node = 0;
                pending_bits = 0;
                pending_ones = 1;
            }
        }
    }
    /* Remaining bits must be a prefix of EOS: at most 7 one bits. */
    if(pending_bits > 7 || !pending_ones) return QEAF_H2_ERR_HPACK;
    return (int)produced;
}

/* ------------------------------------------------------------- hpack int */

/* Decodes an HPACK integer with a `mask` prefix. Returns bytes consumed or
 * negative on error. */
static inline int qh2_hpack_int(const uint8_t *data, uint32_t length,
                                uint32_t mask, uint32_t *out)
{
    uint32_t value;
    uint32_t shift = 0;
    uint32_t i = 1;
    if(length == 0) return QEAF_H2_ERR_HPACK;
    value = data[0] & mask;
    if(value < mask) {
        *out = value;
        return 1;
    }
    while(i < length) {
        uint8_t byte = data[i++];
        if(shift > 21) return QEAF_H2_ERR_HPACK;
        value += (uint32_t)(byte & 0x7F) << shift;
        shift += 7;
        if((byte & 0x80) == 0) {
            *out = value;
            return (int)i;
        }
    }
    return QEAF_H2_ERR_HPACK;
}

/* Decodes an HPACK string. `out`/`cap` receive the raw bytes. Returns bytes
 * consumed or negative. */
static inline int qh2_hpack_string(qeaf_h2_client_t *client,
                                   const uint8_t *data, uint32_t length,
                                   char *out, uint32_t cap, uint32_t *out_len)
{
    uint32_t str_len;
    int used;
    int huffman;
    if(length == 0) return QEAF_H2_ERR_HPACK;
    huffman = (data[0] & 0x80u) != 0u;
    used = qh2_hpack_int(data, length, 0x7Fu, &str_len);
    if(used < 0) return used;
    if((uint32_t)used + str_len > length) return QEAF_H2_ERR_HPACK;
    if(huffman) {
        int produced = qeaf_h2_huffman_decode(client, data + used, str_len, out, cap);
        if(produced < 0) return produced;
        *out_len = (uint32_t)produced;
    } else {
        if(str_len > cap) return QEAF_H2_ERR_OVERFLOW;
        for(uint32_t i = 0; i < str_len; i++) out[i] = (char)data[used + i];
        *out_len = str_len;
    }
    return used + (int)str_len;
}

/* ---------------------------------------------------- hpack dynamic table */

static inline void qeaf_h2_dyn_clear(qeaf_h2_client_t *client)
{
    client->dyn_used = 0;
    client->dyn_count = 0;
}

/* Entry index 0 = newest. Returns name/value slices. */
static inline int qeaf_h2_dyn_get(const qeaf_h2_client_t *client, uint32_t index,
                                  const char **name, uint32_t *name_len,
                                  const char **value, uint32_t *value_len)
{
    if(index >= client->dyn_count) return 0;
    *name = (const char *)client->dyn_arena + client->dyn_entries[index].name_off;
    *name_len = client->dyn_entries[index].name_len;
    *value = (const char *)client->dyn_arena + client->dyn_entries[index].value_off;
    *value_len = client->dyn_entries[index].value_len;
    return 1;
}

static inline void qeaf_h2_dyn_evict(qeaf_h2_client_t *client)
{
    while(client->dyn_count > 0 && client->dyn_used > client->dyn_max) {
        uint32_t last = client->dyn_count - 1;
        client->dyn_used -= client->dyn_entries[last].name_len +
                            client->dyn_entries[last].value_len + 32u;
        client->dyn_count--;
    }
}

/* Inserts an entry (newest first), evicting as needed. */
static inline int qeaf_h2_dyn_insert(qeaf_h2_client_t *client,
                                     const char *name, uint32_t name_len,
                                     const char *value, uint32_t value_len)
{
    uint32_t entry_size = name_len + value_len + 32u;
    uint32_t i;
    if(entry_size > client->dyn_max) {
        qeaf_h2_dyn_clear(client);
        return QEAF_H2_OK;
    }
    /* Make room at the front by shifting existing bytes right. */
    while(client->dyn_used + entry_size > client->dyn_max && client->dyn_count > 0) {
        uint32_t last = client->dyn_count - 1;
        client->dyn_used -= client->dyn_entries[last].name_len +
                            client->dyn_entries[last].value_len + 32u;
        client->dyn_count--;
    }
    if(client->dyn_count >= QEAF_H2_DYN_ENTRIES) {
        uint32_t last = client->dyn_count - 1;
        client->dyn_used -= client->dyn_entries[last].name_len +
                            client->dyn_entries[last].value_len + 32u;
        client->dyn_count--;
    }
    for(i = client->dyn_count; i > 0; i--) {
        client->dyn_entries[i].name_off = (uint16_t)(client->dyn_entries[i - 1].name_off + entry_size);
        client->dyn_entries[i].name_len = client->dyn_entries[i - 1].name_len;
        client->dyn_entries[i].value_off = (uint16_t)(client->dyn_entries[i - 1].value_off + entry_size);
        client->dyn_entries[i].value_len = client->dyn_entries[i - 1].value_len;
    }
    /* Shift the byte arena: [0..used) -> [entry_size..used+entry_size). */
    for(i = client->dyn_used; i > 0; i--)
        client->dyn_arena[i - 1 + entry_size] = client->dyn_arena[i - 1];
    for(i = 0; i < name_len; i++) client->dyn_arena[i] = (uint8_t)name[i];
    for(i = 0; i < value_len; i++) client->dyn_arena[name_len + i] = (uint8_t)value[i];
    client->dyn_entries[0].name_off = 0;
    client->dyn_entries[0].name_len = (uint16_t)name_len;
    client->dyn_entries[0].value_off = (uint16_t)name_len;
    client->dyn_entries[0].value_len = (uint16_t)value_len;
    client->dyn_count++;
    client->dyn_used += entry_size;
    return QEAF_H2_OK;
}

/* Name/value for an HPACK index: 1..61 static, 62+ dynamic. */
static inline int qh2_index(qeaf_h2_client_t *client, uint32_t index,
                            const char **name, uint32_t *name_len,
                            const char **value, uint32_t *value_len)
{
    if(index == 0) return 0;
    if(index <= QEAF_H2_STATIC_COUNT) {
        *name = qeaf_h2_static_table[index - 1].name;
        *name_len = (uint32_t)qeaf_http_strlen(*name);
        *value = qeaf_h2_static_table[index - 1].value;
        *value_len = (uint32_t)qeaf_http_strlen(*value);
        return 1;
    }
    return qeaf_h2_dyn_get(client, index - QEAF_H2_STATIC_COUNT - 1,
                           name, name_len, value, value_len);
}

/* --------------------------------------------------------- hpack decode */

/* Appends a decoded header to the client storage. */
static inline int qh2_store_header(qeaf_h2_client_t *client,
                                   const char *name, uint32_t name_len,
                                   const char *value, uint32_t value_len)
{
    uint32_t need = name_len + 1 + value_len + 1;
    char *store;
    uint32_t i;
    if(client->header_count >= QEAF_HTTP_MAX_HEADERS) return QEAF_H2_OK;
    if(client->header_store_len + need > QEAF_HTTP_HEADER_STORE) return QEAF_H2_ERR_OVERFLOW;
    store = client->header_store + client->header_store_len;
    for(i = 0; i < name_len; i++) store[i] = name[i];
    store[name_len] = '\0';
    for(i = 0; i < value_len; i++) store[name_len + 1 + i] = value[i];
    store[name_len + 1 + value_len] = '\0';
    client->headers[client->header_count].name = store;
    client->headers[client->header_count].value = store + name_len + 1;
    client->header_count++;
    client->header_store_len += need;
    if(name_len == 7 && name[0] == ':' && name[1] == 's' && name[2] == 't' &&
       name[3] == 'a' && name[4] == 't' && name[5] == 'u' && name[6] == 's') {
        uint32_t status = 0;
        for(i = 0; i < value_len; i++) {
            if(value[i] < '0' || value[i] > '9') break;
            status = status * 10u + (uint32_t)(value[i] - '0');
        }
        client->response.status = (uint16_t)status;
    }
    return QEAF_H2_OK;
}

/* Decodes a complete header block. */
static inline int qeaf_h2_hpack_decode(qeaf_h2_client_t *client,
                                        const uint8_t *block, uint32_t length)
{
    uint32_t pos = 0;
    char name[QEAF_H2_FIELD_MAX];
    char value[QEAF_H2_FIELD_MAX];
    uint32_t name_len = 0;
    uint32_t value_len = 0;
    while(pos < length) {
        uint8_t first = block[pos];
        if(first & 0x80u) { /* indexed */
            uint32_t index;
            int used = qh2_hpack_int(block + pos, length - pos, 0x7Fu, &index);
            const char *n;
            const char *v;
            uint32_t nl, vl;
            int rc;
            if(used < 0) return used;
            if(!qh2_index(client, index, &n, &nl, &v, &vl)) return QEAF_H2_ERR_HPACK;
            rc = qh2_store_header(client, n, nl, v, vl);
            if(rc != QEAF_H2_OK) return rc;
            pos += (uint32_t)used;
        } else if((first & 0xC0u) == 0x40u) { /* literal, incremental indexing */
            uint32_t index;
            int used = qh2_hpack_int(block + pos, length - pos, 0x3Fu, &index);
            int consumed;
            const char *n;
            uint32_t nl;
            if(used < 0) return used;
            pos += (uint32_t)used;
            if(index > 0) {
                const char *v;
                uint32_t vl;
                if(!qh2_index(client, index, &n, &nl, &v, &vl)) return QEAF_H2_ERR_HPACK;
                for(uint32_t i = 0; i < nl; i++) name[i] = n[i];
                name_len = nl;
            } else {
                consumed = qh2_hpack_string(client, block + pos, length - pos,
                                            name, sizeof(name), &name_len);
                if(consumed < 0) return consumed;
                pos += (uint32_t)consumed;
            }
            consumed = qh2_hpack_string(client, block + pos, length - pos,
                                        value, sizeof(value), &value_len);
            if(consumed < 0) return consumed;
            pos += (uint32_t)consumed;
            if(qh2_store_header(client, name, name_len, value, value_len) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
            if(qeaf_h2_dyn_insert(client, name, name_len, value, value_len) != QEAF_H2_OK)
                return QEAF_H2_ERR_HPACK;
        } else if((first & 0xE0u) == 0x20u) { /* dynamic table size update */
            uint32_t size;
            int used = qh2_hpack_int(block + pos, length - pos, 0x1Fu, &size);
            if(used < 0) return used;
            client->dyn_max = size > 4096u ? 4096u : size;
            qeaf_h2_dyn_evict(client);
            pos += (uint32_t)used;
        } else { /* literal without indexing / never indexed */
            uint32_t index;
            int used = qh2_hpack_int(block + pos, length - pos, 0x0Fu, &index);
            int consumed;
            const char *n;
            uint32_t nl;
            if(used < 0) return used;
            pos += (uint32_t)used;
            if(index > 0) {
                const char *v;
                uint32_t vl;
                if(!qh2_index(client, index, &n, &nl, &v, &vl)) return QEAF_H2_ERR_HPACK;
                for(uint32_t i = 0; i < nl; i++) name[i] = n[i];
                name_len = nl;
            } else {
                consumed = qh2_hpack_string(client, block + pos, length - pos,
                                            name, sizeof(name), &name_len);
                if(consumed < 0) return consumed;
                pos += (uint32_t)consumed;
            }
            consumed = qh2_hpack_string(client, block + pos, length - pos,
                                        value, sizeof(value), &value_len);
            if(consumed < 0) return consumed;
            pos += (uint32_t)consumed;
            if(qh2_store_header(client, name, name_len, value, value_len) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
        }
    }
    return QEAF_H2_OK;
}

/* ----------------------------------------------------------- hpack encode */

static inline int qh2_emit(qeaf_h2_client_t *client, const uint8_t *data, uint32_t length)
{
    uint32_t i;
    if(client->hpack_tx_len + length > QEAF_H2_HPACK_TX) return QEAF_H2_ERR_OVERFLOW;
    for(i = 0; i < length; i++) client->hpack_tx[client->hpack_tx_len + i] = data[i];
    client->hpack_tx_len += length;
    return QEAF_H2_OK;
}

static inline int qh2_emit_int(qeaf_h2_client_t *client, uint32_t prefix_bits,
                                uint8_t pattern, uint32_t value)
{
    uint8_t buffer[8];
    uint32_t mask = (1u << prefix_bits) - 1u;
    uint32_t length = 0;
    if(value < mask) {
        buffer[length++] = (uint8_t)(pattern | value);
    } else {
        uint32_t rest = value - mask;
        buffer[length++] = (uint8_t)(pattern | mask);
        while(rest >= 128) {
            buffer[length++] = (uint8_t)((rest & 0x7F) | 0x80);
            rest >>= 7;
        }
        buffer[length++] = (uint8_t)rest;
    }
    return qh2_emit(client, buffer, length);
}

/* Literal without indexing, indexed name when possible. */
static inline int qh2_emit_field(qeaf_h2_client_t *client,
                                  const char *name, uint32_t name_len,
                                  const char *value, uint32_t value_len)
{
    uint32_t index = 0;
    uint32_t i;
    int rc;
    for(i = 0; i < QEAF_H2_STATIC_COUNT; i++) {
        const char *n = qeaf_h2_static_table[i].name;
        uint32_t nl = (uint32_t)qeaf_http_strlen(n);
        if(nl == name_len && qeaf_http_name_eq(n, name, name_len)) {
            index = i + 1;
            break;
        }
    }
    rc = qh2_emit_int(client, 4, 0x00, index);
    if(rc != QEAF_H2_OK) return rc;
    if(index == 0) {
        rc = qh2_emit_int(client, 7, 0x00, name_len);
        if(rc == QEAF_H2_OK) rc = qh2_emit(client, (const uint8_t *)name, name_len);
        if(rc != QEAF_H2_OK) return rc;
    }
    rc = qh2_emit_int(client, 7, 0x00, value_len);
    if(rc == QEAF_H2_OK) rc = qh2_emit(client, (const uint8_t *)value, value_len);
    return rc;
}

/* --------------------------------------------------------------- framing */

static inline int qh2_frame(qeaf_h2_client_t *client, uint8_t type, uint8_t flags,
                             uint32_t stream, const uint8_t *payload, uint32_t length)
{
    uint8_t header[9];
    uint32_t i;
    if(client->tx_len + 9 + length > QEAF_H2_TX_BUFFER) return QEAF_H2_ERR_OVERFLOW;
    header[0] = (uint8_t)(length >> 16);
    header[1] = (uint8_t)(length >> 8);
    header[2] = (uint8_t)length;
    header[3] = type;
    header[4] = flags;
    header[5] = (uint8_t)((stream >> 24) & 0x7F);
    header[6] = (uint8_t)(stream >> 16);
    header[7] = (uint8_t)(stream >> 8);
    header[8] = (uint8_t)stream;
    for(i = 0; i < 9; i++) client->tx[client->tx_len + i] = header[i];
    client->tx_len += 9;
    for(i = 0; i < length; i++) client->tx[client->tx_len + i] = payload[i];
    client->tx_len += length;
    return QEAF_H2_OK;
}

static inline int qh2_queue_settings(qeaf_h2_client_t *client)
{
    uint8_t payload[18];
    /* ENABLE_PUSH = 0, INITIAL_WINDOW_SIZE = QEAF_H2_RECV_WINDOW */
    payload[0] = 0;
    payload[1] = QEAF_H2_SETTINGS_ENABLE_PUSH;
    qh2_put32(payload + 2, 0);
    payload[6] = 0;
    payload[7] = QEAF_H2_SETTINGS_INITIAL_WINDOW_SIZE;
    qh2_put32(payload + 8, QEAF_H2_RECV_WINDOW);
    payload[12] = 0;
    payload[13] = QEAF_H2_SETTINGS_MAX_FRAME_SIZE;
    qh2_put32(payload + 14, QEAF_H2_RX_BUFFER < QEAF_H2_DEFAULT_FRAME
                                    ? QEAF_H2_DEFAULT_FRAME : QEAF_H2_RX_BUFFER);
    return qh2_frame(client, QEAF_H2_SETTINGS, 0, 0, payload, 18);
}

static inline int qh2_queue_headers(qeaf_h2_client_t *client, int end_stream)
{
    uint32_t max_frame = client->peer_max_frame;
    uint32_t off = 0;
    uint8_t flags = QEAF_H2_FLAG_END_STREAM * (end_stream ? 1 : 0);
    if(max_frame < 1024) max_frame = 1024;
    if(client->hpack_tx_len == 0) return QEAF_H2_OK;
    while(off < client->hpack_tx_len) {
        uint32_t take = client->hpack_tx_len - off;
        uint8_t type = off == 0 ? QEAF_H2_HEADERS : QEAF_H2_CONTINUATION;
        if(take > max_frame) take = max_frame;
        if(off + take >= client->hpack_tx_len) flags |= QEAF_H2_FLAG_END_HEADERS;
        if(qh2_frame(client, type, off == 0 ? flags : (uint8_t)(flags & QEAF_H2_FLAG_END_HEADERS),
                     client->stream_id, client->hpack_tx + off, take) != QEAF_H2_OK)
            return QEAF_H2_ERR_OVERFLOW;
        flags &= (uint8_t)~QEAF_H2_FLAG_END_STREAM;
        off += take;
    }
    return QEAF_H2_OK;
}

/* Queues as much DATA as the windows and frame size allow. */
static inline int qh2_queue_data(qeaf_h2_client_t *client)
{
    while(client->req_body_sent < client->req_body_len) {
        uint32_t left = client->req_body_len - client->req_body_sent;
        int32_t window = client->conn_window < client->stream_window
                             ? client->conn_window : client->stream_window;
        uint32_t take;
        int end;
        if(window <= 0) return QEAF_H2_OK;
        take = left;
        if(take > (uint32_t)window) take = (uint32_t)window;
        if(take > client->peer_max_frame) take = client->peer_max_frame;
        end = client->req_body_sent + take >= client->req_body_len;
        if(qh2_frame(client, QEAF_H2_DATA, end ? QEAF_H2_FLAG_END_STREAM : 0,
                     client->stream_id, client->req_body + client->req_body_sent,
                     take) != QEAF_H2_OK)
            return QEAF_H2_ERR_OVERFLOW;
        client->conn_window -= (int32_t)take;
        client->stream_window -= (int32_t)take;
        client->req_body_sent += take;
        if(end) client->end_stream_sent = 1;
    }
    return QEAF_H2_OK;
}

/* ---------------------------------------------------------------- client */

static inline void qeaf_h2_reset(qeaf_h2_client_t *client)
{
    uint32_t i;
    client->socket = -1;
    client->state = QEAF_H2_IDLE;
    client->error = QEAF_H2_OK;
    client->tx_len = 0;
    client->tx_sent = 0;
    client->rx_len = 0;
    client->frame_have = 0;
    client->frame_need = 0;
    client->preface_sent = 0;
    client->got_settings = 0;
    client->settings_acked = 0;
    client->peer_max_frame = QEAF_H2_DEFAULT_FRAME;
    client->conn_window = QEAF_H2_DEFAULT_WINDOW;
    client->stream_window = QEAF_H2_DEFAULT_WINDOW;
    client->stream_id = 1;
    client->req_body = NULL;
    client->req_body_len = 0;
    client->req_body_sent = 0;
    client->request_queued = 0;
    client->end_stream_sent = 0;
    client->hpack_rx_len = 0;
    client->hpack_pending = 0;
    client->dyn_used = 0;
    client->dyn_max = 4096;
    client->dyn_count = 0;
    client->trie_nodes = 0;
    client->header_store_len = 0;
    client->header_count = 0;
    client->body_out = NULL;
    client->body_cap = 0;
    client->body_len = 0;
    client->response.status = 0;
    client->response.complete = 0;
    client->response.body_len = 0;
    client->response.header_count = 0;
    client->response.error_code = 0;
    for(i = 0; i < QEAF_HTTP_MAX_HEADERS; i++) {
        client->headers[i].name = NULL;
        client->headers[i].value = NULL;
    }
}

static inline void qeaf_h2_fail(qeaf_h2_client_t *client, int32_t error)
{
    if(client->state != QEAF_H2_FAILED) {
        client->error = error;
        client->state = QEAF_H2_FAILED;
        if(client->socket >= 0 && client->io != NULL && client->io->close != NULL)
            client->io->close(client->io->user, client->socket);
        client->socket = -1;
    }
}

static inline void qeaf_h2_finish(qeaf_h2_client_t *client)
{
    client->response.complete = 1;
    client->response.body_len = client->body_len;
    client->response.header_count = client->header_count;
    client->state = QEAF_H2_DONE;
    if(client->socket >= 0 && client->io != NULL && client->io->close != NULL)
        client->io->close(client->io->user, client->socket);
    client->socket = -1;
}

static inline const char *qeaf_h2_header_name(const qeaf_h2_client_t *client, uint32_t index)
{
    return index < client->header_count ? client->headers[index].name : NULL;
}

static inline const char *qeaf_h2_header_value(const qeaf_h2_client_t *client, uint32_t index)
{
    return index < client->header_count ? client->headers[index].value : NULL;
}

static inline const char *qeaf_h2_header(const qeaf_h2_client_t *client, const char *name)
{
    uint32_t i;
    for(i = 0; i < client->header_count; i++) {
        if(qeaf_http_name_eq(name, client->headers[i].name,
                             (uint32_t)qeaf_http_strlen(client->headers[i].name)))
            return client->headers[i].value;
    }
    return NULL;
}

/* Starts a request: connects, queues preface, SETTINGS, WINDOW_UPDATE and the
 * HEADERS block. `body_out` receives the response body. */
static inline int qeaf_h2_begin(qeaf_h2_client_t *client,
                                 const qeaf_http_io_t *io,
                                 const qeaf_h2_request_t *request,
                                 uint8_t *body_out, uint32_t body_capacity)
{
    int socket;
    char authority[QEAF_HTTP_MAX_URL];
    uint32_t authority_len = 0;
    uint32_t i;
    const char *method;
    const char *path;
    uint8_t window_update[4];
    int rc;
    if(client == NULL || io == NULL || request == NULL || request->host == NULL ||
       io->open == NULL || io->state == NULL || io->send == NULL ||
       io->recv == NULL || io->close == NULL)
        return QEAF_H2_ERR_ARG;
    qeaf_h2_reset(client);
    client->io = io;
    client->body_out = body_out;
    client->body_cap = body_capacity;
    if(qeaf_h2_trie_build(client) != QEAF_H2_OK) return QEAF_H2_ERR_HPACK;
    client->req_body = request->body;
    client->req_body_len = request->body != NULL ? request->body_len : 0;

    method = qeaf_http_method_name(request->method);
    path = request->path != NULL ? request->path : "/";
    for(i = 0; request->host[i] != '\0' && authority_len + 1 < sizeof(authority); i++)
        authority[authority_len++] = request->host[i];
    if(request->port != 0 && request->port != 80 && authority_len + 8 < sizeof(authority)) {
        char digits[8];
        int count = 0;
        uint32_t value = request->port;
        while(value > 0) {
            digits[count++] = (char)('0' + value % 10u);
            value /= 10u;
        }
        authority[authority_len++] = ':';
        while(count > 0) authority[authority_len++] = digits[--count];
    }
    authority[authority_len] = '\0';

    /* HPACK request block. */
    client->hpack_tx_len = 0;
    rc = qh2_emit_field(client, ":method", 7, method,
                         (uint32_t)qeaf_http_strlen(method));
    if(rc == QEAF_H2_OK) rc = qh2_emit_field(client, ":scheme", 7, "http", 4);
    if(rc == QEAF_H2_OK) rc = qh2_emit_field(client, ":authority", 10, authority, authority_len);
    if(rc == QEAF_H2_OK) rc = qh2_emit_field(client, ":path", 5, path,
                                             (uint32_t)qeaf_http_strlen(path));
    for(i = 0; rc == QEAF_H2_OK && i < request->header_count; i++) {
        const char *name = request->headers[i].name;
        const char *value = request->headers[i].value;
        if(qh2_memeq(name, "host") || qh2_memeq(name, "connection") ||
           qh2_memeq(name, "keep-alive") || qh2_memeq(name, "transfer-encoding") ||
           qh2_memeq(name, "upgrade"))
            continue;
        rc = qh2_emit_field(client, name, (uint32_t)qeaf_http_strlen(name),
                             value, (uint32_t)qeaf_http_strlen(value));
    }
    if(rc == QEAF_H2_OK && client->req_body_len > 0) {
        char digits[12];
        int count = 0;
        uint32_t value = client->req_body_len;
        while(value > 0) {
            digits[count++] = (char)('0' + value % 10u);
            value /= 10u;
        }
        for(i = 0; i < (uint32_t)count / 2; i++) {
            char tmp = digits[i];
            digits[i] = digits[count - 1 - i];
            digits[count - 1 - i] = tmp;
        }
        rc = qh2_emit_field(client, "content-length", 14, digits, (uint32_t)count);
    }
    if(rc != QEAF_H2_OK) return rc;

    socket = io->open(io->user, request->host, request->port != 0 ? request->port : 80);
    if(socket < 0) return QEAF_H2_ERR_IO;
    client->socket = socket;
    client->state = QEAF_H2_CONNECTING;

    /* Connection preface, then SETTINGS and the initial WINDOW_UPDATE. */
    {
        static const char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
        for(i = 0; i < sizeof(preface) - 1; i++)
            client->tx[client->tx_len++] = (uint8_t)preface[i];
        client->preface_sent = 1;
    }
    if(qh2_frame(client, QEAF_H2_SETTINGS, 0, 0, NULL, 0) != QEAF_H2_OK) return QEAF_H2_ERR_OVERFLOW;
    if(qh2_queue_settings(client) != QEAF_H2_OK) return QEAF_H2_ERR_OVERFLOW;
    if(QEAF_H2_RECV_WINDOW > QEAF_H2_DEFAULT_WINDOW) {
        qh2_put32(window_update, QEAF_H2_RECV_WINDOW - QEAF_H2_DEFAULT_WINDOW);
        if(qh2_frame(client, QEAF_H2_WINDOW_UPDATE, 0, 0, window_update, 4) != QEAF_H2_OK)
            return QEAF_H2_ERR_OVERFLOW;
    }
    if(qh2_queue_headers(client, client->req_body_len == 0) != QEAF_H2_OK)
        return QEAF_H2_ERR_OVERFLOW;
    client->request_queued = 1;
    if(client->req_body_len == 0) client->end_stream_sent = 1;
    return QEAF_H2_OK;
}

/* Handles one complete frame sitting at rx[0..]. */
static inline int qh2_dispatch(qeaf_h2_client_t *client, const uint8_t *payload, uint32_t length)
{
    uint8_t type = client->frame_type;
    uint8_t flags = client->frame_flags;
    uint32_t stream = client->frame_stream;
    if(type == QEAF_H2_SETTINGS) {
        if((flags & QEAF_H2_FLAG_ACK) == 0) {
            uint32_t p = 0;
            while(p + 6 <= length) {
                uint16_t id = qh2_be16(payload + p);
                uint32_t value = qh2_be32(payload + p + 2);
                if(id == QEAF_H2_SETTINGS_MAX_FRAME_SIZE &&
                   value >= 16384 && value <= 16777215) {
                    client->peer_max_frame = value;
                } else if(id == QEAF_H2_SETTINGS_INITIAL_WINDOW_SIZE) {
                    int32_t delta = (int32_t)value - QEAF_H2_DEFAULT_WINDOW;
                    int32_t window = client->stream_window + delta;
                    if(window > QEAF_H2_MAX_WINDOW) window = QEAF_H2_MAX_WINDOW;
                    client->stream_window = window;
                } else if(id == QEAF_H2_SETTINGS_HEADER_TABLE_SIZE) {
                    /* Our decoder's table limit is fixed at 4096; a smaller
                     * peer limit is fine (we simply may keep more). */
                }
                p += 6;
            }
            client->got_settings = 1;
            if(qh2_frame(client, QEAF_H2_SETTINGS, QEAF_H2_FLAG_ACK, 0, NULL, 0) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
        } else {
            client->settings_acked = 1;
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_PING) {
        if((flags & QEAF_H2_FLAG_ACK) == 0 && length >= 8) {
            if(qh2_frame(client, QEAF_H2_PING, QEAF_H2_FLAG_ACK, 0, payload, 8) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_WINDOW_UPDATE) {
        if(length < 4) return QEAF_H2_ERR_PROTOCOL;
        {
            uint32_t delta = qh2_be32(payload) & 0x7FFFFFFFu;
            if(stream == 0) {
                client->conn_window += (int32_t)delta;
                if(client->conn_window > QEAF_H2_MAX_WINDOW) client->conn_window = QEAF_H2_MAX_WINDOW;
            } else if(stream == client->stream_id) {
                client->stream_window += (int32_t)delta;
                if(client->stream_window > QEAF_H2_MAX_WINDOW) client->stream_window = QEAF_H2_MAX_WINDOW;
            }
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_HEADERS || type == QEAF_H2_CONTINUATION) {
        uint32_t off = 0;
        if(stream != client->stream_id) return QEAF_H2_OK;
        if(type == QEAF_H2_HEADERS) {
            if(flags & QEAF_H2_FLAG_END_STREAM) client->response.complete = 1;
            if(flags & QEAF_H2_FLAG_PADDED) {
                uint32_t pad = payload[0];
                off = 1;
                if(pad + off > length) return QEAF_H2_ERR_PROTOCOL;
                length -= pad;
            }
            if(flags & QEAF_H2_FLAG_PRIORITY) off += 5;
            client->hpack_rx_len = 0;
            client->hpack_pending = 1;
        }
        if(client->hpack_rx_len + (length - off) > QEAF_H2_HPACK_RX)
            return QEAF_H2_ERR_OVERFLOW;
        for(uint32_t i = off; i < length; i++)
            client->hpack_rx[client->hpack_rx_len++] = payload[i];
        if(flags & QEAF_H2_FLAG_END_HEADERS) {
            int rc = qeaf_h2_hpack_decode(client, client->hpack_rx, client->hpack_rx_len);
            client->hpack_pending = 0;
            client->hpack_rx_len = 0;
            if(rc != QEAF_H2_OK) return rc;
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_DATA) {
        uint32_t off = 0;
        uint32_t len = length;
        if(stream != client->stream_id) return QEAF_H2_OK;
        if(flags & QEAF_H2_FLAG_PADDED) {
            uint32_t pad = payload[0];
            off = 1;
            if(pad + off > len) return QEAF_H2_ERR_PROTOCOL;
            len -= pad;
        }
        if(len > 0) {
            if(client->body_out != NULL) {
                if(client->body_len + len > client->body_cap) return QEAF_H2_ERR_OVERFLOW;
                for(uint32_t i = 0; i < len; i++)
                    client->body_out[client->body_len + i] = payload[off + i];
            }
            client->body_len += len;
        }
        /* Credit the received bytes back to both windows. */
        if(length > 0) {
            uint8_t update[4];
            qh2_put32(update, length);
            if(qh2_frame(client, QEAF_H2_WINDOW_UPDATE, 0, 0, update, 4) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
            if(qh2_frame(client, QEAF_H2_WINDOW_UPDATE, 0, client->stream_id, update, 4) != QEAF_H2_OK)
                return QEAF_H2_ERR_OVERFLOW;
        }
        if(flags & QEAF_H2_FLAG_END_STREAM) client->response.complete = 1;
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_RST_STREAM) {
        if(stream == client->stream_id) {
            client->response.error_code = length >= 4 ? qh2_be32(payload) : QEAF_H2_INTERNAL_ERROR;
            client->state = QEAF_H2_FAILED;
            client->error = QEAF_H2_ERR_STREAM;
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_GOAWAY) {
        if(length >= 8) client->response.error_code = qh2_be32(payload + 4);
        if(client->state != QEAF_H2_FAILED) {
            client->error = QEAF_H2_ERR_STREAM;
            client->state = QEAF_H2_FAILED;
        }
        return QEAF_H2_OK;
    }
    if(type == QEAF_H2_PUSH_PROMISE) {
        return QEAF_H2_ERR_PROTOCOL; /* push was disabled in our SETTINGS */
    }
    return QEAF_H2_OK; /* PRIORITY and unknown types are ignored */
}

/* Consumes complete frames from rx. */
static inline int qh2_parse(qeaf_h2_client_t *client)
{
    while(1) {
        if(client->frame_have < 9) {
            uint32_t take = 9 - client->frame_have;
            uint32_t i;
            if(take > client->rx_len) take = client->rx_len;
            for(i = 0; i < take; i++)
                client->frame_header[client->frame_have + i] = client->rx[i];
            for(i = take; i < client->rx_len; i++) client->rx[i - take] = client->rx[i];
            client->rx_len -= take;
            client->frame_have += take;
            if(client->frame_have < 9) return QEAF_H2_OK;
            client->frame_need = qh2_be24(client->frame_header);
            client->frame_type = client->frame_header[3];
            client->frame_flags = client->frame_header[4];
            client->frame_stream = qh2_be32(client->frame_header + 5) & 0x7FFFFFFFu;
            if(client->frame_need > QEAF_H2_RX_BUFFER) return QEAF_H2_ERR_OVERFLOW;
        }
        if(client->rx_len < client->frame_need) return QEAF_H2_OK;
        {
            int rc = qh2_dispatch(client, client->rx, client->frame_need);
            if(rc != QEAF_H2_OK) return rc;
        }
        {
            uint32_t i;
            for(i = client->frame_need; i < client->rx_len; i++)
                client->rx[i - client->frame_need] = client->rx[i];
            client->rx_len -= client->frame_need;
            client->frame_have = 0;
            client->frame_need = 0;
        }
        if(client->response.complete && client->hpack_pending == 0) {
            qeaf_h2_finish(client);
            return QEAF_H2_OK;
        }
        if(client->state == QEAF_H2_FAILED) return client->error;
    }
}

/* Drives the connection: 0 while working, 1 when complete, negative on error. */
static inline int qeaf_h2_poll(qeaf_h2_client_t *client)
{
    if(client == NULL) return QEAF_H2_ERR_ARG;
    if(client->state == QEAF_H2_DONE) return 1;
    if(client->state == QEAF_H2_FAILED) return client->error;
    if(client->state == QEAF_H2_IDLE) return QEAF_H2_ERR_STATE;

    if(client->state == QEAF_H2_CONNECTING) {
        int status = client->io->state(client->io->user, client->socket);
        if(status == 0) return 0;
        if(status < 0) {
            qeaf_h2_fail(client, QEAF_H2_ERR_IO);
            return client->error;
        }
        client->state = QEAF_H2_WORKING;
    }

    /* Queue body data whenever a window opens. */
    if(client->state == QEAF_H2_WORKING && !client->end_stream_sent) {
        if(qh2_queue_data(client) != QEAF_H2_OK) {
            qeaf_h2_fail(client, QEAF_H2_ERR_OVERFLOW);
            return client->error;
        }
    }

    /* Flush tx. */
    while(client->tx_sent < client->tx_len) {
        int sent = client->io->send(client->io->user, client->socket,
                                    client->tx + client->tx_sent,
                                    client->tx_len - client->tx_sent);
        if(sent <= 0) break;
        client->tx_sent += (uint32_t)sent;
    }
    if(client->tx_sent == client->tx_len) {
        client->tx_sent = 0;
        client->tx_len = 0;
    } else {
        return 0; /* partial write: wait for the socket */
    }

    /* Read and dispatch. */
    if(qh2_parse(client) != QEAF_H2_OK) {
        if(client->state == QEAF_H2_FAILED)
            return client->error;
        qeaf_h2_fail(client, QEAF_H2_ERR_PROTOCOL);
        return client->error;
    }
    if(client->state == QEAF_H2_DONE) return 1;
    while(client->state == QEAF_H2_WORKING) {
        int got;
        if(client->rx_len >= QEAF_H2_RX_BUFFER) {
            qeaf_h2_fail(client, QEAF_H2_ERR_OVERFLOW);
            return client->error;
        }
        got = client->io->recv(client->io->user, client->socket,
                               client->rx + client->rx_len,
                               QEAF_H2_RX_BUFFER - client->rx_len);
        if(got == 0) return 0;
        if(got < 0) {
            qeaf_h2_fail(client, QEAF_H2_ERR_IO);
            return client->error;
        }
        client->rx_len += (uint32_t)got;
        if(qh2_parse(client) != QEAF_H2_OK) {
            if(client->state == QEAF_H2_FAILED)
                return client->error;
            qeaf_h2_fail(client, QEAF_H2_ERR_PROTOCOL);
            return client->error;
        }
        if(client->state == QEAF_H2_DONE) return 1;
    }
    return 0;
}

static inline void qeaf_h2_close(qeaf_h2_client_t *client)
{
    if(client == NULL) return;
    if(client->socket >= 0 && client->io != NULL && client->io->close != NULL)
        client->io->close(client->io->user, client->socket);
    client->socket = -1;
    client->state = QEAF_H2_IDLE;
}

#endif /* VQEAF_QEAF_HTTP2_H */
