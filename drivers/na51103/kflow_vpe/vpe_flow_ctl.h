/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_vpe: the /dev/kflow_vpe commands on the settings, without
 * the copying to and from user space. Host-buildable (tests/kflow_vpe_test.c);
 * the caller serialises (the module holds its settings lock).
 */
#ifndef _VPE_FLOW_CTL_H_
#define _VPE_FLOW_CTL_H_

#include "vpe_flow_logic.h"

#define VPE_IOC_NR(cmd)		(((cmd) >> 0) & 0xff)
#define VPE_IOC_TYPE(cmd)	(((cmd) >> 8) & 0xff)
#define VPE_IOC_IS_GET(cmd)	((((cmd) >> 30) & 3) == 3)	/* _IOWR */
#define VPE_IOC_IS_SET(cmd)	((((cmd) >> 30) & 3) == 1)	/* _IOW */

/* bytes the vendor's handler copies for command number nr (0: none) */
static inline unsigned int vpe_ioc_size(unsigned int nr)
{
	switch (nr) {
	case 100: case 111: case 113: case 121: case 130: case 132:
	case 181: case 182:
		return 8;
	case 112: return sizeof(fd_mrnr_param_t);
	case 122: return sizeof(fd_tmnr_param_t);
	case 123: return sizeof(fd_tmnr_map_idx_t);
	case 126: return sizeof(fd_tmnr_buf_info_t);
	case 131: return sizeof(fd_sharpen_param_t);
	case 140: return sizeof(sca_info_set_t);
	case 180: return sizeof(fd_sca_buf_info_t);
	case 200: return sizeof(palette_config_t);
	case 201: return sizeof(mask_win_t);
	case 202: return sizeof(mask_param_t);
	case 204: return sizeof(mask_mosaic_block_t);
	case 207: return sizeof(pat_img_info_t);
	case 208: return sizeof(pat_img_sel_info_t);
	case 217: return sizeof(init_info_t);
	case 219: return sizeof(vpe_hw_info_t);
	case 220: case 221: case 222: case 225:
		return 4;
	default:
		return 0;
	}
}

/*
 * A buffer the engine is given by physical address: its DMA address
 * registers are 32 bits wide, so it has to end below 4 GiB (the AArch64
 * build's addresses are 8 bytes; nothing is truncated).
 */
static inline bool vpe_pa_ok(unsigned long long pa, unsigned long long size)
{
	return pa + size <= 0x100000000ull;
}

struct vpe_flow_ctx {
	struct vpe_fd_state *fd;	/* chips * engines * minors */
	unsigned int chips, engines, minors;
	struct vpe_flow_global g;
	const struct vpe_drv_src_align_info *stab;
	int sn;
	const struct vpe_drv_dst_align_info *dtab;
	int dn;
};

static inline struct vpe_fd_state *vpe_ctx_fd(struct vpe_flow_ctx *x, int fd)
{
	int i = vpe_fd_index((unsigned int)fd, x->chips, x->engines, x->minors);

	return (i < 0 || !x->fd) ? NULL : &x->fd[i];
}

/*
 * Runs one command on arg (a kernel copy of vpe_ioc_size(nr) bytes; a get
 * fills it in). Returns 0, or a negative errno. INIT/UNINIT are the
 * module's (-ENOTTY here).
 */
static inline int vpe_flow_ctl(struct vpe_flow_ctx *x, unsigned int cmd, void *arg)
{
	unsigned int nr = VPE_IOC_NR(cmd);
	bool get = VPE_IOC_IS_GET(cmd), set = VPE_IOC_IS_SET(cmd);
	struct vpe_fd_state *s = NULL;
	int fd;

	if (VPE_IOC_TYPE(cmd) != VPE_IOC_MAGIC || (!get && !set))
		return -EINVAL;
	if (nr == 219) {
		if (!get)
			return -EINVAL;
		vpe_hw_info((vpe_hw_info_t *)arg, x->stab, x->sn, x->dtab, x->dn);
		return 0;
	}
	if (nr == 217 || nr == 218)
		return -ENOTTY;
	if (!vpe_ioc_size(nr))
		return -EINVAL;		/* TMNR_STA_*, MD, bitmap: no handler */

	/* global settings */
	switch (nr) {
	case 140:
		if (get)
			memcpy((char *)arg + 4, (char *)&x->g.sca + 4, sizeof(sca_info_set_t) - 4);
		else
			memcpy((char *)&x->g.sca + 4, (char *)arg + 4, sizeof(sca_info_set_t) - 4);
		return 0;
	case 200: {
		palette_config_t *p = arg;

		if (p->idx >= VPE_DRV_PALETTE_MAX)
			return -EINVAL;
		if (get)
			*p = x->g.palette[p->idx];
		else
			x->g.palette[p->idx] = *p;
		return 0;
	}
	case 207: {
		pat_img_info_t *p = arg;

		if (p->index >= MAX_VPE_PATTERN_COUNT)
			return -EINVAL;
		if (get) {
			unsigned int i = p->index;

			*p = x->g.pat_img[i];
			p->index = i;
		} else {
			if (!vpe_pa_ok(p->buf_addr, p->buf_size))
				return -EINVAL;
			x->g.pat_img[p->index] = *p;
		}
		return 0;
	}
	default:
		break;
	}

	/* per-fd settings: the fd is the first word */
	fd = *(int *)arg;
	s = vpe_ctx_fd(x, fd);
	if (!s)
		return -EINVAL;
	if (set)
		s->used = 1;

	switch (nr) {
	case 100: {
		fd_pipe_mode_t *p = arg;

		if (get) {
			p->mode = (int8_t)s->pipe_mode;
		} else {
			if (p->mode < 0 || p->mode > 5)
				return -EINVAL;
			s->pipe_mode = (unsigned char)p->mode;
		}
		return 0;
	}
	case 111: case 121: case 130: case 132: {
		fd_en_info_t *p = arg;
		unsigned char *v = nr == 111 ? &s->mrnr_en : nr == 121 ? &s->tmnr_en :
				   nr == 130 ? &s->shp_en : &s->shp_tune_out;

		if (get)
			p->enable = *v;
		else
			*v = !!p->enable;
		return 0;
	}
	case 112: {
		fd_mrnr_param_t *p = arg;

		if (get)
			p->param = s->mrnr;
		else
			s->mrnr = p->param;
		return 0;
	}
	case 113: {
		fd_mrnr_edge_map_t *p = arg;

		if (get)
			memcpy(p->edge_map, s->mrnr_edge_map, 4);
		else
			memcpy(s->mrnr_edge_map, p->edge_map, 4);
		return 0;
	}
	case 122: {
		fd_tmnr_param_t *p = arg;

		if (get)
			p->param = s->tmnr;
		else
			s->tmnr = p->param;
		return 0;
	}
	case 123: {
		fd_tmnr_map_idx_t *p = arg;

		if (get) {
			p->map_en = s->tmnr_map.map_en;
			p->map_idx = s->tmnr_map.map_idx;
		} else {
			if (p->map_idx < 0 || p->map_idx > 2)
				return -EINVAL;
			s->tmnr_map = *p;
		}
		return 0;
	}
	case 126: {
		fd_tmnr_buf_info_t *p = arg;

		if (get) {
			*p = s->tmnr_buf;
			p->fd = fd;
		} else {
			if (!vpe_pa_ok(p->pbuf_addr, p->pbuf_size))
				return -EINVAL;
			s->tmnr_buf = *p;
			if (!p->pbuf_size)
				memset(&s->tmnr_buf, 0, sizeof(s->tmnr_buf));
		}
		return 0;
	}
	case 131: {
		fd_sharpen_param_t *p = arg;

		if (get) {
			p->param = s->shp;
		} else {
			if (p->param.edge_weight_src_sel > 1 || p->param.blend_inv_gamma > 128)
				return -EINVAL;
			s->shp = p->param;
		}
		return 0;
	}
	case 180: {
		fd_sca_buf_info_t *p = arg;

		if (get) {
			*p = s->wk_buf;
			p->fd = fd;
		} else {
			if (!vpe_pa_ok(p->pbuf_addr, p->pbuf_size))
				return -EINVAL;
			s->wk_buf = *p;
		}
		return 0;
	}
	case 181: {
		fd_sca_yuv_range_t *p = arg;

		if (get) {
			p->yuv_range = (sca_range_t)s->yuv_range;
		} else {
			if ((int)p->yuv_range < 0 || p->yuv_range >= VPE_RANGE_MAXTYPE)
				return -EINVAL;
			s->yuv_range = p->yuv_range;
		}
		return 0;
	}
	case 182: {
		fd_sca_uv_swap_t *p = arg;

		if (get)
			p->uv_swap = s->uv_swap;
		else
			s->uv_swap = !!p->uv_swap;
		return 0;
	}
	case 201: {
		mask_win_t *p = arg;

		if (p->mask_idx < 0 || p->mask_idx >= VPE_MASK_NUM)
			return -EINVAL;
		if (get) {
			*p = s->mask_win[p->mask_idx];
			p->fd = fd;
		} else {
			struct vpe_drv_mask_line l[4];

			if ((int)p->mask_area < 0 || p->mask_area >= VPE_MASK_MAXTYPE)
				return -EINVAL;
			s->mask_win[p->mask_idx] = *p;
			/* as the vendor: a window that is not a convex quadrilateral is disabled */
			if (p->enable && vpe_mask_lines(p, 256, l))
				s->mask_win[p->mask_idx].enable = 0;
		}
		return 0;
	}
	case 202: {
		mask_param_t *p = arg;

		if (p->mask_idx < 0 || p->mask_idx >= VPE_MASK_NUM)
			return -EINVAL;
		if (get) {
			*p = s->mask_param[p->mask_idx];
			p->fd = fd;
		} else {
			if (p->alpha < 0 || p->alpha > 256 || p->pal_sel < 0 ||
			    p->pal_sel >= VPE_DRV_PALETTE_MAX)
				return -EINVAL;
			s->mask_param[p->mask_idx] = *p;
		}
		return 0;
	}
	case 204: {
		mask_mosaic_block_t *p = arg;

		if (get) {
			*p = s->mosaic;
			p->fd = fd;
		} else {
			s->mosaic = *p;
		}
		return 0;
	}
	case 208: {
		pat_img_sel_info_t *p = arg;

		if (get) {
			*p = s->pat_sel;
			p->fd = fd;
		} else {
			if (p->index != VPE_PATTERN_SEL_DISABLE && p->index >= MAX_VPE_PATTERN_COUNT)
				return -EINVAL;
			s->pat_sel = *p;
		}
		return 0;
	}
	case 220:		/* MRNR_REL_FD */
		if (!set)
			return -EINVAL;
		s->mrnr_en = 0;
		memset(&s->mrnr, 0, sizeof(s->mrnr));
		memset(s->mrnr_edge_map, 0, sizeof(s->mrnr_edge_map));
		return 0;
	case 221:		/* TMNR_REL_FD */
		if (!set)
			return -EINVAL;
		s->tmnr_en = 0;
		memset(&s->tmnr, 0, sizeof(s->tmnr));
		memset(&s->tmnr_map, 0, sizeof(s->tmnr_map));
		memset(&s->tmnr_buf, 0, sizeof(s->tmnr_buf));
		return 0;
	case 222:		/* SHARPEN_REL_FD */
		if (!set)
			return -EINVAL;
		s->shp_en = 0;
		s->shp_tune_out = 0;
		s->shp = vpe_shp_default;
		return 0;
	case 225: {		/* MASK_REL_FD */
		int i;

		if (!set)
			return -EINVAL;
		for (i = 0; i < VPE_MASK_NUM; i++) {
			memset(&s->mask_win[i], 0, sizeof(s->mask_win[i]));
			memset(&s->mask_param[i], 0, sizeof(s->mask_param[i]));
			s->mask_win[i].mask_idx = i;
			s->mask_param[i].mask_idx = i;
		}
		memset(&s->mosaic, 0, sizeof(s->mosaic));
		return 0;
	}
	default:
		return -EINVAL;
	}
}

#endif /* _VPE_FLOW_CTL_H_ */
