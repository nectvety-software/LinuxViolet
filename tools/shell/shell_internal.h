/* NovaLinux VQE shell - shared internals. UI runs on VQE, platform on nova-ui. */
#ifndef SHELL_INTERNAL_H
#define SHELL_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include <sys/types.h>

#ifdef NOVA_SHELL_HOST
#include "host_shim.h"
#else
#include "../ui-kit/nova-ui.h"
#endif

#include "vqe.h"

enum { S_LOCK, S_HOME, S_APPS, S_CONTROL, S_RECENTS, S_SETTINGS, S_OOBE, S_APPINFO, S_FOLDER, S_POWER, S_PHONE };

#define MAX_APPS   64
#define MAX_RECENT 8
#define MAX_JOBS   4

/* Backgrounded app process: stopped with SIGSTOP while the shell owns the
 * display. Resumed with SIGCONT from the recents card. */
struct shell_job {
    pid_t pid;
    char id[32];
    int stopped;
    int cx, cy;          /* launch point, used by the close transition */
};
extern struct shell_job shell_jobs[MAX_JOBS];
extern int shell_njobs;

struct sapp {
    char id[32];
    char name[64];
    char exec[192];
    /* Metadata icon (assets/icon.rgba) as 0xAARRGGBB, 0 = none. */
    uint32_t *icon_px;
    int icon_w, icon_h;
    int icon_tile;   /* full-bleed squircle tile art (draw at plate size) */
};

typedef struct {
    vqe_color_t wall1, wall2, wall3;
    vqe_color_t ink, ink2, ink3;
    vqe_color_t glass, sheet, card, card_hi, line;
    vqe_color_t accent, accent_soft, on_accent;
    vqe_color_t danger, good;
} shell_pal_t;

extern struct sapp apps[MAX_APPS];
extern int napps;
extern char recent_ids[MAX_RECENT][32];
extern int nrecent;
extern int dock_idx[4];

extern int shell_screen;
extern int shell_dirty;
extern int home_page;
extern int shell_theme_dark;
extern int shell_bright;
extern int shell_haptics;    /* haptic feedback on/off */
extern int shell_cpu_mode;   /* 0 balanced, 1 performance, 2 power save */
extern int shell_deepsleep;  /* allow suspend after screen off */
extern int shell_volume;     /* 0..100 */
extern int pending_launch;
extern int shell_quit;
/* Set by shell_launch when an app's top-swipe handoff returned to the
 * Control Center overlay: app index whose suspended process should be
 * resumed when the sheet is dismissed (-1 when Control Center was opened
 * from a shell screen). */
extern int shell_cc_handoff_app;
/* When set before shell_launch(), skip the launch/close card animations
 * (resuming the app hidden under the Control Center overlay). */
extern int shell_launch_no_anim;

extern int bright_x, bright_y, bright_w, bright_h;
extern int wifi_tile_x, wifi_tile_y, wifi_tile_w, wifi_tile_h;
extern int bt_tile_x, bt_tile_y, bt_tile_w, bt_tile_h;
extern vqe_node_t *apps_view;

int  SW(void);
int  SH(void);
int  SDP(int dp);

/* Decoded wallpaper as 0xAARRGGBB, loaded once from /opt/state/wallpaper.jpg
 * or the built-in /usr/share/wallpapers/nova.jpg. NULL when unavailable. */
const uint32_t *shell_wallpaper(int *w, int *h);
void shell_wallpaper_reload(void);
unsigned shell_wallpaper_generation(void);
int  shell_livewall_active(void);
int  shell_livewall_tick(void);
/* wallpaper pre-blended with a black scrim of the given 0..255 opacity */
const uint32_t *shell_wallpaper_dim(int opa, int *w, int *h);
vqe_color_t C(unsigned rgb);
const shell_pal_t *pal(void);
vqe_font_t *shell_font(int px);
vqe_font_t *shell_icon_font(int px);
/* System font size percent (/opt/state/font_scale, 70..200, default 100).
 * shell_font() scales by it; nova-ui apps read the same file. */
extern int shell_font_scale;
int  shell_font_scale_percent(void);
void shell_set_font_scale(int pct);

/* Display zoom percent (/opt/state/display_scale, 85..130, default 100).
 * SDP() scales every shell layout and control by it, so a larger mode shows
 * bigger text and controls while the default fits more content. */
extern int shell_display_scale;
int  shell_display_scale_percent(void);
void shell_set_display_scale(int pct);

/* Fills per-channel LUTs for True Tone; returns warmth 0..64 (0 = no tint). */
int shell_true_tone_lut(uint8_t r[256], uint8_t g[256], uint8_t b[256]);

uint32_t shell_icon_cp(const char *name);
uint32_t shell_icon_cp_for_app(const char *app_name);

int  batt_cap(void);
int  batt_charging(void);
void batt_text(char *buf, int len);
void shell_clock_str(char *buf, int len);
void shell_date_str(char *buf, int len);

void shell_scan_apps(void);
void shell_dock_save(void);
void recent_push(const char *id);
void recent_remove(const char *id);
int  app_find(const char *id);
int  shell_app_is_system(const char *id);
void shell_launch(int app_index);

/* multitasking jobs (shell_core.c) */
int  shell_job_find(const char *id);
int  shell_job_stopped_app(int app_index);
void shell_job_close(const char *id);
void shell_job_clear(void);
void shell_job_cleanup(void);

/* transition effects, implemented in nova-shell.c / nova-shell-vq.c */
extern int shell_tap_x, shell_tap_y;
void shell_anim_open(int cx, int cy);
void shell_anim_close(int cx, int cy);
/* Optional exact icon rectangle for the launch/close transition. VQE app
 * cells call this from vq_app_tap(); shell_anim_open() consumes it once and
 * remembers it for the matching close animation. */
void shell_anim_origin(int x, int y, int w, int h);

void shell_set_brightness(int v);
void shell_set_theme(int dark);
void shell_rotate(void);
int  shell_torch(int on);
int  torch_on(void);
int  shell_torch_poll(void);
int  shell_wifi_set(int on);   /* 0 = changed, -1 = no wlan device */
int  shell_wifi_on(void);      /* 1 up, 0 down, -1 no wlan device */
int  shell_bt_on(void);
int  shell_bt_set(int on);     /* 0 = changed, -1 = no bluetooth rfkill */
void shell_vibrate(int ms);
void shell_set_haptics(int on);
void shell_cycle_cpu(void);
void shell_set_deepsleep(int on);
void shell_set_volume(int v);
void shell_volume_step(int delta);
/* Update the cached level only (a HUD/other owner already applied hardware). */
void shell_volume_sync(int v);
/* Run a shell command detached from the UI loop (fork + /bin/sh, reaped by
 * shell_async_tick()). */
void shell_run_bg(const char *cmd);
/* Reap detached helpers and apply the latest pending volume change with
 * debounce/throttle. Call once per main-loop iteration; never blocks. */
void shell_async_tick(void);
void shell_clock_adjust(int secs);
void shell_clock_set_local(int year, int month, int day,
                           int hour, int minute, int second);
void shell_time_save(void);
void shell_poweroff(void);
void shell_reboot(void);
void shell_toast(const char *fmt, ...);
const char *shell_toast_msg(void);

void shell_attach(vqe_display_t *d);
void shell_rebuild(void);
void shell_init_state(void);
void shell_persist_recent(void);

#endif
