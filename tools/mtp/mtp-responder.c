/* mtp-responder - minimal MTP (Media Transfer Protocol) server for NovaLinux.
 *
 * Talks MTP over USB FunctionFS (Android-style MTP interface class 6/1/1)
 * or, for tests on a host, over a pair of binary streams:
 *
 *   mtp-responder --ffs /dev/ffs-mtp [--root DIR]
 *   mtp-responder --pipe in.bin out.bin --root DIR
 *
 * The object tree is the filesystem under --root (default /opt), exposed to
 * the PC as one read-write storage.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/select.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

/* stderr goes to the setup log on the device */
static void mlog(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

/* mlog with a monotonic seconds prefix, for transfer timing */
static void mlog_ts(const char *fmt, ...)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	fprintf(stderr, "[%ld.%03ld] ",
		(long)ts.tv_sec, (long)(ts.tv_nsec / 1000000));
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

#define STORAGE_ID 0x00010001u
#define ROOT_HANDLE 1u
#define MAX_OBJ 512
#define BULK 512          /* HS bulk max packet */
#define CHUNK 262144

/* ---------------- MTP constants ---------------- */

#define CT_COMMAND  1
#define CT_DATA     2
#define CT_RESPONSE 3
#define CT_EVENT    4

#define OP_GET_DEVICE_INFO   0x1001
#define OP_OPEN_SESSION     0x1002
#define OP_CLOSE_SESSION    0x1003
#define OP_GET_STORAGE_IDS  0x1004
#define OP_GET_STORAGE_INFO 0x1005
#define OP_GET_NUM_OBJECTS  0x1006
#define OP_GET_OBJECT_HANDLES 0x1007
#define OP_GET_OBJECT_INFO  0x1008
#define OP_GET_OBJECT       0x1009
#define OP_DELETE_OBJECT    0x100B
#define OP_SEND_OBJECT_INFO 0x100C
#define OP_SEND_OBJECT      0x100D
#define OP_RESET_DEVICE     0x1010
#define OP_GET_DEVICE_PROP_DESC 0x1014
#define OP_GET_DEVICE_PROP_VALUE 0x1015
#define OP_SET_DEVICE_PROP_VALUE 0x1016
#define OP_GET_PARTIAL_OBJECT 0x101B

#define RC_OK              0x2001
#define RC_GENERAL_ERROR   0x2002
#define RC_OP_NOT_SUPPORTED 0x2005
#define RC_INVALID_STORAGE 0x2008
#define RC_INVALID_HANDLE  0x2009
#define RC_DEVPROP_NOT_SUPPORTED 0x200A
#define RC_STORE_FULL      0x200C
#define RC_ACCESS_DENIED   0x200F
#define RC_INVALID_PARENT  0x201A
#define RC_INVALID_PARAM   0x201D
#define RC_SESSION_ALREADY 0x201E
#define RC_SESSION_NOT_OPEN 0x201F

#define FMT_FOLDER 0x3001
#define FMT_UNDEF  0x3000

/* ---------------- state ---------------- */

static const char *store_root = "/opt";
static int session_open;

struct mobj {
	uint32_t handle;
	char path[512];
	int isdir;
};

static struct mobj objs[MAX_OBJ];
static int nobjs;
static uint32_t next_handle = 2;

/* pending upload from SendObjectInfo */
static int pending_ok;
static char pending_path[512];
static uint32_t pending_handle;

/* ---------------- host test streams / ffs transport ---------------- */

static FILE *test_in, *test_out;
static int use_ffs;
static int ffs_ep0 = -1, ffs_out = -1, ffs_in = -1, ffs_evt = -1;

static uint8_t rxbuf[262144];
static int rxlen, rxpos;
/* set when the endpoint itself died (ENODEV/EIO from read): the
 * dispatcher must then close the endpoints instead of keeping the
 * session, so the next host ENABLE reopens them cleanly. */
static volatile int ep_gone;

/* Wait until an endpoint is ready for the given operation.
 * Returns 1 ready, 0 timeout, -1 error. A hung FunctionFS write must
 * never wedge the responder forever: callers log and the session
 * resets instead of stalling the host transfer indefinitely. */
static int ep_wait(int fd, int for_write)
{
	fd_set rf, wf;
	struct timeval tv;
	FD_ZERO(for_write ? &wf : &rf);
	if (for_write)
		FD_SET(fd, &wf);
	else
		FD_SET(fd, &rf);
	tv.tv_sec = 10;
	tv.tv_usec = 0;
	int r = select(fd + 1, for_write ? NULL : &rf, for_write ? &wf : NULL,
		       NULL, &tv);
	if (r > 0)
		return 1;
	if (r == 0)
		return 0;
	return -1;
}

static int io_read(void *buf, int n)
{
	if (use_ffs) {
		/* FunctionFS delivers one USB packet per read: bytes past the
		 * requested count in that packet would be lost, so always read
		 * whole packets into a buffer and serve from it. A zero-length
		 * packet is a normal transfer terminator (ZLP / short-packet
		 * end of a data phase), NOT an error: keep waiting for the
		 * next packet instead of reporting EOF. Treating it as EOF
		 * used to tear down the whole session right after a
		 * completed SendObject data phase. */
		uint8_t *p = buf;
		int done = 0;
		while (done < n) {
			if (rxpos >= rxlen) {
				int guard = 0;
				for (;;) {
					if (ep_wait(ffs_out, 0) <= 0) {
						mlog("io_read: ep1 not readable (timeout/err)");
						return done ? done : -1;
					}
					int r = (int)read(ffs_out, rxbuf, sizeof(rxbuf));
					if (r < 0) {
						if (errno == EINTR)
							continue;
						mlog("io_read: read=%d errno=%d", r, errno);
						if (errno == ENODEV || errno == EIO)
							ep_gone = 1;
						return done ? done : -1;
					}
					if (r == 0) {
						/* ZLP: end-of-transfer marker, not EOF. */
						if (++guard > 1000) {
							mlog("io_read: too many zero-length packets");
							return -1;
						}
						continue;
					}
					rxlen = r;
					rxpos = 0;
					break;
				}
			}
			int take = rxlen - rxpos;
			if (take > n - done)
				take = n - done;
			memcpy(p + done, rxbuf + rxpos, (size_t)take);
			rxpos += take;
			done += take;
		}
		return done;
	}
	return (int)fread(buf, 1, n, test_in);
}

static int io_write(const void *buf, int n);

/* ---------------- IN writer thread ----------------
 * FunctionFS IN writes block until the host accepts the transfer.
 * On this kernel (4.14 + DWC3) a write issued at the wrong moment
 * killed above can stall indefinitely: the host meanwhile waits for
 * us to drain its OUT data phase (SendObject), we wait for it to
 * accept our IN response — classic two-way deadlock that presented
 * as multi-minute "slow" transfers. Fix: all IN traffic goes through
 * a queue drained by a dedicated thread; the main thread only ever
 * reads OUT and enqueues, so it can always make progress. Ordering
 * is preserved (single consumer, FIFO). */

#define WRQ_CAP 64
struct wrq_item {
	uint8_t *buf;
	int len;
	int seq;
};
static struct wrq_item wrq[WRQ_CAP];
static int wrq_head, wrq_tail, wrq_count;
static pthread_mutex_t wrq_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wrq_not_empty = PTHREAD_COND_INITIALIZER;
static pthread_cond_t wrq_not_full = PTHREAD_COND_INITIALIZER;
static volatile int wrq_stop;
static pthread_t wrq_thread;
static int wrq_started;
static int wrq_seq_next = 1;

static void *wrq_worker(void *arg)
{
	(void)arg;
	for (;;) {
		struct wrq_item it;
		pthread_mutex_lock(&wrq_lock);
		while (wrq_count == 0 && !wrq_stop)
			pthread_cond_wait(&wrq_not_empty, &wrq_lock);
		if (wrq_stop && wrq_count == 0) {
			pthread_mutex_unlock(&wrq_lock);
			break;
		}
		it = wrq[wrq_head];
		wrq_head = (wrq_head + 1) % WRQ_CAP;
		wrq_count--;
		pthread_cond_signal(&wrq_not_full);
		pthread_mutex_unlock(&wrq_lock);

		/* write the whole item, retrying transient errors */
		int done = 0;
		int tries = 0;
		while (done < it.len && tries < 50) {
			int r = (int)write(ffs_in, it.buf + done,
					   (size_t)(it.len - done));
			if (r < 0) {
				if (errno == EINTR)
					continue;
				mlog("wrq: write=%d errno=%d seq=%d",
				     r, errno, it.seq);
				usleep(10000);
				tries++;
				continue;
			}
			if (r == 0) {
				usleep(1000);
				tries++;
				continue;
			}
			done += r;
		}
		free(it.buf);
	}
	return NULL;
}

static int wrq_push(const void *buf, int n)
{
	if (!wrq_started)
		return io_write(buf, n);
	uint8_t *copy = malloc((size_t)n ? (size_t)n : 1);
	if (!copy)
		return -1;
	memcpy(copy, buf, (size_t)n);
	pthread_mutex_lock(&wrq_lock);
	while (wrq_count == WRQ_CAP && !wrq_stop)
		pthread_cond_wait(&wrq_not_full, &wrq_lock);
	if (wrq_stop) {
		pthread_mutex_unlock(&wrq_lock);
		free(copy);
		return -1;
	}
	wrq[wrq_tail].buf = copy;
	wrq[wrq_tail].len = n;
	wrq[wrq_tail].seq = wrq_seq_next++;
	wrq_tail = (wrq_tail + 1) % WRQ_CAP;
	wrq_count++;
	pthread_cond_signal(&wrq_not_empty);
	pthread_mutex_unlock(&wrq_lock);
	return 0;
}

static int wrq_start(void)
{
	if (wrq_started)
		return 0;
	wrq_stop = 0;
	if (pthread_create(&wrq_thread, NULL, wrq_worker, NULL) != 0)
		return -1;
	wrq_started = 1;
	return 0;
}

static void wrq_shutdown(void)
{
	if (!wrq_started)
		return;
	pthread_mutex_lock(&wrq_lock);
	wrq_stop = 1;
	pthread_cond_broadcast(&wrq_not_empty);
	pthread_cond_broadcast(&wrq_not_full);
	pthread_mutex_unlock(&wrq_lock);
	pthread_cancel(wrq_thread);
	pthread_join(wrq_thread, NULL);
	wrq_started = 0;
	/* free leftovers */
	pthread_mutex_lock(&wrq_lock);
	while (wrq_count > 0) {
		free(wrq[wrq_head].buf);
		wrq_head = (wrq_head + 1) % WRQ_CAP;
		wrq_count--;
	}
	wrq_head = wrq_tail = 0;
	pthread_mutex_unlock(&wrq_lock);
}

static int io_write(const void *buf, int n)
{
	if (use_ffs) {
		return wrq_push(buf, n);
	}
	int ok = fwrite(buf, 1, n, test_out) == (size_t)n ? 0 : -1;
	fflush(test_out);   /* unbuffered stream: the reader waits on every container */
	return ok;
}

/* terminate an IN transfer whose length is a multiple of the packet size */
static void io_write_end(int total)
{
	if (use_ffs && total > 0 && total % BULK == 0)
		(void)!write(ffs_in, "", 0);
}

/* ---------------- helpers ---------------- */

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = v >> 24;
}
static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* MTP string: u8 length (chars + null), UTF-16LE + null */
static int put_str(uint8_t *p, const char *s)
{
	int o = 1;
	p[0] = 0;
	while (*s) {
		unsigned cp = (unsigned char)*s++;
		if (cp >= 0xF0 && s[0] && s[1] && s[2]) {
			cp = ((cp & 7) << 18) | (((unsigned char)s[0] & 0x3f) << 12) |
			     (((unsigned char)s[1] & 0x3f) << 6) | ((unsigned char)s[2] & 0x3f);
			s += 3;
		} else if (cp >= 0xE0 && s[0] && s[1]) {
			cp = ((cp & 0xf) << 12) | (((unsigned char)s[0] & 0x3f) << 6) |
			     ((unsigned char)s[1] & 0x3f);
			s += 2;
		} else if (cp >= 0xC0 && s[0]) {
			cp = ((cp & 0x1f) << 6) | ((unsigned char)s[0] & 0x3f);
			s += 1;
		}
		if (cp < 0x10000) {
			p[o++] = cp & 0xff;
			p[o++] = cp >> 8;
		} else {
			cp -= 0x10000;
			unsigned hi = 0xD800 + (cp >> 10), lo = 0xDC00 + (cp & 0x3ff);
			p[o++] = hi & 0xff; p[o++] = hi >> 8;
			p[o++] = lo & 0xff; p[o++] = lo >> 8;
		}
		p[0]++;
	}
	p[o++] = 0;
	p[o++] = 0;
	p[0]++;          /* terminating null counts too */
	return o;
}

/* parse an MTP string, returns bytes consumed */
static int get_str(const uint8_t *p, int max, char *out, int outlen)
{
	if (max < 1)
		return 0;
	int n = p[0], o = 0;
	int bytes = 1 + 2 * n;
	if (bytes > max)
		bytes = max;
	for (int i = 0; i < n && (2 + 2 * i) < bytes; i++) {
		unsigned cp = p[1 + 2 * i] | (unsigned)p[2 + 2 * i] << 8;
		if (cp == 0)
			break;
		if (cp >= 0xD800 && cp < 0xDC00)
			continue;   /* surrogate pairs collapse to nothing */
		if (o < outlen - 1) {
			if (cp < 0x80) out[o++] = (char)cp;
			else if (cp < 0x800) {
				if (o < outlen - 2) {
					out[o++] = (char)(0xC0 | (cp >> 6));
					out[o++] = (char)(0x80 | (cp & 0x3f));
				}
			} else if (o < outlen - 3) {
				out[o++] = (char)(0xE0 | (cp >> 12));
				out[o++] = (char)(0x80 | ((cp >> 6) & 0x3f));
				out[o++] = (char)(0x80 | (cp & 0x3f));
			}
		}
	}
	out[o] = 0;
	return bytes;
}

static uint16_t format_of(const char *name, int isdir)
{
	if (isdir)
		return FMT_FOLDER;
	const char *dot = strrchr(name, '.');
	if (!dot)
		return FMT_UNDEF;
	dot++;
	if (!strcasecmp(dot, "mp3") || !strcasecmp(dot, "wav") || !strcasecmp(dot, "ogg"))
		return 0x3009;
	if (!strcasecmp(dot, "jpg") || !strcasecmp(dot, "jpeg")) return 0x3801;
	if (!strcasecmp(dot, "png")) return 0x380B;
	if (!strcasecmp(dot, "txt") || !strcasecmp(dot, "md") || !strcasecmp(dot, "log"))
		return 0x3004;
	if (!strcasecmp(dot, "mp4")) return 0x300B;
	if (!strcasecmp(dot, "pdf")) return 0x3005;
	return FMT_UNDEF;
}

static uint32_t handle_for(const char *path, int isdir)
{
	for (int i = 0; i < nobjs; i++)
		if (!strcmp(objs[i].path, path))
			return objs[i].handle;
	if (nobjs >= MAX_OBJ)
		return 0;
	struct mobj *o = &objs[nobjs++];
	o->handle = next_handle++;
	o->isdir = isdir;
	snprintf(o->path, sizeof(o->path), "%s", path);
	return o->handle;
}

static struct mobj *obj_by_handle(uint32_t h)
{
	for (int i = 0; i < nobjs; i++)
		if (objs[i].handle == h)
			return &objs[i];
	return NULL;
}

static void drop_handle(uint32_t h)
{
	for (int i = 0; i < nobjs; i++)
		if (objs[i].handle == h) {
			objs[i] = objs[--nobjs];
			return;
		}
}

static void path_join(char *out, int len, const char *dir, const char *name)
{
	if (!strcmp(dir, "/"))
		snprintf(out, len, "/%s", name);
	else
		snprintf(out, len, "%s/%s", dir, name);
}

static uint32_t parent_of(const char *path)
{
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (!slash)
		return ROOT_HANDLE;
	*slash = 0;
	if (!dir[0])
		snprintf(dir, sizeof(dir), "/");
	if (!strcmp(dir, store_root))
		return ROOT_HANDLE;
	return handle_for(dir, 1);
}

static void fmt_date(char *out, time_t t)
{
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, 17, "%Y%m%dT%H%M%S", &tm);
}

/* ---------------- containers ---------------- */

static uint8_t cmdbuf[4096];

static int read_exact(void *buf, int n)
{
	uint8_t *p = buf;
	while (n > 0) {
		int r = io_read(p, n);
		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

/* response container */
static void respond(uint16_t code, uint32_t tid, const uint32_t *params, int n)
{
	uint8_t h[12 + 5 * 4];
	put32(h, 12 + 4 * n);
	put16(h + 4, CT_RESPONSE);
	put16(h + 6, code);
	put32(h + 8, tid);
	for (int i = 0; i < n; i++)
		put32(h + 12 + 4 * i, params[i]);
	io_write(h, 12 + 4 * n);
	io_write_end(12 + 4 * n);
}

/* start a data container of `len` payload bytes, then the caller streams it */
static void data_header(uint32_t len, uint16_t code, uint32_t tid)
{
	uint8_t h[12];
	put32(h, len + 12);
	put16(h + 4, CT_DATA);
	put16(h + 6, code);
	put32(h + 8, tid);
	io_write(h, 12);
}

static void data_all(const void *payload, uint32_t len, uint16_t code, uint32_t tid)
{
	data_header(len, code, tid);
	if (len)
		io_write(payload, (int)len);
	io_write_end(12 + (int)len);
}

/* ---------------- datasets ---------------- */

static int devinfo(uint8_t *p)
{
	int o = 0;
	put16(p + o, 100); o += 2;                       /* standard version */
	put32(p + o, 6); o += 4;                         /* vendor extension id (libmtp expects 6) */
	put16(p + o, 100); o += 2;                       /* MTP version */
	o += put_str(p + o, "microsoft.com: 1.0;");      /* vendor extensions */
	put16(p + o, 0); o += 2;                         /* functional mode: standard */
	static const uint16_t ops[] = {
		OP_GET_DEVICE_INFO, OP_OPEN_SESSION, OP_CLOSE_SESSION,
		OP_GET_STORAGE_IDS, OP_GET_STORAGE_INFO, OP_GET_NUM_OBJECTS,
		OP_GET_OBJECT_HANDLES, OP_GET_OBJECT_INFO, OP_GET_OBJECT,
		OP_DELETE_OBJECT, OP_SEND_OBJECT_INFO, OP_SEND_OBJECT,
		OP_RESET_DEVICE, OP_GET_DEVICE_PROP_DESC, OP_GET_DEVICE_PROP_VALUE,
		OP_SET_DEVICE_PROP_VALUE, OP_GET_PARTIAL_OBJECT,
	};
	int nops = (int)(sizeof(ops) / sizeof(ops[0]));
	put32(p + o, nops); o += 4;
	for (int i = 0; i < nops; i++) { put16(p + o, ops[i]); o += 2; }
	put32(p + o, 0); o += 4;                         /* events */
	put32(p + o, 1); o += 4;                         /* device props */
	put16(p + o, 0x5001); o += 2;
	put32(p + o, 2); o += 4;                         /* capture formats */
	put16(p + o, FMT_UNDEF); o += 2;
	put16(p + o, FMT_FOLDER); o += 2;
	put32(p + o, 2); o += 4;                         /* playback formats */
	put16(p + o, FMT_UNDEF); o += 2;
	put16(p + o, FMT_FOLDER); o += 2;
	o += put_str(p + o, "NovaLinux");
	o += put_str(p + o, "NovaLinux violet");
	o += put_str(p + o, "1.0");
	o += put_str(p + o, "0123456789ABCDEF");
	return o;
}

static int storage_info(uint8_t *p)
{
	struct statvfs sv;
	uint64_t cap = 0, fre = 0;
	if (statvfs(store_root, &sv) == 0) {
		cap = (uint64_t)sv.f_blocks * sv.f_frsize;
		fre = (uint64_t)sv.f_bavail * sv.f_frsize;
	}
	int o = 0;
	put16(p + o, 2); o += 2;         /* removable RAM */
	put16(p + o, 2); o += 2;         /* generic hierarchical */
	put16(p + o, 0); o += 2;         /* read-write */
	put32(p + o, (uint32_t)cap); o += 4;              /* low word first (Windows MTP 1.0 parser) */
	put32(p + o, (uint32_t)(cap >> 32)); o += 4;
	put32(p + o, (uint32_t)fre); o += 4;
	put32(p + o, (uint32_t)(fre >> 32)); o += 4;
	put32(p + o, 0xFFFFFFFF); o += 4;
	o += put_str(p + o, "Bộ nhớ trong");
	o += put_str(p + o, "NovaLinux");
	return o;
}

static int object_info(uint8_t *p, uint32_t handle, struct stat *st, const char *path)
{
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	int isdir = S_ISDIR(st->st_mode);
	int o = 0;
	put32(p + o, STORAGE_ID); o += 4;
	put16(p + o, format_of(name, isdir)); o += 2;
	put16(p + o, 0); o += 2;                              /* protection */
	put32(p + o, isdir ? 0 : (uint32_t)st->st_size); o += 4;
	put16(p + o, 0); o += 2;                              /* thumb format */
	put32(p + o, 0); o += 4;                              /* thumb size */
	put32(p + o, 0); o += 4;                              /* thumb w */
	put32(p + o, 0); o += 4;                              /* thumb h */
	put32(p + o, 0); o += 4;                              /* image w */
	put32(p + o, 0); o += 4;                              /* image h */
	put32(p + o, 0); o += 4;                              /* depth */
	put32(p + o, handle == ROOT_HANDLE ? 0 : parent_of(path)); o += 4;
	put16(p + o, isdir ? 1 : 0); o += 2;                  /* association */
	put32(p + o, 0); o += 4;                              /* association desc */
	put32(p + o, 0); o += 4;                              /* sequence */
	o += put_str(p + o, name);
	char d[20];
	fmt_date(d, st->st_mtime);
	o += put_str(p + o, d);
	o += put_str(p + o, d);
	o += put_str(p + o, "");
	return o;
}

/* ---------------- operations ---------------- */

static void stream_file(FILE *f, uint32_t len, uint32_t total, uint16_t code, uint32_t tid)
{
	setvbuf(f, NULL, _IOFBF, 262144);
	data_header(total, code, tid);
	static uint8_t buf[CHUNK];
	uint32_t left = len;
	while (left) {
		int want = left > sizeof(buf) ? (int)sizeof(buf) : (int)left;
		int r = (int)fread(buf, 1, want, f);
		if (r <= 0) break;
		io_write(buf, r);
		left -= r;
	}
	io_write_end(12 + (int)total);
}

static void op_get_object(uint32_t handle, uint32_t tid)
{
	struct mobj *o = obj_by_handle(handle);
	if (!o || o->isdir) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
	FILE *f = fopen(o->path, "rb");
	if (!f) { respond(RC_ACCESS_DENIED, tid, NULL, 0); return; }
	struct stat st;
	fstat(fileno(f), &st);
	stream_file(f, (uint32_t)st.st_size, (uint32_t)st.st_size, OP_GET_OBJECT, tid);
	fclose(f);
	respond(RC_OK, tid, NULL, 0);
}

static void op_get_partial(uint32_t handle, uint32_t off, uint32_t cnt, uint32_t tid)
{
	struct mobj *o = obj_by_handle(handle);
	if (!o || o->isdir) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
	FILE *f = fopen(o->path, "rb");
	if (!f) { respond(RC_ACCESS_DENIED, tid, NULL, 0); return; }
	fseek(f, off, SEEK_SET);
	struct stat st;
	fstat(fileno(f), &st);
	uint32_t avail = off < (uint32_t)st.st_size ? (uint32_t)st.st_size - off : 0;
	if (cnt > avail) cnt = avail;
	stream_file(f, cnt, cnt, OP_GET_PARTIAL_OBJECT, tid);
	fclose(f);
	respond(RC_OK, tid, NULL, 0);
}

static void op_object_handles(uint32_t storage, uint16_t format, uint32_t parent, uint32_t tid)
{
	(void)format;
	if (storage != STORAGE_ID) { respond(RC_INVALID_STORAGE, tid, NULL, 0); return; }
	const char *dir = store_root;
	if (parent != 0 && parent != 0xFFFFFFFF && parent != ROOT_HANDLE) {
		struct mobj *o = obj_by_handle(parent);
		if (!o || !o->isdir) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
		dir = o->path;
	}
	DIR *d = opendir(dir);
	if (!d) { respond(RC_ACCESS_DENIED, tid, NULL, 0); return; }
	uint32_t hs[256];
	int n = 0;
	struct dirent *de;
	while ((de = readdir(d)) && n < 256) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		char path[512];
		path_join(path, sizeof(path), dir, de->d_name);
		struct stat st;
		if (stat(path, &st) != 0)
			continue;
		hs[n++] = handle_for(path, S_ISDIR(st.st_mode));
	}
	closedir(d);
	uint8_t payload[4 + 256 * 4];
	put32(payload, n);
	for (int i = 0; i < n; i++)
		put32(payload + 4 + 4 * i, hs[i]);
	data_all(payload, 4 + 4 * n, OP_GET_OBJECT_HANDLES, tid);
	uint32_t rp = (uint32_t)n;
	respond(RC_OK, tid, &rp, 1);
}

static void op_send_object_info(uint32_t storage, uint32_t parent, uint32_t tid,
				const uint8_t *d, int dlen)
{
	if (storage != STORAGE_ID) { respond(RC_INVALID_STORAGE, tid, NULL, 0); return; }
	const char *dir = store_root;
	if (parent != 0 && parent != 0xFFFFFFFF && parent != ROOT_HANDLE) {
		struct mobj *o = obj_by_handle(parent);
		if (!o || !o->isdir) { respond(RC_INVALID_PARENT, tid, NULL, 0); return; }
		dir = o->path;
	}
	if (dlen < 52) { respond(RC_INVALID_PARAM, tid, NULL, 0); return; }
	/* ObjectInfo: filename starts after the 52 fixed bytes */
	int off = 4 + 2 + 2 + 4 + 2 + 4 + 4 + 4 + 4 + 4 + 4 + 4 + 2 + 4 + 4;
	char name[128];
	get_str(d + off, dlen - off, name, sizeof(name));
	if (!name[0]) { respond(RC_INVALID_PARAM, tid, NULL, 0); return; }
	/* the PC supplies this name: keep it a leaf inside the shared tree */
	if (strchr(name, '/') || strchr(name, '\\') ||
	    !strcmp(name, ".") || !strcmp(name, "..")) {
		respond(RC_INVALID_PARAM, tid, NULL, 0);
		return;
	}
	path_join(pending_path, sizeof(pending_path), dir, name);

	/* Folder creation: Windows creates a folder with SendObjectInfo
	 * alone (format 0x3001, size 0) and no SendObject data phase.
	 * Create the directory NOW and return its handle; treating it as
	 * a pending file made the following SendObject fail and Windows
	 * reported the whole device unreachable. */
	uint16_t fmt = get16(d + 4); /* ObjectInfo.objectFormat (after StorageID) */
	if (fmt == FMT_FOLDER) {
		struct stat st;
		if (stat(pending_path, &st) == 0) {
			if (!S_ISDIR(st.st_mode)) {
				respond(RC_INVALID_PARAM, tid, NULL, 0);
				return;
			}
			/* already exists: idempotent success */
		} else if (mkdir(pending_path, 0755) != 0) {
			mlog("sendobj-info: mkdir failed path=%s errno=%d",
			     pending_path, errno);
			respond(RC_ACCESS_DENIED, tid, NULL, 0);
			return;
		}
		uint32_t fh = handle_for(pending_path, 1);
		if (!fh) {
			respond(RC_GENERAL_ERROR, tid, NULL, 0);
			return;
		}
		pending_ok = 0;
		uint32_t rp[3] = { storage, parent, fh };
		respond(RC_OK, tid, rp, 3);
		return;
	}

	pending_handle = handle_for(pending_path, 0);
	pending_ok = 1;
	uint32_t rp[3] = { storage, parent, pending_handle };
	respond(RC_OK, tid, rp, 3);
}

/* Data phase of SendObject. The OK response has ALREADY been sent by
 * the dispatcher (see OP_SEND_OBJECT): per the MTP spec the response
 * accepts the handle and precedes the data container, and the Windows
 * WUDF driver waits for that response before sending any data.
 * Answering only after the data (the old flow) deadlocks against
 * Windows until its ~60 s operation timeout — which presented to
 * users as an extremely slow/hung transfer. */
static void op_send_object_data(uint32_t len)
{
	FILE *f = fopen(pending_path, "wb");
	static uint8_t buf[CHUNK];
	uint32_t left = len;
	if (!f) {
		/* Response already sent; drain the data phase to stay in
		 * sync with the host stream. */
		while (left) {
			int want = left > sizeof(buf) ? (int)sizeof(buf) : (int)left;
			int r = io_read(buf, want);
			if (r <= 0) break;
			left -= (uint32_t)r;
		}
		pending_ok = 0;
		return;
	}
	setvbuf(f, NULL, _IOFBF, 262144);
	while (left) {
		int want = left > sizeof(buf) ? (int)sizeof(buf) : (int)left;
		int r = io_read(buf, want);
		if (r <= 0) break;
		fwrite(buf, 1, (size_t)r, f);
		left -= (uint32_t)r;
	}
	fclose(f);
	pending_ok = 0;
}

static void op_delete(uint32_t handle, uint32_t tid)
{
	struct mobj *o = obj_by_handle(handle);
	if (!o || handle == ROOT_HANDLE) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
	int rc = o->isdir ? rmdir(o->path) : unlink(o->path);
	if (rc != 0) { respond(RC_ACCESS_DENIED, tid, NULL, 0); return; }
	drop_handle(handle);
	respond(RC_OK, tid, NULL, 0);
}

static void op_get_object_info(uint32_t handle, uint32_t tid)
{
	struct mobj *o = obj_by_handle(handle);
	if (!o) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
	struct stat st;
	if (stat(o->path, &st) != 0) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return; }
	uint8_t payload[1024];
	int n = object_info(payload, handle, &st, o->path);
	data_all(payload, (uint32_t)n, OP_GET_OBJECT_INFO, tid);
	respond(RC_OK, tid, NULL, 0);
}

static int nv_capacity(void)
{
	FILE *f = fopen("/sys/class/power_supply/battery/capacity", "r");
	int v = 0;
	if (!f)
		return 0;
	if (fscanf(f, "%d", &v) != 1)
		v = 0;
	fclose(f);
	return v;
}

static void op_get_device_prop_desc(uint16_t prop, uint32_t tid)
{
	if (prop != 0x5001) { respond(RC_DEVPROP_NOT_SUPPORTED, tid, NULL, 0); return; }
	uint8_t payload[64];
	int o = 0;
	put16(payload + o, prop); o += 2;
	put16(payload + o, 0x0001); o += 2;           /* type u8 */
	payload[o++] = 0;                             /* get only */
	int cap = nv_capacity();
	payload[o++] = (uint8_t)(cap < 0 ? 0 : cap);
	put32(payload + o, 0); o += 4;                /* factory default (u8 in 4 bytes) */
	put32(payload + o, 100); o += 4;              /* current */
	payload[o++] = 0;                             /* form: none */
	data_all(payload, (uint32_t)o, OP_GET_DEVICE_PROP_DESC, tid);
	respond(RC_OK, tid, NULL, 0);
}

/* dispatch one command container; returns 0 to keep running */
static int dispatch(uint16_t op, uint32_t tid, const uint32_t *p, int np)
{
	uint8_t payload[2048];
	mlog("op %04x tid %u np %d", op, tid, np);
	switch (op) {
	case OP_GET_DEVICE_INFO: {
		int n = devinfo(payload);
		data_all(payload, (uint32_t)n, OP_GET_DEVICE_INFO, tid);
		respond(RC_OK, tid, NULL, 0);
		return 0;
	}
	case OP_OPEN_SESSION:
		if (session_open) { respond(RC_SESSION_ALREADY, tid, NULL, 0); return 0; }
		session_open = 1;
		respond(RC_OK, tid, NULL, 0);
		return 0;
	case OP_CLOSE_SESSION:
		session_open = 0;
		respond(RC_OK, tid, NULL, 0);
		return 0;
	case OP_GET_STORAGE_IDS: {
		uint32_t ids[2] = { 1, STORAGE_ID };
		data_all(ids, 8, OP_GET_STORAGE_IDS, tid);
		respond(RC_OK, tid, NULL, 0);
		return 0;
	}
	case OP_GET_STORAGE_INFO: {
		if (np < 1 || p[0] != STORAGE_ID) { respond(RC_INVALID_STORAGE, tid, NULL, 0); return 0; }
		int n = storage_info(payload);
		data_all(payload, (uint32_t)n, OP_GET_STORAGE_INFO, tid);
		respond(RC_OK, tid, NULL, 0);
		return 0;
	}
	case OP_GET_NUM_OBJECTS: {
		if (np < 3) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		if (p[0] != STORAGE_ID) { respond(RC_INVALID_STORAGE, tid, NULL, 0); return 0; }
		const char *dir = store_root;
		if (p[2] != 0 && p[2] != 0xFFFFFFFF && p[2] != ROOT_HANDLE) {
			struct mobj *o = obj_by_handle(p[2]);
			if (!o || !o->isdir) { respond(RC_INVALID_HANDLE, tid, NULL, 0); return 0; }
			dir = o->path;
		}
		uint32_t rp = 0;
		DIR *d = opendir(dir);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d))) {
				if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
					continue;
				char path[512];
				path_join(path, sizeof(path), dir, de->d_name);
				struct stat st;
				if (stat(path, &st) == 0)
					rp++;
			}
			closedir(d);
		}
		respond(RC_OK, tid, &rp, 1);
		return 0;
	}
	case OP_GET_OBJECT_HANDLES:
		if (np < 3) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_object_handles(p[0], (uint16_t)p[1], p[2], tid);
		return 0;
	case OP_GET_OBJECT_INFO:
		if (np < 1) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_get_object_info(p[0], tid);
		return 0;
	case OP_GET_OBJECT:
		if (np < 1) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_get_object(p[0], tid);
		return 0;
	case OP_GET_PARTIAL_OBJECT:
		if (np < 3) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_get_partial(p[0], p[1], p[2], tid);
		return 0;
	case OP_DELETE_OBJECT:
		if (np < 1) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_delete(p[0], tid);
		return 0;
	case OP_SEND_OBJECT_INFO:
		if (np < 2) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		{
			/* data container follows */
			uint8_t h[12];
			if (read_exact(h, 12) != 0) return -1;
			uint32_t len = get32(h) - 12;
			if (len > sizeof(cmdbuf)) len = sizeof(cmdbuf);
			if (read_exact(cmdbuf, (int)len) != 0) return -1;
			op_send_object_info(p[0], p[1], tid, cmdbuf, (int)len);
		}
		return 0;
	case OP_SEND_OBJECT:
		{
			/* Windows' WUDF driver sends SendObject with NO handle
			 * parameter (len == 12): the handle was already returned
			 * by SendObjectInfo and the driver expects the responder
			 * to use that pending handle. Accept both forms. */
			uint32_t handle = np >= 1 ? p[0] : pending_handle;
			struct mobj *target = handle ? obj_by_handle(handle) : NULL;
			if (!pending_ok || handle != pending_handle) {
				/* Some drivers still issue SendObject right after
				 * a folder SendObjectInfo (no data phase in spec,
				 * but observed in practice). The folder already
				 * exists; accept and drain an empty phase
				 * instead of poisoning the session. */
				if (target && target->isdir) {
					mlog("sendobj: folder handle=%u accepted without pending file", handle);
					respond(RC_OK, tid, NULL, 0);
					return 0;
				}
				mlog("sendobj: invalid handle=%u pending=%u ok=%d",
				     handle, pending_handle, pending_ok);
				respond(RC_INVALID_HANDLE, tid, NULL, 0);
				return 0;
			}
			/* Response BEFORE the data phase (see op_send_object_data). */
			respond(RC_OK, tid, NULL, 0);
			{
				uint8_t h[12];
				if (read_exact(h, 12) != 0) return -1;
				if (get32(h) < 12) return -1;
				mlog_ts("sendobj: data header len=%u", get32(h) - 12);
				op_send_object_data(get32(h) - 12);
				mlog_ts("sendobj: data phase done");
			}
		}
		return 0;
	case OP_RESET_DEVICE:
		session_open = 0;
		respond(RC_OK, tid, NULL, 0);
		return 0;
	case OP_GET_DEVICE_PROP_DESC:
		if (np < 1) { respond(RC_INVALID_PARAM, tid, NULL, 0); return 0; }
		op_get_device_prop_desc((uint16_t)p[0], tid);
		return 0;
	case OP_GET_DEVICE_PROP_VALUE:
		respond(RC_DEVPROP_NOT_SUPPORTED, tid, NULL, 0);
		return 0;
	case OP_SET_DEVICE_PROP_VALUE:
		respond(RC_DEVPROP_NOT_SUPPORTED, tid, NULL, 0);
		return 0;
	default:
		respond(RC_OP_NOT_SUPPORTED, tid, NULL, 0);
		return 0;
	}
}

/* handle one command container; returns 0 to keep running */
static int mtp_step(void)
{
	uint8_t h[12];
	int r = io_read(h, 12);
	if (r <= 0)
		return -1;
	if (r < 12 && read_exact(h + r, 12 - r) != 0)
		return -1;
	uint32_t len = get32(h);
	uint16_t type = get16(h + 4);
	uint16_t code = get16(h + 6);
	uint32_t tid = get32(h + 8);
	if (type != CT_COMMAND || len < 12 || len > 4096) {
		mlog("mtp: bad container type %u len %u", type, len);
		return -1;
	}
	int plen = (int)len - 12;
	if (plen > 0 && read_exact(cmdbuf, plen) != 0)
		return -1;
	uint32_t p[5];
	int np = plen / 4 > 5 ? 5 : plen / 4;
	for (int i = 0; i < np; i++)
		p[i] = get32(cmdbuf + 4 * i);
	return dispatch(code, tid, p, np) == 0 ? 0 : -1;
}

/* pipe mode: run until EOF */
static int mtp_loop(void)
{
	while (mtp_step() == 0)
		;
	return 0;
}

/* ---------------- FunctionFS transport ----------------
 * Descriptors follow include/uapi/linux/usb/functionfs.h: legacy magic 1
 * header, full-speed + high-speed descriptor sets, UTF-8 NUL-terminated
 * strings. Events arrive on ep0 as 12-byte usb_functionfs_event records.
 */

#define FFS_DESCRIPTORS_MAGIC 1
#define FFS_STRINGS_MAGIC 2
#define FFS_BIND 0
#define FFS_UNBIND 1
#define FFS_ENABLE 2
#define FFS_DISABLE 3
#define FFS_SETUP 4

static void ffs_str(uint8_t *p, int *o, const char *s)
{
	while (*s)
		p[(*o)++] = (uint8_t)*s++;
	p[(*o)++] = 0;
}

static int write_descriptors(int ep0)
{
	uint8_t buf[512];
	int o = 0;
	put32(buf + o, FFS_DESCRIPTORS_MAGIC); o += 4;
	put32(buf + o, 0); o += 4;          /* length, patched below */
	put32(buf + o, 4); o += 4;          /* fs_count: interface + 3 endpoints */
	put32(buf + o, 4); o += 4;          /* hs_count */
	for (int hs = 0; hs < 2; hs++) {
		/* FunctionFS wants the function's own descriptors only: the
		 * composite layer builds the configuration descriptor. */
		uint8_t *c = buf + o;
		c[0] = 9; c[1] = 4; c[2] = 0; c[3] = 0; c[4] = 3;
		c[5] = 6; c[6] = 1; c[7] = 1; c[8] = 0;   /* MTP: 6/1/1 */
		uint8_t *e = c + 9;
		e[0] = 7; e[1] = 5; e[2] = 0x01; e[3] = 2;
		put16(e + 4, hs ? 512 : 64); e[6] = 0;
		e[7] = 7; e[8] = 5; e[9] = 0x82; e[10] = 2;
		put16(e + 11, hs ? 512 : 64); e[13] = 0;
		e[14] = 7; e[15] = 5; e[16] = 0x83; e[17] = 3;
		put16(e + 18, 28); e[20] = 9;
		o += 30;
	}
	put32(buf + 4, o);
	if (write(ep0, buf, o) != o) {
		perror("ffs descriptors");
		return -1;
	}

	o = 0;
	put32(buf + o, FFS_STRINGS_MAGIC); o += 4;
	put32(buf + o, 0); o += 4;          /* length, patched below */
	put32(buf + o, 2); o += 4;          /* str_count */
	put32(buf + o, 1); o += 4;          /* lang_count */
	put16(buf + o, 0x0409); o += 2;     /* language code: LE16 */
	ffs_str(buf, &o, "NovaLinux");
	ffs_str(buf, &o, "NovaLinux violet");
	put32(buf + 4, o);
	if (write(ep0, buf, o) != o) {
		perror("ffs strings");
		return -1;
	}
	return 0;
}

static void handle_setup(const uint8_t *s)
{
	int in = s[0] & 0x80;
	int len = s[6] | (s[7] << 8);
	uint8_t buf[64];
	memset(buf, 0, sizeof(buf));
	if (in) {
		int n = len < (int)sizeof(buf) ? len : (int)sizeof(buf);
		(void)!write(ffs_ep0, buf, n);
	} else {
		if (len)
			(void)!read(ffs_ep0, buf, len);
		(void)!write(ffs_ep0, buf, 0);
	}
}

static void ffs_close_eps(void)
{
	wrq_shutdown();
	if (ffs_out >= 0) close(ffs_out);
	if (ffs_in >= 0) close(ffs_in);
	if (ffs_evt >= 0) close(ffs_evt);
	ffs_out = ffs_in = ffs_evt = -1;
	rxlen = rxpos = 0;
	use_ffs = 0;
	session_open = 0;
}

static int ffs_run(const char *dir)
{
	char path[128];
	snprintf(path, sizeof(path), "%s/ep0", dir);
	ffs_ep0 = open(path, O_RDWR);
	if (ffs_ep0 < 0) {
		perror(path);
		return 1;
	}
	if (write_descriptors(ffs_ep0) != 0) {
		perror("descriptors");
		return 1;
	}
	/* signal the shell that the function is ready to be bound */
	int mk = open("/tmp/mtp-ready", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (mk >= 0)
		close(mk);
	mlog("mtp: descriptors written, waiting for the host");
	for (;;) {
		struct pollfd pf[2];
		int nf = 1;
		pf[0].fd = ffs_ep0;
		pf[0].events = POLLIN;
		pf[0].revents = 0;
		if (ffs_out >= 0) {
			pf[1].fd = ffs_out;
			pf[1].events = POLLIN;
			pf[1].revents = 0;
			nf = 2;
		}
		if (poll(pf, nf, -1) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		if (pf[0].revents & POLLIN) {
			uint8_t ev[12];
			int r = (int)read(ffs_ep0, ev, sizeof(ev));
			if (r >= 12) {
				int type = ev[8];
				if (type == FFS_ENABLE) {
					snprintf(path, sizeof(path), "%s/ep1", dir);
					ffs_out = open(path, O_RDWR);
					snprintf(path, sizeof(path), "%s/ep2", dir);
					ffs_in = open(path, O_RDWR);
					snprintf(path, sizeof(path), "%s/ep3", dir);
					ffs_evt = open(path, O_RDWR);
					if (ffs_out < 0 || ffs_in < 0) {
						mlog("mtp: cannot open endpoints");
						ffs_close_eps();
					} else {
						use_ffs = 1;
						if (wrq_start() != 0)
							mlog("mtp: writer thread failed, IN writes stay synchronous");
						mlog("mtp: enabled");
					}
				} else if (type == FFS_DISABLE || type == FFS_UNBIND) {
					mlog("mtp: disabled");
					ffs_close_eps();
				} else if (type == FFS_SETUP) {
					handle_setup(ev);
				}
			}
		}
		if (nf == 2 && (pf[1].revents & (POLLIN | POLLERR | POLLHUP))) {
			if (pf[1].revents & (POLLERR | POLLHUP)) {
				mlog("mtp: bulk endpoint gone (events=%04x)",
				     pf[1].revents);
				ffs_close_eps();
			} else if (mtp_step() != 0) {
				if (ep_gone) {
					/* Endpoint died (host went away): close so
					 * the next ENABLE reopens cleanly. */
					mlog("mtp: endpoint died, closing");
					ep_gone = 0;
					ffs_close_eps();
				} else {
					/* Transient read failure (e.g. a ZLP burst
					 * or a raced packet boundary) must not
					 * tear the session down: log and keep
					 * serving. The host will either send the
					 * next command or close it itself. */
					mlog("mtp: step error, keeping session");
				}
			}
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *ffs = NULL, *pin = NULL, *pout = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--root") && i + 1 < argc) store_root = argv[++i];
		else if (!strcmp(argv[i], "--ffs") && i + 1 < argc) ffs = argv[++i];
		else if (!strcmp(argv[i], "--pipe") && i + 2 < argc) { pin = argv[++i]; pout = argv[++i]; }
	}
	if (ffs)
		return ffs_run(ffs);
	if (pin && pout) {
		test_in = fopen(pin, "rb");
		test_out = fopen(pout, "wb");
		if (!test_in || !test_out) { perror("pipe"); return 1; }
		mtp_loop();
		fflush(test_out);
		return 0;
	}
	fprintf(stderr, "usage: %s --ffs DIR | --pipe IN OUT [--root DIR]\n", argv[0]);
	return 1;
}
