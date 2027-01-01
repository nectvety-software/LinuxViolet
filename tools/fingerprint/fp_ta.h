/* fp_ta.h — client QSEECOM/ION tự thân cho trustlet "fpctzapp" (FPC1020).
 *
 * Toàn bộ số hiệu lệnh dưới đây được đọc từ bảng hằng .rodata của HAL stock
 * fingerprint.fpc.default.so (vaddr 0x1f140..) và cách gọi trong các hàm
 * fpc_tee_* — xem docs/fingerprint.md. */
#ifndef NOVA_FP_TA_H
#define NOVA_FP_TA_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define TA_PATH_DEFAULT "/lib/firmware/image"
#define TA_NAME "fpctzapp"
#define FPC_ERROR_IO -6
#define FPC_ERROR_TIMEOUT -13

/* group 10 — cảm biến */
#define TA_GROUP_SENSOR 10
#define TA_SENSOR_INIT 0
#define TA_SENSOR_IRQ_STATUS 1 /* xác nhận sau ngắt; 1 = không có ngón tay */
#define TA_SENSOR_WAIT_UP 2
#define TA_SENSOR_WAIT_DOWN 3
#define TA_SENSOR_CAPTURE 4 /* chụp ảnh; status ở payload+16, ảnh nằm trong TA */
#define TA_SENSOR_INIT2 5

/* group 3 — auth: challenge/token kiểu GateKeeper */
#define TA_GROUP_AUTH 3
#define TA_AUTH_SET_CHALLENGE 1 /* payload+8 = operation id (u64) */
#define TA_AUTH_GET_ENROL_CHALLENGE 2
#define TA_AUTH_AUTHORIZE_ENROL 3 /* [8] = độ dài token, token ở [12] */
#define TA_AUTH_GET_RESULT 4
#define TA_AUTH_SET_TOKEN_VALIDATION 6 /* byte [8]: 0 = không kiểm token */

/* group 4 — database template: TA trả/nhận blob, host lưu file */
#define TA_GROUP_DB 4
#define TA_DB_CLOSE 6 /* sau khi nạp: đóng; trước khi xuất: trả kích thước ở [8] */
#define TA_DB_OPEN 14 /* [12] = 1 nạp / 0 xuất, [16] = kích thước */
#define TA_DB_CHUNK 16 /* [8] = độ dài, dữ liệu ở [12] */
#define DB_CHUNK_MAX 0xffff0u

/* group 11 — template/sinh trắc */
#define TA_GROUP_BIO 11
#define TA_BIO_INIT 0
#define TA_BIO_BEGIN_ENROL 1
#define TA_BIO_ENROL 2 /* trả remaining ở [8]; status 6..10 = còn phải chạm */
#define TA_BIO_END_ENROL 3 /* trả finger id ở [8] */
#define TA_BIO_IDENTIFY 4 /* 0 = khớp (id ở [8]), 4 = không khớp */
#define TA_BIO_UPDATE_TEMPLATE 5
#define TA_BIO_LOAD_EMPTY_DB 7
#define TA_BIO_GET_FINGER_IDS 8 /* [8] = sức chứa; trả count ở [8], id u32 ở [12] */
#define TA_BIO_DELETE_TEMPLATE 9 /* [8] = finger id */
#define TA_BIO_SET_GID 10 /* [8] = gid */
#define TA_BIO_GET_DB_ID 11

#define TA_GROUP_BUILD 12
#define TA_BUILD_INFO 1
#define TA_GROUP_INFO 6
#define TA_INFO_SENSOR 2

#define PAYLOAD_LEN 0x1490 /* ION buffer payload, như HAL stock */
#define FP_MAX_IDS 20

struct ion_buf {
	int fd;
	uint8_t *ptr;
	size_t len;
};

struct fp_ta {
	int qfd;
	int ion;
	struct ion_buf sb, pay;
	uint32_t app_id;
	uint32_t qseos_version;
};

/* Log chung (mở bằng fp_log_open; mặc định ghi stderr). */
void fp_log_open(const char *path);
void fp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *fp_st_name(int st);
/* Mã FPC: container ở bit 20..25, loại ở bit 26..30 (âm = lỗi). */
int fp_error_container(int st);

int fp_ta_open(struct fp_ta *ta);
void fp_ta_close(struct fp_ta *ta);

/* Lệnh (group, cmd); `arg` ghi ở offset 8 và `data` ở offset 12 của payload
 * (NULL = không có). Tự thử lại khi TA bận; trả status của TA. Sau lệnh, phản
 * hồi của TA nằm trong payload — đọc bằng fp_resp_*. */
int fp_cmd(struct fp_ta *ta, uint32_t group, uint32_t cmd);
int fp_cmd_arg(struct fp_ta *ta, uint32_t group, uint32_t cmd, const void *arg, size_t len);
int fp_cmd_data(struct fp_ta *ta, uint32_t group, uint32_t cmd, const void *arg, size_t alen,
		const void *data, size_t dlen);
int fp_cmd_u32(struct fp_ta *ta, uint32_t group, uint32_t cmd, uint32_t v);
int fp_cmd_u64(struct fp_ta *ta, uint32_t group, uint32_t cmd, uint64_t v);
uint32_t fp_resp_u32(const struct fp_ta *ta, size_t off);
uint64_t fp_resp_u64(const struct fp_ta *ta, size_t off);
const uint8_t *fp_resp_ptr(const struct fp_ta *ta, size_t off);

/* Nạp DB template từ file (thiếu file → lệnh LOAD_EMPTY_DB) và xuất DB ra file
 * (ghi tạm + rename). Trả status TA (< 0 = lỗi). */
int fp_db_load(struct fp_ta *ta, const char *path);
int fp_db_store(struct fp_ta *ta, const char *path);

void fp_show_info(struct fp_ta *ta);

#endif
