/* Dump the tail of the kernel ring buffer on NovaLinux, which ships no dmesg.
 *
 * usage: kmsg-dump [-n N] [substring]
 * Reads /dev/kmsg (root, CAP_SYSLOG) and prints the last N records whose text
 * contains the substring, if one is given.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_LINES 8192
#define LINE_MAX_LEN 4096

static char *ring[MAX_LINES];
static long count;

static void push(const char *line)
{
	free(ring[count % MAX_LINES]);
	ring[count % MAX_LINES] = strdup(line);
	count++;
}

int main(int argc, char **argv)
{
	int want = 200, i, matched = 0, printed = 0;
	const char *filter = NULL;
	char buf[LINE_MAX_LEN];
	ssize_t n;
	int fd;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n") && i + 1 < argc)
			want = atoi(argv[++i]);
		else
			filter = argv[i];
	}

	if (want < 1)
		want = 1;

	fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("open /dev/kmsg");
		return 1;
	}

	while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
		char *nl;
		buf[n] = 0;
		nl = strchr(buf, '\n');
		if (nl)
			*nl = 0;
		push(buf);
	}
	close(fd);

	for (i = 0; i < count; i++)
		if (!filter || strstr(ring[i], filter))
			matched++;

	for (i = 0; i < count; i++) {
		if (filter && !strstr(ring[i], filter))
			continue;
		if (matched - printed > want) {
			printed++;
			continue;
		}
		printf("%s\n", ring[i]);
	}

	return 0;
}
