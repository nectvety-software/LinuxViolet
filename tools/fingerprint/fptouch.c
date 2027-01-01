/* nova-fptouch — rung nhẹ khi ngón tay chạm cảm biến vân tay FPC1020.
 *
 * Cảm biến FPC1020 trên violet chỉ nói SPI từ TrustZone: driver kernel
 * (fpc1020_tee.c) bật nguồn/reset/IRQ nhưng "will NOT send any commands to the
 * sensor", nên ngắt chỉ bắn sau khi cảm biến được khởi tạo qua trustlet
 * "fpctzapp" (/lib/firmware/image/fpctzapp.{mdt,bNN}). Chương trình này tự nói
 * chuyện với /dev/qseecom + /dev/ion (không cần libQSEEComAPI/qseecomd), đưa
 * cảm biến vào chế độ chờ ngón tay rồi poll() node sysfs `irq` — ISR của driver
 * gọi sysfs_notify() nên phản hồi tức thì, không phải đọc /proc/interrupts.
 *
 * Giao thức trustlet (đảo ngược từ HAL stock fingerprint.fpc.default.so và
 * libQSEEComAPI.so trong vendor.img):
 *   - nạp app: shared buffer 0x80 (64 B lệnh + 64 B đáp ứng); image là các file
 *     nối tiếp mdt|b00|..|b07 đặt trong ION buffer (heap 19), app_arch = ELF
 *     class của mdt (1 = 32 bit); kernel tự nạp cmnlib trước.
 *   - mỗi lệnh: payload {group, command, ...} nằm trong ION buffer riêng; word
 *     đầu của vùng lệnh = độ dài payload, kernel ghi địa chỉ vật lý của ION
 *     buffer vào offset 4 (SEND_MODFD_CMD_64, cmd_buf_offset = 4); status là
 *     int32 ở đầu vùng đáp ứng (âm = lỗi, class -14 = TA bận → thử lại).
 *   - group 10 = cảm biến/chạm: 0 và 5 = init, 3 = chờ ngón tay chạm xuống,
 *     2 = chờ nhấc lên, 1 = xác nhận/đọc trạng thái sau ngắt (1 = đã nhấc).
 *   - (12,1) = build info, (6,2) = sensor info, (11,0) = bio init.
 *
 *   nova-fptouch [ms]          daemon: rung `ms` (mặc định 30) mỗi lần chạm;
 *                              `init` gọi "nova-fptouch 30"
 *   nova-fptouch test [giây]   nạp TA, in build/sensor info, init, kích hoạt rồi
 *                              theo dõi IRQ trong N giây (mặc định 10); rung khi
 *                              có FPTOUCH_VIB=1
 *   nova-fptouch info          chỉ nạp TA rồi in build/sensor info
 *
 * Env: FPTOUCH_MS (ms rung, mặc định 30), FPTOUCH_LOG (file log, mặc định
 * /tmp/fptouch.log khi mở được, không thì stderr), FPTOUCH_TA_DIR, FPTOUCH_VIB.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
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
#define QSEE_UNLOAD_APP _IO(QSEE_IOC_MAGIC, 9)
#define QSEE_APP_LOADED_QUERY _IOWR(QSEE_IOC_MAGIC, 15, struct qsee_app_load_query)
#define QSEE_SEND_MODFD_CMD_64 _IOWR(QSEE_IOC_MAGIC, 35, struct qsee_send_modfd_cmd_req)
#define ELFCLASS32 1
#define ELFCLASS64 2

/* ---------- Lệnh của trustlet fpctzapp ---------- */
#define TA_GROUP_SENSOR 10
#define TA_SENSOR_INIT 0	/* fpc_tee_sensor_init, bước 1 */
#define TA_SENSOR_IRQ_STATUS 1	/* xác nhận sau ngắt; trả 1 = đã nhấc tay */
#define TA_SENSOR_WAIT_UP 2	/* chờ nhấc tay lên */
#define TA_SENSOR_WAIT_DOWN 3	/* chờ chạm tay xuống */
#define TA_SENSOR_INIT2 5	/* fpc_tee_sensor_init, bước 2 (sau khi có irq) */
#define TA_GROUP_BIO 11
#define TA_BIO_INIT 0
#define TA_GROUP_BUILD 12
#define TA_BUILD_INFO 1
#define TA_GROUP_INFO 6
#define TA_INFO_SENSOR 2

#define TA_PATH_DEFAULT "/lib/firmware/image"
#define TA_NAME "fpctzapp"
#define SB_LEN 0x80		 /* 64 B lệnh + 64 B đáp ứng, như HAL stock */
#define PAYLOAD_LEN 0x1490	 /* ION buffer payload, như HAL stock */
#define IRQ_SYSFS "/sys/bus/platform/devices/soc:fpc1020/irq"
#define IRQ_INTERRUPTS_NAME "soc:fpc1020"
#define HAPTICS "/opt/state/haptics"
#define VIB_DUR "/sys/class/leds/vibrator/duration"
#define VIB_ACT "/sys/class/leds/vibrator/activate"
#define FPC_ERROR_IO -6
#define FPC_ERROR_TIMEOUT -13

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

static const char *st_name(int st)
{
	static char b[32];

	switch (st) {
	case 0: return "OK";
	case -6: return "FPC_ERROR_IO";
	case -13: return "FPC_ERROR_TIMEOUT";
	case -14: return "FPC_ERROR_TA_BUSY";
	default:
		snprintf(b, sizeof b, "%d", st);
		return b;
	}
}

struct ion_buf {
	int fd;
	uint8_t *ptr;
	size_t len;
};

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

struct ta {
	int qfd;
	int ion;
	struct ion_buf sb;
	struct ion_buf pay;
	uint32_t app_id;
	uint32_t qseos_version;
};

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
static int ta_load(struct ta *ta, const char *dir, const char *name)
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
			lg("%s đã nạp sẵn (app_id=%u, arch=%u)", name, q.app_id, q.app_arch);
			return 0;
		}
	}
	if (rc < 0) {
		lg("LOAD_APP %s (img %u B, mdt %u B, arch %u): %s", name, total, mdt_len, cls,
		   strerror(err));
		return -1;
	}
	ta->app_id = req.app_id;
	lg("loaded %s app_id=%u img=%u B mdt=%u B arch=%u", name, req.app_id, total, mdt_len,
	   cls);
	return 0;
}

/* Gửi một lệnh; trả status của TA (âm = lỗi) hoặc FPC_ERROR_IO. Payload nằm
 * trong ION buffer, kernel thay 8 byte tại offset 4 bằng địa chỉ vật lý của nó. */
static int ta_xfer(struct ta *ta, const uint32_t *payload, size_t words)
{
	memset(ta->pay.ptr, 0, PAYLOAD_LEN);
	memcpy(ta->pay.ptr, payload, words * 4);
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
		lg("send_cmd (group %u cmd %u): %s", payload[0], payload[1], strerror(errno));
		return FPC_ERROR_IO;
	}
	return *(int32_t *)(ta->sb.ptr + SB_LEN / 2);
}

/* Lệnh (group, command) với thử lại khi TA bận, như HAL stock. */
static int ta_cmd2(struct ta *ta, uint32_t group, uint32_t cmd)
{
	uint32_t p[4] = { group, cmd, 0, 0 };
	int st = ta_xfer(ta, p, 4);

	if (!ta_busy(st))
		return st;
	usleep(10000);
	st = ta_xfer(ta, p, 4);
	if (!ta_busy(st))
		return st;
	usleep(20000);
	return FPC_ERROR_TIMEOUT;
}

static int ta_open(struct ta *ta)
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
		return -1;
	}
	if (ion_alloc_buf(ta->ion, SB_LEN, ION_HEAP_SYSTEM, &ta->sb, 0) < 0)
		return -1;
	struct qsee_set_sb_mem_param_req mp;

	memset(&mp, 0, sizeof mp);
	mp.ifd_data_fd = ta->sb.fd;
	mp.virt_sb_base = ta->sb.ptr;
	mp.sb_len = SB_LEN;
	if (ioctl(ta->qfd, QSEE_SET_MEM_PARAM, &mp) < 0) {
		lg("SET_MEM_PARAM: %s", strerror(errno));
		return -1;
	}
	if (ta_load(ta, dir ? dir : TA_PATH_DEFAULT, TA_NAME) < 0)
		return -1;
	/* Payload buffer chỉ cần sau khi nạp app; đóng fd qseecom sẽ tự unload TA. */
	if (ion_alloc_buf(ta->ion, PAYLOAD_LEN, ION_HEAP_SYSTEM, &ta->pay, 0) < 0)
		return -1;
	return 0;
}

static void ta_close(struct ta *ta)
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

static void ta_show_info(struct ta *ta)
{
	/* (12,1): TA ghi chuỗi build info vào payload. */
	uint32_t p[4] = { TA_GROUP_BUILD, TA_BUILD_INFO, 0, 0 };
	int st = ta_xfer(ta, p, 4);

	lg("build info (12,1): %s (%d)", st_name(st), st);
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
	uint32_t q[4] = { TA_GROUP_INFO, TA_INFO_SENSOR, 0, 0 };
	st = ta_xfer(ta, q, 4);
	lg("sensor info (6,2): %s (%d) sensor=%u product=%u", st_name(st), st,
	   ta->pay.ptr[8], ta->pay.ptr[9]);
}

/* ---------- IRQ của driver fpc1020 ---------- */

static int irq_open(void)
{
	int fd = open(IRQ_SYSFS, O_RDONLY);

	if (fd >= 0)
		return fd;
	/* HAL stock tìm thiết bị theo modalias=fpc1020 trong /sys/bus/platform/devices. */
	DIR *d = opendir("/sys/bus/platform/devices");
	char path[512], modalias[128];

	if (!d)
		return -1;
	for (struct dirent *e; (e = readdir(d)) != NULL;) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "/sys/bus/platform/devices/%s/modalias", e->d_name);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		int hit = fgets(modalias, sizeof modalias, f) && strstr(modalias, "fpc1020");
		fclose(f);
		if (!hit)
			continue;
		snprintf(path, sizeof path, "/sys/bus/platform/devices/%s/irq", e->d_name);
		fd = open(path, O_RDONLY);
		break;
	}
	closedir(d);
	return fd;
}

static int irq_level(int fd)
{
	char b[16];

	if (lseek(fd, 0, SEEK_SET) < 0)
		return -1;
	int n = (int)read(fd, b, sizeof b - 1);

	if (n <= 0)
		return -1;
	b[n] = 0;
	return atoi(b);
}

/* 1 = có ngắt, 0 = hết giờ, -1 = lỗi. Phải đọc sau poll để nhận lần notify sau. */
static int irq_wait(int fd, int timeout_ms)
{
	struct pollfd p = { .fd = fd, .events = POLLPRI };
	int r = poll(&p, 1, timeout_ms);

	if (r <= 0)
		return r < 0 ? -1 : 0;
	char b[64];

	lseek(fd, 0, SEEK_SET);
	(void)!read(fd, b, sizeof b);
	return 1;
}

static long irq_count(void)
{
	FILE *f = fopen("/proc/interrupts", "r");
	char line[512];
	long v = -1;

	if (!f)
		return -1;
	while (fgets(line, sizeof line, f)) {
		if (!strstr(line, IRQ_INTERRUPTS_NAME))
			continue;
		char *colon = strchr(line, ':');

		/* IRQ number đứng trước ':', bộ đếm CPU0 đứng ngay sau. */
		v = colon ? strtol(colon + 1, NULL, 10) : -1;
		break;
	}
	fclose(f);
	return v;
}

/* ---------- Rung ---------- */

static int write_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, s, strlen(s));
	close(fd);
	return n == (ssize_t)strlen(s) ? 0 : -1;
}

static void vibrate(int ms)
{
	char b[16];

	snprintf(b, sizeof b, "%d", ms);
	if (write_str(VIB_DUR, b) == 0)
		write_str(VIB_ACT, "1");
}

static int haptics_on(void)
{
	FILE *f = fopen(HAPTICS, "r");
	int v = 1;

	if (!f)
		return 1;
	if (fscanf(f, "%d", &v) != 1)
		v = 1;
	fclose(f);
	return v != 0;
}

/* ---------- Trình tự khởi tạo như fpc_hal_open của HAL stock ---------- */

static int sensor_init(struct ta *ta, int *irq_fd)
{
	int st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_INIT);

	lg("sensor init (10,0): %s", st_name(st));
	if (st < 0)
		return -1;
	*irq_fd = irq_open();
	if (*irq_fd < 0) {
		lg("cannot open fpc1020 irq node");
		return -1;
	}
	irq_level(*irq_fd); /* đọc một lần để poll() nhận sysfs_notify */
	st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_INIT2);
	lg("sensor init2 (10,5): %s", st_name(st));
	if (st < 0)
		return -1;
	st = ta_cmd2(ta, TA_GROUP_BIO, TA_BIO_INIT);
	lg("bio init (11,0): %s", st_name(st));
	return 0;
}

static void log_open(void)
{
	const char *path = getenv("FPTOUCH_LOG");

	if (!path)
		path = "/tmp/fptouch.log";
	g_log = fopen(path, "a");
}

static int mode_info(void)
{
	struct ta ta;

	if (ta_open(&ta) < 0) {
		ta_close(&ta);
		return 1;
	}
	ta_show_info(&ta);
	ta_close(&ta);
	return 0;
}

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
}

/* Chờ IRQ: 1 = có ngắt, 0 = hết hạn (chỉ khi có deadline), -1 = lỗi poll. */
static int wait_irq(int irq_fd, int verbose, const char *phase, long deadline)
{
	for (;;) {
		int timeout = -1;

		if (deadline) {
			long left = deadline - now_ms();

			if (left <= 0)
				return 0;
			timeout = left > 50 ? 50 : (int)left;
		}
		int r = irq_wait(irq_fd, timeout);

		if (r < 0)
			return -1;
		if (r == 0) {
			if (!deadline)
				return 0;
			continue;
		}
		if (verbose)
			lg("%s: irq level=%d count=%ld", phase, irq_level(irq_fd), irq_count());
		return 1;
	}
}

/* Máy trạng thái chạm — daemon chạy vô hạn, test dừng sau `seconds`.
 *
 * Lưu ý quan trọng về sysfs: kernel cài cờ notify của node `irq` cho tới khi
 * node được đọc, nên phải đọc node ngay sau MỌI lệnh TA (irq_sync) — nếu không,
 * cạnh ngắt do chính lệnh arm tạo ra làm poll() thức dậy ngay và daemon tự đánh
 * dấu "touch" liên tục (đã gặp: 1737 touch/60 s không có ngón tay).
 *
 * (10,1) đọc/xác nhận ngắt: trả 1 = không có ngón tay (fpc_tee_wait_finger_lost
 * của HAL stock chỉ chấp nhận đúng giá trị 1), giá trị dương khác = ngón tay chạm.
 *   DOWN: (10,3) → IRQ → (10,1); 1 = cạnh giả, bỏ qua; khác 1 = chạm → rung 1 lần
 *   UP:   (10,2) → IRQ → (10,1); 1 = ngón tay đã nhấc → quay lại DOWN
 * Trả về số lần chạm (test), -1 khi TA lỗi. */
static int touch_loop(struct ta *ta, int irq_fd, int ms, int vib, int verbose, int seconds)
{
	long deadline = seconds > 0 ? now_ms() + seconds * 1000L : 0;
	int touches = 0, st, r;

	for (;;) {
		st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_DOWN);
		if (st < 0) {
			lg("arm wait-down: %s", st_name(st));
			return -1;
		}
		irq_level(irq_fd); /* xoá cờ notify của cạnh do lệnh arm tạo ra */
		if (verbose)
			lg("armed wait-down (10,3) level=%d count=%ld", irq_level(irq_fd),
			   irq_count());
		for (;;) {
			r = wait_irq(irq_fd, verbose, "down", deadline);
			if (r < 0)
				return -1;
			if (r == 0)
				goto done;
			st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_IRQ_STATUS);
			if (verbose)
				lg("down: irq status (10,1)=%d level=%d count=%ld", st,
				   irq_level(irq_fd), irq_count());
			if (st < 0) {
				lg("irq status (10,1): %s", st_name(st));
				return -1;
			}
			if (st != 1)
				break; /* ngón tay chạm */
			/* cạnh giả: cảm biến vẫn ở chế độ chờ, chỉ bỏ qua */
		}
		touches++;
		lg("touch #%d (count=%ld, irq status (10,1)=%d)%s", touches, irq_count(), st,
		   haptics_on() ? "" : " (haptics off)");
		if (vib && haptics_on())
			vibrate(ms);

		st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_UP);
		if (st < 0) {
			lg("arm wait-up: %s", st_name(st));
			return -1;
		}
		irq_level(irq_fd);
		for (;;) {
			r = wait_irq(irq_fd, verbose, "up", deadline);
			if (r < 0)
				return -1;
			if (r == 0)
				goto done;
			st = ta_cmd2(ta, TA_GROUP_SENSOR, TA_SENSOR_IRQ_STATUS);
			if (verbose)
				lg("up: irq status (10,1)=%d level=%d count=%ld", st,
				   irq_level(irq_fd), irq_count());
			if (st < 0) {
				lg("irq status (10,1): %s", st_name(st));
				return -1;
			}
			if (st == 1)
				break; /* ngón tay đã nhấc */
		}
	}
done:
	lg("done: %d touch(es), irq count=%ld", touches, irq_count());
	return touches;
}

static int mode_test(int seconds)
{
	struct ta ta;
	int irq_fd = -1, vib = getenv("FPTOUCH_VIB") && atoi(getenv("FPTOUCH_VIB"));

	if (ta_open(&ta) < 0 || sensor_init(&ta, &irq_fd) < 0) {
		lg("test: init failed");
		goto out;
	}
	ta_show_info(&ta);
	lg("test %d s: touch the sensor (hold ~1 s, lift, repeat)", seconds);
	touch_loop(&ta, irq_fd, 30, vib, 1, seconds);
out:
	if (irq_fd >= 0)
		close(irq_fd);
	ta_close(&ta);
	return 0;
}

static int mode_daemon(int ms)
{
	for (;;) {
		struct ta ta;
		int irq_fd = -1;

		if (ta_open(&ta) < 0 || sensor_init(&ta, &irq_fd) < 0) {
			lg("init failed, retry in 5 s");
			if (irq_fd >= 0)
				close(irq_fd);
			ta_close(&ta);
			sleep(5);
			continue;
		}
		lg("daemon ready (vibrate %d ms)", ms);
		touch_loop(&ta, irq_fd, ms, 1, 0, 0);
		lg("daemon loop ended, re-initialising");
		close(irq_fd);
		ta_close(&ta);
		sleep(1);
	}
	return 0;
}

int main(int argc, char **argv)
{
	/* `nova-fptouch 30` (dòng init) = daemon rung 30 ms; hoặc daemon|test|info. */
	const char *mode = argc > 1 ? argv[1] : "daemon";
	int ms = getenv("FPTOUCH_MS") ? atoi(getenv("FPTOUCH_MS")) : 30;

	if (argc > 1 && atoi(argv[1]) > 0) {
		ms = atoi(argv[1]);
		mode = "daemon";
	}
	if (ms < 10)
		ms = 10;
	log_open();
	if (!strcmp(mode, "info"))
		return mode_info();
	if (!strcmp(mode, "test"))
		return mode_test(argc > 2 ? atoi(argv[2]) : 10);
	if (strcmp(mode, "daemon"))
		fprintf(stderr,
			"usage: nova-fptouch [ms | daemon | test [sec] | info]  (env FPTOUCH_MS, FPTOUCH_VIB, FPTOUCH_LOG)\n");
	return mode_daemon(ms);
}
