/* Host-brokered Bluetooth (ABI v14): BluetoothAdapter / BluetoothSocket
 * equivalent for QEAF native apps.
 *
 * The module never touches HCI, BlueZ or /dev. The host scans nearby
 * Classic/SPP devices and opens RFCOMM streams; every call requires the
 * `bt.use` permission and returns QEAF_BT_ERR_PERM (-2) without it. On a
 * v13-or-earlier host every wrapper returns QEAF_BT_ERR_GENERIC (-1).
 *
 * Scans and connections are non-blocking and driven from on_tick():
 *     int scan = qeaf_bt_scan_start(api, NULL);
 *     for(int n = qeaf_bt_scan_poll(api, scan, line, sizeof(line));
 *         n > 0; n = qeaf_bt_scan_poll(api, scan, line, sizeof(line))) { ... }
 *     qeaf_bt_scan_stop(api, scan);
 *     int c = qeaf_bt_open(api, "AA:BB:CC:DD:EE:FF", 1);
 *     while(qeaf_bt_state(api, c) == QEAF_BT_CONNECTING) { ... }
 *     qeaf_bt_send(api, c, data, len);
 *     qeaf_bt_close(api, c);
 */
#ifndef VQEAF_QEAF_BLUETOOTH_H
#define VQEAF_QEAF_BLUETOOTH_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v14 *qeaf_bt_v14(const qeaf_app_api_v6 *api)
{
    return qeaf_api_v14(api);
}

/* Copies an adapter status line; returns its length or a negative error. */
static inline int qeaf_bt_info(const qeaf_app_api_v6 *api, char *out, size_t cap)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_info ? v14->bt_info(out, cap) : QEAF_BT_ERR_GENERIC;
}

/* Starts a scan; returns a scan handle (> 0) or a negative error. */
static inline int qeaf_bt_scan_start(const qeaf_app_api_v6 *api,
                                     const char *name_filter)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_scan_start ? v14->bt_scan_start(name_filter)
                                     : QEAF_BT_ERR_GENERIC;
}

/* Returns one "ADDR\tName" line (> 0), 0 while busy, QEAF_BT_ERR_DONE at the
 * end, or another negative error. */
static inline int qeaf_bt_scan_poll(const qeaf_app_api_v6 *api, int scan,
                                    char *out, size_t cap)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_scan_poll ? v14->bt_scan_poll(scan, out, cap)
                                    : QEAF_BT_ERR_GENERIC;
}

static inline int qeaf_bt_scan_stop(const qeaf_app_api_v6 *api, int scan)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_scan_stop ? v14->bt_scan_stop(scan)
                                    : QEAF_BT_ERR_GENERIC;
}

/* Opens an RFCOMM connection; returns a connection handle (> 0) or < 0. */
static inline int qeaf_bt_open(const qeaf_app_api_v6 *api, const char *address,
                               uint16_t channel)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_open ? v14->bt_open(address, channel)
                               : QEAF_BT_ERR_GENERIC;
}

/* Returns QEAF_BT_OPEN/QEAF_BT_CONNECTING (>= 0) or a negative error. */
static inline int qeaf_bt_state(const qeaf_app_api_v6 *api, int conn)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_state ? v14->bt_state(conn) : QEAF_BT_ERR_GENERIC;
}

static inline int qeaf_bt_send(const qeaf_app_api_v6 *api, int conn,
                               const void *data, size_t len)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_send ? v14->bt_send(conn, data, len)
                               : QEAF_BT_ERR_GENERIC;
}

static inline int qeaf_bt_recv(const qeaf_app_api_v6 *api, int conn,
                               void *buffer, size_t cap)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_recv ? v14->bt_recv(conn, buffer, cap)
                               : QEAF_BT_ERR_GENERIC;
}

static inline int qeaf_bt_close(const qeaf_app_api_v6 *api, int conn)
{
    const qeaf_app_api_v14 *v14 = qeaf_bt_v14(api);
    return v14 && v14->bt_close ? v14->bt_close(conn) : QEAF_BT_ERR_GENERIC;
}

#endif /* VQEAF_QEAF_BLUETOOTH_H */
