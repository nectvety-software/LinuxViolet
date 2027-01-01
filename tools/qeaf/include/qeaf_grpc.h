/* Host-brokered gRPC unary client (ABI v13).
 *
 * The host owns TLS + HTTP/2 and the gRPC 5-byte message framing, so the app
 * only passes the raw protobuf request message and receives the raw protobuf
 * response message. `url` is the full call URL:
 * https://host:port/package.Service/Method
 *
 * `metadata` is optional raw "key: value\r\n" lines. A call needs the
 * `net.internet` permission and HTTPS (the host frame uses TLS + HTTP/2).
 * Calls are non-blocking: grpc_call() returns a handle at once and
 * qeaf_grpc_poll() is called from on_tick() until it stops returning
 * QEAF_GRPC_ERR_AGAIN (-5); then it returns the response length (>= 0) or
 * another negative error. qeaf_grpc_status() reports the grpc-status code
 * (0 = OK) and qeaf_grpc_message() the grpc-message text.
 */
#ifndef VQEAF_QEAF_GRPC_H
#define VQEAF_QEAF_GRPC_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v13 *qeaf_grpc_v13(const qeaf_app_api_v6 *api)
{
    return qeaf_api_v13(api);
}

/* Returns a call handle (> 0) or a negative QEAF_GRPC_ERR_*. */
static inline int qeaf_grpc_call(const qeaf_app_api_v6 *api, const char *url,
                                 const void *request, size_t request_len,
                                 const char *metadata, void *response,
                                 size_t response_cap)
{
    const qeaf_app_api_v13 *v13 = qeaf_grpc_v13(api);
    return v13 && v13->grpc_call
               ? v13->grpc_call(url, request, request_len, metadata,
                                response, response_cap)
               : QEAF_GRPC_ERR_GENERIC;
}

/* Returns QEAF_GRPC_ERR_AGAIN (-5) while pending, response length (>= 0)
 * when done, or another negative error. */
static inline int qeaf_grpc_poll(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_grpc_v13(api);
    return v13 && v13->grpc_poll ? v13->grpc_poll(handle)
                                 : QEAF_GRPC_ERR_GENERIC;
}

/* Returns grpc-status (0 = OK) or a negative QEAF_GRPC_ERR_*. */
static inline int qeaf_grpc_status(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_grpc_v13(api);
    return v13 && v13->grpc_status ? v13->grpc_status(handle)
                                   : QEAF_GRPC_ERR_GENERIC;
}

/* Copies grpc-message text; returns its length or a negative error. */
static inline int qeaf_grpc_message(const qeaf_app_api_v6 *api, int handle,
                                    char *out, size_t cap)
{
    const qeaf_app_api_v13 *v13 = qeaf_grpc_v13(api);
    return v13 && v13->grpc_message ? v13->grpc_message(handle, out, cap)
                                    : QEAF_GRPC_ERR_GENERIC;
}

static inline int qeaf_grpc_close(const qeaf_app_api_v6 *api, int handle)
{
    const qeaf_app_api_v13 *v13 = qeaf_grpc_v13(api);
    return v13 && v13->grpc_close ? v13->grpc_close(handle)
                                  : QEAF_GRPC_ERR_GENERIC;
}

#endif /* VQEAF_QEAF_GRPC_H */
