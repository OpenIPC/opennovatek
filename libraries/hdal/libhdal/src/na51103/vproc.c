// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: what a videoproc output sets in the scaler flow itself
 * (/dev/kflow_vpe), not through a graph: pattern images and a vpe's
 * pattern selection, the scaling work buffer, the UV swap, the engine's
 * limits. The vpe of an output is its em fd (0x40 << 24 | chip << 20 |
 * minor), the minor the output's vpe slot (graph.c), the same fd its
 * graph entity and its user triggers have.
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "hdal_int.h"
#include "kapi.h"
#include "na51103.h"

static int vpe_fd = -1;

int nvt_vpe_dev(void)
{
	if (vpe_fd < 0)
		vpe_fd = hd_sys_open("/dev/kflow_vpe", O_RDWR);
	return vpe_fd;
}

int nvt_vpe_entity(unsigned int dev, unsigned int out)
{
	int minor = hd_chip_vpe_minor(dev, out);

	return minor < 0 ? 0 : (int)(0x40000000u | (dev >> 9) << 20 | (unsigned int)minor);
}

/*
 * Pattern image k (0..4): one of the flow's five, shared by every vpe (no
 * fd). Set: the picture at phy_addr[0], dim and pxlfmt of the frame (its
 * size computed from them, as the vendor's); the result is not told, as
 * the vendor's. Get: index k back (the kernel's, 0-based, as the
 * vendor's), the picture's format, size and address.
 */
HD_RESULT hd_chip_vpe_pattern_img(int set, unsigned int k, HD_VIDEOPROC_PATTERN_IMG *p)
{
	vpe_pat_img_t m;

	if (nvt_vpe_dev() < 0)
		return set ? HD_OK : HD_ERR_NG;
	memset(&m, 0, sizeof(m));
	m.index = k;
	if (set) {
		m.type = nvt_buf_type(p->image.pxlfmt);
		m.ddr_id = p->image.ddr_id;
		m.buf_addr = (uint32_t)p->image.phy_addr[0];
		m.buf_size = hd_frame_size(p->image.dim.w, p->image.dim.h, p->image.pxlfmt);
		m.width = (uint16_t)p->image.dim.w;
		m.height = (uint16_t)p->image.dim.h;
		if (hd_sys_ioctl(vpe_fd, VPE_IOC_SET_PATTERN_IMAGE, &m, sizeof(m)) < 0)
			HDAL_ERR("pattern image %u: %s", k, strerror(errno));
		return HD_OK;
	}
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_PATTERN_IMAGE, &m, sizeof(m)) < 0)
		return HD_ERR_NG;
	p->index = m.index;
	p->image.pxlfmt = m.type ? nvt_pxlfmt(m.type) : 0;
	p->image.dim.w = m.width;
	p->image.dim.h = m.height;
	p->image.phy_addr[0] = m.buf_addr;
	return HD_OK;
}

/* the engine's smallest output for these formats (0: none known); < 0 if the flow cannot tell */
static int vpe_min_out(HD_VIDEO_PXLFMT in, HD_VIDEO_PXLFMT out, int rotated, UINT32 *w, UINT32 *h)
{
	vpe_hw_info_t hw;

	memset(&hw, 0, sizeof(hw));
	hw.feature = rotated ? 1 : 0;
	hw.src_fmt = nvt_buf_type(in);
	hw.dst_fmt = nvt_buf_type(out);
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_HW_SPEC_INFO, &hw, sizeof(hw)) < 0)
		return -1;
	*w = hw.dst_min_w;
	*h = hw.dst_min_h;
	return 0;
}

/*
 * The output's pattern selection, at once (it stays with the vpe until
 * changed: starts and stops leave it): s NULL turns it off; else pattern
 * k = s->index - 1 drawn into the part of the output window o->rect that
 * s->rect gives in percent, the rest of the window in palette colour
 * s->bg_color_sel, the image's crop if enabled (else crop = the whole
 * image, img_w x img_h). As the vendor's: the selected part must not be
 * smaller than the engine's smallest output (HD_ERR_NG), a part that runs
 * past 100 % is refused (HD_ERR_NG), a flow that cannot tell its limits
 * or refuses is HD_ERR_DRV.
 */
HD_RESULT hd_chip_vpe_pattern_sel_set(unsigned int dev, unsigned int out, const HD_VIDEOPROC_PATTERN_SELECT *s,
				      UINT32 img_w, UINT32 img_h, HD_VIDEO_PXLFMT in_fmt, const HD_VIDEOPROC_OUT *o)
{
	vpe_pat_sel_t m;
	UINT32 min_w = 0, min_h = 0;
	int fd = nvt_vpe_entity(dev, out);
	int rot = o && (o->dir == HD_VIDEO_DIR_ROTATE_90 || o->dir == HD_VIDEO_DIR_ROTATE_270);

	if (nvt_vpe_dev() < 0)
		return HD_ERR_DRV;
	/* as the vendor's: without both formats, the limits of NVX3 to NVX3, not rotated */
	if (!in_fmt || !o || !o->pxlfmt) {
		if (vpe_min_out(HD_VIDEO_PXLFMT_YUV420_NVX3, HD_VIDEO_PXLFMT_YUV420_NVX3, 0, &min_w, &min_h) < 0)
			return HD_ERR_DRV;
	} else if (vpe_min_out(in_fmt, o->pxlfmt, rot, &min_w, &min_h) < 0) {
		return HD_ERR_DRV;
	}
	memset(&m, 0, sizeof(m));
	m.fd = fd;
	if (!s) {
		m.index = VPE_PATTERN_SEL_OFF;
		m.w = m.h = 100;
	} else {
		UINT32 w = o ? o->rect.w : 0, h = o ? o->rect.h : 0;

		if (w * s->rect.w / 100 < min_w || h * s->rect.h / 100 < min_h || !w || !h) {
			HDAL_ERR("videoproc %u out %u: pattern part %ux%u %% of %ux%u below the engine's %ux%u",
				 dev, out, s->rect.w, s->rect.h, w, h, min_w, min_h);
			return HD_ERR_NG;
		}
		if ((s->rect.x && s->rect.x + s->rect.w > 100) || (s->rect.y && s->rect.y + s->rect.h > 100))
			return HD_ERR_NG;
		m.index = s->index - 1;
		m.x = (uint8_t)s->rect.x;
		m.y = (uint8_t)s->rect.y;
		m.w = (uint8_t)s->rect.w;
		m.h = (uint8_t)s->rect.h;
		m.bg_color_sel = (uint16_t)s->bg_color_sel;
		if (s->img_crop_enable == HD_VIDEOPROC_PATTERN_CROP_ENABLE) {
			m.crop_en = HD_VIDEOPROC_PATTERN_CROP_ENABLE;
			m.crop_x = (uint16_t)s->img_crop.x;
			m.crop_y = (uint16_t)s->img_crop.y;
			m.crop_w = (uint16_t)s->img_crop.w;
			m.crop_h = (uint16_t)s->img_crop.h;
		} else {
			m.crop_w = (uint16_t)img_w;
			m.crop_h = (uint16_t)img_h;
		}
	}
	return hd_sys_ioctl(vpe_fd, VPE_IOC_SET_PATTERN_SEL, &m, sizeof(m)) < 0 ? HD_ERR_DRV : HD_OK;
}

/* the selection the vpe has: index 0 when off, else the pattern's index + 1 */
HD_RESULT hd_chip_vpe_pattern_sel_get(unsigned int dev, unsigned int out, HD_VIDEOPROC_PATTERN_SELECT *s)
{
	vpe_pat_sel_t m;

	if (nvt_vpe_dev() < 0)
		return HD_ERR_DRV;
	memset(&m, 0, sizeof(m));
	m.fd = nvt_vpe_entity(dev, out);
	m.index = s->index - 1;
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_PATTERN_SEL, &m, sizeof(m)) < 0)
		return HD_ERR_DRV;
	s->index = m.index == VPE_PATTERN_SEL_OFF ? 0 : m.index + 1;
	s->rect.x = m.x;
	s->rect.y = m.y;
	s->rect.w = m.w;
	s->rect.h = m.h;
	s->bg_color_sel = (HD_VIDEOPROC_PALETTE)m.bg_color_sel;
	s->img_crop_enable = m.crop_en;
	s->img_crop.x = m.crop_x;
	s->img_crop.y = m.crop_y;
	s->img_crop.w = m.crop_w;
	s->img_crop.h = m.crop_h;
	return HD_OK;
}

/*
 * The scaling work buffer of an output's vpe (out ~0u: of every vpe of the
 * device's chip, the vendor's ctrl-path set: each minor, HD_ERR_NG if any
 * refused). Get fills ddr_id, address and size.
 */
HD_RESULT hd_chip_vpe_sca_buf(int set, unsigned int dev, unsigned int out, HD_VIDEOPROC_SCA_BUF_INFO *b)
{
	vpe_sca_buf_t m;
	unsigned int i;
	HD_RESULT r = HD_OK;

	if (nvt_vpe_dev() < 0)
		return HD_ERR_NG;
	memset(&m, 0, sizeof(m));
	if (!set) {
		m.fd = nvt_vpe_entity(dev, out);
		if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_SCA_WK_BUF, &m, sizeof(m)) < 0)
			return HD_ERR_NG;
		b->ddr_id = m.ddr_id;
		b->pbuf_addr = m.pbuf_addr;
		b->pbuf_size = m.pbuf_size;
		return HD_OK;
	}
	m.ddr_id = b->ddr_id;
	m.pbuf_addr = (uint32_t)b->pbuf_addr;
	m.pbuf_size = b->pbuf_size;
	if (out != ~0u) {
		m.fd = nvt_vpe_entity(dev, out);
		return hd_sys_ioctl(vpe_fd, VPE_IOC_SET_SCA_WK_BUF, &m, sizeof(m)) < 0 ? HD_ERR_NG : HD_OK;
	}
	for (i = 0; i < 255; i++) {
		m.fd = (int32_t)(0x40000000u | (dev >> 9) << 20 | i);
		if (hd_sys_ioctl(vpe_fd, VPE_IOC_SET_SCA_WK_BUF, &m, sizeof(m)) < 0)
			r = HD_ERR_NG;
	}
	return r;
}

/* the vpe's UV swap off (the vendor's close of a path) */
HD_RESULT hd_chip_vpe_uv_swap_off(unsigned int dev, unsigned int out)
{
	vpe_uv_swap_t m = { nvt_vpe_entity(dev, out), 0 };

	if (nvt_vpe_dev() < 0 || !m.fd)
		return HD_ERR_NOT_AVAIL;
	return hd_sys_ioctl(vpe_fd, VPE_IOC_SET_SCA_UV_SWAP, &m, sizeof(m)) < 0 ? HD_ERR_NG : HD_OK;
}
