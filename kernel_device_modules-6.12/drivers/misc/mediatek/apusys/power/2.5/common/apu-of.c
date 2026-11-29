// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2020 MediaTek Inc.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/of_address.h>
#include <linux/of_device.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/regulator/coupler.h>

#include "apu_log.h"
#include "apu_of.h"
#include "apu_plat.h"
#include "apu_common.h"
#include "apu_dbg.h"

static void _apu_buck_clk_put(struct apu_clk **dst)
{
	struct apu_clk *clock;
	int i;

	if (!dst || IS_ERR_OR_NULL(*dst))
		return;
	clock = *dst;
	for (i = 0; i < clock->clk_num; i++)
		if (!IS_ERR_OR_NULL(clock->clks[i].clk))
			clk_put(clock->clks[i].clk);
	kfree(clock->clks);
	clock->clks = NULL;
	clock->clk_num = 0;
	if (clock->mixpll && clock->mixpll->regs) {
		iounmap(clock->mixpll->regs);
		clock->mixpll->regs = NULL;
	}
	if (clock->dynamic_alloc) {
		kfree(clock);
		*dst = NULL;
	}
}

static int _apu_apmix_pll_init(struct apu_clk **dst)
{
	struct device *dev = (*dst)->dev;
	struct device_node *np;
	void __iomem *base;

	if (!(*dst)->mixpll)
		return -EINVAL;
	np = of_parse_phandle(dev->of_node, "mediatek,apmixed", 0);
	if (!np)
		return -EINVAL;
	base = of_iomap(np, 0);
	of_node_put(np);
	if (!base)
		return -ENOMEM;
	(*dst)->mixpll->regs = base + (*dst)->mixpll->offset;
	return 0;
}

static int _apu_buck_clk_get(struct device *dev, const char *id,
			   int count, struct apu_clk **dst)
{
	struct of_phandle_args spec;
	struct apu_clk *clock;
	int i, ret;

	if (!dst || IS_ERR(*dst))
		return -EINVAL;
	if (!*dst) {
		*dst = kzalloc(sizeof(**dst), GFP_KERNEL);
		if (!*dst)
			return -ENOMEM;
		(*dst)->dynamic_alloc = 1;
	}
	clock = *dst;
	if (clock->clks)
		return -EEXIST;
	/* Static PLL descriptors may start with clk_num=1. Count acquired refs only. */
	clock->clk_num = 0;
	clock->clks = kcalloc(count, sizeof(*clock->clks), GFP_KERNEL);
	if (!clock->clks) {
		ret = -ENOMEM;
		goto undo;
	}
	clock->dev = dev;
	for (i = 0; i < count; i++) {
		ret = of_parse_phandle_with_args(dev->of_node, id, "#clock-cells", i, &spec);
		if (ret)
			goto undo;
		clock->clks[i].clk = of_clk_get_from_provider(&spec);
		of_node_put(spec.np);
		if (IS_ERR(clock->clks[i].clk)) {
			ret = PTR_ERR(clock->clks[i].clk);
			goto undo;
		}
		clock->clks[i].id = __clk_get_name(clock->clks[i].clk);
		clock->clk_num++;
	}
	if (!strcmp(id, APMIX_PLL_NODE)) {
		ret = _apu_apmix_pll_init(dst);
		if (ret)
			goto undo;
	}
	return 0;
undo:
	_apu_buck_clk_put(dst);
	return ret;
}

static bool _apu_is_ancestor_of(struct device_node *test_ancestor,
			      struct device_node *child)
{
	of_node_get(child);
	while (child) {
		if (child == test_ancestor) {
			of_node_put(child);
			return true;
		}
		child = of_get_next_parent(child);
	}
	return false;
}

int of_apu_clk_get(struct device *dev, const char *id, struct apu_clk **dst)
{
	int count = 0, ret = 0;

	if (!of_find_property(dev->of_node, id, NULL))
		return 0;
	count = of_count_phandle_with_args(dev->of_node, id, "#clock-cells");
	if (count <= 0)
		return count ? count : -EINVAL;
	if (count > 0) {
		aclk_info(dev, "[%s] %s has %d clks\n", __func__, id, count);
		ret = _apu_buck_clk_get(dev, id, count, dst);
	}
	return ret;
}

void of_apu_clk_put(struct apu_clk **dst)
{
	if (dst && !IS_ERR_OR_NULL(*dst))
		_apu_buck_clk_put(dst);
}

int of_apu_cg_get(struct device *dev,	struct apu_cgs **dst)
{
	int ret = 0, idx = 0;

	if (!(*dst)) {
		aclk_info(dev, "[%s] has no cg\n", __func__);
		return 0;
	}

	(*dst)->dev = dev;
	for (idx = 0; idx < (*dst)->clk_num; idx++) {

		(*dst)->cgs[idx].regs =
			ioremap((*dst)->cgs[idx].phyaddr, PAGE_SIZE);
		if (!((*dst)->cgs[idx].regs)) {
			aclk_err(dev, "[%s] cannot iomap pa:0x%llx\n",
					__func__, (*dst)->cgs[idx].phyaddr);
			ret = -ENOMEM;
			while (--idx >= 0) {
				iounmap((*dst)->cgs[idx].regs);
				(*dst)->cgs[idx].regs = NULL;
			}
			break;
		}
	}

	return ret;

}

void of_apu_cg_put(struct apu_cgs **dst)
{
	int idx = 0;

	if (!dst || IS_ERR_OR_NULL(*dst))
		return;
	for (idx = 0; idx < (*dst)->clk_num; idx++) {
		if ((*dst)->cgs[idx].regs)
			iounmap((*dst)->cgs[idx].regs);
		(*dst)->cgs[idx].regs = NULL;
	}
}

void of_apu_regulator_put(struct apu_regulator *reg)
{
	if (IS_ERR_OR_NULL(reg) || IS_ERR_OR_NULL(reg->vdd))
		return;
	if (reg->notifier_registered) {
		regulator_apu_unregister_notifier(reg->notify_reg, &reg->nb);
		reg->notifier_registered = false;
	}
	if (reg->work_initialized) {
		cancel_work_sync(&reg->deffer_work);
		reg->work_initialized = false;
	}
	if (reg->enabled)
		regulator_disable(reg->vdd);
	reg->enabled = 0;
	regulator_put(reg->vdd);
	reg->vdd = NULL;
}

int of_apu_regulator_get(struct device *dev, struct apu_regulator *reg,
			unsigned long def_volt, ulong def_freq)
{
	unsigned long next_freq = def_freq + KHZ, next_volt = def_volt;
	int ret;

	if (IS_ERR_OR_NULL(reg))
		return 0;
	reg->vdd = regulator_get_optional(dev, reg->name);
	if (IS_ERR(reg->vdd))
		return PTR_ERR(reg->vdd);
	reg->cur_volt = regulator_get_voltage(reg->vdd);
	if (reg->cur_volt < 0) {
		ret = reg->cur_volt;
		goto undo;
	}
	if (!reg->def_volt)
		reg->def_volt = def_volt;
	if (!reg->shut_volt)
		reg->shut_volt = def_volt;
	if (reg->constrain_band && !reg->constrain_volt) {
		ret = apu_get_recommend_freq_volt(dev, &next_freq, &next_volt, 0);
		/* A fixed single OPP has no next point; use its actual voltage. */
		if (ret && dev_pm_opp_get_opp_count(dev) != 1)
			goto undo;
		reg->constrain_volt = ret ? def_volt : next_volt;
	}
	if (reg->deffer_func) {
		INIT_WORK(&reg->deffer_work, reg->deffer_func);
		reg->work_initialized = true;
	}
	if (reg->notify_reg) {
		BLOCKING_INIT_NOTIFIER_HEAD(&reg->notify_reg->nf_head);
		reg->nb.notifier_call = reg->notify_func;
		ret = regulator_apu_register_notifier(reg->notify_reg, &reg->nb);
		if (ret)
			goto undo;
		reg->notifier_registered = true;
	}
	return 0;
undo:
	of_apu_regulator_put(reg);
	return ret;
}

/**
 * of_link_to_phandle - Add device link to supplier from supplier phandle
 * @dev: consumer device
 * @sup_np: phandle to supplier device tree node
 *
 * Given a phandle to a supplier device tree node (@sup_np), this function
 * finds the device that owns the supplier device tree node and creates a
 * device link from @dev consumer device to the supplier device. This function
 * doesn't create device links for invalid scenarios such as trying to create a
 * link with a parent device as the consumer of its child device. In such
 * cases, it returns an error.
 *
 * Returns:
 * - 0 if link successfully created to supplier
 * - -EAGAIN if linking to the supplier should be reattempted
 * - -EINVAL if the supplier link is invalid and should not be created
 * - -ENODEV if there is no device that corresponds to the supplier phandle
 */
int of_apu_link(struct device *dev, struct device_node *con_np,
		struct device_node *sup_np, u32 dl_flags)
{
	struct platform_device *con, *sup;
	struct device_link *link;
	int ret = -EPROBE_DEFER;

	if (!sup_np || !con_np)
		return -EINVAL;
	if (_apu_is_ancestor_of(con_np, sup_np))
		return -EINVAL;
	con = of_find_device_by_node(con_np);
	sup = of_find_device_by_node(sup_np);
	if (!con || !sup)
		goto put;
	if (!of_node_check_flag(sup_np, OF_POPULATED) ||
	    !of_node_check_flag(con_np, OF_POPULATED))
		goto put;
#if IS_ENABLED(CONFIG_CANNON_BRINGUP)
	dl_flags &= ~DL_FLAG_STATELESS;
	dl_flags |= DL_FLAG_AUTOREMOVE_CONSUMER;
#endif
	link = device_link_add(&con->dev, &sup->dev, dl_flags);
	ret = link ? 0 : -EINVAL;
put:
	if (con)
		put_device(&con->dev);
	if (sup)
		put_device(&sup->dev);
	if (ret)
		return dev_err_probe(dev, ret, "APU link %pOF -> %pOF unavailable\n",
			con_np, sup_np);
	return 0;
}
