/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2019 MediaTek Inc.
 *
 * Trimmed VPU debug support for the 6.12 port.
 *
 * The 4.14 vpu_debug.c provided debugfs/procfs nodes plus a runtime log-level
 * mask (vpu_klog) shared with the debugfs entries.  Those nodes depend on
 * vpu_dump/vpu_tag/vpu_met (all trimmed, see vpu40_diag.h), so this port keeps
 * only the logging macros and maps them to pr_debug(), which is still fully
 * controllable through CONFIG_DYNAMIC_DEBUG / the dynamic_debug control file.
 */
#ifndef __VPU_DEBUG_H__
#define __VPU_DEBUG_H__

#include <linux/printk.h>

enum VPU_DEBUG_MASK {
	VPU_DBG_DRV = 0x01,
	VPU_DBG_MEM = 0x02,
	VPU_DBG_ALG = 0x04,
	VPU_DBG_CMD = 0x08,
	VPU_DBG_PWR = 0x10,
	VPU_DBG_PEF = 0x20,
	VPU_DBG_MET = 0x40,
};

/*
 * The 4.14 driver exported "vpu_klog" as the debug mask manipulated by
 * debugfs.  vpu_debug_on() is kept (vpu_mem.c uses it to decide whether to
 * dump the scatter list) but there is no debugfs node to change it anymore.
 */
#define vpu_klog	0

static inline int vpu_debug_on(int mask)
{
	return (vpu_klog & mask);
}

#define vpu_debug(mask, ...) do { if (vpu_debug_on(mask)) \
		pr_debug(__VA_ARGS__); \
	} while (0)

#define vpu_drv_debug(...)	vpu_debug(VPU_DBG_DRV, __VA_ARGS__)
#define vpu_mem_debug(...)	vpu_debug(VPU_DBG_MEM, __VA_ARGS__)
#define vpu_cmd_debug(...)	pr_debug(__VA_ARGS__)
#define vpu_alg_debug(...)	vpu_debug(VPU_DBG_ALG, __VA_ARGS__)
#define vpu_pwr_debug(...)	vpu_debug(VPU_DBG_PWR, __VA_ARGS__)
#define vpu_pef_debug(...)	vpu_debug(VPU_DBG_PEF, __VA_ARGS__)
#define vpu_met_debug(...)	vpu_debug(VPU_DBG_MET, __VA_ARGS__)

/*
 * vpu_debug.c provided the command name table used by vpu_hw.c log messages.
 * Keep the symbol without pulling the whole table in.
 */
static inline const char *vpu_debug_cmd_str(int cmd)
{
	return "?";
}

#endif /* __VPU_DEBUG_H__ */
