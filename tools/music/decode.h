/* Audio decoding for nova-music: WAV (PCM 8/16/24/32-bit, IEEE float),
 * FLAC (dr_flac, public domain/MIT-0) and Ogg Vorbis (stb_vorbis, public
 * domain).  MP3 stays on mpg123, whose remote mode gives seeking + ID3.
 *
 * The decoder never opens an audio device: it streams interleaved S16 frames
 * to the caller's sink, so the player keeps one place for the live Media gain
 * and the host test can decode without ALSA.
 */
#ifndef NOVA_MUSIC_DECODE_H
#define NOVA_MUSIC_DECODE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Container kind: 0 none, 1 wav, 2 mp3, 3 flac, 4 ogg. */
int nv_music_fmt(const char *name);

enum {
	NV_DEC_OK = 0,
	NV_DEC_UNSUPPORTED = 1, /* container/codec the OS cannot decode */
	NV_DEC_FAILED = 2       /* supported, but the file is broken */
};

/* One decoded chunk. `channels` is constant for the file. Return 0 to keep
 * decoding, non-zero to stop early (e.g. the output pipe closed). */
typedef int (*nv_pcm_sink_fn)(void *ctx, const int16_t *pcm, size_t frames,
			      int channels, int rate);

/* Decode `path` completely into `sink`. Returns NV_DEC_*. */
int nv_music_decode(const char *path, nv_pcm_sink_fn sink, void *ctx);

#ifdef __cplusplus
}
#endif

#endif
