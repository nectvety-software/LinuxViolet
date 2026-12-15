/* nova-video - local video playback via the Chromium-backed browser.
 * Thin main over nova-video-player: builds an HTML5 page for the file and
 * hands it to nova-browser in chromeless app mode (replacing this process).
 */
#include <stdio.h>

#include "nova-video-player.h"

int main(int argc, char **argv)
{
	if (argc < 2)
		return 2;
	char err[256] = "";
	nv_video_options opt = { .controls = 1 };
	int rc = nv_video_play(argv[1], &opt, err, sizeof(err));
	if (rc != 0 && err[0])
		fprintf(stderr, "nova-video: %s\n", err);
	return rc != 0;
}
