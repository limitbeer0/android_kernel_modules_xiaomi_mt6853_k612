// SPDX-License-Identifier: GPL-2.0
/*
 * mt6853_cpufreq_port.c
 *
 * Portable subset of the 4.14 MediaTek cpufreq_v1 driver ("mt-cpufreq")
 * ported to the 6.12 GKI vendor_modules build.
 *
 * Goal: register a real struct cpufreq_driver so that
 *   /sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq
 * is created by the cpufreq core, with the *real* MT6853 OPP frequency
 * and voltage data, instead of a sysfs hack.
 *
 * Source (4.14 tree MT6853T_xiaomi_custom_kernel):
 *   drivers/misc/mediatek/base/power/cpufreq_v1/src/mtk_cpufreq_main.c
 *     - _mt_cpufreq_driver (name = "mt-cpufreq")      :1508-1527
 *     - _mt_cpufreq_init -> cpuinfo.max_freq = opp[0] :1361-1404
 *     - _mt_cpufreq_get / _mt_cpufreq_target          :1331,1479
 *   drivers/misc/mediatek/base/power/cpufreq_v1/src/mach/mt6853/
 *     - mtk_cpufreq_opp_table.h opp_tbl_L_e1_0 (L, 6853, VPROC2)
 *
 * Kept  : real OPP freq/voltage table, cpufreq_driver registration,
 *         cpuinfo.max_freq/min_freq, freq_table, clk + regulator DVFS.
 * Dropped: AEE / PPM / EEM / MET / DOE / hybrid(cpuhvfs) / SSPM-IPI /
 *         freqhopping / procfs debug -- none of these exist with a
 *         compatible API in the 6.12 tree, and hybrid requires the
 *         "cpuhvfs" DT node that MT6853 does not have.
 *
 * NOTE: this is a COMPILE-ONLY PoC. It does not claim runtime functionality.
 */

#include <linux/clk.h>
#include <linux/cpufreq.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

/* MT6853 L-cluster OPP table, CPU_LEVEL_1 ("6853" segment, VPROC2).
 * freq_khz in kHz, volt_10uv in 10uV units (copied verbatim from 4.14
 * mtk_cpufreq_opp_table.h: opp_tbl_L_e1_0 = OPP_TBL(L, 6853, 1, 2)).
 */
struct mt6853_opp {
	unsigned int freq_khz;
	unsigned int volt_10uv;
};

static const struct mt6853_opp mt6853_l_opp[] = {
	{ 2000000, 93750 },
	{ 1953000, 92500 },
	{ 1906000, 91250 },
	{ 1836000, 89375 },
	{ 1790000, 88750 },
	{ 1720000, 86875 },
	{ 1650000, 85000 },
	{ 1534000, 82500 },
	{ 1418000, 80000 },
	{ 1274000, 76875 },
	{ 1129000, 73750 },
	{ 1042000, 71875 },
	{  985000, 70625 },
	{  898000, 68750 },
	{  840000, 67500 },
	{  725000, 65000 },
};

#define MT6853_OPP_SIZE	ARRAY_SIZE(mt6853_l_opp)

/* cpufreq table: must be frequency-descending and CPUFREQ_TABLE_END
 * terminated -- the 6.12 core calls cpufreq_table_validate_and_sort()
 * on registration (drivers/cpufreq/cpufreq.c).
 */
static struct cpufreq_frequency_table mt6853_freq_table[MT6853_OPP_SIZE + 1];

struct mt6853_cpufreq_data {
	struct clk *cpu_clk;
	struct regulator *proc_reg;
	unsigned int cur_khz;
};

static struct mt6853_cpufreq_data mt6853_dvfs;

static unsigned int mt6853_cpufreq_get(unsigned int cpu)
{
	return mt6853_dvfs.cur_khz;
}

static int mt6853_cpufreq_target_index(struct cpufreq_policy *policy,
				       unsigned int index)
{
	unsigned long rate_hz;
	unsigned int volt_uv;
	int ret = 0;

	if (index >= MT6853_OPP_SIZE)
		return -EINVAL;

	/* voltage: 10uV -> uV; keep the real per-OPP Vproc from the table */
	volt_uv = mt6853_l_opp[index].volt_10uv * 10;
	if (!IS_ERR_OR_NULL(mt6853_dvfs.proc_reg)) {
		ret = regulator_set_voltage(mt6853_dvfs.proc_reg, volt_uv,
					    volt_uv + 10000);
		if (ret)
			return ret;
	}

	/* frequency: kHz -> Hz, set the CPU clock (PLL) via CCF */
	rate_hz = mt6853_freq_table[index].frequency * 1000UL;
	if (!IS_ERR_OR_NULL(mt6853_dvfs.cpu_clk)) {
		ret = clk_set_rate(mt6853_dvfs.cpu_clk, rate_hz);
		if (ret)
			return ret;
	}

	mt6853_dvfs.cur_khz = mt6853_freq_table[index].frequency;
	return 0;
}

static int mt6853_cpufreq_init(struct cpufreq_policy *policy)
{
	struct device *cpu_dev;

	cpu_dev = get_cpu_device(policy->cpu);
	if (!cpu_dev)
		return -ENODEV;

	/* clk / regulator are optional so the PoC degrades gracefully when
	 * the 6.12 clock/regulator providers are not yet wired for MT6853. */
	if (IS_ERR_OR_NULL(mt6853_dvfs.cpu_clk))
		mt6853_dvfs.cpu_clk = devm_clk_get_optional(cpu_dev, "cpu");
	if (IS_ERR_OR_NULL(mt6853_dvfs.proc_reg))
		mt6853_dvfs.proc_reg =
			devm_regulator_get_optional(cpu_dev, "proc2");

	policy->freq_table = mt6853_freq_table;
	policy->cpuinfo.max_freq = mt6853_l_opp[0].freq_khz;
	policy->cpuinfo.min_freq = mt6853_l_opp[MT6853_OPP_SIZE - 1].freq_khz;
	policy->cpuinfo.transition_latency = 1000;
	/* 6.12 requires .get() to return a non-zero frequency or the policy
	 * fails with -EIO (cpufreq.c: "cpufreq_driver->get() failed"), which
	 * then makes cpufreq_register_driver() return -ENODEV. Seed cur_khz
	 * with the top real OPP step so the first read is a table value. */
	if (!mt6853_dvfs.cur_khz)
		mt6853_dvfs.cur_khz = mt6853_l_opp[0].freq_khz;
	policy->cur = mt6853_dvfs.cur_khz;
	policy->driver_data = &mt6853_dvfs;
	if (!IS_ERR_OR_NULL(mt6853_dvfs.cpu_clk))
		policy->clk = mt6853_dvfs.cpu_clk;
	cpumask_setall(policy->cpus);

	return 0;
}

static struct cpufreq_driver mt6853_cpufreq_driver = {
	/* CPUFREQ_STICKY (4.14) was removed in 6.12. */
	.flags = CPUFREQ_NEED_INITIAL_FREQ_CHECK |
		 CPUFREQ_HAVE_GOVERNOR_PER_POLICY,
	.verify = cpufreq_generic_frequency_table_verify,
	.target_index = mt6853_cpufreq_target_index,
	.get = mt6853_cpufreq_get,
	.init = mt6853_cpufreq_init,
	.name = "mt-cpufreq",
	.attr = cpufreq_generic_attr,
};

static int __init mt6853_cpufreq_port_init(void)
{
	struct device_node *np;
	int i;

	/* Reuse the stock DT nodes: mt_cpufreq (regulator supplies) and
	 * dvfsp@0011bc00 (L/B/CCI tables). Presence is logged; the OPP
	 * values used below are the equivalent static 4.14 table. */
	np = of_find_compatible_node(NULL, NULL, "mediatek,mt-cpufreq");
	if (np) {
		pr_info("mt-cpufreq: found mediatek,mt-cpufreq DT node\n");
		of_node_put(np);
	} else {
		pr_warn("mt-cpufreq: mediatek,mt-cpufreq DT node not found\n");
	}

	for (i = 0; i < MT6853_OPP_SIZE; i++) {
		mt6853_freq_table[i].driver_data = i;
		mt6853_freq_table[i].frequency = mt6853_l_opp[i].freq_khz;
	}
	mt6853_freq_table[i].frequency = CPUFREQ_TABLE_END;

	return cpufreq_register_driver(&mt6853_cpufreq_driver);
}

static void __exit mt6853_cpufreq_port_exit(void)
{
	cpufreq_unregister_driver(&mt6853_cpufreq_driver);
}

late_initcall(mt6853_cpufreq_port_init);
module_exit(mt6853_cpufreq_port_exit);

MODULE_DESCRIPTION("MT6853 cpufreq_v1 -> 6.12 compile-only port");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("MediaTek (4.14 original) / ported for cannon 6.12");
