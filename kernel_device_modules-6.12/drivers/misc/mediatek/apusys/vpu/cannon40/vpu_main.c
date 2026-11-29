/*
 * Copyright (C) 2016 MediaTek Inc.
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

#include <linux/types.h>
#include <linux/interrupt.h>
#include <linux/device.h>
#include <linux/cdev.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/printk.h>
#include <linux/uaccess.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/ktime.h>
#include <linux/timekeeping.h>

/* internal headers */
#include "vpu_cfg.h"
#include "vpu_power.h"
#include "vpu_cmd.h"
#include "vpu_cmn.h"
#include "vpu_mem.h"
#include "vpu_algo.h"
#include "vpu_debug.h"
#include "vpu_trace.h"
#include "vpu_ioctl.h"
#include "vpu_hw.h"

/*
 * 6.12 port notes:
 * - <linux/remoteproc.h> / "remoteproc_internal.h" removed: VPU_REMOTE_PROC is
 *   0 in vpu_cfg.h and the 6.12 vendor module tree does not carry the MTK
 *   private remoteproc helpers; vpu_alloc()/vpu_free() keep the plain kzalloc
 *   path.
 * - "apusys_power.h" is not pulled in: only apusys_power_check() is called,
 *   everything else goes through the local back-end in vpu_power.c so this
 *   driver only depends on apusys_register_device()/apusys_unregister_device()
 *   (same module once merged into cannon_apusys_mdw) and apusys_power_check()
 *   (already EXPORT_SYMBOL'ed by cannon_apu_power).
 * - "apusys_core.h" is not included on purpose: its static apusys_init_func[]
 *   table references every other apusys module's init symbol, which do not
 *   exist in this standalone build.  Mirror the apusys_core_info / vpu_init()
 *   / vpu_exit() ABI locally instead; it is exactly what the 6.12 midware
 *   init/exit tables expect once the object set is merged.
 * - "vpu_met.h" / "vpu_tag.h" removed (trimmed, see vpu40_diag.h).
 */
struct apusys_core_info {
	struct dentry *dbg_root;
};

extern bool apusys_power_check(void);

int vpu_init(struct apusys_core_info *info);
void vpu_exit(void);

static int vpu_suspend(struct vpu_device *vd);
static int vpu_resume(struct vpu_device *vd);

/* handle different user query */
static int vpu_ucmd_handle(struct vpu_device *vd,
			   struct apusys_usercmd_hnd *ucmd)
{
	int ret = 0;
	struct __vpu_algo *alg = NULL;
	struct list_head *ptr = NULL;
	struct list_head *tmp = NULL;
	struct vpu_uget_algo *palg_cmd = NULL;

	/*
	 * 6.12 ABI: struct apusys_usercmd_hnd still carries iova, but user
	 * commands (e.g. VPU_UCMD_GET_ALGO) are not required to be iova backed
	 * anymore; the vendor 4.5 driver dropped the iova check as well.
	 */
	if (!ucmd->kva || !ucmd->size) {
		vpu_cmd_debug("%s: invalid argument(0x%llx/%u)\n",
			      __func__,
			      (uint64_t)ucmd->kva,
			      ucmd->size);
		return -EINVAL;
	}

	/* Handling VPU_UCMD_GET_ALGO */
	if (VPU_UCMD_CHECK(ucmd->kva, GET_ALGO)) {
		/* casting user cmd as struct vpu_uget_algo */
		palg_cmd = (struct vpu_uget_algo *)ucmd->kva;
		mutex_lock(&vpu_drv->lock);
		/* looping each vpu_device for this algo */
		list_for_each_safe(ptr, tmp, &vpu_drv->devs) {
			vd = list_entry(ptr, struct vpu_device, list);
			/* Normal Algo */
			alg = vd->aln.ops->get(&vd->aln, palg_cmd->name, NULL);
			if (alg) {
				vd->aln.ops->put(alg);
				goto next;
			}
			/* Preload Algo */
			alg = vd->alp.ops->get(&vd->alp, palg_cmd->name, NULL);
			if (alg) {
				vd->alp.ops->put(alg);
				goto next;
			}
			vpu_cmd_debug("%s: vpu%d: algo \"%s\" was not found\n",
				__func__, vd->id, palg_cmd->name);
			ret = -ENOENT;
next:
			if (ret)
				break;
		}
		mutex_unlock(&vpu_drv->lock);
	} else {
		vpu_cmd_debug("%s: unknown user cmd: 0x%x\n",
			      __func__, *(uint32_t *)ucmd->kva);
		ret = -EINVAL;
	}

	return ret;
}

static int vpu_req_check(struct apusys_cmd_handle *cmd)
{
	uint64_t mask = 0;
	int ret = 0;
	struct apusys_cmdbuf *cmd_buf;
	struct vpu_request *req;

	/* 6.12 ABI: apusys_device.h replaced struct apusys_cmd_hnd
	 * (kva/iova/size/cmd_id/boost_val) with struct apusys_cmd_handle, which
	 * describes the subcommand through an array of struct apusys_cmdbuf.
	 * VPU 4.0 always submits exactly one cmdbuf holding a vpu_request.
	 */
	if (cmd->num_cmdbufs != 1) {
		pr_debug("%s: invalid number %u of cmdbufs\n",
			__func__, cmd->num_cmdbufs);
		return -EINVAL;
	}

	cmd_buf = &cmd->cmdbufs[0];
	if (!cmd_buf->kva) {
		pr_debug("%s: invalid kva of vpu request\n", __func__);
		return -EINVAL;
	}

	if (cmd_buf->size != sizeof(struct vpu_request)) {
		pr_debug("%s: invalid size of vpu request\n", __func__);
		return -EINVAL;
	}

	req = (struct vpu_request *)cmd_buf->kva;

	mask = ~(VPU_REQ_F_ALG_RELOAD |
			VPU_REQ_F_ALG_CUSTOM |
			VPU_REQ_F_ALG_PRELOAD |
			VPU_REQ_F_PREEMPT_TEST);

	if (req->flags & mask) {
		pr_debug("%s: invalid flags 0x%llx of vpu request\n",
			__func__, req->flags);
		return -EINVAL;
	}

	if (req->buffer_count > VPU_MAX_NUM_PORTS) {
		pr_debug("%s: invalid buffer_count 0x%x of vpu request\n",
			__func__, req->buffer_count);
		return -EINVAL;
	}

	return ret;
}


int vpu_send_cmd_rt(int op, void *hnd, struct apusys_device *adev)
{
	int ret = 0;
	struct vpu_device *vd;
	struct vpu_request *req;
	struct apusys_cmd_handle *cmd;

	vd = (struct vpu_device *)adev->private;

	switch (op) {
	case APUSYS_CMD_POWERON:
	case APUSYS_CMD_POWERDOWN:
	case APUSYS_CMD_FIRMWARE:
	case APUSYS_CMD_USER:
		vpu_cmd_debug("%s: vpu%d: operation not allowed: %d\n",
			      __func__, vd->id, op);
		return -EACCES;
	case APUSYS_CMD_RESUME:
	case APUSYS_CMD_SUSPEND:
		return 0;
	case APUSYS_CMD_EXECUTE:
		cmd = (struct apusys_cmd_handle *)hnd;
		if (vpu_req_check(cmd))
			return -EINVAL;

		req = (struct vpu_request *)cmd->cmdbufs[0].kva;
		vpu_trace_begin("vpu_%d|%s|cmd execute kid: 0x%08llx",
			vd->id, __func__, cmd->kid);
		vpu_cmd_debug("%s: vpu%d: EXECUTE, kva: %p kid: 0x%llx subcmd_idx: 0x%x\n",
			__func__, vd->id, cmd->cmdbufs[0].kva,
			cmd->kid, cmd->subcmd_idx);

		/* overwrite vpu_req->boost from apusys_cmd */
		req->power_param.boost_value = cmd->boost;
		VPU_REQ_FLAG_SET(req, ALG_PRELOAD);
		ret = vpu_preempt(vd, req);
		vpu_trace_end("vpu_%d|%s|cmd execute kid: 0x%08llx",
			vd->id, __func__, cmd->kid);
		/* report vpu_req exe time to apusy_cmd */
		cmd->ip_time = req->busy_time / 1000;
		return ret;
	/*
	 * 6.12 ABI: struct apusys_preempt_hnd was dropped from
	 * apusys_device.h, so a preemption request can no longer hand the new
	 * command to the device here.  The RT device executes the new command
	 * through APUSYS_CMD_EXECUTE, matching the vendor 4.5 driver.
	 */
	case APUSYS_CMD_PREEMPT:
		vpu_cmd_debug("%s: vpu%d: preempt is scheduled via EXECUTE\n",
			      __func__, vd->id);
		return -EACCES;
	default:
		vpu_cmd_debug("%s: vpu%d: unknown command: %d\n",
			      __func__, vd->id, op);
		break;
	}

	return -EINVAL;
}


/* interface to APUSYS */
int vpu_send_cmd(int op, void *hnd, struct apusys_device *adev)
{
	int ret = 0;
	struct vpu_device *vd;
	struct vpu_request *req;
	struct apusys_power_hnd *pw;
	struct apusys_usercmd_hnd *ucmd;
	struct apusys_cmd_handle *cmd;

	vd = (struct vpu_device *)adev->private;

	switch (op) {
	case APUSYS_CMD_POWERON:
		pw = (struct apusys_power_hnd *)hnd;
		vpu_cmd_debug("%s: vpu%d: POWERON, boost: %d, opp: %d, timeout: %d\n",
			      __func__, vd->id,
			      pw->boost_val, pw->opp, pw->timeout);
		return vpu_pwr_up(vd, pw->boost_val,
			(pw->timeout ? vd->pw_off_latency : 0));
	case APUSYS_CMD_POWERDOWN:
		vpu_cmd_debug("%s: vpu%d: POWERDOWN\n",
			      __func__, vd->id);
		vpu_pwr_down(vd);
		return 0;
	case APUSYS_CMD_RESUME:
		vpu_cmd_debug("%s: vpu%d: RESUME\n",
			      __func__, vd->id);
		return vpu_resume(vd);
	case APUSYS_CMD_SUSPEND:
		vpu_cmd_debug("%s: vpu%d: SUSPEND\n",
			      __func__, vd->id);
		return vpu_suspend(vd);
	case APUSYS_CMD_EXECUTE:
		cmd = (struct apusys_cmd_handle *)hnd;
		if (vpu_req_check(cmd))
			return -EINVAL;

		req = (struct vpu_request *)cmd->cmdbufs[0].kva;
		vpu_trace_begin("vpu_%d|%s|cmd execute kid: 0x%08llx",
			vd->id, __func__, cmd->kid);
		vpu_cmd_debug("%s: vpu%d: EXECUTE, kva: %p kid: 0x%llx subcmd_idx: 0x%x\n",
			__func__, vd->id, cmd->cmdbufs[0].kva,
			cmd->kid, cmd->subcmd_idx);

		req->prio = 0;
		/* overwrite vpu_req->boost from apusys_cmd */
		req->power_param.boost_value = cmd->boost;
		if (VPU_REQ_FLAG_TST(req, ALG_PRELOAD))
			ret = vpu_preempt(vd, req);
		else
			ret = vpu_execute(vd, req);
		vpu_trace_end("vpu_%d|%s|cmd execute kid: 0x%08llx",
			vd->id, __func__, cmd->kid);
		/* report vpu_req exe time to apusy_cmd */
		cmd->ip_time = req->busy_time / 1000;
		return ret;
	case APUSYS_CMD_PREEMPT:
		vpu_cmd_debug("%s: vpu%d: operation not allowed: %d\n",
			      __func__, vd->id, op);
		return -EACCES;
	case APUSYS_CMD_USER:
		ucmd = (struct apusys_usercmd_hnd *)hnd;
		vpu_cmd_debug("%s: vpu%d: USER, op: 0x%x size %d\n",
			      __func__, vd->id,
			      *(uint32_t *)ucmd->kva, ucmd->size);
		return vpu_ucmd_handle(vd, ucmd);
	case APUSYS_CMD_VALIDATE:
		/* 6.12 adds APUSYS_CMD_VALIDATE.  VPU 4.0 has no extra device
		 * side validation beyond the request checks done above, so ack
		 * it (same as the vendor 4.5 driver).
		 */
		return 0;
	default:
		vpu_cmd_debug("%s: vpu%d: unknown command: %d\n",
			      __func__, vd->id, op);
		break;
	}

	return -EINVAL;
}


/**
 * vpu_kbuf_alloc() - Allocate VPU kernel (execution) buffer
 * @vd: vpu device
 *
 *  vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
int vpu_kbuf_alloc(struct vpu_device *vd)
{
	struct platform_device *pdev
		= container_of(vd->dev, struct platform_device, dev);
	dma_addr_t iova = 0;
	struct timespec64 start, end;
	uint64_t period;

	if (vd->iova_kernel.m.va)
		return 0;

	/* 6.12: ktime_get_ts()/struct timespec were removed in favour of
	 * ktime_get_ts64()/struct timespec64.
	 */
	ktime_get_ts64(&start);
	iova = vpu_iova_alloc(pdev, &vd->iova_kernel);
	ktime_get_ts64(&end);

	if (!iova) {
		pr_debug("%s: vpu%d failed\n", __func__, vd->id);
		return -ENOMEM;
	}

	period = (uint64_t)(timespec64_to_ns(&end) -
			    timespec64_to_ns(&start));

	/*
	 * To ensure that vp6's data store won't be overwritten
	 * by unexpected arm's cache flush sometime later at the
	 * same address space, an extra iova cache flush here
	 * before do_loader is necessary.
	 */
	vpu_iova_sync_for_cpu(vd->dev, &vd->iova_kernel);

	vpu_pwr_debug("%s: vpu%d, iova: 0x%llx, period: %llu ns, page num: %d\n",
	__func__, vd->id, (u64)iova, period, vd->iova_kernel.sgt.nents);

	return 0;
}


/**
 * vpu_kbuf_free() - Free VPU kernel (execution) buffer
 * @vd: vpu device
 *
 *  vd->lock and vpu_cmd_lock() must be locked before calling this function
 */
int vpu_kbuf_free(struct vpu_device *vd)
{
	struct platform_device *pdev
		= container_of(vd->dev, struct platform_device, dev);

	if (!vd->iova_kernel.m.va)
		return 0;

	vpu_iova_free(&pdev->dev, &vd->iova_kernel);
	vd->iova_kernel.m.va = 0;
	return 0;
}

/*
 * 6.12 port: the rproc-backed allocation path (VPU_REMOTE_PROC) was removed
 * together with <linux/remoteproc.h>.  vpu_cfg.h keeps VPU_REMOTE_PROC == 0
 * for MT6853; the plain kzalloc path below is the one the 4.14 build used.
 */
static struct vpu_device *vpu_alloc(struct platform_device *pdev)
{
	struct vpu_device *vd;

	vd = kzalloc(sizeof(struct vpu_device), GFP_KERNEL);
	return vd;
}

static void vpu_free(struct platform_device *pdev)
{
	struct vpu_device *vd = platform_get_drvdata(pdev);

	kfree(vd);
	platform_set_drvdata(pdev, NULL);
}

static int vpu_dev_add(struct platform_device *pdev)
{
	return 0;
}

static void vpu_dev_del(struct platform_device *pdev)
{
}

struct vpu_driver *vpu_drv;

void vpu_drv_release(struct kref *ref)
{
	vpu_drv_debug("%s:\n", __func__);
	kfree(vpu_drv);
	vpu_drv = NULL;
}

void vpu_drv_put(void)
{
	if (!vpu_drv)
		return;

	if (vpu_drv->wq) {
		flush_workqueue(vpu_drv->wq);
		destroy_workqueue(vpu_drv->wq);
		vpu_drv->wq = NULL;
	}

	vpu_drv_debug("%s:\n", __func__);
	kref_put(&vpu_drv->ref, vpu_drv_release);
}

void vpu_drv_get(void)
{
	kref_get(&vpu_drv->ref);
}

static int vpu_init_bin(void)
{
	struct device_node *node;
	uint32_t phy_addr;
	uint32_t phy_size;
	uint32_t bin_head_ofs = 0;
	uint32_t bin_preload_ofs = 0;

	/* skip, if vpu firmware had ready been mapped */
	if (vpu_drv && vpu_drv->bin_va)
		return 0;

	node = of_find_compatible_node(NULL, NULL, "mediatek,vpu_core0");
	if (!node) {
		pr_info("%s: no vpu_core0 node\n", __func__);
		return -ENODEV;
	}

	/*
	 * 6.12 DT (cannon-stock.dtsi) does not describe the firmware image:
	 * there is no bin-phy-addr/bin-size/img-head/pre-bin property, only
	 * reset-vector/main-prog/kernel-lib/work-buf.  The 4.14 driver read
	 * those properties because LK had already loaded the merged VPU image
	 * to a fixed physical address.  Keep the real mapping path below, but
	 * do not hard-fail module load when the properties are absent: report
	 * the missing firmware at probe time instead.  A follow-up has to load
	 * the image through request_firmware()/apusys and allocate its
	 * reset-vector/main-prog iova dynamically.
	 */
	if (of_property_read_u32(node, "bin-phy-addr", &phy_addr) ||
	    of_property_read_u32(node, "bin-size", &phy_size)) {
		pr_info("%s: vpu firmware image is not described by DT (bin-phy-addr/bin-size), firmware mapping deferred\n",
			__func__);
		return 0;
	}

	pr_info("%s: firmware DT: pa: 0x%x, size: 0x%x\n",
		__func__, phy_addr, phy_size);

	/* optional preload layout */
	if (!of_property_read_u32(node, "img-head", &bin_head_ofs) &&
	    !of_property_read_u32(node, "pre-bin", &bin_preload_ofs))
		pr_info("%s: preload image: header: 0x%x, preload: 0x%x\n",
			__func__, bin_head_ofs, bin_preload_ofs);

	/* map vpu firmware to kernel virtual address */
	vpu_drv->bin_va = vpu_vmap(phy_addr, phy_size, 0);
	if (!vpu_drv->bin_va) {
		pr_info("%s: failed to map vpu firmware: pa: 0x%x, size: 0x%x\n",
			__func__, phy_addr, phy_size);
		return -ENOMEM;
	}

	vpu_drv->bin_pa = phy_addr;
	vpu_drv->bin_size = phy_size;
	vpu_drv->bin_head_ofs = bin_head_ofs;
	vpu_drv->bin_preload_ofs = bin_preload_ofs;

	pr_info("%s: mapped vpu firmware: pa: 0x%lx, size: 0x%x, kva: 0x%lx\n",
		__func__, vpu_drv->bin_pa, vpu_drv->bin_size,
		(unsigned long)vpu_drv->bin_va);

	return 0;
}


static void vpu_shared_release(struct kref *ref)
{
	vpu_drv_debug("%s:\n", __func__);

	if (vpu_drv->mva_algo) {
		vpu_iova_free(vpu_drv->iova_dev, &vpu_drv->iova_algo);
		vpu_drv->mva_algo = 0;
	}
}

static int vpu_shared_put(struct platform_device *pdev,
	struct vpu_device *vd)
{
	vpu_drv->iova_dev = &pdev->dev;
	kref_put(&vpu_drv->iova_ref, vpu_shared_release);
	return 0;
}

static int vpu_shared_get(struct platform_device *pdev,
	struct vpu_device *vd)
{
	dma_addr_t iova = 0;

	if (vpu_drv->mva_algo) {
		kref_get(&vpu_drv->iova_ref);
		return 0;
	}

	kref_init(&vpu_drv->iova_ref);

	if (!vpu_drv->mva_algo && vd->id == 0) {
		/* "algo" is not present in cannon-stock.dtsi: treat it as
		 * optional, an absent property simply disables the shared algo
		 * mapping.
		 */
		if (vpu_iova_dts_optional(pdev, "algo", &vpu_drv->iova_algo))
			goto error;
		if (!vpu_drv->iova_algo.size)
			return 0;
		iova = vpu_iova_alloc(pdev, &vpu_drv->iova_algo);
		if (!iova)
			goto error;
		vpu_drv->mva_algo = iova;
		vpu_drv->iova_algo.addr = iova;
	}

	return 0;

error:
	vpu_shared_put(pdev, vd);
	return -ENOMEM;
}

static int vpu_exit_dev_mem(struct platform_device *pdev,
	struct vpu_device *vd)
{
	/* kbuf (kernel-lib) now lives until driver exit, not power-down. */
	vpu_kbuf_free(vd);
	vpu_iova_free(&pdev->dev, &vd->iova_reset);
	vpu_iova_free(&pdev->dev, &vd->iova_main);
	vpu_iova_free(&pdev->dev, &vd->iova_work);
	vpu_iova_free(&pdev->dev, &vd->iova_iram);
	vpu_shared_put(pdev, vd);

	return 0;
}

static int vpu_iomem_dts(struct platform_device *pdev,
	const char *name, int i, struct vpu_iomem *m)
{
	if (!m)
		return 0;

	m->res = platform_get_resource(pdev, IORESOURCE_MEM, i);

	if (!m->res) {
		dev_info(&pdev->dev, "unable to get resource: %s\n", name);
		return -ENODEV;
	}

	m->m = devm_ioremap_resource(&pdev->dev, m->res);

	if (!m->m) {
		dev_info(&pdev->dev, "unable to map iomem: %s\n", name);
		return -ENODEV;
	}

	dev_info(&pdev->dev, "mapped %s: 0x%lx: 0x%lx ~ 0x%lx\n", name,
		(unsigned long)m->m,
		(unsigned long)m->res->start,
		(unsigned long)m->res->end);

	return 0;
}

static int vpu_init_dev_mem(struct platform_device *pdev,
	struct vpu_device *vd)
{
	dma_addr_t iova = 0;
	int ret = 0;

	/* registers */
	if (vpu_iomem_dts(pdev, "reg", 0, &vd->reg) ||
		vpu_iomem_dts(pdev, "dmem", 1, &vd->dmem) ||
		vpu_iomem_dts(pdev, "imem", 2, &vd->imem) ||
		vpu_iomem_dts(pdev, "dbg", 3, &vd->dbg)) {
		goto error;
	}

	/*
	 * iova.  "iram-data" does not exist in cannon-stock.dtsi, so it is read
	 * with the optional helper (size stays 0 and the iram mapping below is
	 * skipped).  The other four are present on vpu_core0/1.
	 */
	if (vpu_iova_dts(pdev, "reset-vector", &vd->iova_reset) ||
		vpu_iova_dts(pdev, "main-prog", &vd->iova_main) ||
		vpu_iova_dts(pdev, "kernel-lib", &vd->iova_kernel) ||
		vpu_iova_dts_optional(pdev, "iram-data", &vd->iova_iram) ||
		vpu_iova_dts(pdev, "work-buf", &vd->iova_work)) {
		goto error;
	}

	if (vd->iova_work.size < (VPU_LOG_OFFSET + VPU_LOG_HEADER_SIZE)) {
		dev_info(&pdev->dev, "%s: work buffer too small: 0x%x\n",
			__func__, vd->iova_work.size);
		goto error;
	}

	vd->wb_log_size = vd->iova_work.size - VPU_LOG_OFFSET;
	vd->wb_log_data = vd->wb_log_size - VPU_LOG_HEADER_SIZE;

	ret = vpu_shared_get(pdev, vd);
	if (ret)
		goto error;

	/*
	 * reset-vector/main-prog are mapped straight from the firmware image
	 * that the bootloader placed in DDR (bin field of the DT property), so
	 * without a mapped image the iova translation cannot be built.  Bail
	 * out with a clear reason instead of dereferencing a NULL bin_va in
	 * vpu_map_to_iova().
	 */
	if (!vpu_drv->bin_va) {
		dev_info(&pdev->dev,
			"%s: VPU firmware image not available: DT node has no bin-phy-addr/bin-size (and no preload), cannot build reset-vector/main-prog iova mapping - probe deferred until firmware loading is implemented\n",
			__func__);
		return -ENODEV;
	}

	iova = vpu_iova_alloc(pdev, &vd->iova_reset);
	if (!iova)
		goto error;
	iova = vpu_iova_alloc(pdev, &vd->iova_main);
	if (!iova)
		goto error;

	iova = vpu_iova_alloc(pdev, &vd->iova_work);
	if (!iova)
		goto error;

	if (vd->iova_iram.size) {
		iova = vpu_iova_alloc(pdev, &vd->iova_iram);
		if (!iova)
			goto error;
		vd->mva_iram = iova;
		vd->iova_iram.addr = iova;
	} else {
		/* no iram-data in DT: firmware does not use an iram window */
		vd->mva_iram = 0;
	}

	return 0;
error:
	return -ENOMEM;
}



static int vpu_init_dev_irq(struct platform_device *pdev,
	struct vpu_device *vd)
{
	vd->irq_num = irq_of_parse_and_map(pdev->dev.of_node, 0);

	if (vd->irq_num <= 0) {
		pr_debug("%s: %s: invalid IRQ: %d\n",
			__func__, vd->name, vd->irq_num);
		return -ENODEV;
	}

	pr_debug("%s: %s: IRQ: %d\n",
		__func__, vd->name, vd->irq_num);

	return 0;
}

typedef int (*cmd_handler_t)(int op, void *hnd, struct apusys_device *adev);

static int vpu_init_adev(struct vpu_device *vd,
	struct apusys_device *adev, int type, cmd_handler_t hndl)
{
	int ret;

	adev->dev_type = type;
	/* 6.12 struct apusys_device grew idx and meta_data[]; midware 3.0 uses
	 * idx to correlate a device instance with its core.
	 */
	adev->idx = vd->id;
	adev->preempt_type = APUSYS_PREEMPT_WAITCOMPLETED;
	adev->private = vd;
	adev->send_cmd = hndl;
	memset(adev->meta_data, 0, sizeof(adev->meta_data));

	ret = apusys_register_device(adev);

	if (ret)
		pr_debug("%s: type: %d, ret: %d\n",
			__func__, type, ret);

	return ret;
}


static int vpu_probe(struct platform_device *pdev)
{
	struct vpu_device *vd;
	int ret;

	pr_info("%s: enter: %s compatible=%s\n", __func__,
		dev_name(&pdev->dev),
		pdev->dev.of_node ? pdev->dev.of_node->name : "no-of-node");

	vd = vpu_alloc(pdev);
	if (!vd) {
		pr_info("%s: vpu_alloc failed, return -ENOMEM\n", __func__);
		return -ENOMEM;
	}

	vd->dev = &pdev->dev;
	platform_set_drvdata(pdev, vd);

	if (of_property_read_u32(pdev->dev.of_node, "id", &vd->id)) {
		dev_info(&pdev->dev, "unable to get core id from dts\n");
		ret = -ENODEV;
		goto out;
	}

	ret = snprintf(vd->name, sizeof(vd->name), "vpu%d", vd->id);
	if (ret < 0)
		goto out;

	/* put efuse judgement at beginning */
	if (vpu_is_disabled(vd)) {
		ret = -ENODEV;
		vd->state = VS_DISALBED;
		goto out;
	} else {
		vd->state = VS_DOWN;
	}

	/* allocate resources */
	ret = vpu_init_dev_mem(pdev, vd);
	pr_info("%s: vpu%d vpu_init_dev_mem: %d\n", __func__, vd->id, ret);
	if (ret)
		goto free;

	ret = vpu_init_dev_irq(pdev, vd);
	pr_info("%s: vpu%d vpu_init_dev_irq: %d\n", __func__, vd->id, ret);
	if (ret)
		goto free;

	/* device hw initialization */
	ret = vpu_init_dev_hw(pdev, vd);
	pr_info("%s: vpu%d vpu_init_dev_hw: %d\n", __func__, vd->id, ret);
	if (ret)
		goto free;

	/* power initialization */
	ret = vpu_init_dev_pwr(pdev, vd);
	pr_info("%s: vpu%d vpu_init_dev_pwr: %d\n", __func__, vd->id, ret);
	if (ret)
		goto free;

	/* device algo initialization */
	ret = vpu_init_dev_algo(pdev, vd);
	pr_info("%s: vpu%d vpu_init_dev_algo: %d\n", __func__, vd->id, ret);
	if (ret)
		goto free;

	/* register device to APUSYS */
	ret = vpu_init_adev(vd, &vd->adev,
		APUSYS_DEVICE_VPU, vpu_send_cmd);
	if (ret)
		goto free;
#if VPU_XOS
	ret = vpu_init_adev(vd, &vd->adev_rt,
		APUSYS_DEVICE_VPU_RT, vpu_send_cmd_rt);
	if (ret)
		goto free;
#endif

	/* register debugfs nodes */
	vpu_init_dev_debug(pdev, vd);

	vpu_init_dev_met(pdev, vd);

	ret = vpu_dev_add(pdev);
	if (ret)
		goto free;

	/* add to vd list */
	mutex_lock(&vpu_drv->lock);
	vpu_drv_get();
	list_add_tail(&vd->list, &vpu_drv->devs);
	mutex_unlock(&vpu_drv->lock);

	pr_info("%s: vpu%d probe succeed\n", __func__, vd->id);
	return 0;

	// TODO: add error handling free algo
free:
	vpu_exit_dev_mem(pdev, vd);
out:
	vpu_free(pdev);
	dev_info(&pdev->dev, "%s: vpu%d probe failed: %d\n", __func__, vd->id, ret);
	return ret;
}

static void vpu_remove(struct platform_device *pdev)
{
	struct vpu_device *vd = platform_get_drvdata(pdev);

	/* 6.12: platform_driver.remove() returns void */
	vpu_exit_dev_met(pdev, vd);
	vpu_exit_dev_debug(pdev, vd);
	vpu_exit_dev_hw(pdev, vd);
	vpu_exit_dev_algo(pdev, vd);
	vpu_exit_dev_mem(pdev, vd);
	disable_irq(vd->irq_num);
	apusys_unregister_device(&vd->adev);
#if VPU_XOS
	apusys_unregister_device(&vd->adev_rt);
#endif
	vpu_exit_dev_pwr(pdev, vd);
	vpu_dev_del(pdev);
	vpu_free(pdev);
	vpu_drv_put();
}


static int vpu_suspend(struct vpu_device *vd)
{
	vpu_cmd_lock_all(vd);
	vpu_pwr_debug("%s: pw_ref: %d, state: %d\n",
		__func__, vpu_pwr_cnt(vd), vd->state);

	if (!vpu_pwr_cnt(vd) && (vd->state != VS_DOWN)) {
		vpu_pwr_suspend_locked(vd);
		vpu_pwr_debug("%s: suspended\n", __func__);
	}
	vpu_cmd_unlock_all(vd);

	return 0;
}

static int vpu_resume(struct vpu_device *vd)
{
	return 0;
}

static const struct of_device_id vpu_of_ids[] = {
	{.compatible = "mediatek,vpu_core0",},
	{.compatible = "mediatek,vpu_core1",},
	{.compatible = "mediatek,vpu_core2",},
	{}
};

static struct platform_driver vpu_plat_drv = {
	.probe   = vpu_probe,
	.remove  = vpu_remove,
	.driver  = {
	.name = "vpu",
	.owner = THIS_MODULE,
	.of_match_table = vpu_of_ids,
	}
};

int vpu_init(struct apusys_core_info *info)
{
	int ret;
	bool pwr_ok;

	(void)info;

	pr_info("%s: vpu40 (cannon_apusys_mdw) enter\n", __func__);

	vpu_drv = NULL;

	pwr_ok = apusys_power_check();
	pr_info("%s: apusys_power_check: %d\n", __func__, pwr_ok);
	if (!pwr_ok) {
		pr_info("%s: vpu is disabled by apusys, return -ENODEV\n",
			__func__);
		return -ENODEV;
	}

	vpu_drv = kzalloc(sizeof(struct vpu_driver), GFP_KERNEL);

	if (!vpu_drv) {
		pr_info("%s: kzalloc vpu_drv failed, return -ENOMEM\n", __func__);
		return -ENOMEM;
	}

	kref_init(&vpu_drv->ref);

	ret = vpu_init_bin();
	pr_info("%s: vpu_init_bin: %d (bin_va: %px)\n",
		__func__, ret, vpu_drv->bin_va);
	if (ret)
		goto error_out;

	ret = vpu_init_algo();
	pr_info("%s: vpu_init_algo: %d\n", __func__, ret);
	if (ret)
		goto error_out;

	vpu_init_debug();

	INIT_LIST_HEAD(&vpu_drv->devs);
	mutex_init(&vpu_drv->lock);

	vpu_drv->mva_algo = 0;
	vpu_drv->wq = create_workqueue("vpu_wq");
	pr_info("%s: wq: %px\n", __func__, vpu_drv->wq);

	vpu_init_drv_hw();
	vpu_init_drv_met();
	vpu_init_drv_tags();

	pr_info("%s: platform_driver_register(name=%s) ...\n",
		__func__, vpu_plat_drv.driver.name);
	ret = platform_driver_register(&vpu_plat_drv);
	pr_info("%s: platform_driver_register: %d\n", __func__, ret);
	if (ret)
		goto error_out;

	pr_info("%s: done\n", __func__);
	return 0;

error_out:
	pr_info("%s: failed: %d\n", __func__, ret);
	kfree(vpu_drv);
	vpu_drv = NULL;
	return ret;
}


void vpu_exit(void)
{
	struct vpu_device *vd;

	pr_info("%s: enter\n", __func__);
	struct list_head *ptr, *tmp;

	if (!vpu_drv) {
		platform_driver_unregister(&vpu_plat_drv);
		return;
	}

	/* notify all devices that we are going to be removed
	 *  wait and stop all on-going requests
	 **/
	mutex_lock(&vpu_drv->lock);
	list_for_each_safe(ptr, tmp, &vpu_drv->devs) {
		vd = list_entry(ptr, struct vpu_device, list);
		list_del(ptr);
		vpu_cmd_lock_all(vd);
		vd->state = VS_REMOVING;
		vpu_cmd_unlock_all(vd);
	}
	mutex_unlock(&vpu_drv->lock);

	vpu_exit_debug();
	vpu_exit_drv_met();
	vpu_exit_drv_hw();
	vpu_exit_drv_tags();

	if (vpu_drv) {
		vpu_drv_debug("%s: iounmap\n", __func__);
		if (vpu_drv->bin_va) {
			iounmap(vpu_drv->bin_va);
			vpu_drv->bin_va = NULL;
		}

		vpu_drv_put();
	}

	vpu_drv_debug("%s: platform_driver_unregister\n", __func__);
	platform_driver_unregister(&vpu_plat_drv);
}


/*
 * 6.12 integration: these objects are linked into cannon_apusys_mdw.ko.
 * vpu_init()/vpu_exit() are called from midware/3.0/cannon_mdw_entry.c
 * (after mdw_init, before mdw_exit).  No module_init/module_exit here: the
 * module already has exactly one init pair (cannon_mdw_init/cannon_mdw_exit).
 */
MODULE_DESCRIPTION("Mediatek VPU 4.0 Driver (MT6853 6.12 port)");
MODULE_LICENSE("GPL");

