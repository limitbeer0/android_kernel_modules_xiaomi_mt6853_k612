// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 * Cannon WMT/STP Bluetooth transport. Keep MT6853's userspace HCI ABI
 * without the legacy procfs debugger or platform-specific register reads.
 */
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/pm_wakeup.h>
#include <linux/poll.h>
#include <linux/uio.h>
#include <linux/uaccess.h>
#include "wmt_exp.h"
#include "stp_exp.h"

#define BT_IOC_MAGIC 0xb0
#define BT_FW_ASSERT	_IOW(BT_IOC_MAGIC, 0, int)
#define BT_SET_PSM	_IOW(BT_IOC_MAGIC, 1, bool)
#define BT_HW_VER	_IOR(BT_IOC_MAGIC, 2, void *)
#define BT_FW_VER	_IOR(BT_IOC_MAGIC, 3, void *)
#define BT_HOST_DEBUG	_IOW(BT_IOC_MAGIC, 4, void *)

static atomic_t opened = ATOMIC_INIT(0);
static DEFINE_MUTEX(rx_lock);
static DEFINE_MUTEX(tx_lock);
static DECLARE_WAIT_QUEUE_HEAD(rx_wait);
static struct wakeup_source *bt_ws;
static u8 rx_buf[2048], tx_buf[2048];

/* On whole-chip reset, deliver one HCI Hardware Error, even for short reads.
 * A new open creates a fresh STP session after the stack closes this one.
 */
static const u8 hw_error[] = { 0x04, 0x10, 0x01, 0x00 };
enum { BT_ACTIVE = -2, BT_RESETTING = -1 };
static atomic_t reset_pos = ATOMIC_INIT(BT_ACTIVE);

static void bt_rx_ready(void)
{
	/* STP may release its wake lock before the HAL thread runs. */
	__pm_wakeup_event(bt_ws, 100);
	wake_up_interruptible(&rx_wait);
}

static void bt_reset(ENUM_WMTDRV_TYPE_T src, ENUM_WMTDRV_TYPE_T dst,
		     ENUM_WMTMSG_TYPE_T type, PVOID buf, UINT32 size)
{
	ENUM_WMTRSTMSG_TYPE_T msg;

	if (src != WMTDRV_TYPE_WMT || dst != WMTDRV_TYPE_BT ||
	    type != WMTMSG_TYPE_RESET || !buf || size != sizeof(msg))
		return;
	memcpy(&msg, buf, sizeof(msg));
	if (msg == WMTRSTMSG_RESET_START) {
		atomic_set(&reset_pos, BT_RESETTING);
	} else if (msg == WMTRSTMSG_RESET_END || msg == WMTRSTMSG_RESET_END_FAIL) {
		atomic_set(&reset_pos, 0);
		bt_rx_ready();
	}
}

static bool bt_readable(void)
{
	int pos = atomic_read(&reset_pos);

	if (pos == BT_ACTIVE)
		return !mtk_wcn_stp_is_rxqueue_empty(BT_TASK_INDX);
	return pos >= 0 && pos < sizeof(hw_error);
}

static __poll_t bt_poll(struct file *file, poll_table *wait)
{
	__poll_t mask = EPOLLOUT | EPOLLWRNORM;

	poll_wait(file, &rx_wait, wait);
	if (bt_readable())
		mask |= EPOLLIN | EPOLLRDNORM;
	return mask;
}

static ssize_t bt_read(struct file *file, char __user *buf, size_t len, loff_t *off)
{
	int pos, ret;

	if (!len)
		return 0;
	if (mutex_lock_interruptible(&rx_lock))
		return -ERESTARTSYS;
	len = min(len, sizeof(rx_buf));
	for (;;) {
		pos = atomic_read(&reset_pos);
		if (pos >= 0 && pos < sizeof(hw_error)) {
			ret = min(len, sizeof(hw_error) - pos);
			if (copy_to_user(buf, hw_error + pos, ret))
				ret = -EFAULT;
			else
				atomic_cmpxchg(&reset_pos, pos, pos + ret);
			break;
		}
		if (pos == BT_ACTIVE) {
			ret = mtk_wcn_stp_receive_data(rx_buf, len, BT_TASK_INDX);
			if (ret > 0 && copy_to_user(buf, rx_buf, ret))
				ret = -EFAULT;
			if (ret)
				break;
		}
		if (file->f_flags & O_NONBLOCK) {
			ret = -EAGAIN;
			break;
		}
		ret = wait_event_interruptible(rx_wait, bt_readable());
		if (ret)
			break;
	}
	mutex_unlock(&rx_lock);
	return ret;
}

/* HCI packet type and payload may arrive in separate iovecs. */
static ssize_t bt_write_iter(struct kiocb *iocb, struct iov_iter *from)
{
	size_t len = iov_iter_count(from);
	int ret;

	if (!len)
		return 0;
	if (len > sizeof(tx_buf))
		return -EINVAL;
	if (mutex_lock_interruptible(&tx_lock))
		return -ERESTARTSYS;
	if (atomic_read(&reset_pos) != BT_ACTIVE)
		ret = -EIO;
	else if (!copy_from_iter_full(tx_buf, len, from))
		ret = -EFAULT;
	else {
		ret = mtk_wcn_stp_send_data(tx_buf, len, BT_TASK_INDX);
		if (!ret)
			ret = -EAGAIN;
	}
	mutex_unlock(&tx_lock);
	return ret;
}

static long bt_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	u32 ver;
	struct {
		u32 id, value;
		char desc[24];
	} info;

	switch (cmd) {
	case BT_FW_ASSERT:
		return mtk_wcn_wmt_assert(WMTDRV_TYPE_BT, arg & 0xffff) ? 0 : -EBUSY;
	case BT_SET_PSM:
		return mtk_wcn_wmt_psm_ctrl(!!arg);
	case BT_HW_VER:
		ver = mtk_wcn_wmt_ic_info_get(WMTCHIN_HWVER);
		break;
	case BT_FW_VER:
		ver = mtk_wcn_wmt_ic_info_get(WMTCHIN_FWVER);
		break;
	case BT_HOST_DEBUG:
		if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
			return -EFAULT;
		pr_debug("stpbt: host info %u = %u\n", info.id, info.value);
		return 0;
	default:
		return -ENOTTY;
	}
	return put_user(ver, (u32 __user *)arg);
}

#ifdef CONFIG_COMPAT
static long bt_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	/* The original HAL encoded pointer width rather than payload size. */
	switch (cmd) {
	case _IOR(BT_IOC_MAGIC, 2, compat_uptr_t):
		cmd = BT_HW_VER;
		break;
	case _IOR(BT_IOC_MAGIC, 3, compat_uptr_t):
		cmd = BT_FW_VER;
		break;
	case _IOW(BT_IOC_MAGIC, 4, compat_uptr_t):
		cmd = BT_HOST_DEBUG;
		break;
	default:
		return bt_ioctl(file, cmd, arg);
	}
	return bt_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static int bt_open(struct inode *inode, struct file *file)
{
	int ret = -EIO;

	if (atomic_cmpxchg(&opened, 0, 1))
		return -EBUSY;
	if (!mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT))
		goto clear;
	if (!mtk_wcn_stp_is_ready())
		goto power_off;
	mtk_wcn_stp_set_bluez(0);
	atomic_set(&reset_pos, BT_ACTIVE);
	ret = mtk_wcn_stp_register_event_cb(BT_TASK_INDX, bt_rx_ready);
	if (ret)
		goto power_off;
	/* WMT returns a boolean here, while STP above returns zero on success. */
	if (!mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, bt_reset)) {
		mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
		ret = -EIO;
		goto power_off;
	}
	pr_info("stpbt: WMT Bluetooth ready\n");
	return stream_open(inode, file);

power_off:
	mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT);
clear:
	atomic_set(&opened, 0);
	pr_err("stpbt: WMT startup failed (%d)\n", ret);
	return ret;
}

static int bt_release(struct inode *inode, struct file *file)
{
	mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_BT);
	mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
	if (!mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT))
		pr_warn("stpbt: WMT power off failed\n");
	atomic_set(&opened, 0);
	return 0;
}

static const struct file_operations bt_fops = {
	.owner = THIS_MODULE,
	.open = bt_open,
	.release = bt_release,
	.read = bt_read,
	.write_iter = bt_write_iter,
	.unlocked_ioctl = bt_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = bt_compat_ioctl,
#endif
	.poll = bt_poll,
};

static struct miscdevice stpbt = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "stpbt",
	.fops = &bt_fops,
};

static int __init stpbt_init(void)
{
	int ret;

	bt_ws = wakeup_source_register(NULL, "stpbt");
	if (!bt_ws)
		return -ENOMEM;
	ret = misc_register(&stpbt);
	if (ret)
		wakeup_source_unregister(bt_ws);
	return ret;
}

static void __exit stpbt_exit(void)
{
	misc_deregister(&stpbt);
	wakeup_source_unregister(bt_ws);
}

module_init(stpbt_init);
module_exit(stpbt_exit);
MODULE_DESCRIPTION("Cannon MT6853 WMT/STP Bluetooth transport");
MODULE_LICENSE("GPL");
