/* Host-brokered HTTP/HTTPS client (ABI v13): OkHttp / HttpURLConnection
 * equivalent for QEAF native apps.
 *
 * The module stays freestanding: the host terminates TLS, follows redirects
 * and buffers the response. Calls are non-blocking: start a request, poll it
 * from on_tick(), then read status, headers and body. Every call requires
 * the `net.internet` permission and returns QEAF_HTTP_SVC_ERR_PERM (-2)
 * without it. On a v12-or-earlier host every wrapper returns
 * QEAF_HTTP_SVC_ERR_GENERIC (-1).
 *
 * Example:
 *     int h = qeaf_web_get(api, "https://api.example.com/v1/items",
 *                          "Accept: application/json\r\n");
 *     if(h > 0) {
 *         while(qeaf_web_poll(api, h) == 0) { ... wait a tick ... }
 *         int status = qeaf_web_status(api, h);
 *         int n = qeaf_web_read(api, h, buffer, sizeof(buffer));
 *         qeaf_web_close(api, h);
 *     }
 */
#ifndef VQEAF_QEAF_WEB_H
#define VQEAF_QEAF_WEB_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v13 *qeaf_web_v13(const qeaf_app_api_v6 *api)
{
    return qeaf_api_v13(api);
}

static inline int qeaf_web_start(const qeaf_app_api_v6 *api, int method,
                                 const char *url, const char *headers,
                                 const void *body, size_t body_len)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_start ? v13->http_start(method, url, headers, body, body_len)
                                  : QEAF_HTTP_SVC_ERR_GENERIC;
}

static inline int qeaf_web_get(const qeaf_app_api_v6 *api, const char *url,
                               const char *headers)
{
    return qeaf_web_start(api, QEAF_HTTP_SVC_GET, url, headers, NULL, 0);
}

static inline int qeaf_web_post(const qeaf_app_api_v6 *api, const char *url,
                                const char *headers, const void *body,
                                size_t body_len)
{
    return qeaf_web_start(api, QEAF_HTTP_SVC_POST, url, headers, body, body_len);
}

static inline int qeaf_web_poll(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_poll ? v13->http_poll(handle)
                                 : QEAF_HTTP_SVC_ERR_GENERIC;
}

static inline int qeaf_web_status(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_status ? v13->http_status(handle)
                                   : QEAF_HTTP_SVC_ERR_GENERIC;
}

static inline int qeaf_web_header(const qeaf_app_api_v6 *api, int handle,
                                  const char *name, char *out, size_t cap)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_header ? v13->http_header(handle, name, out, cap)
                                   : QEAF_HTTP_SVC_ERR_GENERIC;
}

static inline int qeaf_web_read(const qeaf_app_api_v6 *api, int handle,
                                void *buffer, size_t cap)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_read ? v13->http_read(handle, buffer, cap)
                                 : QEAF_HTTP_SVC_ERR_GENERIC;
}

static inline int qeaf_web_close(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_web_v13(api);
    return v13 && v13->http_close ? v13->http_close(handle)
                                  : QEAF_HTTP_SVC_ERR_GENERIC;
}

#endif /* VQEAF_QEAF_WEB_H */
