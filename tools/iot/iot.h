/* nova-iot - shared types and transport API.
 *
 * Connects NovaLinux to ESP32 / ESP32-S3 / ESP32-C6 boards over Wi-Fi
 * (UDP discovery + TCP console), Bluetooth (classic SPP over RFCOMM and
 * BLE GATT over raw HCI) and USB Type-C (CDC-ACM / USB-UART bridges).
 *
 * Wire protocol "NovaIoT/1" (text, line oriented):
 *   discovery  : broadcast UDP :4210  "NOVA-IOT/1 DISCOVER\n"
 *                device replies       "NOVA-IOT/1 HELLO model=ESP32-S3 name=... mac=... port=4210\n"
 *   console    : every line sent over TCP / RFCOMM / BLE / serial is a
 *                command; replies are text lines.  Line ending is
 *                selectable (LF, CRLF, CR), default LF.
 */
#ifndef NOVA_IOT_H
#define NOVA_IOT_H

#include <stddef.h>
#include <stdint.h>

#define IOT_VERSION "1.0.0"

#define IOT_DISCOVERY_PORT    4210
#define IOT_DEFAULT_TCP_PORT  4210
#define IOT_DEFAULT_BAUD      115200
#define IOT_DEFAULT_RFCOMM    1

#define IOT_MAX_LINKS   4
#define IOT_LOG_LINES   64
#define IOT_LOG_TEXT    160
#define IOT_LINE_MAX    240
#define IOT_TX_MAX      512
#define IOT_DEV_NAME    48
#define IOT_DEV_ADDR    72
#define IOT_DEV_DETAIL  72

enum iot_transport {
	IOT_WIFI = 0,     /* TCP console over Wi-Fi (UDP discovery)        */
	IOT_BT_SPP = 1,   /* Bluetooth classic SPP over RFCOMM             */
	IOT_BLE = 2,      /* Bluetooth LE GATT (service FFE0, RX FFE1, TX FFE2) */
	IOT_USB = 3,      /* USB Type-C serial (ttyACM / ttyUSB)           */
};

enum iot_model {
	IOT_M_UNKNOWN = 0,
	IOT_M_ESP32,      /* Wi-Fi + BT classic + BLE, USB-UART bridge    */
	IOT_M_ESP32S3,    /* Wi-Fi + BLE 5, native USB-CDC / Serial-JTAG  */
	IOT_M_ESP32C6,    /* Wi-Fi 6 + BLE 5.3, native USB-CDC            */
};

enum iot_link_state {
	IOT_LINK_IDLE = 0,
	IOT_LINK_CONNECTING,
	IOT_LINK_ONLINE,
	IOT_LINK_ERROR,
};

enum iot_log_dir {
	IOT_LOG_INFO = 0,
	IOT_LOG_TX,
	IOT_LOG_RX,
	IOT_LOG_ERR,
};

enum iot_eol {
	IOT_EOL_LF = 0,
	IOT_EOL_CRLF,
	IOT_EOL_CR,
};

struct iot_model_info {
	int id;
	const char *name;
	const char *soc;
	int wifi;
	int bt_classic;
	int ble;
	int usb_cdc;
};

struct iot_device {
	int transport;
	char name[IOT_DEV_NAME];
	char address[IOT_DEV_ADDR];   /* IPv4, "AA:BB:CC:DD:EE:FF", "/dev/ttyACM0" */
	int port;                     /* TCP port, RFCOMM channel or baud rate      */
	int model;
	int rssi;                     /* dBm, 0 = not reported by the transport     */
	int saved;                    /* 1 = persisted in /opt/state/iot_devices    */
	char detail[IOT_DEV_DETAIL];  /* chip / VID:PID / firmware string           */
};

struct iot_link {
	int in_use;
	int transport;
	int state;
	int eol;
	char name[IOT_DEV_NAME];
	char address[IOT_DEV_ADDR];
	int port;
	int model;
	char status[96];
	int fd;
	void *priv;
	long long opened_ms;
	long long connected_ms;
	long long last_rx_ms;
	long rx_bytes;
	long tx_bytes;
	char txbuf[IOT_TX_MAX];
	int txlen;
	char rxbuf[IOT_LINE_MAX];
	int rxlen;
	struct {
		uint8_t dir;
		char text[IOT_LOG_TEXT];
	} log[IOT_LOG_LINES];
	int log_count;                /* total lines ever pushed */
};

/* ---------- iot_core.c (pure, host-testable) ---------- */

const struct iot_model_info *iot_model_info(int model);
int iot_model_from_name(const char *s);
const char *iot_transport_name(int t);
const char *iot_transport_short(int t);

/* Discovery packet: format DISCOVER, parse a HELLO reply. */
int iot_format_discover(char *buf, int cap);
int iot_parse_hello(const char *pkt, int len, struct iot_device *dev);

/* Persistence (paths are passed in so tests can use temp files). */
int iot_devices_load(const char *path, struct iot_device *out, int max);
int iot_devices_save(const char *path, const struct iot_device *devs, int n);
int iot_settings_load(const char *path, int *eol);
int iot_settings_save(const char *path, int eol);

/* Log ring + line framing (no I/O). */
void iot_log_push(struct iot_link *l, int dir, const char *text);
/* back = 0 newest; returns 0 ok, -1 if out of range */
int iot_log_at(const struct iot_link *l, int back, int *dir, char *out, int cap);
void iot_link_rx_bytes(struct iot_link *l, const char *data, int len);
void iot_link_mark_online(struct iot_link *l, long long now);
void iot_link_mark_error(struct iot_link *l, const char *msg);
/* Formats one line with the link's EOL into dst; returns length. */
int iot_format_tx_line(int eol, const char *line, char *dst, int cap);

/* ---------- iot_link.c (dispatch to the transport drivers) ---------- */

void iot_link_reset(struct iot_link *l);
struct iot_link *iot_link_start(const struct iot_device *dev, int eol,
				long long now);
void iot_link_close(struct iot_link *l);
void iot_link_pump(struct iot_link *l, long long now);
int iot_link_send_line(struct iot_link *l, const char *line);
struct iot_link *iot_link_find(int transport, const char *address, int port,
			       int *slot_out);
int iot_link_slot(const struct iot_link *l);
/* Link in slot 0..IOT_MAX_LINKS-1, or NULL when the slot is free. */
struct iot_link *iot_link_at(int slot);

/* ---------- transport drivers ---------- */

/* iot_wifi.c */
int  iot_wifi_connect(struct iot_link *l, long long now);
void iot_wifi_poll(struct iot_link *l, long long now);
int  iot_wifi_write(struct iot_link *l, const uint8_t *buf, int len);
void iot_wifi_close(struct iot_link *l);
int  iot_wifi_scan_begin(void);
int  iot_wifi_scan_poll(struct iot_device *out, int max, int *count,
			long long now);
void iot_wifi_scan_end(void);
int  iot_wifi_diag(char *iface, int ifcap, char *ip, int ipcap, int *up);

/* iot_bt.c */
int  iot_bt_connect(struct iot_link *l, long long now);
void iot_bt_poll(struct iot_link *l, long long now);
int  iot_bt_write(struct iot_link *l, const uint8_t *buf, int len);
void iot_bt_close(struct iot_link *l);
int  iot_bt_scan_begin(int want_classic, int want_ble);
int  iot_bt_scan_poll(struct iot_device *out, int max, int *count,
		      long long now);
int  iot_bt_scan_active(void);
void iot_bt_scan_end(void);
int  iot_bt_power_on(void);
const char *iot_bt_last_error(void);
int  iot_bt_diag(char *state, int scap, int *hci_present, int *rfkill_soft,
		 int *rfkill_hard);

/* iot_usb.c */
int  iot_usb_enumerate(struct iot_device *out, int max);
int  iot_usb_connect(struct iot_link *l, long long now);
void iot_usb_poll(struct iot_link *l, long long now);
int  iot_usb_write(struct iot_link *l, const uint8_t *buf, int len);
void iot_usb_close(struct iot_link *l);
int  iot_usb_reset(struct iot_link *l);
int  iot_usb_diag(char *drivers, int dcap, char *ports, int pcap,
		  char *role, int rcap);

/* iot_ble.c (pure protocol helpers, host-testable) */
#define IOT_ATT_OP_ERROR_RSP          0x01
#define IOT_ATT_OP_MTU_REQ            0x02
#define IOT_ATT_OP_MTU_RSP            0x03
#define IOT_ATT_OP_FIND_INFO_REQ      0x04
#define IOT_ATT_OP_FIND_INFO_RSP      0x05
#define IOT_ATT_OP_READ_BY_TYPE_REQ   0x08
#define IOT_ATT_OP_READ_BY_TYPE_RSP   0x09
#define IOT_ATT_OP_READ_REQ           0x0a
#define IOT_ATT_OP_READ_RSP           0x0b
#define IOT_ATT_OP_READ_BY_GROUP_REQ  0x10
#define IOT_ATT_OP_READ_BY_GROUP_RSP  0x11
#define IOT_ATT_OP_WRITE_REQ          0x12
#define IOT_ATT_OP_WRITE_RSP          0x13
#define IOT_ATT_OP_NOTIFY             0x1b
#define IOT_ATT_OP_INDICATE           0x1d
#define IOT_ATT_OP_CONFIRM            0x1e
#define IOT_ATT_OP_WRITE_CMD          0x52

#define IOT_BLE_SVC_NOVA     0xffe0
#define IOT_BLE_CHR_RX       0xffe1   /* write / write without response */
#define IOT_BLE_CHR_TX       0xffe2   /* notify / indicate              */
#define IOT_BLE_CCCD_UUID    0x2902

struct iot_adv_info {
	char name[32];
	int has_name;
	int connectable;
	int has_service_ffe0;
	int tx_power;
};

struct iot_att_group {
	uint16_t start, end, uuid;
};

struct iot_att_char {
	uint16_t decl_handle, value_handle;
	uint8_t props;
	uint16_t uuid;       /* 16-bit UUID; 0 when the characteristic is 128-bit */
};

void iot_ble_parse_adv(const uint8_t *data, int len, struct iot_adv_info *out);
int  iot_att_encode_mtu_req(uint8_t *buf, uint16_t mtu);
int  iot_att_encode_read_by_group(uint8_t *buf, uint16_t start, uint16_t end);
int  iot_att_encode_read_by_type(uint8_t *buf, uint16_t start, uint16_t end,
				 uint16_t uuid);
int  iot_att_encode_find_info(uint8_t *buf, uint16_t start, uint16_t end);
int  iot_att_encode_write_req(uint8_t *buf, uint16_t handle,
			      const uint8_t *val, int vlen);
int  iot_att_encode_write_cmd(uint8_t *buf, uint16_t handle,
			      const uint8_t *val, int vlen);
int  iot_att_encode_confirm(uint8_t *buf);
/* Parse the value part (pdu+1, len-1) of a READ_BY_GROUP_RSP (0x11). */
int  iot_att_parse_groups(const uint8_t *pdu, int len, struct iot_att_group *out,
			  int max);
int  iot_att_parse_chars(const uint8_t *pdu, int len, struct iot_att_char *out,
			 int max);
int  iot_att_parse_read_rsp(const uint8_t *pdu, int len, uint8_t *out, int cap);
int  iot_att_parse_notify(const uint8_t *pdu, int len, uint16_t *handle,
			  const uint8_t **value, int *vlen);
int  iot_att_parse_error(const uint8_t *pdu, int len, uint16_t *req_op,
			 uint16_t *handle, uint8_t *code);
/* Build an H4 ACL packet carrying one ATT PDU on L2CAP CID 4. */
int  iot_hci_build_acl(uint8_t *pkt, int cap, uint16_t conn_handle,
		       const uint8_t *att, int attlen);
/* Extract the ATT payload from an H4 ACL packet; returns 1 on CID 4. */
int  iot_hci_parse_acl(const uint8_t *pkt, int len, uint16_t *conn_handle,
		       const uint8_t **att, int *attlen);

#endif /* NOVA_IOT_H */
