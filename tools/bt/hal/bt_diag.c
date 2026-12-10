/* bt_diag - Bluetooth WCN3990 diagnostic CLI for NovaLinux / violet.
 *
 *   bt_diag status          adapter, rfkill and firmware state
 *   bt_diag scan            one discovery window (classic + LE)
 *   bt_diag pair MAC        connect and pair (Just Works)
 *   bt_diag devs            devices connected in this run
 *   bt_diag power on|off    rfkill + HCIDEVUP/DOWN
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qeaf_bt_hal.h"

static volatile sig_atomic_t stop;

static void on_signal(int s)
{
	(void)s;
	stop = 1;
	bt_hal_stop_scan();
}

static void on_device(const bt_device_t *d)
{
	printf("  %-17s rssi %4d  %-7s %s\n", d->address, d->rssi,
	       d->type ? "LE" : "Classic", d->name[0] ? d->name : "(no name)");
}

static void firmware_state(void)
{
	static const char *files[] = {
		"/lib/firmware/qca/crbtfw21.tlv",
		"/lib/firmware/qca/crnv21.bin",
	};
	for (int i = 0; i < 2; i++) {
		FILE *f = fopen(files[i], "rb");
		if (!f) {
			printf("  firmware %-36s MISSING\n", files[i]);
			continue;
		}
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fclose(f);
		printf("  firmware %-36s %ld bytes\n", files[i], sz);
	}
}

static void rfkill_state(void)
{
	for (int i = 0; i < 8; i++) {
		char path[80], type[32] = "", soft[8] = "", hard[8] = "";
		FILE *f;
		snprintf(path, sizeof(path), "/sys/class/rfkill/rfkill%d/type", i);
		if (!(f = fopen(path, "r")))
			continue;
		if (!fgets(type, sizeof(type), f))
			type[0] = 0;
		fclose(f);
		if (strncmp(type, "bluetooth", 9))
			continue;
		snprintf(path, sizeof(path), "/sys/class/rfkill/rfkill%d/soft", i);
		if ((f = fopen(path, "r"))) {
			if (!fgets(soft, sizeof(soft), f)) soft[0] = 0;
			fclose(f);
		}
		snprintf(path, sizeof(path), "/sys/class/rfkill/rfkill%d/hard", i);
		if ((f = fopen(path, "r"))) {
			if (!fgets(hard, sizeof(hard), f)) hard[0] = 0;
			fclose(f);
		}
		printf("  rfkill%d bluetooth soft=%s hard=%s\n", i,
		       soft[0] ? soft : "?", hard[0] ? hard : "?");
	}
}

static int cmd_status(void)
{
	printf("adapter hci0: %s\n",
	       access("/sys/class/bluetooth/hci0", F_OK) == 0 ? "present" : "absent");
	printf("uart /dev/ttyHS0: %s\n",
	       access("/dev/ttyHS0", F_OK) == 0 ? "present" : "absent");
	firmware_state();
	rfkill_state();
	if (bt_hal_init() == 0) {
		printf("HAL: initialised\n");
		bt_hal_cleanup();
	} else {
		printf("HAL: %s\n", bt_hal_last_error());
	}
	return 0;
}

static int cmd_power(const char *arg)
{
	if (bt_hal_init() != 0) {
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
		return 1;
	}
	int on = arg && !strcmp(arg, "on");
	if (bt_hal_set_power(on) != 0) {
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
		bt_hal_cleanup();
		return 1;
	}
	printf("power %s\n", on ? "on" : "off");
	bt_hal_cleanup();
	return 0;
}

static int cmd_scan(void)
{
	signal(SIGINT, on_signal);
	if (bt_hal_init() != 0) {
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
		return 1;
	}
	printf("scanning (Ctrl-C to stop) ...\n");
	int n = bt_hal_start_scan(on_device);
	if (n < 0)
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
	else
		printf("%d device(s)\n", n);
	bt_hal_cleanup();
	return n < 0 ? 1 : 0;
}

static int cmd_pair(const char *mac)
{
	if (!mac) {
		fprintf(stderr, "usage: bt_diag pair AA:BB:CC:DD:EE:FF\n");
		return 1;
	}
	if (bt_hal_init() != 0) {
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
		return 1;
	}
	printf("pairing with %s ...\n", mac);
	int rc = bt_hal_pair_and_connect(mac);
	if (rc == 0) {
		printf("paired and connected\n");
	} else {
		fprintf(stderr, "bt_diag: %s\n", bt_hal_last_error());
	}
	bt_hal_cleanup();
	return rc == 0 ? 0 : 1;
}

static int cmd_devs(void)
{
	bt_device_t devs[8];
	int n = bt_hal_get_connected_devices(devs, 8);
	for (int i = 0; i < n; i++)
		printf("  %-17s %s battery=%d\n", devs[i].address, devs[i].name,
		       devs[i].battery);
	printf("%d connected device(s)\n", n);
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "status";
	if (!strcmp(cmd, "status"))
		return cmd_status();
	if (!strcmp(cmd, "scan"))
		return cmd_scan();
	if (!strcmp(cmd, "pair"))
		return cmd_pair(argc > 2 ? argv[2] : NULL);
	if (!strcmp(cmd, "devs"))
		return cmd_devs();
	if (!strcmp(cmd, "power"))
		return cmd_power(argc > 2 ? argv[2] : "on");
	fprintf(stderr, "usage: bt_diag [status|scan|pair MAC|devs|power on|off]\n");
	return 1;
}
