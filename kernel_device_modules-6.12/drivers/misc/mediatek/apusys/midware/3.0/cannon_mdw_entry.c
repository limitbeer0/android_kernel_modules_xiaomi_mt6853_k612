// SPDX-License-Identifier: GPL-2.0
/* Cannon standalone entry for the APU midware 3.1.1 ioctl shim. */
#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/printk.h>

struct apusys_core_info {
	struct dentry *dbg_root;
};



int mdw_init(struct apusys_core_info *info);
/* VPU 4.0 (vpu/cannon40, linked into this module).  Declared locally on
 * purpose: apusys_core.h holds a static init table referencing every other
 * apusys module's symbols. */
int vpu_init(struct apusys_core_info *info);
void vpu_exit(void);
int apu_sysmem_init(struct apusys_core_info *info);
void apu_sysmem_exit(void);
int reviser_export_API_init(void);
int reviser_init(struct apusys_core_info *info);
void reviser_exit(void);
void mdw_exit(void);
int cannon_bank_diag_init(void);
void cannon_bank_diag_exit(void);

/* mdw_platform_probe() dereferences info->dbg_root in mdw_dbg_init(),
 * so the core info must be a real object, never NULL. A NULL dbg_root means
 * "debugfs root", which debugfs_create_dir() accepts. */
static struct apusys_core_info cannon_core_info;

static int __init cannon_mdw_init(void)
{
	int ret;

	ret = reviser_export_API_init();
	if (ret)
		return ret;

	ret = reviser_init(&cannon_core_info);
	if (ret)
		return ret;

	cannon_bank_diag_init();

	/* Register the DMA memory devices before middleware creates maps. */
	ret = apu_sysmem_init(&cannon_core_info);
	if (ret) {
		cannon_bank_diag_exit();
		reviser_exit();
		return ret;
	}

	ret = mdw_init(&cannon_core_info);
	if (ret) {
		apu_sysmem_exit();
		cannon_bank_diag_exit();
		reviser_exit();
		return ret;
	}

	/* VPU needs the mdw device list (apusys_register_device). */
	ret = vpu_init(&cannon_core_info);
	pr_info("cannon_apusys_mdw: vpu_init returned %d\n", ret);
	if (ret) {
		/* -ENODEV: VPU disabled by apusys_power_check() or no firmware
		 * DT description; keep the rest of the midware alive. */
		pr_info("cannon_apusys_mdw: vpu_init failed: %d, VPU unavailable\n",
			ret);
	}

	return 0;
}

static void __exit cannon_mdw_exit(void)
{
	vpu_exit();
	mdw_exit();
	apu_sysmem_exit();
	reviser_exit();
	cannon_bank_diag_exit();
}

module_init(cannon_mdw_init);
module_exit(cannon_mdw_exit);
MODULE_LICENSE("GPL v2");
MODULE_IMPORT_NS("DMA_BUF");
MODULE_DESCRIPTION("Cannon APU midware standalone loader");
