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

static int hdal_pid(int add)
{
	vpd_hdal_module_info_t m;
	int fd = hd_chip_vpd_fd();

	if (fd < 0)
		return -1;
	memset(&m, 0, sizeof(m));
	m.cmd = 1;
	m.arg[0] = add;
	m.arg[3] = getpid();
	return hd_sys_ioctl(fd, VPD_SET_HDAL_MODULE_INFO, &m, 0);
}

HD_RESULT hd_common_init(UINT32 sys_config_type)
{
	HD_RESULT r = HD_OK;

	(void)sys_config_type;	/* NA51103: not used */
	pthread_mutex_lock(&common_lock);
	if (init_count++ > 0)
		goto out;
	r = hd_chip_init();
	if (r != HD_OK) {
		init_count = 0;
		goto out;
	}
	hdal_pid(1);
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
		hd_bind_collect_stop();
		hdal_pid(0);
		hd_chip_uninit();
		hd_sys_close(nvtmem_fd);
		nvtmem_fd = -1;
	}
	pthread_mutex_unlock(&common_lock);
	return HD_OK;
}

HD_RESULT hd_common_sysconfig(UINT32 t1, UINT32 t2, UINT32 m1, UINT32 m2)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_common_get_sysconfig(UINT32 *t1, UINT32 *t2)
{
	return HD_ERR_NOT_SUPPORT;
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
	/* as the vendor's: the pools stay for the next process */
	return HD_OK;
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
		if (hd_sys_ioctl(hd_chip_vpd_fd(), VPD_GET_USR_VA_INFO, &q, 0) < 0)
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
	if (hd_sys_ioctl(fd, USR_MS_ALLOC_BUFFER, &a, 0) < 0) {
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
	return hd_sys_ioctl(fd, USR_MS_FREE_BUFFER, &a, 0) < 0 ? -1 : 0;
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
		HDAL_ERR("block at %#lx is not 256-byte aligned", (unsigned long)pa);
		return pa;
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
	if (hd_sys_ioctl(nvtmem_fd, NVTMEM_ALLOC_TYPE, &type, 0) < 0)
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
	return hd_sys_ioctl(nvtmem_fd, NVTMEM_MEMORY_SYNC, &v, 0) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_common_mem_flush_cache(void *va, unsigned int size)
{
	return cache_sync(va, size, 0);
}

/* NA51103 additions (no public prototype in the NA51068 headers) */
HD_RESULT hd_common_mem_cache_sync(void *va, unsigned int size, unsigned int dir);
HD_RESULT hd_common_mem_cache_sync(void *va, unsigned int size, unsigned int dir)
{
	return cache_sync(va, size, dir);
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
	r = hd_sys_ioctl(fd, _IOW('h', 1, c), &c, 0);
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
	if (f->sign == MAKEFOURCC('2', '6', '5', 'D') || f->sign == MAKEFOURCC('2', '6', '4', 'D') ||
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
HD_RESULT hd_common_set_start_wait(UINT32 ms);
HD_RESULT hd_common_set_start_wait(UINT32 ms)
{
	if (ms < 1 || ms > 499)
		return HD_ERR_NOT_SUPPORT;
	return hd_bind_collect_set(0, ms);
}

HD_RESULT hd_common_get_start_wait(UINT32 *ms);
HD_RESULT hd_common_get_start_wait(UINT32 *ms)
{
	if (!ms)
		return HD_ERR_NULL_PTR;
	hd_bind_collect_get(NULL, ms);
	return HD_OK;
}

HD_RESULT hd_common_set_max_queue_pathid(UINT32 n);
HD_RESULT hd_common_set_max_queue_pathid(UINT32 n)
{
	if (n < 1 || n > 255)
		return HD_ERR_NOT_SUPPORT;
	return hd_bind_collect_set(n, 0);
}

HD_RESULT hd_common_get_max_queue_pathid(UINT32 *n);
HD_RESULT hd_common_get_max_queue_pathid(UINT32 *n)
{
	if (!n)
		return HD_ERR_NULL_PTR;
	hd_bind_collect_get(n, NULL);
	return HD_OK;
}

HD_RESULT hd_common_get_all_queue_pathid(UINT32 *nu, UINT32 *list);
HD_RESULT hd_common_get_all_queue_pathid(UINT32 *nu, UINT32 *list)
{
	if (!nu || !list || !*nu)
		return HD_ERR_FAIL;
	hd_bind_collect_list(nu, list);
	return HD_OK;
}

HD_RESULT hd_common_clear_all_blk(void);
HD_RESULT hd_common_clear_all_blk(void)
{
	int z = 0;

	hd_sys_ioctl(hd_chip_vpd_fd(), VPD_CLEAR_ALL_BLK, &z, 0);
	return HD_OK;
}

HD_RESULT hd_common_clear_pool_blk(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr);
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
	return hd_sys_ioctl(hd_chip_vpd_fd(), VPD_CLEAR_BLK_BY_POOL, &c, 0) < 0 ? HD_ERR_SYS : HD_OK;
}

HD_RESULT hd_common_get_pool_size(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr, UINT32 *size);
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
	if (hd_sys_ioctl(hd_chip_ms_fd(), USR_MS_GET_POOL_SIZE, &q, 0) == 0)
		*size = q.free_size;
	return HD_OK;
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
