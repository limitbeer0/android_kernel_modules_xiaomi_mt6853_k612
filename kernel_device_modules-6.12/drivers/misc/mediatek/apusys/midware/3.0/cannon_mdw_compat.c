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
#include <linux/atomic.h>
#include <linux/sync_file.h>
#include <linux/dma-fence.h>
#include <linux/workqueue.h>
#include "mdw.h"
#include "plat/ap/mdw_ap.h" /* mdw_rsc_get_dinfo() for legacy cmd execution */
#include "cannon_mdw_compat.h"
#include "../../vpu/cannon40/vpu_ioctl.h"
#include "../../apu_mem/reviser/2.0/common/reviser_export.h"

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
struct apu_fence_hdr {
	u64 fd;
	u32 total_time;
	u32 status;
} __packed;
#define APU_LEGACY_FENCE_EXEC BIT_ULL(1)
#define APU_LEGACY_STATUS_MASK (0xfULL << 2)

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
	struct dma_buf *dbuf, u64 device_va, u64 cookie)
{
	struct mdw_mem_map *map;

	hash_for_each_possible(mpriv->u_map_hash, map, fpriv_node, (uint64_t)dbuf) {
		if (map->dbuf == dbuf && (!device_va || lower_32_bits(map->device_va) == device_va) &&
		    map->legacy_cookie == cookie)
			return map;
	}
	return NULL;
}

static void compat_drop_map(struct mdw_fpriv *mpriv, struct mdw_mem_map *map)
{
	hash_del(&map->fpriv_node);
	mdw_mem_delete_map(mpriv, map);
}

static atomic64_t legacy_mem_cookie = ATOMIC64_INIT(0);

static int legacy_mem_map(struct mdw_fpriv *mpriv, struct apusys_mem *um,
	struct mdw_mem_map **out_map)
{
	struct dma_buf *dbuf;
	struct mdw_mem_map *map;

	if (out_map)
		*out_map = NULL;
	if (um->fd < 0)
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

	/* IMPORT may specify only the FD: 4.14 discovers its real length
	 * from ION. Keep the caller's UVA as an identity, never use it as
	 * an APU address. A zero return cookie means import failure to HAL.
	 */
	if (!um->size)
		um->size = map->size;
	map->legacy_cookie = atomic64_inc_return(&legacy_mem_cookie);
	um->iova = (u32)map->device_va;
	um->iova_size = (u32)map->size;
	pr_info("CANNON_TRACE: legacy map fd=%d iova=%x full=%llx size=%u\n",
		um->fd, um->iova, map->device_va, um->iova_size);
	um->khandle = map->legacy_cookie;
	if (out_map)
		*out_map = map;
	return 0;
}

static int legacy_mem_unmap(struct mdw_fpriv *mpriv, struct apusys_mem *um)
{
	struct dma_buf *dbuf;
	struct mdw_mem_map *map;
	int ret = 0;

	if (um->fd < 0 || !um->khandle)
		return -EINVAL;

	dbuf = dma_buf_get(um->fd);
	if (IS_ERR_OR_NULL(dbuf))
		return -EINVAL;

	map = compat_find_map(mpriv, dbuf, (u64)um->iova, um->khandle);
	if (!map) {
		ret = -ENOENT;
	} else {
		/* The vendor v1 executor does not retain returned iova_size.
		 * Its UNMAP/FREE sends zero here. The owned mapping, selected
		 * by DMA-BUF and cookie, supplies the authoritative extent.
		 */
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

/* The 1.1 scheduler also owns VLM contexts and cache handoff.  The
 * direct execute path must preserve both, even though it skips mdw_cmd.
 * mpriv->mtx holds these mappings alive for the whole synchronous ioctl.
 */
#define LEGACY_MAX_MAPS (VPU_MAX_NUM_PORTS * 3 + 1)
/* Context selection must remain paired with this engine execution across
 * sessions; mpriv->mtx alone only serializes one open file. */
static DEFINE_MUTEX(legacy_vpu_exec_lock);
static int legacy_add_map(struct mdw_fpriv *mpriv, u64 va, u32 len,
	struct mdw_mem_map **maps, u32 *nr)
{
	struct mdw_mem_map *m;
	u32 n;
	int bucket;
	u64 full = va;

	if (!len)
		return 0;
	if (!va || va == U64_MAX)
		return -EINVAL;
	if (upper_32_bits(va) == 0)
		full |= 3ULL << 32;
	hash_for_each(mpriv->u_map_hash, bucket, m, fpriv_node) {
		if (full < m->device_va || full - m->device_va >= m->size)
			continue;
		if (len > m->size - (full - m->device_va))
			return -ERANGE;
		for (n = 0; n < *nr; n++)
			if (maps[n] == m)
				return 0;
		if (*nr == LEGACY_MAX_MAPS)
			return -E2BIG;
		maps[(*nr)++] = m;
		return 0;
	}
	/* VLM and externally imported IOVAs need not be in this session. */
	pr_warn_ratelimited("cannon-vpu: no session map for %llx+%x\n", va, len);
	return 0;
}

static int legacy_request_maps(struct mdw_fpriv *mpriv,
	struct vpu_request *req, struct mdw_mem_map **maps, u32 *nr)
{
	u32 b, plane;
	int ret;

	*nr = 0;
	if (req->buffer_count > VPU_MAX_NUM_PORTS)
		return -EINVAL;
	ret = legacy_add_map(mpriv, req->sett_ptr, req->sett_length, maps, nr);
	if (ret)
		return ret;
	for (b = 0; b < req->buffer_count; b++) {
		if (req->buffers[b].plane_count > 3)
			return -EINVAL;
		for (plane = 0; plane < req->buffers[b].plane_count; plane++) {
			struct vpu_plane *p = &req->buffers[b].planes[plane];

			ret = legacy_add_map(mpriv, p->ptr, p->length, maps, nr);
			if (ret)
				return ret;
		}
	}
	return 0;
}

/* A legacy pack is one subcommand per engine, dispatched together by
 * 4.14 mdw_dispr_pack(). APUNN's two DSP requests may synchronize inside
 * firmware, so running the first on VPU0 and waiting before the second
 * starts is not equivalent to executing the pack.
 */
struct legacy_pack_task {
	struct work_struct work;
	struct mdw_dev_info *dev;
	struct apusys_cmd_handle handle;
	struct apusys_cmdbuf cb;
	struct apu_sc_hdr_cmn *sh;
	struct dma_buf *dbuf;
	struct iosys_map wire_map;
	void *wire;
	struct mdw_mem_map *maps[LEGACY_MAX_MAPS];
	u32 nr_maps, flushed;
	bool cpu_access, vmapped;
	int ret;
};

static void legacy_pack_work(struct work_struct *work)
{
	struct legacy_pack_task *t = container_of(work, struct legacy_pack_task, work);
	struct vpu_request *req = t->cb.kva;

	t->ret = t->dev->dev->send_cmd(APUSYS_CMD_EXECUTE,
		&t->handle, t->dev->dev);
	pr_info_ratelimited("cannon-vpu-pack: uid=%llx sc=%u ret=%d algo=%.*s status=%u algret=%u time=%u us\n",
		t->handle.kid, t->handle.subcmd_idx, t->ret,
		ALGO_NAMELEN, req->algo, req->status, req->algo_ret,
		t->handle.ip_time);
}

static int legacy_pack_exec(struct mdw_fpriv *mpriv, struct apu_cmd_hdr *hdr)
{
	struct legacy_pack_task *tasks, *t;
	unsigned long contexts[2] = {};
	bool held[2] = {};
	u32 slots[2] = {0, 1};
	u32 i, n, tcm;
	int ret = 0, err;

	tasks = kcalloc(2, sizeof(*tasks), GFP_KERNEL);
	if (!tasks)
		return -ENOMEM;
	for (i = 0; i < 2; i++) {
		t = &tasks[i];
		t->sh = (void *)hdr + legacy_cmd_read_sc_ofs(hdr, i);
		t->dev = mdw_rsc_get_dinfo(APUSYS_DEVICE_VPU, i);
		if (!t->dev || !t->dev->dev || !t->dev->dev->send_cmd) {
			ret = -ENODEV;
			goto out;
		}
		if (t->sh->ofs_cb_info & APU_LEGACY_FD_MAP_FLAG) {
			t->dbuf = dma_buf_get(t->sh->ofs_cb_info & ~APU_LEGACY_FD_MAP_FLAG);
			if (IS_ERR(t->dbuf)) {
				ret = PTR_ERR(t->dbuf);
				t->dbuf = NULL;
				goto out;
			}
			if (t->sh->cb_info_size > t->dbuf->size) {
				ret = -ERANGE;
				goto out;
			}
			ret = dma_buf_begin_cpu_access(t->dbuf, DMA_BIDIRECTIONAL);
			if (ret)
				goto out;
			t->cpu_access = true;
			ret = dma_buf_vmap(t->dbuf, &t->wire_map);
			if (ret)
				goto out;
			t->vmapped = true;
			if (t->wire_map.is_iomem || !t->wire_map.vaddr) {
				ret = -EINVAL;
				goto out;
			}
			t->wire = t->wire_map.vaddr;
		} else {
			t->wire = (void *)hdr + t->sh->ofs_cb_info;
		}
		t->cb.size = t->sh->cb_info_size;
		t->cb.kva = kmemdup(t->wire, t->cb.size, GFP_KERNEL);
		if (!t->cb.kva) {
			ret = -ENOMEM;
			goto out;
		}
		if (i && t->sh->mem_ctx &&
		    t->sh->mem_ctx == tasks[0].sh->mem_ctx)
			slots[i] = 0;
		if (!held[slots[i]]) {
			ret = reviser_get_vlm(t->sh->tcm_usage, t->sh->tcm_force,
				&contexts[slots[i]], &tcm);
			if (ret)
				goto out;
			held[slots[i]] = true;
		}
		t->handle.cmdbufs = &t->cb;
		t->handle.num_cmdbufs = 1;
		t->handle.kid = hdr->uid;
		t->handle.subcmd_idx = i;
		t->handle.boost = t->sh->boost_val == APU_LEGACY_BOOST_NONE ?
			0 : t->sh->boost_val;
		t->handle.multicore_total = 1;
		t->handle.vlm_ctx = contexts[slots[i]];
		t->handle.context_callback = reviser_set_context;
		ret = reviser_set_context(APUSYS_DEVICE_VPU, i, t->handle.vlm_ctx);
		if (ret)
			goto out;
		ret = legacy_request_maps(mpriv, t->cb.kva, t->maps, &t->nr_maps);
		if (ret)
			goto out;
		for (n = 0; n < t->nr_maps; n++) {
			ret = mdw_mem_flush(mpriv, t->maps[n]);
			if (ret)
				goto out;
			t->flushed++;
		}
		INIT_WORK(&t->work, legacy_pack_work);
	}
	/* Resolve all caller FDs and flush shared inputs before either DSP
	 * starts. Workers never look up a userspace FD in their own files.
	 */
	pr_info_ratelimited("cannon-vpu-pack: uid=%llx dispatch VPU0+VPU1 pack=%u ctx=%lu/%lu\n",
		hdr->uid, tasks[0].sh->pack_id, contexts[slots[0]], contexts[slots[1]]);
	for (i = 0; i < 2; i++)
		queue_work(system_unbound_wq, &tasks[i].work);
	for (i = 0; i < 2; i++)
		flush_work(&tasks[i].work);
	for (i = 0; i < 2; i++) {
		t = &tasks[i];
		if (!ret)
			ret = t->ret;
		t->sh->ip_time = t->handle.ip_time;
		memcpy(t->wire, t->cb.kva, t->cb.size);
	}
out:
	/* Both engines are quiescent before output invalidation, VLM release
	 * and command-buffer unmapping, including the failure path.
	 */
	for (i = 0; i < 2; i++) {
		t = &tasks[i];
		while (t->flushed) {
			err = mdw_mem_invalidate(mpriv, t->maps[--t->flushed]);
			if (!ret)
				ret = err;
		}
		kfree(t->cb.kva);
		if (t->vmapped)
			dma_buf_vunmap(t->dbuf, &t->wire_map);
		if (t->cpu_access) {
			err = dma_buf_end_cpu_access(t->dbuf, DMA_BIDIRECTIONAL);
			if (!ret)
				ret = err;
		}
		if (t->dbuf)
			dma_buf_put(t->dbuf);
		if (held[i]) {
			err = reviser_free_vlm(contexts[i]);
			if (!ret)
				ret = err;
		}
	}
	kfree(tasks);
	return ret;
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
 * command. Fence-exec graphs return a sync_file for the completed work;
 * its FD is installed by the caller only after successful copyout.
 */
static int legacy_cmd_exec(struct mdw_fpriv *mpriv, struct apusys_ioctl_cmd *in,
	struct file **completion_file, int *completion_fd)
{
	static bool bank_diag_done;
	struct iosys_map map;
	struct iosys_map cb_map;
	struct dma_buf *dbuf;
	struct dma_buf *cb_dbuf;
	struct apu_cmd_hdr *hdr;
	struct apu_fence_hdr *fh = NULL;
	struct apu_sc_hdr_cmn *sh;
	struct mdw_dev_info *d;
	struct apusys_cmd_handle h;
	struct apusys_cmdbuf cb;
	bool cb_mapped;
	struct mdw_mem_map *data_maps[LEGACY_MAX_MAPS];
	unsigned long contexts[APU_LEGACY_MAX_SC] = {};
	u32 groups[APU_LEGACY_MAX_SC] = {};
	bool held[APU_LEGACY_MAX_SC] = {};
	u32 i, j, n, nr_maps, ctx_slot, tcm_size, control_end;
	u64 start_ns = ktime_get_ns();
	int sync_ret;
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

	ret = dma_buf_begin_cpu_access(dbuf, DMA_BIDIRECTIONAL);
	if (ret) {
		dma_buf_put(dbuf);
		return ret;
	}
	ret = dma_buf_vmap(dbuf, &map);
	if (ret) {
		dma_buf_end_cpu_access(dbuf, DMA_BIDIRECTIONAL);
		dma_buf_put(dbuf);
		return ret;
	}
	if (map.is_iomem || !map.vaddr) {
		dma_buf_vunmap(dbuf, &map);
		dma_buf_end_cpu_access(dbuf, DMA_BIDIRECTIONAL);
		dma_buf_put(dbuf);
		return -EINVAL;
	}

	ret = -EINVAL;
	if (in->size < sizeof(*hdr))
		goto out_unmap;
	hdr = (struct apu_cmd_hdr *)map.vaddr;
	if (hdr->magic != APUSYS_MAGIC_NUMBER || hdr->num_sc == 0 ||
	    hdr->num_sc > APU_LEGACY_MAX_SC ||
	    hdr->num_sc > (in->size - offsetof(struct apu_cmd_hdr, scofs_list_entry)) / 4)
		goto out_unmap;

	control_end = offsetof(struct apu_cmd_hdr, scofs_list_entry) +
		hdr->num_sc * sizeof(u32);
	if (hdr->flags & APU_LEGACY_FENCE_EXEC) {
		if (sizeof(*fh) > in->size - control_end)
			goto out_unmap;
		fh = (void *)hdr + control_end;
		control_end += sizeof(*fh);
		fh->fd = U64_MAX;
	}

	/*
	 * Validate every subcommand before executing anything: only VPU
	 * subcommands are implemented, and inline codebufs must stay in
	 * the command buffer the ioctl describes.
	 */
	for (i = 0; i < hdr->num_sc; i++) {
		u32 sc_ofs = legacy_cmd_read_sc_ofs(hdr, i);

		if (sc_ofs < control_end || sc_ofs > in->size ||
		    sizeof(*sh) > in->size - sc_ofs)
			goto out_unmap;
		sh = (struct apu_sc_hdr_cmn *)((u8 *)hdr + sc_ofs);
		if (sh->type != APUSYS_DEVICE_VPU || sh->cb_info_size == 0) {
			pr_info_ratelimited(
				"cannon_mdw_compat: cmd uid=%llx sc#%u dev=%u not implemented\n",
				hdr->uid, i, sh->type);
			ret = -EOPNOTSUPP;
			goto out_unmap;
		}
		groups[i] = sh->mem_ctx;
		if (sh->cb_info_size != sizeof(struct vpu_request))
			goto out_unmap;
		if (!(sh->ofs_cb_info & APU_LEGACY_FD_MAP_FLAG) &&
		    (u64)sh->ofs_cb_info + sh->cb_info_size > in->size)
			goto out_unmap;
	}

	if (hdr->num_sc == 2) {
		struct apu_sc_hdr_cmn *first, *second;

		first = (void *)hdr + legacy_cmd_read_sc_ofs(hdr, 0);
		second = (void *)hdr + legacy_cmd_read_sc_ofs(hdr, 1);
		pr_info_ratelimited("cannon-vpu-graph: uid=%llx flags=%llx pack=%u/%u memctx=%u/%u\n",
			hdr->uid, hdr->flags, first->pack_id, second->pack_id,
			first->mem_ctx, second->mem_ctx);
		if (first->pack_id && first->pack_id == second->pack_id) {
			ret = legacy_pack_exec(mpriv, hdr);
			goto out_complete;
		}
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
			if (sh->cb_info_size > cb_dbuf->size) {
				dma_buf_put(cb_dbuf);
				ret = -ERANGE;
				break;
			}
			ret = dma_buf_begin_cpu_access(cb_dbuf, DMA_BIDIRECTIONAL);
			if (ret) {
				dma_buf_put(cb_dbuf);
				break;
			}
			ret = dma_buf_vmap(cb_dbuf, &cb_map);
			if (ret || cb_map.is_iomem || !cb_map.vaddr) {
				if (!ret) {
					dma_buf_vunmap(cb_dbuf, &cb_map);
					ret = -EINVAL;
				}
				dma_buf_end_cpu_access(cb_dbuf, DMA_BIDIRECTIONAL);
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
		ctx_slot = i;
		if (groups[i])
			for (j = 0; j < i; j++)
				if (groups[j] == groups[i]) {
					ctx_slot = j;
					break;
				}
		if (!held[ctx_slot]) {
			ret = reviser_get_vlm(sh->tcm_usage, sh->tcm_force,
				&contexts[ctx_slot], &tcm_size);
			if (ret)
				goto out_cb;
			held[ctx_slot] = true;
		}
		h.vlm_ctx = contexts[ctx_slot];
		h.context_callback = reviser_set_context;
		ret = reviser_set_context(APUSYS_DEVICE_VPU, 0, h.vlm_ctx);
		if (ret)
			goto out_cb;
		ret = legacy_request_maps(mpriv, cb.kva, data_maps, &nr_maps);
		if (ret)
			goto out_cb;
		for (n = 0; n < nr_maps; n++) {
			ret = mdw_mem_flush(mpriv, data_maps[n]);
			if (ret)
				break;
		}
		if (!ret)
			ret = d->dev->send_cmd(APUSYS_CMD_EXECUTE, &h, d->dev);
		while (n) {
			sync_ret = mdw_mem_invalidate(mpriv, data_maps[--n]);
			if (!ret)
				ret = sync_ret;
		}
		sh->ip_time = h.ip_time;
		for (j = i + 1; groups[i] && j < hdr->num_sc; j++)
			if (groups[j] == groups[i])
				break;
		if (!groups[i] || j == hdr->num_sc) {
			sync_ret = reviser_free_vlm(contexts[ctx_slot]);
			held[ctx_slot] = false;
			if (!ret)
				ret = sync_ret;
		}
		pr_info_ratelimited("CANNON_TRACE: legacy cmd uid=%llx sc#%u ret=%d algo=%.*s status=%u algret=%u time=%u us\n",
			hdr->uid, i, ret, ALGO_NAMELEN,
			((struct vpu_request *)cb.kva)->algo,
			((struct vpu_request *)cb.kva)->status,
			((struct vpu_request *)cb.kva)->algo_ret, h.ip_time);
out_cb:
		if (cb_mapped) {
			dma_buf_vunmap(cb_dbuf, &cb_map);
			dma_buf_end_cpu_access(cb_dbuf, DMA_BIDIRECTIONAL);
			dma_buf_put(cb_dbuf);
		}
		if (ret)
			break;
	}
out_complete:
	/* The work is done (or failed) synchronously. */
	in->cmd_id = hdr->uid;
	hdr->flags = (hdr->flags & ~APU_LEGACY_STATUS_MASK) |
		(ret ? 2ULL << 2 : 0);
	if (fh) {
		fh->total_time = min_t(u64, U32_MAX,
			(ktime_get_ns() - start_ns) / 1000);
		fh->status = ret ? 2 : 0;
		if (!ret) {
			struct dma_fence *fence;
			struct sync_file *sf;
			int fd;

			fd = get_unused_fd_flags(O_CLOEXEC);
			if (fd < 0) {
				ret = fd;
				goto out_unmap;
			}
			/* This fence describes work that has actually completed,
			 * including the output-buffer cache handoff above.
			 */
			fence = dma_fence_get_stub();
			sf = sync_file_create(fence);
			dma_fence_put(fence);
			if (!sf) {
				put_unused_fd(fd);
				ret = -ENOMEM;
				goto out_unmap;
			}
			*completion_fd = fd;
			*completion_file = sf->file;
			fh->fd = fd;
		}
	}

out_unmap:
	for (i = 0; i < APU_LEGACY_MAX_SC; i++)
		if (held[i])
			reviser_free_vlm(contexts[i]);
	dma_buf_vunmap(dbuf, &map);
	sync_ret = dma_buf_end_cpu_access(dbuf, DMA_BIDIRECTIONAL);
	if (!ret)
		ret = sync_ret;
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
	case 2: /* MEM_FREE: 4.14 releases the cookie's owned mapping too */
	case 4: /* MEM_UNIMPORT */
	case 16: /* MEM_UNMAP */
		ret = legacy_mem_unmap(mpriv, &um);
		if (ret)
			return ret;
		return copy_mem_to_user_checked(uarg, &um, mpriv, NULL);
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
		struct file *completion_file = NULL;
		int completion_fd = -1;

		if (copy_from_user(&ic, (void __user *)arg, sizeof(ic)))
			return -EFAULT;
		mutex_lock(&mpriv->mtx);
		if (nr == _IOC_NR(APUSYS_IOCTL_WAIT_CMD))
			ret = 0; /* execution already finished at submit */
		else {
			mutex_lock(&legacy_vpu_exec_lock);
			ret = legacy_cmd_exec(mpriv, &ic, &completion_file, &completion_fd);
			mutex_unlock(&legacy_vpu_exec_lock);
		}
		mutex_unlock(&mpriv->mtx);
		/* ASYNC hands the (already final) command id back. */
		if (!ret && nr == _IOC_NR(APUSYS_IOCTL_RUN_CMD_ASYNC) &&
		    copy_to_user((void __user *)arg, &ic, sizeof(ic)))
			ret = -EFAULT;
		if (completion_file) {
			if (ret) {
				fput(completion_file);
				put_unused_fd(completion_fd);
			} else {
				fd_install(completion_fd, completion_file);
			}
		}
		return ret;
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
