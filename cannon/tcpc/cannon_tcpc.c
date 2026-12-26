// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020 MediaTek Inc.
 *
 * Author: ChiYuan Huang <cy_huang@richtek.com>
 */

#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/i2c.h>
#include <linux/of_irq.h>
#include <linux/regmap.h>
#include <linux/usb/tcpci.h>
#include <linux/usb/tcpm.h>

#define MT6360_REG_PHYCTRL1	0x80
#define MT6360_REG_PHYCTRL3	0x82
#define MT6360_REG_PHYCTRL7	0x86
#define MT6360_REG_VCONNCTRL1	0x8C
#define MT6360_REG_MODECTRL2	0x8F
#define MT6360_REG_SWRESET	0xA0
#define MT6360_REG_DEBCTRL1	0xA1
#define MT6360_REG_DRPCTRL1	0xA2
#define MT6360_REG_DRPCTRL2	0xA3
#define MT6360_REG_I2CTORST	0xBF
#define MT6360_REG_PHYCTRL11	0xCA
#define MT6360_REG_RXCTRL1	0xCE
#define MT6360_REG_RXCTRL2	0xCF
#define MT6360_REG_CTDCTRL2	0xEC

/* MT6360_REG_VCONNCTRL1 */
#define MT6360_VCONNCL_ENABLE	BIT(0)
/* MT6360_REG_RXCTRL2 */
#define MT6360_OPEN40M_ENABLE	BIT(7)
/* MT6360_REG_CTDCTRL2 */
#define MT6360_RPONESHOT_ENABLE	BIT(6)

struct mt6360_tcpc_info {
	struct tcpci_data tdata;
	struct tcpci *tcpci;
	struct delayed_work resample;
	struct delayed_work check_alerts;
	struct device *dev;
	int irq;
};

static inline int mt6360_tcpc_write16(struct regmap *regmap,
				      unsigned int reg, u16 val)
{
	return regmap_raw_write(regmap, reg, &val, sizeof(u16));
}

/* ACK tcpci_init caches the mask but leaves programming to the bus driver. */
static int cannon_alerts(struct mt6360_tcpc_info *mti, bool enable)
{
	u16 mask = TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_TX_FAILED |
		   TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_RX_STATUS |
		   TCPC_ALERT_RX_HARD_RST | TCPC_ALERT_CC_STATUS |
		   TCPC_ALERT_POWER_STATUS;

	return mt6360_tcpc_write16(mti->tdata.regmap, TCPC_ALERT_MASK,
				   enable ? mask : 0);
}

static int mt6360_tcpc_init(struct tcpci *tcpci, struct tcpci_data *tdata)
{
	struct regmap *regmap = tdata->regmap;
	int ret;

	ret = regmap_write(regmap, MT6360_REG_SWRESET, 0x01);
	if (ret)
		return ret;

	/* after reset command, wait 1~2ms to wait IC action */
	usleep_range(1000, 2000);

	/* write all alert to masked */
	ret = mt6360_tcpc_write16(regmap, TCPC_ALERT_MASK, 0);
	if (ret)
		return ret;

	/* config I2C timeout reset enable , and timeout to 200ms */
	ret = regmap_write(regmap, MT6360_REG_I2CTORST, 0x8F);
	if (ret)
		return ret;

	/* config CC Detect Debounce : 26.7*val us */
	ret = regmap_write(regmap, MT6360_REG_DEBCTRL1, 0x10);
	if (ret)
		return ret;

	/* DRP Toggle Cycle : 51.2 + 6.4*val ms */
	ret = regmap_write(regmap, MT6360_REG_DRPCTRL1, 4);
	if (ret)
		return ret;

	/* DRP Duyt Ctrl : dcSRC: /1024 */
	ret = mt6360_tcpc_write16(regmap, MT6360_REG_DRPCTRL2, 330);
	if (ret)
		return ret;

	/* Enable VCONN Current Limit function */
	ret = regmap_update_bits(regmap, MT6360_REG_VCONNCTRL1, MT6360_VCONNCL_ENABLE,
				 MT6360_VCONNCL_ENABLE);
	if (ret)
		return ret;

	/* Enable cc open 40ms when pmic send vsysuv signal */
	ret = regmap_update_bits(regmap, MT6360_REG_RXCTRL2, MT6360_OPEN40M_ENABLE,
				 MT6360_OPEN40M_ENABLE);
	if (ret)
		return ret;

	/* Enable Rpdet oneshot detection */
	ret = regmap_update_bits(regmap, MT6360_REG_CTDCTRL2, MT6360_RPONESHOT_ENABLE,
				 MT6360_RPONESHOT_ENABLE);
	if (ret)
		return ret;

	/* BMC PHY */
	ret = mt6360_tcpc_write16(regmap, MT6360_REG_PHYCTRL1, 0x3A70);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6360_REG_PHYCTRL3,  0x82);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6360_REG_PHYCTRL7, 0x36);
	if (ret)
		return ret;

	ret = mt6360_tcpc_write16(regmap, MT6360_REG_PHYCTRL11, 0x3C60);
	if (ret)
		return ret;

	ret = regmap_write(regmap, MT6360_REG_RXCTRL1, 0xE8);
	if (ret)
		return ret;

	/* Set shipping mode off, AUTOIDLE on */
	return regmap_write(regmap, MT6360_REG_MODECTRL2, 0x7A);
}

/* A cable present during PORT_RESET_WAIT_OFF can settle before TCPM
 * enters SNK_UNATTACHED. Re-read levels once after the reset window.
 */
static void cannon_resample(struct work_struct *work)
{
	struct mt6360_tcpc_info *mti = container_of(to_delayed_work(work),
						    struct mt6360_tcpc_info, resample);
	struct tcpm_port *port = tcpci_get_tcpm_port(mti->tcpci);

	tcpm_vbus_change(port);
	tcpm_cc_change(port);
}

/* A TCPC reset can leave ALERT asserted before the falling-edge EINT
 * is armed. Check the masks even when no further edge is delivered.
 */
static void cannon_check_alerts(struct work_struct *work)
{
	struct mt6360_tcpc_info *mti = container_of(to_delayed_work(work),
						    struct mt6360_tcpc_info, check_alerts);
	struct regmap *map = mti->tdata.regmap;
	unsigned int power, mask;

	if (regmap_read(map, TCPC_POWER_STATUS_MASK, &power) ||
	    regmap_read(map, TCPC_ALERT_MASK, &mask))
		goto again;
	if (power == 0xff || !mask) {
		disable_irq(mti->irq);
		if (!regmap_read(map, TCPC_POWER_STATUS_MASK, &power) && power == 0xff)
			tcpm_tcpc_reset(tcpci_get_tcpm_port(mti->tcpci));
		if (!regmap_read(map, TCPC_POWER_STATUS_MASK, &power) &&
		    power == TCPC_POWER_STATUS_VBUS_PRES && !cannon_alerts(mti, true)) {
			dev_info_ratelimited(mti->dev, "restored TCPC alerts after reset\n");
			mod_delayed_work(system_freezable_wq, &mti->resample,
					 msecs_to_jiffies(1250));
		}
		enable_irq(mti->irq);
	}
again:
	queue_delayed_work(system_freezable_wq, &mti->check_alerts, 2 * HZ);
}

static irqreturn_t mt6360_irq(int irq, void *dev_id)
{
	struct mt6360_tcpc_info *mti = dev_id;

	return tcpci_irq(mti->tcpci);
}

/* Cannon exposes the TCPCI bank as an independent I2C client.
 * The alert line belongs to the existing /tcpc_pd board node.
 */
static const struct regmap_config cannon_map = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
};

static int mt6360_tcpc_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct mt6360_tcpc_info *mti;
	struct device_node *np;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") || client->addr != 0x4e)
		return -ENODEV;
	if (i2c_smbus_read_word_data(client, TCPC_VENDOR_ID) != 0x29cf ||
	    i2c_smbus_read_word_data(client, TCPC_PRODUCT_ID) != 0x6360)
		return -ENODEV;
	mti = devm_kzalloc(dev, sizeof(*mti), GFP_KERNEL);
	if (!mti)
		return -ENOMEM;
	mti->dev = dev;
	mti->tdata.regmap = devm_regmap_init_i2c(client, &cannon_map);
	if (IS_ERR(mti->tdata.regmap))
		return PTR_ERR(mti->tdata.regmap);
	np = of_find_node_by_path("/tcpc_pd");
	if (!np)
		return -ENODEV;
	mti->irq = of_irq_get(np, 0);
	of_node_put(np);
	if (mti->irq <= 0)
		return mti->irq ?: -EINVAL;

	mti->tdata.init = mt6360_tcpc_init;
	mti->tcpci = tcpci_register_port(dev, &mti->tdata);
	if (IS_ERR(mti->tcpci)) {
		dev_err(dev, "Failed to register tcpci port\n");
		return PTR_ERR(mti->tcpci);
	}

	ret = devm_request_threaded_irq(mti->dev, mti->irq, NULL, mt6360_irq, IRQF_ONESHOT,
					dev_name(dev), mti);
	if (ret) {
		dev_err(mti->dev, "Failed to register irq\n");
		tcpci_unregister_port(mti->tcpci);
		return ret;
	}

	ret = cannon_alerts(mti, true);
	if (ret) {
		devm_free_irq(dev, mti->irq, mti);
		tcpci_unregister_port(mti->tcpci);
		return ret;
	}
	INIT_DELAYED_WORK(&mti->resample, cannon_resample);
	INIT_DELAYED_WORK(&mti->check_alerts, cannon_check_alerts);
	queue_delayed_work(system_freezable_wq, &mti->resample, msecs_to_jiffies(1250));
	queue_delayed_work(system_freezable_wq, &mti->check_alerts, 2 * HZ);
	device_init_wakeup(dev, true);
	i2c_set_clientdata(client, mti);
	dev_info(dev, "Cannon TCPM sink registered, IRQ %d\n", mti->irq);

	return 0;
}

static void mt6360_tcpc_remove(struct i2c_client *client)
{
	struct mt6360_tcpc_info *mti = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&mti->check_alerts);
	cancel_delayed_work_sync(&mti->resample);
	cannon_alerts(mti, false);
	device_init_wakeup(mti->dev, false);
	devm_free_irq(mti->dev, mti->irq, mti);
	tcpci_unregister_port(mti->tcpci);
}

static int __maybe_unused mt6360_tcpc_suspend(struct device *dev)
{
	struct mt6360_tcpc_info *mti = dev_get_drvdata(dev);

	if (device_may_wakeup(dev))
		enable_irq_wake(mti->irq);

	return 0;
}

static int __maybe_unused mt6360_tcpc_resume(struct device *dev)
{
	struct mt6360_tcpc_info *mti = dev_get_drvdata(dev);

	if (device_may_wakeup(dev))
		disable_irq_wake(mti->irq);
	mod_delayed_work(system_freezable_wq, &mti->check_alerts, 0);

	return 0;
}

static SIMPLE_DEV_PM_OPS(mt6360_tcpc_pm_ops, mt6360_tcpc_suspend, mt6360_tcpc_resume);

static const struct of_device_id __maybe_unused mt6360_tcpc_of_id[] = {
	{ .compatible = "mediatek,usb_type_c", },
	{},
};
MODULE_DEVICE_TABLE(of, mt6360_tcpc_of_id);

static struct i2c_driver mt6360_tcpc_driver = {
	.driver = {
		.name = "cannon-tcpc",
		.pm = &mt6360_tcpc_pm_ops,
		.of_match_table = mt6360_tcpc_of_id,
	},
	.probe = mt6360_tcpc_probe,
	.remove = mt6360_tcpc_remove,
};
module_i2c_driver(mt6360_tcpc_driver);

MODULE_AUTHOR("ChiYuan Huang <cy_huang@richtek.com>");
MODULE_DESCRIPTION("MT6360 USB Type-C Port Controller Interface Driver");
MODULE_LICENSE("GPL v2");
