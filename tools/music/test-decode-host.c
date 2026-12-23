/* Host test for tools/music/decode.c — every container the player supports. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode.h"

static int fails;

static void check(int cond, const char *what)
{
	if (cond) {
		printf("ok  %s\n", what);
	} else {
		printf("FAIL %s\n", what);
		fails++;
	}
}

struct count {
	long frames;
	int ch;
	int rate;
	int nonzero;
	int calls;
};

static int counting_sink(void *ctx, const int16_t *pcm, size_t frames, int ch,
			 int rate)
{
	struct count *c = ctx;
	c->frames += (long)frames;
	c->ch = ch;
	c->rate = rate;
	c->calls++;
	for (size_t i = 0; i < frames * (size_t)ch; i++)
		if (pcm[i] != 0) {
			c->nonzero = 1;
			break;
		}
	return 0;
}

static int decode(const char *path, struct count *c)
{
	memset(c, 0, sizeof(*c));
	return nv_music_decode(path, counting_sink, c);
}

int main(int argc, char **argv)
{
	const char *ogg = getenv("NV_TEST_OGG");
	const char *flac = getenv("NV_TEST_FLAC");
	const char *mp3 = getenv("NV_TEST_MP3");
	if (argc > 1 && !ogg)
		ogg = argv[1];
	if (argc > 2 && !flac)
		flac = argv[2];

	check(nv_music_fmt("a.mp3") == 2, "mp3 is detected");
	check(nv_music_fmt("a.WAV") == 1, "wav is detected case-insensitively");
	check(nv_music_fmt("a.flac") == 3, "flac is detected");
	check(nv_music_fmt("a.ogg") == 4 && nv_music_fmt("a.oga") == 4,
	      "ogg/oga are detected");
	check(nv_music_fmt("a.m4a") == 0 && nv_music_fmt("a.wma") == 0,
	      "unsupported containers report none");

	struct count c;
	check(decode("wav16.wav", &c) == NV_DEC_OK && c.frames == 4410 &&
		      c.ch == 2 && c.rate == 44100 && c.nonzero,
	      "16-bit stereo wav decodes to the expected frames");
	check(decode("wav8.wav", &c) == NV_DEC_OK && c.frames == 4410 &&
		      c.ch == 1 && c.nonzero,
	      "8-bit mono wav decodes");
	check(decode("wav24.wav", &c) == NV_DEC_OK && c.frames == 4410 &&
		      c.ch == 2 && c.nonzero,
	      "24-bit stereo wav decodes");
	check(decode("wavf32.wav", &c) == NV_DEC_OK && c.frames == 4410 &&
		      c.ch == 2 && c.nonzero,
	      "32-bit float wav decodes");

	if (mp3) {
		check(decode(mp3, &c) == NV_DEC_OK && c.frames > 1000 &&
			      c.ch > 0 && c.rate > 0 && c.nonzero,
		      "mp3 decodes in-process");
	} else {
		printf("skip mp3 sample (set NV_TEST_MP3)\n");
	}

	check(nv_music_decode("nope.m4a", counting_sink, &c) == NV_DEC_UNSUPPORTED,
	      "unsupported extension is reported as unsupported");
	check(nv_music_decode("broken.flac", counting_sink, &c) == NV_DEC_FAILED,
	      "a broken flac fails instead of crashing");
	check(nv_music_decode("missing.wav", counting_sink, &c) == NV_DEC_FAILED,
	      "a missing file fails cleanly");

	if (ogg) {
		check(decode(ogg, &c) == NV_DEC_OK && c.frames > 1000 &&
			      c.ch > 0 && c.rate > 0 && c.nonzero,
		      "ogg vorbis decodes");
	} else {
		printf("skip ogg sample (set NV_TEST_OGG)\n");
	}
	if (flac) {
		check(decode(flac, &c) == NV_DEC_OK && c.frames > 1000 &&
			      c.ch > 0 && c.rate > 0 && c.nonzero,
		      "flac decodes");
	} else {
		printf("skip flac sample (set NV_TEST_FLAC)\n");
	}

	if (fails) {
		printf("DECTEST FAILED (%d)\n", fails);
		return 1;
	}
	printf("DECTEST OK\n");
	return 0;
}
