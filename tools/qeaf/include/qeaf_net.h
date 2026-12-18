/* Internet connectivity (ABI v9): TCP/UDP sockets brokered by the host.
 *
 * Apps include the stable v6 prefix type and use these small wrappers. Every
 * call requires the `net.internet` permission; the host checks it on each
 * call, so a missing permission is reported as QEAF_NET_ERR_PERM rather than
 * silently dropping data. On a v6/v7/v8 host there is no network table and
 * every wrapper degrades explicitly to QEAF_NET_ERR_GENERIC (-1).
 *
 * Sockets are non-blocking: qeaf_net_open() returns a handle immediately and
 * the app polls qeaf_net_state() from on_tick() until QEAF_NET_OPEN, then
 * sends and receives with qeaf_net_send()/qeaf_net_recv(), retrying on
 * QEAF_NET_ERR_AGAIN. No libc, no thread and no TLS in this revision.
 */
#ifndef VQEAF_QEAF_NET_H
#define VQEAF_QEAF_NET_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v9 *qeaf_net_v9(const qeaf_app_api_v6 *api)
{
    return qeaf_api_v9(api);
}

/* Returns the dotted IPv4 length (> 0) or a negative QEAF_NET_ERR_*. */
static inline int qeaf_net_resolve(const qeaf_app_api_v6 *api,
                                   const char *host, char *out, size_t cap)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_resolve ? v9->net_resolve(host, out, cap)
                                 : QEAF_NET_ERR_GENERIC;
}

/* Returns a socket handle (> 0) or a negative QEAF_NET_ERR_*. */
static inline int qeaf_net_open(const qeaf_app_api_v6 *api,
                                qeaf_net_kind_t kind, const char *host,
                                uint16_t port)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_open ? v9->net_open((int)kind, host, port)
                              : QEAF_NET_ERR_GENERIC;
}

/* Returns QEAF_NET_OPEN/QEAF_NET_CONNECTING (>= 0) or a negative error. */
static inline int qeaf_net_state(const qeaf_app_api_v6 *api, int sock)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_state ? v9->net_state(sock) : QEAF_NET_ERR_GENERIC;
}

/* Returns bytes accepted (> 0), 0, or a negative QEAF_NET_ERR_*. */
static inline int qeaf_net_send(const qeaf_app_api_v6 *api, int sock,
                                const void *data, size_t len)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_send ? v9->net_send(sock, data, len)
                              : QEAF_NET_ERR_GENERIC;
}

/* Returns bytes read (> 0), 0 on peer close, or a negative QEAF_NET_ERR_*. */
static inline int qeaf_net_recv(const qeaf_app_api_v6 *api, int sock,
                                void *buffer, size_t cap)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_recv ? v9->net_recv(sock, buffer, cap)
                              : QEAF_NET_ERR_GENERIC;
}

/* Returns 0 on success or a negative QEAF_NET_ERR_*. */
static inline int qeaf_net_close(const qeaf_app_api_v6 *api, int sock)
{
    const qeaf_app_api_v9 *v9 = qeaf_net_v9(api);
    return v9 && v9->net_close ? v9->net_close(sock)
                               : QEAF_NET_ERR_GENERIC;
}

#endif
