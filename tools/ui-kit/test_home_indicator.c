/* Host unit tests for the NovaLinux Home Indicator library.
 *   gcc -O1 -Wall -Wextra -o /tmp/test_hi \
 *       tools/ui-kit/test_home_indicator.c tools/ui-kit/nova-home-indicator.c -lm
 */
#include "nova-home-indicator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } \
    else printf("ok:   %s\n", msg); \
} while (0)

static nv_hi_gesture_t G;

static int begin(int x, int y, long long t)
{
    return nv_hi_touch_down(&G, x, y, t, 1080, 2340);
}
static void move_to(int x, int y, long long t)
{
    nv_hi_touch_move(&G, x, y, t);
}
static int up_at(int x, int y, long long t)
{
    return nv_hi_touch_up(&G, x, y, t);
}

int main(void)
{
    nv_hi_config_t cfg;
    nv_hi_metrics_t m;
    nv_hi_config_default(&cfg);
    nv_hi_metrics(&cfg, 1080, 2340, &m);

    CHECK(m.unit == 3, "screen unit = 1080/360 = 3");
    CHECK(m.bar_w == 402 && m.bar_h == 15, "bar 134x5dp = 402x15px");
    CHECK(m.bar_x == (1080 - 402) / 2 && m.bar_y == 2340 - 24 - 15,
          "bar centered near bottom (8dp margin)");
    CHECK(m.safe_bottom == 72 && m.content_bottom == 2268,
          "safe area bottom inset = 24dp = 72px");
    CHECK(m.gesture_inset == 171 && m.gesture_top == 2169,
          "gesture inset = 57dp = 171px");
    CHECK(m.commit == 261, "vertical commit = 87dp = 261px");
    CHECK(m.horizontal_slop == 108, "horizontal slop = 36dp = 108px");
    CHECK(nv_hi_default_safe_bottom(1080, 2340) == 72,
          "default safe bottom helper");
    CHECK(nv_hi_default_content_bottom(1080, 2340) == 2268,
          "default content bottom helper");
    CHECK(nv_hi_in_gesture_zone(&cfg, 540, 2300, 1080, 2340),
          "bottom point is inside gesture inset");
    CHECK(!nv_hi_in_gesture_zone(&cfg, 540, 1200, 1080, 2340),
          "middle point is outside gesture inset");
    CHECK(nv_hi_in_bar_rect(&cfg, 540, m.bar_y + 2, 1080, 2340),
          "bar centre is inside bar rect");

    /* Landscape rotation: geometry follows the live logical size. */
    nv_hi_metrics(&cfg, 2340, 1080, &m);
    CHECK(m.bar_w == 402 && m.bar_h == 15 && m.bar_y == 1080 - 24 - 15,
          "landscape bar geometry matches short-edge dp");
    CHECK(m.gesture_inset == 171 && m.gesture_top == 909,
          "landscape gesture inset follows bottom edge");

    /* Visual overlay: XRGB + RGB565, auto contrast on light/dark content. */
    int W = 1080, H = 2340;
    uint32_t *xrgb = (uint32_t *)malloc((size_t)W * H * 4);
    CHECK(xrgb != NULL, "alloc XRGB canvas");
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) xrgb[(size_t)y * W + x] = 0xFF101418;
    int rc = nv_hi_draw_fb(xrgb, W, H, W * 4, 0, &cfg);
    CHECK(rc == 0, "nv_hi_draw_fb XRGB succeeds");
    uint32_t centre = xrgb[(size_t)(H - 24 - 15 + 7) * W + W / 2];
    CHECK(((centre >> 16) & 0xFF) > 150 && (centre & 0xFF) > 150,
          "dark background gets light pill");
    uint32_t corner = xrgb[(size_t)(H - 24 - 15 + 1) * W + (W - 402) / 2 + 1];
    CHECK(corner == 0xFF101418, "outside rounded pill unchanged");
    /* Light background -> dark pill. */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) xrgb[(size_t)y * W + x] = 0xFFF4F4F4;
    nv_hi_draw_fb(xrgb, W, H, W * 4, 0, &cfg);
    centre = xrgb[(size_t)(H - 24 - 15 + 7) * W + W / 2];
    CHECK(((centre >> 16) & 0xFF) < 140, "light background gets dark pill");

    uint16_t *rgb565 = (uint16_t *)malloc((size_t)W * H * 2);
    CHECK(rgb565 != NULL, "alloc RGB565 canvas");
    for (size_t i = 0; i < (size_t)W * H; i++) rgb565[i] = 0x0000;
    rc = nv_hi_draw_fb(rgb565, W, H, W * 2, 1, &cfg);
    CHECK(rc == 0, "nv_hi_draw_fb RGB565 succeeds");
    uint16_t c565 = rgb565[(size_t)(H - 24 - 15 + 7) * W + W / 2];
    CHECK(((c565 >> 11) & 0x1F) > 20, "RGB565 dark bg gets light pill");
    free(xrgb);
    free(rgb565);

    /* Input arbitration: outside bottom inset belongs to the app. */
    nv_hi_gesture_init(&G, &cfg);
    CHECK(begin(540, 1200, 1000) == NV_HI_CLAIM_APP,
          "touch in content is app-owned");
    CHECK(up_at(540, 1200, 1050) == NV_HI_ACTION_NONE,
          "app touch produces no system action");

    /* Touch-down in bottom inset -> system candidate, claim only past slop. */
    CHECK(begin(540, 2300, 1000) == NV_HI_CLAIM_SYSTEM,
          "bottom touch returns SYSTEM claim");
    move_to(540, 2290, 1010);
    CHECK(!nv_hi_claimed(&G), "movement below touch slop not claimed yet");
    move_to(540, 2200, 1020);
    CHECK(nv_hi_claimed(&G) && nv_hi_axis(&G) == 1,
          "vertical move past slop claims system and locks vertical axis");
    CHECK(nv_hi_blocks_content(&G), "vertical claim blocks list scrolling");

    /* Quick upward swipe -> Home. */
    move_to(540, 2000, 1100);
    CHECK(nv_hi_crossed(&G), "swipe past commit marks crossed");
    CHECK(nv_hi_peek(&G, 1200) == NV_HI_ACTION_NONE,
          "short pause before hold is not Recents");
    CHECK(up_at(540, 2000, 1250) == NV_HI_ACTION_HOME,
          "quick upward swipe -> HOME");

    /* Up and hold -> Recents live via peek, release keeps Recents. */
    CHECK(begin(540, 2300, 2000) == NV_HI_CLAIM_SYSTEM,
          "second swipe starts");
    move_to(540, 2000, 2100);
    CHECK(nv_hi_peek(&G, 2200) == NV_HI_ACTION_NONE,
          "100ms hold not Recents");
    CHECK(nv_hi_peek(&G, 2450) == NV_HI_ACTION_RECENTS,
          "hold >=350ms fires Recents live");
    CHECK(nv_hi_holding(&G, 2450), "holding query true");
    CHECK(up_at(540, 2000, 2500) == NV_HI_ACTION_RECENTS,
          "release after hold stays Recents");

    /* Slow continuous drag (no stationary hold) -> Home. */
    CHECK(begin(540, 2300, 3000) == NV_HI_CLAIM_SYSTEM, "slow drag starts");
    for (int i = 1; i <= 10; i++)
        move_to(540, 2300 - 35 * i, 3000 + 100 * i);
    CHECK(up_at(540, 1950, 4100) == NV_HI_ACTION_HOME,
          "slow continuous drag -> HOME, not Recents");

    /* Dense jitter around a parked finger must not reset the hold clock:
     * each alternating sample exceeds hold_slop on its own, but the whole
     * window stays inside the box, so the hold still fires Recents. */
    CHECK(begin(540, 2300, 3500) == NV_HI_CLAIM_SYSTEM, "jitter hold starts");
    move_to(540, 1900, 3600);              /* crosses commit */
    for (int i = 1; i <= 12; i++)
        move_to(540 + (i % 2 ? 15 : -15), 1700 + (i % 2 ? 20 : -20),
                3600 + 30 * i);
    CHECK(nv_hi_peek(&G, 4020) == NV_HI_ACTION_RECENTS,
          "dense jitter inside the hold box still fires Recents");
    CHECK(up_at(540, 1700, 4050) == NV_HI_ACTION_RECENTS,
          "release after jittered hold stays Recents");

    /* ... but a continuous drag that keeps leaving the box stays Home. */
    CHECK(begin(540, 2300, 4500) == NV_HI_CLAIM_SYSTEM, "steady drag starts");
    move_to(540, 1900, 4600);
    for (int i = 1; i <= 12; i++)
        move_to(540, 1700 - 20 * i, 4600 + 30 * i);
    CHECK(up_at(540, 1460, 5000) == NV_HI_ACTION_HOME,
          "continuous upward drag is Home, not Recents");

    /* Horizontal swipes along the bar -> next/prev app. */
    CHECK(begin(540, 2300, 5000) == NV_HI_CLAIM_SYSTEM,
          "horizontal bar swipe starts");
    move_to(470, 2300, 5040);
    move_to(350, 2300, 5100);
    CHECK(nv_hi_claimed(&G) && nv_hi_axis(&G) == 2,
          "left bar swipe locks horizontal and claims system");
    CHECK(up_at(350, 2300, 5200) == NV_HI_ACTION_NEXT_APP,
          "swipe left along bar -> NEXT_APP");
    CHECK(nv_hi_action_is_app_switch(NV_HI_ACTION_NEXT_APP) &&
          nv_hi_action_is_app_switch(NV_HI_ACTION_PREV_APP),
          "app switch action classifier");

    CHECK(begin(540, 2300, 6000) == NV_HI_CLAIM_SYSTEM,
          "right bar swipe starts");
    move_to(620, 2300, 6040);
    move_to(760, 2300, 6100);
    CHECK(up_at(760, 2300, 6200) == NV_HI_ACTION_PREV_APP,
          "swipe right along bar -> PREV_APP");

    /* Reversing back below commit cancels; diagonal vertical stays vertical. */
    CHECK(begin(540, 2300, 7000) == NV_HI_CLAIM_SYSTEM, "reverse starts");
    move_to(540, 1900, 7100);
    move_to(540, 2150, 7200);
    CHECK(up_at(540, 2150, 7300) == NV_HI_ACTION_CANCEL,
          "reversing back cancels Home gesture");
    CHECK(begin(540, 2300, 8000) == NV_HI_CLAIM_SYSTEM, "diagonal starts");
    move_to(500, 2000, 8100);
    CHECK(nv_hi_axis(&G) == 1, "vertical-dominant diagonal locks vertical");
    CHECK(up_at(500, 2000, 8200) == NV_HI_ACTION_HOME,
          "diagonal upward swipe -> HOME");

    /* Touches outside the bottom inset never claim even on long drags. */
    CHECK(begin(540, 1800, 9000) == NV_HI_CLAIM_APP, "mid touch app-owned");
    move_to(540, 1200, 9100);
    CHECK(!nv_hi_claimed(&G) && !nv_hi_blocks_content(&G),
          "mid-screen drag not claimed by indicator");
    CHECK(up_at(540, 1200, 9200) == NV_HI_ACTION_NONE,
          "mid-screen drag has no system action");

    /* Disabled indicator. */
    cfg.enabled = 0;
    nv_hi_gesture_init(&G, &cfg);
    CHECK(begin(540, 2300, 10000) == NV_HI_CLAIM_NONE,
          "disabled indicator claims nothing");
    nv_hi_config_default(&cfg);

    /* Config overrides (NovaGesture commit_px/hold_ms path). */
    cfg.commit_px = 180;
    cfg.hold_ms = 200;
    nv_hi_gesture_init(&G, &cfg);
    CHECK(begin(540, 2300, 11000) == NV_HI_CLAIM_SYSTEM, "override starts");
    move_to(540, 2100, 11100);
    CHECK(nv_hi_crossed(&G), "override commit_px=180 reached");
    CHECK(nv_hi_peek(&G, 11400) == NV_HI_ACTION_RECENTS,
          "override hold_ms=200 fires Recents");
    CHECK(up_at(540, 2100, 11450) == NV_HI_ACTION_RECENTS,
          "override release after hold");

    /* Progress and cancel. */
    nv_hi_config_default(&cfg);
    nv_hi_gesture_init(&G, &cfg);
    begin(540, 2300, 12000);
    move_to(540, 2300 - 130, 12100);
    CHECK(nv_hi_progress(&G) > 0 && nv_hi_progress(&G) < 100,
          "progress reflects partial vertical pull");
    nv_hi_cancel(&G);
    CHECK(!nv_hi_is_active(&G) && !nv_hi_claimed(&G),
          "cancel clears active/claim state");

    printf(fails ? "%d HOME INDICATOR TEST(S) FAILED\n"
                 : "HOME_INDICATOR_TEST_PASS\n", fails);
    return fails ? 1 : 0;
}
