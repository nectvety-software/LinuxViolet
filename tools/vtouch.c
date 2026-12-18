/* vtouch - inject real touch events through /dev/uinput for gesture tests.
 *
 * Creates a virtual touchscreen, then executes commands written to
 * /tmp/vtouch, one per line:
 *
 *   swipe X0 Y0 X1 Y1 MS     move from (X0,Y0) to (X1,Y1) over MS ms
 *   swipehold X0 Y0 X1 Y1 MS HOLD
 *                           swipe over MS ms, then rest HOLD ms before lifting
 *                           (Recent Apps: bottom swipe up + hold >= 350 ms)
 *   tap X Y                 press and release at (X,Y)
 *
 * Coordinates are logical panel pixels, the same space nova-ui reports.
 * Keep it running while the target app runs so its input_scan sees the
 * device; the device disappears when this process exits.
 */
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int fd = -1;

static void emit(int type, int code, int val)
{
	struct input_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.code = code;
	ev.value = val;
	if (write(fd, &ev, sizeof(ev)) < 0) { }
}

static void syn(void) { emit(EV_SYN, SYN_REPORT, 0); }

static void touch_down(int x, int y)
{
	emit(EV_ABS, ABS_MT_SLOT, 0);
	emit(EV_ABS, ABS_MT_TRACKING_ID, 1);
	emit(EV_ABS, ABS_MT_POSITION_X, x);
	emit(EV_ABS, ABS_MT_POSITION_Y, y);
	emit(EV_ABS, ABS_MT_TOUCH_MAJOR, 5);
	emit(EV_KEY, BTN_TOUCH, 1);
	syn();
}

static void touch_move(int x, int y)
{
	emit(EV_ABS, ABS_MT_POSITION_X, x);
	emit(EV_ABS, ABS_MT_POSITION_Y, y);
	syn();
}

static void touch_up(void)
{
	emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
	emit(EV_KEY, BTN_TOUCH, 0);
	syn();
}

static int create_device(void)
{
	fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("open /dev/uinput");
		return -1;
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
	ioctl(fd, UI_SET_KEYBIT, 114);   /* KEY_VOLUMEDOWN */
	ioctl(fd, UI_SET_KEYBIT, 115);   /* KEY_VOLUMEUP */
	ioctl(fd, UI_SET_KEYBIT, 116);   /* KEY_POWER */

	struct uinput_user_dev dev;
	memset(&dev, 0, sizeof(dev));
	snprintf(dev.name, sizeof(dev.name), "NovaVirtualTouch");
	dev.id.bustype = BUS_VIRTUAL;
	dev.absmax[ABS_MT_POSITION_X] = 1079;
	dev.absmax[ABS_MT_POSITION_Y] = 2339;
	dev.absmax[ABS_MT_SLOT] = 1;
	dev.absmax[ABS_MT_TRACKING_ID] = 65535;
	dev.absmax[ABS_MT_TOUCH_MAJOR] = 10;
	if (write(fd, &dev, sizeof(dev)) < 0) { }
	if (ioctl(fd, UI_DEV_CREATE) < 0) {
		perror("UI_DEV_CREATE");
		return -1;
	}
	return 0;
}

int main(void)
{
	if (create_device() < 0)
		return 1;
	unlink("/tmp/vtouch");
	printf("vtouch ready\n");
	fflush(stdout);
	for (;;) {
		sleep(1);
		FILE *f = fopen("/tmp/vtouch", "r");
		if (!f)
			continue;
		char cmd[16] = "";
		int a = 0, b = 0, c = 0, d = 0, ms = 0, holdms = 0;
		int n = fscanf(f, "%15s %d %d %d %d %d %d",
			       cmd, &a, &b, &c, &d, &ms, &holdms);
		fclose(f);
		unlink("/tmp/vtouch");
		if (!strcmp(cmd, "swipe") && n == 6) {
			touch_down(a, b);
			int steps = ms / 10 > 0 ? ms / 10 : 1;
			for (int i = 1; i <= steps; i++) {
				usleep((useconds_t)ms * 1000 / steps);
				touch_move(a + (c - a) * i / steps,
					   b + (d - b) * i / steps);
			}
			touch_up();
			printf("swipe %d %d -> %d %d in %d ms\n", a, b, c, d, ms);
		} else if (!strcmp(cmd, "swipehold") && n == 7) {
			touch_down(a, b);
			int steps = ms / 10 > 0 ? ms / 10 : 1;
			for (int i = 1; i <= steps; i++) {
				usleep((useconds_t)ms * 1000 / steps);
				touch_move(a + (c - a) * i / steps,
					   b + (d - b) * i / steps);
			}
			if (holdms > 0)
				usleep((useconds_t)holdms * 1000);
			touch_up();
			printf("swipehold %d %d -> %d %d in %d+%d ms\n",
			       a, b, c, d, ms, holdms);
		} else if (!strcmp(cmd, "drag") && n == 6) {
			/* hold in place first (long press), then move: ms is the move
			 * time, the hold is fixed at 700 ms */
			touch_down(a, b);
			for (int i = 0; i < 70; i++) {
				usleep(10000);
				touch_move(a, b);
			}
			int steps = ms / 10 > 0 ? ms / 10 : 1;
			for (int i = 1; i <= steps; i++) {
				usleep((useconds_t)ms * 1000 / steps);
				touch_move(a + (c - a) * i / steps,
					   b + (d - b) * i / steps);
			}
			touch_up();
			printf("drag %d %d -> %d %d in %d ms\n", a, b, c, d, ms);
		} else if (!strcmp(cmd, "hold") && n >= 4) {
			/* press, keep the finger still, release: long press */
			touch_down(a, b);
			usleep((useconds_t)c * 1000);
			touch_up();
			printf("hold %d %d for %d ms\n", a, b, c);
		} else if (!strcmp(cmd, "tap") && n >= 3) {
			touch_down(a, b);
			usleep(60000);
			touch_up();
			printf("tap %d %d\n", a, b);
		} else if (!strcmp(cmd, "keydown") && n >= 2) {
			emit(EV_KEY, a, 1);
			syn();
			printf("keydown %d\n", a);
		} else if (!strcmp(cmd, "keyup") && n >= 2) {
			emit(EV_KEY, a, 0);
			syn();
			printf("keyup %d\n", a);
		} else {
			printf("bad command\n");
		}
		fflush(stdout);
	}
}
