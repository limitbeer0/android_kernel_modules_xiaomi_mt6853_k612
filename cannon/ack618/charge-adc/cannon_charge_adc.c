// SPDX-License-Identifier: GPL-2.0
/* Read-only verification of Cannon MT6360 charger IIO references. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/iio/consumer.h>

static struct platform_device *pdev;
static struct iio_channel *channels[3];
static const char * const names[] = { "vbus", "ibus", "temp-jc" };

static ssize_t sample_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	int i, ret, v[3];

	for (i = 0; i < ARRAY_SIZE(v); ++i) {
		ret = iio_read_channel_processed(channels[i], &v[i]);
		if (ret < 0)
			return ret;
	}
	return sysfs_emit(buf, "vbus_uv=%d ibus_ua=%d junction_c=%d\n",
			  v[0], v[1], v[2]);
}
static DEVICE_ATTR_RO(sample);

static int __init adc_test_init(void)
{
	struct device_node *np;
	int i, ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	np = of_find_node_by_path("/i2c5@11d00000/subpmic@34/charger");
	if (!np)
		return -ENODEV;
	pdev = platform_device_register_simple("cannon-charge-adc", -1, NULL, 0);
	if (IS_ERR(pdev)) {
		of_node_put(np);
		return PTR_ERR(pdev);
	}
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		channels[i] = devm_fwnode_iio_channel_get_by_name(&pdev->dev,
							of_fwnode_handle(np), names[i]);
		if (IS_ERR(channels[i])) {
			ret = PTR_ERR(channels[i]);
			pr_err("cannon-charge-adc: %s unavailable (%d)\n", names[i], ret);
			goto out;
		}
	}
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
MODULE_DESCRIPTION("Cannon MT6360 charger ADC test");
