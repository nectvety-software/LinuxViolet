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
	/* Touch player page: tap toggles the controls, double-tap left/right
	 * seeks -/+10 s, the bottom bar scrubs, the speed button cycles
	 * playbackRate, and pinch zoom (window.__nvSetZoom, sent by the
	 * browser in video app mode) is a CSS transform on the <video>
	 * element so the compositor re-scales the decoded texture instead
	 * of pixelating an upscaled bitmap. Dragging pans while zoomed. */
	if (!controls) {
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
			"<video id=\"v\" src=\"%s\" playsinline preload=\"auto\" controls>"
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
			title_html, file_url, start_ms, loop ? "true" : "false");
	} else {
		fprintf(f,
			"<!doctype html><html><head><meta charset=\"utf-8\">"
			"<meta name=\"viewport\" content=\"width=device-width,"
			"initial-scale=1,user-scalable=no\">"
			"<title>%s</title><style>"
			"html,body{margin:0;padding:0;width:100%%;height:100%%;"
			"background:#000;overflow:hidden;touch-action:none}"
			"video{position:absolute;inset:0;width:100%%;height:100%%;"
			"object-fit:contain;background:#000;"
			"transform-origin:center center}"
			"#gesture{position:absolute;inset:0;z-index:2}"
			"#ui{position:absolute;inset:0;z-index:3;pointer-events:none;"
			"opacity:0;transition:opacity .25s;font-family:sans-serif}"
			"#ui.on{opacity:1}"
			"#topbar{position:absolute;top:0;left:0;right:0;height:56px;"
			"background:linear-gradient(rgba(0,0,0,.55),rgba(0,0,0,0))}"
			"#vtitle{position:absolute;left:14px;top:15px;color:#fff;"
			"font-size:15px;max-width:225px;white-space:nowrap;"
			"overflow:hidden;text-overflow:ellipsis}"
			"#speed{position:absolute;right:12px;top:11px;color:#fff;"
			"font-size:14px;background:rgba(255,255,255,.18);"
			"border-radius:14px;padding:6px 12px;pointer-events:auto}"
			"#bigplay{position:absolute;left:50%%;top:50%%;width:76px;"
			"height:76px;margin:-38px 0 0 -38px;border-radius:38px;"
			"background:rgba(0,0,0,.55);pointer-events:auto}"
			"#bigin{position:absolute;left:30px;top:22px;width:0;height:0;"
			"border-left:26px solid #fff;border-top:16px solid transparent;"
			"border-bottom:16px solid transparent}"
			"#flash{position:absolute;left:50%%;top:58%%;"
			"transform:translateX(-50%%);color:#fff;font-size:17px;"
			"background:rgba(0,0,0,.55);border-radius:16px;"
			"padding:7px 16px;opacity:0;transition:opacity .2s;"
			"pointer-events:none}"
			"#flash.on{opacity:1}"
			"#botbar{position:absolute;left:0;right:0;bottom:0;height:66px;"
			"background:linear-gradient(rgba(0,0,0,0),rgba(0,0,0,.62))}"
			"#play{position:absolute;left:8px;bottom:14px;width:42px;"
			"height:42px;color:#fff;font-size:19px;text-align:center;"
			"line-height:42px;pointer-events:auto}"
			"#cur{position:absolute;left:54px;bottom:27px;color:#e8e8e8;"
			"font-size:12px}"
			"#dur{position:absolute;right:12px;bottom:27px;color:#e8e8e8;"
			"font-size:12px}"
			"#seek{position:absolute;left:98px;right:54px;bottom:24px;"
			"height:26px;pointer-events:auto}"
			"#seek:before{content:'';position:absolute;left:0;right:0;"
			"top:11px;height:3px;background:rgba(255,255,255,.35);"
			"border-radius:2px}"
			"#fill{position:absolute;left:0;top:11px;height:3px;"
			"background:#ff5252;border-radius:2px;width:0}"
			"#knob{position:absolute;top:7px;width:15px;height:15px;"
			"margin-left:-7px;border-radius:8px;background:#ff5252;left:0}"
			"</style></head><body>"
			"<video id=\"v\" src=\"%s\" playsinline preload=\"auto\">"
			"</video>"
			"<div id=\"gesture\"></div>"
			"<div id=\"ui\" class=\"on\">"
			"<div id=\"topbar\"><div id=\"vtitle\">%s</div>"
			"<div id=\"speed\">1x</div></div>"
			"<div id=\"bigplay\" style=\"display:none\">"
			"<div id=\"bigin\"></div></div>"
			"<div id=\"flash\"></div>"
			"<div id=\"botbar\"><div id=\"play\">&#9654;</div>"
			"<div id=\"cur\">0:00</div>"
			"<div id=\"seek\"><div id=\"fill\"></div>"
			"<div id=\"knob\"></div></div>"
			"<div id=\"dur\">0:00</div></div>"
			"</div>"
			"<script>"
			"(function(){var v=document.getElementById('v');"
			"var start=%d;var loop=%s;"
			"var ui=document.getElementById('ui');"
			"var playBtn=document.getElementById('play');"
			"var big=document.getElementById('bigplay');"
			"var seek=document.getElementById('seek');"
			"var fill=document.getElementById('fill');"
			"var knob=document.getElementById('knob');"
			"var cur=document.getElementById('cur');"
			"var dur=document.getElementById('dur');"
			"var speedBtn=document.getElementById('speed');"
			"var flash=document.getElementById('flash');"
			"var gesture=document.getElementById('gesture');"
			"var speeds=[0.5,0.75,1,1.25,1.5,2];var si=2;"
			"var hideT=null,tapT=null,lastTap=0,lastZone=-1;"
			"var zoom=1,tx=0,ty=0,sx=0,sy=0,lx=0,ly=0,moved=false;"
			"function fmt(s){if(!isFinite(s)||s<0)s=0;"
			"var m=Math.floor(s/60);var q=Math.floor(s-m*60);"
			"return m+':'+(q<10?'0':'')+q;}"
			"function clampPan(){var mx=(zoom-1)*v.clientWidth/2;"
			"var my=(zoom-1)*v.clientHeight/2;"
			"if(tx>mx)tx=mx;if(tx<-mx)tx=-mx;"
			"if(ty>my)ty=my;if(ty<-my)ty=-my;}"
			"function applyT(){v.style.transform='translate('+tx+'px,'"
			"+ty+'px) scale('+zoom+')';}"
			"window.__nvSetZoom=function(z){zoom=Math.max(1,"
			"Math.min(4,z));if(zoom<=1.01){tx=0;ty=0;}clampPan();"
			"applyT();showUI();};"
			"function showUI(){ui.classList.add('on');"
			"clearTimeout(hideT);"
			"if(!v.paused)hideT=setTimeout(hideUI,3000);}"
			"function hideUI(){ui.classList.remove('on');"
			"if(tapT){clearTimeout(tapT);tapT=null;}}"
			"function toggleUI(){if(ui.classList.contains('on'))hideUI();"
			"else showUI();}"
			"function setPlayIcon(){playBtn.innerHTML=v.paused?"
			"'&#9654;':'&#10073;&#10073;';"
			"big.style.display=v.paused?'block':'none';}"
			"function playNow(){var p=v.play();"
			"if(p&&p.catch)p.catch(function(){});}"
			"function togglePlay(){if(v.paused)playNow();else v.pause();}"
			"function flashMsg(t){flash.textContent=t;"
			"flash.classList.add('on');clearTimeout(flash._t);"
			"flash._t=setTimeout(function(){flash.classList.remove('on');},"
			"450);}"
			"function seekBy(d){if(isFinite(v.duration))"
			"v.currentTime=Math.max(0,Math.min(v.duration,"
			"v.currentTime+d));flashMsg((d>0?'+':'')+d+'s');}"
			"function updSeek(){var fr=0;"
			"if(isFinite(v.duration)&&v.duration>0)"
			"fr=v.currentTime/v.duration;"
			"fill.style.width=(fr*100)+'%%';"
			"knob.style.left=(fr*100)+'%%';"
			"cur.textContent=fmt(v.currentTime);"
			"dur.textContent=fmt(v.duration);}"
			"v.addEventListener('timeupdate',updSeek);"
			"v.addEventListener('loadedmetadata',function(){"
			"if(start>0&&v.duration>0)v.currentTime=Math.min("
			"start/1000,v.duration-0.05);updSeek();playNow();});"
			"v.addEventListener('canplay',playNow);"
			"v.addEventListener('play',function(){setPlayIcon();showUI();});"
			"v.addEventListener('pause',function(){setPlayIcon();showUI();});"
			"v.addEventListener('ended',function(){"
			"if(loop){v.currentTime=0;playNow();}"
			"else{setPlayIcon();showUI();}});"
			"function onBtn(id,fn){document.getElementById(id)"
			".addEventListener('touchend',function(e){"
			"e.preventDefault();fn();},{passive:false});}"
			"onBtn('play',function(){togglePlay();showUI();});"
			"onBtn('bigplay',function(){togglePlay();showUI();});"
			"onBtn('speed',function(){si=(si+1)%%speeds.length;"
			"v.playbackRate=speeds[si];"
			"speedBtn.textContent=String(speeds[si])+'x';showUI();});"
			"function seekTo(e){if(!isFinite(v.duration)||"
			"v.duration<=0)return;var r=seek.getBoundingClientRect();"
			"var fr=(e.clientX-r.left)/Math.max(1,r.width);"
			"if(fr<0)fr=0;if(fr>1)fr=1;"
			"v.currentTime=fr*v.duration;updSeek();}"
			"seek.addEventListener('touchstart',function(e){"
			"e.preventDefault();seekTo(e.touches[0]);showUI();},"
			"{passive:false});"
			"seek.addEventListener('touchmove',function(e){"
			"e.preventDefault();seekTo(e.touches[0]);showUI();},"
			"{passive:false});"
			"gesture.addEventListener('touchstart',function(e){"
			"var t=e.touches[0];sx=lx=t.clientX;sy=ly=t.clientY;"
			"moved=false;if(zoom>1.01)hideUI();},{passive:false});"
			"gesture.addEventListener('touchmove',function(e){"
			"e.preventDefault();var t=e.touches[0];"
			"var dx=t.clientX-lx,dy=t.clientY-ly;lx=t.clientX;ly=t.clientY;"
			"if(Math.abs(t.clientX-sx)>12||Math.abs(t.clientY-sy)>12)"
			"moved=true;"
			"if(zoom>1.01&&moved){tx+=dx;ty+=dy;clampPan();applyT();}"
			"},{passive:false});"
			"gesture.addEventListener('touchend',function(e){"
			"e.preventDefault();"
			"if(moved){if(zoom>1.01)showUI();return;}"
			"var x=sx,w=window.innerWidth;"
			"var zone=x<w/3?0:(x>2*w/3?2:1);"
			"var now=Date.now();"
			"if(now-lastTap<320&&zone===lastZone){"
			"if(tapT){clearTimeout(tapT);tapT=null;}"
			"if(zone===0)seekBy(-10);else if(zone===2)seekBy(10);"
			"else togglePlay();"
			"lastTap=0;showUI();}"
			"else{lastTap=now;lastZone=zone;"
			"tapT=setTimeout(function(){tapT=null;"
			"if(v.paused){playNow();showUI();}else toggleUI();},320);}"
			"},{passive:false});"
			"document.addEventListener('contextmenu',function(e){"
			"e.preventDefault();});"
			"setPlayIcon();updSeek();showUI();"
			"})();"
			"</script></body></html>\n",
			title_html, file_url, title_html, start_ms,
			loop ? "true" : "false");
	}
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
		setenv("NOVA_APP_MODE", "video", 1);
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
	setenv("NOVA_APP_MODE", "video", 1);
	execl("/usr/bin/nova-browser", "nova-browser", (char *)NULL);
	set_err(err, errlen, "cannot start nova-browser: %s", strerror(errno));
	unlink(page);
	return -1;
}
