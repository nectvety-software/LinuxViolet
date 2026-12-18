/* NovaLinux flashlight / flash LED driver (org.novalinux.flashlight)
 *
 * Port of the REDMI-NOTE-7-PRO bare-metal driver
 * `drives/crates/drv-power/src/flashlight.rs` (PM6150L qpnp-flash-led-v2,
 * SPMI slave 5 / peripheral 0xd300) to NovaLinux's Linux kernel LED-class
 * userspace.  The kernel `leds-qpnp-flash-v2` driver owns the PM6150L block;
 * this library keeps the same channel/brightness/thermal/fault semantics and
 * drives the LED class nodes (`led:torch_0/1`, `led:flash_0/1`,
 * `led:switch_0/1`), including the switch nodes that actually enable the
 * current path.
 *
 * Shared by the Control Center flashlight tile, lock-screen shortcut, shell
 * torch state persistence and `nova-hw torch`.
 */
#ifndef NOVA_FLASHLIGHT_H
#define NOVA_FLASHLIGHT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_FLASHLIGHT_COMPONENT_VERSION "0.1.0"

/* Register map constants ported from drv-power/src/flashlight.rs. */
enum {
    NV_FLASH_SPMI_SLAVE = 5,           /* PM6150L secondary */
    NV_FLASH_SPMI_LEDS = 0xd300,       /* qcom,leds@d300 */
    NV_FLASH_REG_MODULE_EN = 0x46,
    NV_FLASH_REG_MODULE_EN_BIT = 0x80,
    NV_FLASH_REG_CHANNEL_CTRL = 0x00,     /* relative to channel offset */
    NV_FLASH_REG_CHANNEL_ENABLE = 0x01,   /* relative to channel offset */
    NV_FLASH_REG_CHANNEL_ENABLE_BIT = 0x80,
    NV_FLASH_REG_FAULT_STATUS = 0x10,
    NV_FLASH_FAULT_SHORT = 1 << 0,
    NV_FLASH_FAULT_OPEN = 1 << 1,
    NV_FLASH_FAULT_DROOP = 1 << 2,
    NV_FLASH_MAX_LEVEL = 7
};

enum nv_flash_channel_id {
    NV_FLASH_CHANNEL_FLASH0 = 0,
    NV_FLASH_CHANNEL_FLASH1,
    NV_FLASH_CHANNEL_FLASH2,
    NV_FLASH_CHANNEL_TORCH,
    NV_FLASH_CHANNEL_COUNT
};

/* Hardware/logic constants (channel offsets and thermal derating table). */
uint8_t  nv_flash_channel_offset(int channel);
extern const uint32_t nv_flash_thermal_derate_ma[3]; /* 1000, 500, 200 mA */

/* 0..255 brightness -> 3-bit hardware level (same rounding as flashlight.rs). */
uint8_t  nv_flash_level(uint8_t brightness);
/* Temperature thresholds: <=59 C -> 1000 mA, 60..79 C -> 500 mA, >=80 -> 200. */
uint32_t nv_flash_thermal_limit_for(int temp_c);

/* SPMI register framing helpers ported verbatim from drv-power::spmi. */
uint8_t  nv_flash_spmi_odd_parity(uint8_t byte);
uint8_t  nv_flash_spmi_command(uint8_t opcode, uint8_t priority, uint8_t slave);
int      nv_flash_spmi_encode_write(uint8_t slave, uint16_t address,
                                    uint8_t reg, const uint8_t *data,
                                    unsigned len, uint8_t *out,
                                    unsigned outcap);
int      nv_flash_spmi_encode_read(uint8_t slave, uint16_t address,
                                   uint8_t reg, uint8_t *out, unsigned outcap);
int      nv_flash_spmi_decode_read(uint8_t slave, uint16_t address, uint8_t reg,
                                   const uint8_t *frame, unsigned len,
                                   const uint8_t **payload, unsigned *plen);

/* Runtime driver (Linux LED-class backend).
 *
 * Defaults: LED class root /sys/class/leds and thermal root
 * /sys/class/thermal, selecting the pm6150l-tz zone (fallback pm6150-tz).
 * Tests/preview can override roots with nv_flash_paths_set() or env
 * NOVA_FLASH_SYSFS / NOVA_FLASH_THERMAL. */
void nv_flash_paths_set(const char *led_class_root, const char *thermal_root);
void nv_flash_paths_default(void);

int  nv_flash_init(void);          /* probe LEDs/thermal; idempotent */
int  nv_flash_available(void);
int  nv_flash_torch_set(int on, int brightness); /* 0..255, -1 keep current */
int  nv_flash_torch_on(void);      /* full brightness (255) */
int  nv_flash_torch_off(void);
int  nv_flash_flash_set(int on, int brightness); /* camera flash channel */
int  nv_flash_off(void);           /* disable torch + flash + switches */
int  nv_flash_is_on(void);         /* torch on, checks sysfs when present */
int  nv_flash_channel(void);       /* NV_FLASH_CHANNEL_* or -1 */
int  nv_flash_brightness(void);    /* requested 0..255 */
int  nv_flash_level_get(void);     /* applied 3-bit level */
int  nv_flash_current_ma(void);    /* applied current per LED (mA) */
int  nv_flash_thermal_limit(void); /* current thermal derate ceiling (mA) */
int  nv_flash_temperature_c(void); /* last read die temperature */
int  nv_flash_faults(void);        /* latched software fault bits */
int  nv_flash_take_faults(void);   /* read+clear; disables on fault */
int  nv_flash_poll(void);          /* refresh temp/thermal; 1 if reapplied */

#ifdef __cplusplus
}
#endif

#endif
