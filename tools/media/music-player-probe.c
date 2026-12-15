/* Small device probe for nova-music-player: plays one file for a few seconds
 * and prints the state the library reports. */
#include "nova-music-player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s FILE [seconds]\n", argv[0]);
		return 2;
	}
	int seconds = argc > 2 ? atoi(argv[2]) : 3;
	if (seconds < 1) seconds = 1;

	nv_music_t *m = nv_music_create();
	if (m == NULL) { fprintf(stderr, "create failed\n"); return 1; }
	const char *list[] = { argv[1] };
	if (nv_music_set_playlist(m, list, 1) != 1) {
		fprintf(stderr, "playlist failed\n");
		return 1;
	}
	if (nv_music_play(m, 0) != 0) {
		fprintf(stderr, "play failed: %s\n", nv_music_error(m));
		return 1;
	}
	for (int i = 0; i < seconds * 10; i++) {
		nv_music_poll(m);
		usleep(100 * 1000);
		if (i == 10) {
			printf("pause=%d ", nv_music_pause(m));
			nv_music_poll(m);
			printf("state=%d ", nv_music_state(m));
		}
		if (i == 15) {
			printf("resume=%d ", nv_music_resume(m));
			nv_music_poll(m);
			printf("state=%d ", nv_music_state(m));
		}
	}
	printf("\nstate=%d pos=%lld dur=%lld title='%s' err='%s'\n",
	       nv_music_state(m), (long long)nv_music_position(m),
	       (long long)nv_music_duration(m), nv_music_title(m),
	       nv_music_error(m));
	nv_music_stop(m);
	nv_music_destroy(m);
	return 0;
}
