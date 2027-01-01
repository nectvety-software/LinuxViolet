/*
 * qca-fm.c - V4L2 FM radio driver for the Qualcomm WCN3990 (Cherokee) FM
 * receiver controlled with FM-HCI packets over the Bluetooth UART.
 *
 * FM-HCI wire framing (host -> chip): 0x11, opcode LE16, plen, params[]
 * FM-HCI wire framing (chip -> host): 0x14, evt, plen, params[]
 * The UART transport is multiplexed by hci_qca.c (qca_fm_hci_send /
 * qca_fm_hci_rx); the 0xFD wake byte is the WCN3990 in-band-sleep wake
 * indicator and is required before commands sent after an idle period.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/slab.h>
#include <linux/skbuff.h>
#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-dev.h>
#include <media/v4l2-ioctl.h>

#define FM_OGF_RECV		0x13
#define FM_OGF_COMMON		0x15
#define FM_OGF_DIAG		0x3f

#define FM_OCF_ENABLE_RECV	0x0001
#define FM_OCF_DISABLE_RECV	0x0002
#define FM_OCF_SET_RECV_CONF	0x0004
#define FM_OCF_SET_MUTE_MODE	0x0005
#define FM_OCF_SET_STEREO_MODE	0x0006
#define FM_OCF_SET_ANTENNA	0x0007
#define FM_OCF_SET_EVENT_MASK	0x0016
#define FM_OCF_GET_RECV_CONF	0x0003
#define FM_OCF_TUNE_STATION	0x0001
#define FM_OCF_ENABLE_SLIMBUS	0x000e

#define FM_EV_TUNE_STATUS	0x01
#define FM_EV_CMD_COMPLETE	0x0f
#define FM_EV_CMD_STATUS	0x10

#define FM_HCI_CMD_PKT		0x11
#define FM_HCI_EVENT_PKT	0x14
#define FM_IBS_WAKE_IND		0xfd

#define FM_BAND_LOW_KHZ		87500
#define FM_BAND_HIGH_KHZ	108000
#define FM_IDLE_WAKE_MS		50
#define FM_CMD_TIMEOUT_MS	400
#define FM_TUNE_TIMEOUT_MS	700

struct fm_tune_status {
	u8 sub_event;
	u32 station_freq;
	u8 serv_avble;
	s8 rssi;
	u8 stereo_prg;
	u8 rds_sync_status;
	u8 mute_mode;
	s8 sinr;
	u8 intf_det_th;
};

struct qca_fm_dev {
	struct mutex lock;		/* serializes FM command exchanges */
	spinlock_t slock;		/* protects wait state and tune status */
	struct completion cmd_done;
	struct completion tune_done;
	bool wait_cmd;
	u16 wait_opcode;
	int cmd_status;
	struct fm_tune_status st;
	bool st_valid;
	unsigned long last_tx;
	u32 freq_khz;
	int users;
	struct v4l2_device v4l2_dev;
	struct video_device *vdev;
};

static struct qca_fm_dev *fm_dev;

extern int qca_fm_hci_send(u8 pkt_type, const void *data, int len);

/* Called from hci_qca's packet demux (process context, skb consumed here). */
void qca_fm_hci_rx(struct sk_buff *skb)
{
	struct qca_fm_dev *fm = fm_dev;
	u8 evt, plen, *d;
	bool hit = false, tune = false;

	if (!fm || skb->len < 2)
		goto out;
	d = skb->data;
	evt = d[0];
	plen = d[1];
	if (skb->len < (unsigned int)(2 + plen))
		goto out;

	/* num_cmd + opcode[2] + status: four payload bytes minimum. */
	if (evt == FM_EV_CMD_COMPLETE && plen >= 4) {
		u16 op = d[3] | (d[4] << 8);
		int status = d[5];

		spin_lock(&fm->slock);
		if (fm->wait_cmd && fm->wait_opcode == op) {
			fm->cmd_status = status;
			fm->wait_cmd = false;
			hit = true;
		}
		spin_unlock(&fm->slock);
	} else if (evt == FM_EV_CMD_STATUS && plen >= 4) {
		u16 op = d[4] | (d[5] << 8);
		int status = d[2];

		spin_lock(&fm->slock);
		if (fm->wait_cmd && fm->wait_opcode == op) {
			fm->cmd_status = status;
			fm->wait_cmd = false;
			hit = true;
		}
		spin_unlock(&fm->slock);
	} else if (evt == FM_EV_TUNE_STATUS && plen >= 12) {
		spin_lock(&fm->slock);
		fm->st.sub_event = d[2];
		fm->st.station_freq = d[3] | (d[4] << 8) |
				      (d[5] << 16) | (d[6] << 24);
		fm->st.serv_avble = d[7];
		fm->st.rssi = (s8)d[8];
		fm->st.stereo_prg = d[9];
		fm->st.rds_sync_status = d[10];
		fm->st.mute_mode = d[11];
		fm->st.sinr = (s8)d[12];
		fm->st.intf_det_th = d[13];
		fm->st_valid = true;
		tune = true;
		spin_unlock(&fm->slock);
	}
	if (hit)
		complete(&fm->cmd_done);
	if (tune)
		complete(&fm->tune_done);
out:
	kfree_skb(skb);
}

static int fm_wait(struct completion *c, int timeout_ms)
{
	long rc = wait_for_completion_interruptible_timeout(c,
				msecs_to_jiffies(timeout_ms));
	if (rc > 0)
		return 0;
	if (rc == 0)
		return -ETIMEDOUT;
	return -ERESTARTSYS;
}

static int fm_wake(struct qca_fm_dev *fm)
{
	int ret;

	ret = qca_fm_hci_send(FM_IBS_WAKE_IND, NULL, 0);
	if (ret)
		return ret;

	fm->last_tx = jiffies;
	msleep(15);
	return 0;
}

/* Send one FM-HCI command; caller holds fm->lock. */
static int fm_send_cmd(struct qca_fm_dev *fm, u8 ogf, u8 ocf,
		       const void *params, u8 plen, int timeout_ms)
{
	u8 buf[3 + 16];
	u16 op = ((u16)ogf << 10) | (ocf & 0x3ff);
	int ret, status;

	if (plen > sizeof(buf) - 3 || (plen && !params))
		return -EINVAL;
	buf[0] = op & 0xff;
	buf[1] = op >> 8;
	buf[2] = plen;
	if (plen)
		memcpy(buf + 3, params, plen);

	if (!fm->last_tx ||
	    time_after(jiffies, fm->last_tx +
		       msecs_to_jiffies(FM_IDLE_WAKE_MS))) {
		ret = fm_wake(fm);
		if (ret)
			return ret;
	}

	/* Arm the waiter before sending; do not erase a fast completion. */
	reinit_completion(&fm->cmd_done);
	spin_lock_bh(&fm->slock);
	fm->wait_opcode = op;
	fm->cmd_status = -1;
	fm->wait_cmd = true;
	spin_unlock_bh(&fm->slock);

	ret = qca_fm_hci_send(FM_HCI_CMD_PKT, buf, 3 + plen);
	if (ret) {
		spin_lock_bh(&fm->slock);
		fm->wait_cmd = false;
		spin_unlock_bh(&fm->slock);
		return ret;
	}
	fm->last_tx = jiffies;

	ret = fm_wait(&fm->cmd_done, timeout_ms);
	if (ret == -ETIMEDOUT) {
		/* A sleeping FM core buffers the command until IBS wake. */
		ret = fm_wake(fm);
		if (!ret)
			ret = fm_wait(&fm->cmd_done, timeout_ms);
	}

	spin_lock_bh(&fm->slock);
	status = fm->cmd_status;
	fm->wait_cmd = false;
	spin_unlock_bh(&fm->slock);

	if (ret)
		return ret;
	return status == 0 ? 0 : -EIO;
}

static int fm_tune(struct qca_fm_dev *fm, u32 khz)
{
	u8 p[4] = { khz & 0xff, (khz >> 8) & 0xff,
		    (khz >> 16) & 0xff, (khz >> 24) & 0xff };
	int ret;

	reinit_completion(&fm->tune_done);
	spin_lock_bh(&fm->slock);
	fm->st_valid = false;
	spin_unlock_bh(&fm->slock);
	ret = fm_send_cmd(fm, FM_OGF_COMMON, FM_OCF_TUNE_STATION, p, 4,
			  FM_CMD_TIMEOUT_MS);
	if (ret)
		return ret;
	ret = fm_wait(&fm->tune_done, FM_TUNE_TIMEOUT_MS);
	if (ret == -ETIMEDOUT) {
		ret = fm_wake(fm);
		if (!ret)
			ret = fm_wait(&fm->tune_done, FM_TUNE_TIMEOUT_MS);
	}
	if (ret)
		return ret;
	fm->freq_khz = khz;
	return 0;
}

static int fm_power_on(struct qca_fm_dev *fm)
{
	u8 one = 1;
	u8 zero = 0;
	u8 conf[12] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	u32 lo = FM_BAND_LOW_KHZ, hi = FM_BAND_HIGH_KHZ;
	u8 mute[2] = { 0, 0 };
	u8 stereo[4] = { 0, 1, 1, 1 };
	u8 mask = 0x07;
	u8 ant = 0;
	int ret;

	memcpy(conf + 4, &lo, 4);
	memcpy(conf + 8, &hi, 4);

	ret = fm_send_cmd(fm, FM_OGF_DIAG, FM_OCF_ENABLE_SLIMBUS, &one, 1,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: ENABLE_SLIMBUS failed (%d)\n", ret);
		return ret;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_ENABLE_RECV, NULL, 0,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: ENABLE_RECV failed (%d)\n", ret);
		goto err_slimbus;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_SET_RECV_CONF, conf, 12,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: SET_RECV_CONF failed (%d)\n", ret);
		goto err_disable;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_SET_MUTE_MODE, mute, 2,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: SET_MUTE_MODE failed (%d)\n", ret);
		goto err_disable;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_SET_STEREO_MODE, stereo, 4,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: SET_STEREO_MODE failed (%d)\n", ret);
		goto err_disable;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_SET_EVENT_MASK, &mask, 1,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: SET_EVENT_MASK failed (%d)\n", ret);
		goto err_disable;
	}
	ret = fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_SET_ANTENNA, &ant, 1,
			  FM_CMD_TIMEOUT_MS);
	if (ret) {
		pr_err("qca-fm: SET_ANTENNA failed (%d)\n", ret);
		goto err_disable;
	}
	ret = fm_tune(fm, fm->freq_khz);
	if (ret) {
		pr_err("qca-fm: initial TUNE failed (%d)\n", ret);
		goto err_disable;
	}
	return 0;

err_disable:
	fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_DISABLE_RECV, NULL, 0, 200);
err_slimbus:
	fm_send_cmd(fm, FM_OGF_DIAG, FM_OCF_ENABLE_SLIMBUS, &zero, 1, 200);
	return ret;
}

static void fm_power_off(struct qca_fm_dev *fm)
{
	u8 zero = 0;

	fm_send_cmd(fm, FM_OGF_RECV, FM_OCF_DISABLE_RECV, NULL, 0, 300);
	fm_send_cmd(fm, FM_OGF_DIAG, FM_OCF_ENABLE_SLIMBUS, &zero, 1, 300);
}

/* ---- V4L2 interface ---- */

static int fm_fops_open(struct file *file)
{
	struct qca_fm_dev *fm = fm_dev;
	int ret;

	if (!fm)
		return -ENODEV;
	mutex_lock(&fm->lock);
	if (fm->users > 0) {
		mutex_unlock(&fm->lock);
		return -EBUSY;
	}
	ret = fm_power_on(fm);
	if (ret) {
		mutex_unlock(&fm->lock);
		return ret;
	}
	fm->users++;
	mutex_unlock(&fm->lock);
	return 0;
}

static int fm_fops_release(struct file *file)
{
	struct qca_fm_dev *fm = fm_dev;

	if (!fm)
		return 0;
	mutex_lock(&fm->lock);
	if (fm->users > 0 && --fm->users == 0)
		fm_power_off(fm);
	mutex_unlock(&fm->lock);
	return 0;
}

static int fm_vidioc_querycap(struct file *file, void *fh,
			      struct v4l2_capability *cap)
{
	strlcpy(cap->driver, "qca-fm", sizeof(cap->driver));
	strlcpy(cap->card, "QCA WCN3990 FM Radio", sizeof(cap->card));
	strlcpy(cap->bus_info, "platform:hci_qca", sizeof(cap->bus_info));
	cap->device_caps = V4L2_CAP_RADIO | V4L2_CAP_TUNER;
	cap->capabilities = cap->device_caps | V4L2_CAP_DEVICE_CAPS;
	return 0;
}

static int fm_vidioc_g_tuner(struct file *file, void *fh,
			     struct v4l2_tuner *t)
{
	struct qca_fm_dev *fm = fm_dev;
	u8 stereo = 0;
	s8 rssi = 0;
	bool valid;

	if (!fm)
		return -ENODEV;
	if (t->index > 0)
		return -EINVAL;
	strlcpy(t->name, "FM", sizeof(t->name));
	t->type = V4L2_TUNER_RADIO;
	t->capability = V4L2_TUNER_CAP_LOW | V4L2_TUNER_CAP_STEREO;
	t->rangelow = FM_BAND_LOW_KHZ * 16;
	t->rangehigh = FM_BAND_HIGH_KHZ * 16;
	t->audmode = V4L2_TUNER_MODE_STEREO;

	spin_lock(&fm->slock);
	valid = fm->st_valid;
	if (valid) {
		stereo = fm->st.stereo_prg;
		rssi = fm->st.rssi;
	}
	spin_unlock(&fm->slock);

	t->signal = valid ? clamp((int)(rssi + 120) * 550, 0, 65535) : 0;
	t->rxsubchans = stereo ? (V4L2_TUNER_SUB_STEREO | V4L2_TUNER_SUB_MONO)
			       : V4L2_TUNER_SUB_MONO;
	t->afc = 0;
	return 0;
}

static int fm_vidioc_s_tuner(struct file *file, void *fh,
			     const struct v4l2_tuner *t)
{
	if (t->index > 0)
		return -EINVAL;
	return 0;
}

static int fm_vidioc_g_frequency(struct file *file, void *fh,
				 struct v4l2_frequency *f)
{
	struct qca_fm_dev *fm = fm_dev;

	if (!fm)
		return -ENODEV;
	f->tuner = 0;
	f->type = V4L2_TUNER_RADIO;
	mutex_lock(&fm->lock);
	f->frequency = fm->freq_khz * 16;
	mutex_unlock(&fm->lock);
	return 0;
}

static int fm_vidioc_s_frequency(struct file *file, void *fh,
				 const struct v4l2_frequency *f)
{
	struct qca_fm_dev *fm = fm_dev;
	u32 khz;
	int ret;

	if (!fm)
		return -ENODEV;
	if (f->type != V4L2_TUNER_RADIO)
		return -EINVAL;
	khz = f->frequency / 16;
	if (khz < FM_BAND_LOW_KHZ || khz > FM_BAND_HIGH_KHZ)
		return -EINVAL;
	mutex_lock(&fm->lock);
	if (fm->users > 0)
		ret = fm_tune(fm, khz);
	else
		ret = -EBADFD;
	mutex_unlock(&fm->lock);
	return ret;
}

static const struct v4l2_ioctl_ops fm_ioctl_ops = {
	.vidioc_querycap    = fm_vidioc_querycap,
	.vidioc_g_tuner     = fm_vidioc_g_tuner,
	.vidioc_s_tuner     = fm_vidioc_s_tuner,
	.vidioc_g_frequency = fm_vidioc_g_frequency,
	.vidioc_s_frequency = fm_vidioc_s_frequency,
};

static const struct v4l2_file_operations fm_fops = {
	.owner          = THIS_MODULE,
	.open           = fm_fops_open,
	.release        = fm_fops_release,
	.unlocked_ioctl = video_ioctl2,
#ifdef CONFIG_COMPAT
	.compat_ioctl32 = v4l2_compat_ioctl32,
#endif
};

static int __init qca_fm_init(void)
{
	struct qca_fm_dev *fm;
	int ret;

	fm = kzalloc(sizeof(*fm), GFP_KERNEL);
	if (!fm)
		return -ENOMEM;
	mutex_init(&fm->lock);
	spin_lock_init(&fm->slock);
	init_completion(&fm->cmd_done);
	init_completion(&fm->tune_done);
	fm->freq_khz = FM_BAND_LOW_KHZ;

	fm->vdev = video_device_alloc();
	if (!fm->vdev) {
		kfree(fm);
		return -ENOMEM;
	}
	fm->vdev->fops = &fm_fops;
	fm->vdev->ioctl_ops = &fm_ioctl_ops;
	fm->vdev->release = video_device_release;
	strlcpy(fm->vdev->name, "qca-fm", sizeof(fm->vdev->name));
	fm->vdev->v4l2_dev = &fm->v4l2_dev;
	fm->vdev->device_caps = V4L2_CAP_RADIO | V4L2_CAP_TUNER;

	/* v4l2_device_register(NULL, ...) requires the caller to fill in the
	 * name, otherwise it WARNs and returns -EINVAL and /dev/radio0 is
	 * never registered.
	 */
	strlcpy(fm->v4l2_dev.name, "qca-fm", sizeof(fm->v4l2_dev.name));

	ret = v4l2_device_register(NULL, &fm->v4l2_dev);
	if (ret) {
		pr_err("qca-fm: v4l2_device_register failed (%d)\n", ret);
		video_device_release(fm->vdev);
		kfree(fm);
		return ret;
	}
	ret = video_register_device(fm->vdev, VFL_TYPE_RADIO, -1);
	if (ret) {
		pr_err("qca-fm: video_register_device failed (%d)\n", ret);
		v4l2_device_unregister(&fm->v4l2_dev);
		video_device_release(fm->vdev);
		kfree(fm);
		return ret;
	}
	fm_dev = fm;
	pr_info("qca-fm: WCN3990 FM radio registered as /dev/radio0\n");
	return 0;
}

static void __exit qca_fm_exit(void)
{
	struct qca_fm_dev *fm = fm_dev;

	if (!fm)
		return;
	fm_dev = NULL;
	video_unregister_device(fm->vdev);
	v4l2_device_unregister(&fm->v4l2_dev);
	kfree(fm);
}

module_init(qca_fm_init);
module_exit(qca_fm_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Qualcomm WCN3990 FM radio over QCA Bluetooth UART");
