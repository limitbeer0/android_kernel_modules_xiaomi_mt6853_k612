/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 MediaTek Inc.
 *
 * MT6853 VPU platform configuration, ported to the 6.12 vendor module tree.
 *
 * The 4.14 version probed the VPU enable/disable state through the MTK efuse
 * driver (mtk_devinfo.h) and pulled in <memory/mediatek/emi.h>. Neither is
 * available to this standalone 6.12 build, and cannon-stock.dtsi does not
 * describe an efuse cell for the VPU, so the efuse probe is trimmed and the
 * device is reported as always enabled. The apusys_power_check() gate in
 * vpu_init() still decides whether the driver binds at all.
 */

#include "vpu_cfg.h"
#include "vpu_cmn.h"
#include "vpu_debug.h"

/**
 * vpu_is_disabled - enable/disable vpu from efuse
 * @vd: struct vpu_device to get the id
 *
 * return 1: this vd->id is disabled
 * return 0: this vd->id is enabled
 */
bool vpu_is_disabled(struct vpu_device *vd)
{
	/* TODO(6.12 port): read the real efuse bit once the mtk_devinfo
	 * equivalent is available for this tree.
	 */
	return false;
}
