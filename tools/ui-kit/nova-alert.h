/* Ringtone / notification and alarm control (nova-alert)
 *
 * Independent control for the Ring/Notification and Alarm audio streams:
 *   - built-in chime/notify/alarm/urgent tones generated as PCM WAV, or
 *     external .wav / .mp3 files;
 *   - playback/stop/loop with DND checks (ring is blocked by DND; alarm is
 *     never blocked by DND or global mute);
 *   - each stream opens its own ALSA PCM (`ring` / `alarm`) with a dedicated
 *     softvol control (RingMaster / AlarmMaster), independent from the
 *     Media SoftMaster used by music/video/browser;
 *   - volume/control reads and writes the central nova-volume state without
 *     changing the Control Center selected stream and while respecting
 *     mute/DND eligibility;
 *   - active stream markers drive the OS volume-key routing and HUD.
 *
 * Consumers call nv_alert_tick() periodically (e.g. every 50-100 ms) to
 * reap finished children, restart looping sounds and stop ring playback when
 * DND is turned on.  All functions are process-local for the child/pids;
 * state lives in /opt/state (volume_state, alert_*_sound).
 */
#ifndef NOVA_ALERT_H
#define NOVA_ALERT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_ALERT_COMPONENT_VERSION "0.1.0"

enum {
    NV_ALERT_RING  = 0, /* ringtone / notification */
    NV_ALERT_ALARM = 1, /* alarm */
    NV_ALERT_KIND_COUNT = 2
};

enum {
    NV_ALERT_OK = 0,
    NV_ALERT_ERR_ARG = -1,
    NV_ALERT_ERR_DND = -2,         /* ring blocked by do-not-disturb */
    NV_ALERT_ERR_SPAWN = -3,       /* player process could not start */
    NV_ALERT_ERR_UNSUPPORTED = -4, /* unsupported sound file type */
    NV_ALERT_ERR_UNAVAILABLE = -5  /* aplay/mpg123 not found */
};

enum {
    NV_ALERT_TONE_DEFAULT = 0, /* ring -> chime, alarm -> alarm */
    NV_ALERT_TONE_CHIME = 1,
    NV_ALERT_TONE_NOTIFY = 2,
    NV_ALERT_TONE_ALARM = 3,
    NV_ALERT_TONE_URGENT = 4
};

#define NV_ALERT_ACTIVE_RING  (1u << NV_ALERT_RING)
#define NV_ALERT_ACTIVE_ALARM (1u << NV_ALERT_ALARM)

/* Start playback. path == NULL/"" uses the persisted per-kind sound spec
 * (default: tone:1 for ring, tone:3 for alarm). loop != 0 restarts the sound
 * when the child finishes (driven by nv_alert_tick). Starting a kind that
 * is already playing replaces it. Returns NV_ALERT_OK or a negative error. */
int nv_alert_play(int kind, const char *path, int loop);

/* Play a built-in tone (NV_ALERT_TONE_*), generating/caching its WAV. */
int nv_alert_play_tone(int kind, int tone, int loop);

/* Stop one kind / all kinds, release its active marker and restore mixer. */
int nv_alert_stop(int kind);
int nv_alert_stop_all(void);

/* Reap children, restart loops, stop ring when DND is active.
 * Returns the active mask (NV_ALERT_ACTIVE_RING | NV_ALERT_ACTIVE_ALARM). */
int nv_alert_tick(void);
unsigned nv_alert_active_mask(void);
int nv_alert_is_playing(int kind);

/* Independent per-kind volume in the central state (0..100). Keeps the
 * Control Center selected stream unchanged; respects mute/DND (a muted
 * media/ring or DND ring stays silent, alarm ignores both and returns the
 * effective level). Returns the effective level or negative on bad kind. */
int nv_alert_set_volume(int kind, int level);
int nv_alert_get_volume(int kind);

/* Persisted default sound per kind: "tone:1".."tone:4" or an existing
 * absolute path ending in .wav/.mp3. NULL/"" resets to the built-in default. */
int nv_alert_set_sound(int kind, const char *spec);
int nv_alert_get_sound(int kind, char *out, size_t cap);

const char *nv_alert_kind_key(int kind);
const char *nv_alert_tone_key(int tone);

#ifdef __cplusplus
}
#endif

#endif
