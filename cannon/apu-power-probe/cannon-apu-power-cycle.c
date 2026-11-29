// SPDX-License-Identifier: GPL-2.0-only
/* Balance native APU runtime-PM votes and verify real RPC hardware ready bits. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/delay.h>
#include "apusys_power.h"

#define READY_REG 0x44
#define TOP_READY BIT(0)
#define VPU0_READY BIT(2)
#define VPU1_READY BIT(3)
static int __init cannon_cycle_init(void)
{
	struct device_node *node;
	struct resource res;
	void __iomem *rpc;
	bool held0 = false, held1 = false;
	u32 state;
	int ret, i;

	if (!apusys_power_check())
		return -EPROBE_DEFER;
	node = of_find_compatible_node(NULL, NULL, "mtk68xx,apurpc");
	if (!node)
		return -ENODEV;
	ret = of_address_to_resource(node, 0, &res);
	of_node_put(node);
	if (ret)
		return ret;
	rpc = ioremap(res.start, resource_size(&res));
	if (!rpc)
		return -ENOMEM;
	pr_info("cannon-apu-power-cycle: initial RPC_READY=%#x\n", readl(rpc + READY_REG));
	for (i = 0; i < 2; i++) {
		ret = apu_device_power_on(VPU0);
		if (ret < 0)
			goto out;
		held0 = true;
		state = readl(rpc + READY_REG);
		if ((state & (TOP_READY | VPU0_READY)) != (TOP_READY | VPU0_READY)) {
			ret = -EIO;
			goto out;
		}
		ret = apu_device_power_on(VPU1);
		if (ret < 0)
			goto out;
		held1 = true;
		state = readl(rpc + READY_REG);
		pr_info("cannon-apu-power-cycle: round=%d both on RPC_READY=%#x\n", i, state);
		if ((state & 0xd) != 0xd) {
			ret = -EIO;
			goto out;
		}
		ret = apu_device_power_off(VPU0);
		held0 = false;
		if (ret < 0)
			goto out;
		state = readl(rpc + READY_REG);
		if ((state & (VPU0_READY | VPU1_READY)) != VPU1_READY) {
			ret = -EIO;
			goto out;
		}
		ret = apu_device_power_off(VPU1);
		held1 = false;
		if (ret < 0)
			goto out;
		state = readl(rpc + READY_REG);
		pr_info("cannon-apu-power-cycle: round=%d both off RPC_READY=%#x\n", i, state);
		if (state & (VPU0_READY | VPU1_READY)) {
			ret = -EIO;
			goto out;
		}
		msleep(30);
	}
	ret = 0;
	pr_info("cannon-apu-power-cycle: PASS real VPU0/VPU1 native PM overlap and two balanced hardware cycles\n");
out:
	if (held1)
		apu_device_power_off(VPU1);
	if (held0)
		apu_device_power_off(VPU0);
	if (ret)
		pr_err("cannon-apu-power-cycle: FAIL ret=%d RPC_READY=%#x\n", ret, readl(rpc + READY_REG));
	iounmap(rpc);
	return ret;
}
static void __exit cannon_cycle_exit(void) {}
module_init(cannon_cycle_init);
module_exit(cannon_cycle_exit);
MODULE_LICENSE("GPL");
