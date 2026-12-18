/* ai_voice.c - voice front-end for Nova AI.
 *
 * Pipeline (all on a private worker thread):
 *   tap mic -> /usr/bin/arecord -D hw:0,0 16 kHz mono -> /tmp/nova_voice.wav
 *           -> /usr/bin/whisper-cli (base-q5_1, vi) -> recognized text
 *           -> UI sends the text through the agent
 *           -> assistant reply -> /usr/bin/espeak-ng (vi) -> aplay hw:0,0
 *
 * Mixer routing is done by /usr/bin/nova-audio-route (TAS2563 speaker on
 * PRI_MI2S + WCD937x AMIC1 capture path, derived from the REDMI-NOTE-7-PRO
 * driver stack).  Playback goes straight to hw:0,0 because the default
 * softvol/dmix PCM is silent on this card; the OS media level is applied
 * through espeak-ng's amplitude option instead.
 *
 * Environment overrides: NOVA_AI_STT_MODEL, NOVA_AI_STT_PROMPT,
 * NOVA_AI_TTS_SPEED (words per minute, default 150).
 */
#define _GNU_SOURCE

#include "ai_voice.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WAV_REC       "/tmp/nova_voice.wav"
#define WAV_TTS       "/tmp/nova_voice_tts.wav"
#define TTS_PATH      "/opt/state/ai_tts"
#define MODEL_PATH    "/opt/state/ai_stt_model"
#define PROMPT_PATH   "/opt/state/ai_stt_prompt"
#define VOLUME_STATE  "/opt/state/volume_state"
#define DEFAULT_MODEL "/opt/model/ggml-base-q5_1.bin"
#define FALLBACK_MODEL "/opt/model/ggml-tiny-q5_1.bin"
#define DEFAULT_PROMPT "Pin, Wi-Fi, Bluetooth, tệp, thư mục, danh sách, cài đặt, ứng dụng, ngày giờ, nhiệt độ."
#define ROUTE_CMD     "/usr/bin/nova-audio-route"
#define ARECORD_CMD   "/usr/bin/arecord"
#define WHISPER_CMD   "/usr/bin/whisper-cli"
#define ESPEAK_CMD    "/usr/bin/espeak-ng"
#define APLAY_CMD     "/usr/bin/aplay"

struct ai_voice {
	pthread_t th;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int quit;

	int req_rec, req_rec_secs;
	int req_speak;
	char speak_text[AI_VOICE_TEXT_CAP];
	int stop_rec, stop_speak, cancel_all;

	int state;
	int tts_on;
	int ready;
	char text[AI_VOICE_TEXT_CAP];
	char msg[AI_VOICE_MSG_CAP];
	long long rec_start_ms;
	int rec_secs;

	pid_t child_pid;
	int have_child;
};

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* first line of a small text file, trailing blanks trimmed; -1 when absent */
static int read_text(const char *path, char *out, int cap)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	int n = (int)fread(out, 1, (size_t)(cap - 1), f);
	fclose(f);
	if (n < 0)
		n = 0;
	out[n] = 0;
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
			 out[n - 1] == ' ' || out[n - 1] == '\t'))
		out[--n] = 0;
	return n;
}

/* value of "key=N" in a key=value state file */
static int state_int(const char *path, const char *key, int def)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return def;
	char line[128];
	size_t kl = strlen(key);
	int val = def;
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			val = atoi(line + kl + 1);
			break;
		}
	}
	fclose(f);
	return val;
}

static void set_child(struct ai_voice *v, pid_t pid)
{
	pthread_mutex_lock(&v->mu);
	v->child_pid = pid > 0 ? pid : 0;
	v->have_child = pid > 0;
	pthread_mutex_unlock(&v->mu);
}

/* fork + exec `argv`; stdout goes to a pipe when `out_read` is non-NULL,
 * stderr always to /dev/null.  Returns the child pid or -1. */
static pid_t spawn_argv(char *const argv[], int *out_read, int capture_out)
{
	int pfd[2] = { -1, -1 };
	if (capture_out) {
		if (pipe(pfd) != 0)
			return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		if (capture_out) {
			close(pfd[0]);
			close(pfd[1]);
		}
		return -1;
	}
	if (pid == 0) {
		int dn = open("/dev/null", O_RDWR);
		if (capture_out)
			dup2(pfd[1], STDOUT_FILENO);
		else if (dn >= 0)
			dup2(dn, STDOUT_FILENO);
		if (dn >= 0)
			dup2(dn, STDERR_FILENO);
		if (capture_out) {
			close(pfd[0]);
			close(pfd[1]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	if (capture_out) {
		close(pfd[1]);
		*out_read = pfd[0];
	}
	return pid;
}

static void set_state(struct ai_voice *v, int st, const char *msg)
{
	pthread_mutex_lock(&v->mu);
	if (v->cancel_all) {
		st = AI_VOICE_IDLE;
		msg = "";
	}
	v->state = st;
	snprintf(v->msg, sizeof(v->msg), "%s", msg ? msg : "");
	pthread_mutex_unlock(&v->mu);
	pthread_cond_broadcast(&v->cv);
}

static void set_error(struct ai_voice *v, const char *msg)
{
	set_state(v, AI_VOICE_ERROR, msg);
}

/* wait for a child without capture; SIGTERMs it on cancel / stop_speak */
static void wait_simple(struct ai_voice *v, pid_t pid, int speaking)
{
	int st, killed = 0;
	for (;;) {
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || r < 0)
			break;
		usleep(25 * 1000);
		if (!killed) {
			pthread_mutex_lock(&v->mu);
			int stop = v->quit || v->cancel_all ||
				   (speaking ? v->stop_speak : 0);
			pthread_mutex_unlock(&v->mu);
			if (stop) {
				kill(pid, SIGTERM);
				killed = 1;
			}
		}
	}
	set_child(v, 0);
}

static void run_quiet(char *const argv[])
{
	int rd = -1;
	pid_t pid = spawn_argv(argv, &rd, 0);
	if (pid < 0)
		return;
	int st;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
}

static void ensure_route(struct ai_voice *v)
{
	(void)v;
	if (access(ROUTE_CMD, X_OK) != 0)
		return;
	char *argv[] = { (char *)ROUTE_CMD, "voice", NULL };
	run_quiet(argv);
}

static void find_model(char *out, int cap)
{
	const char *env = getenv("NOVA_AI_STT_MODEL");
	if (env && *env && access(env, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	if (read_text(MODEL_PATH, out, cap) > 0 && access(out, R_OK) == 0)
		return;
	if (access(DEFAULT_MODEL, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", DEFAULT_MODEL);
		return;
	}
	if (access(FALLBACK_MODEL, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", FALLBACK_MODEL);
		return;
	}
	snprintf(out, (size_t)cap, "%s", DEFAULT_MODEL);
}

static void find_prompt(char *out, int cap)
{
	const char *env = getenv("NOVA_AI_STT_PROMPT");
	if (env && *env) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	if (read_text(PROMPT_PATH, out, cap) > 0 && out[0])
		return;
	snprintf(out, (size_t)cap, "%s", DEFAULT_PROMPT);
}

/* trim + collapse whitespace; drop whisper's non-speech markers */
static void clean_stt(const char *in, char *out, int cap)
{
	int n = 0, sp = 0;
	for (const char *p = in; *p && n < cap - 1; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
			sp = n > 0;
			continue;
		}
		if (sp && n < cap - 2)
			out[n++] = ' ';
		sp = 0;
		out[n++] = (char)c;
	}
	out[n] = 0;
	while (n > 0 && out[n - 1] == ' ')
		out[--n] = 0;
	if (n > 0 && out[0] == '[' && out[n - 1] == ']')
		out[0] = 0;
	else if (strstr(out, "BLANK_AUDIO"))
		out[0] = 0;
}

/* plain text for espeak: strip markdown punctuation, collapse whitespace */
static void clean_tts(const char *in, char *out, int cap)
{
	int n = 0, sp = 0;
	for (const char *p = in; *p && n < cap - 4; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '`' || c == '*' || c == '#' || c == '_' || c == '|')
			continue;
		if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
			sp = n > 0;
			continue;
		}
		if (sp)
			out[n++] = ' ';
		sp = 0;
		out[n++] = (char)c;
	}
	out[n] = 0;
	while (n > 0 && out[n - 1] == ' ')
		out[--n] = 0;
}

/* run a command capturing stdout into out (up to cap-1 bytes).  Returns the
 * exit code, -1 on spawn failure, -2 on timeout. */
static int run_capture(struct ai_voice *v, char *const argv[], char *out,
		       int cap, int timeout_ms)
{
	out[0] = 0;
	int rd = -1;
	pid_t pid = spawn_argv(argv, &rd, 1);
	if (pid < 0)
		return -1;
	set_child(v, pid);
	int n = 0, killed = 0, timedout = 0;
	long long t0 = now_ms();
	for (;;) {
		struct pollfd p = { .fd = rd, .events = POLLIN };
		int pr = poll(&p, 1, 100);
		if (pr > 0) {
			char tmp[512];
			ssize_t r = read(rd, tmp, sizeof(tmp));
			if (r > 0) {
				for (ssize_t i = 0; i < r && n < cap - 1; i++)
					out[n++] = tmp[i];
				continue;
			}
			if (r == 0)
				break;
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr < 0 && errno != EINTR)
			break;
		long long el = now_ms() - t0;
		pthread_mutex_lock(&v->mu);
		int stop = v->quit || v->cancel_all;
		pthread_mutex_unlock(&v->mu);
		if (stop && !killed) {
			kill(pid, SIGTERM);
			killed = 1;
		}
		if (!killed && el > timeout_ms) {
			kill(pid, SIGKILL);
			killed = 2;
			timedout = 1;
		}
		if (killed == 2 && el > (long long)timeout_ms + 1500)
			break;
	}
	out[n] = 0;
	close(rd);
	int st = 0;
	for (;;) {
		pid_t r = waitpid(pid, &st, 0);
		if (r >= 0 || errno != EINTR)
			break;
	}
	set_child(v, 0);
	if (timedout)
		return -2;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void wait_record(struct ai_voice *v, pid_t pid, int secs)
{
	int st, killed = 0;
	long long t0 = now_ms();
	for (;;) {
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || r < 0)
			break;
		long long el = now_ms() - t0;
		pthread_mutex_lock(&v->mu);
		int stop = v->quit || v->cancel_all || v->stop_rec;
		pthread_mutex_unlock(&v->mu);
		if (stop && !killed) {
			kill(pid, SIGTERM);
			killed = 1;
		}
		if (!killed && el > (long long)secs * 1000 + 3000) {
			kill(pid, SIGKILL);
			killed = 2;
		}
		usleep(40 * 1000);
	}
	set_child(v, 0);
}

/* RMS / peak of a 16-bit PCM WAV; used to reject silent captures so whisper
 * never hallucinates text from room noise (measured floor: rms ~2.6,
 * peak <= 25; speech at the configured gains: rms 400-900). */
static int wav_stats(const char *path, double *rms_out, int *peak_out,
		     int *ms_out)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	unsigned char hdr[12];
	if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) ||
	    memcmp(hdr + 8, "WAVE", 4)) {
		fclose(f);
		return -1;
	}
	int rate = 16000, ch = 1, bits = 16;
	long data_off = -1;
	unsigned int data_len = 0;
	for (int guard = 0; guard < 32; guard++) {
		unsigned char ck[8];
		if (fread(ck, 1, 8, f) != 8)
			break;
		unsigned int sz = (unsigned)ck[4] | ((unsigned)ck[5] << 8) |
				  ((unsigned)ck[6] << 16) |
				  ((unsigned)ck[7] << 24);
		if (!memcmp(ck, "fmt ", 4)) {
			unsigned char fmt[16];
			if (fread(fmt, 1, 16, f) != 16)
				break;
			ch = fmt[2] | (fmt[3] << 8);
			rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) |
			       ((unsigned)fmt[7] << 24);
			bits = fmt[14] | (fmt[15] << 8);
			if (sz > 16)
				fseek(f, (long)(sz - 16), SEEK_CUR);
		} else if (!memcmp(ck, "data", 4)) {
			data_off = ftell(f);
			data_len = sz;
			break;
		} else {
			fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
		}
	}
	if (data_off < 0 || bits != 16 || ch < 1 || rate < 4000) {
		fclose(f);
		return -1;
	}
	fseek(f, data_off, SEEK_SET);
	enum { BLK = 4096 };
	short buf[BLK];
	unsigned int left = data_len;
	double sumsq = 0;
	long long frames = 0;
	int peak = 0;
	while (left >= 2) {
		unsigned int want = left < sizeof(buf) ? left : (unsigned int)sizeof(buf);
		size_t r = fread(buf, 1, want, f);
		if (r < 2)
			break;
		int ns = (int)(r / 2);
		for (int i = 0; i < ns; i++) {
			int s = buf[i];
			if (s < 0)
				s = -s;
			if (s > peak)
				peak = s;
			sumsq += (double)buf[i] * (double)buf[i];
		}
		frames += ns;
		left -= (unsigned int)r;
	}
	fclose(f);
	if (frames <= 0)
		return -1;
	*rms_out = sqrt(sumsq / (double)frames);
	*peak_out = peak;
	*ms_out = (int)(frames / ch * 1000 / rate);
	return 0;
}

static void do_record(struct ai_voice *v, int secs)
{
	if (secs < 1)
		secs = 1;
	if (secs > 15)
		secs = 15;
	if (access(ARECORD_CMD, X_OK) != 0) {
		set_error(v, "Thiếu arecord");
		return;
	}
	unlink(WAV_REC);
	pthread_mutex_lock(&v->mu);
	v->stop_rec = 0;
	v->rec_start_ms = now_ms();
	v->rec_secs = secs;
	v->state = AI_VOICE_LISTENING;
	snprintf(v->msg, sizeof(v->msg), "Đang nghe…");
	pthread_mutex_unlock(&v->mu);
	pthread_cond_broadcast(&v->cv);

	char dsecs[16];
	snprintf(dsecs, sizeof(dsecs), "%d", secs);
	char *argv[] = { (char *)ARECORD_CMD, "-D", "hw:0,0", "-f", "S16_LE",
			 "-r", "16000", "-c", "1", "-t", "wav", "-d", dsecs,
			 (char *)WAV_REC, NULL };
	int rd = -1;
	pid_t pid = spawn_argv(argv, &rd, 0);
	if (pid < 0) {
		set_error(v, "Không chạy được arecord");
		return;
	}
	set_child(v, pid);
	wait_record(v, pid, secs);
	struct stat sb;
	if (stat(WAV_REC, &sb) != 0 || sb.st_size < 6400) {
		unlink(WAV_REC);
		set_error(v, "Không ghi được âm thanh");
		return;
	}
	double rms = 0;
	int peak = 0, wms = 0;
	if (wav_stats(WAV_REC, &rms, &peak, &wms) == 0 &&
	    (wms < 300 || peak < 80 || rms < 12.0)) {
		unlink(WAV_REC);
		set_error(v, "Không nghe rõ, thử lại.");
		return;
	}
	pthread_mutex_lock(&v->mu);
	if (v->cancel_all) {
		pthread_mutex_unlock(&v->mu);
		unlink(WAV_REC);
		set_state(v, AI_VOICE_IDLE, "");
		return;
	}
	v->state = AI_VOICE_TRANSCRIBING;
	snprintf(v->msg, sizeof(v->msg), "Đang nhận dạng…");
	pthread_mutex_unlock(&v->mu);
	pthread_cond_broadcast(&v->cv);

	if (access(WHISPER_CMD, X_OK) != 0) {
		unlink(WAV_REC);
		set_error(v, "Thiếu whisper-cli");
		return;
	}
	char model[256];
	find_model(model, (int)sizeof(model));
	if (access(model, R_OK) != 0) {
		unlink(WAV_REC);
		set_error(v, "Thiếu mô hình nhận dạng");
		return;
	}
	char prompt[300];
	find_prompt(prompt, (int)sizeof(prompt));
	char *wargv[] = { (char *)WHISPER_CMD, "-m", model, "-f",
			  (char *)WAV_REC, "-l", "vi", "-nt", "-np", "-t", "6",
			  "-bs", "1", "-bo", "1", "--prompt", prompt, NULL };
	char out[1024];
	int rc = run_capture(v, wargv, out, (int)sizeof(out), 60000);
	unlink(WAV_REC);
	if (rc == -2) {
		set_error(v, "Nhận dạng quá lâu");
		return;
	}
	if (rc == -1) {
		set_error(v, "Không chạy được whisper-cli");
		return;
	}
	char text[AI_VOICE_TEXT_CAP];
	clean_stt(out, text, (int)sizeof(text));
	if (!text[0]) {
		if (rc != 0)
			set_error(v, "Lỗi whisper-cli");
		else
			set_error(v, "Không nghe rõ, thử lại.");
		return;
	}
	pthread_mutex_lock(&v->mu);
	if (v->cancel_all) {
		pthread_mutex_unlock(&v->mu);
		set_state(v, AI_VOICE_IDLE, "");
		return;
	}
	snprintf(v->text, sizeof(v->text), "%s", text);
	v->ready = 1;
	v->state = AI_VOICE_IDLE;
	v->msg[0] = 0;
	pthread_mutex_unlock(&v->mu);
	pthread_cond_broadcast(&v->cv);
}

static void do_speak(struct ai_voice *v, const char *text)
{
	char clean[AI_VOICE_TEXT_CAP];
	clean_tts(text, clean, (int)sizeof(clean));
	if (!clean[0])
		return;
	if (access(ESPEAK_CMD, X_OK) != 0) {
		set_error(v, "Thiếu espeak-ng");
		return;
	}
	int vol = state_int(VOLUME_STATE, "media", 50);
	int muted = state_int(VOLUME_STATE, "muted", 0);
	if (vol < 0)
		vol = 0;
	if (vol > 100)
		vol = 100;
	/* espeak -a is 0..200 (100 = normal); map the media level onto it. */
	int amp = 15 + (vol * 185) / 100;
	char volbuf[8];
	snprintf(volbuf, sizeof(volbuf), "%d", amp);
	const char *speed = getenv("NOVA_AI_TTS_SPEED");
	if (!speed || !*speed)
		speed = "150";

	pthread_mutex_lock(&v->mu);
	v->stop_speak = 0;
	v->state = AI_VOICE_SPEAKING;
	snprintf(v->msg, sizeof(v->msg), "Đang nói…");
	pthread_mutex_unlock(&v->mu);
	pthread_cond_broadcast(&v->cv);

	unlink(WAV_TTS);
	char *eargv[] = { (char *)ESPEAK_CMD, "-v", "vi", "-s", (char *)speed,
			  "-a", volbuf, "-w", (char *)WAV_TTS, clean, NULL };
	int rd = -1;
	pid_t pid = spawn_argv(eargv, &rd, 0);
	if (pid < 0) {
		set_error(v, "Không chạy được espeak-ng");
		return;
	}
	set_child(v, pid);
	wait_simple(v, pid, 0);
	struct stat sb;
	if (stat(WAV_TTS, &sb) != 0 || sb.st_size < 2000) {
		unlink(WAV_TTS);
		set_error(v, "Không tạo được giọng nói");
		return;
	}
	pthread_mutex_lock(&v->mu);
	int stop = v->cancel_all || v->stop_speak || v->quit;
	pthread_mutex_unlock(&v->mu);
	if (!muted && !stop) {
		char *aargv[] = { (char *)APLAY_CMD, "-q", "-D", "hw:0,0",
				  (char *)WAV_TTS, NULL };
		rd = -1;
		pid = spawn_argv(aargv, &rd, 0);
		if (pid >= 0) {
			set_child(v, pid);
			wait_simple(v, pid, 1);
		}
	}
	unlink(WAV_TTS);
	set_state(v, AI_VOICE_IDLE, "");
}

/* keep the error banner on screen for a moment; a new request wakes us */
static void error_hold(struct ai_voice *v, int ms)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += ms / 1000;
	ts.tv_nsec += (long)(ms % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	pthread_mutex_lock(&v->mu);
	while (!v->quit && !v->req_rec && !v->req_speak &&
	       v->state == AI_VOICE_ERROR)
		if (pthread_cond_timedwait(&v->cv, &v->mu, &ts) == ETIMEDOUT)
			break;
	if (v->state == AI_VOICE_ERROR) {
		v->state = AI_VOICE_IDLE;
		v->msg[0] = 0;
	}
	pthread_mutex_unlock(&v->mu);
}

static void *voice_thread(void *arg)
{
	struct ai_voice *v = arg;
	ensure_route(v);
	for (;;) {
		pthread_mutex_lock(&v->mu);
		while (!v->quit && !v->req_rec && !v->req_speak)
			pthread_cond_wait(&v->cv, &v->mu);
		if (v->quit) {
			pthread_mutex_unlock(&v->mu);
			break;
		}
		int rec = 0, secs = 5, speak = 0;
		char stext[AI_VOICE_TEXT_CAP];
		if (v->req_speak) {
			speak = 1;
			snprintf(stext, sizeof(stext), "%s", v->speak_text);
			v->req_speak = 0;
		} else {
			rec = 1;
			secs = v->req_rec_secs;
			v->req_rec = 0;
		}
		v->cancel_all = 0;
		pthread_mutex_unlock(&v->mu);
		if (rec)
			do_record(v, secs);
		else if (speak)
			do_speak(v, stext);
		pthread_mutex_lock(&v->mu);
		int err = v->state == AI_VOICE_ERROR && !v->cancel_all;
		pthread_mutex_unlock(&v->mu);
		if (err)
			error_hold(v, 3500);
	}
	return NULL;
}

struct ai_voice *ai_voice_new(void)
{
	struct ai_voice *v = calloc(1, sizeof(*v));
	if (!v)
		return NULL;
	pthread_mutex_init(&v->mu, NULL);
	pthread_cond_init(&v->cv, NULL);
	v->state = AI_VOICE_IDLE;
	v->tts_on = 1;
	char b[16];
	if (read_text(TTS_PATH, b, sizeof(b)) > 0)
		v->tts_on = atoi(b) ? 1 : 0;
	if (pthread_create(&v->th, NULL, voice_thread, v) != 0) {
		pthread_mutex_destroy(&v->mu);
		pthread_cond_destroy(&v->cv);
		free(v);
		return NULL;
	}
	return v;
}

void ai_voice_free(struct ai_voice *v)
{
	if (!v)
		return;
	pthread_mutex_lock(&v->mu);
	v->quit = 1;
	v->req_rec = 0;
	v->req_speak = 0;
	v->stop_rec = 1;
	v->stop_speak = 1;
	v->cancel_all = 1;
	if (v->have_child && v->child_pid > 0)
		kill(v->child_pid, SIGTERM);
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	pthread_join(v->th, NULL);
	pthread_mutex_destroy(&v->mu);
	pthread_cond_destroy(&v->cv);
	free(v);
}

void ai_voice_info_get(struct ai_voice *v, struct ai_voice_info *out)
{
	memset(out, 0, sizeof(*out));
	if (!v)
		return;
	pthread_mutex_lock(&v->mu);
	out->state = v->state;
	out->tts_on = v->tts_on;
	out->rec_secs = v->rec_secs;
	out->rec_ms = (v->state == AI_VOICE_LISTENING && v->rec_start_ms)
			      ? (int)(now_ms() - v->rec_start_ms) : 0;
	out->ready = v->ready;
	snprintf(out->text, sizeof(out->text), "%s", v->text);
	snprintf(out->msg, sizeof(out->msg), "%s", v->msg);
	pthread_mutex_unlock(&v->mu);
}

int ai_voice_start_recording(struct ai_voice *v, int secs)
{
	if (!v)
		return -1;
	if (secs < 1)
		secs = 1;
	if (secs > 15)
		secs = 15;
	pthread_mutex_lock(&v->mu);
	int st = v->state;
	if (v->req_rec || v->req_speak || st == AI_VOICE_LISTENING ||
	    st == AI_VOICE_TRANSCRIBING) {
		pthread_mutex_unlock(&v->mu);
		return -1;
	}
	if (st == AI_VOICE_SPEAKING)
		v->stop_speak = 1;      /* barge in: stop talking, then listen */
	v->req_rec = 1;
	v->req_rec_secs = secs;
	v->ready = 0;
	v->text[0] = 0;
	v->state = AI_VOICE_LISTENING;
	v->rec_start_ms = now_ms();
	v->rec_secs = secs;
	snprintf(v->msg, sizeof(v->msg), "Đang nghe…");
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
	return 0;
}

void ai_voice_stop_recording(struct ai_voice *v)
{
	if (!v)
		return;
	pthread_mutex_lock(&v->mu);
	v->stop_rec = 1;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
}

void ai_voice_speak(struct ai_voice *v, const char *text)
{
	if (!v || !text || !*text)
		return;
	pthread_mutex_lock(&v->mu);
	if (!v->tts_on || v->req_rec || v->state == AI_VOICE_LISTENING ||
	    v->state == AI_VOICE_TRANSCRIBING) {
		pthread_mutex_unlock(&v->mu);
		return;
	}
	if (v->req_speak || v->state == AI_VOICE_SPEAKING)
		v->stop_speak = 1;      /* replace the utterance being spoken */
	snprintf(v->speak_text, sizeof(v->speak_text), "%s", text);
	v->req_speak = 1;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
}

void ai_voice_stop_speaking(struct ai_voice *v)
{
	if (!v)
		return;
	pthread_mutex_lock(&v->mu);
	v->stop_speak = 1;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
}

void ai_voice_cancel(struct ai_voice *v)
{
	if (!v)
		return;
	pthread_mutex_lock(&v->mu);
	v->req_rec = 0;
	v->req_speak = 0;
	v->stop_rec = 1;
	v->stop_speak = 1;
	v->cancel_all = 1;
	v->ready = 0;
	v->text[0] = 0;
	v->state = AI_VOICE_IDLE;
	v->msg[0] = 0;
	if (v->have_child && v->child_pid > 0)
		kill(v->child_pid, SIGTERM);
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
}

int ai_voice_take_text(struct ai_voice *v, char *out, int cap)
{
	if (!v || !out || cap <= 0)
		return 0;
	int got = 0;
	pthread_mutex_lock(&v->mu);
	if (v->ready && v->text[0]) {
		snprintf(out, (size_t)cap, "%s", v->text);
		v->ready = 0;
		v->text[0] = 0;
		got = 1;
	}
	pthread_mutex_unlock(&v->mu);
	return got;
}

void ai_voice_set_tts(struct ai_voice *v, int on)
{
	if (!v)
		return;
	on = on ? 1 : 0;
	FILE *f = fopen(TTS_PATH, "w");
	if (f) {
		fprintf(f, "%d\n", on);
		fclose(f);
	}
	pthread_mutex_lock(&v->mu);
	v->tts_on = on;
	if (!on)
		v->stop_speak = 1;
	pthread_cond_broadcast(&v->cv);
	pthread_mutex_unlock(&v->mu);
}

int ai_voice_tts_on(struct ai_voice *v)
{
	if (!v)
		return 0;
	pthread_mutex_lock(&v->mu);
	int on = v->tts_on;
	pthread_mutex_unlock(&v->mu);
	return on;
}
