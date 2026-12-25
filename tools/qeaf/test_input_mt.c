/* Host unit test for qeaf-run.c touch arbitration (landscape pill zone and
 * multi-touch slot tracking).  Feeds MT protocol B events through a pipe
 * into the real handle_events()/sync_fingers() code of qeaf-run.c.
 *
 * Build & run (Linux/WSL, from tools/qeaf):
 *   bash test-input-mt.sh
 */
#define QEAF_INPUT_TEST 1
#define main qeaf_run_main
#include "../src/qeaf-run.c"
#undef main

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LOG 16384
static struct {
    uint32_t type, code;
    int x, y;
    uint32_t pressed;
} g_log[MAX_LOG];
static int g_log_n;

static void record_input(void *handle, const qeaf_input_event_t *ev)
{
    (void)handle;
    if (g_log_n < MAX_LOG) {
        g_log[g_log_n].type = ev->type;
        g_log[g_log_n].code = ev->code;
        g_log[g_log_n].x = ev->x;
        g_log[g_log_n].y = ev->y;
        g_log[g_log_n].pressed = ev->pressed;
        g_log_n++;
    }
}

static int g_failures;
static int g_checks;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); \
        g_failures++; \
    } \
} while (0)

static int g_pipe_w = -1;

static void put_ev(int type, int code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    ssize_t w = write(g_pipe_w, &ev, sizeof(ev));
    if (w != (ssize_t)sizeof(ev)) {
        perror("write pipe");
        exit(2);
    }
}

/* Feed one batch of events and flush through handle_events(). */
static void flush_batch(struct input_ctx *ctx, int fd_r)
{
    ssize_t r;
    struct input_event drain;
    handle_events(ctx, 0, fd_r);
    while ((r = read(fd_r, &drain, sizeof(drain))) > 0) {}
}

/* Physical inverse of rot=90 mapping: logical lx = ry, ly = 1079 - rx. */
static void emit_pos_logical(int lx, int ly)
{
    if (g_test_rot == 90) {
        put_ev(EV_ABS, ABS_MT_POSITION_X, 1079 - ly);
        put_ev(EV_ABS, ABS_MT_POSITION_Y, lx);
    } else {
        put_ev(EV_ABS, ABS_MT_POSITION_X, lx);
        put_ev(EV_ABS, ABS_MT_POSITION_Y, ly);
    }
}

static void mt_down(struct input_ctx *ctx, int fd_r, int slot, int tid,
                    int lx, int ly)
{
    put_ev(EV_ABS, ABS_MT_SLOT, slot);
    put_ev(EV_ABS, ABS_MT_TRACKING_ID, tid);
    emit_pos_logical(lx, ly);
    put_ev(EV_KEY, BTN_TOUCH, 1);
    put_ev(EV_SYN, SYN_REPORT, 0);
    flush_batch(ctx, fd_r);
}

static void mt_move(struct input_ctx *ctx, int fd_r, int slot,
                    int lx, int ly)
{
    put_ev(EV_ABS, ABS_MT_SLOT, slot);
    emit_pos_logical(lx, ly);
    put_ev(EV_SYN, SYN_REPORT, 0);
    flush_batch(ctx, fd_r);
}

static void mt_up(struct input_ctx *ctx, int fd_r, int slot,
                  int bt_touch_now_down)
{
    put_ev(EV_ABS, ABS_MT_SLOT, slot);
    put_ev(EV_ABS, ABS_MT_TRACKING_ID, -1);
    if (bt_touch_now_down >= 0)
        put_ev(EV_KEY, BTN_TOUCH, bt_touch_now_down);
    put_ev(EV_SYN, SYN_REPORT, 0);
    flush_batch(ctx, fd_r);
}

static void reset_env(void)
{
    input_reset_gesture_state();
    g_handoff_dest[0] = 0;
    g_log_n = 0;
    g_input_allowed = 1;
    g_is_mt[0] = 1;
    g_ax_min[0] = 0; g_ax_max[0] = 1079;
    g_ay_min[0] = 0; g_ay_max[0] = 2339;
    g_exit = 0;
}

static int count_code_downs(uint32_t code)
{
    int n = 0;
    for (int i = 0; i < g_log_n; i++)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].code == code &&
            g_log[i].pressed)
            n++;
    return n;
}

static int count_code_ups(uint32_t code)
{
    int n = 0;
    for (int i = 0; i < g_log_n; i++)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].code == code &&
            !g_log[i].pressed)
            n++;
    return n;
}

static int last_code_x(uint32_t code)
{
    for (int i = g_log_n - 1; i >= 0; i--)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].code == code)
            return g_log[i].x;
    return -1;
}

int main(void)
{
    qeaf_host_set_canvas(QEAF_LANDSCAPE_W, QEAF_LANDSCAPE_H);
    qeaf_test_screen(1080, 2340, 90);   /* logical 2340x1080 */
    ng_set_screen(2340, 1080);

    int p[2];
    if (pipe(p) != 0) { perror("pipe"); return 2; }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    g_pipe_w = p[1];
    struct input_ctx ctx = { NULL, record_input, 0 };

    /* 0. Exact touch-to-canvas mapping matches the drawn canvas (canvas_view
     * 1560x720 -> 2340x1080 is an exact 1.5x scale, origin (0,0)). */
    CHECK(to_canvas_x(330) == 220 && to_canvas_y(885) == 590,
          "mapping: joystick drawn center (330,885) -> canvas (220,590)");

    /* 1. Landscape joystick steering/drag/hold outside the pill strip never
     * triggers Home/Recents/Prev/Next and never enters F_SYS. */
    reset_env();
    mt_down(&ctx, p[0], 0, 100, 330, 885);
    CHECK(g_sys_idx == -1 && g_log_n == 1 &&
          g_log[0].pressed == 1 && g_log[0].code == 0 &&
          g_log[0].x == 220 && g_log[0].y == 590,
          "joystick down goes straight to app at canvas (220,590), code=0");
    mt_move(&ctx, p[0], 0, 150, 960);    /* sideways turn left */
    mt_move(&ctx, p[0], 0, 520, 980);    /* sideways turn right */
    mt_move(&ctx, p[0], 0, 200, 1050);   /* deep into bottom edge strip */
    mt_move(&ctx, p[0], 0, 330, 600);    /* push up past commit 261 */
    usleep(400 * 1000);
    live_gesture_peek();
    CHECK(g_sys_idx == -1 && g_handoff_dest[0] == 0,
          "joystick drag past commit + 400ms hold never fires gesture");
    mt_up(&ctx, p[0], 0, 0);
    CHECK(g_handoff_dest[0] == 0 && count_code_downs(0) >= 5 &&
          count_code_ups(0) == 1,
          "joystick full stroke stays app-owned with single release");

    /* 2. Bottom edge outside the pill band (and above the bottom safe strip)
     * goes straight to the app even on a long straight-up swipe. */
    reset_env();
    mt_down(&ctx, p[0], 0, 200, 500, 950);
    for (int y = 950; y >= 450; y -= 25)
        mt_move(&ctx, p[0], 0, 500, y);
    mt_up(&ctx, p[0], 0, 0);
    CHECK(g_handoff_dest[0] == 0 && g_sys_idx == -1 &&
          count_code_ups(0) == 1 && count_code_downs(0) >= 10,
          "bottom-left/upward swipe outside pill band never triggers Home");

    reset_env();
    mt_down(&ctx, p[0], 0, 201, 1170, 950);  /* centered X but y < 1008 */
    for (int y = 950; y >= 450; y -= 25)
        mt_move(&ctx, p[0], 0, 1170, y);
    mt_up(&ctx, p[0], 0, 0);
    CHECK(g_handoff_dest[0] == 0 && g_sys_idx == -1,
          "centered X swipe starting above safe strip never triggers Home");

    /* Horizontal steering in bottom zone outside pill band: no prev/next. */
    reset_env();
    mt_down(&ctx, p[0], 0, 202, 1100, 940);
    for (int x = 1100; x <= 1500; x += 20)
        mt_move(&ctx, p[0], 0, x, 940);
    mt_up(&ctx, p[0], 0, 0);
    CHECK(g_handoff_dest[0] == 0, "horizontal bottom swipe outside pill no prev/next");

    /* 3. Two-finger gameplay: joystick finger (slot 0) + aim/button finger
     * (slot 1).  Each keeps its own pointer id, coordinates and lifetime. */
    reset_env();
    mt_down(&ctx, p[0], 0, 1000, 330, 885);      /* slot 0 joystick */
    uint32_t pid_stick = g_log[0].code;
    int stick_downs_before = count_code_downs(pid_stick);
    mt_down(&ctx, p[0], 1, 2000, 1950, 795);     /* slot 1 aim button */
    int code2_found = -1;
    for (int i = 0; i < g_log_n; i++)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].pressed &&
            g_log[i].x == 1300 && g_log[i].y == 530)
            code2_found = (int)g_log[i].code;
    CHECK(code2_found >= 0 && (uint32_t)code2_found != pid_stick,
          "second finger down delivered as distinct pointer id at (1300,530)");

    int stick_events_before = 0;
    for (int i = 0; i < g_log_n; i++)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].code == pid_stick)
            stick_events_before++;
    mt_move(&ctx, p[0], 1, 1880, 810);           /* only finger 1 moves */
    for (int i = 0; i < g_log_n; i++)
        if (g_log[i].type == QEAF_INPUT_TOUCH && g_log[i].code == pid_stick)
            stick_events_before--;               /* count must not increase */
    CHECK(stick_events_before == 0,
          "finger 1 move does not emit any event for joystick pointer id");

    mt_up(&ctx, p[0], 1, 0);                     /* finger 1 lifts */
    CHECK(count_code_ups(pid_stick) == 0 &&
          count_code_ups((uint32_t)code2_found) == 1,
          "finger 1 lift releases only pointer 1, joystick stays held");

    g_log_n = 0;
    mt_move(&ctx, p[0], 0, 360, 880);            /* joystick still moves */
    CHECK(g_log_n >= 1 && g_log[g_log_n - 1].code == pid_stick &&
          g_log[g_log_n - 1].pressed == 1,
          "joystick continues delivering moves after finger 1 lifted");
    mt_up(&ctx, p[0], 0, -1);
    CHECK(count_code_ups(pid_stick) == 1 && g_sys_idx == -1 &&
          g_handoff_dest[0] == 0,
          "joystick own lift releases joystick pointer cleanly");
    (void)stick_downs_before;

    /* 4. Simultaneous 2-finger down in one frame near bottom: neither arms a
     * gesture. */
    reset_env();
    put_ev(EV_ABS, ABS_MT_SLOT, 0);
    put_ev(EV_ABS, ABS_MT_TRACKING_ID, 3001);
    emit_pos_logical(400, 930);
    put_ev(EV_ABS, ABS_MT_SLOT, 1);
    put_ev(EV_ABS, ABS_MT_TRACKING_ID, 3002);
    emit_pos_logical(900, 935);
    put_ev(EV_SYN, SYN_REPORT, 0);
    flush_batch(&ctx, p[0]);
    CHECK(g_sys_idx == -1 && count_code_downs(0) == 1 &&
          count_code_downs(1) == 1 && count_code_downs(0) != 0,
          "simultaneous 2-finger down delivered as 2 distinct app pointers");
    mt_up(&ctx, p[0], 0, 1);
    mt_up(&ctx, p[0], 1, 0);
    CHECK(g_handoff_dest[0] == 0 && count_code_ups(0) == 1 &&
          count_code_ups(1) == 1,
          "simultaneous 2-finger release clean, zero gestures");

    /* 5. Finger 1 starts on the pill strip, finger 2 lands on joystick:
     * navigation gesture must be cancelled and never fire on release. */
    reset_env();
    mt_down(&ctx, p[0], 0, 4001, 1170, 1045);
    CHECK(g_sys_idx == 0 && g_sys_zone == NG_ZONE_BOTTOM,
          "touch on pill strip is claimed by system bottom gesture");
    mt_move(&ctx, p[0], 0, 1170, 860);   /* crosses commit upward */
    int sys_pid_before = 0;              /* system touch sends nothing to app */
    CHECK(g_log_n == sys_pid_before, "system pill gesture sends nothing to app yet");
    mt_down(&ctx, p[0], 1, 4002, 330, 885);
    CHECK(g_sys_idx == -1 && g_handoff_dest[0] == 0,
          "second finger cancels pill system gesture immediately");
    mt_up(&ctx, p[0], 0, 1);
    CHECK(g_handoff_dest[0] == 0, "release of cancelled system finger: no handoff");
    mt_up(&ctx, p[0], 1, 0);
    CHECK(g_handoff_dest[0] == 0, "release of second finger: no handoff");

    /* 6. Intended user gestures on the bottom-center pill strip still work:
     * (a) quick upward swipe -> Home handoff, (b) swipe+hold -> Recents live. */
    reset_env();
    mt_down(&ctx, p[0], 0, 5001, 1170, 1045);
    mt_move(&ctx, p[0], 0, 1170, 950);
    mt_move(&ctx, p[0], 0, 1170, 760);
    mt_move(&ctx, p[0], 0, 1170, 690);
    mt_up(&ctx, p[0], 0, 0);
    CHECK(strcmp(g_handoff_dest, "home") == 0,
          "pill strip upward swipe past commit still triggers Home");
    CHECK(count_code_downs(0) == 0, "Home gesture on pill not delivered to app");

    reset_env();
    mt_down(&ctx, p[0], 0, 5002, 1170, 1045);
    mt_move(&ctx, p[0], 0, 1170, 950);
    mt_move(&ctx, p[0], 0, 1170, 700);
    usleep(400 * 1000);
    live_gesture_peek();
    CHECK(strcmp(g_handoff_dest, "recents") == 0,
          "pill strip swipe+hold still triggers live Recents");
    mt_up(&ctx, p[0], 0, 0);

    /* 7. Portrait bottom navigation unchanged. */
    reset_env();
    qeaf_test_screen(1080, 2340, 0);
    ng_set_screen(1080, 2340);
    mt_down(&ctx, p[0], 0, 6001, 540, 2300);
    mt_move(&ctx, p[0], 0, 540, 2150);
    mt_move(&ctx, p[0], 0, 540, 1980);
    mt_up(&ctx, p[0], 0, 0);
    CHECK(strcmp(g_handoff_dest, "home") == 0,
          "portrait bottom swipe up still triggers Home");

    close(p[0]);
    close(p[1]);
    fprintf(stderr, "INPUT_MT_TEST %s (%d checks, %d failures)\n",
            g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
