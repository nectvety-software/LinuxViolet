/* Host unit tests for the NovaLinux flashlight library.
 *   gcc -O1 -Wall -Wextra -o /tmp/test_flash \
 *       tools/ui-kit/test_flashlight.c tools/ui-kit/nova-flashlight.c
 */
#include "nova-flashlight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int fails;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } \
    else printf("ok:   %s\n", msg); \
} while (0)

static void mkfile(const char *path, const char *val)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(val, f); fclose(f); }
}
static void writei(const char *path, int v)
{
    FILE *f = fopen(path, "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
}
static int readi(const char *path)
{
    FILE *f = fopen(path, "r");
    int v = -999;
    if (f) { if (fscanf(f, "%d", &v) != 1) v = -999; fclose(f); }
    return v;
}
static void mkroot(char *root, size_t cap, const char *tag)
{
    snprintf(root, cap, "/tmp/novaflash-%s-XXXXXX", tag);
    if (!mkdtemp(root)) { perror("mkdtemp"); exit(2); }
    char p[512];
    snprintf(p, sizeof(p), "%s/led", root); mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/thermal", root); mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0", root); mkdir(p, 0755);
    const char *leds[] = { "led:torch_0", "led:torch_1", "led:flash_0",
                           "led:flash_1", "led:switch_0", "led:switch_1" };
    for (unsigned i = 0; i < sizeof(leds) / sizeof(leds[0]); i++) {
        snprintf(p, sizeof(p), "%s/led/%s", root, leds[i]);
        mkdir(p, 0755);
        char q[560];
        snprintf(q, sizeof(q), "%s/brightness", p);
        writei(q, 0);
        snprintf(q, sizeof(q), "%s/max_brightness", p);
        if (!strncmp(leds[i], "led:torch", 9)) writei(q, 900);
        else if (!strncmp(leds[i], "led:flash", 9)) writei(q, 1500);
        else writei(q, 255);
    }
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0/type", root);
    mkfile(p, "pm6150l-tz\n");
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0/temp", root);
    writei(p, 45000);
}

int main(void)
{
    /* ---- pure constants/helpers ported from drv-power::flashlight ---- */
    CHECK(nv_flash_channel_offset(NV_FLASH_CHANNEL_FLASH0) == 0x40 &&
          nv_flash_channel_offset(NV_FLASH_CHANNEL_FLASH1) == 0x50 &&
          nv_flash_channel_offset(NV_FLASH_CHANNEL_FLASH2) == 0x60 &&
          nv_flash_channel_offset(NV_FLASH_CHANNEL_TORCH) == 0x70,
          "channel offsets match drv-power flashlight.rs");
    CHECK(nv_flash_level(0) == 0 && nv_flash_level(1) == 1 &&
          nv_flash_level(128) == 4 && nv_flash_level(255) == 7,
          "brightness scales to 3-bit hardware levels");
    CHECK(nv_flash_thermal_limit_for(25) == 1000 &&
          nv_flash_thermal_limit_for(59) == 1000 &&
          nv_flash_thermal_limit_for(60) == 500 &&
          nv_flash_thermal_limit_for(79) == 500 &&
          nv_flash_thermal_limit_for(80) == 200 &&
          nv_flash_thermal_limit_for(90) == 200,
          "thermal derate steps 1000/500/200 mA at 60/80 C");
    CHECK(nv_flash_thermal_derate_ma[0] == 1000 &&
          nv_flash_thermal_derate_ma[1] == 500 &&
          nv_flash_thermal_derate_ma[2] == 200,
          "thermal table matches driver");

    /* SPMI framing helpers from drv-power::spmi. */
    for (int b = 0; b < 256; b++) {
        int bits = 0;
        for (int k = 0; k < 8; k++) if (b & (1 << k)) bits++;
        if (((bits + nv_flash_spmi_odd_parity((uint8_t)b)) & 1) != 1) {
            fails++;
            printf("FAIL: odd parity for %#x\n", b);
            break;
        }
    }
    CHECK(1, "SPMI odd parity for all bytes");
    CHECK(nv_flash_spmi_command(0x01, 0, 5) == 0x25 &&
          nv_flash_spmi_command(0x00, 0, 0) == 0x00 &&
          nv_flash_spmi_command(0x03, 1, 0x0f) == 0x7f,
          "SPMI command byte layout");
    uint8_t out[8] = {0};
    CHECK(nv_flash_spmi_encode_write(5, 0xd800, 0x46,
                                     (const uint8_t *)"\x80\x01", 2,
                                     out, sizeof(out)) == 5 &&
          out[0] == 0x25 && out[1] == 0xd8 && out[2] == 0x46 &&
          out[3] == 0x80 && out[4] == 0x01,
          "SPMI register write encoding");
    uint8_t small[3];
    CHECK(nv_flash_spmi_encode_write(5, 0xd800, 0x46,
                                     (const uint8_t *)"\x01\x02", 2,
                                     small, sizeof(small)) == -1,
          "SPMI write rejects short output buffer");
    CHECK(nv_flash_spmi_encode_read(0, 0x3100, 0x84, out, sizeof(out)) == 3 &&
          out[0] == 0x00 && out[1] == 0x31 && out[2] == 0x84,
          "SPMI register read request encoding");
    const uint8_t *pl = NULL;
    unsigned plen = 0;
    uint8_t frame[] = { 0x00, 0x31, 0x84, 0xab, 0xcd };
    CHECK(nv_flash_spmi_decode_read(0, 0x3100, 0x84, frame, sizeof(frame),
                                    &pl, &plen) == 0 &&
          plen == 2 && pl && pl[0] == 0xab && pl[1] == 0xcd,
          "SPMI read response decode");
    CHECK(nv_flash_spmi_decode_read(0, 0x3100, 0x85, frame, sizeof(frame),
                                    &pl, &plen) == -1,
          "SPMI decode rejects mismatched register");

    /* ---- fake sysfs backend matching violet's kernel LED class ---- */
    char root[256], led[300], thermal[300], p[512];
    mkroot(root, sizeof(root), "ok");
    snprintf(led, sizeof(led), "%s/led", root);
    snprintf(thermal, sizeof(thermal), "%s/thermal", root);
    nv_flash_paths_set(led, thermal);
    CHECK(nv_flash_init() == 0 && nv_flash_available(),
          "probe torch/flash/switch LED class nodes");
    CHECK(nv_flash_temperature_c() == 45 && nv_flash_thermal_limit() == 1000,
          "read pm6150l-tz temperature and initial 1000 mA limit");

    char pt0[512], pt1[512], pf0[512], pf1[512], ps0[512], ps1[512];
    snprintf(pt0, sizeof(pt0), "%s/led:torch_0/brightness", led);
    snprintf(pt1, sizeof(pt1), "%s/led:torch_1/brightness", led);
    snprintf(pf0, sizeof(pf0), "%s/led:flash_0/brightness", led);
    snprintf(pf1, sizeof(pf1), "%s/led:flash_1/brightness", led);
    snprintf(ps0, sizeof(ps0), "%s/led:switch_0/brightness", led);
    snprintf(ps1, sizeof(ps1), "%s/led:switch_1/brightness", led);

    CHECK(nv_flash_torch_on() == 0, "torch on succeeds");
    CHECK(readi(pt0) == 900 && readi(pt1) == 900,
          "torch_0/1 staged at 900 mA at full brightness");
    CHECK(readi(ps0) == 1 && readi(ps1) == 1,
          "switch_0/1 enabled to actually light the torch");
    CHECK(readi(pf0) == 0 && readi(pf1) == 0,
          "flash channels cleared while torch active");
    CHECK(nv_flash_is_on() == 1 && nv_flash_channel() == NV_FLASH_CHANNEL_TORCH,
          "torch reported active");
    CHECK(nv_flash_level_get() == 7 && nv_flash_current_ma() == 900 &&
          nv_flash_brightness() == 255, "full brightness state exposed");

    /* External switch clear is reflected by is_on(). */
    writei(ps0, 0); writei(ps1, 0);
    CHECK(nv_flash_is_on() == 0, "is_on() reads live sysfs switch state");
    CHECK(nv_flash_torch_on() == 0, "torch can be re-enabled");

    CHECK(nv_flash_torch_set(1, 128) == 0, "half brightness applies");
    int expect = (900 * 4 + 3) / 7;
    CHECK(nv_flash_level_get() == 4 && readi(pt0) == expect &&
          readi(pt1) == expect && nv_flash_current_ma() == expect,
          "3-bit level 4 maps to ~514 mA on both torch LEDs");
    CHECK(readi(ps0) == 1 && readi(ps1) == 1,
          "brightness update re-enables switches");

    /* Thermal derating mirrors flashlight.rs update_thermal_limit(). */
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0/temp", root); writei(p, 65000);
    CHECK(nv_flash_poll() == 1, "poll detects temperature change");
    CHECK(nv_flash_thermal_limit() == 500 && nv_flash_temperature_c() == 65,
          "60..79 C derates to 500 mA");
    CHECK(readi(pt0) == 500 && readi(pt1) == 500 && readi(ps0) == 1,
          "active torch is reapplied at 500 mA without turning UI off");
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0/temp", root); writei(p, 85000);
    CHECK(nv_flash_poll() == 1 && nv_flash_thermal_limit() == 200 &&
          readi(pt0) == 200 && readi(pt1) == 200,
          ">=80 C derates to 200 mA");
    snprintf(p, sizeof(p), "%s/thermal/thermal_zone0/temp", root); writei(p, 55000);
    CHECK(nv_flash_poll() == 1 && nv_flash_thermal_limit() == 1000 &&
          readi(pt0) == expect && readi(pt1) == expect,
          "cooling restores requested 514 mA brightness");
    CHECK(nv_flash_torch_off() == 0 && nv_flash_is_on() == 0 &&
          readi(pt0) == 0 && readi(pt1) == 0 &&
          readi(ps0) == 0 && readi(ps1) == 0,
          "torch off disables switches and clears brightness");

    /* Flash strobe channel: flash_0/1 + switches, mutual exclusion. */
    nv_flash_torch_on();
    CHECK(nv_flash_flash_set(1, 255) == 0 &&
          nv_flash_channel() == NV_FLASH_CHANNEL_FLASH0 &&
          readi(pf0) == 1000 && readi(pf1) == 1000 &&
          readi(pt0) == 0 && readi(pt1) == 0 &&
          readi(ps0) == 1 && readi(ps1) == 1,
          "flash strobe uses flash channels capped by 1000 mA thermal table");
    CHECK(nv_flash_is_on() == 0, "torch query is false while flash active");
    CHECK(nv_flash_torch_on() == 0 && readi(pt0) == 900 &&
          readi(pf0) == 0 && nv_flash_channel() == NV_FLASH_CHANNEL_TORCH,
          "torch and flash are mutually exclusive");
    CHECK(nv_flash_off() == 0 && readi(pt0) == 0 && readi(pf0) == 0 &&
          readi(ps0) == 0 && readi(ps1) == 0 && nv_flash_channel() == -1,
          "nv_flash_off disables everything");

    /* Fallback white LED. */
    char wroot[256], wled[300], wthermal[300];
    mkroot(wroot, sizeof(wroot), "white");
    snprintf(wled, sizeof(wled), "%s/led", wroot);
    snprintf(wthermal, sizeof(wthermal), "%s/thermal", wroot);
    /* Remove torch/flash/switch dirs so only a white LED remains. */
    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "rm -rf '%s/led:torch_0' '%s/led:torch_1' '%s/led:flash_0' "
             "'%s/led:flash_1' '%s/led:switch_0' '%s/led:switch_1'",
             wled, wled, wled, wled, wled, wled);
    if (system(cmd) != 0) fails++;
    char wp[512];
    snprintf(wp, sizeof(wp), "%s/white", wled); mkdir(wp, 0755);
    snprintf(wp, sizeof(wp), "%s/white/brightness", wled); writei(wp, 0);
    snprintf(wp, sizeof(wp), "%s/white/max_brightness", wled); writei(wp, 255);
    nv_flash_paths_set(wled, wthermal);
    CHECK(nv_flash_init() == 0 && nv_flash_torch_on() == 0 &&
          nv_flash_is_on() == 1, "generic white LED fallback works");
    snprintf(wp, sizeof(wp), "%s/white/brightness", wled);
    CHECK(readi(wp) == 255, "white fallback full brightness");
    CHECK(nv_flash_torch_off() == 0 && readi(wp) == 0 &&
          nv_flash_is_on() == 0, "white fallback turns off");

    /* Missing hardware: fails cleanly and latches an open fault. */
    nv_flash_paths_set("/tmp/nonexistent-nova-flash-leds", "/tmp/nonexistent-tz");
    CHECK(nv_flash_init() == -1 && !nv_flash_available() &&
          nv_flash_torch_on() == -1 && nv_flash_is_on() == 0,
          "missing LED nodes reports unavailable and fails torch_on");
    int faults = nv_flash_take_faults();
    CHECK((faults & NV_FLASH_FAULT_OPEN) != 0 && nv_flash_faults() == 0,
          "fault bits latch and take_faults clears them");

    snprintf(cmd, sizeof(cmd), "rm -rf '%s' '%s'", root, wroot);
    if (system(cmd) != 0) fails++;
    printf(fails ? "%d FLASHLIGHT TEST(S) FAILED\n"
                 : "FLASHLIGHT_TEST_PASS\n", fails);
    return fails ? 1 : 0;
}
