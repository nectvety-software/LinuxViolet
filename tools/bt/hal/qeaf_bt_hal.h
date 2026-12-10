/* qeaf_bt_hal - minimal Bluetooth HAL for NovaLinux (WCN3990 / violet).
 *
 * Talks to the kernel's HCI device directly (raw HCI socket + rfkill), so it
 * needs no BlueZ daemon, no D-Bus and no Android framework. The public API is
 * what the UI shell uses; bt_diag.c is the CLI front-end.
 */
#ifndef QEAF_BT_HAL_H
#define QEAF_BT_HAL_H

#include <stdbool.h>
#include <stdint.h>

#define BT_ADDR_LEN 18      /* "AA:BB:CC:DD:EE:FF" + NUL */

typedef struct {
	char address[BT_ADDR_LEN];
	char name[64];
	int8_t rssi;
	uint8_t type;        /* 0 = classic (BR/EDR), 1 = LE */
	uint8_t connected;
	int8_t battery;      /* -1 = unknown (no GATT client yet) */
} bt_device_t;

typedef void (*bt_device_cb)(const bt_device_t *dev);

/* Open the HCI device (default hci0) and check its state. 0 = ok, -1 = error
 * (bt_hal_last_error() has the reason). */
int bt_hal_init(void);

/* Free everything; safe to call twice. */
void bt_hal_cleanup(void);

/* Power the adapter through rfkill + HCIDEVUP/HCIDEVDOWN. 0 = ok. */
int bt_hal_set_power(bool enable);
int bt_hal_is_powered(void);

/* Run one discovery window (classic inquiry + LE scan), calling on_found for
 * every device. Returns the number of devices reported, or -1 on error. */
int bt_hal_start_scan(bt_device_cb on_found);

/* Ask a running scan to stop early (from a signal handler is fine). */
void bt_hal_stop_scan(void);

/* Connect to a device and pair with Just Works / accept-all SSP. 0 = ok. */
int bt_hal_pair_and_connect(const char *mac_addr);

/* Devices connected during this HAL session (battery needs GATT, -1). */
int bt_hal_get_connected_devices(bt_device_t *out, int max);

/* Last error message, never NULL. */
const char *bt_hal_last_error(void);

#endif
