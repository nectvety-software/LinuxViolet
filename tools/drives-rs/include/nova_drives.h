/*
 * nova_drives.h - NovaLinux systems-programming ABI for the violet driver
 * and firmware stack (tools/drives-rs).
 *
 * The Linux kernel remains the hardware owner.  This library exposes the
 * pure firmware parsers, protocol codecs, policy models and the read-only
 * driver census (qeaf_drives_api_v1) to C/C++ OS components, language
 * runtimes and distributed services.  Link with libnova_drives.a.
 *
 * Conventions:
 *   - functions writing text or JSON return the byte count written (> 0) or
 *     a negative error code; the output is always NUL-terminated;
 *   - status-only functions return 0 on success, negative on error;
 *   - no allocation crosses the ABI; buffers are caller-owned.
 */
#ifndef NOVA_DRIVES_H
#define NOVA_DRIVES_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_drives_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/* C ABI version of drv-os (independent from the QEAF app ABI v2-v9). */
uint32_t nova_drives_version(void);

/* Read-only 27-feature census: text table or JSON object. */
int nova_drives_hal_report(char *out, size_t cap);
int nova_drives_hal_json(char *out, size_t cap);

/* Firmware manifest and image inspection (drv-fw). */
int nova_drives_fw_manifest(char *out, size_t cap);
int nova_drives_fw_inspect(const uint8_t *data, size_t len,
                           char *out, size_t cap);
int nova_drives_fw_verify_mdt(const char *path, char *out, size_t cap);

/* Protocol codecs (NMEA 0183, 3GPP SMS PDU, consumer IR, QMI). */
int nova_drives_gnss_parse(const char *line, char *out, size_t cap);
int nova_drives_sms_decode(const uint8_t *pdu, size_t len,
                           char *out, size_t cap);
int nova_drives_sms_encode(const char *dest, const char *text,
                           uint8_t reference, uint8_t *out, size_t cap);
/* protocol: 0 = NEC, 1 = RC5, 2 = Samsung.  Returns edge count or <0. */
int nova_drives_ir_encode(int protocol, uint8_t addr, uint8_t cmd,
                          int toggle, uint32_t *durations_us, size_t cap);
int nova_drives_qmi_inspect(const uint8_t *data, size_t len,
                            char *out, size_t cap);

/* Policy models. */
int nova_drives_battery_estimate(uint16_t voltage_mv, int32_t current_ma,
                                 uint32_t dt_ms, uint32_t capacity_mah,
                                 int32_t *soc_milli, uint8_t *percent);
int nova_drives_rotation_decide(int32_t gx, int32_t gy, int auto_rotate,
                                int32_t *degrees, char *name, size_t name_cap);
int nova_drives_cpufreq_pick(int big, uint32_t want_khz, uint32_t *khz);
int nova_drives_charger_jeita(int32_t temp_c, const char *usb_type,
                              char *out, size_t cap);

/* Live Linux sysfs bridge: eMMC CID/CSD JSON (NOVA_DRIVES_ROOT overrides /). */
int nova_drives_storage_sysfs(char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* NOVA_DRIVES_H */
