/* nova-fingerprint (liên kết cứng: nova-fptouch) — daemon + CLI cảm biến vân tay
 * FPC1020 của violet.
 *
 * Cảm biến chỉ nói SPI từ TrustZone, nên mọi thao tác đều đi qua trustlet
 * "fpctzapp" (xem fp_ta.c). Một daemon duy nhất sở hữu cảm biến và:
 *   - rung nhẹ khi ngón tay chạm (chế độ chờ, như bản nova-fptouch đầu tiên);
 *   - nhận lệnh từ shell qua Unix socket /tmp/nova-fpd.sock:
 *       PING | STATUS | ENROLL | VERIFY [ms] | LIST | REMOVE <id|all> | CANCEL
 *     tiến trình CLI `nova-fingerprint <status|enroll|verify|list|remove>`
 *     chỉ nối socket rồi chuyển kết quả thành exit code (0 = OK/khớp, 1 = không
 *     khớp/thất bại, 2 = không sẵn sàng, 3 = hết giờ chờ ngón tay).
 *
 * Luồng sinh trắc (đảo ngược từ HAL stock — fpc_tee_* trong
 * fingerprint.fpc.default.so):
 *   - DB template là blob do TA xuất qua (4,6)/(4,14)/(4,16), host lưu ở
 *     <state>/fingerprint/db.bin và nạp lại khi khởi động (4,14) mode nạp.
 *   - Image máy này không có TA keymaster/gatekeeper nên không tạo được token
 *     (HAT) hợp lệ; HAL ở chế độ engineering tắt kiểm token bằng (3,6)=0 rồi
 *     gọi (11,1) begin_enrol thẳng — ta làm y như vậy.
 *   - enroll: begin_enrol → lặp {chờ ngón tay (10,3), chụp (10,4), enrol (11,2)}
 *     tới khi remaining = 0 → end_enrol (11,3) trả finger id → lưu DB.
 *   - verify: set challenge (3,1) → lặp {chờ ngón tay, chụp, identify (11,4)}:
 *     0 = khớp (id ở payload+8), 4 = không khớp.
 *
 * Pitfall sysfs: kernel cài cờ notify của node `irq` cho tới khi node được đọc,
 * nên phải đọc node ngay sau MỌI lệnh TA — nếu không, cạnh ngắt do chính lệnh
 * arm tạo ra làm poll() thức dậy ngay (đã gặp: 1737 touch/60 s không có tay).
 *
 *   nova-fingerprint [ms]        daemon rung `ms` (init gọi "nova-fptouch 30")
 *   nova-fingerprint daemon | test [giây] | info
 *   nova-fingerprint status | enroll [--progress FILE] | verify [--timeout ms]
 *                           | list | remove <id|all>
 *
 * Env: FPTOUCH_MS (ms rung, mặc định 30), FPTOUCH_LOG (mặc định
 * /tmp/fptouch.log), FPTOUCH_TA_DIR, FPTOUCH_DB (file DB template; mặc định
 * $NOVA_FACEID_DIR/fingerprint/db.bin), FPTOUCH_VIB (test).
 */
#define _GNU_SOURCE 1
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "fp_ta.h"

#define VERSION "2"
#define IRQ_SYSFS "/sys/bus/platform/devices/soc:fpc1020/irq"
#define IRQ_INTERRUPTS_NAME "soc:fpc1020"
#define HAPTICS "/opt/state/haptics"
#define VIB_DUR "/sys/class/leds/vibrator/duration"
#define VIB_ACT "/sys/class/leds/vibrator/activate"
#define SOCK_PATH "/tmp/nova-fpd.sock"
#define LOCK_PATH "/tmp/nova-fpd.lock"
#define STATE_DIR_DEFAULT "/opt/state"
#define DB_REL "fingerprint/db.bin"
#define ENROLL_MAX_MS 150000
#define ENROLL_MAX_TRIES 100
#define VERIFY_DEFAULT_MS 30000
#define VERIFY_MAX_TRIES 8
#define CAPTURE_RETRY 4 /* HAL stock chụp lại tới 4 lần khi status = 1 */

static int g_listen = -1; /* socket lắng nghe của daemon */
static int g_client = -1; /* client đang được phục vụ (flow) */
static int g_cancel; /* CANCEL hoặc client ngắt kết nối */
static int g_touch; /* 0 = tắt, 1 = đang chờ chạm xuống, 2 = đang chờ nhấc */
static long g_touches;

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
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

/* Đọc node `irq`: xoá cờ sysfs_notify để poll() chỉ thức dậy khi có ngắt mới. */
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

static void haptic(int ms)
{
	if (haptics_on())
		vibrate(ms);
}

/* ---------- Socket: dòng lệnh/dáp ứng ASCII ---------- */

static void reply(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void reply(const char *fmt, ...)
{
	if (g_client < 0)
		return;
	char b[256];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);

	va_end(ap);
	if (n > 0)
		(void)!write(g_client, b, (size_t)n);
}

static int read_line(int fd, char *buf, size_t n, int timeout_ms)
{
	size_t o = 0;
	long deadline = now_ms() + timeout_ms;

	for (;;) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		long left = deadline - now_ms();

		if (left <= 0)
			return -1;
		int r = poll(&p, 1, left > 1000 ? 1000 : (int)left);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			continue;
		char c;
		ssize_t k = recv(fd, &c, 1, 0);

		if (k <= 0)
			return -1;
		if (c == '\n' || c == '\r') {
			if (o)
				break;
			continue;
		}
		if (o + 1 < n)
			buf[o++] = c;
	}
	buf[o] = 0;
	return (int)o;
}

/* Nhận lệnh CANCEL từ một kết nối thứ hai trong khi đang chạy flow. */
static void poll_cancel(void)
{
	struct pollfd p = { .fd = g_listen, .events = POLLIN };

	if (g_listen < 0 || poll(&p, 1, 0) <= 0)
		return;
	int c = accept(g_listen, NULL, NULL);
	char line[32];

	if (c < 0)
		return;
	if (read_line(c, line, sizeof line, 500) > 0 && !strcmp(line, "CANCEL"))
		g_cancel = 1;
	(void)!write(c, g_cancel ? "OK\n" : "ERR 4 busy\n", g_cancel ? 3 : 12);
	close(c);
}

/* Chờ IRQ: 1 = có ngắt, 0 = hết hạn (chỉ khi có deadline), -1 = huỷ/lỗi.
 * Trong flow: client ngắt kết nối hoặc gửi CANCEL → huỷ. */
static int wait_irq(int irq_fd, long deadline)
{
	for (;;) {
		struct pollfd p[2];
		int n = 0;

		p[n].fd = irq_fd;
		p[n].events = POLLPRI;
		p[n++].revents = 0;
		if (g_client >= 0) {
			p[n].fd = g_client;
			p[n].events = POLLIN;
			p[n++].revents = 0;
		}
		int timeout = -1;

		if (deadline) {
			long left = deadline - now_ms();

			if (left <= 0)
				return 0;
			timeout = left > 100 ? 100 : (int)left;
		}
		int r = poll(p, n, timeout);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			fp_log("wait_irq: poll failed: %s (n=%d irq=%d client=%d)", strerror(errno),
			       n, irq_fd, g_client);
			return -1;
		}
		if (p[0].revents & (POLLPRI | POLLERR)) {
			irq_level(irq_fd);
			return 1;
		}
		if (n > 1 && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			char b[64];

			/* Shell không gửi gì thêm sau lệnh: có dữ liệu/ngắt kết nối đều là huỷ. */
			if (recv(g_client, b, sizeof b, MSG_DONTWAIT) == 0)
				fp_log("client gone -> cancel");
			else
				fp_log("client sent extra data -> cancel");
			g_cancel = 1;
			return -1;
		}
		poll_cancel();
		if (g_cancel) {
			fp_log("cancelled");
			return -1;
		}
	}
}

/* ---------- Thao tác cảm biến dùng chung ---------- */

/* Arm (10,3) rồi chờ ngón tay chạm: 1 = có, 0 = hết giờ, -1 = huỷ/lỗi TA. */
static int finger_down(struct fp_ta *ta, int irq_fd, long deadline)
{
	int st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_DOWN);

	if (st < 0) {
		fp_log("arm wait-down: %s", fp_st_name(st));
		return -1;
	}
	irq_level(irq_fd); /* xoá cờ notify của cạnh do lệnh arm tạo ra */
	for (;;) {
		int r = wait_irq(irq_fd, deadline);

		if (r <= 0) {
			if (r == 0)
				fp_log("finger_down: timeout");
			return r;
		}
		st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_IRQ_STATUS);
		if (st < 0) {
			fp_log("irq status (10,1): %s", fp_st_name(st));
			return -1;
		}
		if (st != 1)
			return 1; /* ngón tay chạm; cạnh giả thì cảm biến vẫn chờ, bỏ qua */
	}
}

/* Arm (10,2) rồi chờ nhấc tay: 1 = đã nhấc, 0 = hết giờ, -1 = huỷ/lỗi TA. */
static int finger_up(struct fp_ta *ta, int irq_fd, long deadline)
{
	int st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_UP);

	if (st < 0) {
		fp_log("arm wait-up: %s", fp_st_name(st));
		return -1;
	}
	irq_level(irq_fd);
	for (;;) {
		int r = wait_irq(irq_fd, deadline);

		if (r <= 0)
			return r;
		st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_IRQ_STATUS);
		if (st < 0) {
			fp_log("irq status (10,1): %s", fp_st_name(st));
			return -1;
		}
		if (st == 1)
			return 1; /* ngón tay đã nhấc */
	}
}

/* Chờ nhấc tay (tối đa 15 s) để lần chạm sau tính là một lần chạm mới. */
static void wait_finger_gone(struct fp_ta *ta, int irq_fd)
{
	if (finger_up(ta, irq_fd, now_ms() + 15000) < 0)
		g_cancel = 0; /* hết giờ/huỷ ở đây không huỷ flow */
}

/* Chụp ảnh đang có ngón tay: status 0 = dùng được; HAL stock chụp lại khi
 * status = 1 (tay chưa đứng yên). Trả status chụp, âm = lỗi TA/huỷ. */
static int capture(struct fp_ta *ta, int irq_fd, long deadline, int *st_out)
{
	int cst = -1;

	for (int k = 0; k < CAPTURE_RETRY; k++) {
		irq_level(irq_fd);
		uint8_t zero = 0;
		int st = fp_cmd_arg(ta, TA_GROUP_SENSOR, TA_SENSOR_CAPTURE, &zero, 1);

		*st_out = st;
		if (st < 0) {
			fp_log("capture (10,4): %s", fp_st_name(st));
			return -1;
		}
		cst = (int)fp_resp_u32(ta, 16);
		if (cst != 1)
			return cst;
		fp_log("capture status 1 (finger not settled), retry %d", k + 1);
		int r = finger_down(ta, irq_fd, deadline);

		if (r <= 0)
			return -1;
	}
	return cst;
}

static const char *db_path(char *out, size_t n)
{
	const char *e = getenv("FPTOUCH_DB");

	if (e && *e) {
		snprintf(out, n, "%s", e);
		return out;
	}
	const char *d = getenv("NOVA_FACEID_DIR");

	snprintf(out, n, "%s/%s", (d && *d) ? d : STATE_DIR_DEFAULT, DB_REL);
	return out;
}

/* Nạp DB, chọn gid 0 và tắt kiểm token (máy không có TA keymaster). Trả < 0 khi lỗi. */
static int bio_prepare(struct fp_ta *ta)
{
	char db[512];

	db_path(db, sizeof db);
	int r = fp_db_load(ta, db);

	if (r < 0)
		return -1;
	r = fp_cmd_u32(ta, TA_GROUP_BIO, TA_BIO_SET_GID, 0);
	fp_log("set_gid 0 (11,10): %s", fp_st_name(r));
	if (r < 0)
		return -1;
	r = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_GET_DB_ID);
	if (r >= 0)
		fp_log("template db id (11,11): %llu",
		       (unsigned long long)fp_resp_u64(ta, 16));
	else
		fp_log("template db id (11,11): %s", fp_st_name(r));
	uint8_t off = 0;

	r = fp_cmd_arg(ta, TA_GROUP_AUTH, TA_AUTH_SET_TOKEN_VALIDATION, &off, 1);
	fp_log("token validation off (3,6): %s", fp_st_name(r));
	if (r < 0) {
		/* Dự phòng: lấy challenge rồi nạp token rỗng như fpc_tee_authorize_enrol. */
		uint8_t token[69] = { 0 };
		int c = fp_cmd(ta, TA_GROUP_AUTH, TA_AUTH_GET_ENROL_CHALLENGE);

		fp_log("enrol challenge (3,2): %s", fp_st_name(c));
		r = fp_cmd_data(ta, TA_GROUP_AUTH, TA_AUTH_AUTHORIZE_ENROL, &(uint32_t){ 69 }, 4,
				token, sizeof token);
		fp_log("authorize empty token (3,3): %s", fp_st_name(r));
	}
	return 0;
}

static int store_db(struct fp_ta *ta)
{
	char db[512];

	db_path(db, sizeof db);
	return fp_db_store(ta, db);
}

/* Danh sách finger id: trả số lượng, âm = lỗi TA. */
static int list_ids(struct fp_ta *ta, uint32_t *ids, int max)
{
	uint32_t cap = FP_MAX_IDS;
	int r = fp_cmd_arg(ta, TA_GROUP_BIO, TA_BIO_GET_FINGER_IDS, &cap, 4);

	if (r < 0)
		return r;
	uint32_t cnt = fp_resp_u32(ta, 8);

	if (cnt > (uint32_t)max)
		cnt = (uint32_t)max;
	for (uint32_t i = 0; i < cnt; i++)
		ids[i] = fp_resp_u32(ta, 12 + 4 * i);
	return (int)cnt;
}

/* ---------- Flows ---------- */

static void cmd_status(struct fp_ta *ta)
{
	uint32_t ids[FP_MAX_IDS];
	int n = list_ids(ta, ids, FP_MAX_IDS);

	if (n < 0) {
		reply("ERR 5 list_ids %d\n", n);
		return;
	}
	char b[192];
	size_t o = (size_t)snprintf(b, sizeof b, "%u", (unsigned)n);

	for (int i = 0; i < n && o + 12 < sizeof b; i++)
		o += (size_t)snprintf(b + o, sizeof b - o, " %u", ids[i]);
	reply("OK %s\n", b);
}

static void cmd_list(struct fp_ta *ta)
{
	uint32_t ids[FP_MAX_IDS];
	int n = list_ids(ta, ids, FP_MAX_IDS);

	if (n < 0) {
		reply("ERR 5 list_ids %d\n", n);
		return;
	}
	for (int i = 0; i < n; i++)
		reply("ID %u\n", ids[i]);
	reply("OK %d\n", n);
}

static void cmd_remove(struct fp_ta *ta, const char *arg)
{
	if (arg && !strcmp(arg, "all")) {
		int r = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_LOAD_EMPTY_DB);

		if (r < 0) {
			reply("ERR 6 load_empty_db %d\n", r);
			return;
		}
	} else {
		uint32_t ids[FP_MAX_IDS];
		int n = list_ids(ta, ids, FP_MAX_IDS);
		long want = arg ? strtol(arg, NULL, 10) : -1;

		if (n <= 0 || want < 0) {
			reply("ERR 7 no_such_id\n");
			return;
		}
		int hit = 0;

		for (int i = 0; i < n; i++) {
			if (ids[i] != (uint32_t)want)
				continue;
			int r = fp_cmd_u32(ta, TA_GROUP_BIO, TA_BIO_DELETE_TEMPLATE, ids[i]);

			fp_log("delete template %u (11,9): %s", ids[i], fp_st_name(r));
			if (r < 0) {
				reply("ERR 6 delete %d\n", r);
				return;
			}
			hit = 1;
		}
		if (!hit) {
			reply("ERR 7 no_such_id\n");
			return;
		}
	}
	int r = store_db(ta);

	if (r < 0) {
		reply("ERR 6 store_db %d\n", r);
		return;
	}
	fp_log("templates removed (%s)", arg ? arg : "");
	reply("OK\n");
}

static void cmd_enroll(struct fp_ta *ta, int irq_fd)
{
	int st = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_BEGIN_ENROL);

	fp_log("begin enrol (11,1): %s", fp_st_name(st));
	if (st < 0) {
		reply("ERR 10 begin_enrol %d\n", st);
		return;
	}
	long deadline = now_ms() + ENROLL_MAX_MS;

	for (int tries = 0; tries < ENROLL_MAX_TRIES; tries++) {
		int r = finger_down(ta, irq_fd, deadline);

		if (r < 0) {
			reply("ERR 3 cancelled\n");
			return;
		}
		if (r == 0) {
			reply("ERR 2 timeout\n");
			return;
		}
		int cst = capture(ta, irq_fd, deadline, &st);

		if (cst < 0) {
			reply(g_cancel ? "ERR 3 cancelled\n" : "ERR 11 capture %d\n", st);
			return;
		}
		if (cst != 0) {
			/* 2 = chờ quá lâu, 3 = nhấc quá nhanh, 4 = chất lượng kém. */
			reply("STEP -1 %d\n", cst);
			fp_log("enrol: capture status %d", cst);
			wait_finger_gone(ta, irq_fd);
			continue;
		}
		st = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_ENROL);
		if (st < 0) {
			/* Ví dụ: -x ALREADY_ENROLLED, MAXIMUM_REACHED. */
			fp_log("enrol (11,2): %s", fp_st_name(st));
			reply("ERR 12 enrol %d\n", st);
			return;
		}
		uint32_t remaining = fp_resp_u32(ta, 8);

		if (st == 0) {
			st = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_END_ENROL);
			if (st < 0) {
				fp_log("end enrol (11,3): %s", fp_st_name(st));
				reply("ERR 13 end_enrol %d\n", st);
				return;
			}
			uint32_t id = fp_resp_u32(ta, 8);
			int sr = store_db(ta);

			if (sr < 0) {
				reply("ERR 6 store_db %d\n", sr);
				return;
			}
			haptic(30);
			fp_log("enrolled finger id %u after %d touch(es)", id, tries + 1);
			reply("STEP 0 0\n");
			reply("OK %u\n", id);
			return;
		}
		/* 6 = tiến trình, 7 = ít điểm, 8 = quá giống, 9 = chất lượng, 10 = di động. */
		reply("STEP %u %d\n", remaining, st);
		fp_log("enrol: remaining=%u status=%d (touch %d)", remaining, st, tries + 1);
		haptic(12);
		wait_finger_gone(ta, irq_fd);
	}
	reply("ERR 1 too_many_touches\n");
}

static void cmd_verify(struct fp_ta *ta, int irq_fd, int timeout_ms)
{
	int st = fp_cmd_u64(ta, TA_GROUP_AUTH, TA_AUTH_SET_CHALLENGE, 0);

	if (st < 0)
		fp_log("set challenge (3,1): %s (tiếp tục)", fp_st_name(st));
	irq_level(irq_fd);
	if (timeout_ms <= 0)
		timeout_ms = VERIFY_DEFAULT_MS;
	long deadline = now_ms() + timeout_ms;

	for (int tries = 0; tries < VERIFY_MAX_TRIES; tries++) {
		int r = finger_down(ta, irq_fd, deadline);

		if (r < 0) {
			reply("ERR 3 cancelled\n");
			return;
		}
		if (r == 0) {
			reply("ERR 2 timeout\n");
			return;
		}
		int cst = capture(ta, irq_fd, deadline, &st);

		if (cst < 0) {
			reply(g_cancel ? "ERR 3 cancelled\n" : "ERR 11 capture %d\n", st);
			return;
		}
		if (cst == 0) {
			st = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_IDENTIFY);
			if (st < 0) {
				/* Ví dụ: TOO_MANY_FAILED_ATTEMPTS, STATE. */
				fp_log("identify (11,4): %s", fp_st_name(st));
				reply("ERR 12 identify %d\n", st);
				return;
			}
			if (st == 0) {
				uint32_t id = fp_resp_u32(ta, 8);

				haptic(15);
				fp_log("match finger id %u (try %d)", id, tries + 1);
				reply("OK %u\n", id);
				return;
			}
			fp_log("no match (status %d, try %d)", st, tries + 1);
			reply("MISS\n");
		} else {
			fp_log("verify: capture status %d", cst);
		}
		wait_finger_gone(ta, irq_fd);
	}
	haptic(20);
	reply("ERR 1 nomatch\n");
}

static void handle_client(struct fp_ta *ta, int irq_fd, int c)
{
	char line[128];

	g_client = c;
	g_cancel = 0;
	if (read_line(c, line, sizeof line, 3000) > 0) {
		char *arg = strchr(line, ' ');

		if (arg)
			*arg++ = 0;
		fp_log("cmd: %s %s", line, arg ? arg : "");
		if (!strcmp(line, "PING"))
			reply("OK nova-fingerprint %s\n", VERSION);
		else if (!strcmp(line, "STATUS"))
			cmd_status(ta);
		else if (!strcmp(line, "ENROLL"))
			cmd_enroll(ta, irq_fd);
		else if (!strcmp(line, "VERIFY"))
			cmd_verify(ta, irq_fd, arg ? atoi(arg) : VERIFY_DEFAULT_MS);
		else if (!strcmp(line, "LIST"))
			cmd_list(ta);
		else if (!strcmp(line, "REMOVE"))
			cmd_remove(ta, arg);
		else
			reply("ERR 4 unknown\n");
	}
	close(c);
	g_client = -1;
	g_cancel = 0;
}

/* ---------- Chạm → rung (trạng thái rảnh của daemon) ---------- */

static int touch_rearm(struct fp_ta *ta, int irq_fd)
{
	int st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_DOWN);

	if (st < 0) {
		fp_log("arm wait-down: %s", fp_st_name(st));
		g_touch = 0;
		return -1;
	}
	irq_level(irq_fd); /* xoá cờ notify của cạnh do lệnh arm tạo ra */
	g_touch = 1;
	return 0;
}

static int touch_event(struct fp_ta *ta, int irq_fd, int ms)
{
	int st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_IRQ_STATUS);

	if (st < 0) {
		fp_log("irq status (10,1): %s", fp_st_name(st));
		return -1;
	}
	if (g_touch == 1) {
		if (st == 1)
			return 0; /* cạnh giả: cảm biến vẫn chờ */
		g_touches++;
		fp_log("touch #%ld (count=%ld, irq status (10,1)=%d)%s", g_touches, irq_count(), st,
		       haptics_on() ? "" : " (haptics off)");
		haptic(ms);
		st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_WAIT_UP);
		if (st < 0) {
			fp_log("arm wait-up: %s", fp_st_name(st));
			return -1;
		}
		irq_level(irq_fd);
		g_touch = 2;
	} else if (g_touch == 2 && st == 1) {
		return touch_rearm(ta, irq_fd); /* ngón tay đã nhấc */
	}
	return 0;
}

/* ---------- Trình tự khởi tạo như fpc_hal_open + fpc_set_active_group ---------- */

static int sensor_init(struct fp_ta *ta, int *irq_fd)
{
	int st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_INIT);

	fp_log("sensor init (10,0): %s", fp_st_name(st));
	if (st < 0)
		return -1;
	*irq_fd = irq_open();
	if (*irq_fd < 0) {
		fp_log("cannot open fpc1020 irq node");
		return -1;
	}
	irq_level(*irq_fd); /* đọc một lần để poll() nhận sysfs_notify */
	st = fp_cmd(ta, TA_GROUP_SENSOR, TA_SENSOR_INIT2);
	fp_log("sensor init2 (10,5): %s", fp_st_name(st));
	if (st < 0)
		return -1;
	st = fp_cmd(ta, TA_GROUP_BIO, TA_BIO_INIT);
	fp_log("bio init (11,0): %s", fp_st_name(st));
	return st < 0 ? -1 : 0;
}

static int mode_daemon(int ms)
{
	int lock = open(LOCK_PATH, O_RDWR | O_CREAT, 0600);

	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) < 0) {
		fp_log("another daemon already holds %s", LOCK_PATH);
		return 0;
	}
	signal(SIGPIPE, SIG_IGN);
	g_listen = socket(AF_UNIX, SOCK_STREAM, 0);
	if (g_listen < 0) {
		fp_log("socket: %s", strerror(errno));
		return 1;
	}
	unlink(SOCK_PATH);
	struct sockaddr_un sa;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", SOCK_PATH);
	if (bind(g_listen, (struct sockaddr *)&sa, sizeof sa) < 0 ||
	    chmod(SOCK_PATH, 0600) < 0 || listen(g_listen, 4) < 0) {
		fp_log("bind/listen %s: %s", SOCK_PATH, strerror(errno));
		return 1;
	}
	for (;;) {
		struct fp_ta ta;
		int irq_fd = -1;

		if (fp_ta_open(&ta) < 0 || sensor_init(&ta, &irq_fd) < 0 ||
		    bio_prepare(&ta) < 0) {
			fp_log("init failed, retry in 5 s");
			if (irq_fd >= 0)
				close(irq_fd);
			fp_ta_close(&ta);
			sleep(5);
			continue;
		}
		fp_log("daemon ready (vibrate %d ms)", ms);
		touch_rearm(&ta, irq_fd);
		int running = 1;

		while (running) {
			struct pollfd p[2];
			int n = 0;

			p[n].fd = g_listen;
			p[n].events = POLLIN;
			p[n++].revents = 0;
			if (g_touch) {
				p[n].fd = irq_fd;
				p[n].events = POLLPRI;
				p[n++].revents = 0;
			}
			int r = poll(p, n, -1);

			if (r < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (p[0].revents & POLLIN) {
				int c = accept(g_listen, NULL, NULL);

				if (c >= 0) {
					handle_client(&ta, irq_fd, c);
					/* Flow đã dùng IRQ của nó: lắp lại trạng thái chờ chạm. */
					if (touch_rearm(&ta, irq_fd) < 0)
						running = 0;
				}
			}
			if (n > 1 && (p[1].revents & (POLLPRI | POLLERR))) {
				if (touch_event(&ta, irq_fd, ms) < 0)
					running = 0;
			}
		}
		fp_log("daemon loop ended, re-initialising");
		g_touch = 0;
		close(irq_fd);
		fp_ta_close(&ta);
		sleep(1);
	}
	return 0;
}

/* ---------- Chế độ chạy một lần (không qua daemon) ---------- */

static int standalone_allowed(void)
{
	int lock = open(LOCK_PATH, O_RDWR | O_CREAT, 0600);

	if (lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0) {
		flock(lock, LOCK_UN);
		close(lock);
		return 1;
	}
	if (lock >= 0)
		close(lock);
	return 0;
}

static int mode_info(void)
{
	struct fp_ta ta;
	int irq_fd = -1;

	if (fp_ta_open(&ta) < 0) {
		fp_ta_close(&ta);
		return 1;
	}
	/* TA chỉ nhận lệnh khác sau (10,0); thứ tự như fpc_hal_open. */
	if (sensor_init(&ta, &irq_fd) == 0)
		fp_show_info(&ta);
	if (bio_prepare(&ta) == 0) {
		uint32_t ids[FP_MAX_IDS];
		int n = list_ids(&ta, ids, FP_MAX_IDS);

		fp_log("templates: %d%s", n, n > 0 ? "" : " (none)");
		for (int i = 0; i < n; i++)
			fp_log("  id %u", ids[i]);
	}
	if (irq_fd >= 0)
		close(irq_fd);
	fp_ta_close(&ta);
	return 0;
}

static int mode_test(int seconds)
{
	struct fp_ta ta;
	int irq_fd = -1, touches = 0;
	int vib = getenv("FPTOUCH_VIB") && atoi(getenv("FPTOUCH_VIB"));

	if (fp_ta_open(&ta) < 0 || sensor_init(&ta, &irq_fd) < 0) {
		fp_log("test: init failed");
		goto out;
	}
	fp_show_info(&ta);
	fp_log("test %d s: touch the sensor (hold ~1 s, lift, repeat)", seconds);
	long deadline = now_ms() + seconds * 1000L;

	for (;;) {
		int r = finger_down(&ta, irq_fd, deadline);

		if (r <= 0)
			break;
		touches++;
		fp_log("touch #%d (count=%ld)", touches, irq_count());
		if (vib)
			haptic(30);
		if (finger_up(&ta, irq_fd, deadline) <= 0)
			break;
	}
	fp_log("done: %d touch(es), irq count=%ld", touches, irq_count());
out:
	if (irq_fd >= 0)
		close(irq_fd);
	fp_ta_close(&ta);
	return 0;
}

/* ---------- CLI: nói với daemon qua socket ---------- */

static int sock_connect(void)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un sa;

	if (fd < 0)
		return -1;
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", SOCK_PATH);
	if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Đọc tới dòng OK/ERR cuối; với mỗi dòng khác gọi cb(line) và chép dòng cuối
 * vào `last`. Trả 0 với OK, mã sau "ERR " với ERR, -1 khi mất kết nối. */
static int sock_talk(int fd, const char *cmd, void (*cb)(const char *, void *), void *ud,
		     char *last, size_t lastn)
{
	if (last && lastn)
		last[0] = 0;
	if (write(fd, cmd, strlen(cmd)) < 0)
		return -1;
	char line[256];
	int rc = -1;

	for (;;) {
		if (read_line(fd, line, sizeof line, 180000) < 0)
			break;
		if (!strncmp(line, "OK", 2)) {
			rc = 0;
			break;
		}
		if (!strncmp(line, "ERR ", 4)) {
			rc = atoi(line + 4);
			if (rc <= 0)
				rc = 1;
			fprintf(stderr, "nova-fingerprint: %s\n", line);
			break;
		}
		if (cb)
			cb(line, ud);
	}
	if (last && lastn)
		snprintf(last, lastn, "%s", line);
	return rc;
}

/* Không có daemon → khởi động nó (init cũng làm vậy) rồi chờ socket. Daemon
 * bind socket trước khi nạp TA và chỉ accept sau khi sẵn sàng, nên lệnh của
 * client nằm trong backlog rồi được phục vụ — không cần PING riêng (PING rồi
 * viết tiếp trên cùng socket sẽ bị RST vì daemon đóng kết nối sau mỗi lệnh). */
static int connect_or_start(void)
{
	for (int i = 0; i < 2; i++) {
		int fd = sock_connect();

		if (fd >= 0)
			return fd;
		pid_t pid = fork();

		if (pid == 0) {
			setsid();
			int dn = open("/dev/null", O_RDWR);

			if (dn >= 0) {
				dup2(dn, 0);
				dup2(dn, 1);
				dup2(dn, 2);
			}
			execl("/proc/self/exe", "nova-fingerprint", "daemon", (char *)NULL);
			_exit(127);
		}
		if (pid < 0)
			return -1;
		/* Socket xuất hiện ngay sau bind; chờ tới khi connect được. */
		for (int t = 0; t < 60; t++) {
			usleep(100000);
			fd = sock_connect();
			if (fd >= 0)
				return fd;
		}
	}
	return -1;
}

static void print_line(const char *line, void *ud)
{
	(void)ud;
	puts(line);
}

static void progress_line(const char *line, void *ud)
{
	const char *path = ud;

	if (!path || strncmp(line, "STEP ", 5))
		return;
	FILE *f = fopen(path, "w");

	if (!f)
		return;
	fputs(line + 5, f);
	fputc('\n', f);
	fclose(f);
}

static void usage(void)
{
	fprintf(stderr, "usage: nova-fingerprint [ms | daemon | test [sec] | info]\n"
			"       nova-fingerprint status | enroll [--progress FILE]\n"
			"         | verify [--timeout ms] | list | remove <id|all>\n");
}

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "daemon";
	int ms = getenv("FPTOUCH_MS") ? atoi(getenv("FPTOUCH_MS")) : 30;

	if (argc > 1 && atoi(argv[1]) > 0) {
		ms = atoi(argv[1]);
		mode = "daemon";
	}
	if (ms < 10)
		ms = 10;
	const char *logp = getenv("FPTOUCH_LOG");

	fp_log_open(logp ? logp : "/tmp/fptouch.log");
	/* CLI: daemon có thể restart giữa chừng — EPIPE tốt hơn là chết lặng. */
	signal(SIGPIPE, SIG_IGN);
	if (!strcmp(mode, "daemon"))
		return mode_daemon(ms);
	if (!strcmp(mode, "info") || !strcmp(mode, "test")) {
		if (!standalone_allowed()) {
			fprintf(stderr, "nova-fingerprint: daemon is running, stop it first\n");
			return 2;
		}
		if (!strcmp(mode, "info"))
			return mode_info();
		return mode_test(argc > 2 ? atoi(argv[2]) : 10);
	}

	/* Lệnh CLI — luôn đi qua daemon để một tiến trình sở hữu cảm biến. */
	if (!strcmp(mode, "status") || !strcmp(mode, "enroll") || !strcmp(mode, "verify") ||
	    !strcmp(mode, "list") || !strcmp(mode, "remove")) {
		const char *progress = NULL;
		int timeout = 0;
		const char *idarg = NULL;
		char cmd[96];

		for (int i = 2; i < argc; i++) {
			if (!strcmp(argv[i], "--progress") && i + 1 < argc)
				progress = argv[++i];
			else if (!strcmp(argv[i], "--timeout") && i + 1 < argc)
				timeout = atoi(argv[++i]);
			else
				idarg = argv[i];
		}
		int fd = connect_or_start();

		if (fd < 0) {
			if (!strcmp(mode, "status"))
				puts("UNAVAILABLE reason=no_daemon");
			return 2;
		}
		int rc;
		char last[256];

		if (!strcmp(mode, "status")) {
			rc = sock_talk(fd, "STATUS\n", NULL, NULL, last, sizeof last);
			close(fd);
			if (rc == 0)
				printf("READY %s\n", last + 3);
			else
				puts("UNAVAILABLE reason=tee");
			return rc == 0 ? 0 : 2;
		}
		if (!strcmp(mode, "enroll"))
			snprintf(cmd, sizeof cmd, "ENROLL\n");
		else if (!strcmp(mode, "verify"))
			snprintf(cmd, sizeof cmd, "VERIFY %d\n", timeout);
		else if (!strcmp(mode, "list"))
			snprintf(cmd, sizeof cmd, "LIST\n");
		else
			snprintf(cmd, sizeof cmd, "REMOVE %s\n", idarg ? idarg : "");
		rc = sock_talk(fd, cmd, !strcmp(mode, "enroll") ? progress_line : print_line, (void *)progress,
			       NULL, 0);
		close(fd);
		if (rc == 0)
			return 0;
		if (rc == -1 || rc >= 4)
			return 2; /* mất daemon / lỗi TA */
		if (!strcmp(mode, "verify")) {
			/* 2 = hết giờ chờ ngón tay, 3 = huỷ — không phải "không khớp". */
			if (rc == 2 || rc == 3)
				return 3;
			return 1;
		}
		return 1;
	}
	usage();
	return 2;
}
