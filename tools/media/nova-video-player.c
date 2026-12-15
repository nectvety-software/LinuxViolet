/* NovaLinux local-video helper - implementation (see nova-video-player.h). */
#define _GNU_SOURCE
#include "nova-video-player.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VIDEO_STATE_DIR "/opt/state/nova-video"

static void set_err(char *err, int errlen, const char *fmt, ...)
{
	if (err == NULL || errlen <= 0)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, (size_t)errlen, fmt, ap);
	va_end(ap);
}

static int url_safe(unsigned char c)
{
	return isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' ||
	       c == '/';
}

static void url_encode(const char *in, char *out, size_t outlen)
{
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
		if (url_safe(*p)) {
			if (o + 1 < outlen)
				out[o++] = (char)*p;
		} else {
			if (o + 3 < outlen)
				o += (size_t)snprintf(out + o, outlen - o, "%%%02X", *p);
		}
	}
	if (outlen > 0)
		out[o < outlen ? o : outlen - 1] = 0;
}

static void html_escape(const char *in, char *out, size_t outlen)
{
	size_t o = 0;
	for (const char *p = in; *p; p++) {
		const char *rep = NULL;
		if (*p == '&') rep = "&amp;";
		else if (*p == '<') rep = "&lt;";
		else if (*p == '>') rep = "&gt;";
		else if (*p == '"') rep = "&quot;";
		if (rep != NULL) {
			size_t n = strlen(rep);
			if (o + n < outlen) {
				memcpy(out + o, rep, n);
				o += n;
			}
		} else if (o + 1 < outlen) {
			out[o++] = *p;
		}
	}
	out[o < outlen ? o : outlen - 1] = 0;
}

static int mkdir_state(void)
{
	if (mkdir(VIDEO_STATE_DIR, 0755) == 0 || errno == EEXIST)
		return 0;
	return -1;
}

static int write_all(int fd, const void *buf, size_t len)
{
	const char *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, p + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

/* Chromium runs in the /opt/chromeroot chroot, where only /opt/state is
 * bind-mounted. A file under /opt/music therefore does not exist from the
 * browser's point of view. Hard-link (same ext4) or copy it into the state
 * directory before building the page. */
static int stage_media(const char *media_path, char *staged, size_t staged_len,
		       char *err, int errlen)
{
	const char *ext = strrchr(media_path, '.');
	char safe[12] = ".bin";
	if (ext != NULL && ext[1] != '\0') {
		size_t i = 0;
		safe[0] = '.';
		for (const char *p = ext + 1; *p && i + 2 < sizeof(safe); p++) {
			unsigned char c = (unsigned char)*p;
			if (!isalnum(c))
				break;
			safe[++i] = (char)c;
		}
		safe[i + 1] = '\0';
	}
	if (mkdir_state() != 0) {
		set_err(err, errlen, "cannot create " VIDEO_STATE_DIR ": %s",
			strerror(errno));
		return -1;
	}
	snprintf(staged, staged_len, VIDEO_STATE_DIR "/media%s", safe);
	unlink(staged);
	if (link(media_path, staged) == 0)
		return 0;

	/* Different filesystem or a filesystem without hard links. */
	int in = open(media_path, O_RDONLY);
	if (in < 0) {
		set_err(err, errlen, "cannot open %s: %s", media_path,
			strerror(errno));
		return -1;
	}
	int out = open(staged, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out < 0) {
		close(in);
		set_err(err, errlen, "cannot create %s: %s", staged,
			strerror(errno));
		return -1;
	}
	char buf[65536];
	for (;;) {
		ssize_t n = read(in, buf, sizeof(buf));
		if (n == 0)
			break;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(in); close(out); unlink(staged);
			set_err(err, errlen, "read %s: %s", media_path,
				strerror(errno));
			return -1;
		}
		if (write_all(out, buf, (size_t)n) != 0) {
			close(in); close(out); unlink(staged);
			set_err(err, errlen, "write %s: %s", staged,
				strerror(errno));
			return -1;
		}
	}
	close(in);
	if (close(out) != 0) {
		unlink(staged);
		set_err(err, errlen, "write %s: %s", staged, strerror(errno));
		return -1;
	}
	return 0;
}

int nv_video_page_write(const char *media_path, const char *page_path,
			const nv_video_options *opt, char *err, int errlen)
{
	if (media_path == NULL || page_path == NULL || media_path[0] != '/') {
		set_err(err, errlen, "media path must be absolute");
		return -1;
	}
	if (access(media_path, R_OK) != 0) {
		set_err(err, errlen, "cannot read %s: %s", media_path,
			strerror(errno));
		return -1;
	}
	if (mkdir_state() != 0) {
		set_err(err, errlen, "cannot create " VIDEO_STATE_DIR ": %s",
			strerror(errno));
		return -1;
	}

	char media_url[4096];
	char file_url[4200];
	url_encode(media_path, media_url, sizeof(media_url));
	snprintf(file_url, sizeof(file_url), "file://%s", media_url);

	char title[256] = "Video";
	if (opt != NULL && opt->title != NULL && opt->title[0] != 0)
		snprintf(title, sizeof(title), "%.200s", opt->title);
	char title_html[512];
	html_escape(title, title_html, sizeof(title_html));

	int loop = opt != NULL && opt->loop;
	int start_ms = opt != NULL && opt->start_ms > 0 ? opt->start_ms : 0;
	int controls = opt == NULL || opt->controls;

	FILE *f = fopen(page_path, "w");
	if (f == NULL) {
		set_err(err, errlen, "cannot write %s: %s", page_path,
			strerror(errno));
		return -1;
	}
	fprintf(f,
		"<!doctype html><html><head><meta charset=\"utf-8\">"
		"<meta name=\"viewport\" content=\"width=device-width,"
		"initial-scale=1,user-scalable=no\">"
		"<title>%s</title><style>"
		"html,body{margin:0;padding:0;width:100%%;height:100%%;"
		"background:#000;overflow:hidden}"
		"video{position:absolute;inset:0;width:100%%;height:100%%;"
		"object-fit:contain;background:#000}"
		"</style></head><body>"
		"<video id=\"v\" src=\"%s\" playsinline preload=\"auto\"%s%s>"
		"</video><script>"
		"(function(){var v=document.getElementById('v');var start=%d;"
		"var loop=%s;"
		"v.addEventListener('loadedmetadata',function(){"
		"if(start>0&&v.duration>0)v.currentTime=Math.min(start/1000,"
		"v.duration-0.05);"
		"var p=v.play();if(p&&p.catch)p.catch(function(){});});"
		"v.addEventListener('canplay',function(){"
		"var p=v.play();if(p&&p.catch)p.catch(function(){});});"
		"v.addEventListener('ended',function(){"
		"if(loop){v.currentTime=0;var p=v.play();if(p&&p.catch)p.catch("
		"function(){});}});"
		"})();"
		"</script></body></html>\n",
		title_html, file_url, controls ? " controls" : "",
		loop ? "" : "", start_ms, loop ? "true" : "false");
	int bad = ferror(f);
	if (fclose(f) != 0)
		bad = 1;
	if (bad) {
		set_err(err, errlen, "write failed: %s", strerror(errno));
		unlink(page_path);
		return -1;
	}
	return 0;
}

static void page_name(char *out, size_t len)
{
	snprintf(out, len, VIDEO_STATE_DIR "/page-%ld.html", (long)getpid());
}

pid_t nv_video_launch(const char *media_path, const nv_video_options *opt,
		      char *page_path, int page_len, char *err, int errlen)
{
	char page[512];
	page_name(page, sizeof(page));
	if (page_path != NULL && page_len > 0)
		snprintf(page_path, (size_t)page_len, "%s", page);
	char staged[1200];
	if (stage_media(media_path, staged, sizeof(staged), err, errlen) != 0)
		return -1;
	if (nv_video_page_write(staged, page, opt, err, errlen) != 0)
		return -1;

	char url[1024];
	snprintf(url, sizeof(url), "file://%s", page);

	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, errlen, "fork: %s", strerror(errno));
		unlink(page);
		return -1;
	}
	if (pid == 0) {
		setenv("NOVA_URL", url, 1);
		setenv("NOVA_APP_MODE", "youtube", 1);
		execl("/usr/bin/nova-browser", "nova-browser", (char *)NULL);
		_exit(127);
	}
	return pid;
}

int nv_video_play(const char *media_path, const nv_video_options *opt,
		  char *err, int errlen)
{
	char page[512];
	page_name(page, sizeof(page));
	char staged[1200];
	if (stage_media(media_path, staged, sizeof(staged), err, errlen) != 0)
		return -1;
	if (nv_video_page_write(staged, page, opt, err, errlen) != 0)
		return -1;

	char url[1024];
	snprintf(url, sizeof(url), "file://%s", page);

	setenv("NOVA_URL", url, 1);
	setenv("NOVA_APP_MODE", "youtube", 1);
	execl("/usr/bin/nova-browser", "nova-browser", (char *)NULL);
	set_err(err, errlen, "cannot start nova-browser: %s", strerror(errno));
	unlink(page);
	return -1;
}
