// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_common: start-up, memory pools, blocks, mappings, cache.
 *
 * Behaviour follows Novatek's NA51103 library:
 *  - a block handle is its physical address (256-byte aligned) | DDR id;
 *  - blocks come from the kernel's pools by name ("<pool>_ddr<n>",
 *    "common_ddr<n>") through /dev/ms;
 *  - mappings go through /dev/nvtmem0, whose mapping type (cached or
 *    bufferable) is set right before each mmap; cache maintenance is the
 *    same device's MEMORY_SYNC.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hdal_int.h"
#include <hdal_chip.h>
#include "kapi.h"

static pthread_mutex_t common_lock = PTHREAD_MUTEX_INITIALIZER;
static int init_count;
static int nvtmem_fd = -1;
static HD_COMMON_MEM_INIT_CONFIG saved_cfg;

/* one mapping: what the caller got, and what was really mapped */
struct mapping {
	void *va;
	void *base;
	size_t len;
	UINTPTR pa;
};
static struct mapping maps[HD_COMMON_MEM_MAX_MMAP_NUM];
static pthread_mutex_t map_lock = PTHREAD_MUTEX_INITIALIZER;

/* start_list batching and trigger buffer checks (kept for the API) */

int hd_common_ready(void)
{
	return init_count > 0;
}

static int nvtmem(void)
{
	if (nvtmem_fd < 0)
		nvtmem_fd = hd_sys_open("/dev/nvtmem0", O_RDWR);
	return nvtmem_fd;
}

/*
 * The processes using the HDAL (VPD_SET/GET_HDAL_MODULE_INFO): each
 * registers its pid at hd_common_init. A process that has called
 * hd_common_share_init(1) before hd_common_init, and finds another
 * process registered and the share flag set, shares that process's HDAL
 * (the "secondary" process, as with the vendor library): its pools, blocks
 * and devices; it does not lay out anything or release the first
 * process's graphs. The vendor keeps one /dev/vpd fd for this, opened by
 * the first of these calls: a check made before any of them opened it says
 * "not shared".
 */
static int pid_fd = -1;
static int secondary;

static int pid_dev(int open_it)
{
	if (pid_fd < 0 && open_it)
		pid_fd = hd_sys_open("/dev/vpd", O_RDWR | O_SYNC);
	return pid_fd;
}

static HD_RESULT module_info(unsigned int cmd, unsigned int a0, int pid)
{
	vpd_hdal_module_info_t m;

	memset(&m, 0, sizeof(m));
	m.cmd = cmd;
	m.arg[0] = a0;
	m.arg[3] = pid;
	return hd_chip_ioctl(pid_fd, VPD_SET_HDAL_MODULE_INFO, &m, 0) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_common_share_init(UINT32 enable)
{
	int opened = pid_fd < 0;

	if (pid_dev(1) < 0)
		return HD_ERR_SYS;
	if (module_info(VPD_HDAL_CMD_SHARE, enable, 0) != HD_OK)
		HDAL_ERR("share flag %u: %s", enable, strerror(errno));
	if (opened && !enable) {
		hd_sys_close(pid_fd);
		pid_fd = -1;
	}
	return HD_OK;
}

HD_RESULT hd_common_add_pid(void)
{
	if (pid_dev(1) < 0)
		return HD_ERR_SYS;
	return module_info(VPD_HDAL_CMD_PID, 1, getpid());
}

HD_RESULT hd_common_del_pid(void)
{
	if (pid_fd < 0)
		return HD_ERR_SYS;
	return module_info(VPD_HDAL_CMD_PID, 0, getpid());
}

HD_RESULT hd_common_get_checkvpd(UINT32 *p_flag)
{
	vpd_hdal_module_info_t m;

	if (!p_flag)
		return HD_ERR_NULL_PTR;
	*p_flag = 0;
	if (pid_fd < 0)
		return HD_OK;
	memset(&m, 0, sizeof(m));
	if (hd_chip_ioctl(pid_fd, VPD_GET_HDAL_MODULE_INFO, &m, 0) == 0)
		*p_flag = m.arg[VPD_HDAL_INFO_SHARE];
	return HD_OK;
}

HD_RESULT hd_common_check_pid(UINT32 reserved, UINT32 *p_shared)
{
	vpd_hdal_module_info_t m;
	UINT32 flag = 0;

	if (!p_shared)
		return HD_ERR_NULL_PTR;
	*p_shared = 0;
	hd_common_get_checkvpd(&flag);
	if (!flag)
		return HD_OK;
	memset(&m, 0, sizeof(m));
	if (hd_chip_ioctl(pid_fd, VPD_GET_HDAL_MODULE_INFO, &m, 0) < 0)
		return HD_ERR_SYS;
	*p_shared = m.arg[VPD_HDAL_INFO_PIDS] & 1;
	return HD_OK;
}

HD_RESULT hd_common_init(UINT32 sys_config_type)
{
	HD_RESULT r = HD_OK;
	UINT32 shared = 0;

	(void)sys_config_type;	/* NA51103: not used */
	pthread_mutex_lock(&common_lock);
	if (init_count++ > 0)
		goto out;
	hd_common_check_pid(0, &shared);
	hd_common_add_pid();
	secondary = shared != 0;
	r = hd_chip_init(secondary);
	if (r != HD_OK) {
		hd_common_del_pid();
		init_count = 0;
		goto out;
	}
	if (secondary)
		HDAL_LOG("sharing the HDAL of another process");
	nvtmem();
out:
	pthread_mutex_unlock(&common_lock);
	return r;
}

HD_RESULT hd_common_uninit(void)
{
	pthread_mutex_lock(&common_lock);
	if (init_count <= 0) {
		pthread_mutex_unlock(&common_lock);
		return HD_ERR_UNINIT;
	}
	if (--init_count == 0) {
		UINT32 shared = 0;

		hd_bind_collect_stop();
		hd_common_del_pid();
		hd_chip_uninit();
		hd_sys_close(nvtmem_fd);
		nvtmem_fd = -1;
		/* as the vendor's: while another process shares, the pid fd stays (check_pid still answers) */
		hd_common_check_pid(0, &shared);
		if (!shared) {
			hd_sys_close(pid_fd);
			pid_fd = -1;
		}
		secondary = 0;
	}
	pthread_mutex_unlock(&common_lock);
	return HD_OK;
}

/* ---- pools ---- */

HD_RESULT hd_common_mem_init(HD_COMMON_MEM_INIT_CONFIG *cfg)
{
	HD_RESULT r;

	if (!cfg)
		return HD_ERR_NULL_PTR;
	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	memcpy(&saved_cfg, cfg, sizeof(saved_cfg));
	r = hd_chip_mem_init(cfg);
	return r;
}

HD_RESULT hd_common_mem_uninit(void)
{
	return hd_chip_mem_uninit();
}

HD_RESULT hd_common_mem_get(HD_COMMON_MEM_PARAM_ID id, VOID *p)
{
	if (!p)
		return HD_ERR_NULL_PTR;
	switch (id) {
	case HD_COMMON_MEM_PARAM_INIT_CONFIG:
		memcpy(p, &saved_cfg, sizeof(saved_cfg));
		return HD_OK;
	case HD_COMMON_MEM_PARAM_POOL_CONFIG:
		return hd_chip_pool_info(p);
	case HD_COMMON_MEM_PARAM_VIRT_INFO: {
		HD_COMMON_MEM_VIRT_INFO *vi = p;
		vpd_get_usr_va_info_t q;

		memset(&q, 0, sizeof(q));
		q.va = (kulong)(uintptr_t)vi->va;
		if (hd_chip_ioctl(hd_chip_vpd_fd(), VPD_GET_USR_VA_INFO, &q, 0) < 0)
			return HD_ERR_NG;
		vi->pa = q.pa;
		vi->cached = q.cached;
		return HD_OK;
	}
	default:
		return HD_ERR_PARAM;
	}
}

/* ---- blocks ---- */

int hd_mem_alloc_blk(const char *pool_name, UINT32 size, unsigned int ddr, UINTPTR *pa)
{
	ms_alloc_info_t a;
	int fd = hd_chip_ms_fd();

	if (fd < 0)
		return -1;
	memset(&a, 0, sizeof(a));
	a.info.ddr_id = ddr;
	a.info.size = size;
	snprintf(a.info.pool_name, sizeof(a.info.pool_name), "%s", pool_name);
	a.info.alloc_tag = MS_ALLOC_TAG_HDAL;
	if (hd_chip_ioctl(fd, USR_MS_ALLOC_BUFFER, &a, 0) < 0) {
		HDAL_ERR("no %u bytes in pool %s (errno %d)", (unsigned)size, pool_name, errno);
		return -1;
	}
	*pa = a.info.addr_pa;
	return 0;
}

int hd_mem_free_blk(UINTPTR pa, unsigned int ddr)
{
	ms_alloc_info_t a;
	int fd = hd_chip_ms_fd();

	if (fd < 0 || !pa)
		return -1;
	memset(&a, 0, sizeof(a));
	a.info.ddr_id = ddr;
	a.info.addr_pa = pa;
	a.info.alloc_tag = MS_ALLOC_TAG_HDAL;
	return hd_chip_ioctl(fd, USR_MS_FREE_BUFFER, &a, 0) < 0 ? -1 : 0;
}

HD_COMMON_MEM_VB_BLK hd_common_mem_get_block(HD_COMMON_MEM_POOL_TYPE type, UINT32 blk_size,
					     HD_COMMON_MEM_DDR_ID ddr)
{
	char name[48];
	UINTPTR pa;

	if (!blk_size || (unsigned int)ddr >= DDR_ID_MAX)
		return HD_COMMON_MEM_VB_INVALID_BLK;
	if (hd_chip_pool_name(type, ddr, name, sizeof(name)) < 0)
		return HD_COMMON_MEM_VB_INVALID_BLK;
	if (hd_mem_alloc_blk(name, blk_size, ddr, &pa) < 0)
		return HD_COMMON_MEM_VB_INVALID_BLK;
	if (pa & 0xff) {
		/* the handle carries the DDR in its low byte: such a block could not be released */
		HDAL_ERR("block at %#lx is not 256-byte aligned", (unsigned long)pa);
		hd_mem_free_blk(pa, ddr);
		return HD_COMMON_MEM_VB_INVALID_BLK;
	}
	return pa | (UINTPTR)ddr;
}

UINTPTR hd_common_mem_blk2pa(HD_COMMON_MEM_VB_BLK blk)
{
	if (blk == HD_COMMON_MEM_VB_INVALID_BLK)
		return 0;
	return blk & ~(UINTPTR)0xff;
}

HD_RESULT hd_common_mem_release_block(HD_COMMON_MEM_VB_BLK blk)
{
	if (blk == HD_COMMON_MEM_VB_INVALID_BLK || !(blk & ~(UINTPTR)0xff))
		return HD_ERR_PARAM;
	return hd_mem_free_blk(blk & ~(UINTPTR)0xff, blk & 0xff) < 0 ? HD_ERR_NG : HD_OK;
}

/* ---- mappings ---- */

void *hd_mem_map(int cached, UINTPTR pa, UINT32 size)
{
	long pg = sysconf(_SC_PAGESIZE);
	UINTPTR base = pa / pg * pg;
	size_t len = pa + size - base;
	uintptr_t type = cached ? NVTMEM_ALLOC_CACHEABLE : NVTMEM_ALLOC_BUFFERABLE;
	void *p = NULL;
	unsigned int i;

	if (!pa || !size || nvtmem() < 0)
		return NULL;
	pthread_mutex_lock(&map_lock);
	for (i = 0; i < ARRAY_SIZE(maps) && maps[i].base; i++)
		;
	if (i == ARRAY_SIZE(maps)) {
		HDAL_ERR("mapping table full");
		goto out;
	}
	type |= NVTMEM_ALLOC_MAP_ONLY;
	if (hd_chip_ioctl(nvtmem_fd, NVTMEM_ALLOC_TYPE, &type, 0) < 0)
		goto out;
	maps[i].base = hd_sys_mmap(len, nvtmem_fd, base);
	if (!maps[i].base)
		goto out;
	maps[i].len = len;
	maps[i].pa = pa;
	maps[i].va = (char *)maps[i].base + (pa - base);
	p = maps[i].va;
out:
	pthread_mutex_unlock(&map_lock);
	return p;
}

int hd_mem_unmap(void *va)
{
	unsigned int i;
	int r = -1;

	pthread_mutex_lock(&map_lock);
	for (i = 0; i < ARRAY_SIZE(maps); i++) {
		if (maps[i].base && maps[i].va == va) {
			hd_sys_munmap(maps[i].base, maps[i].len);
			memset(&maps[i], 0, sizeof(maps[i]));
			r = 0;
			break;
		}
	}
	pthread_mutex_unlock(&map_lock);
	return r;
}

void *hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE type, UINTPTR pa, UINT32 size)
{
	unsigned int ddr;

	if (type >= HD_COMMON_MEM_MEM_TYPE_MAX)
		return NULL;
	/* only the HDAL memory may be mapped */
	if (hd_common_ready() && hd_chip_ddr_of_pa(pa, &ddr) < 0) {
		HDAL_ERR("%#lx is not HDAL memory", (unsigned long)pa);
		return NULL;
	}
	return hd_mem_map(type == HD_COMMON_MEM_MEM_TYPE_CACHE, pa, size);
}

HD_RESULT hd_common_mem_munmap(void *va, unsigned int size)
{
	(void)size;
	return hd_mem_unmap(va) < 0 ? HD_ERR_NG : HD_OK;
}

static HD_RESULT cache_sync(void *va, unsigned int size, unsigned int dir)
{
	struct nvtmem_vaddr_info v;

	if (!va || !size || dir > 2 || nvtmem() < 0)
		return HD_ERR_SYS;
	v.vaddr = (uintptr_t)va;
	v.length = size;
	v.dir = dir;
	return hd_chip_ioctl(nvtmem_fd, NVTMEM_MEMORY_SYNC, &v, 0) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_common_mem_flush_cache(void *va, unsigned int size)
{
	return cache_sync(va, size, 0);
}

HD_RESULT hd_common_mem_cache_sync(void *va, unsigned int size, HD_COMMON_MEM_DMA_DIR dir)
{
	return cache_sync(va, size, (unsigned int)dir);
}

HD_RESULT hd_common_mem_alloc(CHAR *name, UINTPTR *phy_addr, void **virt_addr, UINT32 size,
			      HD_COMMON_MEM_DDR_ID ddr)
{
	char pool[48];
	UINTPTR pa;

	if (!phy_addr || !virt_addr)
		return HD_ERR_NULL_PTR;
	if (!size || (unsigned int)ddr >= DDR_ID_MAX)
		return HD_ERR_INV;
	(void)name;	/* only logged by the vendor; ms knows the pool, not the name */
	if (hd_chip_pool_name(HD_COMMON_MEM_USER_BLK, ddr, pool, sizeof(pool)) < 0)
		return HD_ERR_NOT_FOUND;
	if (hd_mem_alloc_blk(pool, size, ddr, &pa) < 0)
		return HD_ERR_FAIL;
	*phy_addr = pa;
	*virt_addr = hd_mem_map(1, pa, size);
	if (!*virt_addr) {
		hd_mem_free_blk(pa, ddr);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_common_mem_free(UINTPTR phy_addr, void *virt_addr)
{
	unsigned int ddr;

	if (!phy_addr || !virt_addr)
		return HD_ERR_INV;
	hd_mem_unmap(virt_addr);
	if (hd_chip_ddr_of_pa(phy_addr, &ddr) < 0)
		return HD_OK;
	return hd_mem_free_blk(phy_addr, ddr) < 0 ? HD_ERR_FAIL : HD_OK;
}

HD_RESULT hd_common_dmacopy(HD_COMMON_MEM_DDR_ID src_ddr, UINTPTR src_pa,
			    HD_COMMON_MEM_DDR_ID dst_ddr, UINTPTR dst_pa, UINT32 len)
{
	struct {
		unsigned int dst_ddr, dst_pa, src_ddr, src_pa, len, reserved;
	} c = { dst_ddr, (unsigned int)dst_pa, src_ddr, (unsigned int)src_pa, len, 0 };
	int fd, r;

	if (src_pa > 0xffffffffu || dst_pa > 0xffffffffu)
		return HD_ERR_PARAM;
	fd = hd_sys_open("/dev/dma_util", O_WRONLY);
	if (fd < 0)
		return HD_ERR_SYS;
	r = hd_chip_ioctl(fd, _IOW('h', 1, c), &c, 0);
	hd_sys_close(fd);
	return r ? HD_ERR_SYS : HD_OK;
}

/* ---- sizes ---- */

#define A(x, a)	(((x) + (a) - 1) & ~((a) - 1))

static UINT32 dec_mb_size(UINT32 w, UINT32 h)
{
	return (A(h, 64) * A(w, 64)) >> 4;
}

UINT32 hd_frame_size(UINT32 w, UINT32 h, HD_VIDEO_PXLFMT fmt)
{
	switch ((UINT32)fmt) {
	case 0x510cd420:	/* YUV420_MB3 */
	case HD_VIDEO_PXLFMT_YUV420_MB2:
	case HD_VIDEO_PXLFMT_YUV420_W8:
		return A(h, 64) * A(w, 64) * 3 / 2;
	case HD_VIDEO_PXLFMT_YUV420:
	case HD_VIDEO_PXLFMT_YUV420_PLANAR:
		return A(h, 2) * A(w, 16) * 3 / 2;
	case HD_VIDEO_PXLFMT_YUV420_MB:
		return A(h, 16) * A(w, 16) * 3 / 2;
	case HD_VIDEO_PXLFMT_YUV422:
	case HD_VIDEO_PXLFMT_YUV422_PLANAR:
	case HD_VIDEO_PXLFMT_YUV422_ONE:
	case HD_VIDEO_PXLFMT_ARGB1555:
	case HD_VIDEO_PXLFMT_RGB565:
		return A(h, 2) * A(w, 8) * 2;
	case HD_VIDEO_PXLFMT_RGB888_PLANAR:
		return w * h * 3;
	case HD_VIDEO_PXLFMT_ARGB8888:
		return w * h * 4;
	case HD_VIDEO_PXLFMT_YUV422_NVX3:
		return A(h, 2) * ((w + 31) >> 5) * 48;
	case HD_VIDEO_PXLFMT_YUV420_NVX3:
		return A(h, 2) * ((((w + 31) >> 5) * 3 + 1) / 2) * 24;
	case HD_PXLFMT_NVX4:
		return hd_dec_side_offset(w, h) + hd_dec_side_size(w, h) + dec_mb_size(w, h);
	default:
		return 0;
	}
}

/* the decoder's side information and macroblock information after a frame */
UINT32 hd_dec_side_size(UINT32 w, UINT32 h)
{
	return A(((((h + 63) >> 3) & ~7u) * A(((w + 63) >> 2) & ~15u, 128)) * 3 / 2, 4096);
}

UINT32 hd_dec_side_offset(UINT32 w, UINT32 h)
{
	return A(A(w, 64) * A(h, 64) * 3 / 2, 4096);
}

/*
 * Bytes a frame needs. A decoder output (sign 264D/265D, or the NVX4
 * format) is the picture plus its side and macroblock information; the
 * vendor library counts those twice for it, and so does this one, so that
 * buffers sized by either fit both.
 */
UINT32 hd_common_mem_calc_buf_size(void *p_hd_data)
{
	const HD_VIDEO_FRAME *f = p_hd_data;
	UINT32 size, w, h;

	if (!f)
		return 0;
	w = f->dim.w;
	h = f->dim.h;
	if (!VDEC_FRAME_SIDE_INFO && f->sign == MAKEFOURCC('2', '6', '4', 'D'))
		size = A(h, 64) * A(w, 64) * 3 / 2;	/* NA51068: the picture alone, as its vendor library */
	else if (!VDEC_FRAME_SIDE_INFO && f->sign == MAKEFOURCC('2', '6', '5', 'D'))
		/*
		 * NA51068 H.265: the picture, then (16-aligned) the MB info the
		 * decoder writes for every picture, a sixteenth of the area. Its
		 * kflow_videodec refuses a smaller output ("too small for
		 * DST_BG_DIM ... and its MB info"), and push_in_buf passes this
		 * size down, so the picture alone never decodes.
		 */
		size = A(A(h, 64) * A(w, 64) * 3 / 2, 16) + A(h, 64) * A(w, 64) / 16;
	else if (f->sign == MAKEFOURCC('2', '6', '5', 'D') || f->sign == MAKEFOURCC('2', '6', '4', 'D') ||
	    (UINT32)f->pxlfmt == HD_PXLFMT_NVX4)
		size = hd_frame_size(w, h, HD_PXLFMT_NVX4) + hd_dec_side_size(w, h) +
		       dec_mb_size(w, h);
	else if (f->sign == MAKEFOURCC('J', 'P', 'G', 'D'))
		size = A(h, 16) * A(w, 64) * 3 / 2;
	else if (f->pxlfmt)
		return A(hd_frame_size(w, h, f->pxlfmt), 16);
	else
		size = A(h, 2) * A(w, 8) * 2;
	if (f->ddr_id == 2)	/* the vendor adds a w x h plane in this case */
		size += w * h;
	return A(size, 16);
}

/* ---- NA51103 helpers ---- */

/* start batching (bind.c); out of range: -1, as the vendor's */
HD_RESULT hd_common_set_start_wait(UINT32 ms)
{
	if (ms < 1 || ms > 499)
		return HD_ERR_NOT_SUPPORT;
	return hd_bind_collect_set(0, ms);
}

HD_RESULT hd_common_get_start_wait(UINT32 *ms)
{
	if (!ms)
		return HD_ERR_NULL_PTR;
	hd_bind_collect_get(NULL, ms);
	return HD_OK;
}

HD_RESULT hd_common_set_max_queue_pathid(UINT32 n)
{
	if (n < 1 || n > 255)
		return HD_ERR_NOT_SUPPORT;
	return hd_bind_collect_set(n, 0);
}

HD_RESULT hd_common_get_max_queue_pathid(UINT32 *n)
{
	if (!n)
		return HD_ERR_NULL_PTR;
	hd_bind_collect_get(n, NULL);
	return HD_OK;
}

HD_RESULT hd_common_get_all_queue_pathid(UINT32 *nu, UINT32 *list)
{
	if (!nu || !list || !*nu)
		return HD_ERR_FAIL;
	hd_bind_collect_list(nu, list);
	return HD_OK;
}

HD_RESULT hd_common_clear_all_blk(void)
{
	int z = 0;

	hd_chip_ioctl(hd_chip_vpd_fd(), VPD_CLEAR_ALL_BLK, &z, 0);
	return HD_OK;
}

HD_RESULT hd_common_clear_pool_blk(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr)
{
	struct {
		unsigned int ddr_id;
		char name[32];
	} c;

	if ((unsigned int)ddr >= DDR_ID_MAX)
		return HD_ERR_RESOURCE;
	memset(&c, 0, sizeof(c));
	c.ddr_id = ddr;
	if (hd_chip_pool_name(type, ddr, c.name, sizeof(c.name)) < 0)
		return HD_ERR_NG;
	if (type == HD_COMMON_MEM_COMMON_POOL)
		return HD_ERR_SYS;	/* as the vendor's: the common pool has no name here */
	return hd_chip_ioctl(hd_chip_vpd_fd(), VPD_CLEAR_BLK_BY_POOL, &c, 0) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_common_get_pool_size(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr, UINT32 *size)
{
	ms_query_size_t q;

	if (!size)
		return HD_ERR_NULL_PTR;
	*size = 0;
	if ((unsigned int)ddr >= DDR_ID_MAX)
		return HD_ERR_RESOURCE;
	memset(&q, 0, sizeof(q));
	q.ddr_id = ddr;
	if (hd_chip_pool_name(type, ddr, q.pool_name, sizeof(q.pool_name)) < 0)
		return HD_ERR_NG;
	if (type == HD_COMMON_MEM_COMMON_POOL)
		return HD_OK;	/* as the vendor's: 0 (the common pool has no name here) */
	if (hd_chip_ioctl(hd_chip_ms_fd(), USR_MS_GET_POOL_SIZE, &q, 0) == 0)
		*size = q.free_size;
	return HD_OK;
}

/*
 * A pool's own block layout (USR_MS_POOL_LAYOUT): attr_nr sizes, each
 * larger than the one before, nr blocks of each, range at most a third of
 * the size; user_del drops the layout given before. The pool of DDR 0, as
 * the vendor's; the common pool has none (HD_OK, nothing done).
 */
HD_RESULT hd_common_pool_layout(HD_COMMON_MEM_POOL_TYPE type, INT32 attr_nr,
				HD_COMMON_MEM_LAYOUT_ATTR *attr, UINT32 user_del)
{
	ms_fixed_pool_layout_t l;
	INT32 i;

	for (i = 0; i < attr_nr; i++) {
		if (!attr || !attr[i].nr || !attr[i].size || attr[i].range > attr[i].size / 3 ||
		    (i && attr[i].size <= attr[i - 1].size))
			return HD_ERR_NG;
	}
	memset(&l, 0, sizeof(l));
	if (hd_chip_pool_name(type, 0, l.pool_name, sizeof(l.pool_name)) < 0)
		return HD_ERR_NG;
	if (type == HD_COMMON_MEM_COMMON_POOL)
		return HD_OK;
	l.layout_attr = (kulong)(uintptr_t)attr;
	l.layout_attr_nr = attr_nr;
	l.user_del_layout = user_del;
	return hd_chip_ioctl(hd_chip_ms_fd(), USR_MS_POOL_LAYOUT, &l, 0) < 0 ? HD_ERR_NG : HD_OK;
}

/*
 * The blocks of a pool (DDR 0) in use: at most *p_nr of them into buf,
 * *p_nr = how many the kernel gave. The common pool: HD_OK, *p_nr as it was.
 */
HD_RESULT hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_POOL_TYPE type, INT32 *p_nr,
					  HD_COMMON_MEM_BUF_INFO *buf)
{
	ms_pool_buf_info_t q;

	if (!p_nr || (!buf && *p_nr > 0))
		return HD_ERR_NG;
	memset(&q, 0, sizeof(q));
	if (hd_chip_pool_name(type, 0, q.pool_name, sizeof(q.pool_name)) < 0)
		return HD_ERR_NG;
	if (type == HD_COMMON_MEM_COMMON_POOL)
		return HD_OK;
	q.buf_info_nr = *p_nr;
	q.buf_info = (kulong)(uintptr_t)buf;
	if (hd_chip_ioctl(hd_chip_ms_fd(), USR_MS_GET_POOL_BUF_INFO, &q, 0) < 0)
		return HD_ERR_NG;
	*p_nr = q.buf_info_nr;
	return HD_OK;
}

/* whether vpd checks the buffers of a user trigger type (in, out) */
HD_RESULT hd_common_set_chk_trigger_buf(UINT32 type, UINT32 chk_in, UINT32 chk_out)
{
	vpd_chk_trigger_buf_t c = { type, chk_in, chk_out };

	if (type >= 16 || chk_in > 1 || chk_out > 1)
		return HD_ERR_NG;
	return hd_chip_ioctl(hd_chip_vpd_fd(), VPD_SET_CHK_TRI_BUF_INFO, &c, 0) < 0 ? HD_ERR_NG : HD_OK;
}

/* p[0] the type, p[1] / p[2] filled in: its in / out checks */
HD_RESULT hd_common_get_chk_trigger_buf(UINT32 *p)
{
	vpd_chk_trigger_buf_t c;

	if (!p || p[0] >= 16)
		return HD_ERR_NG;
	memset(&c, 0, sizeof(c));
	c.type = p[0];
	if (hd_chip_ioctl(hd_chip_vpd_fd(), VPD_GET_CHK_TRI_BUF_INFO, &c, 0) < 0)
		return HD_ERR_NG;
	p[1] = c.chk_in;
	p[2] = c.chk_out;
	return HD_OK;
}

/*
 * Extended pool types (Novatek's libvendor_media registers its own): a
 * name for a type outside the HDAL's (1..37, 100..112), ten at most.
 * hd_common_mem_init gives a pool of such a type to the encoder when its
 * name starts with HD_COMMON_MEM_ENC_INFO_POOL and leaves any other out.
 */
#define EXT_POOLS	10
static struct {
	int type;
	int used;
	char name[36];
} ext_pool[EXT_POOLS];
static pthread_mutex_t ext_lock = PTHREAD_MUTEX_INITIALIZER;

/* a slot keeps its type after a removal, as the vendor's (found again by idx and remove) */
static int ext_idx(int type)
{
	int i;

	for (i = 0; i < EXT_POOLS; i++)
		if (ext_pool[i].type == type && (ext_pool[i].used || type))
			return i;
	return -1;
}

INT32 common_set_extended_pool(INT32 type, CHAR *name)
{
	int i;

	if ((type >= 1 && type <= 37) || (type >= 100 && type <= 112))
		return HD_ERR_NOT_ALLOW;
	if (!name || !name[0])
		return HD_ERR_NULL_PTR;
	pthread_mutex_lock(&ext_lock);
	i = ext_idx(type);
	if (i < 0)
		for (i = 0; i < EXT_POOLS && ext_pool[i].used; i++)
			;
	if (i < EXT_POOLS) {
		ext_pool[i].type = type;
		ext_pool[i].used = 1;
		snprintf(ext_pool[i].name, sizeof(ext_pool[i].name), "%s", name);
	}
	pthread_mutex_unlock(&ext_lock);
	return i < EXT_POOLS ? HD_OK : HD_ERR_NOT_AVAIL;
}

INT32 common_get_extended_pool_type_idx(INT32 type)
{
	int i;

	pthread_mutex_lock(&ext_lock);
	i = ext_idx(type);
	pthread_mutex_unlock(&ext_lock);
	return i;
}

INT32 common_remove_extended_pool_type(INT32 type)
{
	int i;

	pthread_mutex_lock(&ext_lock);
	i = ext_idx(type);
	if (i >= 0) {
		ext_pool[i].used = 0;
		ext_pool[i].name[0] = 0;
	}
	pthread_mutex_unlock(&ext_lock);
	return i < 0 ? HD_ERR_NOT_FOUND : HD_OK;
}

const char *hd_common_ext_pool_name(unsigned int type)
{
	int i = common_get_extended_pool_type_idx((INT32)type);

	return i < 0 || !ext_pool[i].used ? NULL : ext_pool[i].name;
}

INT hd_common_pcie_get_chip_num(VOID)
{
	return 1;
}

HD_RESULT hd_common_pcie_init(void) { return HD_ERR_NOT_SUPPORT; }
HD_RESULT hd_common_pcie_uninit(void) { return HD_ERR_NOT_SUPPORT; }
HD_RESULT hd_common_pcie_open(char *name, HD_COMMON_PCIE_CHIP chip, int chan, int mode) { return HD_ERR_NOT_SUPPORT; }
HD_RESULT hd_common_pcie_close(HD_COMMON_PCIE_CHIP chip, int chan) { return HD_ERR_NOT_SUPPORT; }
HD_RESULT hd_common_pcie_get(HD_COMMON_PCIE_CHIP chip, int chan, HD_COMMON_PCIE_PARAM_ID id, void *p) { return HD_ERR_NOT_SUPPORT; }
HD_RESULT hd_common_pcie_set(HD_COMMON_PCIE_CHIP chip, int chan, HD_COMMON_PCIE_PARAM_ID id, void *p) { return HD_ERR_NOT_SUPPORT; }
int hd_common_pcie_recv(HD_COMMON_PCIE_CHIP chip, int chan, unsigned char *b, unsigned int l) { return HD_ERR_NOT_SUPPORT; }
int hd_common_pcie_send(HD_COMMON_PCIE_CHIP chip, int chan, unsigned char *b, unsigned int l) { return HD_ERR_NOT_SUPPORT; }
