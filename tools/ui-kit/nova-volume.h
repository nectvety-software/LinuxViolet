/* Central OS audio/volume state (nova-volume)
 *
 * One shared, persisted state for every audio stream:
 *   Media (music/video/games), Ring/Notification, Alarm, Call.
 * Every controller (hardware/headset keys, Control Center slider, HUD,
 * media apps, Browser, QEAF host) reads and writes this state, then the
 * hardware mixer is pushed through /usr/bin/volume-set.
 *
 * State file: /opt/state/volume_state (seq + four levels + mute/DND +
 * selected stream). Legacy per-stream files are kept in sync for old
 * consumers and boot scripts, and are imported when changed externally.
 * Callers detect external changes with the seq counter (event source).
 */
#ifndef NOVA_VOLUME_H
#define NOVA_VOLUME_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_VOLUME_COMPONENT_VERSION "0.1.0"

enum {
    NV_VOL_STREAM_MEDIA = 0, /* Nhạc / video / game */
    NV_VOL_STREAM_RING  = 1, /* Chuông / thông báo */
    NV_VOL_STREAM_ALARM = 2, /* Báo thức */
    NV_VOL_STREAM_CALL  = 3, /* Cuộc gọi */
    NV_VOL_STREAM_COUNT = 4
};

#define NV_VOL_SET_APPLY     (1 << 0) /* push mixer immediately */
#define NV_VOL_SET_SHOW_HUD  (1 << 1) /* show the OS volume HUD */
#define NV_VOL_SET_QUIET     (1 << 2) /* suppress HUD even if SHOW_HUD */

struct nv_vol_state {
    int level[NV_VOL_STREAM_COUNT];
    int selected;                  /* stream used by CC/app sliders */
    int muted;                     /* media + ring + call silent */
    int dnd;                       /* ring/notifications silent */
    unsigned long seq;             /* bumped on every state change */
    int mute_prev[NV_VOL_STREAM_COUNT];
    int dnd_prev_ring;
};

/* Stream names used in the state file and volume-set argv. */
const char *nv_vol_stream_key(int stream);
int nv_vol_stream_from_key(const char *key);
int nv_vol_clamp_stream(int stream);
int nv_vol_clamp_level(int level);

/* Load the central state (migrating legacy files on first use). */
int nv_vol_state_load(struct nv_vol_state *out);
/* Save state and bump seq atomically; mirrors legacy files. */
int nv_vol_state_commit(struct nv_vol_state *st);
unsigned long nv_vol_seq(void);

int nv_vol_get_level(int stream);
int nv_vol_selected(void);
int nv_vol_is_muted(void);
int nv_vol_is_dnd(void);

/* High-level state mutators. Return the resulting level/flag or 0 on
 * success (select/set_muted/set_dnd return 0). */
int nv_vol_set_level(int stream, int level, int apply);
int nv_vol_adjust(int stream, int delta, int apply);
int nv_vol_select(int stream);
int nv_vol_set_muted(int muted, int apply);
int nv_vol_set_dnd(int dnd, int apply);
/* Preset/controller setter that keeps the UI selected stream and respects
 * mute/DND eligibility (muted media/ring stays silent; DND ring stays 0;
 * alarm is never muted by mute/DND). Used by org.novalinux.alert. */
int nv_vol_set_stream_volume(int stream, int level, int apply);

/* Stream routing / activity markers.
 * Priority: call > alarm > ring > media; otherwise Ring/Notification
 * on the normal screen. Apps acquire a marker while they own playback;
 * stale markers (dead pid) are cleaned automatically. */
int nv_vol_call_active(void);
void nv_vol_set_call_active(int active);
int nv_vol_stream_active(int stream);
int nv_vol_active_acquire(int stream);
void nv_vol_active_release(int stream);
int nv_vol_route_stream(void);

/* Push a stream level to the system mixer helper. */
int nv_vol_apply(int stream, int level);
int nv_vol_apply_all(void);

#ifdef __cplusplus
}
#endif

#endif
