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
	struct ng_config base;
	ng_config_defaults(&base);
	int cfg_ok = ng_config_save(&base) == 0;
	ng_reload_config();
	ng_set_screen(1080, 2340);

	/* Rule table thresholds derived from the live logical screen. */
	if (cfg_ok) {
		CHECK(ng_edge_width() == 90, "edge_width = 30dp -> 90px");
		CHECK(ng_top_height() == 150, "top_height = 50dp -> 150px");
		CHECK(ng_bottom_height() == 171, "bottom_height = 57dp -> 171px");
		CHECK(ng_commit_distance(NG_ZONE_LEFT) == 219, "swipe_threshold side = 73dp");
		CHECK(ng_commit_distance(NG_ZONE_RIGHT) == 219, "swipe_threshold side (right)");
		CHECK(ng_commit_distance(NG_ZONE_TOP) == 240, "swipe_threshold top = 80dp");
		CHECK(ng_commit_distance(NG_ZONE_BOTTOM) == 261, "swipe_threshold bottom = 87dp");
		CHECK(ng_hold_ms() == 350, "recent_hold_ms = 350");
	}
	CHECK(run(540, 2300, 540, 1900, 200, 0) == NG_HOME,
	      "1. vuot duoi len nhanh -> Home");
	CHECK(run(540, 2300, 540, 1900, 200, 400) == NG_RECENTS,
	      "2. vuot duoi len va giu 350ms -> Recent Apps");
	CHECK(run(540, 2300, 540, 1900, 1000, 0) == NG_HOME,
	      "2b. vuot cham lien tuc khong dung -> Home (khong phai Recents)");
	CHECK(run(540, 2300, 350, 2300, 200, 0) == NG_NEXT_APP,
	      "2c. vuot ngang trai tren thanh day -> Next app");
	CHECK(run(540, 2300, 730, 2300, 200, 0) == NG_PREV_APP,
	      "2d. vuot ngang phai tren thanh day -> Prev app");
	CHECK(run(20, 1200, 300, 1200, 200, 0) == NG_BACK,
	      "3. canh trai sang phai -> Back");
	CHECK(run(1060, 1200, 780, 1200, 200, 0) == NG_BACK,
	      "4. canh phai sang trai -> Back");
	CHECK(run(20, 1200, 300, 1200, 200, 500) == NG_BACK,
	      "5. canh + giu van la Back (khong chiem Recent Apps)");
	CHECK(run(20, 1200, 80, 1200, 200, 0) == NG_CANCEL,
	      "6. canh nhung khong du nguong -> Cancel");
	CHECK(run(540, 1200, 540, 900, 200, 0) == NG_CANCEL,
	      "7. cuon doc giua man hinh -> khong kich hoat");
	CHECK(run(540, 1200, 900, 1200, 200, 0) == NG_CANCEL,
	      "8. vuot ngang giua man hinh -> app/page xu ly, khong Back");
	CHECK(run(540, 60, 540, 400, 200, 0) == NG_NOTIF,
	      "top edge -> Control Center");

	/* Live Recent Apps fires while the finger is still held after crossing. */
	ng_begin(540, 2300, 0, 1);
	for (int i = 1; i <= 10; i++)
		ng_move(540, 2300 - 40 * i, 20 * i);
	CHECK(ng_peek(300) != NG_RECENTS, "live: 100ms hold chua phai Recents");
	CHECK(ng_peek(560) == NG_RECENTS, "live: giu 350ms -> Recents truoc khi nha");
	CHECK(ng_end(540, 1900, 570) == NG_RECENTS, "live: nha sau hold van Recents");

	/* A hold on this panel jitters by tens of pixels; that used to reset the
	 * hold clock and fall back to Home.  The hold must survive the jitter. */
	ng_begin(540, 2300, 0, 1);
	for (int i = 1; i <= 10; i++)
		ng_move(540, 2300 - 40 * i, 20 * i);
	for (int i = 0; i < 6; i++)
		ng_move(540 + (i % 2 ? 16 : -16), 1900 + (i % 3 ? 16 : -16),
			150 + 60 * i);
	CHECK(ng_end(540, 1900, 560) == NG_RECENTS,
	      "2e. giu 350ms co rung tay nhe van la Recent Apps");

	/* Some panels report a jumped position on release; that must not turn the
	 * hold back into Home. */
	ng_begin(540, 2300, 0, 1);
	for (int i = 1; i <= 10; i++)
		ng_move(540, 2300 - 40 * i, 20 * i);
	CHECK(ng_end(540, 2340, 560) == NG_RECENTS,
	      "2g. nha tay bi nhay toa do van la Recent Apps");

	/* A slow drag that keeps travelling past the threshold stays Home. */
	ng_begin(540, 2300, 0, 1);
	for (int i = 1; i <= 40; i++)
		ng_move(540, 2300 - 12 * i, 20 * i);
	CHECK(ng_end(540, 1820, 900) == NG_HOME,
	      "2f. keo cham lien tuc qua nguong van la Home");

	/* Quick release right past threshold is still Home/Back, not Recents. */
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

	/* Rotation: geometry and all edges must swap to the logical 2340x1080
	 * display; any in-flight gesture is cancelled when the size changes. */
	ng_begin(540, 1900, 1000, 1);
	ng_move(540, 1700, 1100);
	ng_set_screen(2340, 1080);
	CHECK(ng_end(20, 540, 1200) == NG_NONE, "xoay: huy gesture dang do dang");
	CHECK(ng_edge_width() == 90 && ng_top_height() == 150 &&
	      ng_bottom_height() == 171, "xoay: kich thuoc vung bien cap nhat");
	CHECK(run(20, 540, 300, 540, 200, 0) == NG_BACK,
	      "10a. xoay ngang: canh trai -> Back");
	CHECK(run(2320, 540, 2040, 540, 200, 0) == NG_BACK,
	      "10b. xoay ngang: canh phai -> Back");
	CHECK(run(1170, 1050, 1170, 700, 200, 0) == NG_HOME,
	      "10c. xoay ngang: vuot duoi len -> Home");
	CHECK(run(1170, 1050, 1170, 700, 200, 400) == NG_RECENTS,
	      "10d. xoay ngang: vuot duoi + giu -> Recents");
	CHECK(run(1170, 60, 1170, 400, 200, 0) == NG_NOTIF,
	      "10e. xoay ngang: vuot tren xuong -> Control Center");
	CHECK(run(1170, 540, 1170, 240, 200, 0) == NG_CANCEL,
	      "10f. xoay ngang: cuon doc giua -> app xu ly");
	CHECK(run(1170, 540, 1500, 540, 200, 0) == NG_CANCEL,
	      "10g. xoay ngang: vuot ngang giua -> app/page xu ly");
	ng_set_screen(1080, 2340);

	ng_begin(540, 2300, 0, 2);
	int mt = ng_end(540, 1900, 200);
	CHECK(mt == NG_CANCEL, "da ngon tay huy dieu huong");

	struct ng_config c;
	ng_config_defaults(&c);
	c.back = 0;
	if(cfg_ok) {
		ng_config_save(&c);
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
