/* Audio decoder front end for nova-music (see decode.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "decode.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
#define MINIMP3_ONLY_MP3
#define MINIMP3_IMPLEMENTATION
#include "vendor/dr_flac.h"
#include "vendor/minimp3.h"
#define STB_VORBIS_HEADER_ONLY
#include "vendor/stb_vorbis.c"

enum { FMT_NONE = 0, FMT_WAV, FMT_MP3, FMT_FLAC, FMT_OGG };

static int ends_ci(const char *name, const char *suf)
{
	size_t ln = strlen(name), lf = strlen(suf);
	if (ln < lf)
		return 0;
	return strcasecmp(name + ln - lf, suf) == 0;
}

int nv_music_fmt(const char *name)
{
	if (ends_ci(name, ".wav") || ends_ci(name, ".wave"))
		return FMT_WAV;
	if (ends_ci(name, ".mp3") || ends_ci(name, ".mp2") ||
	    ends_ci(name, ".mpga"))
		return FMT_MP3;
	if (ends_ci(name, ".flac"))
		return FMT_FLAC;
	if (ends_ci(name, ".ogg") || ends_ci(name, ".oga"))
		return FMT_OGG;
	return FMT_NONE;
}

static unsigned rd16(const unsigned char *p)
{
	return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned rd32(const unsigned char *p)
{
	return (unsigned)p[0] | ((unsigned)p[1] << 8) |
	       ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static double rd_ieee_float(const unsigned char *p)
{
	float v;
	memcpy(&v, p, sizeof(v));
	return (double)v;
}

static void wav_to_s16(const unsigned char *src, int bits, int form,
		       size_t frames, size_t align, int ch, int16_t *dst)
{
	for (size_t i = 0; i < frames; i++) {
		const unsigned char *f = src + i * align;
		for (int c = 0; c < ch; c++) {
			const unsigned char *sp =
				f + (size_t)c * (size_t)(bits / 8);
			double v = 0.0;
			if (form == 3 && bits == 32) {
				v = rd_ieee_float(sp);
			} else if (bits == 8) {
				v = ((int)sp[0] - 128) / 128.0;
			} else if (bits == 16) {
				int s = (int16_t)(sp[0] | (sp[1] << 8));
				v = s / 32768.0;
			} else if (bits == 24) {
				int32_t s = (int32_t)(sp[0] | (sp[1] << 8) |
						      (sp[2] << 16));
				if (s & 0x800000)
					s -= 0x1000000;
				v = s / 8388608.0;
			} else {
				int32_t s = (int32_t)(sp[0] | (sp[1] << 8) |
						      (sp[2] << 16) |
						      ((uint32_t)sp[3] << 24));
				v = s / 2147483648.0;
			}
			if (v > 1.0)
				v = 1.0;
			if (v < -1.0)
				v = -1.0;
			dst[i * (size_t)ch + c] = (int16_t)(v * 32767.0);
		}
	}
}

static int decode_wav(const char *path, nv_pcm_sink_fn sink, void *ctx)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NV_DEC_FAILED;
	unsigned char hdr[12];
	if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) ||
	    memcmp(hdr + 8, "WAVE", 4)) {
		fclose(f);
		return NV_DEC_FAILED;
	}
	int rate = 0, ch = 0, align = 0, bits = 0, form = 0, fmt_ok = 0;
	long data_off = -1, data_size = 0;
	for (;;) {
		unsigned char ck[8];
		if (fread(ck, 1, 8, f) != 8)
			break;
		unsigned len = rd32(ck + 4);
		if (!memcmp(ck, "fmt ", 4)) {
			unsigned char fb[64];
			size_t take = len < sizeof(fb) ? len : sizeof(fb);
			if (fread(fb, 1, take, f) != take)
				break;
			if (take >= 16) {
				unsigned fm = rd16(fb), c = rd16(fb + 2);
				unsigned sr = rd32(fb + 4);
				unsigned bl = rd16(fb + 12);
				unsigned b = rd16(fb + 14);
				if (fm == 0xfffe && take >= 26)
					fm = rd16(fb + 24);
				if ((fm == 1 || fm == 3) && c >= 1 && c <= 8 &&
				    sr >= 8000 && sr <= 192000 &&
				    (b == 8 || b == 16 || b == 24 || b == 32) &&
				    bl >= (unsigned)(c * b / 8)) {
					rate = (int)sr;
					ch = (int)c;
					align = (int)bl;
					bits = (int)b;
					form = (int)fm;
					fmt_ok = 1;
				}
			}
			if (len > take)
				fseek(f, (long)(len - take + (len & 1)),
				      SEEK_CUR);
		} else if (!memcmp(ck, "data", 4)) {
			data_off = ftell(f);
			data_size = (long)len;
			break;
		} else {
			fseek(f, (long)(len + (len & 1)), SEEK_CUR);
		}
	}
	if (!fmt_ok || data_off < 0 || data_size <= 0 ||
	    (form == 3 && bits != 32)) {
		fclose(f);
		return NV_DEC_FAILED;
	}
	fseek(f, data_off, SEEK_SET);
	size_t chunk_frames = 1024;
	size_t src_len = chunk_frames * (size_t)align;
	unsigned char *src = malloc(src_len);
	int16_t *dst = malloc(chunk_frames * (size_t)ch * 2);
	int rc = NV_DEC_OK;
	long remain = data_size;
	while (src && dst && remain > 0) {
		size_t want = (size_t)remain < src_len ? (size_t)remain
						       : src_len;
		size_t n = fread(src, 1, want, f);
		if (n < (size_t)align)
			break;
		size_t frames = n / (size_t)align;
		wav_to_s16(src, bits, form, frames, (size_t)align, ch, dst);
		if (sink(ctx, dst, frames, ch, rate) != 0) {
			rc = NV_DEC_OK;
			break;
		}
		remain -= (long)n;
	}
	if (!src || !dst)
		rc = NV_DEC_FAILED;
	free(src);
	free(dst);
	fclose(f);
	return rc;
}

static int decode_flac(const char *path, nv_pcm_sink_fn sink, void *ctx)
{
	drflac *d = drflac_open_file(path, NULL);
	if (!d)
		return NV_DEC_FAILED;
	int ch = (int)d->channels;
	int rate = (int)d->sampleRate;
	int rc = NV_DEC_OK;
	if (rate < 8000 || ch < 1 || ch > 8) {
		drflac_close(d);
		return NV_DEC_FAILED;
	}
	size_t frames_max = 4096;
	int16_t *buf = malloc(frames_max * (size_t)ch * 2);
	if (!buf) {
		drflac_close(d);
		return NV_DEC_FAILED;
	}
	while (rc == NV_DEC_OK) {
		drflac_uint64 got = drflac_read_pcm_frames_s16(d, frames_max, buf);
		if (got == 0)
			break;
		if (sink(ctx, buf, (size_t)got, ch, rate) != 0)
			break;
		if (got < frames_max)
			break;
	}
	free(buf);
	drflac_close(d);
	return rc;
}

static int decode_ogg(const char *path, nv_pcm_sink_fn sink, void *ctx)
{
	int err = 0;
	stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
	if (!v)
		return NV_DEC_FAILED;
	stb_vorbis_info info = stb_vorbis_get_info(v);
	int ch = (int)info.channels;
	int rate = (int)info.sample_rate;
	if (rate < 8000 || ch < 1 || ch > 8) {
		stb_vorbis_close(v);
		return NV_DEC_FAILED;
	}
	int frames_max = 4096;
	int16_t *buf = malloc((size_t)frames_max * (size_t)ch * 2);
	if (!buf) {
		stb_vorbis_close(v);
		return NV_DEC_FAILED;
	}
	for (;;) {
		int got = stb_vorbis_get_samples_short_interleaved(
			v, ch, buf, frames_max);
		if (got <= 0)
			break;
		if (sink(ctx, buf, (size_t)got, ch, rate) != 0)
			break;
	}
	free(buf);
	stb_vorbis_close(v);
	return NV_DEC_OK;
}

/* ---- MP3 (minimp3, public domain) --------------------------------------
 * The native image carries no mpg123 binary, so MP3 is decoded in-process
 * like the rest; pause/stop stay on the player child's process group. */
static int decode_mp3(const char *path, nv_pcm_sink_fn sink, void *ctx)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NV_DEC_FAILED;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0 || size > (256L << 20)) {
		fclose(f);
		return NV_DEC_FAILED;
	}
	unsigned char *data = malloc((size_t)size);
	if (!data) {
		fclose(f);
		return NV_DEC_FAILED;
	}
	size_t got = fread(data, 1, (size_t)size, f);
	fclose(f);
	if (got != (size_t)size) {
		free(data);
		return NV_DEC_FAILED;
	}
	mp3dec_t dec;
	mp3dec_init(&dec);
	mp3dec_frame_info_t info;
	int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
	size_t off = 0;
	int rc = NV_DEC_FAILED;
	int saw_frame = 0;
	int rate = 0, ch = 0;
	while (off < got) {
		int samples = mp3dec_decode_frame(&dec, data + off,
						  (int)(got - off), pcm, &info);
		if (info.frame_bytes <= 0)
			break;
		off += (size_t)info.frame_bytes;
		if (samples <= 0 || info.channels < 1)
			continue;
		if (!saw_frame) {
			rate = info.hz;
			ch = info.channels;
			if (rate < 8000 || ch > 8) {
				free(data);
				return NV_DEC_FAILED;
			}
			saw_frame = 1;
		}
		if (sink(ctx, pcm, (size_t)samples, info.channels,
			 info.hz > 0 ? info.hz : rate) != 0) {
			rc = NV_DEC_OK;
			break;
		}
	}
	free(data);
	if (saw_frame && rc == NV_DEC_FAILED)
		rc = NV_DEC_OK;
	return rc;
}

int nv_music_decode(const char *path, nv_pcm_sink_fn sink, void *ctx)
{
	if (!path || !sink)
		return NV_DEC_UNSUPPORTED;
	switch (nv_music_fmt(path)) {
	case FMT_WAV:
		return decode_wav(path, sink, ctx);
	case FMT_FLAC:
		return decode_flac(path, sink, ctx);
	case FMT_OGG:
		return decode_ogg(path, sink, ctx);
	case FMT_MP3:
		return decode_mp3(path, sink, ctx);
	default:
		return NV_DEC_UNSUPPORTED;
	}
}
