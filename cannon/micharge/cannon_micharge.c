// SPDX-License-Identifier: GPL-2.0
/* Read-only MIUI USB supply for Cannon. Never programs the charger. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/iio/consumer.h>
#include <linux/of.h>
#include <linux/workqueue.h>

#define MTK "mt6360-chg.1.auto"
#define PD "tcpm-source-psy-2-004e"
static struct platform_device *pdev;
static struct power_supply *usb;
static struct iio_channel *vbus, *ibus;
static struct delayed_work refresh;
static int online, kind, fast = -1;
static bool stopping;

static int prop(struct power_supply *psy, enum power_supply_property key)
{
	union power_supply_propval v;

	return psy && !power_supply_get_property(psy, key, &v) ? v.intval : -1;
}

static const char *real_name(int type)
{
	switch (type) {
	case POWER_SUPPLY_USB_TYPE_PD: return "USB_PD";
	case POWER_SUPPLY_USB_TYPE_SDP: return "USB";
	case POWER_SUPPLY_USB_TYPE_CDP: return "USB_CDP";
	case POWER_SUPPLY_USB_TYPE_DCP: return "USB_DCP";
	default: return "Unknown";
	}
}

static ssize_t quick_charge_type_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(fast) == 1);
}
static DEVICE_ATTR_RO(quick_charge_type);

static ssize_t real_type_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", real_name(READ_ONCE(kind)));
}
static DEVICE_ATTR_RO(real_type);

static struct attribute *mi_attrs[] = {
	&dev_attr_quick_charge_type.attr, &dev_attr_real_type.attr, NULL,
};
ATTRIBUTE_GROUPS(mi);

static enum power_supply_property props[] = {
	POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_USB_TYPE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CURRENT_NOW,
};

static int get_prop(struct power_supply *psy, enum power_supply_property key,
		    union power_supply_propval *v)
{
	switch (key) {
	case POWER_SUPPLY_PROP_ONLINE:
		v->intval = READ_ONCE(online);
		return 0;
	case POWER_SUPPLY_PROP_USB_TYPE:
		v->intval = READ_ONCE(kind);
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		v->intval = 0;
		if (!READ_ONCE(online))
			return 0;
		return iio_read_channel_processed(key == POWER_SUPPLY_PROP_VOLTAGE_NOW ?
						  vbus : ibus, &v->intval);
	default:
		return -EINVAL;
	}
}

static const struct power_supply_desc desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN) | BIT(POWER_SUPPLY_USB_TYPE_PD) |
		     BIT(POWER_SUPPLY_USB_TYPE_SDP) | BIT(POWER_SUPPLY_USB_TYPE_CDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP),
	.properties = props,
	.num_properties = ARRAY_SIZE(props),
	.get_property = get_prop,
};

static void sample(struct work_struct *work)
{
	struct power_supply *chg = power_supply_get_by_name(MTK);
	struct power_supply *pd = power_supply_get_by_name(PD);
	int on = prop(chg, POWER_SUPPLY_PROP_ONLINE) == 1;
	int type = on ? prop(chg, POWER_SUPPLY_PROP_USB_TYPE) : 0;
	int mv = 0, bus = 0, quick = 0;

	if (type < 0)
		type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
	if (on && prop(pd, POWER_SUPPLY_PROP_ONLINE) == 1 &&
	    prop(pd, POWER_SUPPLY_PROP_USB_TYPE) == POWER_SUPPLY_USB_TYPE_PD) {
		mv = prop(pd, POWER_SUPPLY_PROP_VOLTAGE_NOW) / 1000;
		if (mv == 9000 && prop(pd, POWER_SUPPLY_PROP_CURRENT_NOW) > 0 &&
		    !iio_read_channel_processed(vbus, &bus) &&
		    bus >= 8250000 && bus <= 9750000) {
			type = POWER_SUPPLY_USB_TYPE_PD;
			quick = 1;
		} else if (mv == 5000) {
			type = POWER_SUPPLY_USB_TYPE_PD;
		}
	}
	if (pd)
		power_supply_put(pd);
	if (chg)
		power_supply_put(chg);
	if (fast != quick || online != on || kind != type) {
		char real[64];
		char *env[] = { quick ? "POWER_SUPPLY_QUICK_CHARGE_TYPE=1" :
					"POWER_SUPPLY_QUICK_CHARGE_TYPE=0", real, NULL };
		int ret;

		WRITE_ONCE(online, on);
		WRITE_ONCE(kind, type);
		WRITE_ONCE(fast, quick);
		snprintf(real, sizeof(real), "POWER_SUPPLY_REAL_TYPE=%s", real_name(type));
		power_supply_changed(usb);
		ret = kobject_uevent_env(&usb->dev.kobj, KOBJ_CHANGE, env);
		pr_info("cannon-mi: online=%d type=%s quick=%d mv=%d bus=%d event=%d\n",
			on, real_name(type), quick, mv, bus, ret);
	}
	if (!READ_ONCE(stopping) && on)
		queue_delayed_work(system_freezable_wq, &refresh, msecs_to_jiffies(3000));
}

static int changed(struct notifier_block *nb, unsigned long action, void *ptr)
{
	struct power_supply *psy = ptr;

	if (action == PSY_EVENT_PROP_CHANGED && !READ_ONCE(stopping) &&
	    (!strcmp(psy->desc->name, PD) || !strcmp(psy->desc->name, MTK)))
		mod_delayed_work(system_freezable_wq, &refresh, msecs_to_jiffies(250));
	return NOTIFY_OK;
}
static struct notifier_block nb = { .notifier_call = changed };

static int __init mi_init(void)
{
	struct power_supply_config cfg = { .attr_grp = mi_groups };
	struct device_node *np;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	np = of_find_node_by_path("/i2c5@11d00000/subpmic@34/charger");
	if (!np)
		return -ENODEV;
	pdev = platform_device_register_simple("cannon-micharge", -1, NULL, 0);
	if (IS_ERR(pdev)) {
		of_node_put(np);
		return PTR_ERR(pdev);
	}
	vbus = devm_fwnode_iio_channel_get_by_name(&pdev->dev, of_fwnode_handle(np), "vbus");
	ibus = devm_fwnode_iio_channel_get_by_name(&pdev->dev, of_fwnode_handle(np), "ibus");
	of_node_put(np);
	if (IS_ERR(vbus) || IS_ERR(ibus)) {
		ret = IS_ERR(vbus) ? PTR_ERR(vbus) : PTR_ERR(ibus);
		goto fail;
	}
	usb = devm_power_supply_register(&pdev->dev, &desc, &cfg);
	if (IS_ERR(usb)) {
		ret = PTR_ERR(usb);
		goto fail;
	}
	INIT_DELAYED_WORK(&refresh, sample);
	ret = power_supply_reg_notifier(&nb);
	if (!ret) {
		mod_delayed_work(system_freezable_wq, &refresh, 0);
		return 0;
	}
fail:
	platform_device_unregister(pdev);
	return ret;
}

static void __exit mi_exit(void)
{
	WRITE_ONCE(stopping, true);
	power_supply_unreg_notifier(&nb);
	cancel_delayed_work_sync(&refresh);
	platform_device_unregister(pdev);
}
module_init(mi_init);
module_exit(mi_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MIUI USB charge reporting");
