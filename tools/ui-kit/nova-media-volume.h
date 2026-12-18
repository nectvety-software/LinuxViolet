/* Media (music/video) playback volume library (nova-media-volume)
 *
 * Dedicated control for the Media stream (NV_VOL_STREAM_MEDIA):
 *   - reads/writes the central Media level through org.novalinux.volume;
 *   - marks the calling player as Media-active so hardware keys, HUD and
 *     Control Center target Media (and not Ring/Notification);
 *   - scales interleaved S16 PCM in software with a short click-free ramp
 *     from the current central Media level.  Music/video players send their
 *     PCM through `mediaplay` (a PCM bypassing the SoftMaster dB softvol) so
 *     live volume changes are linear and audible immediately while playing.
 *
 * The DSP state belongs to the process using the library (one media audio
 * thread per app).  Call nv_mvol_reset() when starting a new track/stream.
 */
#ifndef NOVA_MEDIA_VOLUME_H
#define NOVA_MEDIA_VOLUME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_MEDIA_VOLUME_COMPONENT_VERSION "0.1.0"
#define NV_MVOL_GAIN_UNITY 32768

/* Central Media stream level, 0..100 (0 while globally muted). */
int nv_mvol_level(void);
int nv_mvol_muted(void);

/* Set/adjust the Media level in the central state and apply the mixer
 * (`volume-set media`), returning the effective level. */
int nv_mvol_set_level(int level);
int nv_mvol_adjust(int delta);

/* Media playback activity marker: keep it active while the player is
 * playing/paused in the foreground; release when stopped/exited. */
void nv_mvol_set_active(int active);
int nv_mvol_is_active(void);

/* PCM device used by native music/video players (default "mediaplay",
 * overridable with NOVA_MEDIA_PCM). */
const char *nv_mvol_pcm_device(void);

/* Target gain for the current central Media level, Q15 0..32768. */
int nv_mvol_gain_q15_from_level(int level);
int nv_mvol_gain_q15(void);

/* Reset the per-process ramp state (call on new track/stream). */
void nv_mvol_reset(void);

/* Scale interleaved signed 16-bit PCM in-place using the live central Media
 * level.  `frames` is the number of sample frames, `channels` is 1 or more.
 * The gain ramps linearly across this buffer to avoid clicks. */
void nv_mvol_process_s16(int16_t *samples, size_t frames, int channels);

/* Stateless helper: scale with a fixed level (0..100), no ramp/state. */
void nv_mvol_apply_level_s16(int16_t *samples, size_t frames, int channels,
                             int level);

#ifdef __cplusplus
}
#endif

#endif
