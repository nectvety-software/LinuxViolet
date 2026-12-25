/* camctl - native NovaLinux camera control (no Android, no HAL).
 *
 * Talks directly to the Qualcomm CAM_REQ_MGR / CAM_SENSOR kernel ABI:
 *   nodes            list /dev/video* and /dev/v4l-subdev* with driver names
 *   session          create + destroy a CAM_REQ_MGR session
 *   caps             CAM_QUERY_CAP on every sensor subdev
 *   mem              allocate + mmap a CAM_MEM command buffer
 *   probe <slot>     power up + identify the sensor in <slot>
 *   bringup <slot>   power up the sensor + CSIPHY only (no ISP)
 *   capture <slot> <out.raw> [w] [h]
 *                    full RDI pipeline: sensor -> CSIPHY -> CSID -> VFE RDI0,
 *                    waits for one frame and dumps packed MIPI RAW10
 *
 * UAPI mirrored from include/uapi/media/{cam_defs,cam_req_mgr,cam_sensor,
 * cam_isp,cam_sync}.h and cam_sensor_cmn_header.h of the sm6150 4.14 kernel.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stddef.h>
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
#define CAM_SENSOR_PKT_UPDATE          1
#define CAM_SENSOR_PKT_NOP             127

#define CAMERA_SENSOR_CMD_TYPE_I2C_INFO     4
#define CAMERA_SENSOR_CMD_TYPE_I2C_RNDM_WR  5
#define CAMERA_SENSOR_I2C_OP_RNDM_WR        1

/* ---------------- ISP / req_mgr / sync UAPI (IFE, no CSID_CAMERA) ----- */

#define CAM_ACQUIRE_HW              (0x150 + 0x1)
#define CAM_REQ_MGR_LINK            (CAM_COMMON_OPCODE_MAX + 4)
#define CAM_REQ_MGR_UNLINK          (CAM_COMMON_OPCODE_MAX + 5)
#define CAM_REQ_MGR_SCHED_REQ       (CAM_COMMON_OPCODE_MAX + 6)
#define CAM_REQ_MGR_CACHE_OPS       (CAM_COMMON_OPCODE_MAX + 12)

#define CAM_MEM_FLAG_HW_READ_WRITE  (1 << 0)
#define CAM_MEM_INV_CACHE           2
#define CAM_API_COMPAT_CONSTANT     0xFEFEFEFE
#define CAM_REQ_MGR_MAX_HANDLES     182
#define CAM_ISP_HW_MAX              5
#define CAM_ISP_ACQUIRE_COMMON_VER0 0x1000
#define CAM_ISP_ACQUIRE_INPUT_VER0  0x2000

#define CAM_FORMAT_MIPI_RAW_10      3
#define CAM_BUF_INPUT               1
#define CAM_BUF_OUTPUT              2
#define CAM_PACKET_MAX_PLANES       3
#define CAM_ISP_IFE_OUT_RES_RDI_0   0x3006
#define CAM_ISP_IFE_IN_RES_PHY_0    0x4001
#define CAM_ISP_LANE_TYPE_DPHY      0

struct cam_hw_version {
	uint32_t major;
	uint32_t minor;
	uint32_t incr;
	uint32_t reserved;
};

struct cam_iommu_handle {
	int32_t non_secure;
	int32_t secure;
};

struct cam_isp_dev_cap_info {
	uint32_t hw_type;
	uint32_t reserved;
	struct cam_hw_version hw_version;
};

struct cam_isp_query_cap_cmd {
	struct cam_iommu_handle device_iommu;
	struct cam_iommu_handle cdm_iommu;
	int32_t num_dev;
	uint32_t reserved;
	struct cam_isp_dev_cap_info dev_caps[CAM_ISP_HW_MAX];
};

struct cam_acquire_dev_cmd {
	int32_t session_handle;
	int32_t dev_handle;
	uint32_t handle_type;
	uint32_t num_resources;
	uint64_t resource_hdl;
};

struct cam_acquire_hw_cmd_v1 {
	uint32_t struct_version;
	uint32_t reserved;
	int32_t session_handle;
	int32_t dev_handle;
	uint32_t handle_type;
	uint32_t data_size;
	uint64_t resource_hdl;
};

struct cam_isp_out_port_info {
	uint32_t res_type;
	uint32_t format;
	uint32_t width;
	uint32_t height;
	uint32_t comp_grp_id;
	uint32_t split_point;
	uint32_t secure_mode;
	uint32_t reserved;
};

/* CONFIG_CSID_CAMERA is not set in the violet kernel: 24 u32 header. */
struct cam_isp_in_port_info {
	uint32_t res_type;
	uint32_t lane_type;
	uint32_t lane_num;
	uint32_t lane_cfg;
	uint32_t vc;
	uint32_t dt;
	uint32_t format;
	uint32_t test_pattern;
	uint32_t usage_type;
	uint32_t left_start;
	uint32_t left_stop;
	uint32_t left_width;
	uint32_t right_start;
	uint32_t right_stop;
	uint32_t right_width;
	uint32_t line_start;
	uint32_t line_stop;
	uint32_t height;
	uint32_t pixel_clk;
	uint32_t batch_size;
	uint32_t dsp_mode;
	uint32_t hbi_cnt;
	uint32_t reserved;
	uint32_t num_out_res;
	struct cam_isp_out_port_info data[1];
};

struct cam_isp_acquire_hw_info {
	uint16_t common_info_version;
	uint16_t common_info_size;
	uint32_t common_info_offset;
	uint32_t num_inputs;
	uint32_t input_info_version;
	uint32_t input_info_size;
	uint32_t input_info_offset;
	uint64_t data;
};

struct cam_plane_cfg {
	uint32_t width;
	uint32_t height;
	uint32_t plane_stride;
	uint32_t slice_height;
	uint32_t meta_stride;
	uint32_t meta_size;
	uint32_t meta_offset;
	uint32_t packer_config;
	uint32_t mode_config;
	uint32_t tile_config;
	uint32_t h_init;
	uint32_t v_init;
};

struct cam_buf_io_cfg {
	int32_t mem_handle[CAM_PACKET_MAX_PLANES];
	uint32_t offsets[CAM_PACKET_MAX_PLANES];
	struct cam_plane_cfg planes[CAM_PACKET_MAX_PLANES];
	uint32_t format;
	uint32_t color_space;
	uint32_t color_pattern;
	uint32_t bpp;
	uint32_t rotation;
	uint32_t resource_type;
	int32_t fence;
	int32_t early_fence;
	struct cam_cmd_buf_desc aux_cmd_buf;
	uint32_t direction;
	uint32_t batch_size;
	uint32_t subsample_pattern;
	uint32_t subsample_period;
	uint32_t framedrop_pattern;
	uint32_t framedrop_period;
	uint32_t flag;
	uint32_t padding;
};

struct cam_req_mgr_link_info {
	int32_t session_hdl;
	uint32_t num_devices;
	int32_t dev_hdls[CAM_REQ_MGR_MAX_HANDLES];
	int32_t link_hdl;
};

struct cam_req_mgr_unlink_info {
	int32_t session_hdl;
	int32_t link_hdl;
};

struct cam_mem_cache_ops_cmd {
	int32_t buf_handle;
	uint32_t mem_cache_ops;
};

struct cam_sync_info {
	char name[64];
	int32_t sync_obj;
};

struct cam_sync_wait {
	int32_t sync_obj;
	uint32_t reserved;
	uint64_t timeout_ms;
};

struct cam_private_ioctl_arg {
	uint32_t id;
	uint32_t size;
	uint32_t result;
	uint32_t reserved;
	uint64_t ioctl_ptr;
};

#define CAM_PRIVATE_IOCTL_CMD \
	_IOWR('V', BASE_VIDIOC_PRIVATE, struct cam_private_ioctl_arg)
#define CAM_SYNC_CREATE             0
#define CAM_SYNC_DESTROY            1
#define CAM_SYNC_WAIT               6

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

static int scan_one(const char *kind, int i, struct node *out)
{
	char base[128], path[192];

	snprintf(base, sizeof(base), "/sys/class/video4linux/%s%d", kind, i);
	if (access(base, F_OK) != 0)
		return 0;
	snprintf(path, sizeof(path), "%s/name", base);
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	if (!fgets(out->driver, sizeof(out->driver), f))
		out->driver[0] = 0;
	fclose(f);
	out->driver[strcspn(out->driver, "\r\n")] = 0;
	snprintf(out->name, sizeof(out->name), "%s%d", kind, i);
	out->dev_major = out->dev_minor = -1;
	snprintf(path, sizeof(path), "%s/dev", base);
	f = fopen(path, "r");
	if (f) {
		int ma, mi;
		if (fscanf(f, "%d:%d", &ma, &mi) == 2) {
			out->dev_major = ma;
			out->dev_minor = mi;
		}
		fclose(f);
	}
	return 1;
}

static int scan_nodes(struct node *out, int max)
{
	int n = 0;

	/* Subdev and video indices overlap (both start at 0), so scan each
	 * class independently: otherwise v4l-subdevN hides videoN and the
	 * cam_sync node (video1) was invisible to camctl. */
	for (int i = 0; i < 512 && n < max; i++)
		if (scan_one("v4l-subdev", i, &out[n]))
			n++;
	for (int i = 0; i < 512 && n < max; i++)
		if (scan_one("video", i, &out[n]))
			n++;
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

static int cam_alloc_ctl_map(int ctl_fd, struct membuf *m, size_t len,
			     uint32_t flags, int32_t mmu_hdl)
{
	memset(m, 0, sizeof(*m));
	m->fd = -1;
	m->ctl_fd = ctl_fd;
	m->owns_ctl = 0;

	struct cam_mem_mgr_alloc_cmd a;
	memset(&a, 0, sizeof(a));
	a.len = len;
	a.align = 0x1000;
	if (mmu_hdl >= 0) {
		a.mmu_hdls[0] = mmu_hdl;
		a.num_hdl = 1;
	}
	a.flags = flags;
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

static int cam_alloc_ctl(int ctl_fd, struct membuf *m, size_t len)
{
	return cam_alloc_ctl_map(ctl_fd, m, len,
				 CAM_MEM_FLAG_CMD_BUF_TYPE |
				 CAM_MEM_FLAG_KMD_ACCESS |
				 CAM_MEM_FLAG_UMD_ACCESS, -1);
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
			uint32_t opcode, uint32_t cmd_off, uint32_t cmd_len,
			uint64_t request_id)
{
	uint8_t *base = m->addr;

	/* Packet lives at offset 0, the command buffer sits at cmd_off. */
	memset(base, 0, 0x400);
	struct cam_packet *pkt = (struct cam_packet *)base;
	uint32_t payload_off =
		(uint32_t)((uint8_t *)&pkt->payload - (uint8_t *)pkt);
	pkt->header.op_code = opcode;
	pkt->header.size = 0x400;
	pkt->header.request_id = request_id;
	pkt->cmd_buf_offset = 0x100 - payload_off;
	pkt->num_cmd_buf = cmd_len ? 1 : 0;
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

static int csiphy_config(int req_fd, int32_t sess, unsigned csiphy_slot,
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
	const char *la_env = getenv("CAMCTL_LANE_ASSIGN");
	ci->lane_mask = 0x1F;       /* clock + 4 data lanes */
	ci->lane_assign = la_env ? (uint16_t)strtoul(la_env, NULL, 0) : 0x4321;
	ci->csiphy_3phase = 0;
	ci->combo_mode = 0;
	ci->lane_cnt = 4;
	ci->secure_mode = 0;
	/* settle count = settle_time / 200000000 (hardware unit) */
	const char *settle_env = getenv("CAMCTL_CSIPHY_SETTLE");
	const char *rate_env = getenv("CAMCTL_CSIPHY_DATA_RATE");
	uint64_t settle_units = settle_env ? strtoull(settle_env, NULL, 0) : 20ULL;
	uint64_t data_rate = rate_env ? strtoull(rate_env, NULL, 0) : 1140000000ULL;
	ci->settle_time = settle_units * 200000000ULL;
	ci->data_rate = data_rate;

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

	printf("csiphy configured (4 lanes, %llu bps/lane, settle %llu)\n",
	       (unsigned long long)data_rate, (unsigned long long)settle_units);
	*fd_out = fd;
	*dev_out = dev;
	return 0;

err_rel:
	cam_release_dev(fd, sess, dev);
	close(fd);
	return -1;
}

static int csiphy_start(int req_fd, int32_t sess, unsigned csiphy_slot,
			int *fd_out, int32_t *dev_out)
{
	int fd;
	int32_t dev;
	if (csiphy_config(req_fd, sess, csiphy_slot, &fd, &dev) < 0)
		return -1;
	if (cam_startstop(fd, sess, dev, CAM_START_DEV) < 0) {
		printf("csiphy START_DEV failed: %s\n", strerror(errno));
		cam_release_dev(fd, sess, dev);
		close(fd);
		return -1;
	}
	printf("csiphy started\n");
	*fd_out = fd;
	*dev_out = dev;
	return 0;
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
	static struct imx586_reg init_regs[512];
	uint32_t init_n = imx586_mode_4000x3000_count;
	memcpy(init_regs, imx586_mode_4000x3000, sizeof(init_regs[0]) * init_n);
	if (getenv("CAMCTL_TESTPAT")) {
		init_regs[init_n].reg = 0x0601;
		init_regs[init_n].val = 0x02;
		init_n++;
	}
	uint32_t len = build_reg_cmd((uint8_t *)m.addr + CMD_OFF, slave,
				     init_regs, init_n);
	printf("init table: %u regs, %u bytes\n", init_n, len);
	if (cam_send_cfg(sfd, sess, dev_hdl, &m,
			 CAM_SENSOR_PKT_INITIAL_CONFIG, CMD_OFF, len, 0) < 0) {
		printf("INITIAL_CONFIG failed: %s\n", strerror(errno));
		goto out_free;
	}

	/* 2. stream-on settings: 0x0100 = 1, applied at CAM_START_DEV */
	static const struct imx586_reg streamon[] = {
		{ IMX586_REG_MODE_SELECT, IMX586_MODE_STREAMING },
	};
	len = build_reg_cmd((uint8_t *)m.addr + CMD_OFF, slave, streamon, 1);
	if (cam_send_cfg(sfd, sess, dev_hdl, &m,
			 CAM_SENSOR_PKT_STREAMON, CMD_OFF, len, 0) < 0) {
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

/* ---------------- RDI capture ---------------- */

#define CAM_MEM_FLAG_PIXEL_BUF_TYPE (1 << 7)
#ifndef CAM_ISP_PACKET_INIT_DEV_UMD
/* UMD opcode 0; kernel checks ((op_code + 1) & 0xF) == INIT_DEV */
#define CAM_ISP_PACKET_INIT_DEV_UMD 0
#endif

#define ALIGN_UP(x, a) \
	(((x) + (uint64_t)(a) - 1) & ~((uint64_t)(a) - 1))

static int find_dev_by_driver(const char *drv, char *dev, size_t devlen)
{
	struct node nd[512];
	int n = scan_nodes(nd, 512);

	for (int i = 0; i < n; i++) {
		if (strcmp(nd[i].driver, drv))
			continue;
		snprintf(dev, devlen, "/dev/%s", nd[i].name);
		return 0;
	}
	return -1;
}

static int isp_query_caps(int fd, struct cam_isp_query_cap_cmd *cap)
{
	struct cam_isp_query_cap_cmd info;
	struct cam_query_cap_cmd q;
	int rc;

	memset(&info, 0, sizeof(info));
	memset(&q, 0, sizeof(q));
	q.size = sizeof(info);
	q.handle_type = CAM_HANDLE_USER_POINTER;
	q.caps_handle = (uint64_t)(uintptr_t)&info;
	rc = cam_ioctl(fd, CAM_QUERY_CAP, &q, sizeof(q));
	if (rc < 0)
		return -errno;
	*cap = info;
	return 0;
}

/* CDM IOMMU handle from ISP QUERY_CAP; the command buffer must be mapped
 * into it or cam_cdm_submit_bl fails with EINVAL. */
static int32_t g_cdm_iommu = -1;

/* Split acquire: CAM_ACQUIRE_DEV only creates the handle, the IFE
 * resources (CSID rx/rdi + VFE RDI WM) come from the input/output port
 * description in the CAM_ACQUIRE_HW blob. */
static int isp_acquire(int isp_fd, int32_t sess, uint32_t w, uint32_t h,
		       int32_t *dev_out, int32_t *img_iommu_out)
{
	struct cam_isp_query_cap_cmd cap;
	int rc;

	memset(&cap, 0, sizeof(cap));
	rc = isp_query_caps(isp_fd, &cap);
	if (rc < 0) {
		printf("isp QUERY_CAP failed: %s\n", strerror(-rc));
		return -1;
	}
	g_cdm_iommu = cap.cdm_iommu.non_secure;
	printf("isp iommu: img 0x%x sec 0x%x cdm 0x%x, ife %u.%u.%u\n",
	       cap.device_iommu.non_secure, cap.device_iommu.secure,
	       cap.cdm_iommu.non_secure, cap.dev_caps[0].hw_version.major,
	       cap.dev_caps[0].hw_version.minor,
	       cap.dev_caps[0].hw_version.incr);

	struct cam_acquire_dev_cmd a;
	memset(&a, 0, sizeof(a));
	a.session_handle = (int32_t)sess;
	a.dev_handle = -1;
	a.handle_type = CAM_HANDLE_USER_POINTER;
	a.num_resources = CAM_API_COMPAT_CONSTANT;
	if (cam_ioctl(isp_fd, CAM_ACQUIRE_DEV, &a, sizeof(a)) < 0) {
		printf("isp ACQUIRE_DEV failed: %s\n", strerror(errno));
		return -1;
	}
	int32_t dev = a.dev_handle;
	if (dev <= 0) {
		printf("isp ACQUIRE_DEV returned bad handle %d\n", dev);
		return -1;
	}
	printf("isp dev_handle 0x%x\n", dev);

	/* in_port must sit at &info->data + input_info_offset; with a
	 * zero-offset input the struct starts 24 bytes into the blob. */
	uint8_t blob[24 + sizeof(struct cam_isp_in_port_info)]
		__attribute__((aligned(8)));
	memset(blob, 0, sizeof(blob));
	struct cam_isp_acquire_hw_info *ah = (void *)blob;
	struct cam_isp_in_port_info *ip = (void *)(blob + 24);

	ah->common_info_version = CAM_ISP_ACQUIRE_COMMON_VER0;
	ah->common_info_size = 0;
	ah->common_info_offset = 0;
	ah->num_inputs = 1;
	ah->input_info_version = CAM_ISP_ACQUIRE_INPUT_VER0;
	ah->input_info_size = sizeof(*ip);
	ah->input_info_offset = 0;

	ip->res_type = CAM_ISP_IFE_IN_RES_PHY_0;
	ip->lane_type = CAM_ISP_LANE_TYPE_DPHY;
	ip->lane_num = 4;
	{
		/* Sweepable over env: lane mapping / virtual channel / data type. */
		const char *lc = getenv("CAMCTL_ISP_LANE_CFG");
		const char *vc = getenv("CAMCTL_ISP_VC");
		const char *dt = getenv("CAMCTL_ISP_DT");
		ip->lane_cfg = lc ? (uint32_t)strtoul(lc, NULL, 0) : 0x4321;
		ip->vc = vc ? (uint32_t)strtoul(vc, NULL, 0) : 0;
		ip->dt = dt ? (uint32_t)strtoul(dt, NULL, 0) : 0x2B; /* MIPI RAW10 */
	}
	ip->format = CAM_FORMAT_MIPI_RAW_10;
	ip->test_pattern = 0;
	ip->usage_type = 0;             /* single VFE */
	ip->left_start = 0;
	ip->left_stop = w - 1;
	ip->left_width = w;
	ip->right_start = 0;
	ip->right_stop = 0;
	ip->right_width = 0;
	ip->line_start = 0;
	ip->line_stop = h - 1;
	ip->height = h;
	ip->pixel_clk = 0;              /* unused by CSID */
	ip->batch_size = 0;
	ip->dsp_mode = 0;
	ip->hbi_cnt = 0;
	ip->reserved = 0;
	ip->num_out_res = 1;
	ip->data[0].res_type = CAM_ISP_IFE_OUT_RES_RDI_0;
	ip->data[0].format = CAM_FORMAT_MIPI_RAW_10;
	ip->data[0].width = w;
	ip->data[0].height = h;
	ip->data[0].comp_grp_id = 0;
	ip->data[0].split_point = 0;
	ip->data[0].secure_mode = 0;
	ip->data[0].reserved = 0;

	struct cam_acquire_hw_cmd_v1 hw;
	memset(&hw, 0, sizeof(hw));
	hw.struct_version = 1;
	hw.session_handle = sess;
	hw.dev_handle = dev;
	hw.handle_type = CAM_HANDLE_USER_POINTER;
	hw.data_size = sizeof(blob);
	hw.resource_hdl = (uint64_t)(uintptr_t)blob;

	if (cam_ioctl(isp_fd, CAM_ACQUIRE_HW, &hw, sizeof(hw)) < 0) {
		printf("isp ACQUIRE_HW failed: %s\n", strerror(errno));
		cam_release_dev(isp_fd, sess, dev);
		return -1;
	}
	printf("isp hw acquired: %ux%u RAW10 -> RDI0\n", w, h);

	*dev_out = dev;
	*img_iommu_out = cap.device_iommu.non_secure;
	return 0;
}

/* ISP generic blobs: clock and bandwidth votes the KMD applies to the IFE
 * and CSID clocks (cam_isp_blob_clock_update / _csid_clock_update). Without
 * them the pipeline runs at the default clock and CAMNOC vote. */
#define CAM_ISP_USAGE_RDI_U             3
#define CAM_BLOB_CLOCK_CONFIG           1
#define CAM_BLOB_BW_CONFIG              2
#define CAM_BLOB_CSID_CLOCK_CONFIG      4
#define CAM_ISP_PACKET_META_GENERIC_BLOB_COMMON 12

struct cam_isp_bw_vote_u {
	uint32_t resource_id;
	uint32_t reserved;
	uint64_t cam_bw_bps;
	uint64_t ext_bw_bps;
} __attribute__((packed));

struct cam_isp_bw_config_u {
	uint32_t usage_type;
	uint32_t num_rdi;
	struct cam_isp_bw_vote_u left_pix_vote;
	struct cam_isp_bw_vote_u right_pix_vote;
	struct cam_isp_bw_vote_u rdi_vote[1];
} __attribute__((packed));

struct cam_isp_clock_config_u {
	uint32_t usage_type;
	uint32_t num_rdi;
	uint64_t left_pix_hz;
	uint64_t right_pix_hz;
	uint64_t rdi_hz[1];
} __attribute__((packed));

struct cam_isp_csid_clock_config_u {
	uint64_t csid_clock;
} __attribute__((packed));

static uint32_t blob_add(uint8_t *buf, uint32_t off, uint32_t type,
			 const void *data, uint32_t size)
{
	uint32_t words = (size + 3) / 4;
	uint32_t *hdr = (uint32_t *)(buf + off);

	*hdr = (type & 0xFF) | ((size & 0xFFFFFF) << 8);
	memset(buf + off + 4, 0, words * 4);
	memcpy(buf + off + 4, data, size);
	return off + 4 + words * 4;
}

/* INIT packet: io config only (KMD buffer desc has length 0, which the
 * kernel parser skips), the output fence is signalled on RDI buf-done. */
static int isp_send_init(int isp_fd, int32_t sess, int32_t dev, int req_fd,
			 int32_t frame_handle, uint32_t w, uint32_t h,
			 uint32_t stride, int32_t fence, struct membuf *m,
			 uint32_t op_code, uint64_t request_id)
{
	int rc = cam_alloc_ctl_map(req_fd, m, 0x8000,
				   CAM_MEM_FLAG_CMD_BUF_TYPE |
				   CAM_MEM_FLAG_HW_READ_WRITE |
				   CAM_MEM_FLAG_KMD_ACCESS |
				   CAM_MEM_FLAG_UMD_ACCESS, g_cdm_iommu);
	if (rc < 0) {
		printf("isp init cam_alloc failed: %s\n", strerror(-rc));
		return -1;
	}

	const uint32_t CMD_OFF = 0x800;
	const uint32_t DESC_OFF = 0x100;
	const uint32_t IOC_OFF = 0x200;

	uint8_t *base = m->addr;
	memset(base, 0, m->len);
	struct cam_packet *pkt = (void *)base;
	uint32_t payload_off =
		(uint32_t)((uint8_t *)&pkt->payload - (uint8_t *)pkt);

	pkt->header.op_code = op_code;
	pkt->header.size = 0x400;
	pkt->header.request_id = request_id;
	const uint32_t BLOB_OFF = CMD_OFF + 0x1000;
	uint32_t blob_len = 0;
	if (getenv("CAMCTL_ISP_BLOBS")) {
		struct cam_isp_clock_config_u clk;
		struct cam_isp_csid_clock_config_u cclk;
		struct cam_isp_bw_config_u bw;

		memset(&clk, 0, sizeof(clk));
		clk.usage_type = CAM_ISP_USAGE_RDI_U;
		clk.num_rdi = 1;
		clk.rdi_hz[0] = 465000000ULL;
		memset(&cclk, 0, sizeof(cclk));
		cclk.csid_clock = 600000000ULL;
		memset(&bw, 0, sizeof(bw));
		bw.usage_type = CAM_ISP_USAGE_RDI_U;
		bw.num_rdi = 1;
		bw.rdi_vote[0].resource_id = CAM_ISP_IFE_OUT_RES_RDI_0;
		bw.rdi_vote[0].cam_bw_bps = 3600000000ULL;
		bw.rdi_vote[0].ext_bw_bps = 3600000000ULL;

		blob_len = blob_add(base, BLOB_OFF, CAM_BLOB_CLOCK_CONFIG,
				    &clk, sizeof(clk)) - BLOB_OFF;
		blob_len += blob_add(base, BLOB_OFF + blob_len,
				     CAM_BLOB_CSID_CLOCK_CONFIG, &cclk,
				     sizeof(cclk)) - (BLOB_OFF + blob_len);
		blob_len += blob_add(base, BLOB_OFF + blob_len,
				     CAM_BLOB_BW_CONFIG, &bw,
				     sizeof(bw)) - (BLOB_OFF + blob_len);
		printf("isp blobs: %u bytes\n", blob_len);
	}

	pkt->cmd_buf_offset = DESC_OFF - payload_off;
	pkt->num_cmd_buf = blob_len ? 2 : 1;
	pkt->io_configs_offset = IOC_OFF - payload_off;
	pkt->num_io_configs = 1;
	pkt->patch_offset = 0;
	pkt->num_patches = 0;
	pkt->kmd_cmd_buf_index = 0;
	pkt->kmd_cmd_buf_offset = 0;

	struct cam_cmd_buf_desc *desc =
		(void *)((uint8_t *)&pkt->payload + pkt->cmd_buf_offset);
	desc->mem_handle = m->handle;
	desc->offset = CMD_OFF;
	desc->size = (uint32_t)(m->len - CMD_OFF);
	desc->length = 0;               /* KMD-only area */
	desc->type = 0;
	desc->meta_data = 0;
	if (blob_len) {
		struct cam_cmd_buf_desc *bd =
			(struct cam_cmd_buf_desc *)((uint8_t *)desc +
						    sizeof(*desc));
		bd->mem_handle = m->handle;
		bd->offset = BLOB_OFF;
		bd->size = blob_len;
		bd->length = blob_len;
		bd->type = 0;
		bd->meta_data = CAM_ISP_PACKET_META_GENERIC_BLOB_COMMON;
	}

	struct cam_buf_io_cfg *io =
		(void *)((uint8_t *)&pkt->payload + pkt->io_configs_offset);
	io->mem_handle[0] = frame_handle;
	io->offsets[0] = 0;
	io->planes[0].width = w;
	io->planes[0].height = h;
	io->planes[0].plane_stride = stride;
	io->planes[0].slice_height = h;
	io->planes[0].meta_stride = 0;
	io->planes[0].meta_size = 0;
	io->planes[0].meta_offset = 0;
	io->planes[0].packer_config = 0;  /* PLAIN_128 for RAW */
	io->planes[0].mode_config = 0;
	io->planes[0].tile_config = 0;
	io->planes[0].h_init = 0;
	io->planes[0].v_init = 0;
	io->format = CAM_FORMAT_MIPI_RAW_10;
	io->color_space = 0;
	io->color_pattern = 0;
	io->bpp = 10;
	io->rotation = 0;
	io->resource_type = CAM_ISP_IFE_OUT_RES_RDI_0;
	io->fence = fence;
	io->early_fence = -1;
	io->direction = CAM_BUF_OUTPUT;

	struct cam_config_dev_cmd cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.session_handle = sess;
	cfg.dev_handle = dev;
	cfg.offset = 0;
	cfg.packet_handle = m->handle;

	if (cam_ioctl(isp_fd, CAM_CONFIG_DEV, &cfg, sizeof(cfg)) < 0) {
		printf("isp CONFIG_DEV (INIT) failed: %s\n", strerror(errno));
		return -1;
	}
	printf("isp packet op 0x%x req %llu sent (fence %d)\n",
	       op_code, (unsigned long long)request_id, fence);
	return 0;
}

static int crm_link(int req_fd, int32_t sess, const int32_t *devs,
		    uint32_t n, int32_t *link_out)
{
	struct cam_req_mgr_link_info li;
	memset(&li, 0, sizeof(li));
	li.session_hdl = sess;
	li.num_devices = n;
	memcpy(li.dev_hdls, devs, n * sizeof(devs[0]));
	if (cam_ioctl(req_fd, CAM_REQ_MGR_LINK, &li, sizeof(li)) < 0)
		return -errno;
	*link_out = li.link_hdl;
	return 0;
}

struct cam_req_mgr_sched_request_u {
	int32_t session_hdl;
	int32_t link_hdl;
	int32_t bubble_enable;
	int32_t sync_mode;
	int64_t req_id;
};

static int crm_sched_req(int req_fd, int32_t sess, int32_t link, int64_t req_id)
{
	struct cam_req_mgr_sched_request_u sr;
	memset(&sr, 0, sizeof(sr));
	sr.session_hdl = sess;
	sr.link_hdl = link;
	sr.req_id = req_id;
	return cam_ioctl(req_fd, CAM_REQ_MGR_SCHED_REQ, &sr, sizeof(sr));
}

static void crm_unlink(int req_fd, int32_t sess, int32_t link)
{
	struct cam_req_mgr_unlink_info u;
	memset(&u, 0, sizeof(u));
	u.session_hdl = sess;
	u.link_hdl = link;
	if (cam_ioctl(req_fd, CAM_REQ_MGR_UNLINK, &u, sizeof(u)) < 0)
		printf("UNLINK failed: %s\n", strerror(errno));
}

static int cam_sync_open(int *fd_out)
{
	char dev[64];

	if (find_dev_by_driver("cam_sync", dev, sizeof(dev)) < 0) {
		printf("no cam_sync node found\n");
		return -1;
	}
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		printf("open %s failed: %s\n", dev, strerror(errno));
		return -1;
	}
	printf("cam_sync -> %s\n", dev);
	*fd_out = fd;
	return 0;
}

static int cam_sync_priv_ioctl(int fd, uint32_t id, void *p, uint32_t size,
			       uint32_t *result)
{
	struct cam_private_ioctl_arg a;
	memset(&a, 0, sizeof(a));
	a.id = id;
	a.size = size;
	a.ioctl_ptr = (uint64_t)(uintptr_t)p;
	if (ioctl(fd, CAM_PRIVATE_IOCTL_CMD, &a) < 0)
		return -errno;
	if (result)
		*result = a.result;
	return 0;
}

static int cam_sync_create(int fd, const char *name, int32_t *obj)
{
	struct cam_sync_info si;
	int rc;

	memset(&si, 0, sizeof(si));
	snprintf(si.name, sizeof(si.name), "%s", name);
	rc = cam_sync_priv_ioctl(fd, CAM_SYNC_CREATE, &si, sizeof(si), NULL);
	if (rc < 0)
		return rc;
	*obj = si.sync_obj;
	return 0;
}

static void cam_sync_destroy(int fd, int32_t obj)
{
	struct cam_sync_info si;
	int rc;

	memset(&si, 0, sizeof(si));
	si.sync_obj = obj;
	rc = cam_sync_priv_ioctl(fd, CAM_SYNC_DESTROY, &si, sizeof(si), NULL);
	if (rc < 0)
		printf("sync destroy failed: %s\n", strerror(-rc));
}

/* Returns 0 on success and stores the fence wait result (0 = signalled). */
static int cam_sync_wait_fence(int fd, int32_t obj, uint64_t timeout_ms,
			       uint32_t *result)
{
	struct cam_sync_wait sw;
	int rc;

	memset(&sw, 0, sizeof(sw));
	sw.sync_obj = obj;
	sw.timeout_ms = timeout_ms;
	rc = cam_sync_priv_ioctl(fd, CAM_SYNC_WAIT, &sw, sizeof(sw), result);
	return rc;
}

static int write_file(const char *path, const void *buf, size_t len)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		printf("open %s failed: %s\n", path, strerror(errno));
		return -1;
	}
	const uint8_t *p = buf;
	size_t done = 0;
	while (done < len) {
		ssize_t n = write(fd, p + done, len - done);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			printf("write %s failed: %s\n", path,
			       strerror(errno));
			close(fd);
			return -1;
		}
		done += (size_t)n;
	}
	if (close(fd) < 0) {
		printf("close %s failed: %s\n", path, strerror(errno));
		return -1;
	}
	return 0;
}

static int cmd_capture(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr,
			"usage: camctl capture <slot> <out.raw> [w] [h]\n");
		return 2;
	}
	unsigned slot = strtoul(argv[2], NULL, 0);
	const char *outpath = argv[3];
	unsigned w = argc > 4 ? strtoul(argv[4], NULL, 0) : 4000;
	unsigned h = argc > 5 ? strtoul(argv[5], NULL, 0) : 3000;
	if (w < 64 || h < 64 || w > 4000 || h > 3000 || (w & 3)) {
		fprintf(stderr,
			"capture: need 64..4000 width (multiple of 4) and 64..3000 height\n");
		return 2;
	}
	const unsigned slave = 0x34;

	char sdev[64];
	if (find_sensor_dev(slot, sdev, sizeof(sdev)) < 0) {
		printf("no sensor subdev for slot %u (run 'camctl caps')\n",
		       slot);
		return 1;
	}
	unsigned csiphy_slot = 0;
	struct cam_sensor_query_cap scap;
	int have_cap = query_caps(sdev, &scap) == 0;
	if (have_cap)
		csiphy_slot = scap.csiphy_slot_id;

	char ispdev[64];
	if (find_dev_by_driver("cam-isp", ispdev, sizeof(ispdev)) < 0) {
		printf("no cam-isp node found (run 'camctl nodes')\n");
		return 1;
	}
	printf("slot %u -> %s, isp -> %s, %ux%u RAW10, csiphy slot %u\n",
	       slot, sdev, ispdev, w, h, csiphy_slot);

	/* The ISP VFE port expects a 16-byte aligned RAW10 stride (5008 for
	 * 4000 px); 5000 triggers a WM stride warning. */
	const uint32_t stride = ALIGN_UP(w * 10 / 8, 16);
	const size_t frame_bytes = (size_t)stride * h;

	int req_fd = -1, sfd = -1, isp_fd = -1, cfd = -1, sync_fd = -1;
	int32_t sess = -1, sdev_hdl = -1, cdev_hdl = -1, isp_hdl = -1;
	int32_t link_hdl = -1, fence = -1, frame_iommu = -1, fence2 = -1;
	int sensor_started = 0, csiphy_started = 0, isp_started = 0;
	int linked = 0, sync_created = 0, sync2_created = 0, ret = 1;
	struct membuf scfg, icfg, frame, ucfg;
	memset(&scfg, 0, sizeof(scfg));
	memset(&icfg, 0, sizeof(icfg));
	memset(&frame, 0, sizeof(frame));
	memset(&ucfg, 0, sizeof(ucfg));
	scfg.fd = scfg.ctl_fd = -1;
	icfg.fd = icfg.ctl_fd = -1;
	frame.fd = frame.ctl_fd = -1;
	ucfg.fd = ucfg.ctl_fd = -1;

	if (cam_session_open(&req_fd, &sess) < 0)
		goto out;
	printf("session 0x%x\n", sess);

	sfd = open(sdev, O_RDWR);
	if (sfd < 0) {
		printf("open %s failed: %s\n", sdev, strerror(errno));
		goto out;
	}
	if (sensor_probe_fd(sfd, req_fd, slot, "imx586", slave, 0x0016,
			    0x0586) < 0)
		goto out;
	printf("probe ok\n");
	if (cam_acquire_dev(sfd, sess, &sdev_hdl) < 0)
		goto out;
	printf("sensor dev_handle 0x%x\n", sdev_hdl);

	if (cam_alloc_ctl(req_fd, &scfg, 0x8000) < 0) {
		printf("sensor cam_alloc failed\n");
		goto out;
	}
	const uint32_t CMD_OFF = 0x2000;
	uint32_t len = build_reg_cmd((uint8_t *)scfg.addr + CMD_OFF, slave,
				     imx586_mode_4000x3000,
				     imx586_mode_4000x3000_count);
	if (cam_send_cfg(sfd, sess, sdev_hdl, &scfg,
			 CAM_SENSOR_PKT_INITIAL_CONFIG, CMD_OFF, len, 0) < 0) {
		printf("sensor INITIAL_CONFIG failed: %s\n", strerror(errno));
		goto out;
	}
	static const struct imx586_reg streamon[] = {
		{ IMX586_REG_MODE_SELECT, IMX586_MODE_STREAMING },
	};
	len = build_reg_cmd((uint8_t *)scfg.addr + CMD_OFF, slave, streamon, 1);
	if (cam_send_cfg(sfd, sess, sdev_hdl, &scfg,
			 CAM_SENSOR_PKT_STREAMON, CMD_OFF, len, 0) < 0) {
		printf("sensor STREAMON cfg failed: %s\n", strerror(errno));
		goto out;
	}
	printf("sensor configured (init table + streamon)\n");

	/* CSIPHY acquired + configured now, started after the ISP so CSID is
	 * ready before data arrives. */
	if (csiphy_config(req_fd, sess, csiphy_slot, &cfd, &cdev_hdl) < 0)
		goto out;

	isp_fd = open(ispdev, O_RDWR);
	if (isp_fd < 0) {
		printf("open %s failed: %s\n", ispdev, strerror(errno));
		goto out;
	}
	if (isp_acquire(isp_fd, sess, w, h, &isp_hdl, &frame_iommu) < 0)
		goto out;

	int rc = cam_alloc_ctl_map(req_fd, &frame,
				   (size_t)ALIGN_UP(frame_bytes, 0x1000) + 0x1000,
				   CAM_MEM_FLAG_HW_READ_WRITE |
				   CAM_MEM_FLAG_UMD_ACCESS |
				   CAM_MEM_FLAG_PIXEL_BUF_TYPE,
				   frame_iommu);
	if (rc < 0) {
		printf("frame cam_alloc failed: %s\n", strerror(-rc));
		goto out;
	}
	printf("frame buffer: handle 0x%x fd %d size 0x%zx stride %u\n",
	       frame.handle, frame.fd, frame.len, stride);

	if (cam_sync_open(&sync_fd) < 0)
		goto out;
	rc = cam_sync_create(sync_fd, "camctl-capture", &fence);
	if (rc < 0) {
		printf("sync create failed: %s\n", strerror(-rc));
		goto out;
	}
	sync_created = 1;
	printf("sync fence %d\n", fence);

	if (isp_send_init(isp_fd, sess, isp_hdl, req_fd, frame.handle, w, h,
			  stride, fence, &icfg, CAM_ISP_PACKET_INIT_DEV_UMD, 0) < 0)
		goto out;

	/* The CSIPHY handle is created with bridge_params.ops = NULL in
	 * cam_csiphy_core.c, so cam_get_device_ops() returns NULL for it and
	 * CAM_REQ_MGR_LINK fails with ENXIO ("FATAL: device ops NULL") when the
	 * phy is part of the link. The phy is configured and started through its
	 * own fd instead, so the request-manager link is sensor + ISP only;
	 * CAMCTL_CSIPHY_LINK=1 restores the three-device link for kernels whose
	 * CSIPHY does publish ops. */
	int32_t devs[3] = { sdev_hdl, isp_hdl, cdev_hdl };
	int nlink = getenv("CAMCTL_CSIPHY_LINK") ? 3 : 2;
	if (getenv("CAMCTL_LINK_DEBUG")) {
		const char *nm[3] = { "sensor", "csiphy", "isp" };
		printf("handles: sensor 0x%x csiphy 0x%x isp 0x%x\n",
		       sdev_hdl, cdev_hdl, isp_hdl);
		for (int a = 0; a < 3; a++) {
			for (int b = a; b < 3; b++) {
				int32_t h[2] = { devs[a], devs[b] };
				int32_t lh = -1;
				int rc2 = crm_link(req_fd, sess, h, a == b ? 1 : 2, &lh);
				printf("link %s%s%s -> rc %d hdl 0x%x\n", nm[a],
				       a == b ? "" : "+", a == b ? "" : nm[b],
				       rc2, lh);
				if (rc2 == 0)
					crm_unlink(req_fd, sess, lh);
			}
		}
	}
	rc = crm_link(req_fd, sess, devs, nlink, &link_hdl);
	if (rc < 0) {
		printf("CRM LINK failed: %s\n", strerror(-rc));
		goto out;
	}
	linked = 1;
	printf("link 0x%x (%s)\n", link_hdl,
	       nlink == 3 ? "sensor + csiphy + isp" : "sensor + isp");

	int phy_first = getenv("CAMCTL_PHY_FIRST") != NULL;
	if (phy_first) {
		if (cam_startstop(cfd, sess, cdev_hdl, CAM_START_DEV) < 0) {
			printf("csiphy START_DEV failed: %s\n", strerror(errno));
			goto out;
		}
		csiphy_started = 1;
		printf("csiphy started (phy first)\n");
	}
	if (cam_startstop(isp_fd, sess, isp_hdl, CAM_START_DEV) < 0) {
		printf("isp START_DEV failed: %s\n", strerror(errno));
		goto out;
	}
	isp_started = 1;
	printf("isp started\n");
	if (!phy_first) {
		if (cam_startstop(cfd, sess, cdev_hdl, CAM_START_DEV) < 0) {
			printf("csiphy START_DEV failed: %s\n", strerror(errno));
			goto out;
		}
		csiphy_started = 1;
		printf("csiphy started\n");
	}
	if (cam_startstop(sfd, sess, sdev_hdl, CAM_START_DEV) < 0) {
		printf("sensor START_DEV failed: %s\n", strerror(errno));
		goto out;
	}
	sensor_started = 1;
	printf("sensor streaming, waiting for frame...\n");

	int32_t wait_fence = fence;
	if (getenv("CAMCTL_ISP_UPDATE")) {
		/* Request cycle: the request manager only applies a request once
		 * every linked device has reported it. cam-sensor reports on a NOP
		 * packet, cam-isp on an UPDATE packet with the io config, and
		 * CAM_REQ_MGR_SCHED_REQ has to create the in-queue entry first. */
		if (cam_sync_create(sync_fd, "camctl-update", &fence2) < 0) {
			printf("update sync create failed\n");
		} else {
			sync2_created = 1;
			if (crm_sched_req(req_fd, sess, link_hdl, 1) < 0)
				printf("crm SCHED_REQ 1 failed: %s\n",
				       strerror(errno));
			if (cam_send_cfg(sfd, sess, sdev_hdl, &scfg,
					 CAM_SENSOR_PKT_NOP, CMD_OFF, 0, 1) < 0)
				printf("sensor NOP 1 failed: %s\n",
				       strerror(errno));
			else
				printf("sensor NOP req 1 sent\n");
			if (isp_send_init(isp_fd, sess, isp_hdl, req_fd,
					  frame.handle, w, h, stride, fence2,
					  &ucfg, 2, 1) == 0)
				wait_fence = fence2;
		}
	}

	uint32_t wait_result = 0;
	uint64_t fence_ms = 3000;
	const char *ms_env = getenv("CAMCTL_FENCE_MS");
	if (ms_env)
		fence_ms = strtoull(ms_env, NULL, 0);
	rc = cam_sync_wait_fence(sync_fd, wait_fence, fence_ms, &wait_result);
	if (rc < 0) {
		printf("sync wait ioctl failed: %s\n", strerror(-rc));
	} else if (wait_result) {
		int wr = (int)wait_result;
		printf("fence not signalled: %d (%s)\n", wr,
		       wr < 0 ? strerror(-wr) : "unexpected state");
	} else {
		unsigned char *p = frame.addr;
		printf("frame done (first bytes %02x %02x %02x %02x %02x %02x %02x %02x)\n",
		       p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
		if (write_file(outpath, frame.addr, frame_bytes) == 0) {
			printf("wrote %zu bytes to %s\n", frame_bytes,
			       outpath);
			ret = 0;
		}
	}

out:
	if (sensor_started &&
	    cam_startstop(sfd, sess, sdev_hdl, CAM_STOP_DEV) < 0)
		printf("sensor STOP_DEV failed: %s\n", strerror(errno));
	if (isp_started &&
	    cam_startstop(isp_fd, sess, isp_hdl, CAM_STOP_DEV) < 0)
		printf("isp STOP_DEV failed: %s\n", strerror(errno));
	if (csiphy_started &&
	    cam_startstop(cfd, sess, cdev_hdl, CAM_STOP_DEV) < 0)
		printf("csiphy STOP_DEV failed: %s\n", strerror(errno));
	if (linked)
		crm_unlink(req_fd, sess, link_hdl);
	if (isp_hdl > 0)
		cam_release_dev(isp_fd, sess, isp_hdl);
	if (cdev_hdl > 0)
		cam_release_dev(cfd, sess, cdev_hdl);
	if (sdev_hdl > 0)
		cam_release_dev(sfd, sess, sdev_hdl);
	/* After the device contexts are gone no request can still hold the
	 * fence, so destroy it before releasing the frame buffer. */
	if (sync2_created)
		cam_sync_destroy(sync_fd, fence2);
	if (sync_created)
		cam_sync_destroy(sync_fd, fence);
	cam_free(&icfg);
	cam_free(&ucfg);
	cam_free(&frame);
	cam_free(&scfg);
	if (sfd >= 0)
		close(sfd);
	if (cfd >= 0)
		close(cfd);
	if (isp_fd >= 0)
		close(isp_fd);
	if (sync_fd >= 0)
		close(sync_fd);
	if (req_fd >= 0) {
		struct cam_req_mgr_session_info s;
		memset(&s, 0, sizeof(s));
		s.session_hdl = sess;
		cam_ioctl(req_fd, CAM_REQ_MGR_DESTROY_SESSION, &s,
			  sizeof(s));
		close(req_fd);
	}
	return ret;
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
	if (!strcmp(cmd, "capture"))
		return cmd_capture(argc, argv);
	fprintf(stderr,
		"usage: camctl nodes|session|caps|mem|probe <slot>|bringup <slot>\n"
		"       camctl capture <slot> <out.raw> [w] [h]\n");
	return 2;
}
