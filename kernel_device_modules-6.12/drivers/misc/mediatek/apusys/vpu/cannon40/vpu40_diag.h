/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2026 MediaTek Inc.
 *
 * Local stand-ins for the diagnostics that are not available (or are
 * intentionally trimmed) when porting VPU 4.0 from the 4.14 vendor tree to
 * the 6.12 vendor module tree:
 *
 *   - apu_tags / apu_tp : VPU tag dumps (0-priority diagnostic, trimmed)
 *   - vpu_met           : MET/atrace based profiling (trimmed; it needs
 *                         mt_reg_sync_writel and meterfs/atrace plumbing)
 *   - vpu_dump          : register/memory dump used by AEE (trimmed)
 *   - aee.h             : MediaTek AEE exception API (not present in 6.12
 *                         tree); exceptions are logged and the real
 *                         power-down / wake-up recovery path is kept
 *   - apusys_trace.h    : apusys ftrace (trimmed)
 *
 * The original call sites are intentionally kept so that the real paths
 * (probe, register access, iova, command submission, power on/off, irq) stay
 * readable and can be wired back once the diagnostic modules are ported.
 */
#ifndef __VPU40_DIAG_H__
#define __VPU40_DIAG_H__

#include <linux/kernel.h>
#include <linux/printk.h>
#include <linux/types.h>

struct platform_device;
struct vpu_device;

/* ---- trimmed: apu_tags / apu_tp (vpu_tag.c) ---- */
static inline int vpu_init_drv_tags(void)
{
	return 0;
}

static inline void vpu_exit_drv_tags(void)
{
}

/* ---- trimmed: vpu_met (MET/atrace based profiling) ---- */
static inline void vpu_init_drv_met(void)
{
}

static inline void vpu_exit_drv_met(void)
{
}

static inline void vpu_init_dev_met(struct platform_device *pdev,
	struct vpu_device *vd)
{
}

static inline void vpu_exit_dev_met(struct platform_device *pdev,
	struct vpu_device *vd)
{
}

/* Called from vpu_isr() */
static inline void vpu_met_isr(struct vpu_device *vd)
{
}

/* Called from the boot / power-off sequences */
static inline void vpu_met_pm_get(struct vpu_device *vd)
{
}

static inline void vpu_met_pm_put(struct vpu_device *vd)
{
}

/* ---- trimmed: vpu_debug.c (debugfs/procfs nodes) ---- */
static inline int vpu_init_debug(void)
{
	return 0;
}

static inline void vpu_exit_debug(void)
{
}

static inline int vpu_init_dev_debug(struct platform_device *pdev,
	struct vpu_device *vd)
{
	return 0;
}

static inline void vpu_exit_dev_debug(struct platform_device *pdev,
	struct vpu_device *vd)
{
}

/* ---- trimmed: apusys_trace (vpu_trace.h) ---- */
#define trace_vpu_cmd(...)	do { } while (0)
#define trace_vpu_wait(...)	do { } while (0)
#define trace_vpu_dmp(...)	do { } while (0)

/* ---- trimmed: AEE (aee.h) ----
 *
 * The 4.14 macros did:
 *   log -> vpu_dmp_create_locked() -> aee_kernel_exception() -> power down
 *   -> wake up all command waiters.
 * vpu_dump()/AEE are trimmed, so keep the log + recovery (power down and
 * wake-up) part only.
 */
#define vpu_aee_excp_locked(vd, req, key, format, args...)		\
	do {								\
		if ((vd)->state <= VS_DOWN) {				\
			pr_info(format ", crashed by other thread", ##args); \
			break;						\
		}							\
		pr_err(format, ##args);					\
		vpu_pwr_down_locked(vd);				\
		vpu_cmd_wake_all(vd);					\
	} while (0)

#define vpu_aee_excp(vd, req, key, format, args...)			\
	do {								\
		mutex_lock_nested(&(vd)->lock, VPU_MUTEX_DEV);		\
		vpu_aee_excp_locked(vd, req, key, format, ##args);	\
		mutex_unlock(&(vd)->lock);				\
	} while (0)

#define vpu_aee_warn(key, format, args...)				\
	do {								\
		pr_warn(format, ##args);				\
	} while (0)

#endif /* __VPU40_DIAG_H__ */
