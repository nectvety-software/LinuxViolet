/* Host test for the shared clipboard history sheet model. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nova-clip-history.h"
#include "nova-clipboard.h"

static int fails;

static void check(int cond, const char *what)
{
	if (cond) {
		printf("ok  %s\n", what);
	} else {
		printf("FAIL %s\n", what);
		fails++;
	}
}

int main(void)
{
	struct nv_cliph s;
	memset(&s, 0, sizeof(s));

	nv_clip_clear();
	int opened = nv_cliph_open(&s, 1080, 2340);
	check(opened == 0 && !s.open, "empty clipboard leaves the sheet closed");

	for (int i = 0; i < 8; i++) {
		char t[32];
		snprintf(t, sizeof(t), "entry %d", i);
		nv_clip_add_text(t);
	}
	opened = nv_cliph_open(&s, 1080, 2340);
	check(opened == 8, "open reports the clipboard size");
	check(s.open == 1, "sheet is open");
	check(s.rows == 6, "at most six rows are visible");
	check(s.first == 0, "newest entries come first");
	check(s.y + s.h == 2340, "sheet is anchored to the bottom edge");
	check(s.h <= 2340 / 2, "sheet never takes more than half the screen");

	int rx, ry;
	check(nv_cliph_row_rect(&s, 0, &rx, &ry) == 1, "row 0 has a rect");
	check(nv_cliph_hit(&s, rx + 40, ry + 4) == 0, "hit maps row 0 to entry 0");
	check(nv_cliph_hit(&s, rx + 40,
			   ry + s.row_h * 3 + 4) == 3, "hit maps row 3 to entry 3");
	check(nv_cliph_hit(&s, 40, 10) == -1, "tap above the sheet misses");

	char label[320];
	check(nv_cliph_row_label(&s, 0, label, sizeof(label)) == 0 &&
		      strstr(label, "entry 7") != NULL,
	      "row 0 shows the newest entry");

	int idx = -1;
	int what = nv_cliph_tap(&s, rx + 40, ry + s.row_h * 2 + 10, &idx);
	check(what == NV_CLIPH_PICK, "tap on a row picks it");
	check(idx == 2, "picked entry index is reported");
	check(!s.open, "picking closes the sheet");
	check(nv_clip_kind(0) == NV_CLIP_TEXT, "front entry is text");
	char front[4096];
	nv_clip_text(0, front, sizeof(front));
	check(strcmp(front, "entry 5") == 0, "picked entry moved to the front");
	check(nv_clip_take_request() == NV_CLIP_ACT_PASTE,
	      "picking queues a PASTE for the focused field");
	check(nv_clip_take_request() == 0, "the request is one-shot");

	nv_cliph_open(&s, 1080, 2340);
	what = nv_cliph_tap(&s, 20, 20, &idx);
	check(what == NV_CLIPH_CLOSE, "tap outside closes the sheet");
	check(idx == -1, "no entry is reported for a close");

	nv_clip_clear();
	check(nv_clip_count() == 0, "clipboard cleared");

	if (fails) {
		printf("CLIPHTEST FAILED (%d)\n", fails);
		return 1;
	}
	printf("CLIPHTEST OK\n");
	return 0;
}
