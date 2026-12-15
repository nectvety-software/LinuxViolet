/* NovaLinux local-video playback helper.
 *
 * The OS has no native H.264/VP8 decoder outside Chromium: the only proven
 * video path on violet is Chromium's Blink/ffmpeg stack. This library builds
 * a small local HTML5 page for one media file and hands it to the existing
 * Chromium-backed `nova-browser` in its chromeless app mode.
 *
 * It is not an embedded video surface. A caller that owns the display must
 * release it before nv_video_play(), exactly like launching any fullscreen
 * app; the shell does this when it starts /usr/bin/nova-video.
 */
#ifndef NOVA_VIDEO_PLAYER_H
#define NOVA_VIDEO_PLAYER_H

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nv_video_options {
	int loop;          /* restart at end */
	int start_ms;      /* initial position, 0 = beginning */
	int controls;      /* show HTML5 controls (default 1) */
	const char *title; /* page title, may be NULL */
} nv_video_options;

/* Writes a self-contained page for media_path. Returns 0 or -1 with err set
 * (err may be NULL). The page is a normal file under /opt/state/nova-video. */
int nv_video_page_write(const char *media_path, const char *page_path,
			const nv_video_options *opt, char *err, int errlen);

/* Forks nova-browser on the page. Returns the child pid, or -1. The caller
 * must waitpid() it. The page file is removed by nv_video_play(), not here. */
pid_t nv_video_launch(const char *media_path, const nv_video_options *opt,
		      char *page_path, int page_len, char *err, int errlen);

/* Blocking fullscreen playback. Builds the page, starts nova-browser and
 * waits for it to exit. Returns 0 on a clean exit, -1 on failure. */
int nv_video_play(const char *media_path, const nv_video_options *opt,
		  char *err, int errlen);

#ifdef __cplusplus
}
#endif

#endif /* NOVA_VIDEO_PLAYER_H */
