/* Host test for nv_clip_os — the glue an app adds to get the OS clipboard. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nova-clip-os.h"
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
	struct nv_clip_os os;
	struct nv_cp_toolbar tb;

	nv_clip_clear();
	nv_clip_os_init(&os);
	check(os.sheet.open == 0 && os.picked == -1, "init leaves everything closed");

	check(nv_clip_os_tick(&os) == 0, "no request, no action");

	/* The sheet needs entries; add a few through the public API. */
	for (int i = 0; i < 3; i++) {
		char t[24];
		snprintf(t, sizeof(t), "item %d", i);
		nv_clip_add_text(t);
	}

	/* An OS-wide request reaches the focused app. */
	nv_clip_request(NV_CLIP_ACT_PASTE);
	check(nv_clip_os_tick(&os) == NV_CLIP_ACT_PASTE, "tick consumes a PASTE");
	check(nv_clip_os_tick(&os) == 0, "the request is one-shot");

	/* Long press on the toolbar's Dán opens the sheet. */
	memset(&tb, 0, sizeof(tb));
	tb.visible = 1;
	tb.x = 100;
	tb.y = 200;
	tb.w = 400;
	tb.h = 80;
	tb.item_w = 100;
	tb.pad_x = 0;
	tb.count = 4;
	tb.actions[0] = NV_CP_ACTION_COPY;
	tb.actions[1] = NV_CP_ACTION_CUT;
	tb.actions[2] = NV_CP_ACTION_PASTE;
	tb.actions[3] = NV_CP_ACTION_SELECT_ALL;
	int paste_x = tb.x + 2 * tb.item_w + 10;
	check(nv_clip_os_long(&os, &tb, tb.x + 10, tb.y + 10, 1080, 2340) == 0,
	      "long press on Copy is left to the app");
	check(nv_clip_os_long(&os, &tb, paste_x, tb.y + 10, 1080, 2340) == 1,
	      "long press on Dán opens the sheet");
	check(os.sheet.open == 1, "sheet is open");

	/* While the sheet is open, requests wait for it to close. */
	nv_clip_request(NV_CLIP_ACT_COPY);
	check(nv_clip_os_tick(&os) == 0, "requests are deferred while the sheet is open");

	/* Tapping a row picks it and becomes the app's paste request. */
	check(nv_clip_os_tap(&os, 540, 2340 - 60) == 1, "tap is consumed by the sheet");
	check(os.picked >= 0, "the picked entry is reported");
	check(os.sheet.open == 0, "picking closes the sheet");
	char front[256];
	nv_clip_text(0, front, sizeof(front));
	check(strncmp(front, "item ", 5) == 0, "picked entry is now the front one");
	int act = nv_clip_os_tick(&os);
	check(act == NV_CLIP_ACT_PASTE, "picking queued a PASTE for the field");
	(void)act;

	/* A tap outside closes it without picking. */
	nv_clip_os_open(&os, 1080, 2340);
	check(nv_clip_os_tap(&os, 5, 5) == 1, "tap outside is consumed too");
	check(os.sheet.open == 0 && os.last_close == 1, "tap outside closes the sheet");
	check(os.picked == -1, "no entry reported for a close");

	nv_clip_clear();
	nv_clip_os_init(&os);
	check(nv_clip_os_open(&os, 1080, 2340) == 0, "empty clipboard keeps the sheet closed");

	if (fails) {
		printf("CLIPOSTEST FAILED (%d)\n", fails);
		return 1;
	}
	printf("CLIPOSTEST OK\n");
	return 0;
}
