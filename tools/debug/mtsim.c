/* Multi-touch injector for device tests: creates a virtual MT-B panel on
 * /dev/uinput, waits until /tmp/mtsim.go appears, then taps two fingers at
 * once (finger 0 at x1,y1 and finger 1 at x2,y2), releases, and exits. */
#include <linux/uinput.h>
#include <linux/input.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

static int fd;

static void emit(int type, int code, int val)
{
	struct input_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = (unsigned short)type;
	ev.code = (unsigned short)code;
	ev.value = val;
	write(fd, &ev, sizeof(ev));
}

static void syn(void) { emit(EV_SYN, SYN_REPORT, 0); }

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: mtsim x1 y1 [x2 y2]\n");
		return 1;
	}
	int x1 = atoi(argv[1]), y1 = atoi(argv[2]);
	int two = argc >= 5;
	int x2 = two ? atoi(argv[3]) : 0;
	int y2 = two ? atoi(argv[4]) : 0;

	fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("uinput");
		return 1;
	}
	ioctl(fd, UI_SET_EVBIT, EV_ABS);
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	ioctl(fd, UI_SET_EVBIT, EV_SYN);
	ioctl(fd, UI_SET_ABSBIT, ABS_MT_SLOT);
	ioctl(fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID);
	ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);
	ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);
	ioctl(fd, UI_SET_ABSBIT, ABS_MT_TOUCH_MAJOR);
	ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);

	struct uinput_user_dev uidev;
	memset(&uidev, 0, sizeof(uidev));
	snprintf(uidev.name, UINPUT_MAX_NAME_SIZE, "NovaTouchSim");
	uidev.id.bustype = BUS_VIRTUAL;
	uidev.id.vendor = 0x1234;
	uidev.id.product = 0x5678;
	uidev.id.version = 1;
	uidev.absmin[ABS_MT_POSITION_X] = 0;
	uidev.absmax[ABS_MT_POSITION_X] = 1079;
	uidev.absmin[ABS_MT_POSITION_Y] = 0;
	uidev.absmax[ABS_MT_POSITION_Y] = 2339;
	uidev.absmin[ABS_MT_SLOT] = 0;
	uidev.absmax[ABS_MT_SLOT] = 9;
	uidev.absmin[ABS_MT_TRACKING_ID] = 0;
	uidev.absmax[ABS_MT_TRACKING_ID] = 65535;
	uidev.absmin[ABS_MT_TOUCH_MAJOR] = 0;
	uidev.absmax[ABS_MT_TOUCH_MAJOR] = 255;
	if (write(fd, &uidev, sizeof(uidev)) != (ssize_t)sizeof(uidev)) {
		perror("write uidev");
		return 1;
	}
	if (ioctl(fd, UI_DEV_CREATE)) {
		perror("UI_DEV_CREATE");
		return 1;
	}

	/* Arm: the caller restarts the shell so it scans this device, opens
	 * the screen under test, then creates /tmp/mtsim.go. */
	for (int i = 0; i < 1200; i++) {
		if (access("/tmp/mtsim.go", F_OK) == 0)
			break;
		usleep(50000);
	}
	unlink("/tmp/mtsim.go");
	usleep(150000);

	emit(EV_ABS, ABS_MT_SLOT, 0);
	emit(EV_ABS, ABS_MT_TRACKING_ID, 1001);
	emit(EV_ABS, ABS_MT_POSITION_X, x1);
	emit(EV_ABS, ABS_MT_POSITION_Y, y1);
	emit(EV_KEY, BTN_TOUCH, 1);
	syn();
	usleep(30000);

	if (two) {
		emit(EV_ABS, ABS_MT_SLOT, 1);
		emit(EV_ABS, ABS_MT_TRACKING_ID, 1002);
		emit(EV_ABS, ABS_MT_POSITION_X, x2);
		emit(EV_ABS, ABS_MT_POSITION_Y, y2);
		syn();
		usleep(80000);
	}

	emit(EV_ABS, ABS_MT_SLOT, 0);
	emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
	syn();
	usleep(20000);

	if (two) {
		emit(EV_ABS, ABS_MT_SLOT, 1);
		emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
	}
	emit(EV_KEY, BTN_TOUCH, 0);
	syn();

	sleep(1);
	ioctl(fd, UI_DEV_DESTROY);
	close(fd);
	return 0;
}
