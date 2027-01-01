from pathlib import Path
import subprocess, shutil, sys

repo = Path("/mnt/d/os-system/LinuxViolet")
kernel = Path("/root/lineageos-src/kernel/xiaomi/sm6150")
fm_repo = repo / "kernel/fm/qca-fm.c"
fm_kernel = kernel / "drivers/media/radio/qca-fm.c"
hci = kernel / "drivers/bluetooth/hci_qca.c"

f = fm_repo.read_text()
old = "\tif (evt == FM_EV_CMD_COMPLETE && plen >= 3) {\n\t\tu16 op = d[3] | (d[4] << 8);\n\t\tint status = plen >= 4 ? d[5] : 0;\n"
new = "\t/* num_cmd + opcode[2] + status: four payload bytes minimum. */\n\tif (evt == FM_EV_CMD_COMPLETE && plen >= 4) {\n\t\tu16 op = d[3] | (d[4] << 8);\n\t\tint status = d[5];\n"
assert old in f, "CMD_COMPLETE parser did not match"
f = f.replace(old, new, 1)

old = """static void fm_wake(struct qca_fm_dev *fm)
{
\tqca_fm_hci_send(FM_IBS_WAKE_IND, NULL, 0);
\tfm->last_tx = jiffies;
\tmsleep(15);
}
"""
new = """static int fm_wake(struct qca_fm_dev *fm)
{
\tint ret;

\tret = qca_fm_hci_send(FM_IBS_WAKE_IND, NULL, 0);
\tif (ret)
\t\treturn ret;

\tfm->last_tx = jiffies;
\tmsleep(15);
\treturn 0;
}
"""
assert old in f, "fm_wake did not match"
f = f.replace(old, new, 1)

start = f.index("static int fm_send_cmd(")
end = f.index("\nstatic int fm_tune(", start)
new_func = """static int fm_send_cmd(struct qca_fm_dev *fm, u8 ogf, u8 ocf,
\t\t       const void *params, u8 plen, int timeout_ms)
{
\tu8 buf[3 + 16];
\tu16 op = ((u16)ogf << 10) | (ocf & 0x3ff);
\tint ret, status;

\tif (plen > sizeof(buf) - 3 || (plen && !params))
\t\treturn -EINVAL;
\tbuf[0] = op & 0xff;
\tbuf[1] = op >> 8;
\tbuf[2] = plen;
\tif (plen)
\t\tmemcpy(buf + 3, params, plen);

\tif (!fm->last_tx ||
\t    time_after(jiffies, fm->last_tx +
\t\t       msecs_to_jiffies(FM_IDLE_WAKE_MS))) {
\t\tret = fm_wake(fm);
\t\tif (ret)
\t\t\treturn ret;
\t}

\t/* Arm the waiter before sending; do not erase a fast completion. */
\treinit_completion(&fm->cmd_done);
\tspin_lock_bh(&fm->slock);
\tfm->wait_opcode = op;
\tfm->cmd_status = -1;
\tfm->wait_cmd = true;
\tspin_unlock_bh(&fm->slock);

\tret = qca_fm_hci_send(FM_HCI_CMD_PKT, buf, 3 + plen);
\tif (ret) {
\t\tspin_lock_bh(&fm->slock);
\t\tfm->wait_cmd = false;
\t\tspin_unlock_bh(&fm->slock);
\t\treturn ret;
\t}
\tfm->last_tx = jiffies;

\tret = fm_wait(&fm->cmd_done, timeout_ms);
\tif (ret == -ETIMEDOUT) {
\t\t/* A sleeping FM core buffers the command until IBS wake. */
\t\tret = fm_wake(fm);
\t\tif (!ret)
\t\t\tret = fm_wait(&fm->cmd_done, timeout_ms);
\t}

\tspin_lock_bh(&fm->slock);
\tstatus = fm->cmd_status;
\tfm->wait_cmd = false;
\tspin_unlock_bh(&fm->slock);

\tif (ret)
\t\treturn ret;
\treturn status == 0 ? 0 : -EIO;
}
"""
f = f[:start] + new_func + f[end:]

old = """\tif (ret == -ETIMEDOUT) {
\t\tfm_wake(fm);
\t\tret = fm_wait(&fm->tune_done, FM_TUNE_TIMEOUT_MS);
\t}
"""
new = """\tif (ret == -ETIMEDOUT) {
\t\tret = fm_wake(fm);
\t\tif (!ret)
\t\t\tret = fm_wait(&fm->tune_done, FM_TUNE_TIMEOUT_MS);
\t}
"""
assert old in f, "fm_tune wake block did not match"
f = f.replace(old, new, 1)

old = """\tf->frequency = fm->freq_khz * 16;
\treturn 0;
}
"""
new = """\tmutex_lock(&fm->lock);
\tf->frequency = fm->freq_khz * 16;
\tmutex_unlock(&fm->lock);
\treturn 0;
}
"""
assert old in f, "G_FREQUENCY block did not match"
f = f.replace(old, new, 1)

fm_repo.write_text(f)
fm_kernel.parent.mkdir(parents=True, exist_ok=True)
shutil.copy2(fm_repo, fm_kernel)

b = hci.read_text()
if "#include <linux/mutex.h>" not in b:
    b = b.replace("#include <linux/kernel.h>\n", "#include <linux/kernel.h>\n#include <linux/mutex.h>\n", 1)

old = "/* Initialize protocol */\nstatic struct hci_uart *qca_fm_hu;\n"
new = "/* Initialize protocol */\n#ifdef CONFIG_RADIO_QCA_FM\nstatic struct hci_uart *qca_fm_hu;\nstatic DEFINE_MUTEX(qca_fm_hu_lock);\n#endif\n"
assert old in b, "qca_fm_hu declaration did not match"
b = b.replace(old, new, 1)

old = "\thu->priv = qca;\n\tqca_fm_hu = hu;\n"
new = "\thu->priv = qca;\n#ifdef CONFIG_RADIO_QCA_FM\n\tmutex_lock(&qca_fm_hu_lock);\n\tqca_fm_hu = hu;\n\tmutex_unlock(&qca_fm_hu_lock);\n#endif\n"
assert old in b, "qca_open assignment did not match"
b = b.replace(old, new, 1)

old = """\tBT_DBG("hu %p qca close", hu);

\tspin_lock(&qca->hci_ibs_lock);
"""
new = """\tBT_DBG("hu %p qca close", hu);

#ifdef CONFIG_RADIO_QCA_FM
\tmutex_lock(&qca_fm_hu_lock);
\tif (qca_fm_hu == hu)
\t\tqca_fm_hu = NULL;
\tmutex_unlock(&qca_fm_hu_lock);
#endif

\tspin_lock(&qca->hci_ibs_lock);
"""
assert old in b, "qca_close start did not match"
b = b.replace(old, new, 1)

old = """\tdestroy_workqueue(qca->workqueue);
\tif (qca_fm_hu == hu)
\t\tqca_fm_hu = NULL;
\tqca->hu = NULL;
"""
new = """\tdestroy_workqueue(qca->workqueue);
\tqca->hu = NULL;
"""
assert old in b, "qca_close cleanup did not match"
b = b.replace(old, new, 1)

start = b.index("int qca_fm_hci_send(")
end = b.index("\nEXPORT_SYMBOL_GPL(qca_fm_hci_send);", start)
new_send = """int qca_fm_hci_send(u8 pkt_type, const void *data, int len)
{
\tstruct hci_uart *hu;
\tstruct sk_buff *skb;
\tint ret;

\tif (len < 0 || len > 260 || (len && !data))
\t\treturn -EINVAL;

\tmutex_lock(&qca_fm_hu_lock);
\thu = qca_fm_hu;
\tif (!hu || !hu->hdev) {
\t\tret = -ENODEV;
\t\tgoto out_unlock;
\t}

\tskb = bt_skb_alloc(len, GFP_KERNEL);
\tif (!skb) {
\t\tret = -ENOMEM;
\t\tgoto out_unlock;
\t}
\thci_skb_pkt_type(skb) = pkt_type;
\tif (len)
\t\tskb_put_data(skb, data, len);

\tret = qca_enqueue_and_send(hu->hdev, skb);
\tif (ret)
\t\tkfree_skb(skb);

out_unlock:
\tmutex_unlock(&qca_fm_hu_lock);
\treturn ret;
}"""
b = b[:start] + new_send + b[end:]

old = "\t.init_speed\t= 0,\n\t.oper_speed\t= 0,\n"
new = "\t.init_speed\t= 115200,\n\t.oper_speed\t= 3000000,\n"
assert old in b, "QCA UART speed override not found"
b = b.replace(old, new, 1)
hci.write_text(b)

# Refresh the portable patch from the actual kernel-tree delta, keeping only FM integration files.
res = subprocess.run(
    ["git", "-C", str(kernel), "diff", "HEAD", "--",
     "drivers/bluetooth/hci_qca.c", "drivers/media/radio/Kconfig",
     "drivers/media/radio/Makefile"],
    check=True, stdout=subprocess.PIPE, text=True
)
(repo / "kernel/fm/kernel-fm.patch").write_text(res.stdout)
print("FM1_SOURCE_PATCHED")
print("FM_SOURCE", fm_repo)
print("KERNEL_SOURCE", fm_kernel)
print("PATCH_BYTES", len(res.stdout))
