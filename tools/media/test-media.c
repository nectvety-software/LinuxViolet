/* Host integration test for nova-media: two producers, active-session
 * arbitration, command routing, seek and teardown. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "nova-media.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int expect_cmd(struct nv_media *m, const char *want)
{
	char cmd[128] = "";
	for (int i = 0; i < 60; i++) {
		int r = nv_media_poll(m, cmd, sizeof(cmd));
		if (r == 1)
			return !strcmp(cmd, want);
		usleep(10000);
	}
	fprintf(stderr, "FAIL expected command %s, got %s\n", want, cmd);
	return 0;
}

int main(void)
{
	char snap[1024];

	struct nv_media *a = nv_media_open("test-a");
	CHECK(a != NULL);
	if (!a)
		return 1;
	CHECK(nv_media_meta(a, "title", "Song A") == 0);
	CHECK(nv_media_meta(a, "artist", "Artist A") == 0);
	CHECK(nv_media_num(a, "dur", 120000) == 0);
	CHECK(nv_media_actions(a, NV_MEDIA_ACT_PLAY | NV_MEDIA_ACT_PAUSE |
				  NV_MEDIA_ACT_NEXT | NV_MEDIA_ACT_PREV |
				  NV_MEDIA_ACT_SEEK | NV_MEDIA_ACT_CUSTOM) == 0);
	CHECK(nv_media_custom(a, "shuffle", "Shuffle") == 0);
	CHECK(nv_media_state(a, 1, 1000, 0) == 0);
	usleep(120000);

	CHECK(nv_media_get_snapshot(snap, sizeof(snap)) == 0);
	CHECK(strstr(snap, "SNAP\t") != NULL);
	CHECK(strstr(snap, "Song A") != NULL);
	CHECK(strstr(snap, "\tplay\t") != NULL);

	CHECK(nv_media_send_cmd("active", "toggle") == 0);
	CHECK(expect_cmd(a, "toggle"));

	CHECK(nv_media_send_cmd("active", "seek 45000") == 0);
	CHECK(expect_cmd(a, "seek 45000"));

	CHECK(nv_media_state(a, 0, 2000, 0) == 0);
	usleep(80000);
	CHECK(nv_media_get_snapshot(snap, sizeof(snap)) == 0);
	CHECK(strstr(snap, "\tpause\t") != NULL);

	struct nv_media *b = nv_media_open("test-b");
	CHECK(b != NULL);
	if (!b)
		return 1;
	CHECK(nv_media_meta(b, "title", "Song B") == 0);
	CHECK(nv_media_actions(b, NV_MEDIA_ACT_PLAY | NV_MEDIA_ACT_PAUSE |
				  NV_MEDIA_ACT_NEXT) == 0);
	CHECK(nv_media_state(b, 1, 0, 0) == 0);
	usleep(120000);
	CHECK(nv_media_get_snapshot(snap, sizeof(snap)) == 0);
	CHECK(strstr(snap, "Song B") != NULL);
	CHECK(strstr(snap, "test-b") != NULL);

	CHECK(nv_media_send_cmd("active", "next") == 0);
	CHECK(expect_cmd(b, "next"));
	char none[64] = "";
	CHECK(nv_media_poll(a, none, sizeof(none)) == 0);

	nv_media_close(b);
	usleep(120000);
	CHECK(nv_media_get_snapshot(snap, sizeof(snap)) == 0);
	CHECK(strstr(snap, "Song A") != NULL);

	CHECK(nv_media_send_cmd("active", "action shuffle") == 0);
	CHECK(expect_cmd(a, "action shuffle"));

	nv_media_close(a);
	usleep(120000);
	CHECK(nv_media_get_snapshot(snap, sizeof(snap)) == 0);
	CHECK(strstr(snap, "NONE") != NULL);

	if (failures) {
		fprintf(stderr, "nova-media test: %d failure(s)\n", failures);
		return 1;
	}
	printf("nova-media test: PASS\n");
	return 0;
}
