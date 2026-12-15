/* NovaLinux music playback library.
 *
 * A UI-independent player for local audio files. The library owns the audio
 * child process, the playlist and the playback clock; an app only calls the
 * control functions and polls once per UI frame.
 *
 * Backends:
 *   - .mp3: mpg123 remote mode (-R). Play/pause/stop/seek and position are
 *     controlled over mpg123's line protocol, so the app gets real sample
 *     positions rather than a guessed wall clock.
 *   - .wav: PCM 16-bit through aplay. The library parses the RIFF header and
 *     streams PCM, which gives accurate duration and software volume.
 *
 * There is no audio output in QEAPP ABI v7. This is an OS-native library and
 * is meant for native NovaLinux apps (nova-music and future media apps), not
 * for a .qeapp.
 */
#ifndef NOVA_MUSIC_PLAYER_H
#define NOVA_MUSIC_PLAYER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum nv_music_state {
	NV_MUSIC_STOPPED = 0,
	NV_MUSIC_PLAYING = 1,
	NV_MUSIC_PAUSED = 2
};

enum nv_music_repeat {
	NV_MUSIC_REPEAT_OFF = 0,
	NV_MUSIC_REPEAT_ALL = 1,
	NV_MUSIC_REPEAT_ONE = 2
};

typedef struct nv_music nv_music_t;

/* Callbacks are optional. on_track runs when a track starts, on_state when
 * the transport state changes. They are invoked from the thread that calls
 * the control function, so do not call back into the player from them. */
typedef void (*nv_music_track_cb)(void *user, int index, const char *path);
typedef void (*nv_music_state_cb)(void *user, int state);

nv_music_t *nv_music_create(void);
void nv_music_destroy(nv_music_t *m);

/* Replaces the playlist. Paths are copied. Returns the number of entries, or
 * -1 on allocation failure. Playing the old list is stopped. */
int nv_music_set_playlist(nv_music_t *m, const char *const *paths, int count);
int nv_music_count(const nv_music_t *m);
int nv_music_index(const nv_music_t *m);
const char *nv_music_path(const nv_music_t *m, int index);

/* Starts a track. index < 0 means the current index (or 0 if none). */
int nv_music_play(nv_music_t *m, int index);
int nv_music_toggle(nv_music_t *m);
int nv_music_pause(nv_music_t *m);
int nv_music_resume(nv_music_t *m);
int nv_music_stop(nv_music_t *m);
int nv_music_next(nv_music_t *m);
int nv_music_prev(nv_music_t *m);

/* Seeks to position_ms. MP3 seeks through mpg123's JUMP command; WAV
 * restarts aplay at the PCM offset. Returns 0, or -1 when stopped / the file
 * does not support seeking. */
int nv_music_seek(nv_music_t *m, int64_t position_ms);

/* Repeat mode (see enum). Shuffle is intentionally not included; a playlist
 * order is the caller's choice. */
int nv_music_set_repeat(nv_music_t *m, int mode);

/* 0..100. WAV applies it to the PCM stream immediately. MP3 uses mpg123's
 * software scalefactor, which is fixed when the track starts; a change while
 * an MP3 is playing is stored and takes effect on the next start. */
int nv_music_set_volume(nv_music_t *m, int percent);
int nv_music_volume(const nv_music_t *m);

/* Must be called periodically (10-50 Hz). It reaps the child, advances the
 * playlist on end-of-file and refreshes the clock. */
void nv_music_poll(nv_music_t *m);

int nv_music_state(const nv_music_t *m);
int64_t nv_music_position(const nv_music_t *m);
int64_t nv_music_duration(const nv_music_t *m);
const char *nv_music_title(const nv_music_t *m);
const char *nv_music_error(const nv_music_t *m);
void nv_music_clear_error(nv_music_t *m);

void nv_music_set_callbacks(nv_music_t *m, nv_music_track_cb on_track,
			    nv_music_state_cb on_state, void *user);

#ifdef __cplusplus
}
#endif

#endif /* NOVA_MUSIC_PLAYER_H */
