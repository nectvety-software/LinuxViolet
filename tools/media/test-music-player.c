/* Host test for nova-music-player. Uses fake mpg123/aplay executables so the
 * suite needs no sound card and no real media files. */
#define _GNU_SOURCE
#include "nova-music-player.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static int failures;

#define CHECK(cond, msg) do { \
	if(!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); failures++; } \
	else printf("ok: %s\n", msg); \
} while(0)

static void put32(FILE *f, unsigned v)
{
	fputc(v & 255, f); fputc((v >> 8) & 255, f);
	fputc((v >> 16) & 255, f); fputc((v >> 24) & 255, f);
}

static void put16(FILE *f, unsigned v)
{
	fputc(v & 255, f); fputc((v >> 8) & 255, f);
}

static void write_wav(const char *path, int rate, int channels, int ms)
{
	FILE *f = fopen(path, "wb");
	if (f == NULL) { perror(path); exit(2); }
	int samples = rate * ms / 1000;
	int data = samples * channels * 2;
	fwrite("RIFF", 1, 4, f); put32(f, 36 + data); fwrite("WAVE", 1, 4, f);
	fwrite("fmt ", 1, 4, f); put32(f, 16);
	put16(f, 1); put16(f, channels); put32(f, rate);
	put32(f, rate * channels * 2); put16(f, channels * 2); put16(f, 16);
	fwrite("data", 1, 4, f); put32(f, data);
	for (int i = 0; i < samples; i++) {
		double v = sin(2.0 * 3.14159265358979 * 440.0 * i / rate) * 8000;
		for (int c = 0; c < channels; c++)
			put16(f, (unsigned)(int)(v + 32768));
	}
	fclose(f);
}

static void make_fake(const char *path, const char *body)
{
	FILE *f = fopen(path, "w");
	if (f == NULL) { perror(path); exit(2); }
	fprintf(f, "#!/bin/sh\n%s\n", body);
	fclose(f);
	chmod(path, 0755);
}

static void make_fake_mp3(const char *path)
{
	FILE *f = fopen(path, "w");
	if (f == NULL) { perror(path); exit(2); }
	fputs("#!/usr/bin/env python3\n"
	      "import os,sys\n"
	      "log=os.environ.get('FAKE_MPG123_LOG','/tmp/fake-mpg123.log')\n"
	      "open(log,'a').write('ARGV '+' '.join(sys.argv)+'\\n')\n"
	      "print('@R MPG123 (ThOr) v11',flush=True)\n"
	      "print('@P 2',flush=True)\n"
	      "print('@F 0 0 0.00 5.00',flush=True)\n"
	      "for line in sys.stdin:\n"
	      "    open(log,'a').write('CMD '+line)\n"
	      "    if line.startswith('PAUSE'): print('@P 1',flush=True)\n"
	      "    elif line.startswith('JUMP'): print('@J 0',flush=True); print('@F 0 0 1.00 4.00',flush=True); print('@P 2',flush=True)\n"
	      "    elif line.startswith('STOP'): print('@P 0',flush=True)\n"
	      "    elif line.startswith('QUIT'): break\n", f);
	fclose(f);
	chmod(path, 0755);
}

static void poll_until(nv_music_t *m, int ms)
{
	for (int i = 0; i < ms / 20; i++) {
		nv_music_poll(m);
		usleep(20 * 1000);
	}
}

int main(void)
{
	char dir[] = "/tmp/nova-music-test-XXXXXX";
	if (mkdtemp(dir) == NULL) { perror("mkdtemp"); return 2; }

	char wav[512], mp3[512], fakebin[512], log[512];
	snprintf(wav, sizeof(wav), "%s/tone.wav", dir);
	snprintf(mp3, sizeof(mp3), "%s/tone.mp3", dir);
	snprintf(fakebin, sizeof(fakebin), "%s/bin", dir);
	snprintf(log, sizeof(log), "%s/fake.log", dir);
	mkdir(fakebin, 0755);
	write_wav(wav, 8000, 1, 600);
	make_fake(mp3, "not real mp3 data");

	char aplay[512], mpg[512];
	snprintf(aplay, sizeof(aplay), "%s/aplay", fakebin);
	snprintf(mpg, sizeof(mpg), "%s/mpg123", fakebin);
	make_fake(aplay, "echo \"aplay $*\" >> \"$FAKE_APLAY_LOG\"; cat >/dev/null; sleep 1.5; exit 0");
	make_fake_mp3(mpg);
	setenv("FAKE_APLAY_LOG", log, 1);
	setenv("FAKE_MPG123_LOG", log, 1);
	char path[1024];
	snprintf(path, sizeof(path), "%s:%s", fakebin, getenv("PATH") ?: "");
	setenv("PATH", path, 1);

	nv_music_t *m = nv_music_create();
	CHECK(m != NULL, "create");
	if (m == NULL) return 2;

	const char *list[] = { wav, mp3 };
	CHECK(nv_music_set_playlist(m, list, 2) == 2, "set playlist");
	CHECK(nv_music_count(m) == 2, "playlist count");

	CHECK(nv_music_play(m, 0) == 0, "play wav");
	poll_until(m, 120);
	CHECK(nv_music_state(m) == NV_MUSIC_PLAYING, "wav playing");
	CHECK(nv_music_duration(m) > 500 && nv_music_duration(m) < 700,
	      "wav duration");
	CHECK(nv_music_position(m) >= 0, "wav position");

	CHECK(nv_music_pause(m) == 0, "wav pause");
	CHECK(nv_music_state(m) == NV_MUSIC_PAUSED, "wav paused");
	CHECK(nv_music_resume(m) == 0, "wav resume");
	CHECK(nv_music_state(m) == NV_MUSIC_PLAYING, "wav resumed");

	CHECK(nv_music_seek(m, 300) == 0, "wav seek");
	CHECK(nv_music_position(m) >= 250, "wav seek position");

	CHECK(nv_music_play(m, 1) == 0, "play mp3");
	poll_until(m, 200);
	CHECK(nv_music_state(m) == NV_MUSIC_PLAYING, "mp3 playing");
	CHECK(nv_music_duration(m) >= 4900 && nv_music_duration(m) <= 5100,
	      "mp3 duration from @F");
	CHECK(nv_music_seek(m, 1000) == 0, "mp3 seek");
	poll_until(m, 100);
	CHECK(nv_music_pause(m) == 0, "mp3 pause");
	CHECK(nv_music_state(m) == NV_MUSIC_PAUSED, "mp3 paused");
	CHECK(nv_music_resume(m) == 0, "mp3 resume");
	CHECK(nv_music_stop(m) == 0, "mp3 stop");
	CHECK(nv_music_state(m) == NV_MUSIC_STOPPED, "mp3 stopped");

	FILE *lf = fopen(log, "r");
	CHECK(lf != NULL, "fake backend log");
	if (lf != NULL) {
		char line[512], all[8192] = "";
		while (fgets(line, sizeof(line), lf) != NULL) {
			strncat(all, line, sizeof(all) - strlen(all) - 1);
		}
		fclose(lf);
		CHECK(strstr(all, "JUMP") != NULL, "mp3 JUMP command sent");
		CHECK(strstr(all, "aplay") != NULL, "aplay invoked");
	}

	CHECK(nv_music_set_repeat(m, NV_MUSIC_REPEAT_ALL) == 0, "repeat all");
	CHECK(nv_music_set_volume(m, 40) == 0 && nv_music_volume(m) == 40,
	      "volume");
	nv_music_destroy(m);
	printf("%s\n", failures ? "TESTS FAILED" : "ALL TESTS PASSED");
	return failures ? 1 : 0;
}
