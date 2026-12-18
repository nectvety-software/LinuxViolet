/* HTTP/1.1 client library for the QEAF native API.
 *
 * Header-only, freestanding: no libc, no allocator. The transport is abstracted
 * through qeaf_http_io_t, so the same code runs on the QEAF ABI v9 sockets
 * (qeaf_net_*) inside a .qen module and on POSIX/Winsock sockets in a host
 * test. See docs/HTTP.md for the qeaf_net adapter.
 *
 * Typical use:
 *
 *     qeaf_http_client_t client;
 *     qeaf_http_request_t request = {0};
 *     uint8_t body[4096];
 *     request.host = "192.168.42.2";
 *     request.port = 8000;
 *     request.path = "/apps/index.txt";
 *     request.method = QEAF_HTTP_GET;
 *     if(qeaf_http_begin(&client, &io, &request, body, sizeof(body)) != 0) ...
 *     while((status = qeaf_http_poll(&client)) == 0) { ... wait a tick ... }
 *     if(status > 0) { client.response.status, body, client.response.body_len }
 *     qeaf_http_close(&client);
 *
 * The client is a non-blocking state machine: qeaf_http_poll() does as much
 * I/O as the socket allows and returns 0 while work remains, 1 when the
 * response is complete and a negative QEAF_HTTP_ERR_* on failure.
 */
#ifndef VQEAF_QEAF_HTTP_H
#define VQEAF_QEAF_HTTP_H

#include "qeaf_api.h"

/* Tunables: redefine before including this header. */
#ifndef QEAF_HTTP_TX_BUFFER
#define QEAF_HTTP_TX_BUFFER 1024
#endif
#ifndef QEAF_HTTP_RX_BUFFER
#define QEAF_HTTP_RX_BUFFER 2048
#endif
#ifndef QEAF_HTTP_MAX_HEADERS
#define QEAF_HTTP_MAX_HEADERS 32
#endif
#ifndef QEAF_HTTP_HEADER_STORE
#define QEAF_HTTP_HEADER_STORE 2048
#endif
#ifndef QEAF_HTTP_MAX_URL
#define QEAF_HTTP_MAX_URL 512
#endif

#define QEAF_HTTP_OK 0
#define QEAF_HTTP_ERR_ARG (-1)
#define QEAF_HTTP_ERR_IO (-2)
#define QEAF_HTTP_ERR_PROTOCOL (-3)
#define QEAF_HTTP_ERR_OVERFLOW (-4)
#define QEAF_HTTP_ERR_STATE (-5)

#define QEAF_HTTP_LEN_UNKNOWN 0xFFFFFFFFu

typedef enum {
    QEAF_HTTP_GET = 0,
    QEAF_HTTP_POST,
    QEAF_HTTP_PUT,
    QEAF_HTTP_DELETE,
    QEAF_HTTP_HEAD,
    QEAF_HTTP_PATCH,
    QEAF_HTTP_OPTIONS
} qeaf_http_method_t;

/* ------------------------------------------------------------ transport */

/* Socket abstraction. Implementations return:
 *   open  - socket handle >= 0, or < 0 on failure
 *   state - 0 while connecting, 1 when connected, < 0 on error
 *   send  - bytes accepted (may be short), < 0 when nothing can be sent now
 *   recv  - bytes read, 0 when nothing is available now, < 0 when closed
 *   close - releases the socket
 * `user` is passed through untouched (for example the qeaf_app_api_v9 table).
 */
typedef struct {
    void *user;
    int (*open)(void *user, const char *host, uint16_t port);
    int (*state)(void *user, int socket);
    int (*send)(void *user, int socket, const void *data, uint32_t length);
    int (*recv)(void *user, int socket, void *data, uint32_t capacity);
    void (*close)(void *user, int socket);
} qeaf_http_io_t;

/* --------------------------------------------------------------- request */

typedef struct {
    const char *name;
    const char *value;
} qeaf_http_header_t;

typedef struct {
    const char *host;   /* Host header, required */
    uint16_t port;      /* 80 when 0 */
    const char *path;   /* "/index.html" when NULL */
    qeaf_http_method_t method;
    /* Extra raw header lines, each ending in CRLF, appended verbatim. */
    const char *extra_headers;
    const uint8_t *body;
    uint32_t body_len;
} qeaf_http_request_t;

typedef struct {
    uint16_t status;          /* 200 */
    uint8_t http_minor;       /* 1 for HTTP/1.1 */
    uint8_t chunked;
    uint8_t keep_alive;
    uint8_t complete;
    uint32_t content_length;  /* QEAF_HTTP_LEN_UNKNOWN when absent */
    uint32_t body_len;        /* bytes stored through body_out */
} qeaf_http_response_t;

typedef enum {
    QEAF_HTTP_IDLE = 0,
    QEAF_HTTP_CONNECTING,
    QEAF_HTTP_SENDING,
    QEAF_HTTP_RECEIVING,
    QEAF_HTTP_DONE,
    QEAF_HTTP_FAILED
} qeaf_http_state_t;

typedef struct {
    const qeaf_http_io_t *io;
    int socket;
    uint8_t state;
    int32_t error;
    uint8_t headers_done;
    uint8_t body_mode;   /* 0 none, 1 content-length, 2 chunked, 3 until close */
    uint8_t chunk_state; /* 0 size line, 1 chunk data, 2 chunk CRLF, 3 trailers */
    uint8_t head;        /* HEAD request: no response body */
    uint32_t chunk_left;

    char tx[QEAF_HTTP_TX_BUFFER];
    uint32_t tx_len;
    uint32_t tx_sent;
    const uint8_t *req_body;
    uint32_t req_body_len;
    uint32_t req_body_sent;

    char rx[QEAF_HTTP_RX_BUFFER];
    uint32_t rx_len;

    uint8_t *body_out;
    uint32_t body_cap;
    uint32_t body_len;

    qeaf_http_header_t headers[QEAF_HTTP_MAX_HEADERS];
    char header_store[QEAF_HTTP_HEADER_STORE];
    uint32_t header_store_len;
    uint32_t header_count;

    qeaf_http_response_t response;
} qeaf_http_client_t;

/* --------------------------------------------------------------- helpers */

static inline size_t qeaf_http_strlen(const char *text)
{
    size_t length = 0;
    if(text == NULL) return 0;
    while(text[length] != '\0') length++;
    return length;
}

static inline void qeaf_http_copy(char *dst, const char *src, size_t length)
{
    size_t i;
    for(i = 0; i < length; i++) dst[i] = src[i];
}

static inline int qeaf_http_char_eq(char a, char b)
{
    if(a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if(b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    return a == b;
}

/* Case-insensitive compare of `name` against a non-terminated range. */
static inline int qeaf_http_name_eq(const char *name, const char *text, size_t length)
{
    size_t i = 0;
    for(; i < length; i++) {
        if(name[i] == '\0' || !qeaf_http_char_eq(name[i], text[i])) return 0;
    }
    return name[i] == '\0';
}

static inline int qeaf_http_value_eq(const char *value, const char *text, size_t length)
{
    size_t i = 0;
    for(; i < length; i++) {
        if(value[i] == '\0' || !qeaf_http_char_eq(value[i], text[i])) return 0;
    }
    return value[i] == '\0';
}

static inline uint32_t qeaf_http_parse_uint(const char *text, size_t length)
{
    uint32_t value = 0;
    size_t i = 0;
    while(i < length && text[i] >= '0' && text[i] <= '9') {
        value = value * 10u + (uint32_t)(text[i] - '0');
        i++;
    }
    return value;
}

/* Appends `text` to a bounded buffer; returns 0 or QEAF_HTTP_ERR_OVERFLOW. */
static inline int qeaf_http_append(char *buffer, uint32_t capacity, uint32_t *length,
                                   const char *text, uint32_t count)
{
    uint32_t i;
    if(*length + count > capacity) return QEAF_HTTP_ERR_OVERFLOW;
    for(i = 0; i < count; i++) buffer[*length + i] = text[i];
    *length += count;
    return 0;
}

static inline const char *qeaf_http_method_name(qeaf_http_method_t method)
{
    switch(method) {
    case QEAF_HTTP_POST: return "POST";
    case QEAF_HTTP_PUT: return "PUT";
    case QEAF_HTTP_DELETE: return "DELETE";
    case QEAF_HTTP_HEAD: return "HEAD";
    case QEAF_HTTP_PATCH: return "PATCH";
    case QEAF_HTTP_OPTIONS: return "OPTIONS";
    case QEAF_HTTP_GET:
    default: return "GET";
    }
}

static inline void qeaf_http_uint_text(uint32_t value, char *out)
{
    char digits[10];
    int count = 0;
    if(value == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while(value > 0) {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    for(int i = 0; i < count; i++) out[i] = digits[count - 1 - i];
    out[count] = '\0';
}

/* ---------------------------------------------------------------- client */

/* Header by index (name/value pointers live inside the client). */
static inline const char *qeaf_http_header_name(const qeaf_http_client_t *client, uint32_t index)
{
    return index < client->header_count ? client->headers[index].name : NULL;
}

static inline const char *qeaf_http_header_value(const qeaf_http_client_t *client, uint32_t index)
{
    return index < client->header_count ? client->headers[index].value : NULL;
}

/* First header matching `name` (case-insensitive), or NULL. */
static inline const char *qeaf_http_header(const qeaf_http_client_t *client, const char *name)
{
    uint32_t i;
    for(i = 0; i < client->header_count; i++) {
        if(qeaf_http_name_eq(name, client->headers[i].name,
                             qeaf_http_strlen(client->headers[i].name)))
            return client->headers[i].value;
    }
    return NULL;
}

static inline void qeaf_http_reset(qeaf_http_client_t *client)
{
    uint32_t i;
    client->socket = -1;
    client->state = QEAF_HTTP_IDLE;
    client->error = QEAF_HTTP_OK;
    client->headers_done = 0;
    client->body_mode = 0;
    client->chunk_state = 0;
    client->head = 0;
    client->chunk_left = 0;
    client->tx_len = 0;
    client->tx_sent = 0;
    client->req_body = NULL;
    client->req_body_len = 0;
    client->req_body_sent = 0;
    client->rx_len = 0;
    client->body_out = NULL;
    client->body_cap = 0;
    client->body_len = 0;
    client->header_store_len = 0;
    client->header_count = 0;
    client->response.status = 0;
    client->response.http_minor = 1;
    client->response.chunked = 0;
    client->response.keep_alive = 0;
    client->response.complete = 0;
    client->response.content_length = QEAF_HTTP_LEN_UNKNOWN;
    client->response.body_len = 0;
    for(i = 0; i < QEAF_HTTP_MAX_HEADERS; i++) {
        client->headers[i].name = NULL;
        client->headers[i].value = NULL;
    }
}

static inline void qeaf_http_fail(qeaf_http_client_t *client, int32_t error)
{
    if(client->state != QEAF_HTTP_FAILED) {
        client->error = error;
        client->state = QEAF_HTTP_FAILED;
        if(client->io != NULL && client->socket >= 0 && client->io->close != NULL)
            client->io->close(client->io->user, client->socket);
        client->socket = -1;
    }
}

static inline void qeaf_http_finish(qeaf_http_client_t *client)
{
    client->response.complete = 1;
    client->response.body_len = client->body_len;
    client->state = QEAF_HTTP_DONE;
    if(client->io != NULL && client->socket >= 0 && client->io->close != NULL)
        client->io->close(client->io->user, client->socket);
    client->socket = -1;
}

/* Appends a string literal without repeating its length by hand. */
#define QEAF_HTTP_APPEND_LIT(buffer, capacity, length, literal) \
    qeaf_http_append((buffer), (capacity), (length), (literal), \
                     (uint32_t)(sizeof(literal) - 1))

/* Builds the request head into client->tx. */
static inline int qeaf_http_build(qeaf_http_client_t *client,
                                  const qeaf_http_request_t *request)
{
    const char *path = request->path != NULL ? request->path : "/";
    const char *method = qeaf_http_method_name(request->method);
    uint32_t length = 0;
    char port[12];
    int rc;
    rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length, method,
                          (uint32_t)qeaf_http_strlen(method));
    if(rc == 0) rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length, " ");
    if(rc == 0) rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length, path,
                                     (uint32_t)qeaf_http_strlen(path));
    if(rc == 0) rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                          " HTTP/1.1\r\nHost: ");
    if(rc == 0) rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                     request->host,
                                     (uint32_t)qeaf_http_strlen(request->host));
    if(rc == 0 && request->port != 0 && request->port != 80) {
        qeaf_http_uint_text(request->port, port);
        rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length, ":");
        if(rc == 0) rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                         port, (uint32_t)qeaf_http_strlen(port));
    }
    if(rc == 0) rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                          "\r\nConnection: close\r\n");
    if(rc == 0 && request->extra_headers != NULL) {
        uint32_t extra = (uint32_t)qeaf_http_strlen(request->extra_headers);
        rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                              request->extra_headers, extra);
    }
    if(rc == 0 && request->body_len > 0) {
        qeaf_http_uint_text(request->body_len, port);
        rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                  "Content-Length: ");
        if(rc == 0) rc = qeaf_http_append(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                         port, (uint32_t)qeaf_http_strlen(port));
        if(rc == 0) rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                              "\r\n");
    }
    if(rc == 0) rc = QEAF_HTTP_APPEND_LIT(client->tx, QEAF_HTTP_TX_BUFFER, &length,
                                          "\r\n");
    if(rc != 0) return rc;
    client->tx_len = length;
    return 0;
}

/* Starts a request. `body_out`/`body_capacity` receive the response body
 * (pass NULL/0 to discard it). Returns QEAF_HTTP_OK or an error. */
static inline int qeaf_http_begin(qeaf_http_client_t *client,
                                  const qeaf_http_io_t *io,
                                  const qeaf_http_request_t *request,
                                  uint8_t *body_out, uint32_t body_capacity)
{
    int socket;
    int rc;
    if(client == NULL || io == NULL || request == NULL || request->host == NULL ||
       io->open == NULL || io->state == NULL || io->send == NULL ||
       io->recv == NULL || io->close == NULL)
        return QEAF_HTTP_ERR_ARG;
    qeaf_http_reset(client);
    client->io = io;
    client->body_out = body_out;
    client->body_cap = body_capacity;
    client->head = request->method == QEAF_HTTP_HEAD ? 1 : 0;
    rc = qeaf_http_build(client, request);
    if(rc != 0) return rc;
    client->req_body = request->body;
    client->req_body_len = request->body != NULL ? request->body_len : 0;
    socket = io->open(io->user, request->host,
                      request->port != 0 ? request->port : 80);
    if(socket < 0) return QEAF_HTTP_ERR_IO;
    client->socket = socket;
    client->state = QEAF_HTTP_CONNECTING;
    return QEAF_HTTP_OK;
}

/* Parses the status line and headers sitting at rx[0..rx_len].
 * Returns the number of bytes consumed, or 0 when more data is needed. */
static inline uint32_t qeaf_http_parse_headers(qeaf_http_client_t *client)
{
    uint32_t end = 0;
    uint32_t i;
    int found = 0;
    for(i = 0; i + 3 < client->rx_len; i++) {
        if(client->rx[i] == '\r' && client->rx[i + 1] == '\n' &&
           client->rx[i + 2] == '\r' && client->rx[i + 3] == '\n') {
            end = i;
            found = 1;
            break;
        }
        if(client->rx[i] == '\n' && client->rx[i + 1] == '\n') {
            end = i;
            found = 1;
            break;
        }
    }
    if(!found) return 0;

    /* Status line: HTTP/1.x NNN reason */
    {
        uint32_t line_end = 0;
        while(line_end < end && client->rx[line_end] != '\n') line_end++;
        if(line_end < 12 || client->rx[0] != 'H' || client->rx[1] != 'T' ||
           client->rx[2] != 'T' || client->rx[3] != 'P' || client->rx[4] != '/' ||
           client->rx[5] != '1' || client->rx[6] != '.') {
            client->error = QEAF_HTTP_ERR_PROTOCOL;
            client->state = QEAF_HTTP_FAILED;
            return end + 4;
        }
        client->response.http_minor = (uint8_t)(client->rx[7] - '0');
        {
            uint32_t p = 8;
            while(p < line_end && client->rx[p] == ' ') p++;
            client->response.status =
                (uint16_t)qeaf_http_parse_uint(&client->rx[p], line_end - p);
        }
    }

    /* Header lines up to `end`. */
    {
        uint32_t p = 0;
        while(p < end && client->rx[p] != '\n') p++;
        if(p < end) p++;
        while(p < end) {
            uint32_t line_start = p;
            uint32_t line_end = p;
            uint32_t colon;
            uint32_t name_end;
            uint32_t value_start;
            while(line_end < end && client->rx[line_end] != '\n') line_end++;
            /* strip trailing CR */
            {
                uint32_t stop = line_end;
                if(stop > line_start && client->rx[stop - 1] == '\r') stop--;
                colon = line_start;
                while(colon < stop && client->rx[colon] != ':') colon++;
                if(colon < stop) {
                    name_end = colon;
                    while(name_end > line_start &&
                          (client->rx[name_end - 1] == ' ' || client->rx[name_end - 1] == '\t'))
                        name_end--;
                    value_start = colon + 1;
                    while(value_start < stop &&
                          (client->rx[value_start] == ' ' || client->rx[value_start] == '\t'))
                        value_start++;
                    if(client->header_count < QEAF_HTTP_MAX_HEADERS) {
                        uint32_t name_len = name_end - line_start;
                        uint32_t value_len = stop - value_start;
                        uint32_t need = name_len + 1 + value_len + 1;
                        if(client->header_store_len + need <= QEAF_HTTP_HEADER_STORE) {
                            char *store = client->header_store + client->header_store_len;
                            qeaf_http_copy(store, &client->rx[line_start], name_len);
                            store[name_len] = '\0';
                            qeaf_http_copy(store + name_len + 1,
                                           &client->rx[value_start], value_len);
                            store[name_len + 1 + value_len] = '\0';
                            client->headers[client->header_count].name = store;
                            client->headers[client->header_count].value =
                                store + name_len + 1;
                            client->header_count++;
                            client->header_store_len += need;
                        }
                    }
                    /* Semantic headers. */
                    if(qeaf_http_name_eq("Content-Length", &client->rx[line_start],
                                          name_end - line_start)) {
                        client->response.content_length =
                            qeaf_http_parse_uint(&client->rx[value_start],
                                                 stop - value_start);
                    } else if(qeaf_http_name_eq("Transfer-Encoding",
                                                 &client->rx[line_start],
                                                 name_end - line_start)) {
                        if(qeaf_http_value_eq("chunked", &client->rx[value_start],
                                               stop - value_start)) {
                            client->response.chunked = 1;
                            client->response.content_length = QEAF_HTTP_LEN_UNKNOWN;
                        }
                    } else if(qeaf_http_name_eq("Connection", &client->rx[line_start],
                                                 name_end - line_start)) {
                        if(qeaf_http_value_eq("keep-alive", &client->rx[value_start],
                                               stop - value_start))
                            client->response.keep_alive = 1;
                    }
                }
            }
            p = line_end + 1;
        }
    }

    client->headers_done = 1;
    if(client->response.chunked) client->body_mode = 2;
    else if(client->response.content_length != QEAF_HTTP_LEN_UNKNOWN)
        client->body_mode = 1;
    else client->body_mode = 3;

    /* 1xx/204/304, HEAD and 0-length bodies carry no body. */
    {
        uint16_t status = client->response.status;
        if(client->head || (status >= 100 && status < 200) || status == 204 ||
           status == 304)
            client->body_mode = 0;
    }
    return end + (client->rx[0] == 'H' && end + 3 < client->rx_len &&
                  client->rx[end + 3] == '\n' && client->rx[end] == '\n' ? 2 : 4);
}

static inline int qeaf_http_store(qeaf_http_client_t *client,
                                   const char *data, uint32_t count)
{
    uint32_t i;
    if(client->body_out == NULL) return 0;
    if(client->body_len + count > client->body_cap) return QEAF_HTTP_ERR_OVERFLOW;
    for(i = 0; i < count; i++) client->body_out[client->body_len + i] = (uint8_t)data[i];
    client->body_len += count;
    return 0;
}

static inline int qeaf_http_consume(qeaf_http_client_t *client, uint32_t count)
{
    uint32_t i;
    if(count > client->rx_len) count = client->rx_len;
    for(i = count; i < client->rx_len; i++) client->rx[i - count] = client->rx[i];
    client->rx_len -= count;
    return 0;
}

/* Consumes buffered bytes: headers first, then the body. Returns 0 or an
 * QEAF_HTTP_ERR_*. Sets client->response.complete when the body is done. */
static inline int qeaf_http_parse(qeaf_http_client_t *client)
{
    while(1) {
        if(!client->headers_done) {
            uint32_t used = qeaf_http_parse_headers(client);
            if(used == 0) return 0;
            qeaf_http_consume(client, used);
            if(client->state == QEAF_HTTP_FAILED) return client->error;
            if(client->body_mode == 0) {
                qeaf_http_finish(client);
                return 0;
            }
            continue;
        }
        if(client->body_mode == 1) {
            uint32_t want = client->response.content_length;
            if(client->body_len >= want) {
                qeaf_http_finish(client);
                return 0;
            }
            if(client->rx_len == 0) return 0;
            {
                uint32_t take = want - client->body_len;
                if(take > client->rx_len) take = client->rx_len;
                if(qeaf_http_store(client, client->rx, take) != 0)
                    return QEAF_HTTP_ERR_OVERFLOW;
                qeaf_http_consume(client, take);
            }
            continue;
        }
        if(client->body_mode == 2) {
            if(client->chunk_state == 0) {
                /* chunk-size [extensions] CRLF */
                uint32_t p = 0;
                uint32_t size = 0;
                while(p < client->rx_len && client->rx[p] != '\n') p++;
                if(p == client->rx_len) return 0;
                {
                    uint32_t q = 0;
                    while(q < p && client->rx[q] != ' ' && client->rx[q] != ';') {
                        char c = client->rx[q];
                        uint32_t digit;
                        if(c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
                        else if(c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
                        else if(c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
                        else break;
                        size = size * 16u + digit;
                        q++;
                    }
                }
                qeaf_http_consume(client, p + 1);
                client->chunk_left = size;
                if(size == 0) {
                    client->chunk_state = 3;
                } else {
                    client->chunk_state = 1;
                }
                continue;
            }
            if(client->chunk_state == 1) {
                if(client->rx_len == 0) return 0;
                {
                    uint32_t take = client->chunk_left < client->rx_len
                                        ? client->chunk_left : client->rx_len;
                    if(qeaf_http_store(client, client->rx, take) != 0)
                        return QEAF_HTTP_ERR_OVERFLOW;
                    qeaf_http_consume(client, take);
                    client->chunk_left -= take;
                    if(client->chunk_left == 0) client->chunk_state = 2;
                }
                continue;
            }
            if(client->chunk_state == 2) {
                uint32_t p = 0;
                while(p < client->rx_len && client->rx[p] != '\n') p++;
                if(p == client->rx_len) return 0;
                qeaf_http_consume(client, p + 1);
                client->chunk_state = 0;
                continue;
            }
            /* trailers: consume until an empty line */
            {
                uint32_t p = 0;
                while(p + 1 < client->rx_len &&
                      !(client->rx[p] == '\r' && client->rx[p + 1] == '\n'))
                    p++;
                if(p + 1 >= client->rx_len) return 0;
                if(p == 0) {
                    qeaf_http_consume(client, 2);
                    qeaf_http_finish(client);
                    return 0;
                }
                qeaf_http_consume(client, p + 2);
                continue;
            }
        }
        /* until close */
        if(client->rx_len > 0) {
            uint32_t take = client->rx_len;
            if(qeaf_http_store(client, client->rx, take) != 0)
                return QEAF_HTTP_ERR_OVERFLOW;
            qeaf_http_consume(client, take);
        }
        return 0;
    }
}

/* Drives the request. Returns 0 while working, 1 when complete,
 * or a negative QEAF_HTTP_ERR_*. */
static inline int qeaf_http_poll(qeaf_http_client_t *client)
{
    if(client == NULL) return QEAF_HTTP_ERR_ARG;
    if(client->state == QEAF_HTTP_DONE) return 1;
    if(client->state == QEAF_HTTP_FAILED) return client->error;
    if(client->state == QEAF_HTTP_IDLE) return QEAF_HTTP_ERR_STATE;

    if(client->state == QEAF_HTTP_CONNECTING) {
        int status = client->io->state(client->io->user, client->socket);
        if(status == 0) return 0;
        if(status < 0) {
            qeaf_http_fail(client, QEAF_HTTP_ERR_IO);
            return client->error;
        }
        client->state = QEAF_HTTP_SENDING;
    }

    if(client->state == QEAF_HTTP_SENDING) {
        while(client->tx_sent < client->tx_len) {
            int sent = client->io->send(client->io->user, client->socket,
                                        client->tx + client->tx_sent,
                                        client->tx_len - client->tx_sent);
            if(sent <= 0) return 0;
            client->tx_sent += (uint32_t)sent;
        }
        while(client->req_body_sent < client->req_body_len) {
            int sent = client->io->send(client->io->user, client->socket,
                                        client->req_body + client->req_body_sent,
                                        client->req_body_len - client->req_body_sent);
            if(sent <= 0) return 0;
            client->req_body_sent += (uint32_t)sent;
        }
        client->state = QEAF_HTTP_RECEIVING;
    }

    /* Drain whatever is already buffered, then read more. */
    {
        int rc = qeaf_http_parse(client);
        if(rc != 0) {
            qeaf_http_fail(client, rc);
            return client->error;
        }
    }
    while(client->state == QEAF_HTTP_RECEIVING) {
        int got;
        if(client->rx_len >= QEAF_HTTP_RX_BUFFER) {
            qeaf_http_fail(client, QEAF_HTTP_ERR_OVERFLOW);
            return client->error;
        }
        got = client->io->recv(client->io->user, client->socket,
                               client->rx + client->rx_len,
                               QEAF_HTTP_RX_BUFFER - client->rx_len);
        if(got == 0) return 0;
        if(got < 0) {
            /* EOF: a close-delimited body ends here, anything else is an
             * incomplete response. */
            if(client->headers_done && client->body_mode == 3) {
                qeaf_http_finish(client);
                return 1;
            }
            qeaf_http_fail(client, QEAF_HTTP_ERR_IO);
            return client->error;
        }
        client->rx_len += (uint32_t)got;
        {
            int rc = qeaf_http_parse(client);
            if(rc != 0) {
                qeaf_http_fail(client, rc);
                return client->error;
            }
        }
    }
    return client->state == QEAF_HTTP_DONE ? 1 : 0;
}

static inline void qeaf_http_close(qeaf_http_client_t *client)
{
    if(client == NULL) return;
    if(client->socket >= 0 && client->io != NULL && client->io->close != NULL)
        client->io->close(client->io->user, client->socket);
    client->socket = -1;
    client->state = QEAF_HTTP_IDLE;
}

#endif /* VQEAF_QEAF_HTTP_H */
