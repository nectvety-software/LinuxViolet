/* fp_ta.c — phần nói chuyện với /dev/qseecom + /dev/ion của nova-fingerprint.
 *
 * Cảm biến FPC1020 trên violet chỉ nói SPI từ TrustZone: driver kernel
 * (fpc1020_tee.c) bật nguồn/reset/IRQ nhưng "will NOT send any commands to the
 * sensor", nên mọi lệnh đều phải qua trustlet "fpctzapp"
 * (/lib/firmware/image/fpctzapp.{mdt,bNN}). Module này tự nạp app và gửi lệnh,
 * không cần libQSEEComAPI/qseecomd.
 *
 * Giao thức (đảo ngược từ HAL stock fingerprint.fpc.default.so, libQSEEComAPI.so
 * và drivers/misc/qseecom.c của kernel 4.14):
 *   - nạp app: shared buffer 0x80 (64 B lệnh + 64 B đáp ứng); image là các file
 *     nối tiếp mdt|b00|..|b07 đặt trong ION buffer (heap 19), app_arch = ELF
 *     class của mdt (1 = 32 bit); kernel tự nạp cmnlib trước.
 *   - mỗi lệnh: payload {group, command, ...} nằm trong ION buffer riêng; word
 *     đầu của vùng lệnh = độ dài payload, kernel ghi địa chỉ vật lý của ION
 *     buffer vào offset 4 (SEND_MODFD_CMD_64, cmd_buf_offset = 4); status là
 *     int32 ở đầu vùng đáp ứng (âm = lỗi, class -14 = TA bận → thử lại).
 *   - phản hồi của TA ghi thẳng vào payload (ION buffer) sau 8 byte lệnh.
 */
#include "fp_ta.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* ---------- ION (kernel 4.14: struct không còn trường align) ---------- */
#define ION_IOC_MAGIC 'I'
struct ion_allocation_data {
	uint64_t len;
	uint32_t heap_id_mask;
	uint32_t flags;
	uint32_t fd;
	uint32_t unused;
};
#define ION_IOC_ALLOC _IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data)
#define ION_HEAP_TA_IMG 19 /* image trustlet — HAL stock dùng heap này */
#define ION_HEAP_SYSTEM 27 /* shared buffer + payload (mask 1<<27) */

/* ---------- QSEECOM (uapi/linux/qseecom.h, kernel 4.14) ---------- */
#define QSEE_IOC_MAGIC 0x97
#define QSEE_APP_NAME_LEN 64
struct qsee_send_modfd_cmd_req {
	void *cmd_req_buf;
	uint32_t cmd_req_len;
	void *resp_buf;
	uint32_t resp_len;
	struct {
		int32_t fd;
		uint32_t cmd_buf_offset;
	} ifd_data[4];
};
struct qsee_set_sb_mem_param_req {
	int32_t ifd_data_fd;
	void *virt_sb_base;
	uint32_t sb_len;
};
struct qsee_load_img_req {
	uint32_t mdt_len;
	uint32_t img_len;
	int32_t ifd_data_fd;
	char img_name[QSEE_APP_NAME_LEN];
	uint32_t app_arch;
	uint32_t app_id;
};
struct qsee_app_load_query {
	char app_name[QSEE_APP_NAME_LEN];
	uint32_t app_id;
	uint32_t app_arch;
};
#define QSEE_GET_QSEOS_VERSION _IOWR(QSEE_IOC_MAGIC, 10, uint32_t)
#define QSEE_SET_MEM_PARAM _IOWR(QSEE_IOC_MAGIC, 8, struct qsee_set_sb_mem_param_req)
#define QSEE_LOAD_APP _IOWR(QSEE_IOC_MAGIC, 7, struct qsee_load_img_req)
#define QSEE_APP_LOADED_QUERY _IOWR(QSEE_IOC_MAGIC, 15, struct qsee_app_load_query)
#define QSEE_SEND_MODFD_CMD_64 _IOWR(QSEE_IOC_MAGIC, 35, struct qsee_send_modfd_cmd_req)
#define ELFCLASS32 1
#define ELFCLASS64 2

#define SB_LEN 0x80 /* 64 B lệnh + 64 B đáp ứng, như HAL stock */

static FILE *g_log;

static void lg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void lg(const char *fmt, ...)
{
	va_list ap;
	struct timespec ts;
	struct tm tm;
	char stamp[32];

	clock_gettime(CLOCK_REALTIME, &ts);
	localtime_r(&ts.tv_sec, &tm);
	strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
	FILE *out = g_log ? g_log : stderr;
	fprintf(out, "[%s.%03ld] ", stamp, ts.tv_nsec / 1000000);
	va_start(ap, fmt);
	vfprintf(out, fmt, ap);
	va_end(ap);
	fputc('\n', out);
	fflush(out);
}

void fp_log(const char *fmt, ...)
{
	va_list ap;
	char b[512];

	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	lg("%s", b);
}

void fp_log_open(const char *path)
{
	g_log = fopen(path, "a");
}

/* Mã lỗi FPC: container ở bit 20..25, loại ở bit 26..30; TA bận = class -14. */
static int ta_busy(int st)
{
	uint32_t u = (uint32_t)st;
	uint32_t type = (u >> 26) & 0x1f;

	if (st >= 0)
		return 0;
	if (type == 0 || type == 0x1f)
		return st == -14;
	return -((int)((u >> 20) & 0x3f)) == -14;
}

int fp_error_container(int st)
{
	uint32_t u;

	if (st >= 0)
		return 0;
	u = (uint32_t)st;
	if (((u >> 26) & 0x1f) == 0 || ((u >> 26) & 0x1f) == 0x1f)
		return st;
	return -(int)((u >> 20) & 0x3f);
}

const char *fp_st_name(int st)
{
	static char b[32];

	switch (fp_error_container(st)) {
	case 0: return "OK";
	case -6: return "FPC_ERROR_IO";
	case -7: return "FPC_ERROR_CANCELLED?";
	case -13: return "FPC_ERROR_TIMEOUT";
	case -14: return "FPC_ERROR_TA_BUSY";
	default:
		snprintf(b, sizeof b, "%d", st);
		return b;
	}
}

static int ion_alloc_buf(int ion_fd, size_t len, int heap_id, struct ion_buf *out, int retries)
{
	size_t alen = (len + 0xfff) & ~(size_t)0xfff;

	memset(out, 0, sizeof *out);
	out->fd = -1;
	for (int try = 0;; try++) {
		struct ion_allocation_data a;

		memset(&a, 0, sizeof a);
		a.len = alen;
		a.heap_id_mask = 1u << heap_id;
		if (ioctl(ion_fd, ION_IOC_ALLOC, &a) == 0) {
			void *p = mmap(NULL, alen, PROT_READ | PROT_WRITE, MAP_SHARED, (int)a.fd, 0);

			if (p == MAP_FAILED) {
				lg("ion mmap heap %d len %zu: %s", heap_id, alen, strerror(errno));
				close((int)a.fd);
				return -1;
			}
			out->fd = (int)a.fd;
			out->ptr = p;
			out->len = alen;
			return 0;
		}
		if (try >= retries) {
			lg("ion alloc heap %d len %zu: %s", heap_id, alen, strerror(errno));
			return -1;
		}
		usleep(50000);
	}
}

static void ion_free_buf(struct ion_buf *b)
{
	if (b->ptr)
		munmap(b->ptr, b->len);
	if (b->fd >= 0)
		close(b->fd);
	memset(b, 0, sizeof *b);
	b->fd = -1;
}

/* Segment 0 = .mdt, segment i = .b(i-1) — đúng thứ tự libQSEEComAPI mở. */
static int ta_segment_name(char *fn, size_t n, const char *dir, const char *name, int i)
{
	if (i == 0)
		return snprintf(fn, n, "%s/%s.mdt", dir, name);
	return snprintf(fn, n, "%s/%s.b%02d", dir, name, i - 1);
}

static off_t file_size(const char *fn)
{
	struct stat st;

	if (stat(fn, &st) < 0)
		return -1;
	return st.st_size;
}

/* Nạp trustlet theo cách libQSEEComAPI làm: đọc ELF header của .mdt để lấy
 * class + số segment, nối tất cả file vào một ION buffer rồi LOAD_APP. */
static int ta_load(struct fp_ta *ta, const char *dir, const char *name)
{
	char fn[256];
	uint8_t hdr[64] = { 0 };
	FILE *f;
	size_t n;

	ta_segment_name(fn, sizeof fn, dir, name, 0);
	f = fopen(fn, "rb");
	if (!f) {
		lg("open %s: %s", fn, strerror(errno));
		return -1;
	}
	n = fread(hdr, 1, sizeof hdr, f);
	fclose(f);
	if (n != sizeof hdr || hdr[0] != 0x7f || hdr[1] != 'E') {
		lg("%s: not an ELF", fn);
		return -1;
	}
	uint8_t cls = hdr[4];

	if (cls != ELFCLASS32 && cls != ELFCLASS64) {
		lg("%s: invalid ELF class %u", fn, cls);
		return -1;
	}
	uint16_t phnum = cls == ELFCLASS32 ? (uint16_t)(hdr[44] | hdr[45] << 8)
					   : (uint16_t)(hdr[56] | hdr[57] << 8);

	if (phnum == 0 || phnum > 100) {
		lg("%s: invalid e_phnum=%u", fn, phnum);
		return -1;
	}

	uint32_t total = 0, mdt_len = 0;

	for (int i = 0; i <= phnum; i++) {
		off_t sz;

		ta_segment_name(fn, sizeof fn, dir, name, i);
		sz = file_size(fn);
		if (sz <= 0) {
			lg("missing %s", fn);
			return -1;
		}
		if (i == 0)
			mdt_len = (uint32_t)sz;
		total += (uint32_t)sz;
	}

	struct ion_buf img;

	if (ion_alloc_buf(ta->ion, total, ION_HEAP_TA_IMG, &img, 20) < 0)
		return -1;
	uint8_t *p = img.ptr;

	for (int i = 0; i <= phnum; i++) {
		off_t sz;

		ta_segment_name(fn, sizeof fn, dir, name, i);
		sz = file_size(fn);
		f = fopen(fn, "rb");
		if (!f || fread(p, 1, (size_t)sz, f) != (size_t)sz) {
			lg("read %s failed", fn);
			if (f)
				fclose(f);
			ion_free_buf(&img);
			return -1;
		}
		fclose(f);
		p += sz;
	}

	struct qsee_load_img_req req;

	memset(&req, 0, sizeof req);
	req.mdt_len = mdt_len;
	req.img_len = total;
	req.ifd_data_fd = img.fd;
	snprintf(req.img_name, sizeof req.img_name, "%s", name);
	req.app_arch = cls;
	int rc = ioctl(ta->qfd, QSEE_LOAD_APP, &req);
	int err = errno;

	ion_free_buf(&img);
	if (rc < 0 && err == EEXIST) {
		/* Trustlet đã được tiến trình khác nạp (fd còn mở) — dùng chung app_id. */
		struct qsee_app_load_query q;

		memset(&q, 0, sizeof q);
		snprintf(q.app_name, sizeof q.app_name, "%s", name);
		if (ioctl(ta->qfd, QSEE_APP_LOADED_QUERY, &q) == 0 && q.app_id) {
			ta->app_id = q.app_id;
			lg("%s da nap san (app_id=%u, arch=%u)", name, q.app_id, q.app_arch);
			return 0;
		}
	}
	if (rc < 0) {
		lg("LOAD_APP %s (img %u B, mdt %u B, arch %u): %s", name, total, mdt_len, cls,
		   strerror(err));
		return -1;
	}
	ta->app_id = req.app_id;
	lg("loaded %s app_id=%u img=%u B mdt=%u B arch=%u", name, req.app_id, total, mdt_len, cls);
	return 0;
}

static void ta_free(struct fp_ta *ta)
{
	ion_free_buf(&ta->pay);
	ion_free_buf(&ta->sb);
	if (ta->ion >= 0)
		close(ta->ion);
	if (ta->qfd >= 0)
		close(ta->qfd); /* qseecom_release() tự dỡ app của fd này */
	ta->qfd = ta->ion = -1;
	ta->app_id = 0;
}

int fp_ta_open(struct fp_ta *ta)
{
	const char *dir = getenv("FPTOUCH_TA_DIR");

	memset(ta, 0, sizeof *ta);
	ta->qfd = ta->ion = -1;
	ta->qfd = open("/dev/qseecom", O_RDONLY);
	if (ta->qfd < 0) {
		lg("open /dev/qseecom: %s", strerror(errno));
		return -1;
	}
	uint32_t ver = 0;

	if (ioctl(ta->qfd, QSEE_GET_QSEOS_VERSION, &ver) == 0) {
		ta->qseos_version = ver;
		lg("QSEOS version 0x%x", ver);
	}
	ta->ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
	if (ta->ion < 0) {
		lg("open /dev/ion: %s", strerror(errno));
		ta_free(ta);
		return -1;
	}
	if (ion_alloc_buf(ta->ion, SB_LEN, ION_HEAP_SYSTEM, &ta->sb, 0) < 0) {
		ta_free(ta);
		return -1;
	}
	struct qsee_set_sb_mem_param_req mp;

	memset(&mp, 0, sizeof mp);
	mp.ifd_data_fd = ta->sb.fd;
	mp.virt_sb_base = ta->sb.ptr;
	mp.sb_len = SB_LEN;
	if (ioctl(ta->qfd, QSEE_SET_MEM_PARAM, &mp) < 0) {
		lg("SET_MEM_PARAM: %s", strerror(errno));
		ta_free(ta);
		return -1;
	}
	if (ta_load(ta, dir ? dir : TA_PATH_DEFAULT, TA_NAME) < 0) {
		ta_free(ta);
		return -1;
	}
	/* Payload buffer chỉ cần sau khi nạp app; đóng fd qseecom sẽ tự unload TA. */
	if (ion_alloc_buf(ta->ion, PAYLOAD_LEN, ION_HEAP_SYSTEM, &ta->pay, 0) < 0) {
		ta_free(ta);
		return -1;
	}
	return 0;
}

void fp_ta_close(struct fp_ta *ta)
{
	ta_free(ta);
}

/* Gửi một lệnh; trả status của TA (âm = lỗi) hoặc FPC_ERROR_IO. Payload nằm
 * trong ION buffer, kernel thay 8 byte tại offset 4 bằng địa chỉ vật lý của nó. */
static int ta_xfer(struct fp_ta *ta, uint32_t group, uint32_t cmd, const void *arg, size_t alen,
		   const void *data, size_t dlen)
{
	if (12 + (data ? dlen : 0) > PAYLOAD_LEN)
		return FPC_ERROR_IO;
	memset(ta->pay.ptr, 0, PAYLOAD_LEN);
	*(uint32_t *)(ta->pay.ptr + 0) = group;
	*(uint32_t *)(ta->pay.ptr + 4) = cmd;
	if (arg && alen)
		memcpy(ta->pay.ptr + 8, arg, alen);
	if (data && dlen)
		memcpy(ta->pay.ptr + 12, data, dlen);
	memset(ta->sb.ptr, 0, SB_LEN);
	*(uint32_t *)ta->sb.ptr = PAYLOAD_LEN;

	struct qsee_send_modfd_cmd_req req;

	memset(&req, 0, sizeof req);
	req.cmd_req_buf = ta->sb.ptr;
	req.cmd_req_len = SB_LEN / 2;
	req.resp_buf = ta->sb.ptr + SB_LEN / 2;
	req.resp_len = SB_LEN / 2;
	req.ifd_data[0].fd = ta->pay.fd;
	req.ifd_data[0].cmd_buf_offset = 4;

	if (ioctl(ta->qfd, QSEE_SEND_MODFD_CMD_64, &req) < 0) {
		lg("send_cmd (group %u cmd %u): %s", group, cmd, strerror(errno));
		return FPC_ERROR_IO;
	}
	return *(int32_t *)(ta->sb.ptr + SB_LEN / 2);
}

int fp_cmd_data(struct fp_ta *ta, uint32_t group, uint32_t cmd, const void *arg, size_t alen,
		 const void *data, size_t dlen)
{
	int st = ta_xfer(ta, group, cmd, arg, alen, data, dlen);

	if (!ta_busy(st))
		return st;
	usleep(10000);
	st = ta_xfer(ta, group, cmd, arg, alen, data, dlen);
	if (!ta_busy(st))
		return st;
	usleep(20000);
	return FPC_ERROR_TIMEOUT;
}

int fp_cmd(struct fp_ta *ta, uint32_t group, uint32_t cmd)
{
	return fp_cmd_data(ta, group, cmd, NULL, 0, NULL, 0);
}

int fp_cmd_arg(struct fp_ta *ta, uint32_t group, uint32_t cmd, const void *arg, size_t len)
{
	return fp_cmd_data(ta, group, cmd, arg, len, NULL, 0);
}

int fp_cmd_u32(struct fp_ta *ta, uint32_t group, uint32_t cmd, uint32_t v)
{
	return fp_cmd_data(ta, group, cmd, &v, sizeof v, NULL, 0);
}

int fp_cmd_u64(struct fp_ta *ta, uint32_t group, uint32_t cmd, uint64_t v)
{
	return fp_cmd_data(ta, group, cmd, &v, sizeof v, NULL, 0);
}

uint32_t fp_resp_u32(const struct fp_ta *ta, size_t off)
{
	uint32_t v;

	memcpy(&v, ta->pay.ptr + off, sizeof v);
	return v;
}

uint64_t fp_resp_u64(const struct fp_ta *ta, size_t off)
{
	uint64_t v;

	memcpy(&v, ta->pay.ptr + off, sizeof v);
	return v;
}

const uint8_t *fp_resp_ptr(const struct fp_ta *ta, size_t off)
{
	return ta->pay.ptr + off;
}

/* Nạp DB: (4,14) mode nạp → (4,16) từng chunk (TA trả số byte đã nhận) → (4,6).
 * Không có file / file rỗng → (11,7) LOAD_EMPTY_DB, như fpc_tee_set_active_group. */
int fp_db_load(struct fp_ta *ta, const char *path)
{
	struct stat st;

	if (stat(path, &st) < 0 || st.st_size == 0) {
		int r = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_LOAD_EMPTY_DB);

		lg("db: no file, load empty db: %s", fp_st_name(r));
		return r;
	}
	uint32_t size = (uint32_t)st.st_size;
	uint32_t open_arg[2] = { 1, size }; /* [12] = 1 (nạp), [16] = kích thước */
	int r = fp_cmd_data(ta, TA_GROUP_DB, TA_DB_OPEN, NULL, 0, open_arg, sizeof open_arg);

	if (r < 0) {
		lg("db open for load (%u B): %s", size, fp_st_name(r));
		return r;
	}
	FILE *f = fopen(path, "rb");

	if (!f) {
		lg("db: open %s: %s", path, strerror(errno));
		return FPC_ERROR_IO;
	}
	uint8_t *buf = malloc(DB_CHUNK_MAX);

	if (!buf) {
		fclose(f);
		return FPC_ERROR_IO;
	}
	uint32_t done = 0;

	while (done < size) {
		uint32_t want = size - done > DB_CHUNK_MAX ? DB_CHUNK_MAX : size - done;

		if (fread(buf, 1, want, f) != want) {
			lg("db: short read %s", path);
			r = FPC_ERROR_IO;
			break;
		}
		r = fp_cmd_data(ta, TA_GROUP_DB, TA_DB_CHUNK, &want, sizeof want, buf, want);
		if (r <= 0 || (uint32_t)r > want) {
			if (r >= 0)
				r = FPC_ERROR_IO;
			break;
		}
		done += (uint32_t)r;
	}
	free(buf);
	fclose(f);
	if (r < 0) {
		lg("db load chunk at %u/%u: %s", done, size, fp_st_name(r));
		return r;
	}
	r = fp_cmd(ta, TA_GROUP_DB, TA_DB_CLOSE);
	lg("db loaded %u B from %s: %s", size, path, fp_st_name(r));
	return r;
}

static int mkdirs_for(const char *path)
{
	char tmp[512];

	snprintf(tmp, sizeof tmp, "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		mkdir(tmp, 0700);
		*p = '/';
	}
	return 0;
}

/* Xuất DB: (4,6) → kích thước ở [8]; (4,14) mode xuất; (4,16) đọc từng chunk
 * (TA trả số byte còn lại, dữ liệu ở [12]) → ghi file tạm rồi rename. */
int fp_db_store(struct fp_ta *ta, const char *path)
{
	int r = fp_cmd_u32(ta, TA_GROUP_DB, TA_DB_CLOSE, 0);

	if (r < 0) {
		lg("db store begin: %s", fp_st_name(r));
		return r;
	}
	uint32_t size = fp_resp_u32(ta, 8);

	if (size == 0) {
		lg("db store: empty database");
		unlink(path);
		return 0;
	}
	uint32_t open_arg[2] = { 0, size }; /* [12] = 0 (xuất), [16] = kích thước */

	r = fp_cmd_data(ta, TA_GROUP_DB, TA_DB_OPEN, NULL, 0, open_arg, sizeof open_arg);
	if (r < 0) {
		lg("db open for store (%u B): %s", size, fp_st_name(r));
		return r;
	}
	uint8_t *buf = malloc(size);

	if (!buf)
		return FPC_ERROR_IO;
	uint32_t done = 0;

	while (done < size) {
		uint32_t want = size - done > DB_CHUNK_MAX ? DB_CHUNK_MAX : size - done;

		r = fp_cmd_data(ta, TA_GROUP_DB, TA_DB_CHUNK, &want, sizeof want, NULL, 0);
		if (r < 0)
			break;
		uint32_t left = (uint32_t)r;

		if (left > size - done || size - done - left > want) {
			lg("db store: bad chunk count %u at %u/%u", left, done, size);
			r = FPC_ERROR_IO;
			break;
		}
		uint32_t got = size - done - left;

		memcpy(buf + done, fp_resp_ptr(ta, 12), got);
		done += got;
	}
	if (r >= 0) {
		mkdirs_for(path);
		char tmp[560];

		snprintf(tmp, sizeof tmp, "%s.tmp", path);
		FILE *f = fopen(tmp, "wb");

		if (!f || fwrite(buf, 1, size, f) != size) {
			lg("db: write %s: %s", tmp, strerror(errno));
			r = FPC_ERROR_IO;
		}
		if (f) {
			fflush(f);
			fsync(fileno(f));
			fclose(f);
		}
		chmod(tmp, 0600);
		if (r >= 0 && rename(tmp, path) < 0) {
			lg("db: rename %s: %s", path, strerror(errno));
			r = FPC_ERROR_IO;
		}
		if (r < 0)
			unlink(tmp);
	}
	free(buf);
	lg("db stored %u B to %s: %s", size, path, fp_st_name(r));
	return r;
}

void fp_show_info(struct fp_ta *ta)
{
	/* (12,1): TA ghi chuỗi build info vào payload. */
	int st = fp_cmd(ta, TA_GROUP_BUILD, TA_BUILD_INFO);

	lg("build info (12,1): %s (%d)", fp_st_name(st), st);
	if (st >= 0) {
		char s[160];
		size_t o = 0;

		/* Bỏ 8 byte lệnh ở đầu, in phần chữ in được. */
		for (size_t i = 8; i < PAYLOAD_LEN && o + 1 < sizeof s; i++) {
			uint8_t c = ta->pay.ptr[i];

			if (c == 0)
				break;
			if (c >= 0x20 && c < 0x7f)
				s[o++] = (char)c;
		}
		s[o] = 0;
		lg("  TA: %s", s);
	}
	/* (6,2): hai byte tại payload[8], payload[9]. */
	st = fp_cmd(ta, TA_GROUP_INFO, TA_INFO_SENSOR);
	lg("sensor info (6,2): %s (%d) sensor=%u product=%u", fp_st_name(st), st,
	   ta->pay.ptr[8], ta->pay.ptr[9]);
}
