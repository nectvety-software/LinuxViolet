/* REST resource helper (ABI v13): Retrofit-style calls on top of qeaf_web.h.
 *
 * A Retrofit interface method is declared with base URL + path + query and an
 * optional Bearer token; this header builds the URL and headers into bounded
 * stack buffers (no heap, no libc) and starts the host-brokered HTTP request.
 * The caller keeps polling with qeaf_web_poll() and reads the response with
 * qeaf_web_status()/qeaf_web_read(), exactly as with qeaf_web.h.
 *
 * Example:
 *     int h = qeaf_rest_start(api, QEAF_HTTP_SVC_GET,
 *                             "https://api.example.com", "/v1/items",
 *                             "page=2", token, NULL, 0);
 *     if(h > 0) { while(qeaf_web_poll(api, h) == 0) { } ... }
 */
#ifndef VQEAF_QEAF_REST_H
#define VQEAF_QEAF_REST_H

#include "qeaf_web.h"

#define QEAF_REST_URL_MAX 768u

static inline size_t qeaf_rest_len(const char *text)
{
    size_t n = 0;
    if(text == NULL) return 0;
    while(text[n] != '\0') n++;
    return n;
}

/* Appends `text` to `buf[*used..cap)`; returns 0 or -1 on overflow. */
static inline int qeaf_rest_add(char *buf, size_t cap, size_t *used,
                                const char *text)
{
    size_t n = qeaf_rest_len(text);
    if(*used + n >= cap) return -1;
    for(size_t i = 0; i < n; i++) buf[*used + i] = text[i];
    *used += n;
    buf[*used] = '\0';
    return 0;
}

/* Starts a REST call. `base_url` has no trailing '/', `path` starts with '/',
 * `query` is the raw query string without '?' (may be NULL), `bearer` is the
 * token without the "Bearer " prefix (may be NULL). Returns the request
 * handle or a negative error; missing arguments give QEAF_HTTP_SVC_ERR_ARG. */
static inline int qeaf_rest_start(const qeaf_app_api_v6 *api, int method,
                                  const char *base_url, const char *path,
                                  const char *query, const char *bearer,
                                  const void *body, size_t body_len)
{
    char url[QEAF_REST_URL_MAX];
    char headers[384];
    size_t u = 0, h = 0;
    if(api == NULL || base_url == NULL || path == NULL)
        return QEAF_HTTP_SVC_ERR_ARG;
    url[0] = '\0';
    headers[0] = '\0';
    if(qeaf_rest_add(url, sizeof(url), &u, base_url) != 0) return QEAF_HTTP_SVC_ERR_ARG;
    if(qeaf_rest_add(url, sizeof(url), &u, path) != 0) return QEAF_HTTP_SVC_ERR_ARG;
    if(query != NULL && query[0] != '\0') {
        if(qeaf_rest_add(url, sizeof(url), &u, "?") != 0) return QEAF_HTTP_SVC_ERR_ARG;
        if(qeaf_rest_add(url, sizeof(url), &u, query) != 0) return QEAF_HTTP_SVC_ERR_ARG;
    }
    if(qeaf_rest_add(headers, sizeof(headers), &h, "Accept: application/json\r\n") != 0)
        return QEAF_HTTP_SVC_ERR_ARG;
    if(body != NULL && body_len > 0 &&
       qeaf_rest_add(headers, sizeof(headers), &h, "Content-Type: application/json\r\n") != 0)
        return QEAF_HTTP_SVC_ERR_ARG;
    if(bearer != NULL && bearer[0] != '\0') {
        if(qeaf_rest_add(headers, sizeof(headers), &h, "Authorization: Bearer ") != 0 ||
           qeaf_rest_add(headers, sizeof(headers), &h, bearer) != 0 ||
           qeaf_rest_add(headers, sizeof(headers), &h, "\r\n") != 0)
            return QEAF_HTTP_SVC_ERR_ARG;
    }
    return qeaf_web_start(api, method, url, headers, body, body_len);
}

/* True when the status code is 2xx. */
static inline int qeaf_rest_ok(int status)
{
    return status >= 200 && status <= 299;
}

/* True when the status code is 4xx. */
static inline int qeaf_rest_client_error(int status)
{
    return status >= 400 && status <= 499;
}

#endif /* VQEAF_QEAF_REST_H */
