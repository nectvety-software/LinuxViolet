/* NovaLinux music playback library - implementation (see nova-music-player.h). */
#define _GNU_SOURCE
#include "nova-music-player.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum backend {
	BE_NONE = 0,
	BE_MP3,
	BE_WAV
};

struct nv_music {
	pthread_mutex_t lock;
	char **paths;
	int count;
	int cap;
	int index;

	int state;
	int repeat;
	int volume;

	int backend;
	pid_t pid;
	int in_fd;              /* mp3 commands / aplay stdin */
	int out_fd;             /* mp3 remote output, owned by reader thread */
	int wav_fd;             /* wav PCM input, owned by feeder thread */
	off_t wav_data;
	off_t wav_size;
	int wav_rate;
	int wav_channels;
	int wav_align;
	int64_t wav_written;

	pthread_t worker;
	int worker_started;
	volatile int worker_stop;
	int user_stop;
	int eof;

	int64_t pos_ms;
	int64_t dur_ms;
	char title[128];
	char error[160];

	nv_music_track_cb on_track;
	nv_music_state_cb on_state;
	void *user;
};

static void set_error(nv_music_t *m, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m->error, sizeof(m->error), fmt, ap);
	va_end(ap);
}

static void set_title_from_path(nv_music_t *m, const char *path)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	snprintf(m->title, sizeof(m->title), "%.127s", base);
	char *dot = strrchr(m->title, '.');
	if (dot != NULL && dot != m->title)
		*dot = 0;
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

static void send_cmd(nv_music_t *m, const char *cmd)
{
	if (m->in_fd >= 0)
		(void)write_all(m->in_fd, cmd, strlen(cmd));
}

static void child_stderr(void)
{
	int fd = open("/tmp/nova-music-child.log",
		      O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		fd = open("/dev/null", O_WRONLY);
	if (fd >= 0) {
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
}

static void stop_engine(nv_music_t *m);

/* ---------------- worker threads ---------------- */

static void *mp3_thread(void *arg)
{
	nv_music_t *m = arg;
	int fd = m->out_fd;
	m->out_fd = -1;         /* this thread owns fd from here on */
	FILE *f = fdopen(fd, "r");
	if (f == NULL) {
		close(fd);
		pthread_mutex_lock(&m->lock);
		set_error(m, "mpg123: không đọc được remote output");
		m->eof = 1;
		pthread_mutex_unlock(&m->lock);
		return NULL;
	}

	char line[512];
	while (!m->worker_stop && fgets(line, sizeof(line), f) != NULL) {
		if (strncmp(line, "@F ", 3) == 0) {
			int frame = 0, left = 0;
			double pos = 0, remain = 0;
			if (sscanf(line + 3, "%d %d %lf %lf", &frame, &left, &pos,
				   &remain) == 4) {
				pthread_mutex_lock(&m->lock);
				m->pos_ms = (int64_t)(pos * 1000.0);
				m->dur_ms = (int64_t)((pos + remain) * 1000.0);
				pthread_mutex_unlock(&m->lock);
			}
		} else if (strncmp(line, "@P ", 3) == 0) {
			int st = atoi(line + 3);
			pthread_mutex_lock(&m->lock);
			if (st == 0) {
				if (!m->user_stop)
					m->eof = 1;
			} else if (st == 1) {
				m->state = NV_MUSIC_PAUSED;
			} else if (st == 2 && m->state != NV_MUSIC_STOPPED) {
				m->state = NV_MUSIC_PLAYING;
			}
			pthread_mutex_unlock(&m->lock);
		} else if (strncmp(line, "@I ID3v2.title:", 15) == 0) {
			const char *v = line + 15;
			while (*v == ' ' || *v == '\t')
				v++;
			size_t n = strlen(v);
			while (n > 0 && (v[n - 1] == '\n' || v[n - 1] == '\r'))
				n--;
			if (n > 0) {
				pthread_mutex_lock(&m->lock);
				snprintf(m->title, sizeof(m->title), "%.*s", (int)n, v);
				pthread_mutex_unlock(&m->lock);
			}
		} else if (strncmp(line, "@E ", 3) == 0) {
			pthread_mutex_lock(&m->lock);
			set_error(m, "mpg123: %.120s", line + 3);
			m->eof = 1;
			pthread_mutex_unlock(&m->lock);
		}
	}
	fclose(f);
	pthread_mutex_lock(&m->lock);
	m->eof = 1;
	pthread_mutex_unlock(&m->lock);
	return NULL;
}

static void *wav_thread(void *arg)
{
	nv_music_t *m = arg;
	int fd = m->wav_fd;
	m->wav_fd = -1;
	unsigned char buf[8192];
	int16_t samples[4096];

	while (!m->worker_stop) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		pthread_mutex_lock(&m->lock);
		int vol = m->volume;
		pthread_mutex_unlock(&m->lock);
		if (vol < 0)
			vol = 0;
		if (vol > 100)
			vol = 100;
		if (vol != 100) {
			size_t ns = (size_t)n / 2;
			memcpy(samples, buf, ns * 2);
			for (size_t i = 0; i < ns; i++)
				samples[i] = (int16_t)((int32_t)samples[i] * vol / 100);
			if (write_all(m->in_fd, samples, ns * 2) != 0)
				break;
		} else if (write_all(m->in_fd, buf, (size_t)n) != 0) {
			break;
		}
		pthread_mutex_lock(&m->lock);
		m->wav_written += n;
		int64_t byte_rate = (int64_t)m->wav_rate * m->wav_align;
		if (byte_rate > 0)
			m->pos_ms = m->wav_written * 1000 / byte_rate;
		pthread_mutex_unlock(&m->lock);
	}
	close(fd);
	pthread_mutex_lock(&m->lock);
	int in_fd = m->in_fd;
	m->in_fd = -1;
	pthread_mutex_unlock(&m->lock);
	if (in_fd >= 0)
		close(in_fd);
	pthread_mutex_lock(&m->lock);
	m->eof = 1;
	pthread_mutex_unlock(&m->lock);
	return NULL;
}

/* ---------------- child lifecycle ---------------- */

static void wait_child(pid_t pid, int kill_first)
{
	if (pid <= 0)
		return;
	if (kill_first)
		kill(pid, SIGKILL);
	for (int i = 0; i < 40; i++) {
		int st = 0;
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD))
			return;
		usleep(25 * 1000);
	}
	kill(pid, SIGKILL);
	(void)waitpid(pid, NULL, 0);
}

static void stop_engine(nv_music_t *m)
{
	pthread_mutex_lock(&m->lock);
	m->worker_stop = 1;
	m->user_stop = 1;
	int be = m->backend;
	pid_t pid = m->pid;
	int in_fd = m->in_fd;
	int worker_started = m->worker_started;
	pthread_mutex_unlock(&m->lock);

	if (be == BE_MP3 && in_fd >= 0)
		send_cmd(m, "QUIT\n");
	if (be == BE_WAV && pid > 0)
		kill(pid, SIGKILL);
	if (pid > 0)
		wait_child(pid, be == BE_MP3 ? 0 : 1);

	if (worker_started)
		pthread_join(m->worker, NULL);

	pthread_mutex_lock(&m->lock);
	/* The worker may already have closed the pipe at natural EOF. */
	int close_fd = m->in_fd;
	/* MP3 out_fd and WAV wav_fd were closed by their worker threads. */
	m->in_fd = -1;
	m->out_fd = -1;
	m->wav_fd = -1;
	m->pid = -1;
	m->backend = BE_NONE;
	m->worker_started = 0;
	m->eof = 0;
	m->user_stop = 0;
	m->worker_stop = 0;
	pthread_mutex_unlock(&m->lock);
	if (close_fd >= 0)
		close(close_fd);
}

static int start_mp3(nv_music_t *m, const char *path, int volume)
{
	stop_engine(m);

	int pin[2] = { -1, -1 };
	int pout[2] = { -1, -1 };
	if (pipe(pin) != 0 || pipe(pout) != 0) {
		if (pin[0] >= 0) { close(pin[0]); close(pin[1]); }
		if (pout[0] >= 0) { close(pout[0]); close(pout[1]); }
		pthread_mutex_lock(&m->lock);
		set_error(m, "không tạo được pipe cho mpg123");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(pin[0]); close(pin[1]);
		close(pout[0]); close(pout[1]);
		pthread_mutex_lock(&m->lock);
		set_error(m, "không tạo được tiến trình mpg123");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	if (pid == 0) {
		setsid();
		child_stderr();
		dup2(pin[0], 0);
		dup2(pout[1], 1);
		close(pin[0]); close(pin[1]);
		close(pout[0]); close(pout[1]);
		char scale[32];
		snprintf(scale, sizeof(scale), "%d", 32768 * volume / 100);
		execlp("mpg123", "mpg123", "-R", "-q", "-f", scale,
		       (char *)NULL);
		_exit(127);
	}

	close(pin[0]);
	close(pout[1]);

	pthread_mutex_lock(&m->lock);
	m->pid = pid;
	m->in_fd = pin[1];
	m->out_fd = pout[0];
	m->backend = BE_MP3;
	m->worker_stop = 0;
	m->user_stop = 0;
	m->eof = 0;
	m->state = NV_MUSIC_PLAYING;
	pthread_mutex_unlock(&m->lock);

	if (pthread_create(&m->worker, NULL, mp3_thread, m) != 0) {
		kill(pid, SIGKILL);
		wait_child(pid, 1);
		close(pin[1]); close(pout[0]);
		pthread_mutex_lock(&m->lock);
		m->in_fd = m->out_fd = -1;
		m->pid = -1;
		m->backend = BE_NONE;
		set_error(m, "không tạo được luồng đọc mpg123");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	pthread_mutex_lock(&m->lock);
	m->worker_started = 1;
	pthread_mutex_unlock(&m->lock);

	/* mpg123 remote mode does not play a file named on argv; it waits for
	 * LOAD. Send it once the reader owns the output pipe. */
	char load[1200];
	snprintf(load, sizeof(load), "LOAD %s\n", path);
	send_cmd(m, load);
	return 0;
}

/* Parse a PCM16 WAV. Returns 0 and fills geometry, or -1 with m->error set. */
static int wav_parse(nv_music_t *m, const char *path, off_t *data, off_t *size,
		     int *rate, int *channels, int *align)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		set_error(m, "không mở được tệp WAV");
		return -1;
	}
	unsigned char h[12];
	if (read(fd, h, 12) != 12 || memcmp(h, "RIFF", 4) != 0 ||
	    memcmp(h + 8, "WAVE", 4) != 0) {
		close(fd);
		set_error(m, "không phải tệp WAV");
		return -1;
	}

	int fmt_ok = 0, got_data = 0;
	int r = 0, ch = 0, ba = 0;
	off_t dpos = 0, dsize = 0;
	for (;;) {
		unsigned char ck[8];
		if (read(fd, ck, 8) != 8)
			break;
		uint32_t len = (uint32_t)ck[4] | ((uint32_t)ck[5] << 8) |
			       ((uint32_t)ck[6] << 16) | ((uint32_t)ck[7] << 24);
		if (memcmp(ck, "fmt ", 4) == 0) {
			unsigned char f[16];
			if (len < 16 || read(fd, f, 16) != 16)
				break;
			uint32_t consumed = 16;
			uint16_t format = (uint16_t)(f[0] | (f[1] << 8));
			uint16_t nch = (uint16_t)(f[2] | (f[3] << 8));
			uint32_t srate = (uint32_t)f[4] | ((uint32_t)f[5] << 8) |
					 ((uint32_t)f[6] << 16) |
					 ((uint32_t)f[7] << 24);
			uint16_t block = (uint16_t)(f[12] | (f[13] << 8));
			uint16_t bits = (uint16_t)(f[14] | (f[15] << 8));
			if (format == 0xFFFE && len >= 40) {
				/* WAVE_FORMAT_EXTENSIBLE: the subformat GUID's
				 * first two bytes are the real format. */
				unsigned char ext[24];
				if (read(fd, ext, 24) != 24)
					break;
				format = (uint16_t)(ext[0] | (ext[1] << 8));
				consumed = 40;
			}
			if (format == 1 && nch >= 1 && nch <= 2 && srate >= 8000 &&
			    srate <= 192000 && bits == 16 && block > 0) {
				r = (int)srate;
				ch = nch;
				ba = block;
				fmt_ok = 1;
			}
			off_t skip = 0;
			if (len > consumed) {
				skip = (off_t)(len - consumed);
				if (len & 1)
					skip++;
			}
			if (skip > 0 && lseek(fd, skip, SEEK_CUR) < 0)
				break;
		} else if (memcmp(ck, "data", 4) == 0) {
			dpos = lseek(fd, 0, SEEK_CUR);
			dsize = (off_t)len;
			got_data = 1;
			if (lseek(fd, (off_t)len, SEEK_CUR) < 0)
				break;
		} else {
			if (lseek(fd, (off_t)len + (len & 1), SEEK_CUR) < 0)
				break;
		}
	}

	if (!fmt_ok) {
		close(fd);
		set_error(m, "WAV: chỉ hỗ trợ PCM 16-bit, 1-2 kênh");
		return -1;
	}
	if (!got_data || dsize <= 0) {
		close(fd);
		set_error(m, "WAV: không có khối dữ liệu");
		return -1;
	}
	close(fd);
	*data = dpos;
	*size = dsize;
	*rate = r;
	*channels = ch;
	*align = ba;
	return 0;
}

static int start_wav(nv_music_t *m, const char *path, int volume, int64_t start_ms)
{
	stop_engine(m);

	off_t data = 0, size = 0;
	int rate = 0, channels = 0, align = 0;
	pthread_mutex_lock(&m->lock);
	int rc = wav_parse(m, path, &data, &size, &rate, &channels, &align);
	pthread_mutex_unlock(&m->lock);
	if (rc != 0)
		return -1;

	int wfd = open(path, O_RDONLY);
	if (wfd < 0) {
		pthread_mutex_lock(&m->lock);
		set_error(m, "không mở được tệp WAV");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	int64_t byte_rate = (int64_t)rate * align;
	int64_t skip = start_ms * byte_rate / 1000;
	if (skip < 0)
		skip = 0;
	if (skip > size)
		skip = size;
	if (align > 0)
		skip -= skip % align;
	if (lseek(wfd, data + (off_t)skip, SEEK_SET) < 0) {
		close(wfd);
		pthread_mutex_lock(&m->lock);
		set_error(m, "WAV: không seek được");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}

	int pin[2] = { -1, -1 };
	if (pipe(pin) != 0) {
		close(wfd);
		pthread_mutex_lock(&m->lock);
		set_error(m, "không tạo được pipe cho aplay");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(wfd); close(pin[0]); close(pin[1]);
		pthread_mutex_lock(&m->lock);
		set_error(m, "không tạo được tiến trình aplay");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	if (pid == 0) {
		setsid();
		child_stderr();
		dup2(pin[0], 0);
		close(pin[0]); close(pin[1]);
		char cs[16], rs[16];
		snprintf(cs, sizeof(cs), "%d", channels);
		snprintf(rs, sizeof(rs), "%d", rate);
		execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "S16_LE",
		       "-c", cs, "-r", rs, (char *)NULL);
		_exit(127);
	}
	close(pin[0]);

	int64_t played_ms = skip * 1000 / byte_rate;
	pthread_mutex_lock(&m->lock);
	m->pid = pid;
	m->in_fd = pin[1];
	m->wav_fd = wfd;
	m->wav_data = data;
	m->wav_size = size;
	m->wav_rate = rate;
	m->wav_channels = channels;
	m->wav_align = align;
	m->wav_written = skip;
	m->backend = BE_WAV;
	m->worker_stop = 0;
	m->user_stop = 0;
	m->eof = 0;
	m->state = NV_MUSIC_PLAYING;
	m->pos_ms = played_ms;
	m->dur_ms = size * 1000 / byte_rate;
	m->volume = volume;
	pthread_mutex_unlock(&m->lock);

	if (pthread_create(&m->worker, NULL, wav_thread, m) != 0) {
		kill(pid, SIGKILL);
		wait_child(pid, 1);
		close(pin[1]); close(wfd);
		pthread_mutex_lock(&m->lock);
		m->in_fd = m->wav_fd = -1;
		m->pid = -1;
		m->backend = BE_NONE;
		set_error(m, "không tạo được luồng phát WAV");
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	pthread_mutex_lock(&m->lock);
	m->worker_started = 1;
	pthread_mutex_unlock(&m->lock);
	return 0;
}

/* ---------------- public API ---------------- */

nv_music_t *nv_music_create(void)
{
	nv_music_t *m = calloc(1, sizeof(*m));
	if (m == NULL)
		return NULL;
	pthread_mutex_init(&m->lock, NULL);
	m->in_fd = m->out_fd = m->wav_fd = -1;
	m->pid = -1;
	m->index = -1;
	m->volume = 100;
	m->repeat = NV_MUSIC_REPEAT_OFF;
	signal(SIGPIPE, SIG_IGN);
	return m;
}

void nv_music_destroy(nv_music_t *m)
{
	if (m == NULL)
		return;
	stop_engine(m);
	for (int i = 0; i < m->count; i++)
		free(m->paths[i]);
	free(m->paths);
	pthread_mutex_destroy(&m->lock);
	free(m);
}

int nv_music_set_playlist(nv_music_t *m, const char *const *paths, int count)
{
	if (m == NULL)
		return -1;
	if (count < 0)
		count = 0;
	stop_engine(m);

	char **fresh = NULL;
	if (count > 0) {
		fresh = calloc((size_t)count, sizeof(*fresh));
		if (fresh == NULL)
			return -1;
		for (int i = 0; i < count; i++) {
			fresh[i] = strdup(paths[i] ? paths[i] : "");
			if (fresh[i] == NULL) {
				for (int j = 0; j < i; j++)
					free(fresh[j]);
				free(fresh);
				return -1;
			}
		}
	}

	pthread_mutex_lock(&m->lock);
	for (int i = 0; i < m->count; i++)
		free(m->paths[i]);
	free(m->paths);
	m->paths = fresh;
	m->count = count;
	m->cap = count;
	m->index = count > 0 ? 0 : -1;
	m->state = NV_MUSIC_STOPPED;
	m->pos_ms = 0;
	m->dur_ms = 0;
	m->title[0] = 0;
	m->error[0] = 0;
	pthread_mutex_unlock(&m->lock);
	return count;
}

int nv_music_count(const nv_music_t *m) { return m ? m->count : 0; }
int nv_music_index(const nv_music_t *m) { return m ? m->index : -1; }

const char *nv_music_path(const nv_music_t *m, int index)
{
	if (m == NULL || index < 0 || index >= m->count)
		return NULL;
	return m->paths[index];
}

static int start_track(nv_music_t *m, int index)
{
	pthread_mutex_lock(&m->lock);
	if (index < 0 || index >= m->count) {
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	char path[1024];
	snprintf(path, sizeof(path), "%s", m->paths[index]);
	int volume = m->volume;
	m->index = index;
	m->pos_ms = 0;
	m->dur_ms = 0;
	m->error[0] = 0;
	set_title_from_path(m, path);
	nv_music_track_cb cb = m->on_track;
	void *user = m->user;
	pthread_mutex_unlock(&m->lock);

	if (cb)
		cb(user, index, path);

	const char *ext = strrchr(path, '.');
	int rc;
	if (ext != NULL && strcasecmp(ext, ".wav") == 0)
		rc = start_wav(m, path, volume, 0);
	else if (ext != NULL && strcasecmp(ext, ".mp3") == 0)
		rc = start_mp3(m, path, volume);
	else {
		pthread_mutex_lock(&m->lock);
		set_error(m, "định dạng không hỗ trợ: %s", ext ? ext : "(không rõ)");
		m->state = NV_MUSIC_STOPPED;
		pthread_mutex_unlock(&m->lock);
		rc = -1;
	}

	if (rc == 0) {
		pthread_mutex_lock(&m->lock);
		nv_music_state_cb scb = m->on_state;
		void *u = m->user;
		pthread_mutex_unlock(&m->lock);
		if (scb)
			scb(u, NV_MUSIC_PLAYING);
	} else {
		pthread_mutex_lock(&m->lock);
		m->state = NV_MUSIC_STOPPED;
		nv_music_state_cb scb = m->on_state;
		void *u = m->user;
		pthread_mutex_unlock(&m->lock);
		if (scb)
			scb(u, NV_MUSIC_STOPPED);
	}
	return rc;
}

int nv_music_play(nv_music_t *m, int index)
{
	if (m == NULL || m->count <= 0)
		return -1;
	if (index < 0)
		index = m->index >= 0 ? m->index : 0;
	return start_track(m, index);
}

int nv_music_pause(nv_music_t *m)
{
	if (m == NULL)
		return -1;
	pthread_mutex_lock(&m->lock);
	if (m->state != NV_MUSIC_PLAYING) {
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	int be = m->backend;
	pid_t pid = m->pid;
	if (be == BE_MP3)
		send_cmd(m, "PAUSE\n");
	else if (be == BE_WAV && pid > 0)
		kill(pid, SIGSTOP);
	m->state = NV_MUSIC_PAUSED;
	nv_music_state_cb cb = m->on_state;
	void *user = m->user;
	pthread_mutex_unlock(&m->lock);
	if (cb)
		cb(user, NV_MUSIC_PAUSED);
	return 0;
}

int nv_music_resume(nv_music_t *m)
{
	if (m == NULL)
		return -1;
	pthread_mutex_lock(&m->lock);
	if (m->state != NV_MUSIC_PAUSED) {
		pthread_mutex_unlock(&m->lock);
		return -1;
	}
	int be = m->backend;
	pid_t pid = m->pid;
	if (be == BE_MP3)
		send_cmd(m, "PAUSE\n");
	else if (be == BE_WAV && pid > 0)
		kill(pid, SIGCONT);
	m->state = NV_MUSIC_PLAYING;
	nv_music_state_cb cb = m->on_state;
	void *user = m->user;
	pthread_mutex_unlock(&m->lock);
	if (cb)
		cb(user, NV_MUSIC_PLAYING);
	return 0;
}

int nv_music_toggle(nv_music_t *m)
{
	if (m == NULL)
		return -1;
	pthread_mutex_lock(&m->lock);
	int st = m->state;
	pthread_mutex_unlock(&m->lock);
	if (st == NV_MUSIC_PLAYING)
		return nv_music_pause(m);
	if (st == NV_MUSIC_PAUSED)
		return nv_music_resume(m);
	return nv_music_play(m, m->index);
}

int nv_music_stop(nv_music_t *m)
{
	if (m == NULL)
		return -1;
	int was = m->state;
	stop_engine(m);
	pthread_mutex_lock(&m->lock);
	m->state = NV_MUSIC_STOPPED;
	m->pos_ms = 0;
	nv_music_state_cb cb = m->on_state;
	void *user = m->user;
	pthread_mutex_unlock(&m->lock);
	if (cb && was != NV_MUSIC_STOPPED)
		cb(user, NV_MUSIC_STOPPED);
	return 0;
}

int nv_music_next(nv_music_t *m)
{
	if (m == NULL || m->count <= 0)
		return -1;
	int i = (m->index < 0 ? 0 : m->index + 1);
	if (i >= m->count)
		i = 0;
	return start_track(m, i);
}

int nv_music_prev(nv_music_t *m)
{
	if (m == NULL || m->count <= 0)
		return -1;
	int i = (m->index < 0 ? 0 : m->index - 1);
	if (i < 0)
		i = m->count - 1;
	return start_track(m, i);
}

int nv_music_seek(nv_music_t *m, int64_t position_ms)
{
	if (m == NULL || position_ms < 0)
		return -1;
	pthread_mutex_lock(&m->lock);
	int be = m->backend;
	int st = m->state;
	int64_t dur = m->dur_ms;
	char path[1024];
	snprintf(path, sizeof(path), "%s",
		 m->index >= 0 && m->index < m->count ? m->paths[m->index] : "");
	int vol = m->volume;
	pthread_mutex_unlock(&m->lock);
	if (be == BE_NONE || path[0] == 0)
		return -1;
	if (dur > 0 && position_ms > dur)
		position_ms = dur;

	if (be == BE_MP3) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "JUMP %.3fs\n", position_ms / 1000.0);
		pthread_mutex_lock(&m->lock);
		send_cmd(m, cmd);
		if (st == NV_MUSIC_PAUSED)
			send_cmd(m, "PAUSE\n");
		m->pos_ms = position_ms;
		pthread_mutex_unlock(&m->lock);
		return 0;
	}

	if (be == BE_WAV) {
		if (start_wav(m, path, vol, position_ms) != 0)
			return -1;
		if (st == NV_MUSIC_PAUSED) {
			pthread_mutex_lock(&m->lock);
			pid_t pid = m->pid;
			pthread_mutex_unlock(&m->lock);
			if (pid > 0)
				kill(pid, SIGSTOP);
			pthread_mutex_lock(&m->lock);
			m->state = NV_MUSIC_PAUSED;
			pthread_mutex_unlock(&m->lock);
		}
		return 0;
	}
	return -1;
}

int nv_music_set_repeat(nv_music_t *m, int mode)
{
	if (m == NULL || mode < NV_MUSIC_REPEAT_OFF || mode > NV_MUSIC_REPEAT_ONE)
		return -1;
	pthread_mutex_lock(&m->lock);
	m->repeat = mode;
	pthread_mutex_unlock(&m->lock);
	return 0;
}

int nv_music_set_volume(nv_music_t *m, int percent)
{
	if (m == NULL)
		return -1;
	if (percent < 0)
		percent = 0;
	if (percent > 100)
		percent = 100;
	pthread_mutex_lock(&m->lock);
	m->volume = percent;
	pthread_mutex_unlock(&m->lock);
	return 0;
}

int nv_music_volume(const nv_music_t *m) { return m ? m->volume : 0; }

void nv_music_poll(nv_music_t *m)
{
	if (m == NULL)
		return;

	int ended = 0;
	pthread_mutex_lock(&m->lock);
	if (m->backend == BE_WAV && m->pid > 0) {
		int st = 0;
		pid_t r = waitpid(m->pid, &st, WNOHANG);
		if (r == m->pid) {
			m->pid = -1;
			if (!m->user_stop && m->state != NV_MUSIC_STOPPED)
				ended = 1;
			if (!m->user_stop && WIFEXITED(st) && WEXITSTATUS(st) != 0 &&
			    WEXITSTATUS(st) != 127)
				set_error(m, "aplay dừng với mã %d", WEXITSTATUS(st));
		}
	} else if (m->backend == BE_MP3 && m->eof &&
		   m->state != NV_MUSIC_STOPPED) {
		ended = 1;
	}
	int repeat = m->repeat;
	int index = m->index;
	int count = m->count;
	int user_stop = m->user_stop;
	char path[1024];
	snprintf(path, sizeof(path), "%s",
		 index >= 0 && index < count ? m->paths[index] : "");
	int backend = m->backend;
	pthread_mutex_unlock(&m->lock);

	if (!ended || user_stop || backend == BE_NONE)
		return;

	int next = -1;
	if (repeat == NV_MUSIC_REPEAT_ONE) {
		next = index;
	} else if (count > 1 && index >= 0) {
		if (index + 1 < count)
			next = index + 1;
		else if (repeat == NV_MUSIC_REPEAT_ALL)
			next = 0;
	}
	if (next >= 0) {
		start_track(m, next);
		return;
	}
	stop_engine(m);
	pthread_mutex_lock(&m->lock);
	m->state = NV_MUSIC_STOPPED;
	nv_music_state_cb cb = m->on_state;
	void *user = m->user;
	pthread_mutex_unlock(&m->lock);
	if (cb)
		cb(user, NV_MUSIC_STOPPED);
}

int nv_music_state(const nv_music_t *m) { return m ? m->state : NV_MUSIC_STOPPED; }
int64_t nv_music_position(const nv_music_t *m) { return m ? m->pos_ms : 0; }
int64_t nv_music_duration(const nv_music_t *m) { return m ? m->dur_ms : 0; }
const char *nv_music_title(const nv_music_t *m) { return m ? m->title : ""; }
const char *nv_music_error(const nv_music_t *m) { return m ? m->error : ""; }

void nv_music_clear_error(nv_music_t *m)
{
	if (m != NULL)
		m->error[0] = 0;
}

void nv_music_set_callbacks(nv_music_t *m, nv_music_track_cb on_track,
			    nv_music_state_cb on_state, void *user)
{
	if (m == NULL)
		return;
	pthread_mutex_lock(&m->lock);
	m->on_track = on_track;
	m->on_state = on_state;
	m->user = user;
	pthread_mutex_unlock(&m->lock);
}
