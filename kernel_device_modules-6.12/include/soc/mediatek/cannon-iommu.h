/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_MEDIATEK_CANNON_IOMMU_H
#define _SOC_MEDIATEK_CANNON_IOMMU_H
struct device;
/* Caller holds APU/VPU power on until all DMA has stopped. */
int mtk_iommu_cannon_apu_restore(struct device *consumer);
#endif
