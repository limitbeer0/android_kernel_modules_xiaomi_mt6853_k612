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

#include <linux/of.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/dma-direction.h>
#include <linux/dma-mapping.h>
#include <linux/iommu.h>
#include <linux/scatterlist.h>
#include <linux/highmem.h>
#include <linux/vmalloc.h>

#include "vpu_cfg.h"
#include "vpu_cmn.h"
#include "vpu_mem.h"
#include "vpu_debug.h"
#include "vpu40_diag.h"

static int vpu_map_kva_to_sgt(
	const char *buf, size_t len, struct sg_table *sgt);

static dma_addr_t vpu_map_sg_to_iova(
	struct platform_device *pdev, struct scatterlist *sg,
	unsigned int nents, size_t len, dma_addr_t given_iova,
	bool *fixed);

/*
 * Static segments (firmware reset-vector/main-prog, kernel-lib) must land
 * at exactly the iova the dts specifies: the firmware binary dereferences
 * its own segments at these fixed addresses.  The DMA allocator cannot
 * honor a requested address (on 6.12 it placed kernel-lib wherever it
 * liked and the firmware never completed its boot handshake), so program
 * the device's IOMMU domain directly and report the requested iova.
 *
 * Everything is installed as level-2 4K pages: iommu_map() would happily
 * cut large contiguous sg entries into level-1 1M blocks, whose MTK-4GB
 * pa-bit format the unmap path then fails to match, leaking the range and
 * making every retry -EEXIST.  Mapping page by page keeps map and unmap
 * symmetric, and clearing each page first makes a retry after a failed
 * boot attempt self-healing.
 */
static int vpu_map_fixed_iommu(
	struct platform_device *pdev, struct scatterlist *sg,
	unsigned int nents, dma_addr_t given_iova)
{
	struct iommu_domain *dom;
	struct scatterlist *s;
	dma_addr_t cur = given_iova;
	unsigned int i, mapped = 0;
	int ret;

	dom = iommu_get_domain_for_dev(&pdev->dev);
	if (!dom)
		return -ENODEV;

	for_each_sg(sg, s, nents, i) {
		size_t off;

		for (off = 0; off < s->length; off += PAGE_SIZE) {
			phys_addr_t pa = sg_phys(s) + off;

			/* Fresh ranges have no PTE; do not WARN on an empty unmap. */
			if (iommu_iova_to_phys(dom, cur + off))
				iommu_unmap(dom, (unsigned long)(cur + off),
					    PAGE_SIZE);
			ret = iommu_map(dom, (unsigned long)(cur + off), pa,
					PAGE_SIZE, IOMMU_READ | IOMMU_WRITE,
					GFP_KERNEL);
			if (ret) {
				dev_info(&pdev->dev,
					"%s: page map failed: iova 0x%llx pa %pa ret %d\n",
					__func__, (u64)(cur + off), &pa, ret);
				goto err;
			}
			mapped++;
		}
		sg_dma_address(s) = given_iova + (cur - given_iova);
		sg_dma_len(s) = s->length;
		cur += s->length;
	}
	return 0;

err:
	/* Undo the pages of this attempt; the range is one linear run. */
	{
		size_t off;

		for (off = 0; off < mapped; off++)
			iommu_unmap(dom,
				(unsigned long)(given_iova + off * PAGE_SIZE),
				PAGE_SIZE);
	}
	return ret;
}

static void vpu_dump_sg(struct scatterlist *s)
{
	unsigned int i = 0;

	if (!s || !vpu_debug_on(VPU_DBG_MEM))
		return;

	while (s) {
		struct page *p = sg_page(s);
		phys_addr_t phys;

		if (!p)
			break;
		phys = page_to_phys(p);
		pr_debug("%s: s[%d]: pfn: %lx, pa: %lx, len: %lx, dma_addr: %lx\n",
			__func__, i,
			(unsigned long) page_to_pfn(p),
			(unsigned long) phys,
			(unsigned long) s->length,
			(unsigned long) s->dma_address);
		s = sg_next(s);
		i++;
	}
}

static void vpu_dump_sgt(struct sg_table *sgt)
{
	if (!sgt || !sgt->sgl)
		return;

	vpu_dump_sg(sgt->sgl);
}

static int
vpu_mem_alloc(struct platform_device *pdev,
	struct vpu_iova *i, dma_addr_t given_iova)
{
	int ret = 0;
	void *kva;
	dma_addr_t iova;

	if (!i) {
		ret = -EINVAL;
		goto out;
	}

	vpu_mem_debug("%s: size: 0x%x, given iova: 0x%llx (%s alloc)\n",
		__func__, i->size, (u64)given_iova,
		(given_iova == VPU_IOVA_END) ? "dynamic" : "static");

	kva = kvmalloc(i->size, GFP_KERNEL);

	if (!kva) {
		dev_info(&pdev->dev, "%s: kvmalloc: failed\n",
			__func__);
		ret = -ENOMEM;
		goto error;
	}

	vpu_mem_debug("%s: kvmalloc: %llx\n", __func__, (uint64_t)kva);

	ret = vpu_map_kva_to_sgt(kva, i->size, &i->sgt);

	if (ret)
		goto error;

	iova = vpu_map_sg_to_iova(pdev, i->sgt.sgl, i->sgt.nents,
		i->size, given_iova, &i->fixed_map);

	if (!iova) {
		ret = -ENOMEM;
		sg_free_table(&i->sgt);
		i->sgt.sgl = NULL;
		goto error;
	}

	i->m.va = (uint64_t)kva;
	i->m.pa = (uint32_t)iova;
	i->m.length = i->size;

	goto out;
error:
	kvfree(kva);
out:
	return ret;
}

void vpu_mem_free(struct vpu_mem *m)
{
	kvfree((void *)m->va);
}

static int
vpu_map_kva_to_sgt(const char *buf, size_t len, struct sg_table *sgt)
{
	struct page **pages = NULL;
	unsigned int nr_pages;
	unsigned int index;
	const char *p;
	int ret;

	vpu_mem_debug("%s: buf: %p, len: %lx, sgt: %p\n",
		__func__, buf, len, sgt);

	nr_pages = DIV_ROUND_UP((unsigned long)buf + len, PAGE_SIZE)
		- ((unsigned long)buf / PAGE_SIZE);
	pages = kmalloc_array(nr_pages, sizeof(struct page *), GFP_KERNEL);

	if (!pages)
		return -ENOMEM;

	p = buf - offset_in_page(buf);

	for (index = 0; index < nr_pages; index++) {
		if (is_vmalloc_addr(p))
			pages[index] = vmalloc_to_page(p);
		else
			pages[index] = kmap_to_page((void *)p);
		if (!pages[index]) {
			pr_err("%s: map failed\n", __func__);
			ret = -EFAULT;
			goto out;
		}
		p += PAGE_SIZE;
	}

	vpu_mem_debug("%s: nr_pages: %d\n", __func__, nr_pages);

	ret = sg_alloc_table_from_pages(sgt, pages, index,
		offset_in_page(buf), len, GFP_KERNEL);

	if (ret) {
		pr_debug("%s: sg_alloc_table_from_pages: %d\n",
			__func__, ret);
		goto out;
	}

	vpu_dump_sgt(sgt);
out:
	kfree(pages);
	return ret;
}

static dma_addr_t
vpu_map_sg_to_iova(
	struct platform_device *pdev, struct scatterlist *sg,
	unsigned int nents, size_t len, dma_addr_t given_iova,
	bool *fixed)
{
	dma_addr_t mask;
	dma_addr_t iova = 0;
	bool dyn_alloc = false;
	bool match = false;
	int ret;

	if (!sg)
		return 0;

	if (given_iova >= VPU_IOVA_END) {
		dyn_alloc = true;
		mask = (VPU_IOVA_END - 1) | VPU_IOVA_BANK;
		given_iova |= VPU_IOVA_BANK;
		vpu_mem_debug("%s: dev: %p, len: %zx, given_iova mask: %llx (dynamic alloc)\n",
			__func__, &pdev->dev,
			len, (u64)given_iova);
	} else {
		mask = (given_iova + len - 1) | VPU_IOVA_BANK;
		given_iova |= VPU_IOVA_BANK;
		vpu_mem_debug("%s: dev: %p, len: %zx, given_iova start ~ end(mask): %llx ~ %llx\n",
			__func__, &pdev->dev,
			len, (u64)given_iova, (u64)mask);
	}

	if (!dyn_alloc) {
		ret = vpu_map_fixed_iommu(pdev, sg, nents, given_iova);
		if (!ret) {
			if (fixed)
				*fixed = true;
			dev_info(&pdev->dev,
				"%s: size: %lx, mapped iova: 0x%llx (fixed)\n",
				__func__, len, (u64)given_iova);
			return given_iova;
		}
		dev_info(&pdev->dev,
			"%s: fixed iommu map failed (%d), falling back to dma_map\n",
			__func__, ret);
	}

	if (fixed)
		*fixed = false;

	dma_set_mask_and_coherent(&pdev->dev, mask);

	ret = dma_map_sg_attrs(&pdev->dev, sg, nents,
		DMA_BIDIRECTIONAL, DMA_ATTR_SKIP_CPU_SYNC);

	if (ret <= 0) {
		dev_info(&pdev->dev,
			"%s: dma_map_sg_attrs: failed with %d\n",
			__func__, ret);
		return 0;
	}

	iova = sg_dma_address(&sg[0]);

	if (given_iova == iova)
		match = true;

	dev_info(&pdev->dev,
		"%s: sg_dma_address: size: %lx, mapped iova: 0x%llx %s\n",
		__func__, len, (u64)iova,
		dyn_alloc ? "(dynamic alloc)" :
		(match ? "(static alloc)" : "(unexpected)"));

	if (!dyn_alloc && !match)
		vpu_aee_warn("VPU", "iova mapping error");

	return iova;
}

static dma_addr_t
vpu_map_to_iova(struct platform_device *pdev, void *addr, size_t len,
	dma_addr_t given_iova, struct sg_table *sgt, bool *fixed)
{
	dma_addr_t iova = 0;
	int ret;

	if (!sgt)
		goto out;

	ret = vpu_map_kva_to_sgt(addr, len, sgt);

	if (ret)
		goto out;

	iova = vpu_map_sg_to_iova(pdev, sgt->sgl, sgt->nents, len, given_iova,
		fixed);
out:
	return iova;
}

dma_addr_t vpu_iova_alloc(struct platform_device *pdev,
	struct vpu_iova *i)
{
	int ret = 0;
	dma_addr_t iova = 0;
	/* mt6885, mt6873 maps va to iova */
	unsigned long base = (unsigned long)vpu_drv->bin_va;

	if (!pdev || !i || !i->size)
		goto out;

	iova = i->addr ? i->addr : VPU_IOVA_END;

	i->sgt.sgl = NULL;
	i->m.handle = NULL;
	i->m.va = 0;
	i->m.pa = 0;
	i->m.length = 0;
	i->fixed_map = false;

	/* allocate kvm and map */
	if (i->bin == VPU_MEM_ALLOC) {
		ret = vpu_mem_alloc(pdev, i, iova);
		iova = i->m.pa;
	/* map from vpu firmware loaded at bootloader */
	} else if (i->size) {
		iova = vpu_map_to_iova(pdev,
			(void *)(base + i->bin), i->size, iova,
			&i->sgt, &i->fixed_map);
	} else {
		dev_info(&pdev->dev,
			"%s: unknown setting (%x, %x, %x)\n",
			__func__, i->addr, i->bin, i->size);
		iova = 0;
	}

out:
	return iova;
}

void vpu_iova_free(struct device *dev, struct vpu_iova *i)
{
	vpu_mem_free(&i->m);
	if (i->sgt.sgl) {
		if (i->fixed_map) {
			/* mapped with iommu_map(), undo entry by entry */
			struct iommu_domain *dom;
			struct scatterlist *s;
			unsigned int j;

			dom = iommu_get_domain_for_dev(dev);
			if (dom) {
				s = i->sgt.sgl;
				for (j = 0; j < i->sgt.nents;
				     j++, s = sg_next(s))
					iommu_unmap(dom,
						    sg_dma_address(s),
						    sg_dma_len(s));
			}
		} else {
			dma_unmap_sg_attrs(dev, i->sgt.sgl,
					   i->sgt.nents, DMA_BIDIRECTIONAL,
					   DMA_ATTR_SKIP_CPU_SYNC);
		}
		sg_free_table(&i->sgt);
	}
}

void vpu_iova_sync_for_device(struct device *dev,
	struct vpu_iova *i)
{
	dma_sync_sg_for_device(dev, i->sgt.sgl, i->sgt.nents,
		DMA_TO_DEVICE);
}

void vpu_iova_sync_for_cpu(struct device *dev,
	struct vpu_iova *i)
{
	dma_sync_sg_for_cpu(dev, i->sgt.sgl, i->sgt.nents,
		DMA_FROM_DEVICE);
}

int vpu_iova_dts(struct platform_device *pdev,
	const char *name, struct vpu_iova *i)
{
	if (of_property_read_u32_array(pdev->dev.of_node,
			name, &i->addr, 3)) {
		dev_info(&pdev->dev, "%s: vpu: unable to get %s\n",
			__func__, name);
		return -ENODEV;
	}

	dev_info(&pdev->dev, "%s: %s: addr: %08xh, size: %08xh, bin: %08xh\n",
		__func__, name, i->addr, i->size, i->bin);

	return 0;
}

/*
 * vpu_iova_dts_optional() - read an optional "addr size bin" DT triplet
 * @pdev: platform device
 * @name: DT property name
 * @i: iova descriptor to fill
 *
 * 6.12 port: "iram-data" and "algo" are not present in cannon-stock.dtsi.
 * Instead of failing the whole probe, report success and leave size == 0 so
 * the caller can skip the mapping.
 */
int vpu_iova_dts_optional(struct platform_device *pdev,
	const char *name, struct vpu_iova *i)
{
	memset(i, 0, sizeof(*i));

	if (of_property_read_u32_array(pdev->dev.of_node,
			name, &i->addr, 3)) {
		dev_info(&pdev->dev, "%s: optional %s is not present in DT\n",
			__func__, name);
		return 0;
	}

	dev_info(&pdev->dev, "%s: %s: addr: %08xh, size: %08xh, bin: %08xh\n",
		__func__, name, i->addr, i->size, i->bin);

	return 0;
}

void *vpu_vmap(phys_addr_t start, size_t size,
	unsigned int memtype)
{
	struct page **pages = NULL;
	phys_addr_t page_start = 0;
	unsigned int page_count = 0;
	pgprot_t prot;
	unsigned int i;
	void *vaddr = NULL;

	if (!size) {
		pr_warn("%s: input size should not be zero\n", __func__);
		return NULL;
	}

	page_start = start - offset_in_page(start);
	page_count = DIV_ROUND_UP(size + offset_in_page(start), PAGE_SIZE);

	if (memtype)
		prot = pgprot_noncached(PAGE_KERNEL);
	else
		prot = pgprot_writecombine(PAGE_KERNEL);

	pages = kmalloc_array(page_count, sizeof(struct page *), GFP_KERNEL);
	if (!pages)
		return NULL;

	for (i = 0; i < page_count; i++) {
		phys_addr_t addr = page_start + i * PAGE_SIZE;

		pages[i] = pfn_to_page(addr >> PAGE_SHIFT);
	}

	vaddr = vmap(pages, page_count, VM_MAP, prot);
	kfree(pages);
	if (!vaddr) {
		pr_err("%s: failed to get vaddr from vmap\n", __func__);
		return NULL;
	}
	/*
	 * Since vmap() uses page granularity, we must add the offset
	 * into the page here, to get the byte granularity address
	 * into the mapping to represent the actual "start" location.
	 */
	return vaddr + offset_in_page(start);
}
