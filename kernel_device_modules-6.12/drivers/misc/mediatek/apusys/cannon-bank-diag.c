// SPDX-License-Identifier: GPL-2.0
/* Cannon diagnostic for the APU iommu bank tables.
 *   cat /proc/cannon_bank_diag        — dump per-bank PT bases
 *   echo "pgd <pa>" > ...            — pr_info lvl1 PTEs (slots 0x7d0-0x7ef)
 *                                      of the pgd at physical <pa>
 *   echo "ptbase <val>" > ...        — write bank0 PT base (PA-form trial) */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#define REG_MMU_PT_BASE_ADDR	0x000
#define BANK_BASE		0x19010000
#define BANK_STRIDE		0x1000
#define BANK_NR			5	/* bank0..3 + sec */

static int bank_diag_show(struct seq_file *s, void *v)
{
	void __iomem *base;
	int i;

	base = ioremap(BANK_BASE, BANK_STRIDE * BANK_NR);
	if (!base) {
		seq_puts(s, "ioremap failed\n");
		return 0;
	}

	for (i = 0; i < BANK_NR; i++) {
		void __iomem *b = base + i * BANK_STRIDE;
		u32 pt = readl_relaxed(b + REG_MMU_PT_BASE_ADDR);
		u32 r4 = readl_relaxed(b + 0x004);
		u32 c0 = readl_relaxed(b + 0x380);
		u32 c1 = readl_relaxed(b + 0x384);

		seq_printf(s,
			"bank%d @0x%x ptbase=0x%08x r4=0x%08x con0=%08x con1=%08x\n",
			i, BANK_BASE + i * BANK_STRIDE, pt, r4, c0, c1);
	}

	iounmap(base);
	return 0;
}

static int bank_diag_open(struct inode *inode, struct file *file)
{
	return single_open(file, bank_diag_show, NULL);
}

static ssize_t bank_diag_write(struct file *file, const char __user *ubuf,
			       size_t len, loff_t *pos)
{
	char buf[64];
	u64 pa;
	unsigned long val;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	if (sscanf(buf, "ptbase %lx", &val) == 1) {
		void __iomem *base = ioremap(BANK_BASE, BANK_STRIDE);

		if (!base)
			return -ENOMEM;
		writel_relaxed((u32)val, base + REG_MMU_PT_BASE_ADDR);
		iounmap(base);
		pr_info("CANNON_BANK_DIAG: bank0 ptbase written = 0x%08lx\n", val);
		return len;
	}
	if (sscanf(buf, "pgd %llx", &pa) == 1) {
		void __iomem *pgd = ioremap(pa & ~(u64)(PAGE_SIZE - 1),
					    PAGE_SIZE * 8);
		u32 i;

		if (!pgd)
			return -ENOMEM;
		for (i = 0x7d0; i <= 0x7ef; i++) {
			u32 pte = readl_relaxed(pgd + i * 4);

			if (pte)
				pr_info("CANNON_BANK_DIAG: lvl1[0x%03x]=0x%08x\n",
					i, pte);
		}
		iounmap(pgd);
		return len;
	}
	return -EINVAL;
}

static const struct proc_ops bank_diag_proc_ops = {
	.proc_open = bank_diag_open,
	.proc_read = seq_read,
	.proc_write = bank_diag_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

int cannon_bank_diag_init(void)
{
	proc_create("cannon_bank_diag", 0644, NULL, &bank_diag_proc_ops);
	return 0;
}

void cannon_bank_diag_exit(void)
{
	remove_proc_entry("cannon_bank_diag", NULL);
}
