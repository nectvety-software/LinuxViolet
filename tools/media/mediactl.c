/* mediactl: command-line controller for the nova-media session daemon.
 *
 *   mediactl status            active session snapshot
 *   mediactl list              every open session
 *   mediactl play|pause|toggle|next|prev
 *   mediactl seek <seconds>    seek the active session
 *   mediactl action <id>       invoke a custom action
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nova-media.h"

/* Split a tab/space-delimited protocol line, keeping empty fields. */
static int split_fields(char *line, char **f, int max)
{
	int n = 0;
	char *p = line;
	while (n < max && p) {
		char *t = strchr(p, '\t');
		if (t)
			*t = 0;
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		f[n++] = p;
		p = t ? t + 1 : NULL;
	}
	return n;
}

static void print_snapshot(const char *line)
{
	if (strncmp(line, "SNAP", 4)) {
		printf("no active media session\n");
		return;
	}
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", line);
	char *f[14];
	int n = split_fields(buf, f, 14);
	/* SNAP id app state title artist album pos dur bitmask csv art custom */
	if (n < 13) {
		printf("%s\n", line);
		return;
	}
	long pos = atol(f[7]) / 1000, dur = atol(f[8]) / 1000;
	printf("%s - %s\n", f[4], f[5]);
	printf("  app=%s session=%s state=%s\n", f[2], f[1], f[3]);
	printf("  %ld:%02ld / %ld:%02ld  actions=%s\n", pos / 60, pos % 60,
	       dur / 60, dur % 60, f[10]);
	if (f[12][0])
		printf("  custom=%s\n", f[12]);
	if (f[11][0] && strcmp(f[11], "0"))
		printf("  artwork=%s\n", f[11]);
}

static void print_session(const char *line)
{
	char buf[1024];
	char *f[6];
	if (strncmp(line, "SESSION", 7))
		return;
	snprintf(buf, sizeof(buf), "%s", line);
	int n = split_fields(buf, f, 6);
	if (n < 5)
		return;
	/* SESSION id app state title */
	printf("  %-3s %-14s %-7s %s\n", f[1], f[3], f[2], f[4]);
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "status";
	char line[1024];

	if (!strcmp(cmd, "status") || !strcmp(cmd, "get")) {
		if (nv_media_get_snapshot(line, sizeof(line)) < 0) {
			fprintf(stderr, "mediactl: daemon not reachable\n");
			return 1;
		}
		print_snapshot(line);
		return 0;
	}
	if (!strcmp(cmd, "list")) {
		char list[1024];
		if (nv_media_list(list, sizeof(list)) < 0) {
			fprintf(stderr, "mediactl: daemon not reachable\n");
			return 1;
		}
		if (!list[0]) {
			printf("no media sessions\n");
			return 0;
		}
		char *save = list;
		for (char *nl; (nl = strchr(save, '\n')) != NULL; save = nl + 1) {
			*nl = 0;
			print_session(save);
		}
		return 0;
	}
	if (!strcmp(cmd, "seek")) {
		if (argc < 3) {
			fprintf(stderr, "usage: mediactl seek <seconds>\n");
			return 2;
		}
		char req[64];
		snprintf(req, sizeof(req), "seek %ld", atol(argv[2]) * 1000);
		return nv_media_send_cmd("active", req) < 0 ? 1 : 0;
	}
	if (!strcmp(cmd, "action")) {
		if (argc < 3) {
			fprintf(stderr, "usage: mediactl action <id>\n");
			return 2;
		}
		char req[96];
		snprintf(req, sizeof(req), "action %s", argv[2]);
		return nv_media_send_cmd("active", req) < 0 ? 1 : 0;
	}
	if (!strcmp(cmd, "play") || !strcmp(cmd, "pause") || !strcmp(cmd, "toggle") ||
	    !strcmp(cmd, "next") || !strcmp(cmd, "prev"))
		return nv_media_send_cmd("active", cmd) < 0 ? 1 : 0;

	fprintf(stderr, "usage: mediactl status|list|play|pause|toggle|next|prev|seek <s>|action <id>\n");
	return 2;
}
