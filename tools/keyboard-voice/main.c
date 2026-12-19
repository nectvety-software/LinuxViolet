/* nova-kb-voice - microphone -> offline STT worker for the shared OS keyboard.
 *
 * Invoked detached by the keyboard client (nova-kb-voice.h):
 *   nova-kb-voice run [seconds]
 *
 * Pipeline (same audio route/whisper stack as Nova AI):
 *   /usr/bin/nova-audio-route mic
 *   /usr/bin/arecord -D hw:0,0 -f S16_LE -r 16000 -c 1 -t wav -d N
 *   /usr/bin/whisper-cli -m <model> -f <wav> -l vi -nt -np ...
 *
 * State files in $NOVA_KB_VOICE_DIR (default /tmp/nova-kb-voice):
 *   state  : listening | transcribing | done | error | idle
 *   msg    : status/error text (UTF-8, Vietnamese)
 *   text   : recognized text when state=done
 *   stop   : created by the client to finish recording early
 *   cancel : created by the client to abort capture/transcription
 *
 * Environment overrides (used by host tests and advanced setups):
 *   NOVA_KB_VOICE_DIR, NOVA_KB_VOICE_ARECORD, NOVA_KB_VOICE_WHISPER,
 *   NOVA_KB_VOICE_ROUTE, NOVA_KB_VOICE_MODEL, NOVA_KB_VOICE_PROMPT,
 *   NOVA_AI_STT_MODEL, NOVA_AI_STT_PROMPT
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_DIR "/tmp/nova-kb-voice"
#define ARECORD_DEFAULT "/usr/bin/arecord"
#define WHISPER_DEFAULT "/usr/bin/whisper-cli"
#define ROUTE_DEFAULT "/usr/bin/nova-audio-route"
#define MODEL_DEFAULT "/opt/model/ggml-base-q5_1.bin"
#define MODEL_FALLBACK "/opt/model/ggml-tiny-q5_1.bin"
#define MODEL_STATE "/opt/state/ai_stt_model"
#define PROMPT_STATE "/opt/state/ai_stt_prompt"
#define PROMPT_DEFAULT "Xin chào, cảm ơn, Wi-Fi, mật khẩu, Bluetooth, cài đặt, ứng dụng, tệp, thư mục, tin nhắn, ghi chú."

static const char *g_dir;

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void path_of(char *out, size_t cap, const char *name)
{
	snprintf(out, cap, "%s/%s", g_dir, name);
}

static int has_file(const char *name)
{
	char p[256];
	path_of(p, sizeof(p), name);
	return access(p, F_OK) == 0;
}

static void unlink_file(const char *name)
{
	char p[256];
	path_of(p, sizeof(p), name);
	unlink(p);
}

static int write_file_atomic(const char *name, const char *text)
{
	char p[256], tmp[300];
	path_of(p, sizeof(p), name);
	snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", p, (long)getpid());
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return -1;
	int ok = fputs(text ? text : "", f) >= 0;
	if (fclose(f) != 0)
		ok = 0;
	if (!ok || rename(tmp, p) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void set_state(const char *state, const char *msg)
{
	write_file_atomic("msg", msg ? msg : "");
	write_file_atomic("state", state);
}

static void set_error(const char *msg)
{
	set_state("error", msg);
}

static int read_text_file(const char *path, char *out, int cap)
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

static const char *env_or(const char *name, const char *def)
{
	const char *v = getenv(name);
	return v && *v ? v : def;
}

static void find_model(char *out, int cap)
{
	const char *env = getenv("NOVA_KB_VOICE_MODEL");
	if (env && *env && access(env, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	env = getenv("NOVA_AI_STT_MODEL");
	if (env && *env && access(env, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	if (read_text_file(MODEL_STATE, out, cap) > 0 && access(out, R_OK) == 0)
		return;
	if (access(MODEL_DEFAULT, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", MODEL_DEFAULT);
		return;
	}
	if (access(MODEL_FALLBACK, R_OK) == 0) {
		snprintf(out, (size_t)cap, "%s", MODEL_FALLBACK);
		return;
	}
	snprintf(out, (size_t)cap, "%s", MODEL_DEFAULT);
}

static void find_prompt(char *out, int cap)
{
	const char *env = getenv("NOVA_KB_VOICE_PROMPT");
	if (env && *env) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	env = getenv("NOVA_AI_STT_PROMPT");
	if (env && *env) {
		snprintf(out, (size_t)cap, "%s", env);
		return;
	}
	if (read_text_file(PROMPT_STATE, out, cap) > 0)
		return;
	snprintf(out, (size_t)cap, "%s", PROMPT_DEFAULT);
}

static pid_t spawn_argv(char *const argv[], int *out_read, int capture_out)
{
	int pfd[2] = { -1, -1 };
	if (capture_out && pipe(pfd) != 0)
		return -1;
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

static void run_quiet(char *const argv[])
{
	int st;
	pid_t pid = spawn_argv(argv, NULL, 0);
	if (pid < 0)
		return;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
}

static void ensure_route(void)
{
	const char *mode = getenv("NOVA_KB_VOICE_ROUTE");
	if (mode && !strcmp(mode, "none"))
		return;
	const char *route = env_or("NOVA_KB_VOICE_ROUTE", ROUTE_DEFAULT);
	if (access(route, X_OK) != 0)
		return;
	char *argv[] = { (char *)route, "mic", NULL };
	run_quiet(argv);
}

/* trim + collapse whitespace; drop whisper non-speech markers */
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
	if ((n > 0 && out[0] == '[' && out[n - 1] == ']') ||
	    strstr(out, "BLANK_AUDIO"))
		out[0] = 0;
}

/* RMS / peak / duration of a 16-bit PCM WAV (same silence guard as Nova AI). */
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

/* Returns 0 recorded, -2 cancelled, -3 missing arecord, -4 spawn failure,
 * -1 no/invalid recording. */
static int record_audio(const char *wav, int secs)
{
	const char *arec = env_or("NOVA_KB_VOICE_ARECORD", ARECORD_DEFAULT);
	if (access(arec, X_OK) != 0)
		return -3;
	unlink(wav);
	char dsecs[16];
	snprintf(dsecs, sizeof(dsecs), "%d", secs);
	char *argv[] = { (char *)arec, "-D", "hw:0,0", "-f", "S16_LE",
			 "-r", "16000", "-c", "1", "-t", "wav", "-d", dsecs,
			 (char *)wav, NULL };
	pid_t pid = spawn_argv(argv, NULL, 0);
	if (pid < 0)
		return -4;
	long long t0 = now_ms();
	int sent = 0; /* 0 none, 1 TERM, 2 KILL */
	int st = 0;
	for (;;) {
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || r < 0)
			break;
		if (has_file("cancel")) {
			kill(pid, SIGTERM);
			usleep(80 * 1000);
			if (waitpid(pid, &st, WNOHANG) == 0)
				kill(pid, SIGKILL);
			while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
			}
			return -2;
		}
		if (!sent && has_file("stop")) {
			kill(pid, SIGTERM);
			sent = 1;
		}
		if (!sent && now_ms() - t0 > (long long)secs * 1000 + 2500) {
			kill(pid, SIGKILL);
			sent = 2;
		}
		usleep(30 * 1000);
	}
	if (has_file("cancel"))
		return -2;
	struct stat sb;
	if (stat(wav, &sb) != 0 || sb.st_size < 6400)
		return -1;
	return 0;
}

/* Returns 0 with text, -1 no speech, -2 cancelled, -3 timeout, -4 missing
 * whisper-cli, -5 missing model, -6 spawn failure. */
static int transcribe(const char *wav, char *out, int cap)
{
	const char *whisper = env_or("NOVA_KB_VOICE_WHISPER", WHISPER_DEFAULT);
	if (access(whisper, X_OK) != 0)
		return -4;
	char model[256], prompt[300];
	find_model(model, sizeof(model));
	if (access(model, R_OK) != 0)
		return -5;
	find_prompt(prompt, sizeof(prompt));
	char *argv[] = { (char *)whisper, "-m", model, "-f", (char *)wav,
			 "-l", "vi", "-nt", "-np", "-t", "6", "-bs", "1",
			 "-bo", "1", "--prompt", prompt, NULL };
	int rd = -1;
	pid_t pid = spawn_argv(argv, &rd, 1);
	if (pid < 0)
		return -6;
	char raw[2048];
	int n = 0, killed = 0, timedout = 0;
	long long t0 = now_ms();
	for (;;) {
		if (has_file("cancel")) {
			if (!killed) {
				kill(pid, SIGTERM);
				killed = 1;
			}
		}
		struct pollfd p = { .fd = rd, .events = POLLIN };
		int pr = poll(&p, 1, 80);
		if (pr > 0) {
			char tmp[512];
			ssize_t r = read(rd, tmp, sizeof(tmp));
			if (r > 0) {
				for (ssize_t i = 0; i < r && n < (int)sizeof(raw) - 1; i++)
					raw[n++] = tmp[i];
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
		if (el > 60000 && !killed) {
			kill(pid, SIGKILL);
			killed = 2;
			timedout = 1;
		}
		if (killed == 2 && el > 61500)
			break;
	}
	raw[n] = 0;
	close(rd);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	if (has_file("cancel"))
		return -2;
	if (timedout)
		return -3;
	clean_stt(raw, out, cap);
	if (!out[0])
		return -1;
	return 0;
}

static void cleanup_wavs(void)
{
	unlink_file("rec.wav");
}

int main(int argc, char **argv)
{
	if (argc < 2 || strcmp(argv[1], "run") != 0) {
		fprintf(stderr, "usage: nova-kb-voice run [seconds]\n");
		return 2;
	}
	g_dir = env_or("NOVA_KB_VOICE_DIR", DEFAULT_DIR);
	(void)mkdir(g_dir, 0700);
	unlink_file("stop");
	unlink_file("cancel");
	unlink_file("text");
	unlink_file("msg");

	int secs = argc > 2 ? atoi(argv[2]) : 8;
	if (secs < 1)
		secs = 1;
	if (secs > 15)
		secs = 15;

	set_state("listening", "Đang nghe…");
	ensure_route();
	if (has_file("cancel")) {
		cleanup_wavs();
		set_state("idle", "");
		return 0;
	}

	char wav[256];
	path_of(wav, sizeof(wav), "rec.wav");
	int rr = record_audio(wav, secs);
	if (rr == -2) {
		cleanup_wavs();
		set_state("idle", "");
		return 0;
	}
	if (rr != 0) {
		cleanup_wavs();
		if (rr == -3)
			set_error("Thiếu arecord");
		else if (rr == -4)
			set_error("Không chạy được arecord");
		else
			set_error("Không ghi được âm thanh");
		return 0;
	}
	unlink_file("stop");

	double rms = 0;
	int peak = 0, wms = 0;
	if (wav_stats(wav, &rms, &peak, &wms) != 0 ||
	    wms < 300 || peak < 80 || rms < 12.0) {
		cleanup_wavs();
		if (!has_file("cancel"))
			set_error("Không nghe rõ, thử lại.");
		else
			set_state("idle", "");
		return 0;
	}

	set_state("transcribing", "Đang nhận dạng…");
	if (has_file("cancel")) {
		cleanup_wavs();
		set_state("idle", "");
		return 0;
	}
	char text[1024];
	int tr = transcribe(wav, text, (int)sizeof(text));
	cleanup_wavs();
	if (tr == -2) {
		set_state("idle", "");
		return 0;
	}
	if (tr == -3) {
		set_error("Nhận dạng quá lâu");
		return 0;
	}
	if (tr == -4) {
		set_error("Thiếu whisper-cli");
		return 0;
	}
	if (tr == -5) {
		set_error("Thiếu mô hình nhận dạng");
		return 0;
	}
	if (tr == -6) {
		set_error("Không chạy được whisper-cli");
		return 0;
	}
	if (tr != 0 || !text[0]) {
		if (has_file("cancel"))
			set_state("idle", "");
		else
			set_error("Không nghe rõ, thử lại.");
		return 0;
	}
	if (has_file("cancel")) {
		set_state("idle", "");
		return 0;
	}
	write_file_atomic("text", text);
	set_state("done", "");
	return 0;
}
