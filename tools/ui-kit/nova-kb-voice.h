/* Voice dictation for the shared OS keyboard.
 *
 * The keyboard toolbar mic button (tool index 6) toggles a background helper
 * (/usr/bin/nova-kb-voice) that records the microphone through the violet
 * audio route (nova-audio-route mic -> arecord -> whisper-cli) and writes the
 * recognized UTF-8 text to the state directory.  Apps stay responsive: they
 * call kb_voice_poll() from their main loop and insert the returned text into
 * the focused field.  Header-only so every nova-ui app/QEAF host/shell can use
 * it without an extra link dependency.
 */
#ifndef NOVA_KB_VOICE_H
#define NOVA_KB_VOICE_H

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define KB_VOICE_DIR_DEFAULT "/tmp/nova-kb-voice"
#define KB_VOICE_BIN_DEFAULT "/usr/bin/nova-kb-voice"
#define KB_VOICE_SECS_DEFAULT 8

#define KB_VOICE_IDLE 0
#define KB_VOICE_LISTENING 1
#define KB_VOICE_TRANSCRIBING 2
#define KB_VOICE_DONE 3
#define KB_VOICE_ERROR 4

static inline const char *kb_voice_dir(void)
{
	const char *env = getenv("NOVA_KB_VOICE_DIR");
	return env && *env ? env : KB_VOICE_DIR_DEFAULT;
}

static inline const char *kb_voice_bin(void)
{
	const char *env = getenv("NOVA_KB_VOICE_BIN");
	return env && *env ? env : KB_VOICE_BIN_DEFAULT;
}

static inline int kb_voice_path(char *out, size_t cap, const char *name)
{
	int n = snprintf(out, cap, "%s/%s", kb_voice_dir(), name);
	return n > 0 && (size_t)n < cap ? 0 : -1;
}

static inline int kb_voice_read(const char *name, char *out, int cap)
{
	char path[256];
	if (!out || cap <= 0)
		return -1;
	out[0] = '\0';
	if (kb_voice_path(path, sizeof(path), name) != 0)
		return -1;
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	int n = (int)fread(out, 1, (size_t)(cap - 1), f);
	fclose(f);
	if (n < 0)
		n = 0;
	out[n] = '\0';
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
			 out[n - 1] == ' ' || out[n - 1] == '\t'))
		out[--n] = '\0';
	return n;
}

static inline int kb_voice_write(const char *name, const char *text)
{
	char path[256], tmp[300];
	if (kb_voice_path(path, sizeof(path), name) != 0)
		return -1;
	(void)mkdir(kb_voice_dir(), 0700);
	snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return -1;
	int ok = fputs(text ? text : "", f) >= 0;
	if (fclose(f) != 0)
		ok = 0;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static inline void kb_voice_unlink(const char *name)
{
	char path[256];
	if (kb_voice_path(path, sizeof(path), name) == 0)
		unlink(path);
}

static inline int kb_voice_parse_state(const char *st)
{
	if (!st)
		return KB_VOICE_IDLE;
	if (!strcmp(st, "listening") || !strcmp(st, "starting"))
		return KB_VOICE_LISTENING;
	if (!strcmp(st, "transcribing"))
		return KB_VOICE_TRANSCRIBING;
	if (!strcmp(st, "done"))
		return KB_VOICE_DONE;
	if (!strcmp(st, "error"))
		return KB_VOICE_ERROR;
	return KB_VOICE_IDLE;
}

/* Current UI state (KB_VOICE_*) and its Vietnamese status message. */
static inline int kb_voice_ui_state(char *msg, int msg_cap)
{
	char st[32];
	int n = kb_voice_read("state", st, sizeof(st));
	int code = n > 0 ? kb_voice_parse_state(st) : KB_VOICE_IDLE;
	if (msg && msg_cap > 0) {
		msg[0] = '\0';
		if (code == KB_VOICE_LISTENING ||
		    code == KB_VOICE_TRANSCRIBING ||
		    code == KB_VOICE_ERROR) {
			char m[160];
			if (kb_voice_read("msg", m, sizeof(m)) > 0)
				snprintf(msg, (size_t)msg_cap, "%s", m);
		}
	}
	return code;
}

static inline int kb_voice_active(void)
{
	int code = kb_voice_ui_state(NULL, 0);
	return code == KB_VOICE_LISTENING || code == KB_VOICE_TRANSCRIBING;
}

static inline int kb_voice_start(int secs)
{
	const char *bin = kb_voice_bin();
	if (access(bin, X_OK) != 0)
		return -1;
	if (secs < 1)
		secs = 1;
	if (secs > 15)
		secs = 15;
	(void)mkdir(kb_voice_dir(), 0700);
	kb_voice_unlink("stop");
	kb_voice_unlink("cancel");
	kb_voice_unlink("text");
	kb_voice_unlink("msg");
	kb_voice_write("state", "listening\n");
	kb_voice_write("msg", "Đang nghe…");
	pid_t p = fork();
	if (p < 0)
		return -1;
	if (p == 0) {
		(void)setsid();
		pid_t g = fork();
		if (g == 0) {
			int dn = open("/dev/null", 0);
			if (dn >= 0) {
				dup2(dn, 0);
				dup2(dn, 1);
				dup2(dn, 2);
				if (dn > 2)
					close(dn);
			}
			char s[16];
			snprintf(s, sizeof(s), "%d", secs);
			execl(bin, "nova-kb-voice", "run", s, (char *)NULL);
			_exit(127);
		}
		_exit(g < 0 ? 1 : 0);
	}
	int st;
	while (waitpid(p, &st, 0) < 0 && errno == EINTR) {
	}
	return 0;
}

static inline void kb_voice_cancel(void);

static inline int kb_voice_toggle(int secs)
{
	int code = kb_voice_ui_state(NULL, 0);
	if (code == KB_VOICE_LISTENING) {
		/* Stop capturing now; the helper finalizes the WAV and transcribes. */
		kb_voice_write("stop", "1\n");
		return 0;
	}
	if (code == KB_VOICE_TRANSCRIBING) {
		kb_voice_cancel();
		return 0;
	}
	return kb_voice_start(secs > 0 ? secs : KB_VOICE_SECS_DEFAULT) == 0 ? 1 : -1;
}

static inline void kb_voice_cancel(void)
{
	kb_voice_write("cancel", "1\n");
	kb_voice_unlink("stop");
	kb_voice_write("state", "idle\n");
	kb_voice_unlink("text");
	kb_voice_unlink("msg");
}

/* Returns 1 with the recognized text, -1 with an error message, or 0 while
 * idle/listening/transcribing. Result files are consumed once. */
static inline int kb_voice_poll(char *text, int text_cap, char *err, int err_cap)
{
	char st[32];
	int n = kb_voice_read("state", st, sizeof(st));
	if (n <= 0)
		return 0;
	int code = kb_voice_parse_state(st);
	if (code == KB_VOICE_DONE) {
		char out[1024];
		int got = kb_voice_read("text", out, sizeof(out));
		kb_voice_unlink("state");
		kb_voice_unlink("text");
		kb_voice_unlink("msg");
		kb_voice_unlink("stop");
		kb_voice_unlink("cancel");
		if (got > 0) {
			if (text && text_cap > 0) {
				size_t n = strlen(out);
				if (n >= (size_t)text_cap)
					n = (size_t)text_cap - 1;
				memcpy(text, out, n);
				text[n] = '\0';
			}
			return 1;
		}
		if (err && err_cap > 0)
			snprintf(err, (size_t)err_cap, "Không nghe rõ, thử lại.");
		return -1;
	}
	if (code == KB_VOICE_ERROR) {
		char msg[160];
		int got = kb_voice_read("msg", msg, sizeof(msg));
		kb_voice_unlink("state");
		kb_voice_unlink("text");
		kb_voice_unlink("msg");
		kb_voice_unlink("stop");
		kb_voice_unlink("cancel");
		if (err && err_cap > 0) {
			const char *src = got > 0 ? msg
						  : "Không nhận dạng được giọng nói.";
			size_t n = strlen(src);
			if (n >= (size_t)err_cap)
				n = (size_t)err_cap - 1;
			memcpy(err, src, n);
			err[n] = '\0';
		}
		return -1;
	}
	return 0;
}

#endif /* NOVA_KB_VOICE_H */
