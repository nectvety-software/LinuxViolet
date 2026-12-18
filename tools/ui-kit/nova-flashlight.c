/* NovaLinux flashlight / flash LED driver - see nova-flashlight.h.
 *
 * Semantics ported from REDMI-NOTE-7-PRO drv-power/src/flashlight.rs:
 *   channels Flash0/1/2 + Torch at 0x40/0x50/0x60/0x70, 3-bit brightness,
 *   thermal derating [1000, 500, 200] mA at 60/80 C, fault bits short/open/
 *   droop.  Linux's leds-qpnp-flash-v2 kernel driver already owns the PM6150L
 *   LED block; its LED class nodes are programmed here.  In particular the
 *   `led:switch_0/1` nodes MUST be enabled after setting `led:torch_0/1`
 *   brightness, otherwise the kernel only stages the current and the LEDs
 *   stay dark (this was the bug in the old shell_torch path).
 */
#define _GNU_SOURCE 1
#include "nova-flashlight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <limits.h>

#define LED_ROOT_DEFAULT "/sys/class/leds"
#define THERMAL_ROOT_DEFAULT "/sys/class/thermal"
#define FLASH_MIN_MA 13
#define FLASH_DEFAULT_TORCH_MAX_MA 900
#define FLASH_DEFAULT_FLASH_MAX_MA 1500

const uint32_t nv_flash_thermal_derate_ma[3] = { 1000, 500, 200 };

uint8_t nv_flash_channel_offset(int channel)
{
    switch (channel) {
    case NV_FLASH_CHANNEL_FLASH0: return 0x40;
    case NV_FLASH_CHANNEL_FLASH1: return 0x50;
    case NV_FLASH_CHANNEL_FLASH2: return 0x60;
    case NV_FLASH_CHANNEL_TORCH:  return 0x70;
    default: return 0;
    }
}

uint8_t nv_flash_level(uint8_t brightness)
{
    return (uint8_t)(((unsigned)brightness * NV_FLASH_MAX_LEVEL + 254) / 255);
}

uint32_t nv_flash_thermal_limit_for(int temp_c)
{
    if (temp_c <= 59) return nv_flash_thermal_derate_ma[0];
    if (temp_c <= 79) return nv_flash_thermal_derate_ma[1];
    return nv_flash_thermal_derate_ma[2];
}

uint8_t nv_flash_spmi_odd_parity(uint8_t byte)
{
    unsigned ones = 0;
    for (unsigned i = 0; i < 8; i++)
        if (byte & (1u << i)) ones++;
    return (uint8_t)(((ones & 1u) ^ 1u));
}

uint8_t nv_flash_spmi_command(uint8_t opcode, uint8_t priority, uint8_t slave)
{
    return (uint8_t)(((opcode & 0x07u) << 5) | ((priority & 1u) << 4) |
                     (slave & 0x0Fu));
}

int nv_flash_spmi_encode_write(uint8_t slave, uint16_t address, uint8_t reg,
                               const uint8_t *data, unsigned len,
                               uint8_t *out, unsigned outcap)
{
    if (!out || outcap < 3 || len > outcap - 3)
        return -1;
    out[0] = nv_flash_spmi_command(0x01, 0, slave);
    out[1] = (uint8_t)((address >> 8) & 0xFF);
    out[2] = reg;
    if (len && data)
        memcpy(out + 3, data, len);
    return (int)(3 + len);
}

int nv_flash_spmi_encode_read(uint8_t slave, uint16_t address, uint8_t reg,
                              uint8_t *out, unsigned outcap)
{
    if (!out || outcap < 3)
        return -1;
    out[0] = nv_flash_spmi_command(0x00, 0, slave);
    out[1] = (uint8_t)((address >> 8) & 0xFF);
    out[2] = reg;
    return 3;
}

int nv_flash_spmi_decode_read(uint8_t slave, uint16_t address, uint8_t reg,
                              const uint8_t *frame, unsigned len,
                              const uint8_t **payload, unsigned *plen)
{
    if (!frame || len < 3 || (frame[0] & 0x0F) != (slave & 0x0F) ||
        frame[1] != (uint8_t)((address >> 8) & 0xFF) || frame[2] != reg)
        return -1;
    if (payload) *payload = frame + 3;
    if (plen) *plen = len - 3;
    return 0;
}

/* ---------- runtime state ---------- */

static struct {
    int inited;
    int available;
    int fallback_white;
    int has_torch[2];
    int has_flash[2];
    int has_switch[2];
    int torch_max[2];
    int flash_max[2];
    int white_max;
    int temp_path_found;
    char led_root[PATH_MAX];
    char thermal_root[PATH_MAX];
    char temp_path[PATH_MAX];
    char temp_type[64];
    int temp_c;
    uint32_t thermal_ma;
    int active;        /* -1 none, NV_FLASH_CHANNEL_TORCH/FLASH0 */
    int brightness;
    int level;
    int current_ma;
    uint8_t faults;
} F = {
    .torch_max = { FLASH_DEFAULT_TORCH_MAX_MA, FLASH_DEFAULT_TORCH_MAX_MA },
    .flash_max = { FLASH_DEFAULT_FLASH_MAX_MA, FLASH_DEFAULT_FLASH_MAX_MA },
    .white_max = 255,
    .temp_c = 25,
    .thermal_ma = 1000,
    .active = -1
};

void nv_flash_paths_default(void)
{
    snprintf(F.led_root, sizeof(F.led_root), "%s", LED_ROOT_DEFAULT);
    snprintf(F.thermal_root, sizeof(F.thermal_root), "%s", THERMAL_ROOT_DEFAULT);
    F.inited = 0;
    F.available = 0;
    F.fallback_white = 0;
    F.active = -1;
    F.brightness = 0;
    F.level = 0;
    F.current_ma = 0;
    F.faults = 0;
    F.temp_path[0] = 0;
    F.temp_path_found = 0;
}

void nv_flash_paths_set(const char *led_class_root, const char *thermal_root)
{
    nv_flash_paths_default();
    if (led_class_root && *led_class_root)
        snprintf(F.led_root, sizeof(F.led_root), "%s", led_class_root);
    if (thermal_root && *thermal_root)
        snprintf(F.thermal_root, sizeof(F.thermal_root), "%s", thermal_root);
}

static int read_int_file(const char *path, int def)
{
    FILE *f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

static int write_int_file(const char *path, int value)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char buf[24];
    int n = snprintf(buf, sizeof(buf), "%d\n", value);
    ssize_t w = write(fd, buf, (size_t)n);
    int e = errno;
    close(fd);
    if (w != n) { errno = e; return -1; }
    return 0;
}

static int join_path(char *dst, size_t cap, const char *root,
                     const char *rel)
{
    size_t rl = strlen(root), ll = strlen(rel);
    if (rl + 1 + ll >= cap) {
        if (cap) dst[0] = 0;
        return -1;
    }
    memcpy(dst, root, rl);
    dst[rl] = '/';
    memcpy(dst + rl + 1, rel, ll + 1);
    return 0;
}

static void build_path(char *dst, size_t cap, const char *root,
                       const char *rel)
{
    join_path(dst, cap, root, rel);
}

static void probe_thermal(void)
{
    F.temp_path[0] = 0;
    F.temp_path_found = 0;
    F.temp_type[0] = 0;
    DIR *d = opendir(F.thermal_root);
    if (!d) {
        F.temp_c = 25;
        F.thermal_ma = nv_flash_thermal_limit_for(F.temp_c);
        return;
    }
    /* Prefer PM6150L (the flash LED PMIC), then PM6150, then first zone. */
    const char *wanted[2] = { "pm6150l-tz", "pm6150-tz" };
    char fallback[PATH_MAX] = "";
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "thermal_zone", 12) != 0) continue;
        char typep[PATH_MAX], temp[PATH_MAX], type[64] = "", rel[300];
        if (snprintf(rel, sizeof(rel), "%s/type", de->d_name) >= (int)sizeof(rel) ||
            join_path(typep, sizeof(typep), F.thermal_root, rel) != 0)
            continue;
        if (snprintf(rel, sizeof(rel), "%s/temp", de->d_name) >= (int)sizeof(rel) ||
            join_path(temp, sizeof(temp), F.thermal_root, rel) != 0)
            continue;
        FILE *tf = fopen(typep, "r");
        if (!tf) continue;
        if (fgets(type, sizeof(type), tf)) {
            char *nl = strchr(type, '\n');
            if (nl) *nl = 0;
        }
        fclose(tf);
        if (!type[0] || access(temp, R_OK) != 0) continue;
        if (!strcmp(type, wanted[0]) || !strcmp(type, wanted[1])) {
            snprintf(F.temp_path, sizeof(F.temp_path), "%s", temp);
            snprintf(F.temp_type, sizeof(F.temp_type), "%s", type);
            F.temp_path_found = 1;
            break;
        }
        if (!fallback[0])
            snprintf(fallback, sizeof(fallback), "%s", temp);
    }
    closedir(d);
    if (!F.temp_path_found && fallback[0]) {
        snprintf(F.temp_path, sizeof(F.temp_path), "%s", fallback);
        F.temp_path_found = 1;
    }
    if (F.temp_path_found) {
        int milli = read_int_file(F.temp_path, 25000);
        F.temp_c = milli / 1000;
        if (F.temp_c < -40) F.temp_c = 25;
    } else {
        F.temp_c = 25;
    }
    F.thermal_ma = nv_flash_thermal_limit_for(F.temp_c);
}

int nv_flash_init(void)
{
    if (F.led_root[0] == 0)
        nv_flash_paths_default();
    /* Environment overrides are read once for test/preview harnesses. */
    if (!F.inited) {
        const char *env = getenv("NOVA_FLASH_SYSFS");
        if (env && *env) {
            snprintf(F.led_root, sizeof(F.led_root), "%s", env);
            F.inited = 0;
        }
        env = getenv("NOVA_FLASH_THERMAL");
        if (env && *env) {
            snprintf(F.thermal_root, sizeof(F.thermal_root), "%s", env);
            F.inited = 0;
        }
    }
    if (F.inited) {
        probe_thermal();
        return 0;
    }
    F.inited = 1;
    F.available = 0;
    F.fallback_white = 0;
    F.active = -1;
    F.brightness = 0;
    F.level = 0;
    F.current_ma = 0;
    F.faults = 0;
    char p[PATH_MAX];
    for (int i = 0; i < 2; i++) {
        char rel[64];
        snprintf(rel, sizeof(rel), "led:torch_%d/brightness", i);
        build_path(p, sizeof(p), F.led_root, rel);
        F.has_torch[i] = access(p, W_OK) == 0;
        if (F.has_torch[i]) {
            snprintf(rel, sizeof(rel), "led:torch_%d/max_brightness", i);
            build_path(p, sizeof(p), F.led_root, rel);
            F.torch_max[i] = read_int_file(p, FLASH_DEFAULT_TORCH_MAX_MA);
            if (F.torch_max[i] <= 0)
                F.torch_max[i] = FLASH_DEFAULT_TORCH_MAX_MA;
            F.available = 1;
        }
    }
    for (int i = 0; i < 2; i++) {
        char rel[64];
        snprintf(rel, sizeof(rel), "led:flash_%d/brightness", i);
        build_path(p, sizeof(p), F.led_root, rel);
        F.has_flash[i] = access(p, W_OK) == 0;
        if (F.has_flash[i]) {
            snprintf(rel, sizeof(rel), "led:flash_%d/max_brightness", i);
            build_path(p, sizeof(p), F.led_root, rel);
            F.flash_max[i] = read_int_file(p, FLASH_DEFAULT_FLASH_MAX_MA);
            if (F.flash_max[i] <= 0)
                F.flash_max[i] = FLASH_DEFAULT_FLASH_MAX_MA;
            F.available = 1;
        }
        snprintf(rel, sizeof(rel), "led:switch_%d/brightness", i);
        build_path(p, sizeof(p), F.led_root, rel);
        F.has_switch[i] = access(p, W_OK) == 0;
    }
    if (!F.available) {
        build_path(p, sizeof(p), F.led_root, "white/brightness");
        if (access(p, W_OK) == 0) {
            F.fallback_white = 1;
            F.available = 1;
            build_path(p, sizeof(p), F.led_root, "white/max_brightness");
            F.white_max = read_int_file(p, 255);
            if (F.white_max <= 0) F.white_max = 255;
        }
    }
    probe_thermal();
    return F.available ? 0 : -1;
}

int nv_flash_available(void)
{
    if (!F.inited) nv_flash_init();
    return F.available;
}

static int switches_off(void)
{
    int rc = 0;
    char p[PATH_MAX];
    for (int i = 0; i < 2; i++) {
        if (!F.has_switch[i]) continue;
        char rel[64];
        snprintf(rel, sizeof(rel), "led:switch_%d/brightness", i);
        build_path(p, sizeof(p), F.led_root, rel);
        if (write_int_file(p, 0) != 0) rc = -1;
    }
    return rc;
}

static int switches_on(void)
{
    int rc = 0;
    char p[PATH_MAX];
    for (int i = 0; i < 2; i++) {
        if (!F.has_switch[i]) continue;
        char rel[64];
        snprintf(rel, sizeof(rel), "led:switch_%d/brightness", i);
        build_path(p, sizeof(p), F.led_root, rel);
        if (write_int_file(p, 1) != 0) rc = -1;
    }
    return rc;
}

static int led_write_indexed(const char *prefix, int idx, int value)
{
    char p[PATH_MAX], rel[64];
    snprintf(rel, sizeof(rel), "%s_%d/brightness", prefix, idx);
    build_path(p, sizeof(p), F.led_root, rel);
    return write_int_file(p, value);
}

static int led_read_indexed(const char *prefix, int idx, int *out)
{
    char p[PATH_MAX], rel[64];
    snprintf(rel, sizeof(rel), "%s_%d/brightness", prefix, idx);
    build_path(p, sizeof(p), F.led_root, rel);
    if (access(p, R_OK) != 0) return -1;
    if (out) *out = read_int_file(p, 0);
    return 0;
}

static int compute_current_ma(int max_ma, int level, int thermal_ma)
{
    if (level <= 0) return 0;
    int cap = max_ma;
    if (thermal_ma > 0 && thermal_ma < cap) cap = thermal_ma;
    int ma = (max_ma * level + (NV_FLASH_MAX_LEVEL / 2)) / NV_FLASH_MAX_LEVEL;
    if (ma > cap) ma = cap;
    if (ma > 0 && ma < FLASH_MIN_MA) ma = FLASH_MIN_MA;
    if (ma > cap && cap >= FLASH_MIN_MA) ma = cap;
    return ma;
}

static void set_fault(uint8_t bit)
{
    F.faults |= bit;
}

int nv_flash_off(void)
{
    if (!F.inited) nv_flash_init();
    int rc = 0;
    if (F.available) {
        if (switches_off() != 0) rc = -1;
        for (int i = 0; i < 2; i++) {
            if (F.has_torch[i] && led_write_indexed("led:torch", i, 0) != 0)
                rc = -1;
            if (F.has_flash[i] && led_write_indexed("led:flash", i, 0) != 0)
                rc = -1;
        }
        if (F.fallback_white) {
            char p[PATH_MAX];
            build_path(p, sizeof(p), F.led_root, "white/brightness");
            if (write_int_file(p, 0) != 0) rc = -1;
        }
        if (rc != 0) set_fault(NV_FLASH_FAULT_DROOP);
    }
    F.active = -1;
    F.brightness = 0;
    F.level = 0;
    F.current_ma = 0;
    return rc;
}

static int apply_channel(int channel, uint8_t brightness)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) {
        set_fault(NV_FLASH_FAULT_OPEN);
        return -1;
    }
    if (brightness == 0 || channel < 0) {
        return nv_flash_off() == 0 ? 0 : -1;
    }
    probe_thermal();
    int level = nv_flash_level(brightness);
    if (level < 1) level = 1;
    if (channel != NV_FLASH_CHANNEL_TORCH &&
        channel != NV_FLASH_CHANNEL_FLASH0) {
        errno = EINVAL;
        return -1;
    }

    /* The qpnp-flash-v2 kernel switch node enables LEDs by ID (mask 1/2),
     * covering both torch and flash fnodes of that ID.  Disable switches
     * before reprogramming currents, then enable them again; likewise clear
     * the other channel's fnodes to avoid mixing torch and flash. */
    if (switches_off() != 0) set_fault(NV_FLASH_FAULT_DROOP);
    int ma0 = 0, ma1 = 0;
    if (F.fallback_white) {
        if (channel != NV_FLASH_CHANNEL_TORCH) {
            set_fault(NV_FLASH_FAULT_OPEN);
            return -1;
        }
        ma0 = compute_current_ma(F.white_max, level, (int)F.thermal_ma);
        char p[PATH_MAX];
        build_path(p, sizeof(p), F.led_root, "white/brightness");
        if (write_int_file(p, ma0) != 0) {
            set_fault(NV_FLASH_FAULT_OPEN);
            return -1;
        }
        int back = read_int_file(p, 0);
        if (back <= 0) {
            set_fault(NV_FLASH_FAULT_DROOP);
            return -1;
        }
    } else if (channel == NV_FLASH_CHANNEL_TORCH) {
        for (int i = 0; i < 2; i++)
            if (F.has_flash[i]) (void)led_write_indexed("led:flash", i, 0);
        for (int i = 0; i < 2; i++) {
            if (!F.has_torch[i]) continue;
            int ma = compute_current_ma(F.torch_max[i], level, (int)F.thermal_ma);
            if (i == 0) ma0 = ma; else ma1 = ma;
            if (led_write_indexed("led:torch", i, ma) != 0) {
                set_fault(NV_FLASH_FAULT_OPEN);
                (void)nv_flash_off();
                return -1;
            }
            int back = 0;
            if (led_read_indexed("led:torch", i, &back) == 0 && back <= 0) {
                set_fault(NV_FLASH_FAULT_DROOP);
                (void)nv_flash_off();
                return -1;
            }
        }
        if (switches_on() != 0) {
            set_fault(NV_FLASH_FAULT_DROOP);
            (void)nv_flash_off();
            return -1;
        }
        F.current_ma = ma0 > 0 ? ma0 : ma1;
    } else {
        for (int i = 0; i < 2; i++)
            if (F.has_torch[i]) (void)led_write_indexed("led:torch", i, 0);
        for (int i = 0; i < 2; i++) {
            if (!F.has_flash[i]) continue;
            int ma = compute_current_ma(F.flash_max[i], level, (int)F.thermal_ma);
            if (i == 0) ma0 = ma; else ma1 = ma;
            if (led_write_indexed("led:flash", i, ma) != 0) {
                set_fault(NV_FLASH_FAULT_OPEN);
                (void)nv_flash_off();
                return -1;
            }
            int back = 0;
            if (led_read_indexed("led:flash", i, &back) == 0 && back <= 0) {
                set_fault(NV_FLASH_FAULT_DROOP);
                (void)nv_flash_off();
                return -1;
            }
        }
        if (switches_on() != 0) {
            set_fault(NV_FLASH_FAULT_DROOP);
            (void)nv_flash_off();
            return -1;
        }
        F.current_ma = ma0 > 0 ? ma0 : ma1;
    }
    F.active = channel;
    F.brightness = brightness;
    F.level = level;
    return 0;
}

int nv_flash_torch_set(int on, int brightness)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) {
        set_fault(NV_FLASH_FAULT_OPEN);
        return -1;
    }
    if (!on)
        return nv_flash_torch_off();
    if (brightness < 0)
        brightness = F.brightness > 0 ? F.brightness : 255;
    if (brightness > 255) brightness = 255;
    if (brightness == 0)
        return nv_flash_torch_off();
    return apply_channel(NV_FLASH_CHANNEL_TORCH, (uint8_t)brightness);
}

int nv_flash_torch_on(void)
{
    return nv_flash_torch_set(1, 255);
}

int nv_flash_torch_off(void)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) return -1;
    int was_torch = F.active == NV_FLASH_CHANNEL_TORCH;
    if (was_torch || F.active < 0) {
        int rc = nv_flash_off();
        return rc;
    }
    /* Flash active: turning torch off only affects torch; leave flash alone
     * unless explicitly calling nv_flash_off(). */
    return 0;
}

int nv_flash_flash_set(int on, int brightness)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) {
        set_fault(NV_FLASH_FAULT_OPEN);
        return -1;
    }
    if (!on || brightness == 0)
        return nv_flash_off();
    if (brightness < 0) brightness = 255;
    if (brightness > 255) brightness = 255;
    return apply_channel(NV_FLASH_CHANNEL_FLASH0, (uint8_t)brightness);
}

int nv_flash_is_on(void)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) return 0;
    if (F.fallback_white) {
        char p[PATH_MAX];
        build_path(p, sizeof(p), F.led_root, "white/brightness");
        return read_int_file(p, 0) > 0;
    }
    int t0 = 0, sw0 = 0, sw1 = 0;
    int have_t = 0;
    if (F.has_torch[0] && led_read_indexed("led:torch", 0, &t0) == 0) have_t = 1;
    if (!have_t && F.has_torch[1] &&
        led_read_indexed("led:torch", 1, &t0) == 0) have_t = 1;
    if (!have_t) return F.active == NV_FLASH_CHANNEL_TORCH;
    if (t0 <= 0) return 0;
    int have_sw = 0;
    if (F.has_switch[0] && led_read_indexed("led:switch", 0, &sw0) == 0)
        have_sw = 1;
    if (F.has_switch[1] && led_read_indexed("led:switch", 1, &sw1) == 0)
        have_sw = 1;
    if (!have_sw) return 1;
    return sw0 > 0 || sw1 > 0;
}

int nv_flash_channel(void) { return F.active; }
int nv_flash_brightness(void) { return F.brightness; }
int nv_flash_level_get(void) { return F.level; }
int nv_flash_current_ma(void) { return F.current_ma; }
int nv_flash_thermal_limit(void) { return (int)F.thermal_ma; }
int nv_flash_temperature_c(void) { return F.temp_c; }
int nv_flash_faults(void) { return F.faults; }

int nv_flash_take_faults(void)
{
    int f = F.faults;
    F.faults = 0;
    if (f) (void)nv_flash_off();
    return f;
}

int nv_flash_poll(void)
{
    if (!F.inited) nv_flash_init();
    if (!F.available) return 0;
    int old_temp = F.temp_c;
    uint32_t old_lim = F.thermal_ma;
    int old_cur = F.current_ma;
    int old_level = F.level;
    probe_thermal();
    if (F.active != NV_FLASH_CHANNEL_TORCH &&
        F.active != NV_FLASH_CHANNEL_FLASH0)
        return (F.temp_c != old_temp || F.thermal_ma != old_lim) ? 1 : 0;
    int level = F.level;
    int new_cur;
    if (F.active == NV_FLASH_CHANNEL_TORCH)
        new_cur = F.fallback_white
                      ? compute_current_ma(F.white_max, level, (int)F.thermal_ma)
                      : compute_current_ma(F.torch_max[0], level, (int)F.thermal_ma);
    else
        new_cur = compute_current_ma(F.flash_max[0], level, (int)F.thermal_ma);
    if (new_cur == old_cur && F.temp_c == old_temp &&
        F.thermal_ma == old_lim && level == old_level)
        return 0;
    if (apply_channel(F.active, (uint8_t)F.brightness) != 0)
        return -1;
    return 1;
}
