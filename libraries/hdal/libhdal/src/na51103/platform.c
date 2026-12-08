// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: start-up of /dev/vpd and friends, the platform information, the
 * memory pools.
 *
 * Start-up order (as the vendor library): gmlib debug mode, the encoder
 * QP-ratio tables, the environment update (the kernel re-reads its display
 * and capture state) with the platform information read and written back,
 * the HDAL memory ranges when the pools exist, then the version check
 * (vpd must speak gmlib 1.14), then graphs a crashed process left applied
 * are released.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hdal_int.h"
#include "kapi.h"
#include "na51103.h"

struct na51103 g_nvt = { .vpd_fd = -1, .ms_fd = -1, .logvg_fd = -1, .vdodec_fd = -1 };

int hd_chip_vpd_fd(void)
{
	return g_nvt.vpd_fd;
}

int hd_chip_ms_fd(void)
{
	if (g_nvt.ms_fd < 0)
		g_nvt.ms_fd = hd_sys_open("/dev/ms", O_RDWR);
	return g_nvt.ms_fd;
}

UINT64 hd_chip_time_us(void)
{
	uint64_t us = 0;

	if (g_nvt.vpd_fd >= 0 && hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_JIFFIES_U64, &us, 0) == 0)
		return us;
	return 0;
}

/* VPD_ENV_UPDATE, then the platform information read and handed back */
int nvt_env_update(void)
{
	uint64_t dummy = 0;
	int tries;

	for (tries = 0; tries < 31; tries++) {
		if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_ENV_UPDATE, &dummy, 0) == 0 &&
		    hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_PLATFORM_INFO, &g_nvt.info, 0) == 0 &&
		    hd_chip_ioctl(g_nvt.vpd_fd, VPD_UPDATE_PLATFORM_INFO, &g_nvt.info, 0) == 0)
			return 0;
		if (errno == EINVAL) {
			HDAL_ERR("vpd is stopping (EINVAL)");
			return -1;
		}
		sleep(1);
	}
	return -1;
}

static void ddr_info_refresh(void)
{
	unsigned char buf[sizeof(kulong) * 32];
	int state = 0;
	unsigned int i;

	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_MEM_INIT_STATE, &state, 0) < 0 || state <= 0)
		return;
	memset(buf, 0, sizeof(buf));
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_HDAL_DDR_INFO, buf, sizeof(buf)) < 0)
		return;
	/* 8 entries {id, start, end, size}, in the kernel's word size */
	for (i = 0; i < 8; i++) {
		kulong *w = (kulong *)buf + i * 4;

		g_nvt.ddr[i].start = w[1];
		g_nvt.ddr[i].end = w[2];
	}
	g_nvt.ddr_valid = 1;
}

int hd_chip_ddr_of_pa(UINTPTR pa, unsigned int *ddr)
{
	unsigned int i;

	if (!g_nvt.ddr_valid)
		ddr_info_refresh();
	for (i = 0; i < 8; i++) {
		if (g_nvt.ddr[i].end && pa >= g_nvt.ddr[i].start && pa < g_nvt.ddr[i].end) {
			*ddr = i;
			return 0;
		}
	}
	return -1;
}

/* release graphs left applied by a process that died */
static void release_stale_graphs(void)
{
	int ids[VPD_MAX_GRAPH_ID + 1];
	vpd_query_graph_t q;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(ids); i++)
		ids[i] = -1;
	memset(&q, 0, sizeof(q));
	q.g_array = (kulong)(uintptr_t)ids;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_QUERY_GRAPH, &q, 0) < 0)
		return;
	for (i = 0; i < ARRAY_SIZE(ids); i++) {
		if (ids[i] >= 0) {
			HDAL_LOG("graph %d left by an earlier process: released", ids[i]);
			nvt_graph_apply_empty(ids[i]);
		}
	}
}

/*
 * secondary: a process that shares the HDAL of the one that laid it out
 * (hd_common_share_init): only what it needs to use the pools and the
 * devices. The process-wide steps are the first process's: the versions in
 * /proc/hdal, the environment update and the release of graphs left by a
 * dead process (here they are the first process's running graphs).
 */
HD_RESULT hd_chip_init(int secondary)
{
	vpd_gmlib_dbg_t dbg;
	vpd_version_t ver;
	UINT32 v;

	g_nvt.secondary = secondary;
	g_nvt.logvg_fd = secondary ? -1 : hd_sys_open("/dev/log_vg", O_RDWR);
	if (g_nvt.logvg_fd >= 0) {
		/* what /proc/hdal/version shows: the HDAL API generation and ours */
		v = 0x303001;
		hd_chip_ioctl(g_nvt.logvg_fd, LOGVG_SET_HDAL_VERSION, &v, 4);
		v = 0x030334;
		hd_chip_ioctl(g_nvt.logvg_fd, LOGVG_SET_IMPL_VERSION, &v, 4);
		hd_sys_close(g_nvt.logvg_fd);
		g_nvt.logvg_fd = -1;
	}
	g_nvt.vpd_fd = hd_sys_open("/dev/vpd", O_RDWR | O_SYNC);
	if (g_nvt.vpd_fd < 0) {
		HDAL_ERR("/dev/vpd: %s", strerror(errno));
		return HD_ERR_NG;
	}
	nvt_vpd_abi_detect();
	memset(&dbg, 0, sizeof(dbg));
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_GMLIB_DBG_MODE, &dbg, 0) < 0)
		goto fail;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_SYS_SPEC_INFO, &g_nvt.spec, 0) < 0)
		goto fail;
	if (secondary ? hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_PLATFORM_INFO, &g_nvt.info, 0) < 0 :
	    nvt_env_update() < 0)
		goto fail;
	ddr_info_refresh();
	memset(&ver, 0, sizeof(ver));
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_PLATFORM_VERSION, &ver, 0) < 0)
		goto fail;
	if (ver.version != VPD_GMLIB_VERSION) {
		HDAL_ERR("vpd speaks gmlib %u.%u, this library %u.%u", ver.version >> 8, ver.version & 0xff,
			 VPD_GMLIB_VERSION >> 8, VPD_GMLIB_VERSION & 0xff);
		goto fail;
	}
	if (!secondary)
		release_stale_graphs();
	hd_chip_ms_fd();
	return HD_OK;
fail:
	hd_sys_close(g_nvt.vpd_fd);
	g_nvt.vpd_fd = -1;
	return HD_ERR_NG;
}

void hd_chip_uninit(void)
{
	nvt_vout_close();
	hd_sys_close(g_nvt.vdodec_fd);
	g_nvt.vdodec_fd = -1;
	hd_sys_close(g_nvt.ms_fd);
	g_nvt.ms_fd = -1;
	hd_sys_close(g_nvt.vpd_fd);
	g_nvt.vpd_fd = -1;
	g_nvt.ddr_valid = 0;
}

/* a copy: in the packed AArch64 layout the entries are not aligned */
const vpd_lcd_sys_info_t *nvt_lcd(unsigned int lcd)
{
	static vpd_lcd_sys_info_t copy[6];

	lcd = lcd < 6 ? lcd : 0;
	memcpy(&copy[lcd], (const char *)&g_nvt.info + offsetof(vpd_sys_info_t, lcd_info) +
	       lcd * sizeof(vpd_lcd_sys_info_t), sizeof(copy[lcd]));
	return &copy[lcd];
}

unsigned int nvt_chip_num(void)
{
	unsigned int n = ((unsigned char *)&g_nvt.info)[KAPI_LP64 ? 0x2066 + 72 : 0x2066];

	return n ? n : 1;
}

/* ---- pools ---- */

/* HDAL pool type -> vpd pool type */
static unsigned int vpd_pool_type(unsigned int t)
{
	if (t == HD_COMMON_MEM_COMMON_POOL)
		return VPD_POOL_COMMON;
	if (t >= 2 && t <= 31)
		return t - 2;
	if (t == HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL)
		return 31;
	if (t == HD_COMMON_MEM_AU_DEC_AU_RENDER_IN_POOL)
		return 32;
	if (t == HD_COMMON_MEM_FLOW_MD_POOL)
		return 30;
	if (t == HD_COMMON_MEM_USER_BLK)
		return VPD_POOL_USER_BLK;
	if (t == 0)
		return VPD_POOL_END;
	return t;
}

/* vpd pool type -> HDAL pool type (shared pool members) */
static unsigned int hd_pool_type(unsigned int v)
{
	if (v <= 29)
		return v + 2;
	switch (v) {
	case 30: return HD_COMMON_MEM_FLOW_MD_POOL;
	case 31: return HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL;
	case 32: return HD_COMMON_MEM_AU_DEC_AU_RENDER_IN_POOL;
	case 33: return HD_COMMON_MEM_COMMON_POOL;
	case 34: return HD_COMMON_MEM_USER_BLK;
	default: return 0;
	}
}

int hd_chip_pool_name(HD_COMMON_MEM_POOL_TYPE type, unsigned int ddr, char *buf, size_t len)
{
	static const char *const disp[] = { "in", "cap_out", "enc_scl_out", "enc_out" };
	static const char *const named[] = {
		[26] = "disp_dec_in", [27] = "disp_dec_out", [28] = "disp_dec_out_ratio",
		[29] = "enc_cap_out", [30] = "enc_scl_out", [31] = "enc_out",
		[32] = "au_enc_au_grab_out", [33] = "au_dec_au_render_in",
		[36] = "flow_md", [37] = "user_blk",
	};
	unsigned int t = type;

	if (t > 0x7f)
		return -1;
	if (t == HD_COMMON_MEM_COMMON_POOL)
		snprintf(buf, len, "common_ddr%u", ddr);
	else if (t >= 2 && t <= 25)
		snprintf(buf, len, "disp%u_%s_ddr%u", (t - 2) % 6, disp[(t - 2) / 6], ddr);
	else if (t < ARRAY_SIZE(named) && named[t])
		snprintf(buf, len, "%s_ddr%u", named[t], ddr);
	else if (t == HD_COMMON_MEM_OSG_POOL)
		snprintf(buf, len, "osg_ddr%u", ddr);
	else if (t == HD_COMMON_MEM_CNN_POOL)
		snprintf(buf, len, "cnn_ddr%u", ddr);
	else
		snprintf(buf, len, "Pool_type_%u_ddr%u", t, ddr);
	return 0;
}

/* pools that only describe memory, not blocks for ms */
static int pool_add_to_ms(unsigned int t)
{
	switch (t) {
	case HD_COMMON_MEM_GLOBAL_MD_POOL:
	case HD_COMMON_MEM_TMNR_MOTION_POOL:
	case HD_COMMON_MEM_DSP_POOL:
	case HD_COMMON_MEM_DISP0_FB_POOL:
	case HD_COMMON_MEM_DISP1_FB_POOL:
	case HD_COMMON_MEM_DISP2_FB_POOL:
	case HD_COMMON_MEM_DISP3_FB_POOL:
	case HD_COMMON_MEM_DISP4_FB_POOL:
	case HD_COMMON_MEM_DISP5_FB_POOL:
		return 0;
	default:
		return 1;
	}
}

static int vdodec(void)
{
	if (g_nvt.vdodec_fd < 0)
		g_nvt.vdodec_fd = hd_sys_open("/dev/vdodec_ioctl", O_RDWR);
	return g_nvt.vdodec_fd;
}

HD_RESULT hd_chip_mem_init(const HD_COMMON_MEM_INIT_CONFIG *cfg)
{
	static vpd_mem_init_t mi;	/* 6.6 KiB / 7.3 KiB */
	struct nvtmem_hdal_base hb;
	uint64_t used[8] = { 0 };
	HD_RESULT r = HD_OK;
	unsigned int i, n = 0, k;
	int state = 0, fd;

	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_MEM_INIT_STATE, &state, 0) == 0 && state > 0)
		return HD_OK;	/* another process laid the pools */
	fd = hd_sys_open("/dev/nvtmem0", O_RDWR);
	if (fd < 0)
		return HD_ERR_SYS;
	memset(&hb, 0, sizeof(hb));
	if (hd_chip_ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &hb, 0) < 0) {
		hd_sys_close(fd);
		return HD_ERR_DRV;
	}
	hd_sys_close(fd);
	memset(&mi, 0, sizeof(mi));
	for (i = 0; i < 8; i++) {
		if (!hb.size[i])
			continue;
		mi.ddr_info[i * 4 + 0] = i;
		mi.ddr_info[i * 4 + 1] = hb.base[i];
		mi.ddr_info[i * 4 + 2] = hb.base[i] + hb.size[i];
		mi.ddr_info[i * 4 + 3] = hb.size[i];
	}
	for (i = 0; i < HD_COMMON_MEM_MAX_POOL_NUM; i++) {
		const HD_COMMON_MEM_POOL_INFO *p = &cfg->pool_info[i];
		uint64_t size = (uint64_t)p->blk_size * p->blk_cnt;
		vpd_pool_size_info_t *o;
		unsigned int ddr = p->ddr_id;

		if (!size)
			continue;
		if (ddr > 7) {
			r = HD_ERR_PARAM;
			break;
		}
		used[ddr] += size;
		if (used[ddr] > hb.size[ddr]) {
			HDAL_ERR("pools need more than the %#lx bytes of DDR%u", (unsigned long)hb.size[ddr], ddr);
			r = HD_ERR_LIMIT;
			break;
		}
		if (p->type == HD_COMMON_MEM_DEC_TILE_POOL) {
			/* not a pool: the decoder's H.265 work buffers */
			for (k = 0; k < p->blk_cnt; k++) {
				vdodec_buffer_info_t b = { 0, p->start_addr + (UINTPTR)k * p->blk_size,
							   p->blk_size, ddr };

				if (vdodec() < 0 || hd_chip_ioctl(g_nvt.vdodec_fd, VDODEC_IOCTL_SET_H265D_CABAC_BUF, &b, 0) < 0) {
					r = HD_ERR_NG;
					break;
				}
			}
			continue;
		}
		if (p->type == HD_COMMON_MEM_ENC_REF_POOL) {
			/* not a pool: the H.26x encoder's reference buffers (as many as blocks) */
			if (nvt_venc_ref_pool(p, 0) != HD_OK)
				r = HD_ERR_NG;
			continue;
		}
		if (p->type == 0 || hd_common_ext_pool_name(p->type)) {
			/*
			 * a libvendor_media extended pool: the encoder's info pool
			 * is no pool either; any other is left out (and so is type
			 * 0), as the vendor's
			 */
			const char *nm = hd_common_ext_pool_name(p->type);

			if (nm && !strncmp(nm, "HD_COMMON_MEM_ENC_INFO_POOL", 27) &&
			    nvt_venc_info_pool(p, 0) != HD_OK)
				r = HD_ERR_NG;
			continue;
		}
		if (n >= VPD_MAX_POOL_NUM) {
			r = HD_ERR_NG;
			break;
		}
		if ((p->start_addr | size) & 0xff) {
			HDAL_ERR("pool %u: start %#lx / size %#llx not 256-byte aligned", i,
				 (unsigned long)p->start_addr, (unsigned long long)size);
			r = HD_ERR_NOT_AVAIL;
			break;
		}
		o = &mi.pool_info[n++];
		o->ddr_id = ddr;
		o->type = vpd_pool_type(p->type);
		o->attr = p->type;
		o->size = (unsigned int)size;
		o->start_addr = p->start_addr;
		o->blk_size = p->blk_size;
		o->blk_cnt = p->blk_cnt;
		for (k = 0; k < 4; k++) {
			unsigned int sp = (p->shared_pool[0] >> (8 * k)) & 0xff;

			o->shared_pool[k] = sp ? vpd_pool_type(sp) : VPD_POOL_END;
		}
		o->shared_pool[4] = VPD_POOL_END;
		o->add_to_ms = pool_add_to_ms(p->type);
	}
	if (r != HD_OK)
		return r;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_SET_MEM_INIT, &mi, 0) != 0)
		return HD_ERR_NG;
	g_nvt.ddr_valid = 0;
	return HD_OK;
}

/*
 * hd_common_mem_uninit: NA51103's vendor library leaves the pools for the
 * next process; NA51068's takes them down (VPD_SET_MEM_UNINIT), unless the
 * process shares another's HDAL
 */
HD_RESULT hd_chip_mem_uninit(void)
{
#if HDAL_MEM_UNINIT_CLEARS
	if (g_nvt.vpd_fd < 0 || g_nvt.secondary)
		return HD_OK;
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_SET_MEM_UNINIT, NULL, 0) < 0)
		return HD_ERR_NG;
	g_nvt.ddr_valid = 0;
#endif
	return HD_OK;
}

/*
 * Are the pools laid out (by any process)? The vendor vpd dereferences
 * NULL when VPD_GET_POOL_INFO comes before any VPD_SET_MEM_INIT.
 */
static int pools_laid(void)
{
	int state = 0;

	return hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_MEM_INIT_STATE, &state, 0) == 0 && state > 0;
}

HD_RESULT hd_chip_pool_info(HD_COMMON_MEM_POOL_INFO *p)
{
	vpd_pool_size_info_t q;

	if (!pools_laid())
		return HD_ERR_NG;
	memset(&q, 0, sizeof(q));
	q.ddr_id = p->ddr_id;
	q.type = vpd_pool_type(p->type);
	/* no such pool: the vendor vpd refuses, open_vpd answers size 0 */
	if (hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_POOL_INFO, &q, 0) != 0 || !q.size)
		return HD_ERR_NG;
	p->blk_size = q.blk_size;
	p->blk_cnt = q.blk_cnt;
	p->start_addr = q.start_addr;
	p->shared_pool[0] = hd_pool_type(q.shared_pool[0]);
	return HD_OK;
}

/* does the kernel have a pool of this vpd type (graph pools must exist) */
int nvt_pool_exists(unsigned int vpd_type, unsigned int ddr)
{
	vpd_pool_size_info_t q;

	if (!pools_laid())
		return 0;
	memset(&q, 0, sizeof(q));
	q.ddr_id = ddr;
	q.type = vpd_type;
	return hd_chip_ioctl(g_nvt.vpd_fd, VPD_GET_POOL_INFO, &q, 0) == 0 && q.size;
}
