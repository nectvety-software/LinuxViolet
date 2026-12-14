/* Host unit tests for NovaGesture Core.  Build (no device needed):
 *   gcc -O1 -o /tmp/test_gesture tools/ui-kit/test_gesture.c \
 *       tools/ui-kit/nova-gesture.c && /tmp/test_gesture
 */
#include "nova-gesture.h"

#include <stdio.h>
#include <string.h>

static int fails;

#define CHECK(cond, msg) do { \
    if(!(cond)) { printf("FAIL: %s\n", msg); fails++; } \
    else printf("ok:   %s\n", msg); \
} while(0)

/* Feed one complete touch: move from (x0,y0) to (x1,y1), then hold at the
 * end for `hold` ms before lifting. */
static int run(int x0, int y0, int x1, int y1, long long dur, long long hold)
{
	ng_begin(x0, y0, 1000, 1);
	for(int i = 1; i <= 10; i++)
		ng_move(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10,
			1000 + dur * i / 10);
	return ng_end(x1, y1, 1000 + dur + hold);
}

int main(void)
{
	ng_set_screen(1080, 2340);

	CHECK(run(540, 2300, 540, 1900, 200, 0) == NG_HOME,
	      "1. vuot duoi len nhanh -> Home");
	CHECK(run(540, 2300, 540, 1900, 200, 400) == NG_RECENTS,
	      "2. vuot duoi len va giu -> Recent Apps");
	CHECK(run(20, 1200, 300, 1200, 200, 0) == NG_BACK,
	      "3. canh trai sang phai -> Back");
	CHECK(run(1060, 1200, 780, 1200, 200, 0) == NG_BACK,
	      "4. canh phai sang trai -> Back");
	CHECK(run(20, 1200, 300, 1200, 200, 500) == NG_APP_SWITCH,
	      "5. canh + giu -> App Switching");
	CHECK(run(20, 1200, 80, 1200, 200, 0) == NG_CANCEL,
	      "6. canh nhung khong du nguong -> Cancel");
	CHECK(run(540, 1200, 540, 900, 200, 0) == NG_CANCEL,
	      "7. cuon noi dung -> khong kich hoat");
	CHECK(run(540, 1200, 900, 1200, 200, 0) == NG_CANCEL,
	      "8. vuot ngang trong ung dung -> khong bi chiem");
	CHECK(run(540, 60, 540, 400, 200, 0) == NG_NOTIF,
	      "top edge -> thong bao");

	int stable = 1;
	for(int i = 0; i < 50; i++)
		if(run(540, 2300, 540, 1900, 100, 0) != NG_HOME)
			stable = 0;
	CHECK(stable, "9. 50 lan cham lien tiep on dinh");

	ng_begin(540, 2300, 0, 1);
	ng_move(540, 1900, 100);
	int a = ng_end(540, 1900, 200);
	int b = ng_end(540, 1900, 300);
	CHECK(a == NG_HOME && b == NG_NONE, "khong kich hoat hai lan");

	ng_set_screen(2340, 1080);
	CHECK(run(2300, 540, 2000, 540, 200, 0) == NG_BACK,
	      "10. xoay ngang: canh phai cap nhat");
	ng_set_screen(1080, 2340);

	ng_begin(540, 2300, 0, 2);
	int mt = ng_end(540, 1900, 200);
	CHECK(mt == NG_CANCEL, "da ngon tay huy dieu huong");

	struct ng_config c;
	ng_config_defaults(&c);
	c.back = 0;
	if(ng_config_save(&c) == 0) {
		ng_reload_config();
		CHECK(run(20, 1200, 300, 1200, 200, 0) == NG_CANCEL,
		      "11. tat Back trong cau hinh");
		ng_config_defaults(&c);
		ng_config_save(&c);
		ng_reload_config();
	} else {
		printf("skip: khong ghi duoc /opt/state/gesture.conf\n");
	}

	CHECK(ng_progress() >= 0, "12. progress truy van duoc");

	printf(fails ? "%d TEST(S) FAILED\n" : "ALL TESTS PASSED\n", fails);
	return fails ? 1 : 0;
}
