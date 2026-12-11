/* camctl - native NovaLinux camera control (no Android, no HAL).
 *
 * Talks directly to the Qualcomm CAM_REQ_MGR / CAM_SENSOR kernel ABI:
 *   nodes            list /dev/video* and /dev/v4l-subdev* with driver names
 *   session          create + destroy a CAM_REQ_MGR session
 *   caps             CAM_QUERY_CAP on every sensor subdev
 *   mem              allocate + mmap a CAM_MEM command buffer
 *   probe <slot>     power up + identify the sensor in <slot>
 *
 * UAPI mirrored from include/uapi/media/{cam_defs,cam_req_mgr,cam_sensor}.h
 * and cam_sensor_cmn_header.h of the sm6150 4.14 kernel.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include "imx586_regs.h"

/* ------------------------------------------------------------------ uapi */

struct cam_control {
	uint32_t op_code;
	uint32_t size;
	uint32_t handle_type;
	uint32_t reserved;
	uint64_t handle;
};

#define CAM_COMMON_OPCODE_BASE      0x100
#define CAM_QUERY_CAP               (CAM_COMMON_OPCODE_BASE + 0x1)
#define CAM_COMMON_OPCODE_MAX       (CAM_COMMON_OPCODE_BASE + 0x9)
#define CAM_REQ_MGR_CREATE_SESSION  (CAM_COMMON_OPCODE_MAX + 2)
#define CAM_REQ_MGR_DESTROY_SESSION (CAM_COMMON_OPCODE_MAX + 3)
#define CAM_REQ_MGR_ALLOC_BUF       (CAM_COMMON_OPCODE_MAX + 9)
#define CAM_REQ_MGR_RELEASE_BUF     (CAM_COMMON_OPCODE_MAX + 11)

#define CAM_SENSOR_PROBE_CMD        (CAM_COMMON_OPCODE_MAX + 1)

#define CAM_HANDLE_USER_POINTER     1
#define CAM_HANDLE_MEM_HANDLE       2

#define CAM_MEM_FLAG_KMD_ACCESS     (1 << 3)
#define CAM_MEM_FLAG_UMD_ACCESS     (1 << 4)
#define CAM_MEM_FLAG_CMD_BUF_TYPE   (1 << 6)
#define CAM_MEM_MMU_MAX_HANDLE      16

struct cam_mem_alloc_out_params {
	uint32_t buf_handle;
	int32_t fd;
	uint64_t vaddr;
};

struct cam_mem_mgr_alloc_cmd {
	uint64_t len;
	uint64_t align;
	int32_t mmu_hdls[CAM_MEM_MMU_MAX_HANDLE];
	uint32_t num_hdl;
	uint32_t flags;
	struct cam_mem_alloc_out_params out;
};

struct cam_mem_mgr_release_cmd {
	int32_t buf_handle;
	uint32_t reserved;
};

struct cam_req_mgr_session_info {
	int32_t session_hdl;
	int32_t reserved;
};

struct cam_query_cap_cmd {
	uint32_t size;
	uint32_t handle_type;
	uint64_t caps_handle;
};

struct cam_sensor_query_cap {
	uint32_t slot_info;
	uint32_t secure_camera;
	uint32_t pos_pitch;
	uint32_t pos_roll;
	uint32_t pos_yaw;
	uint32_t actuator_slot_id;
	uint32_t eeprom_slot_id;
	uint32_t ois_slot_id;
	uint32_t flash_slot_id;
	uint32_t csiphy_slot_id;
	uint32_t ir_led_slot_id;
} __attribute__((packed));

struct cam_packet_header {
	uint32_t op_code;
	uint32_t size;
	uint64_t request_id;
	uint32_t flags;
	uint32_t padding;
};

struct cam_cmd_buf_desc {
	int32_t mem_handle;
	uint32_t offset;
	uint32_t size;
	uint32_t length;
	uint32_t type;
	uint32_t meta_data;
};

struct cam_packet {
	struct cam_packet_header header;
	uint32_t cmd_buf_offset;
	uint32_t num_cmd_buf;
	uint32_t io_configs_offset;
	uint32_t num_io_configs;
	uint32_t patch_offset;
	uint32_t num_patches;
	uint32_t kmd_cmd_buf_index;
	uint32_t kmd_cmd_buf_offset;
	uint64_t payload[1];
};

struct cam_cmd_i2c_info {
	uint16_t slave_addr;
	uint8_t i2c_freq_mode;
	uint8_t cmd_type;
} __attribute__((packed));

struct cam_cmd_probe {
	uint8_t data_type;
	uint8_t addr_type;
	uint8_t op_code;
	uint8_t cmd_type;
	uint32_t reg_addr;
	uint32_t expected_data;
	uint32_t data_mask;
	uint16_t camera_id;
	uint16_t reserved;         /* pipeline delay */
	char sensorName[32];       /* CONFIG_MACH_XIAOMI_VIOLET */
} __attribute__((packed));

struct cam_power_settings {
	uint16_t power_seq_type;
	uint16_t reserved;
	uint32_t config_val_low;
	uint32_t config_val_high;
} __attribute__((packed));

struct cam_cmd_unconditional_wait {
	int16_t delay;
	uint8_t op_code;
	uint8_t cmd_type;
} __attribute__((packed));

struct i2c_rdwr_header {
	uint16_t count;
	uint8_t op_code;
	uint8_t cmd_type;
	uint8_t data_type;
	uint8_t addr_type;
	uint16_t reserved;
} __attribute__((packed));

struct i2c_random_wr_payload {
	uint32_t reg_addr;
	uint32_t reg_data;
} __attribute__((packed));

struct cam_cmd_i2c_random_wr {
	struct i2c_rdwr_header header;
	struct i2c_random_wr_payload payload[1];
} __attribute__((packed));

struct cam_sensor_acquire_dev {
	uint32_t session_handle;
	int32_t device_handle;
	uint32_t handle_type;
	uint32_t reserved;
	uint64_t info_handle;
	uint32_t operation_mode;
} __attribute__((packed));

struct cam_config_dev_cmd {
	int32_t session_handle;
	int32_t dev_handle;
	uint64_t offset;
	uint64_t packet_handle;
} __attribute__((packed));

struct cam_start_stop_dev_cmd {
	int32_t session_handle;
	int32_t dev_handle;
} __attribute__((packed));

struct cam_release_dev_cmd {
	int32_t session_handle;
	int32_t dev_handle;
} __attribute__((packed));

struct cam_csiphy_info {
	uint16_t lane_mask;
	uint16_t lane_assign;
	uint8_t csiphy_3phase;
	uint8_t combo_mode;
	uint8_t lane_cnt;
	uint8_t secure_mode;
	uint64_t settle_time;
	uint64_t data_rate;
} __attribute__((packed));

struct cam_csiphy_acquire_dev_info {
	uint32_t combo_mode;
	uint32_t reserved;
} __attribute__((packed));

struct cam_csiphy_query_cap {
	uint32_t slot_info;
	uint32_t version;
	uint32_t clk_lane;
	uint32_t reserved;
} __attribute__((packed));

/* cam_sensor_cmn_header.h enums */
#define CAMERA_SENSOR_CMD_TYPE_PWR_UP    2
#define CAMERA_SENSOR_CMD_TYPE_PWR_DOWN  3
#define CAMERA_SENSOR_CMD_TYPE_WAIT      9
#define CAMERA_SENSOR_WAIT_OP_SW_UCND    3

#define SENSOR_MCLK         0
#define SENSOR_VANA         1
#define SENSOR_VDIG         2
#define SENSOR_VIO          3
#define SENSOR_VAF          4
#define SENSOR_RESET        8
#define SENSOR_STANDBY      9
#define SENSOR_CUSTOM_GPIO1 10
#define SENSOR_CUSTOM_GPIO2 11

/* cam_defs.h device opcodes */
#define CAM_ACQUIRE_DEV      (CAM_COMMON_OPCODE_BASE + 0x2)
#define CAM_START_DEV        (CAM_COMMON_OPCODE_BASE + 0x3)
#define CAM_STOP_DEV         (CAM_COMMON_OPCODE_BASE + 0x4)
#define CAM_CONFIG_DEV       (CAM_COMMON_OPCODE_BASE + 0x5)
#define CAM_RELEASE_DEV      (CAM_COMMON_OPCODE_BASE + 0x6)

/* cam_sensor_cmn_header.h packet opcodes */
#define CAM_SENSOR_PKT_STREAMON        0
#define CAM_SENSOR_PKT_INITIAL_CONFIG  2
#define CAM_SENSOR_PKT_CONFIG          4

#define CAMERA_SENSOR_CMD_TYPE_I2C_INFO     4
#define CAMERA_SENSOR_CMD_TYPE_I2C_RNDM_WR  5
#define CAMERA_SENSOR_I2C_OP_RNDM_WR        1

#define VIDEO_NODE "/dev/video0"

#define VIDIOC_CAM_CONTROL \
	_IOWR('V', BASE_VIDIOC_PRIVATE, struct cam_control)

static int cam_ioctl_fd(int fd, uint32_t op, void *payload, uint32_t size,
			uint32_t handle_type)
{
	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = op;
	c.size = size;
	c.handle_type = handle_type;
	c.handle = (uint64_t)(uintptr_t)payload;
	return ioctl(fd, VIDIOC_CAM_CONTROL, &c);
}

static int cam_ioctl(int fd, uint32_t op, void *payload, uint32_t size)
{
	return cam_ioctl_fd(fd, op, payload, size, CAM_HANDLE_USER_POINTER);
}

/* ---------------- sysfs node map ---------------- */

struct node {
	char name[64];      /* v4l-subdev9, video0 ... */
	char driver[64];    /* sysfs name: cam-sensor-driver ... */
	int dev_major, dev_minor;
};

static int scan_nodes(struct node *out, int max)
{
	int n = 0;
	for (int i = 0; i < 512 && n < max; i++) {
		char base[128], path[192];
		const char *kind = NULL;
		if (access((snprintf(base, sizeof(base),
				     "/sys/class/video4linux/v4l-subdev%d", i),
			    base), F_OK) == 0)
			kind = "v4l-subdev";
		else if (access((snprintf(base, sizeof(base),
					  "/sys/class/video4linux/video%d", i),
				 base), F_OK) == 0)
			kind = "video";
		if (!kind)
			continue;
		snprintf(path, sizeof(path), "%s/name", base);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(out[n].driver, sizeof(out[n].driver), f))
			out[n].driver[0] = 0;
		fclose(f);
		out[n].driver[strcspn(out[n].driver, "\r\n")] = 0;
		snprintf(out[n].name, sizeof(out[n].name), "%s%d", kind, i);
		out[n].dev_major = out[n].dev_minor = -1;
		snprintf(path, sizeof(path), "%s/dev", base);
		f = fopen(path, "r");
		if (f) {
			int ma, mi;
			if (fscanf(f, "%d:%d", &ma, &mi) == 2) {
				out[n].dev_major = ma;
				out[n].dev_minor = mi;
			}
			fclose(f);
		}
		n++;
	}
	return n;
}

static int cmd_nodes(void)
{
	struct node nd[512];
	int n = scan_nodes(nd, 512);
	printf("%-14s %-20s %s\n", "device", "driver", "dev");
	for (int i = 0; i < n; i++)
		printf("%-14s %-20s %d:%d\n", nd[i].name, nd[i].driver,
		       nd[i].dev_major, nd[i].dev_minor);
	return 0;
}

static int cmd_session(void)
{
	int fd = open(VIDEO_NODE, O_RDWR);
	if (fd < 0) {
		perror(VIDEO_NODE);
		return 1;
	}
	struct cam_req_mgr_session_info s;
	memset(&s, 0, sizeof(s));
	s.session_hdl = -1;
	if (cam_ioctl(fd, CAM_REQ_MGR_CREATE_SESSION, &s, sizeof(s)) < 0) {
		printf("CREATE_SESSION failed: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	printf("session created: 0x%x (%d)\n", s.session_hdl, s.session_hdl);
	if (cam_ioctl(fd, CAM_REQ_MGR_DESTROY_SESSION, &s, sizeof(s)) < 0)
		printf("DESTROY_SESSION failed: %s\n", strerror(errno));
	else
		printf("session destroyed: 0x%x\n", s.session_hdl);
	close(fd);
	return 0;
}

static int query_caps(const char *dev, struct cam_sensor_query_cap *cap)
{
	int fd = open(dev, O_RDWR);
	if (fd < 0)
		return -errno;
	memset(cap, 0, sizeof(*cap));
	/* The kernel copies the cap struct straight into cam_control.handle. */
	int rc = cam_ioctl(fd, CAM_QUERY_CAP, cap, sizeof(*cap));
	close(fd);
	return rc;
}

static int cmd_caps(void)
{
	struct node nd[512];
	int n = scan_nodes(nd, 512);
	int found = 0;
	for (int i = 0; i < n; i++) {
		if (strcmp(nd[i].driver, "cam-sensor-driver"))
			continue;
		char path[64];
		snprintf(path, sizeof(path), "/dev/%s", nd[i].name);
		struct cam_sensor_query_cap cap;
		if (query_caps(path, &cap) < 0) {
			printf("%-14s QUERY_CAP failed\n", nd[i].name);
			continue;
		}
		printf("%-14s slot=%u csiphy=%u act=%u eeprom=%u flash=%u "
		       "ois=%u pitch=%u roll=%u yaw=%u\n",
		       nd[i].name, cap.slot_info, cap.csiphy_slot_id,
		       cap.actuator_slot_id, cap.eeprom_slot_id,
		       cap.flash_slot_id, cap.ois_slot_id, cap.pos_pitch,
		       cap.pos_roll, cap.pos_yaw);
		found++;
	}
	if (!found)
		printf("no cam-sensor-driver nodes found\n");
	return found ? 0 : 1;
}

static int find_sensor_dev(unsigned slot, char *dev, size_t devlen)
{
	struct node nd[512];
	int n = scan_nodes(nd, 512);
	for (int i = 0; i < n; i++) {
		if (strcmp(nd[i].driver, "cam-sensor-driver"))
			continue;
		char path[64];
		snprintf(path, sizeof(path), "/dev/%s", nd[i].name);
		struct cam_sensor_query_cap cap;
		if (query_caps(path, &cap) < 0)
			continue;
		if (cap.slot_info == slot) {
			snprintf(dev, devlen, "%s", path);
			return 0;
		}
	}
	return -1;
}

static int query_csiphy_caps(const char *dev, struct cam_csiphy_query_cap *cap)
{
	int fd = open(dev, O_RDWR);
	if (fd < 0)
		return -errno;
	memset(cap, 0, sizeof(*cap));
	int rc = cam_ioctl(fd, CAM_QUERY_CAP, cap, sizeof(*cap));
	close(fd);
	return rc;
}

static int find_csiphy_dev(unsigned slot, char *dev, size_t devlen)
{
	struct node nd[512];
	int n = scan_nodes(nd, 512);
	for (int i = 0; i < n; i++) {
		if (strcmp(nd[i].driver, "cam-csiphy-driver"))
			continue;
		char path[64];
		snprintf(path, sizeof(path), "/dev/%s", nd[i].name);
		struct cam_csiphy_query_cap cap;
		if (query_csiphy_caps(path, &cap) < 0)
			continue;
		if (cap.slot_info == slot) {
			snprintf(dev, devlen, "%s", path);
			return 0;
		}
	}
	return -1;
}

/* ---------------- memory manager ---------------- */

struct membuf {
	int ctl_fd;        /* /dev/video0 used for mem mgr ioctls */
	int owns_ctl;      /* 1 if cam_free should close ctl_fd */
	int fd;
	int32_t handle;
	void *addr;
	size_t len;
};

static int cam_alloc_ctl(int ctl_fd, struct membuf *m, size_t len)
{
	memset(m, 0, sizeof(*m));
	m->fd = -1;
	m->ctl_fd = ctl_fd;
	m->owns_ctl = 0;

	struct cam_mem_mgr_alloc_cmd a;
	memset(&a, 0, sizeof(a));
	a.len = len;
	a.align = 0x1000;
	a.num_hdl = 0;
	a.flags = CAM_MEM_FLAG_CMD_BUF_TYPE | CAM_MEM_FLAG_KMD_ACCESS |
		  CAM_MEM_FLAG_UMD_ACCESS;
	int rc = cam_ioctl(ctl_fd, CAM_REQ_MGR_ALLOC_BUF, &a, sizeof(a));
	if (rc < 0)
		return -errno;
	m->fd = a.out.fd;
	m->handle = a.out.buf_handle;
	m->len = len;
	m->addr = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, m->fd, 0);
	if (m->addr == MAP_FAILED) {
		m->addr = NULL;
		return -errno;
	}
	return 0;
}

static int cam_alloc(struct membuf *m, size_t len)
{
	int fd = open(VIDEO_NODE, O_RDWR);
	if (fd < 0)
		return -errno;
	int rc = cam_alloc_ctl(fd, m, len);
	if (rc < 0) {
		close(fd);
		m->ctl_fd = -1;
		m->owns_ctl = 0;
		return rc;
	}
	m->ctl_fd = fd;
	m->owns_ctl = 1;
	return 0;
}

static void cam_free(struct membuf *m)
{
	if (m->addr)
		munmap(m->addr, m->len);
	if (m->fd >= 0) {
		if (m->ctl_fd >= 0) {
			struct cam_mem_mgr_release_cmd r;
			r.buf_handle = m->handle;
			r.reserved = 0;
			cam_ioctl(m->ctl_fd, CAM_REQ_MGR_RELEASE_BUF, &r,
				  sizeof(r));
		}
		close(m->fd);
	}
	if (m->ctl_fd >= 0 && m->owns_ctl)
		close(m->ctl_fd);
	m->ctl_fd = m->fd = -1;
	m->owns_ctl = 0;
}

static int cmd_mem(void)
{
	struct membuf m;
	memset(&m, 0, sizeof(m));
	m.fd = -1;
	m.ctl_fd = -1;
	int rc = cam_alloc(&m, 0x1000);
	if (rc < 0) {
		printf("alloc failed: %s\n", strerror(-rc));
		return 1;
	}
	printf("alloc ok: handle=0x%x fd=%d addr=%p len=0x%zx\n", m.handle,
	       m.fd, m.addr, m.len);
	memset(m.addr, 0x5a, 64);
	unsigned char *p = m.addr;
	printf("mmap readback: %02x %02x %02x %02x\n", p[0], p[1], p[2],
	       p[3]);
	cam_free(&m);
	printf("released\n");
	return 0;
}

/* ---------------- sensor bring-up ---------------- */

static int cam_session_open(int *fd_out, int32_t *sess_out)
{
	int fd = open(VIDEO_NODE, O_RDWR);
	if (fd < 0) {
		perror(VIDEO_NODE);
		return -1;
	}
	struct cam_req_mgr_session_info s;
	memset(&s, 0, sizeof(s));
	s.session_hdl = -1;
	if (cam_ioctl(fd, CAM_REQ_MGR_CREATE_SESSION, &s, sizeof(s)) < 0) {
		printf("CREATE_SESSION failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	*fd_out = fd;
	*sess_out = s.session_hdl;
	return 0;
}

static int cam_acquire_dev(int fd, int32_t sess, int32_t *dev_out)
{
	struct cam_sensor_acquire_dev a;
	memset(&a, 0, sizeof(a));
	a.session_handle = (uint32_t)sess;
	a.device_handle = -1;
	if (cam_ioctl(fd, CAM_ACQUIRE_DEV, &a, sizeof(a)) < 0) {
		printf("ACQUIRE_DEV failed: %s\n", strerror(errno));
		return -1;
	}
	if (a.device_handle <= 0) {
		printf("ACQUIRE_DEV returned bad handle %d\n",
		       a.device_handle);
		return -1;
	}
	*dev_out = a.device_handle;
	return 0;
}

static int cam_send_cfg(int fd, int32_t sess, int32_t dev, struct membuf *m,
			uint32_t opcode, uint32_t cmd_off, uint32_t cmd_len)
{
	uint8_t *base = m->addr;

	/* Packet lives at offset 0, the command buffer sits at cmd_off. */
	memset(base, 0, 0x400);
	struct cam_packet *pkt = (struct cam_packet *)base;
	uint32_t payload_off =
		(uint32_t)((uint8_t *)&pkt->payload - (uint8_t *)pkt);
	pkt->header.op_code = opcode;
	pkt->header.size = 0x400;
	pkt->header.request_id = 0;
	pkt->cmd_buf_offset = 0x100 - payload_off;
	pkt->num_cmd_buf = 1;
	pkt->kmd_cmd_buf_index = 0;
	pkt->kmd_cmd_buf_offset = 0;

	struct cam_cmd_buf_desc *desc =
		(struct cam_cmd_buf_desc *)((uint8_t *)&pkt->payload +
					    pkt->cmd_buf_offset);
	desc->mem_handle = m->handle;
	desc->offset = cmd_off;
	desc->size = cmd_len;
	desc->length = cmd_len;
	desc->type = 0;
	desc->meta_data = 0;

	struct cam_config_dev_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.session_handle = sess;
	cmd.dev_handle = dev;
	cmd.offset = 0;
	cmd.packet_handle = m->handle;

	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = CAM_CONFIG_DEV;
	c.size = sizeof(cmd);
	c.handle_type = CAM_HANDLE_USER_POINTER;
	c.handle = (uint64_t)(uintptr_t)&cmd;
	return ioctl(fd, VIDIOC_CAM_CONTROL, &c);
}

static int cam_startstop(int fd, int32_t sess, int32_t dev, uint32_t op)
{
	struct cam_start_stop_dev_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.session_handle = sess;
	cmd.dev_handle = dev;

	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = op;
	c.size = sizeof(cmd);
	c.handle_type = CAM_HANDLE_USER_POINTER;
	c.handle = (uint64_t)(uintptr_t)&cmd;
	return ioctl(fd, VIDIOC_CAM_CONTROL, &c);
}

static int cam_release_dev(int fd, int32_t sess, int32_t dev)
{
	struct cam_release_dev_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.session_handle = sess;
	cmd.dev_handle = dev;

	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = CAM_RELEASE_DEV;
	c.size = sizeof(cmd);
	c.handle_type = CAM_HANDLE_USER_POINTER;
	c.handle = (uint64_t)(uintptr_t)&cmd;
	return ioctl(fd, VIDIOC_CAM_CONTROL, &c);
}

static int csiphy_start(int req_fd, int32_t sess, unsigned csiphy_slot,
			int *fd_out, int32_t *dev_out)
{
	char cdev[64];
	if (find_csiphy_dev(csiphy_slot, cdev, sizeof(cdev)) < 0) {
		printf("no csiphy subdev for slot %u\n", csiphy_slot);
		return -1;
	}
	printf("csiphy %u -> %s\n", csiphy_slot, cdev);

	int fd = open(cdev, O_RDWR);
	if (fd < 0) {
		printf("open %s failed: %s\n", cdev, strerror(errno));
		return -1;
	}

	struct cam_csiphy_acquire_dev_info ai;
	memset(&ai, 0, sizeof(ai));
	struct cam_sensor_acquire_dev a;
	memset(&a, 0, sizeof(a));
	a.session_handle = (uint32_t)sess;
	a.device_handle = -1;
	a.info_handle = (uint64_t)(uintptr_t)&ai;
	if (cam_ioctl(fd, CAM_ACQUIRE_DEV, &a, sizeof(a)) < 0) {
		printf("csiphy ACQUIRE_DEV failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	int32_t dev = a.device_handle;
	printf("csiphy dev_handle 0x%x\n", dev);

	struct membuf m;
	if (cam_alloc_ctl(req_fd, &m, 0x2000) < 0) {
		printf("csiphy cam_alloc failed\n");
		goto err_rel;
	}
	uint8_t *base = m.addr;
	memset(base, 0, 0x400);
	struct cam_packet *pkt = (struct cam_packet *)base;
	uint32_t payload_off =
		(uint32_t)((uint8_t *)&pkt->payload - (uint8_t *)pkt);
	pkt->header.op_code = 0;
	pkt->header.size = 0x400;
	pkt->cmd_buf_offset = 0x100 - payload_off;
	pkt->num_cmd_buf = 1;
	pkt->kmd_cmd_buf_index = 0;

	const uint32_t CMD_OFF = 0x800;
	struct cam_cmd_buf_desc *desc =
		(struct cam_cmd_buf_desc *)((uint8_t *)&pkt->payload +
					    pkt->cmd_buf_offset);
	desc->mem_handle = m.handle;
	desc->offset = CMD_OFF;
	desc->size = sizeof(struct cam_csiphy_info);
	desc->length = sizeof(struct cam_csiphy_info);

	struct cam_csiphy_info *ci = (void *)(base + CMD_OFF);
	ci->lane_mask = 0x1F;       /* clock + 4 data lanes */
	ci->lane_assign = 0x4321;
	ci->csiphy_3phase = 0;
	ci->combo_mode = 0;
	ci->lane_cnt = 4;
	ci->secure_mode = 0;
	ci->settle_time = 0;
	ci->data_rate = 1120000000ULL;

	struct cam_config_dev_cmd cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.session_handle = sess;
	cfg.dev_handle = dev;
	cfg.offset = 0;
	cfg.packet_handle = m.handle;

	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = CAM_CONFIG_DEV;
	c.size = sizeof(cfg);
	c.handle_type = CAM_HANDLE_USER_POINTER;
	c.handle = (uint64_t)(uintptr_t)&cfg;
	int rc = ioctl(fd, VIDIOC_CAM_CONTROL, &c);
	cam_free(&m);
	if (rc < 0) {
		printf("csiphy CONFIG_DEV failed: %s\n", strerror(errno));
		goto err_rel;
	}

	if (cam_startstop(fd, sess, dev, CAM_START_DEV) < 0) {
		printf("csiphy START_DEV failed: %s\n", strerror(errno));
		goto err_rel;
	}
	printf("csiphy started (4 lanes, 1.12 Gbps/lane)\n");
	*fd_out = fd;
	*dev_out = dev;
	return 0;

err_rel:
	cam_release_dev(fd, sess, dev);
	close(fd);
	return -1;
}

static void csiphy_stop(int fd, int32_t sess, int32_t dev)
{
	if (cam_startstop(fd, sess, dev, CAM_STOP_DEV) < 0)
		printf("csiphy STOP_DEV failed: %s\n", strerror(errno));
	cam_release_dev(fd, sess, dev);
	close(fd);
}

/* i2c_info + one random-write block.  addr_type=WORD, data_type=BYTE. */
static uint32_t build_reg_cmd(uint8_t *b, uint32_t slave,
			      const struct imx586_reg *regs, unsigned n)
{
	struct cam_cmd_i2c_info *ii = (struct cam_cmd_i2c_info *)b;
	ii->slave_addr = (uint16_t)slave;
	ii->i2c_freq_mode = 1;
	ii->cmd_type = CAMERA_SENSOR_CMD_TYPE_I2C_INFO;

	uint8_t *p = b + sizeof(*ii);
	struct i2c_rdwr_header *h = (struct i2c_rdwr_header *)p;
	h->count = (uint16_t)n;
	h->op_code = CAMERA_SENSOR_I2C_OP_RNDM_WR;
	h->cmd_type = CAMERA_SENSOR_CMD_TYPE_I2C_RNDM_WR;
	h->data_type = 1;   /* BYTE */
	h->addr_type = 2;   /* WORD */
	h->reserved = 0;

	struct i2c_random_wr_payload *pl =
		(struct i2c_random_wr_payload *)(p + sizeof(*h));
	for (unsigned i = 0; i < n; i++) {
		pl[i].reg_addr = regs[i].reg;
		pl[i].reg_data = regs[i].val;
	}
	return (uint32_t)(sizeof(*ii) + sizeof(*h) +
			  n * sizeof(*pl));
}

static int sensor_probe_fd(int sfd, int mem_fd, unsigned slot,
			   const char *name, unsigned slave, unsigned id_reg,
			   unsigned id_val);

static int cmd_bringup(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: camctl bringup <slot> [name] [slave_hex]\n");
		return 2;
	}
	unsigned slot = strtoul(argv[2], NULL, 0);
	const char *name = argc > 3 ? argv[3] : "imx586";
	unsigned slave = argc > 4 ? strtoul(argv[4], NULL, 0) : 0x34;

	char dev[64];
	if (find_sensor_dev(slot, dev, sizeof(dev)) < 0) {
		printf("no sensor subdev for slot %u (run 'camctl caps')\n",
		       slot);
		return 1;
	}
	printf("slot %u -> %s (%s, slave 0x%x)\n", slot, dev, name, slave);

	/* Read caps before opening/streaming the sensor: any subdev close
	 * calls cam_sensor_shutdown() and would reset a running sensor. */
	struct cam_sensor_query_cap cap;
	unsigned csiphy_slot = 0;
	int have_cap = query_caps(dev, &cap) == 0;
	if (have_cap)
		csiphy_slot = cap.csiphy_slot_id;

	int req_fd;
	int32_t sess;
	if (cam_session_open(&req_fd, &sess) < 0)
		return 1;
	printf("session 0x%x\n", sess);

	int sfd = open(dev, O_RDWR);
	if (sfd < 0) {
		printf("open %s failed: %s\n", dev, strerror(errno));
		close(req_fd);
		return 1;
	}

	/* Probing leaves is_probe_succeed=1 while this fd stays open; it is
	 * cleared by cam_sensor_shutdown() when the fd closes. */
	if (sensor_probe_fd(sfd, req_fd, slot, name, slave, 0x0016, 0x0586) < 0) {
		close(sfd);
		close(req_fd);
		return 1;
	}
	printf("probe ok\n");

	int32_t dev_hdl;
	if (cam_acquire_dev(sfd, sess, &dev_hdl) < 0) {
		close(sfd);
		close(req_fd);
		return 1;
	}
	printf("acquired sensor dev_handle 0x%x\n", dev_hdl);

	struct membuf m;
	memset(&m, 0, sizeof(m));
	m.fd = m.ctl_fd = -1;
	if (cam_alloc_ctl(req_fd, &m, 0x8000) < 0) {
		printf("cam_alloc failed\n");
		goto out_release;
	}

	/* 1. mode table as initial config, applied immediately */
	const uint32_t CMD_OFF = 0x2000;
	uint32_t len = build_reg_cmd((uint8_t *)m.addr + CMD_OFF, slave,
				     imx586_mode_4000x3000,
				     imx586_mode_4000x3000_count);
	printf("init table: %u regs, %u bytes\n",
	       imx586_mode_4000x3000_count, len);
	if (cam_send_cfg(sfd, sess, dev_hdl, &m,
			 CAM_SENSOR_PKT_INITIAL_CONFIG, CMD_OFF, len) < 0) {
		printf("INITIAL_CONFIG failed: %s\n", strerror(errno));
		goto out_free;
	}

	/* 2. stream-on settings: 0x0100 = 1, applied at CAM_START_DEV */
	static const struct imx586_reg streamon[] = {
		{ IMX586_REG_MODE_SELECT, IMX586_MODE_STREAMING },
	};
	len = build_reg_cmd((uint8_t *)m.addr + CMD_OFF, slave, streamon, 1);
	if (cam_send_cfg(sfd, sess, dev_hdl, &m,
			 CAM_SENSOR_PKT_STREAMON, CMD_OFF, len) < 0) {
		printf("STREAMON cfg failed: %s\n", strerror(errno));
		goto out_free;
	}

	/* 3. start */
	if (cam_startstop(sfd, sess, dev_hdl, CAM_START_DEV) < 0) {
		printf("START_DEV failed: %s\n", strerror(errno));
		goto out_free;
	}
	printf("START_DEV ok - sensor streaming 4000x3000 10-bit\n");

	int cfd = -1;
	int32_t cdev_hdl = -1;
	if (have_cap) {
		if (csiphy_start(req_fd, sess, csiphy_slot, &cfd,
				 &cdev_hdl) < 0)
			printf("csiphy stage failed (sensor still streaming)\n");
	} else {
		printf("cannot read csiphy slot from caps\n");
	}

	sleep(2);

	if (cfd >= 0)
		csiphy_stop(cfd, sess, cdev_hdl);

	if (cam_startstop(sfd, sess, dev_hdl, CAM_STOP_DEV) < 0)
		printf("STOP_DEV failed: %s\n", strerror(errno));
	else
		printf("STOP_DEV ok\n");

out_free:
	cam_free(&m);
out_release:
	cam_release_dev(sfd, sess, dev_hdl);
	close(sfd);
	{
		struct cam_req_mgr_session_info s;
		memset(&s, 0, sizeof(s));
		s.session_hdl = sess;
		cam_ioctl(req_fd, CAM_REQ_MGR_DESTROY_SESSION, &s,
			  sizeof(s));
	}
	close(req_fd);
	return 0;
}

/* ---------------- probe ---------------- */

struct pwr_step {
	uint16_t type;
	uint32_t val;
	uint16_t delay_ms;
};

static size_t put_u8(uint8_t *b, size_t o, uint8_t v)
{
	b[o] = v;
	return o + 1;
}
static size_t put_u16(uint8_t *b, size_t o, uint16_t v)
{
	memcpy(b + o, &v, 2);
	return o + 2;
}
static size_t put_u32(uint8_t *b, size_t o, uint32_t v)
{
	memcpy(b + o, &v, 4);
	return o + 4;
}

static size_t put_power_block(uint8_t *b, size_t o, uint8_t cmd_type,
			      const struct pwr_step *s, size_t n)
{
	o = put_u16(b, o, (uint16_t)n);   /* count */
	o = put_u8(b, o, 0);              /* reserved */
	o = put_u8(b, o, cmd_type);
	for (size_t i = 0; i < n; i++) {
		o = put_u16(b, o, s[i].type);
		o = put_u16(b, o, 0);
		o = put_u32(b, o, s[i].val);
		o = put_u32(b, o, 0);
	}
	return o;
}

static size_t put_wait(uint8_t *b, size_t o, uint16_t delay_ms)
{
	o = put_u16(b, o, delay_ms);
	o = put_u8(b, o, CAMERA_SENSOR_WAIT_OP_SW_UCND);
	o = put_u8(b, o, CAMERA_SENSOR_CMD_TYPE_WAIT);
	return o;
}

static size_t build_power_buf(uint8_t *b, const struct pwr_step *s, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		o = put_power_block(b, o, CAMERA_SENSOR_CMD_TYPE_PWR_UP, &s[i], 1);
		if (s[i].delay_ms)
			o = put_wait(b, o, s[i].delay_ms);
	}
	return o;
}

static size_t build_down_buf(uint8_t *b, const struct pwr_step *s, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		o = put_power_block(b, o, CAMERA_SENSOR_CMD_TYPE_PWR_DOWN, &s[i], 1);
		if (s[i].delay_ms)
			o = put_wait(b, o, s[i].delay_ms);
	}
	return o;
}

/* Violet IMX586 (sensor@1): cam_vio=1.8V cam_vana=2.9V cam_vaf=2.8V,
 * 24 MHz MCLK, AVDD1.8/DVDD1.2 rail switches on CUSTOM_GPIO2/1. */
static const struct pwr_step imx586_up[] = {
	{ SENSOR_MCLK,         24000000, 1 },
	{ SENSOR_VANA,          2900000, 1 },
	{ SENSOR_VIO,           1800000, 0 },
	{ SENSOR_VAF,           2800000, 1 },
	{ SENSOR_CUSTOM_GPIO1,        1, 1 },
	{ SENSOR_CUSTOM_GPIO2,        1, 1 },
	{ SENSOR_RESET,               0, 1 },
	{ SENSOR_RESET,               1, 10 },
};

static const struct pwr_step imx586_down[] = {
	{ SENSOR_RESET,               0, 1 },
	{ SENSOR_CUSTOM_GPIO2,        0, 1 },
	{ SENSOR_CUSTOM_GPIO1,        0, 1 },
	{ SENSOR_VAF,                 0, 0 },
	{ SENSOR_VIO,                 0, 0 },
	{ SENSOR_VANA,                0, 0 },
	{ SENSOR_MCLK,                0, 0 },
};

/* Send CAM_SENSOR_PROBE_CMD on an already-open sensor fd.  Keeps the fd
 * semantics of the caller: is_probe_succeed is only cleared on fd close. */
static int sensor_probe_fd(int sfd, int mem_fd, unsigned slot,
			   const char *name, unsigned slave, unsigned id_reg,
			   unsigned id_val)
{
	struct membuf m;
	memset(&m, 0, sizeof(m));
	m.fd = m.ctl_fd = -1;
	int rc = cam_alloc_ctl(mem_fd, &m, 0x2000);
	if (rc < 0) {
		printf("cam_alloc failed: %s\n", strerror(-rc));
		return -1;
	}

	uint8_t *base = m.addr;
	memset(base, 0, m.len);

	const uint32_t DESC_OFF = 0x100;
	const uint32_t CMD0_OFF = 0x800;
	const uint32_t CMD1_OFF = 0x1000;

	struct cam_packet *pkt = (struct cam_packet *)base;
	pkt->header.op_code = CAM_SENSOR_PROBE_CMD;
	pkt->header.size = 0;
	pkt->header.request_id = 0;
	pkt->cmd_buf_offset = DESC_OFF - (uint32_t)((uint8_t *)&pkt->payload -
						    (uint8_t *)pkt);
	pkt->num_cmd_buf = 2;
	pkt->kmd_cmd_buf_index = 0;

	struct cam_cmd_buf_desc *desc =
		(struct cam_cmd_buf_desc *)((uint32_t *)&pkt->payload +
					    pkt->cmd_buf_offset / 4);

	struct cam_cmd_i2c_info *ii = (void *)(base + CMD0_OFF);
	ii->slave_addr = (uint16_t)slave;
	ii->i2c_freq_mode = 1;
	ii->cmd_type = CAMERA_SENSOR_CMD_TYPE_I2C_INFO;

	struct cam_cmd_probe *pr = (void *)(base + CMD0_OFF + sizeof(*ii));
	pr->data_type = 2;
	pr->addr_type = 2;
	pr->op_code = 0;
	pr->cmd_type = 1;
	pr->reg_addr = id_reg;
	pr->expected_data = id_val;
	pr->data_mask = 0xffffffff;
	pr->camera_id = (uint16_t)slot;
	pr->reserved = 0;
	snprintf(pr->sensorName, sizeof(pr->sensorName), "%s", name);

	uint32_t cmd0_len = sizeof(*ii) + sizeof(*pr);

	size_t c1 = 0;
	c1 += build_power_buf(base + CMD1_OFF + c1, imx586_up,
			      sizeof(imx586_up) / sizeof(imx586_up[0]));
	c1 += build_down_buf(base + CMD1_OFF + c1, imx586_down,
			     sizeof(imx586_down) / sizeof(imx586_down[0]));

	desc[0].mem_handle = m.handle;
	desc[0].offset = CMD0_OFF;
	desc[0].size = cmd0_len;
	desc[0].length = cmd0_len;
	desc[1].mem_handle = m.handle;
	desc[1].offset = CMD1_OFF;
	desc[1].size = (uint32_t)c1;
	desc[1].length = (uint32_t)c1;

	struct cam_control c;
	memset(&c, 0, sizeof(c));
	c.op_code = CAM_SENSOR_PROBE_CMD;
	c.size = 0;
	c.handle_type = CAM_HANDLE_MEM_HANDLE;
	c.handle = (uint64_t)m.handle;
	rc = ioctl(sfd, VIDIOC_CAM_CONTROL, &c);
	int err = errno;
	cam_free(&m);
	if (rc < 0) {
		printf("PROBE failed: %s\n", strerror(err));
		return -1;
	}
	return 0;
}

static int cmd_probe(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: camctl probe <slot> [name] "
			"[slave_hex] [id_reg_hex] [id_hex]\n");
		return 2;
	}
	unsigned slot = strtoul(argv[2], NULL, 0);
	const char *name = argc > 3 ? argv[3] : "imx586";
	unsigned slave = argc > 4 ? strtoul(argv[4], NULL, 0) : 0x34;
	unsigned id_reg = argc > 5 ? strtoul(argv[5], NULL, 0) : 0x0016;
	unsigned id_val = argc > 6 ? strtoul(argv[6], NULL, 0) : 0x0586;

	char dev[64];
	if (find_sensor_dev(slot, dev, sizeof(dev)) < 0) {
		printf("no sensor subdev for slot %u\n", slot);
		printf("hint: run 'camctl caps' to list slots\n");
		return 1;
	}
	printf("slot %u -> %s\n", slot, dev);

	struct membuf m;
	memset(&m, 0, sizeof(m));
	m.fd = -1;
	m.ctl_fd = -1;
	int rc = cam_alloc(&m, 0x2000);
	if (rc < 0) {
		printf("cam_alloc failed: %s\n", strerror(-rc));
		return 1;
	}
	printf("command buffer: handle=0x%x fd=%d addr=%p\n", m.handle, m.fd,
	       m.addr);

	uint8_t *base = m.addr;
	memset(base, 0, m.len);

	const uint32_t DESC_OFF = 0x100;
	const uint32_t CMD0_OFF = 0x800;
	const uint32_t CMD1_OFF = 0x1000;

	struct cam_packet *pkt = (struct cam_packet *)base;
	pkt->header.op_code = CAM_SENSOR_PROBE_CMD;
	pkt->header.size = 0;
	pkt->header.request_id = 0;
	pkt->cmd_buf_offset = DESC_OFF - (uint32_t)((uint8_t *)&pkt->payload -
						    (uint8_t *)pkt);
	pkt->num_cmd_buf = 2;
	pkt->io_configs_offset = 0;
	pkt->num_io_configs = 0;
	pkt->patch_offset = 0;
	pkt->num_patches = 0;
	pkt->kmd_cmd_buf_index = 0;
	pkt->kmd_cmd_buf_offset = 0;

	struct cam_cmd_buf_desc *desc =
		(struct cam_cmd_buf_desc *)((uint32_t *)&pkt->payload +
					    pkt->cmd_buf_offset / 4);

	/* cmd 0: i2c info + probe */
	struct cam_cmd_i2c_info *ii = (void *)(base + CMD0_OFF);
	ii->slave_addr = (uint16_t)slave;
	ii->i2c_freq_mode = 1;          /* I2C_FAST_MODE */
	ii->cmd_type = 4;               /* CAMERA_SENSOR_CMD_TYPE_I2C_INFO */

	struct cam_cmd_probe *pr = (void *)(base + CMD0_OFF + sizeof(*ii));
	pr->data_type = 2;              /* WORD */
	pr->addr_type = 2;              /* WORD */
	pr->op_code = 0;
	pr->cmd_type = 1;               /* CAMERA_SENSOR_CMD_TYPE_PROBE */
	pr->reg_addr = id_reg;
	pr->expected_data = id_val;
	pr->data_mask = 0xffffffff;
	pr->camera_id = (uint16_t)slot;
	pr->reserved = 0;
	snprintf(pr->sensorName, sizeof(pr->sensorName), "%s", name);

	uint32_t cmd0_len = sizeof(*ii) + sizeof(*pr);

	/* cmd 1: power up + power down sequences */
	size_t c1 = 0;
	c1 += build_power_buf(base + CMD1_OFF + c1, imx586_up,
			      sizeof(imx586_up) / sizeof(imx586_up[0]));
	c1 += build_down_buf(base + CMD1_OFF + c1, imx586_down,
			     sizeof(imx586_down) / sizeof(imx586_down[0]));

	desc[0].mem_handle = m.handle;
	desc[0].offset = CMD0_OFF;
	desc[0].size = cmd0_len;
	desc[0].length = cmd0_len;
	desc[1].mem_handle = m.handle;
	desc[1].offset = CMD1_OFF;
	desc[1].size = (uint32_t)c1;
	desc[1].length = (uint32_t)c1;

	printf("packet: cmd0=%u bytes cmd1=%u bytes\n", cmd0_len,
	       (unsigned)c1);

	int sfd = open(dev, O_RDWR);
	if (sfd < 0) {
		printf("open %s failed: %s\n", dev, strerror(errno));
		cam_free(&m);
		return 1;
	}
	/* cam_control.handle must carry the mem handle, not a pointer */
	{
		struct cam_control c;
		memset(&c, 0, sizeof(c));
		c.op_code = CAM_SENSOR_PROBE_CMD;
		c.size = 0;
		c.handle_type = CAM_HANDLE_MEM_HANDLE;
		c.handle = (uint64_t)m.handle;
		rc = ioctl(sfd, VIDIOC_CAM_CONTROL, &c);
	}
	int err = errno;
	close(sfd);
	cam_free(&m);
	if (rc < 0) {
		printf("PROBE failed: %s\n", strerror(err));
		return 1;
	}
	printf("PROBE ok on slot %u (%s)\n", slot, name);
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "nodes";
	if (!strcmp(cmd, "nodes"))
		return cmd_nodes();
	if (!strcmp(cmd, "session"))
		return cmd_session();
	if (!strcmp(cmd, "caps"))
		return cmd_caps();
	if (!strcmp(cmd, "mem"))
		return cmd_mem();
	if (!strcmp(cmd, "probe"))
		return cmd_probe(argc, argv);
	if (!strcmp(cmd, "bringup"))
		return cmd_bringup(argc, argv);
	fprintf(stderr,
		"usage: camctl nodes|session|caps|mem|probe <slot>|bringup <slot>\n");
	return 2;
}
