/* Inject a bottom-edge swipe-up through /dev/uinput to exercise the real
 * NovaUI touch path on a device without touching the panel. */
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fd;

static void emit(int type, int code, int val)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = val;
    write(fd, &ev, sizeof(ev));
}

static void syn(void) { emit(EV_SYN, SYN_REPORT, 0); }

static void create_device(void)
{
    fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/uinput");
        return;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_SLOT);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);

    struct uinput_user_dev uidev;
    memset(&uidev, 0, sizeof(uidev));
    snprintf(uidev.name, UINPUT_MAX_NAME_SIZE, "NVTEST Touch");
    uidev.id.bustype = BUS_I2C;
    uidev.id.vendor = 0x1234;
    uidev.id.product = 0x5678;
    uidev.id.version = 1;
    uidev.absmin[ABS_MT_POSITION_X] = 0;
    uidev.absmax[ABS_MT_POSITION_X] = 1079;
    uidev.absmin[ABS_MT_POSITION_Y] = 0;
    uidev.absmax[ABS_MT_POSITION_Y] = 2339;
    write(fd, &uidev, sizeof(uidev));
    ioctl(fd, UI_DEV_CREATE);
}

static void swipe_up(void)
{
    /* one finger from the bottom strip straight up past the commit distance */
    emit(EV_ABS, ABS_MT_SLOT, 0);
    emit(EV_ABS, ABS_MT_TRACKING_ID, 1);
    emit(EV_ABS, ABS_MT_POSITION_X, 540);
    emit(EV_ABS, ABS_MT_POSITION_Y, 2250);
    syn();
    emit(EV_KEY, BTN_TOUCH, 1);
    syn();
    for (int i = 1; i <= 12; i++) {
        emit(EV_ABS, ABS_MT_POSITION_Y, 2250 - i * 40);
        syn();
        usleep(15000);
    }
    emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
    syn();
    emit(EV_KEY, BTN_TOUCH, 0);
    syn();
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 3;
    create_device();
    if (fd < 0)
        return 1;
    usleep(4000000);
    int gap = argc > 2 ? atoi(argv[2]) : 6000;
    for (int r = 0; r < rounds; r++) {
        swipe_up();
        usleep(gap * 1000);
    }
    sleep(20);
    return 0;
}
