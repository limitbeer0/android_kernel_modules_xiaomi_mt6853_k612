// SPDX-License-Identifier: GPL-2.0
/* MT6360 HVDCP event and bus telemetry. No DP/DM or voltage requests. */
#include <linux/module.h>
#include <linux/interrupt.h>
#include <linux/power_supply.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/iio/consumer.h>

static struct platform_device *pdev;
static struct iio_channel *channels[3];
static const char * const names[] = { "vbus", "ibus", "temp-jc" };

static atomic_t hv_events = ATOMIC_INIT(0);

static irqreturn_t hv_detect(int irq, void *data)
{
	atomic_inc(&hv_events);
	pr_info_ratelimited("cannon-charge: HVDCP event, check VBUS and PD state\n");
	return IRQ_HANDLED;
}

static int prop(struct power_supply *psy, enum power_supply_property p)
{
	union power_supply_propval val;

	return psy && !power_supply_get_property(psy, p, &val) ? val.intval : -1;
}

static ssize_t sample_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	int i, ret, v[3];

	for (i = 0; i < ARRAY_SIZE(v); ++i) {
		ret = iio_read_channel_processed(channels[i], &v[i]);
		if (ret < 0)
			return ret;
	}
	{
		struct power_supply *pd = power_supply_get_by_name("tcpm-source-psy-2-004e");
		int type = prop(pd, POWER_SUPPLY_PROP_USB_TYPE);
		int online = prop(pd, POWER_SUPPLY_PROP_ONLINE);
		int uv = prop(pd, POWER_SUPPLY_PROP_VOLTAGE_NOW);
		int ua = prop(pd, POWER_SUPPLY_PROP_CURRENT_NOW);

		if (pd)
			power_supply_put(pd);
		return sysfs_emit(buf, "vbus_uv=%d ibus_ua=%d junction_c=%d hv_events=%d "
				  "tcpm_type=%d online=%d contract_uv=%d contract_ua=%d\n",
				  v[0], v[1], v[2], atomic_read(&hv_events), type,
				  online, uv, ua);
	}
}
static DEVICE_ATTR_RO(sample);

static int __init adc_test_init(void)
{
	struct device_node *np;
	struct device *charger;
	int i, ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	np = of_find_node_by_path("/i2c5@11d00000/subpmic@34/charger");
	if (!np)
		return -ENODEV;
	pdev = platform_device_register_simple("cannon-charge-monitor", -1, NULL, 0);
	if (IS_ERR(pdev)) {
		of_node_put(np);
		return PTR_ERR(pdev);
	}
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		channels[i] = devm_fwnode_iio_channel_get_by_name(&pdev->dev,
							of_fwnode_handle(np), names[i]);
		if (IS_ERR(channels[i])) {
			ret = PTR_ERR(channels[i]);
			pr_err("cannon-charge-monitor: %s unavailable (%d)\n", names[i], ret);
			goto out;
		}
	}
	charger = bus_find_device_by_name(&platform_bus_type, NULL, "mt6360-chg.1.auto");
	if (!charger) {
		ret = -ENODEV;
		goto out;
	}
	ret = platform_get_irq_byname(to_platform_device(charger), "hvdcp_det");
	put_device(charger);
	if (ret < 0)
		goto out;
	ret = devm_request_threaded_irq(&pdev->dev, ret, NULL, hv_detect,
					IRQF_ONESHOT, "cannon-hvdcp", pdev);
	if (ret)
		goto out;
	ret = device_create_file(&pdev->dev, &dev_attr_sample);
out:
	of_node_put(np);
	if (ret)
		platform_device_unregister(pdev);
	return ret;
}

static void __exit adc_test_exit(void)
{
	device_remove_file(&pdev->dev, &dev_attr_sample);
	platform_device_unregister(pdev);
}

module_init(adc_test_init);
module_exit(adc_test_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6360 charger monitor");
