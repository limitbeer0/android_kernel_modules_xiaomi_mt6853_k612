/*
 * Copyright (C) 2019 MediaTek Inc.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#include "vpu_cfg.h"
#include <linux/types.h>
#include <linux/printk.h>
#include "vpu_power.h"
#include "vpu_debug.h"
#include "vpu_algo.h"
#include "vpu_cmd.h"
#include "vpu_hw.h"
#include <linux/pm_wakeup.h>
#include "apusys_power.h"

#include <soc/mediatek/cannon-iommu.h>
#include <linux/arm-smccc.h>
#include <linux/of.h>
#include <mtk_sip_svc.h>

/*
 * 6.12 port: the VPU power path calls the real APU power driver
 * (cannon_apu_power.ko, power/2.5/common/apu-driver.c, all EXPORT_SYMBOL):
 *
 *   apu_power_device_register() / apu_power_device_unregister()
 *   apu_device_power_on() / apu_device_power_suspend() / apu_device_power_off()
 *   apu_device_set_opp() / apusys_boost_value_to_opp()
 *
 * as the 4.14 driver did.  DVFS_USER ids come from apusys_power_user.h
 * (VPU0 + core index).  The VPU-side reference counting, delayed power-off
 * work and the VS_DOWN/VS_UP state machine below are unchanged.
 */
/*
 * Cannon's stock secure Reviser ABI (4.14 reviser/1.0/reviser_hw.c):
 * op 2 reads a control offset into a1; op 0 sets per-core boundary nibbles.
 * The standalone middleware has no Reviser platform power callback yet.
 * Restore only this VPU core, after APU power-on and before any DSP DMA.
 * Leave the other VPU cores, MDLA and EDMA untouched (0xf = no change).
 */
static int cannon_vpu_boundary_restore(struct vpu_device *vd)
{
	struct arm_smccc_res res;
	u32 offset, before, after, value;
	long status;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    vd->id < 0 || vd->id > 1)
		return -ENODEV;

	offset = 0x310 + vd->id * 4;
	arm_smccc_smc(MTK_SIP_APUSYS_CONTROL, 2, offset, 0, 0, 0, 0, 0, &res);
	status = (long)res.a0;
	if (status) {
		pr_err("cannon-reviser%d: read failed %ld\n", vd->id, status);
		return -EIO;
	}
	before = res.a1;
	after = before;
	if ((before & 3) != 3) {
		value = (0xffffffffU & ~(0xfU << (vd->id * 4))) |
			(3U << (vd->id * 4));
		arm_smccc_smc(MTK_SIP_APUSYS_CONTROL, 0, 0xffffffffU, value,
			      0xffffffffU, 0, 0, 0, &res);
		status = (long)res.a0;
		if (status) {
			pr_err("cannon-reviser%d: set failed %ld\n", vd->id, status);
			return -EIO;
		}
		arm_smccc_smc(MTK_SIP_APUSYS_CONTROL, 2, offset, 0, 0, 0, 0, 0, &res);
		status = (long)res.a0;
		after = res.a1;
	}
	pr_info("cannon-reviser%d: context=%#x before=%#x after=%#x status=%ld\n",
		vd->id, offset, before, after, status);
	return status || (after & 3) != 3 ? -EIO : 0;
}

int cannon_reviser_power_get(void);
void cannon_reviser_power_put(void);

static void vpu_pwr_off_locked(struct vpu_device *vd, int suspend);
static void vpu_pwr_wake_lock(struct vpu_device *vd);
static void vpu_pwr_wake_unlock(struct vpu_device *vd);

/* Get APUSYS DVFS User ID from VPU ID */
static inline int adu(int id)
{
	return (VPU0 + id);
}

static void vpu_pwr_off_timer(struct vpu_device *vd, unsigned long t)
{
	mod_delayed_work(vpu_drv->wq,
		&vd->pw_off_work,
		msecs_to_jiffies(t));
}

static void vpu_pwr_release(struct kref *ref)
{
	struct vpu_device *vd
		= container_of(ref, struct vpu_device, pw_ref);
	unsigned long t = (unsigned long)vd->pw_off_latency;

	if (!t)  /* t = 0: always on, return */
		return;

	if (t == 1)  /* t = 1: instant power off */
		t = 0;

	vpu_pwr_debug("%s: vpu%d: vpu_pwr_off_timer: %ld ms\n",
		__func__, vd->id, t);
	vpu_pwr_wake_unlock(vd);
	vpu_pwr_off_timer(vd, t /* ms */);
}

static void vpu_pwr_param(struct vpu_device *vd, uint8_t boost)
{
	uint8_t opp;

	if (boost == VPU_PWR_NO_BOOST)
		return;

	opp = apusys_boost_value_to_opp(adu(vd->id), boost);

	vpu_pwr_debug("%s: vpu%d: boost: %d, opp: %d\n",
		__func__, vd->id, boost, opp);

	apu_device_set_opp(adu(vd->id), opp);
	atomic_set(&vd->pw_boost, boost);
}

/**
 * vpu_pwr_get_locked() - acquire vpu power and increase power reference
 * @vd: vpu device
 * @boost: boost value: 0~100, given from vpu_request
 *
 * 1. vd->lock and vpu_cmd_lock() must be locked before calling this function
 * 2. Must paired with vpu_pwr_put_locked()
 */
int vpu_pwr_get_locked(struct vpu_device *vd, uint8_t boost)
{
	int ret = 0;

	if (vd->state == VS_REMOVING) {
		pr_debug("%s: vpu%d is going to be removed\n",
			__func__, vd->id);
		return -ENODEV;
	}

	cancel_delayed_work(&vd->pw_off_work);

	if (kref_get_unless_zero(&vd->pw_ref)) {
		vpu_pwr_debug("%s: vpu%d: ref: %d, boost: %d\n",
			__func__, vd->id, kref_read(&vd->pw_ref), boost);
		goto out;
	}

	if (vd->state == VS_DOWN) {
		vpu_pwr_debug("%s: vpu%d: apu_device_power_on\n",
			__func__, vd->id);
		ret = apu_device_power_on(adu(vd->id));
		if (ret) {
			pr_info("%s: vpu%d: apu_device_power_on(DVFS_USER %d) failed: %d (APU power device for this user not registered?)\n",
				__func__, vd->id, adu(vd->id), ret);
			goto err;
		}
		vd->state = VS_UP;
	}

	/*
	 * Verify whether the APU power cycle lost the IOMMU page-table base
	 * before the VPU starts walking it.
	 */
	if (!vd->cannon_reviser_held) {
		ret = cannon_reviser_power_get();
		if (ret)
			goto err_power;
		vd->cannon_reviser_held = true;
	}
	ret = cannon_vpu_boundary_restore(vd);
	if (!ret)
		ret = mtk_iommu_cannon_apu_restore(vd->dev);
	if (ret)
		goto err_reviser;

	ret = vpu_kbuf_alloc(vd);
	if (ret)
		goto err_reviser;

	kref_init(&vd->pw_ref);
	atomic_set(&vd->pw_boost, VPU_PWR_NO_BOOST);
	vpu_pwr_wake_lock(vd);
	vpu_pwr_debug("%s: vpu%d: ref: 1\n", __func__, vd->id);

out:
	vpu_pwr_param(vd, boost);
err:
	return ret;
err_reviser:
	if (vd->cannon_reviser_held) {
		cannon_reviser_power_put();
		vd->cannon_reviser_held = false;
	}
err_power:
	apu_device_power_off(adu(vd->id));
	vd->state = VS_DOWN;
	pr_err("cannon-vpu%d: native Reviser/IOVA setup failed %d\n", vd->id, ret);
	return ret;
}

/**
 * vpu_pwr_put_locked() - decrease power reference
 * @vd: vpu device
 * @boost: boost value to be restored
 *
 * 1. Must paired with vpu_pwr_get_locked()
 * 2. There's no need to acquire vd->lock or vpu_cmd_lock()
 *    since the power off is done asynchronously by
 *    vpu_pwr_off() when vd->pw_ref reaches zero,
 *    and kref_put() itself is atomic.
 */
void vpu_pwr_put_locked(struct vpu_device *vd, uint8_t boost)
{
	if (!kref_read(&vd->pw_ref)) {
		vpu_pwr_debug("%s: vpu%d: ref is already zero\n",
			__func__, vd->id);
		return;
	}
	vpu_pwr_debug("%s: vpu%d: ref: %d--\n",
		__func__, vd->id, vpu_pwr_cnt(vd));
	vpu_pwr_param(vd, boost);
	kref_put(&vd->pw_ref, vpu_pwr_release);
}

/**
 * vpu_pwr_up_locked() - unconditionally power up VPU
 * @vd: vpu device
 * @boost: boost value: 0~100, given from vpu_request
 * @off_timer: set power off timer (us), 0: always on
 *
 * vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
int vpu_pwr_up_locked(struct vpu_device *vd, uint8_t boost, uint32_t off_timer)
{
	int ret;
	uint64_t pol;

	ret = vpu_pwr_get_locked(vd, boost);
	if (ret)
		return ret;

	if (off_timer) {
		pol = vd->pw_off_latency;
		vd->pw_off_latency = off_timer;
		/* No need to restore boost for unconditionally power up */
		vpu_pwr_put_locked_nb(vd);
		vd->pw_off_latency = pol;
	}

	vpu_pwr_debug("%s: powered up %d\n", __func__, ret);
	return 0;
}

/**
 * vpu_pwr_down_ext_locked() - unconditionally power down VPU
 * @vd: vpu device
 * @suspend: 0: normal power off flow, 1: suspend power off flow
 * vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
static void vpu_pwr_down_ext_locked(struct vpu_device *vd, int suspend)
{
	if (kref_read(&vd->pw_ref))
		vpu_pwr_wake_unlock(vd);

	refcount_set(&vd->pw_ref.refcount, 0);
	cancel_delayed_work(&vd->pw_off_work);
	vpu_pwr_off_locked(vd, suspend);
	vpu_pwr_debug("%s: vpu%d: powered down(%d)\n",
		__func__, vd->id, suspend);
}

/**
 * vpu_pwr_down_locked() - unconditionally power down VPU
 * @vd: vpu device
 *
 * vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
void vpu_pwr_down_locked(struct vpu_device *vd)
{
	vpu_pwr_down_ext_locked(vd, /* suspend */ 0);
}

/**
 * vpu_pwr_suspend_locked() - power down VPU when suspend
 * @vd: vpu device
 *
 * vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
void vpu_pwr_suspend_locked(struct vpu_device *vd)
{
	vpu_pwr_down_ext_locked(vd, /* suspend */ 1);
}

/**
 * vpu_pwr_up() - unconditionally power up VPU
 * @vd: vpu device
 * @boost: boost value: 0~100, given from vpu_request
 * @off_timer: set power off timer (us), 0: always on
 *
 */
int vpu_pwr_up(struct vpu_device *vd, uint8_t boost, uint32_t off_timer)
{
	int ret;

	vpu_cmd_lock_all(vd);
	ret = vpu_pwr_up_locked(vd, boost, off_timer);
	vpu_cmd_unlock_all(vd);
	return ret;
}

/**
 * vpu_pwr_down() - unconditionally power down VPU
 * @vd: vpu device
 *
 */
void vpu_pwr_down(struct vpu_device *vd)
{
	vpu_cmd_lock_all(vd);
	vpu_pwr_down_locked(vd);
	vpu_cmd_unlock_all(vd);
}

static void vpu_pwr_off_locked(struct vpu_device *vd, int suspend)
{
	int ret;
	int adu_id = adu(vd->id);

	vpu_cmd_clear(vd);
	/*
	 * Keep the kernel-lib (kbuf) iova mapping across power cycles:
	 * every unmap/remap churns the iommu page table and its secure
	 * (type2) sync, and the vpu port then walks stale translations
	 * for the whole segment.  main-prog/reset-vector, which are mapped
	 * exactly once, never fault; mirror that lifetime here and let
	 * vpu_exit_dev_mem() release it.
	 */
	vpu_met_pm_put(vd);

	if (vd->state <= VS_DOWN) {
		vpu_pwr_debug("%s: vpu%d: already off: %d\n",
			__func__, vd->id, vd->state);
		return;
	}

	if (vpu_xos_wait_idle(vd))
		pr_debug("%s: vpu%d: not in idle state\n", __func__, vd->id);

	vpu_pwr_debug("%s: vpu%d: apu_device_power_suspend(%d, %d)\n",
		__func__, vd->id, adu_id, suspend);

	if (vd->cannon_reviser_held) {
		cannon_reviser_power_put();
		vd->cannon_reviser_held = false;
	}
	ret = apu_device_power_suspend(adu_id, suspend);
	if (ret)
		vpu_pwr_debug("%s: vpu%d: apu_device_power_suspend(%d, %d): failed: %d\n",
			__func__, vd->id, adu_id, suspend, ret);

	vd->state = VS_DOWN;

	/* Unlock xos_lock, in case the the lock is still hold by us.
	 * Other xos_lock requesters will get -EAGAIN at VS_DOWN state.
	 */
	vpu_xos_unlock(vd);
}

/**
 * vpu_pwr_off() - worker function of delayed power off
 * @vd: vpu device
 *
 */
static void vpu_pwr_off(struct work_struct *work)
{
	struct vpu_device *vd
		= container_of(work, struct vpu_device, pw_off_work.work);

	vpu_pwr_down(vd);
	wake_up_interruptible(&vd->pw_wait);
}

static void vpu_pwr_wake_lock(struct vpu_device *vd)
{
#ifdef CONFIG_PM_SLEEP
	/* 6.12: wakeup source is an opaque pointer registered through
	 * wakeup_source_register().
	 */
	__pm_stay_awake(vd->pw_wake_lock);
#endif
}

static void vpu_pwr_wake_unlock(struct vpu_device *vd)
{
#ifdef CONFIG_PM_SLEEP
	__pm_relax(vd->pw_wake_lock);
#endif
}

static void vpu_pwr_wake_init(struct vpu_device *vd)
{
#ifdef CONFIG_PM_SLEEP
	vd->pw_wake_lock = wakeup_source_register(NULL, vd->name);
#endif
}

int vpu_init_dev_pwr(struct platform_device *pdev, struct vpu_device *vd)
{
	int ret = 0;

	INIT_DELAYED_WORK(&vd->pw_off_work, vpu_pwr_off);
	init_waitqueue_head(&vd->pw_wait);
	vd->pw_off_latency = VPU_PWR_OFF_LATENCY;
	refcount_set(&vd->pw_ref.refcount, 0);

	vpu_drv_debug("%s: vpu%d: apu_power_device_register call\n",
		__func__, vd->id);

	ret = apu_power_device_register(adu(vd->id), pdev);

	if (ret)
		dev_info(&pdev->dev, "%s: apu_power_device_register(VPU%d) failed: %d, VPU has no APU power domain\n",
			__func__, vd->id, ret);

	vpu_pwr_wake_init(vd);

	return ret;
}

void vpu_exit_dev_pwr(struct platform_device *pdev, struct vpu_device *vd)
{
	cancel_delayed_work(&vd->pw_off_work);
	apu_device_power_off(adu(vd->id));
	apu_power_device_unregister(adu(vd->id));
#ifdef CONFIG_PM_SLEEP
	/* 6.12: the embedded wakeup source was replaced by a registered one */
	wakeup_source_unregister(vd->pw_wake_lock);
	vd->pw_wake_lock = NULL;
#endif
}

