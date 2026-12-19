#include "nova_drives.h"

#include <stdio.h>
#include <string.h>

static int fails;

#define CHECK(cond, msg) do { if (!(cond)) { \
    fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); fails++; } } while (0)

int main(void)
{
    char buf[8192];
    qeaf_drive_info_t info;

    CHECK(nova_drives_version() == 1, "version");

    const qeaf_drives_api_v1 *api = qeaf_drives_api();
    CHECK(api != NULL, "qeaf_drives_api non-null");
    if (api) {
        CHECK(api->size == sizeof(*api), "qeaf api size");
        CHECK(api->abi_version == 1u, "qeaf api version");
        CHECK(api->count != NULL && api->info != NULL && api->report != NULL,
              "qeaf callbacks");
        if (api->count) {
            CHECK(api->count() == 27u, "27 features");
        }
        if (api->info) {
            memset(&info, 0, sizeof(info));
            CHECK(api->info(0, &info) == 0 && info.name[0] != 0, "info(0)");
            CHECK(api->info(27, &info) == -1, "info out of range");
            CHECK(api->info(0, NULL) == -1, "info null");
        }
        if (api->report) {
            int n = api->report(buf, sizeof(buf));
            CHECK(n > 0 && strstr(buf, "screen") != NULL, "report text");
        }
    }

    CHECK(nova_drives_hal_json(buf, sizeof(buf)) > 0 &&
          strstr(buf, "\"count\":27") != NULL, "hal json");

    CHECK(nova_drives_fw_manifest(buf, sizeof(buf)) > 0 &&
          strstr(buf, "adsp.mdt") != NULL, "fw manifest");

    uint8_t bd[64];
    memset(bd, 0, sizeof(bd));
    bd[0] = 0x01; bd[1] = 0x00; bd[2] = 0x04; bd[3] = 0x04;
    CHECK(nova_drives_fw_inspect(bd, sizeof(bd), buf, sizeof(buf)) > 0 &&
          strstr(buf, "bdwlan") != NULL, "fw inspect bdwlan");

    const char *nmea =
        "$GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*59";
    CHECK(nova_drives_gnss_parse(nmea, buf, sizeof(buf)) > 0 &&
          strstr(buf, "\"has_fix\":true") != NULL &&
          strstr(buf, "\"satellites\":8") != NULL, "gnss parse");

    const uint8_t sms_pdu[] = {
        0x00, 0x04, 0x0b, 0x91, 0x48, 0x19, 0x32, 0x54, 0x76, 0xf8,
        0x00, 0x00, 0x41, 0x60, 0x10, 0x21, 0x00, 0x70, 0x12, 0x05,
        0xe8, 0x32, 0x9b, 0xfd, 0x06,
    };
    CHECK(nova_drives_sms_decode(sms_pdu, sizeof(sms_pdu), buf, sizeof(buf)) > 0 &&
          strstr(buf, "\"sender\":\"+84912345678\"") != NULL &&
          strstr(buf, "\"text\":\"hello\"") != NULL, "sms decode");

    uint8_t pdu_out[128];
    int sn = nova_drives_sms_encode("+84912345678", "hello", 7,
                                    pdu_out, sizeof(pdu_out));
    CHECK(sn > 10 && pdu_out[1] == 0x11 && pdu_out[2] == 7, "sms encode");

    uint32_t edges[140];
    int en = nova_drives_ir_encode(0, 0x04, 0x08, 0, edges, 140);
    CHECK(en > 60 && edges[0] == 9000 && edges[1] == 4500, "ir encode");

    int32_t soc = 0;
    uint8_t pct = 0;
    CHECK(nova_drives_battery_estimate(4000, -300, 1000, 4000, &soc, &pct) == 0 &&
          pct > 0 && pct <= 100, "battery estimate");

    int32_t degrees = -1;
    char name[16];
    CHECK(nova_drives_rotation_decide(900, 0, 1, &degrees, name, sizeof(name)) == 0 &&
          degrees == 90 && strcmp(name, "landscape") == 0, "rotation");
    CHECK(nova_drives_rotation_decide(900, 0, 0, &degrees, name, sizeof(name)) == 0 &&
          degrees == 0 && strcmp(name, "portrait") == 0, "rotation manual");

    uint32_t khz = 0;
    CHECK(nova_drives_cpufreq_pick(1, 1500000, &khz) == 0 && khz == 1363200,
          "cpufreq pick");

    CHECK(nova_drives_charger_jeita(25, "dcp", buf, sizeof(buf)) > 0 &&
          strstr(buf, "\"jeita\":\"normal\"") != NULL &&
          strstr(buf, "\"default_input_ma\":3000") != NULL, "charger policy");

    const uint8_t qmi[] = {
        0x00, 0x03, 0x00, 0x26, 0x00, 0x07, 0x00,
        0x01, 0x04, 0x00, 0x07, 0x00, 0x00, 0x00,
    };
    CHECK(nova_drives_qmi_inspect(qmi, sizeof(qmi), buf, sizeof(buf)) > 0 &&
          strstr(buf, "\"message_id\":38") != NULL &&
          strstr(buf, "\"kind\":1") != NULL, "qmi inspect");

    if (fails == 0) {
        puts("FFI_SMOKE_PASS");
        return 0;
    }
    fprintf(stderr, "FFI_SMOKE_FAIL failures=%d\n", fails);
    return 1;
}
