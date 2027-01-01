/* nova-fptouch — rung nhẹ khi có ngón tay chạm cảm biến vân tay.
 *
 * The FPC1020 driver only wires the IRQ (GPIO 93) and its level; the kernel
 * counts every edge in /proc/interrupts ("msmgpio-dc 93 Edge soc:fpc1020").
 * Poll that counter and pulse the qpnp vibrator on each new touch, so the
 * sensor feels alive even before capture/matching exists.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IRQ_NAME "soc:fpc1020"
#define HAPTICS  "/opt/state/haptics"
#define VIB_DUR  "/sys/class/leds/vibrator/duration"
#define VIB_ACT  "/sys/class/leds/vibrator/activate"

static long irq_count(void)
{
	FILE *f = fopen("/proc/interrupts", "r");
	if (!f)
		return -1;
	char line[512];
	long v = -1;
	while (fgets(line, sizeof(line), f)) {
		if (!strstr(line, IRQ_NAME))
			continue;
		char *colon = strchr(line, ':');
		v = colon ? strtol(colon + 1, NULL, 10) : -1;
		break;
	}
	fclose(f);
	return v;
}

static int write_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return -1;
	ssize_t n = write(fd, s, strlen(s));
	close(fd);
	return n == (ssize_t)strlen(s) ? 0 : -1;
}

static void vibrate(int ms)
{
	char b[16];
	snprintf(b, sizeof(b), "%d", ms);
	if (write_str(VIB_DUR, b) == 0)
		write_str(VIB_ACT, "1");
}

static int haptics_on(void)
{
	FILE *f = fopen(HAPTICS, "r");
	if (!f)
		return 1;
	int v = 1;
	if (fscanf(f, "%d", &v) != 1)
		v = 1;
	fclose(f);
	return v != 0;
}

int main(int argc, char **argv)
{
	int ms = argc > 1 ? atoi(argv[1]) : 30;
	if (ms < 10)
		ms = 10;
	long last = irq_count();
	for (;;) {
		usleep(80000);
		long now = irq_count();
		if (now < 0)
			continue;
		if (now > last && haptics_on()) {
			fprintf(stderr, "touch (%ld)\n", now);
			vibrate(ms);
		}
		if (now != last)
			last = now;
	}
}
