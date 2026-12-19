// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/workqueue.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/of_platform.h>
#include <linux/regmap.h>

#define VPU_OP_EN   0x1494
#define VPU_OP_CFG  0x149a
#define VPU_OP_MODE 0x14a0
#define SRCLKEN1 BIT(1)

static struct platform_device *pmic;
static struct regmap *map;
static unsigned int saved;

static bool applied;
static unsigned long deadline;
static void cannon_rf_apply(struct work_struct *work);
static DECLARE_DELAYED_WORK(rf_work, cannon_rf_apply);

static void cannon_rf_apply(struct work_struct *work)
{
	unsigned int mode, en, cfg;
	int ret;

	ret = regmap_read(map, VPU_OP_MODE, &mode);
	if (!ret)
		ret = regmap_read(map, VPU_OP_EN, &en);
	if (!ret)
		ret = regmap_read(map, VPU_OP_CFG, &saved);
	if (ret)
		goto failed;
	if (!(mode & en & SRCLKEN1)) {
		if (time_before(jiffies, deadline)) {
			schedule_delayed_work(&rf_work, msecs_to_jiffies(100));
			return;
		}
		pr_warn("cannon-rf: SRCLKEN1 inactive, mode=%#x en=%#x\n", mode, en);
		return;
	}

	/* MT6853 with MT6315 uses MT6359P VPU as VRFDIG.
	 * Match pmic_buck_vpu_lp(SRCLKEN1, 1, 1, HW_LP) on 4.14.
	 */
	ret = regmap_update_bits(map, VPU_OP_CFG, SRCLKEN1, SRCLKEN1);
	if (!ret)
		ret = regmap_read(map, VPU_OP_CFG, &cfg);
	if (ret || !(cfg & SRCLKEN1)) {
		regmap_update_bits(map, VPU_OP_CFG, SRCLKEN1, saved);
		ret = ret ?: -EIO;
		goto failed;
	}
	pr_info("cannon-rf: VRFDIG OP_CFG %#x -> %#x\n", saved, cfg);
	applied = true;
	return;
failed:
	pr_warn("cannon-rf: VRFDIG config failed: %d\n", ret);
}


static int __init cannon_rf_init(void)
{
	struct device_node *node;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	node = of_find_compatible_node(NULL, NULL, "mediatek,mt6359-pmic");
	if (!node)
		return -ENODEV;
	pmic = of_find_device_by_node(node);
	of_node_put(node);
	if (!pmic)
		return -ENODEV;
	map = dev_get_regmap(pmic->dev.parent, NULL);
	ret = -ENODEV;
	if (!map)
		goto put;
	/* Firmware can enable SRCLKEN1 after first-stage init. */
	deadline = jiffies + 90 * HZ;
	schedule_delayed_work(&rf_work, 0);
	return 0;
put:
	put_device(&pmic->dev);
	return ret;
}

static void __exit cannon_rf_exit(void)
{
	cancel_delayed_work_sync(&rf_work);
	if (applied && regmap_update_bits(map, VPU_OP_CFG, SRCLKEN1, saved))
		pr_err("cannon-rf: VRFDIG restore failed\n");
	put_device(&pmic->dev);
}
module_init(cannon_rf_init);
module_exit(cannon_rf_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359P VRFDIG low-power policy");
