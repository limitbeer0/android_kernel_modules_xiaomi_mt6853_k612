// SPDX-License-Identifier: GPL-2.0
/* Cannon MT6360: BC1.2 and fixed PDOs. Do not change CV, MIVR, OVP or charge enable. */
#include <linux/module.h>
#include <linux/iio/consumer.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/workqueue.h>

#define INPUT POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT
#define CHARGE POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT
#define BASE_UA 500000
#define BC12_UA 1500000
#define TCPM_NAME "tcpm-source-psy-2-004e"
#define CHG_NAME "mt6360-chg.1.auto"

static int target;
static int current_step = BASE_UA;
static bool paused, fault;
static struct delayed_work policy_work;

static int read_prop(struct power_supply *psy, enum power_supply_property p)
{
	union power_supply_propval val;
	int rc = power_supply_get_property(psy, p, &val);

	return rc ? INT_MIN : val.intval;
}

static int set_limit(struct power_supply *psy, enum power_supply_property p, int ua)
{
	union power_supply_propval val = { .intval = ua };
	int rc = power_supply_set_property(psy, p, &val);

	if (rc)
		return rc;
	return read_prop(psy, p) == ua ? 0 : -EIO;
}

static struct platform_device *adc_dev;
static struct iio_channel *vbus, *junction;
static unsigned long next_step;
static int last_uv, last_ua;
static bool last_pd;

static int setup_adc(void)
{
	struct device_node *np;
	int ret = 0;

	np = of_find_node_by_path("/i2c5@11d00000/subpmic@34/charger");
	if (!np)
		return -ENODEV;
	adc_dev = platform_device_register_simple("cannon-bc12", -1, NULL, 0);
	if (IS_ERR(adc_dev)) {
		of_node_put(np);
		return PTR_ERR(adc_dev);
	}
	vbus = devm_fwnode_iio_channel_get_by_name(&adc_dev->dev,
						   of_fwnode_handle(np), "vbus");
	junction = devm_fwnode_iio_channel_get_by_name(&adc_dev->dev,
						       of_fwnode_handle(np), "temp-jc");
	of_node_put(np);
	if (IS_ERR(vbus))
		ret = PTR_ERR(vbus);
	else if (IS_ERR(junction))
		ret = PTR_ERR(junction);
	if (ret)
		platform_device_unregister(adc_dev);
	return ret;
}

/* TCPM announces PD before PS_RDY. Wait for steady reported limits and
 * matching bus voltage. Type-C Rp alone must never raise an SDP limit.
 */
static int source_limit(int type)
{
	struct power_supply *pd = power_supply_get_by_name(TCPM_NAME);
	int limit = (type == POWER_SUPPLY_USB_TYPE_DCP ||
		     type == POWER_SUPPLY_USB_TYPE_CDP) ? target : BASE_UA;
	int usb, ua, bus, temp, uv = 5000000;
	bool fixed = false;

	if (pd) {
		usb = read_prop(pd, POWER_SUPPLY_PROP_USB_TYPE);
		if (usb != POWER_SUPPLY_USB_TYPE_C) {
			limit = BASE_UA;
			uv = read_prop(pd, POWER_SUPPLY_PROP_VOLTAGE_NOW);
			ua = read_prop(pd, POWER_SUPPLY_PROP_CURRENT_NOW);
			if (usb == POWER_SUPPLY_USB_TYPE_PD &&
			    read_prop(pd, POWER_SUPPLY_PROP_ONLINE) == 1 &&
			    (uv == 5000000 || uv == 9000000) && ua > BASE_UA) {
				fixed = true;
				limit = min(target, rounddown(ua, 100000));
			}
		}
		power_supply_put(pd);
	}
	if (limit != last_ua || uv != last_uv || fixed != last_pd) {
		last_ua = limit;
		last_uv = uv;
		last_pd = fixed;
		next_step = jiffies + msecs_to_jiffies(1200);
		return BASE_UA;
	}
	if (limit == BASE_UA)
		return BASE_UA;
	if (iio_read_channel_processed(vbus, &bus) < 0 ||
	    iio_read_channel_processed(junction, &temp) < 0 ||
	    temp < 0 || temp >= 65 || bus < uv - uv / 12 || bus > uv + uv / 12)
		return BASE_UA;
	return limit;
}

static bool allowed(struct power_supply *chg, struct power_supply *bat, int requested)
{
	int type = read_prop(chg, POWER_SUPPLY_PROP_USB_TYPE);
	int temp, uv;

	if (!bat || source_limit(type) < requested)
		return false;
	if (read_prop(chg, POWER_SUPPLY_PROP_ONLINE) != 1 ||
	    read_prop(chg, POWER_SUPPLY_PROP_STATUS) != POWER_SUPPLY_STATUS_CHARGING ||
	    read_prop(bat, POWER_SUPPLY_PROP_PRESENT) != 1 ||
	    read_prop(bat, POWER_SUPPLY_PROP_HEALTH) != POWER_SUPPLY_HEALTH_GOOD)
		return false;

	temp = read_prop(bat, POWER_SUPPLY_PROP_TEMP);
	uv = read_prop(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW);
	return temp >= 150 && temp < 400 && uv >= 3500000 && uv < 4200000;
}

/* Only lower limits owned by this policy. Never undo a stricter limit. */
static void fallback(struct power_supply *chg)
{
	int a = read_prop(chg, INPUT);
	int c = read_prop(chg, CHARGE);
	int err = 0;

	if (a > BASE_UA || a == INT_MIN)
		err = set_limit(chg, INPUT, BASE_UA);
	if (c > BASE_UA || c == INT_MIN)
		err |= set_limit(chg, CHARGE, BASE_UA);
	if (err) {
		pr_err_ratelimited("cannon-bc12: fallback failed %d\n", err);
		fault = true;
		return;
	}
	pr_info("cannon-bc12: released higher current limit\n");
	current_step = BASE_UA;
}

static void update_policy(struct work_struct *work)
{
	struct power_supply *chg, *bat;
	int next, a, c, type, ceiling;
	unsigned long delay = 30000;

	if (READ_ONCE(paused))
		return;
	chg = power_supply_get_by_name(CHG_NAME);
	if (!chg)
		goto again;
	bat = power_supply_get_by_name("battery");
	type = read_prop(chg, POWER_SUPPLY_PROP_USB_TYPE);
	if (type == POWER_SUPPLY_USB_TYPE_UNKNOWN ||
	    type == POWER_SUPPLY_USB_TYPE_SDP)
		fault = false;
	ceiling = source_limit(type);
	if (fault || ceiling <= BASE_UA || current_step > ceiling ||
	    !allowed(chg, bat, current_step)) {
		if (current_step > BASE_UA)
			fallback(chg);
		if (fault || last_ua > BASE_UA)
			delay = 1000;
		goto out;
	}
	delay = 2000;
	a = read_prop(chg, INPUT);
	c = read_prop(chg, CHARGE);
	if (a != current_step || c != current_step) {
		if (current_step > BASE_UA) {
			fault = true;
			fallback(chg);
		}
		goto out;
	}
	if (current_step >= ceiling)
		goto out;
	if (time_before(jiffies, next_step)) {
		delay = 300;
		goto out;
	}
	next = min(current_step + 200000, ceiling);
	if (set_limit(chg, INPUT, next) || !allowed(chg, bat, next) ||
	    set_limit(chg, CHARGE, next)) {
		current_step = next;
		fault = true;
		fallback(chg);
		goto out;
	}
	current_step = next;
	next_step = jiffies + msecs_to_jiffies(950);
	delay = 1000;
	pr_info("cannon-bc12: %s input and charge limits %d uA\n",
		last_pd ? "PD" : type == POWER_SUPPLY_USB_TYPE_DCP ? "DCP" : "CDP", next);
out:
	if (bat)
		power_supply_put(bat);
	power_supply_put(chg);
again:
	if (!READ_ONCE(paused))
		queue_delayed_work(system_wq, &policy_work, msecs_to_jiffies(delay));
}

static int supply_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (event == PSY_EVENT_PROP_CHANGED && !READ_ONCE(paused) &&
	    (!strcmp(psy->desc->name, CHG_NAME) ||
	     !strcmp(psy->desc->name, TCPM_NAME)))
		mod_delayed_work(system_wq, &policy_work, 0);
	return NOTIFY_OK;
}

static void pause_policy(void)
{
	struct power_supply *chg;

	WRITE_ONCE(paused, true);
	cancel_delayed_work_sync(&policy_work);
	if (current_step == BASE_UA)
		return;
	chg = power_supply_get_by_name(CHG_NAME);
	if (chg) {
		fallback(chg);
		power_supply_put(chg);
	}
}

static int pm_event(struct notifier_block *nb, unsigned long event, void *data)
{
	if (event == PM_SUSPEND_PREPARE || event == PM_HIBERNATION_PREPARE) {
		pause_policy();
		if (current_step > BASE_UA)
			return NOTIFY_BAD;
	} else if (event == PM_POST_SUSPEND || event == PM_POST_HIBERNATION) {
		WRITE_ONCE(paused, false);
		mod_delayed_work(system_wq, &policy_work, 0);
	}
	return NOTIFY_OK;
}

static int shutdown_event(struct notifier_block *nb, unsigned long event, void *data)
{
	pause_policy();
	return NOTIFY_DONE;
}

static struct notifier_block supply_nb = { .notifier_call = supply_event };
static struct notifier_block pm_nb = { .notifier_call = pm_event };
static struct notifier_block reboot_nb = { .notifier_call = shutdown_event };

static int __init policy_init(void)
{
	struct device_node *np;
	u32 host, ac, ichg;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	np = of_find_node_by_path("/charger");
	if (!np)
		return -ENODEV;
	ret = of_property_read_u32(np, "charging_host_charger_current", &host) ||
	      of_property_read_u32(np, "ac_charger_input_current", &ac) ||
	      of_property_read_u32(np, "ac_charger_current", &ichg);
	of_node_put(np);
	if (ret)
		return -EINVAL;
	target = rounddown(min_t(u32, BC12_UA, min(host, min(ac, ichg))), 100000);
	if (target <= BASE_UA)
		return -EINVAL;
	ret = setup_adc();
	if (ret)
		return ret;
	INIT_DELAYED_WORK(&policy_work, update_policy);
	ret = register_pm_notifier(&pm_nb);
	if (ret)
		goto undo_adc;
	ret = register_reboot_notifier(&reboot_nb);
	if (ret)
		goto undo_pm;
	ret = power_supply_reg_notifier(&supply_nb);
	if (ret)
		goto undo_reboot;
	pr_info("cannon-bc12: DCP/CDP/PD ceiling %d uA\n", target);
	mod_delayed_work(system_wq, &policy_work, 0);
	return 0;

undo_reboot:
	unregister_reboot_notifier(&reboot_nb);
undo_pm:
	unregister_pm_notifier(&pm_nb);
undo_adc:
	platform_device_unregister(adc_dev);
	return ret;
}

static void __exit policy_exit(void)
{
	power_supply_unreg_notifier(&supply_nb);
	unregister_reboot_notifier(&reboot_nb);
	unregister_pm_notifier(&pm_nb);
	pause_policy();
	platform_device_unregister(adc_dev);
}

module_init(policy_init);
module_exit(policy_exit);
MODULE_DESCRIPTION("Cannon MT6360 BC1.2 current policy");
MODULE_LICENSE("GPL");
