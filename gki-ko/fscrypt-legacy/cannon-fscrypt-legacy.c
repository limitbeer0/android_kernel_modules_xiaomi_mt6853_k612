// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read/write the MT6853 4.14 fscrypt v1 userdata contents format on an
 * unmodified GKI kernel.
 *
 * The 4.14 kernel used the raw master key for regular-file contents (no
 * per-file AES-ECB derivation) and (inode_low32 << 32) | data_unit_index as
 * the IV/DUN. Neither difference is recorded in the on-disk v1 policy, and
 * GKI has no vendor hook covering both, so this module uses kprobes on two
 * internal fscrypt functions:
 *
 *   fscrypt_setup_v1_file_key(ci, raw)  -> fscrypt_set_per_file_enc_key(ci, raw)
 *   fscrypt_generate_iv(iv, index, ci)  -> legacy IV, return to caller
 *
 * Both redirects happen at the first instruction, so the original function
 * body never runs for a matching inode. Everything else (key loading, policy
 * checks, blk-crypto/inline fallback) stays in the GKI core.
 *
 * Must be loaded before userdata is mounted and must stay resident.
 */
#define pr_fmt(fmt) "cannon-fscrypt: " fmt

#include <linux/blkdev.h>
#include <linux/fs.h>
#include <linux/kprobes.h>
#include <linux/magic.h>
#include <linux/module.h>
#include <linux/ptrace.h>
#include <linux/string.h>

#include "fscrypt_private.h"

static bool enable = true;
module_param(enable, bool, 0444);
MODULE_PARM_DESC(enable, "Apply the stock 4.14 v1 contents format to userdata");

static char *volname = "userdata";
module_param(volname, charp, 0444);

static unsigned long set_per_file_key_addr;
static atomic_t hits_key = ATOMIC_INIT(0);
static atomic_t hits_iv = ATOMIC_INIT(0);
static int hits_get(char *buf, const struct kernel_param *kp)
{
    return scnprintf(buf, PAGE_SIZE, "%d\n", atomic_read(kp->arg));
}
static const struct kernel_param_ops hits_ops = { .get = hits_get };
module_param_cb(key_hits, &hits_ops, &hits_key, 0444);
module_param_cb(iv_hits, &hits_ops, &hits_iv, 0444);


static bool cannon_legacy_v1(const struct fscrypt_inode_info *ci)
{
	const struct inode *inode;
	const struct super_block *sb;
	struct block_device *bdev;

	if (!ci || !enable)
		return false;
	inode = ci->ci_inode;
	if (!inode || !S_ISREG(inode->i_mode))
		return false;
	sb = inode->i_sb;
	bdev = sb->s_bdev;
	if (sb->s_magic != F2FS_SUPER_MAGIC || !bdev || !bdev->bd_meta_info ||
	    strcmp((const char *)bdev->bd_meta_info->volname, volname))
		return false;
	if (ci->ci_policy.version != FSCRYPT_POLICY_V1 ||
	    ci->ci_policy.v1.contents_encryption_mode != FSCRYPT_MODE_AES_256_XTS ||
	    (ci->ci_policy.v1.flags & ~FSCRYPT_POLICY_FLAGS_PAD_MASK))
		return false;
	return ci->ci_data_unit_bits == 12 && sb->s_blocksize == 4096 &&
	       bdev_physical_block_size(bdev) == 4096;
}

/* int fscrypt_setup_v1_file_key(struct fscrypt_inode_info *ci, const u8 *raw) */
static int setup_v1_key_pre(struct kprobe *p, struct pt_regs *regs)
{
	if (!cannon_legacy_v1((void *)regs->regs[0]))
		return 0;
	if (atomic_inc_return(&hits_key) == 1)
		pr_info("legacy v1 raw contents key in use\n");
	/* Same arguments, same return convention, LR still points to caller. */
	instruction_pointer_set(regs, set_per_file_key_addr);
	return 1;
}

/* void fscrypt_generate_iv(union fscrypt_iv *iv, u64 index, ci) */
static int generate_iv_pre(struct kprobe *p, struct pt_regs *regs)
{
	const struct fscrypt_inode_info *ci = (void *)regs->regs[2];
	union fscrypt_iv *iv = (void *)regs->regs[0];
	u64 index = regs->regs[1];

	if (!cannon_legacy_v1(ci))
		return 0;
	if (atomic_inc_return(&hits_iv) == 1)
		pr_info("legacy v1 inode/block IV in use\n");
	memset(iv, 0, ci->ci_mode->ivsize);
	index = ((u64)(u32)ci->ci_inode->i_ino << 32) | (u32)index;
	if (!index)
		index = ~index;
	iv->index = cpu_to_le64(index);
	instruction_pointer_set(regs, regs->regs[30]);
	return 1;
}

static struct kprobe kp_key = {
	.symbol_name = "fscrypt_setup_v1_file_key",
	.pre_handler = setup_v1_key_pre,
};

static struct kprobe kp_iv = {
	.symbol_name = "fscrypt_generate_iv",
	.pre_handler = generate_iv_pre,
};

static unsigned long lookup(const char *name)
{
	struct kprobe kp = { .symbol_name = name };
	unsigned long addr;
	int ret = register_kprobe(&kp);

	if (ret)
		return 0;
	addr = (unsigned long)kp.addr;
	unregister_kprobe(&kp);
	return addr;
}

static int __init cannon_fscrypt_init(void)
{
	int ret;

	/* Layout of the official android16-6.12 build (pahole on vmlinux BTF). */
	BUILD_BUG_ON(offsetof(struct fscrypt_inode_info, ci_mode) != 24);
	BUILD_BUG_ON(offsetof(struct fscrypt_inode_info, ci_inode) != 32);
	BUILD_BUG_ON(offsetof(struct fscrypt_inode_info, ci_policy) != 88);
	BUILD_BUG_ON(sizeof(struct fscrypt_inode_info) != 128);
	BUILD_BUG_ON(offsetof(struct fscrypt_mode, ivsize) != 24);

	set_per_file_key_addr = lookup("fscrypt_set_per_file_enc_key");
	if (!set_per_file_key_addr) {
		pr_err("fscrypt_set_per_file_enc_key not found\n");
		return -ENOENT;
	}
	ret = register_kprobe(&kp_key);
	if (ret) {
		pr_err("kprobe fscrypt_setup_v1_file_key: %d\n", ret);
		return ret;
	}
	ret = register_kprobe(&kp_iv);
	if (ret) {
		pr_err("kprobe fscrypt_generate_iv: %d\n", ret);
		unregister_kprobe(&kp_key);
		return ret;
	}
	pr_info("registered (%s, key@%pS iv@%pS)\n", volname,
		kp_key.addr, kp_iv.addr);
	return 0;
}

static void __exit cannon_fscrypt_exit(void)
{
	unregister_kprobe(&kp_iv);
	unregister_kprobe(&kp_key);
}

module_init(cannon_fscrypt_init);
module_exit(cannon_fscrypt_exit);
MODULE_DESCRIPTION("Cannon stock 4.14 fscrypt v1 userdata format on GKI");
MODULE_LICENSE("GPL");
