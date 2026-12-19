// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>
#include "flashlight-core.h"

/* MT6360 FLED, torch mode only. Leave strobe and boost settings alone. */
#define FLED_EN 0x37e
#define TORCH BIT(3)
#define STROBE BIT(2)
#define MAX_LEVEL 3
static struct regmap *map;
static DEFINE_MUTEX(lock);
/* Only FLED1 passed the board test. FLED2 asserted FLEDLVF. */
static struct flashlight_device_id id = {0, 0, 0, "flashlights-mt6360", 0, 1};
static int level, timeout_ms, users;
static bool active;
static unsigned long deadline;

static int set_channel(bool on)
{
	unsigned int en;
	int ret;

	ret = regmap_read(map, FLED_EN, &en);
	if (ret || (en & STROBE))
		return ret ?: -EBUSY;
	if (on) {
		ret = regmap_update_bits(map, 0x375, GENMASK(4, 0), 2 * level);
		if (ret)
			return ret;
	}
	ret = regmap_update_bits(map, FLED_EN, TORCH | GENMASK(1, 0),
				 on ? TORCH | BIT(1) : 0);
	if (!ret)
		active = on;
	return ret;
}

static void monitor(struct work_struct *work);
static DECLARE_DELAYED_WORK(check_work, monitor);

static void monitor(struct work_struct *work)
{
	unsigned int status;
	int ret;

	mutex_lock(&lock);
	if (!active)
		goto out;
	ret = regmap_read(map, 0x3e9, &status);
	if (ret || (status & (BIT(7) | BIT(3))) ||
	    (deadline && time_after_eq(jiffies, deadline))) {
		if (set_channel(false))
			pr_err_ratelimited("cannon-torch: turn off failed\n");
	}
	if (active)
		schedule_delayed_work(&check_work, msecs_to_jiffies(50));
out:
	mutex_unlock(&lock);
}

static void all_off(void)
{
	cancel_delayed_work_sync(&check_work);
	mutex_lock(&lock);
	if (set_channel(false))
		pr_err("cannon-torch: turn off failed\n");
	mutex_unlock(&lock);
}

static int control(unsigned int cmd, unsigned long arg)
{
	struct flashlight_dev_arg *a = (void *)arg;
	int ch = a->channel, ret = 0;

	if (ch != 0)
		return -EINVAL;
	mutex_lock(&lock);
	switch (cmd) {
	case FLASH_IOC_SET_DUTY:
		level = clamp(a->arg, 0, MAX_LEVEL);
		if (active)
			ret = set_channel(true);
		break;
	case FLASH_IOC_SET_TIME_OUT_TIME_MS:
		timeout_ms = clamp(a->arg, 0, 60000);
		break;
	case FLASH_IOC_SET_ONOFF:
		ret = set_channel(a->arg > 0);
		if (!ret && active) {
			deadline = timeout_ms ? jiffies + msecs_to_jiffies(timeout_ms) : 0;
			mod_delayed_work(system_wq, &check_work, msecs_to_jiffies(15));
		}
		break;
	case FLASH_IOC_SET_SCENARIO:
		break;
	case FLASH_IOC_GET_DUTY_NUMBER:
		a->arg = MAX_LEVEL + 1;
		break;
	case FLASH_IOC_GET_MAX_TORCH_DUTY:
		a->arg = MAX_LEVEL;
		break;
	case FLASH_IOC_GET_DUTY_CURRENT:
		a->arg = 25 * (1 + clamp(a->arg, 0, MAX_LEVEL));
		break;
	case FLASH_IOC_IS_CHARGER_READY:
		a->arg = FLASHLIGHT_CHARGER_READY;
		break;
	default:
		ret = -EOPNOTSUPP;
	}
	mutex_unlock(&lock);
	return ret;
}

static int driver(int set)
{
	bool off;

	mutex_lock(&lock);
	if (set)
		users++;
	else if (users)
		users--;
	off = !users;
	mutex_unlock(&lock);
	if (off)
		all_off();
	return 0;
}

static int open_dev(void) { return 0; }
static ssize_t no_strobe(struct flashlight_arg arg) { return -EOPNOTSUPP; }
static struct flashlight_operations ops = {
	.flashlight_open = open_dev,
	.flashlight_release = open_dev,
	.flashlight_ioctl = control,
	.flashlight_strobe_store = no_strobe,
	.flashlight_set_driver = driver,
};

static int probe(struct platform_device *pdev)
{
	int ret;
	unsigned int en;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	map = dev_get_regmap(pdev->dev.parent, NULL);
	if (!map)
		return -ENODEV;
	ret = regmap_read(map, FLED_EN, &en);
	if (ret || (en & (TORCH | STROBE)))
		return ret ?: -EBUSY;
	return flashlight_dev_register_by_device_id(&id, &ops);
}

static void shutdown(struct platform_device *pdev) { all_off(); }
static void remove_dev(struct platform_device *pdev)
{
	flashlight_dev_unregister_by_device_id(&id);
	all_off();
}

static struct platform_driver torch_driver = {
	.driver = { .name = "mt6360-led" },
	.probe = probe,
	.remove = remove_dev,
	.shutdown = shutdown,
};
module_platform_driver(torch_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6360 torch bridge");
