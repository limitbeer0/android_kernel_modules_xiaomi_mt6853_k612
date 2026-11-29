// SPDX-License-Identifier: GPL-2.0
/* Cannon: translate MIUI libapusys legacy-1.1 ioctls (magic 'A', nr 0..16)
 * onto the native APU midware 3.0 device.  This is intentionally a real,
 * verifiable subset: handshake/query, dma_buf-backed MAP/IMPORT/UNMAP/
 * UNIMPORT, USER_CMD (the VPU_UCMD_GET_ALGO query libneuron_adapter issues
 * while compiling camera models) and RUN_CMD_SYNC/ASYNC/WAIT for VPU
 * command graphs.  Everything else returns -EOPNOTSUPP instead of
 * pretending to implement a backend. */
#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <linux/bitmap.h>
#include <linux/file.h>
#include <linux/dma-buf.h>
#include <linux/hashtable.h>
#include "mdw.h"
#include "plat/ap/mdw_ap.h" /* mdw_rsc_get_dinfo() for legacy cmd execution */
#include "cannon_mdw_compat.h"

/* 4.14 midware/1.1/apusys_drv.h ABI. */
#define APUSYS_MAGICNO_OLD 'A'
#define APUSYS_IOCTL_HANDSHAKE _IOWR(APUSYS_MAGICNO_OLD, 0, struct apusys_ioctl_hs)
#define APUSYS_IOCTL_MEM_FREE _IOWR(APUSYS_MAGICNO_OLD, 2, struct apusys_mem)
#define APUSYS_IOCTL_MEM_IMPORT _IOWR(APUSYS_MAGICNO_OLD, 3, struct apusys_mem)
#define APUSYS_IOCTL_MEM_UNIMPORT _IOWR(APUSYS_MAGICNO_OLD, 4, struct apusys_mem)
#define APUSYS_IOCTL_MEM_MAP _IOWR(APUSYS_MAGICNO_OLD, 15, struct apusys_mem)
#define APUSYS_IOCTL_MEM_UNMAP _IOWR(APUSYS_MAGICNO_OLD, 16, struct apusys_mem)
#define APUSYS_IOCTL_USER_CMD _IOW(APUSYS_MAGICNO_OLD, 14, struct apusys_ioctl_ucmd)
#define APUSYS_IOCTL_RUN_CMD_SYNC _IOW(APUSYS_MAGICNO_OLD, 6, struct apusys_ioctl_cmd)
#define APUSYS_IOCTL_RUN_CMD_ASYNC _IOWR(APUSYS_MAGICNO_OLD, 7, struct apusys_ioctl_cmd)
#define APUSYS_IOCTL_WAIT_CMD _IOW(APUSYS_MAGICNO_OLD, 8, struct apusys_ioctl_cmd)

#define APUSYS_MAGIC_NUMBER 0x3d2070ece309c231ULL
#define APUSYS_CMD_VERSION 1

#define APUSYS_HANDSHAKE_BEGIN 1
#define APUSYS_HANDSHAKE_QUERY_DEV 2

struct hs_begin {
	unsigned long long dev_support;
	unsigned int dev_type_max;
	unsigned int mem_support;
	unsigned int vlm_start;
	unsigned int vlm_size;
};
struct hs_query_dev { unsigned int type; unsigned int num; };
struct apusys_mem_ctl { int cmd; };
/* for APUSYS_IOCTL_USER_CMD (4.14 midware/1.1/apusys_drv.h). */
struct apusys_ioctl_ucmd {
	int dev_type;
	int idx;
	int mem_fd;
	unsigned int offset;
	unsigned int size;
};
/* for RUN_CMD_SYNC/ASYNC/WAIT_CMD (4.14 midware/1.1/apusys_drv.h). */
struct apusys_ioctl_cmd {
	unsigned long long cmd_id;
	int mem_fd;
	unsigned int offset;
	unsigned int size;
};
/* 4.14 midware/1.1/apu_cmd.h wire format the userspace serializes into
 * the command dma_buf. */
struct apu_cmd_hdr {
	unsigned long long magic;
	unsigned long long uid;
	unsigned char version;
	unsigned char priority;
	unsigned short hard_limit;
	unsigned short soft_limit;
	unsigned short pid;
	unsigned long long flags;
	unsigned int num_sc;
	unsigned int ofs_scr_list;
	unsigned int ofs_pdr_cnt_list;
	unsigned int scofs_list_entry;
} __packed;
struct apu_sc_hdr_cmn {
	unsigned int type;
	unsigned int driver_time;
	unsigned int ip_time;
	unsigned int suggest_time;
	unsigned int bandwidth;
	unsigned int tcm_usage;
	unsigned char tcm_force;
	unsigned char boost_val;
	unsigned char pack_id;
	unsigned char reserved;
	unsigned int mem_ctx;
	unsigned int cb_info_size;
	unsigned int ofs_cb_info;
} __packed;
#define APU_LEGACY_FD_MAP_FLAG (1U << 31) /* FLAG_SUBGRAPH_FD_MAP */
#define APU_LEGACY_BOOST_NONE 0xFF /* VALUE_SUBGRAPH_BOOST_NONE */
#define APU_LEGACY_MAX_SC 64
struct apusys_mem {
	unsigned long long uva;
	unsigned int iova;
	unsigned int size;
	unsigned int iova_size;
	unsigned int align;
	unsigned int cache;
	int mem_type;
	int fd;
	unsigned long long khandle;
	struct apusys_mem_ctl ctl_data;
};
struct apusys_ioctl_hs {
	unsigned long long magic_num;
	unsigned char cmd_version;
	int type;
	union { struct hs_begin begin; struct hs_query_dev dev; };
};

/* Compile-time guards against accidentally changing the legacy UAPI layout. */
static_assert(sizeof(struct apusys_mem) == 56);
static_assert(offsetof(struct apusys_mem, uva) == 0);
static_assert(offsetof(struct apusys_mem, iova) == 8);
static_assert(offsetof(struct apusys_mem, size) == 12);
static_assert(offsetof(struct apusys_mem, iova_size) == 16);
static_assert(offsetof(struct apusys_mem, mem_type) == 28);
static_assert(offsetof(struct apusys_mem, fd) == 32);
static_assert(offsetof(struct apusys_mem, khandle) == 40);
static_assert(sizeof(struct apusys_ioctl_hs) == 40);
static_assert(offsetof(struct apusys_ioctl_hs, cmd_version) == 8);
static_assert(offsetof(struct apusys_ioctl_hs, type) == 12);
static_assert(sizeof(struct apusys_ioctl_ucmd) == 20);
static_assert(offsetof(struct apusys_ioctl_ucmd, mem_fd) == 8);
static_assert(offsetof(struct apusys_ioctl_ucmd, offset) == 12);
static_assert(offsetof(struct apusys_ioctl_ucmd, size) == 16);
static_assert(sizeof(struct apusys_ioctl_cmd) == 24);
static_assert(offsetof(struct apusys_ioctl_cmd, mem_fd) == 8);
static_assert(offsetof(struct apusys_ioctl_cmd, offset) == 12);
static_assert(offsetof(struct apusys_ioctl_cmd, size) == 16);
static_assert(sizeof(struct apu_cmd_hdr) == 48);
static_assert(offsetof(struct apu_cmd_hdr, num_sc) == 32);
static_assert(offsetof(struct apu_cmd_hdr, scofs_list_entry) == 44);
static_assert(sizeof(struct apu_sc_hdr_cmn) == 40);
static_assert(offsetof(struct apu_sc_hdr_cmn, type) == 0);
static_assert(offsetof(struct apu_sc_hdr_cmn, cb_info_size) == 32);
static_assert(offsetof(struct apu_sc_hdr_cmn, ofs_cb_info) == 36);

static u64 mdw_bitmap_to_u64(const unsigned long *bmap, int nbits)
{
	u64 v = 0;
	int i;

	for (i = 0; i < nbits && i < 64; i++)
		if (test_bit(i, bmap))
			v |= BIT_ULL(i);
	return v;
}

static int legacy_handshake(struct mdw_fpriv *mpriv, struct apusys_ioctl_hs *hs)
{
	struct mdw_device *mdev = mpriv->mdev;

	hs->magic_num = APUSYS_MAGIC_NUMBER;
	hs->cmd_version = APUSYS_CMD_VERSION;
	switch (hs->type) {
	case APUSYS_HANDSHAKE_BEGIN:
		hs->begin.dev_support = mdw_bitmap_to_u64(mdev->dev_mask, MDW_DEV_MAX);
		hs->begin.dev_type_max = MDW_DEV_MAX;
		hs->begin.mem_support = (u32)mdw_bitmap_to_u64(mdev->mem_mask, MDW_MEM_TYPE_MAX);
		/* Only advertise ION paths that are actually translated below. */
		hs->begin.mem_support |= BIT(0) | BIT(3);
		hs->begin.vlm_start = 0;
		hs->begin.vlm_size = 0;
		break;
	case APUSYS_HANDSHAKE_QUERY_DEV:
		if (hs->dev.type >= MDW_DEV_MAX || !mdev->dinfos[hs->dev.type]) {
			hs->dev.num = 0;
			return -ENODEV;
		}
		hs->dev.num = mdev->dinfos[hs->dev.type]->num;
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static struct mdw_mem_map *compat_find_map(struct mdw_fpriv *mpriv,
	struct dma_buf *dbuf, u64 device_va)
{
	struct mdw_mem_map *map;

	hash_for_each_possible(mpriv->u_map_hash, map, fpriv_node, (uint64_t)dbuf) {
		if (map->dbuf == dbuf && lower_32_bits(map->device_va) == device_va)
			return map;
	}
	return NULL;
}

static void compat_drop_map(struct mdw_fpriv *mpriv, struct mdw_mem_map *map)
{
	hash_del(&map->fpriv_node);
	mdw_mem_delete_map(mpriv, map);
}

static int legacy_mem_map(struct mdw_fpriv *mpriv, struct apusys_mem *um,
	struct mdw_mem_map **out_map)
{
	struct dma_buf *dbuf;
	struct mdw_mem_map *map;

	if (out_map)
		*out_map = NULL;
	if (um->fd < 0 || um->size == 0)
		return -EINVAL;

	dbuf = dma_buf_get(um->fd);
	if (IS_ERR_OR_NULL(dbuf))
		return -EINVAL;

	map = mdw_mem_create_map(mpriv, dbuf, MDW_BUF_TYPE_DATA, 0, false);
	if (map)
		hash_add(mpriv->u_map_hash, &map->fpriv_node, (uint64_t)map->dbuf);
	dma_buf_put(dbuf);

	if (!map)
		return -ENOMEM;
	/* MT6853 VPU adds boundary 3 to the legacy 32-bit address. */
	if (upper_32_bits(map->device_va) != 3 || map->size > U32_MAX ||
	    lower_32_bits(map->device_va) == 0 ||
	    map->size > (1ULL << 32) - lower_32_bits(map->device_va) ||
	    map->size < um->size) {
		compat_drop_map(mpriv, map);
		return -ERANGE;
	}

	um->uva = 0; /* never expose a kernel/user VA as an APU VA */
	um->iova = (u32)map->device_va;
	um->iova_size = (u32)map->size;
	pr_info("CANNON_TRACE: legacy map fd=%d iova=%x full=%llx size=%u\n",
		um->fd, um->iova, map->device_va, um->iova_size);
	um->khandle = 0; /* no kernel pointer/handle is returned to userspace */
	if (out_map)
		*out_map = map;
	return 0;
}

static int legacy_mem_unmap(struct mdw_fpriv *mpriv, struct apusys_mem *um)
{
	struct dma_buf *dbuf;
	struct mdw_mem_map *map;
	int ret = 0;

	if (um->fd < 0 || um->iova == 0 || um->iova_size == 0)
		return -EINVAL;

	dbuf = dma_buf_get(um->fd);
	if (IS_ERR_OR_NULL(dbuf))
		return -EINVAL;

	map = compat_find_map(mpriv, dbuf, (u64)um->iova);
	if (!map) {
		ret = -ENOENT;
	} else if (map->size != um->iova_size) {
		ret = -ERANGE;
	} else {
		compat_drop_map(mpriv, map);
	}
	dma_buf_put(dbuf);
	return ret;
}

/*
 * Legacy USER_CMD (libapusys sendUserCmdBuf): map the dma_buf at kernel VA
 * and hand (vaddr, size) to the device's user-cmd handler, which writes its
 * reply straight into the buffer the caller still owns.  4.14 did the same
 * via ion_map_kernel; the 1.1 path also produced an IOVA, but the 6.12 VPU
 * driver no longer requires ucmd buffers to be IOVA-backed (see
 * vpu_ucmd_handle) and mdw_ap_ucmd() passes (vaddr, 0, size) down.
 */
static int legacy_ucmd(struct mdw_fpriv *mpriv, struct apusys_ioctl_ucmd *uc)
{
	struct mdw_device *mdev = mpriv->mdev;
	struct iosys_map map;
	struct dma_buf *dbuf;
	int ret;

	if (uc->dev_type < 0 || uc->dev_type >= MDW_DEV_MAX ||
	    uc->mem_fd < 0 || uc->size == 0)
		return -EINVAL;
	if (!mdev->plat_funcs || !mdev->plat_funcs->ucmd)
		return -EOPNOTSUPP;

	dbuf = dma_buf_get(uc->mem_fd);
	if (IS_ERR_OR_NULL(dbuf))
		return -EINVAL;

	if ((u64)uc->offset + uc->size > dbuf->size) {
		dma_buf_put(dbuf);
		return -ERANGE;
	}

	ret = dma_buf_vmap(dbuf, &map);
	if (ret) {
		dma_buf_put(dbuf);
		return ret;
	}
	if (map.is_iomem || !map.vaddr) {
		/* The ucmd handlers read system-RAM structures. */
		dma_buf_vunmap(dbuf, &map);
		dma_buf_put(dbuf);
		return -EINVAL;
	}

	pr_info("CANNON_TRACE: legacy ucmd dev=%d idx=%d fd=%d off=%u size=%u\n",
		uc->dev_type, uc->idx, uc->mem_fd, uc->offset, uc->size);
	ret = mdev->plat_funcs->ucmd(mdev, uc->dev_type,
				     (u8 *)map.vaddr + uc->offset, uc->size);
	pr_info("CANNON_TRACE: legacy ucmd dev=%d ret=%d\n", uc->dev_type, ret);

	dma_buf_vunmap(dbuf, &map);
	dma_buf_put(dbuf);
	return ret;
}

static u32 legacy_cmd_read_sc_ofs(const struct apu_cmd_hdr *hdr, u32 i)
{
	return *(u32 *)((u8 *)hdr + offsetof(struct apu_cmd_hdr,
					    scofs_list_entry) + 4 * i);
}

/*
 * Legacy RUN_CMD_SYNC/ASYNC (libapusys runCmd): the whole 1.1 command
 * graph (4.14 midware/1.1/apu_cmd.h wire format) travels in one dma_buf.
 * Parse it, then execute every VPU subcommand directly through the device
 * send_cmd(EXECUTE) path, as the 1.1 scheduler would have; vpu_execute()
 * powers the device up itself.  Execution is synchronous inside the ioctl:
 * when RUN_CMD_* returns the VPU work is already done, so WAIT_CMD is
 * trivially satisfied and ASYNC reports the final command id.  Any
 * subcommand for a device this port does not implement rejects the whole
 * command instead of pretending to run it, and fence-exec graphs are not
 * supported (no sync_file is returned).
 */
static int legacy_cmd_exec(struct mdw_fpriv *mpriv, struct apusys_ioctl_cmd *in)
{
	static bool bank_diag_done;
	struct iosys_map map;
	struct iosys_map cb_map;
	struct dma_buf *dbuf;
	struct dma_buf *cb_dbuf;
	struct apu_cmd_hdr *hdr;
	struct apu_sc_hdr_cmn *sh;
	struct mdw_dev_info *d;
	struct apusys_cmd_handle h;
	struct apusys_cmdbuf cb;
	bool cb_mapped;
	u32 i;
	int ret;

	/* One-shot: dump the APU iommu bank page-table bases while the
	 * system is live, so live dmesg can be captured. */
	if (!bank_diag_done) {
		bank_diag_done = true;
	}

	if (in->mem_fd < 0 || in->size == 0 || in->offset)
		return -EINVAL;

	dbuf = dma_buf_get(in->mem_fd);
	if (IS_ERR_OR_NULL(dbuf))
		return -EINVAL;
	if (in->size > dbuf->size) {
		dma_buf_put(dbuf);
		return -ERANGE;
	}

	ret = dma_buf_vmap(dbuf, &map);
	if (ret) {
		dma_buf_put(dbuf);
		return ret;
	}
	if (map.is_iomem || !map.vaddr) {
		dma_buf_vunmap(dbuf, &map);
		dma_buf_put(dbuf);
		return -EINVAL;
	}

	ret = -EINVAL;
	hdr = (struct apu_cmd_hdr *)map.vaddr;
	if (hdr->magic != APUSYS_MAGIC_NUMBER || hdr->num_sc == 0 ||
	    hdr->num_sc > APU_LEGACY_MAX_SC)
		goto out_unmap;

	/*
	 * Validate every subcommand before executing anything: only VPU
	 * subcommands are implemented, and inline codebufs must stay in
	 * the command buffer the ioctl describes.
	 */
	for (i = 0; i < hdr->num_sc; i++) {
		u32 sc_ofs = legacy_cmd_read_sc_ofs(hdr, i);

		if (sc_ofs + sizeof(*sh) > in->size)
			goto out_unmap;
		sh = (struct apu_sc_hdr_cmn *)((u8 *)hdr + sc_ofs);
		if (sh->type != APUSYS_DEVICE_VPU || sh->cb_info_size == 0) {
			pr_info_ratelimited(
				"cannon_mdw_compat: cmd uid=%llx sc#%u dev=%u not implemented\n",
				hdr->uid, i, sh->type);
			ret = -EOPNOTSUPP;
			goto out_unmap;
		}
		if (!(sh->ofs_cb_info & APU_LEGACY_FD_MAP_FLAG) &&
		    (u64)sh->ofs_cb_info + sh->cb_info_size > in->size)
			goto out_unmap;
	}

	ret = 0;
	for (i = 0; i < hdr->num_sc; i++) {
		u32 sc_ofs = legacy_cmd_read_sc_ofs(hdr, i);

		sh = (struct apu_sc_hdr_cmn *)((u8 *)hdr + sc_ofs);
		cb_mapped = false;
		if (sh->ofs_cb_info & APU_LEGACY_FD_MAP_FLAG) {
			cb_dbuf = dma_buf_get(sh->ofs_cb_info &
					      ~APU_LEGACY_FD_MAP_FLAG);
			if (IS_ERR_OR_NULL(cb_dbuf)) {
				ret = -EINVAL;
				break;
			}
			ret = dma_buf_vmap(cb_dbuf, &cb_map);
			if (ret || cb_map.is_iomem || !cb_map.vaddr) {
				if (!ret)
					ret = -EINVAL;
				dma_buf_put(cb_dbuf);
				break;
			}
			cb_mapped = true;
		}

		d = mdw_rsc_get_dinfo(APUSYS_DEVICE_VPU, 0);
		if (!d || !d->dev || !d->dev->send_cmd) {
			ret = -ENODEV;
			goto out_cb;
		}

		memset(&h, 0, sizeof(h));
		memset(&cb, 0, sizeof(cb));
		cb.kva = cb_mapped ? cb_map.vaddr :
			(u8 *)hdr + sh->ofs_cb_info;
		cb.size = sh->cb_info_size;
		h.cmdbufs = &cb;
		h.num_cmdbufs = 1;
		h.kid = hdr->uid;
		h.subcmd_idx = i;
		h.boost = sh->boost_val == APU_LEGACY_BOOST_NONE ?
			0 : sh->boost_val;
		pr_info("CANNON_TRACE: legacy cmd uid=%llx sc#%u/%u vpu size=%u boost=%u\n",
			hdr->uid, i, hdr->num_sc, cb.size, h.boost);
		ret = d->dev->send_cmd(APUSYS_CMD_EXECUTE, &h, d->dev);
		pr_info("CANNON_TRACE: legacy cmd uid=%llx sc#%u ret=%d\n",
			hdr->uid, i, ret);
out_cb:
		if (cb_mapped) {
			dma_buf_vunmap(cb_dbuf, &cb_map);
			dma_buf_put(cb_dbuf);
		}
		if (ret)
			break;
	}
	/* The work is done (or failed) synchronously. */
	in->cmd_id = hdr->uid;

out_unmap:
	dma_buf_vunmap(dbuf, &map);
	dma_buf_put(dbuf);
	return ret;
}

static int copy_mem_to_user_checked(struct apusys_mem __user *arg,
	struct apusys_mem *um, struct mdw_fpriv *mpriv,
	struct mdw_mem_map *map)
{
	if (!copy_to_user(arg, um, sizeof(*um)))
		return 0;
	/* Roll back a successful map if the result could not be delivered. */
	if (map)
		compat_drop_map(mpriv, map);
	return -EFAULT;
}

static int handle_mem_ioctl(struct mdw_fpriv *mpriv, unsigned int cmd,
	unsigned long arg)
{
	struct apusys_mem __user *uarg = (struct apusys_mem __user *)arg;
	struct apusys_mem um;
	struct mdw_mem_map *map = NULL;
	int ret;

	memset(&um, 0, sizeof(um));
	if (copy_from_user(&um, uarg, sizeof(um)))
		return -EFAULT;

	switch (_IOC_NR(cmd)) {
	case 3: /* MEM_IMPORT */
	case 15: /* MEM_MAP */
		ret = legacy_mem_map(mpriv, &um, &map);
		if (ret)
			return ret;
		return copy_mem_to_user_checked(uarg, &um, mpriv, map);
	case 4: /* MEM_UNIMPORT */
	case 16: /* MEM_UNMAP */
		ret = legacy_mem_unmap(mpriv, &um);
		if (ret)
			return ret;
		return copy_mem_to_user_checked(uarg, &um, mpriv, NULL);
	case 2: /* MEM_FREE: no verifiable handle/idr translation in this shim */
		return -EOPNOTSUPP;
	default:
		return -ENOTTY;
	}
}

long cannon_mdw_compat_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct mdw_fpriv *mpriv = filp->private_data;
	struct apusys_ioctl_hs hs;
	int nr = _IOC_NR(cmd);
	int ret;

	if (!mpriv || !mpriv->mdev)
		return -ENODEV;
	if (_IOC_TYPE(cmd) != APUSYS_MAGICNO_OLD)
		return -ENOTTY;

	/* nr 2 is MEM_FREE in old ABI, not QUERY_DEV. */
	if (nr == 2 || nr == 3 || nr == 4 || nr == 15 || nr == 16) {
		mutex_lock(&mpriv->mtx);
		ret = handle_mem_ioctl(mpriv, cmd, arg);
		mutex_unlock(&mpriv->mtx);
		return ret;
	}

	/* USER_CMD is _IOW of a 20-byte struct, not an apusys_ioctl_hs. */
	if (nr == _IOC_NR(APUSYS_IOCTL_USER_CMD)) {
		struct apusys_ioctl_ucmd uc;

		if (copy_from_user(&uc, (void __user *)arg, sizeof(uc)))
			return -EFAULT;
		mutex_lock(&mpriv->mtx);
		ret = legacy_ucmd(mpriv, &uc);
		mutex_unlock(&mpriv->mtx);
		return ret;
	}

	/* RUN_CMD_SYNC/ASYNC/WAIT_CMD carry an apusys_ioctl_cmd. */
	if (nr == _IOC_NR(APUSYS_IOCTL_RUN_CMD_SYNC) ||
	    nr == _IOC_NR(APUSYS_IOCTL_RUN_CMD_ASYNC) ||
	    nr == _IOC_NR(APUSYS_IOCTL_WAIT_CMD)) {
		struct apusys_ioctl_cmd ic;

		if (copy_from_user(&ic, (void __user *)arg, sizeof(ic)))
			return -EFAULT;
		mutex_lock(&mpriv->mtx);
		if (nr == _IOC_NR(APUSYS_IOCTL_WAIT_CMD))
			ret = 0; /* execution already finished at submit */
		else
			ret = legacy_cmd_exec(mpriv, &ic);
		mutex_unlock(&mpriv->mtx);
		if (ret)
			return ret;
		/* ASYNC hands the (already final) command id back. */
		if (nr == _IOC_NR(APUSYS_IOCTL_RUN_CMD_ASYNC) &&
		    copy_to_user((void __user *)arg, &ic, sizeof(ic)))
			return -EFAULT;
		return 0;
	}

	memset(&hs, 0, sizeof(hs));
	if (copy_from_user(&hs, (void __user *)arg, sizeof(hs)))
		return -EFAULT;

	switch (nr) {
	case 0: /* APUSYS_IOCTL_HANDSHAKE: BEGIN or QUERY_DEV via hs.type */
		ret = legacy_handshake(mpriv, &hs);
		break;
	default:
		pr_info_ratelimited("cannon_mdw_compat: unhandled legacy ioctl nr=%d\n", nr);
		return -EOPNOTSUPP;
	}
	if (ret)
		return ret;
	if (copy_to_user((void __user *)arg, &hs, sizeof(hs)))
		return -EFAULT;
	return 0;
}
