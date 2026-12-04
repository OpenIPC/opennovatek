// SPDX-License-Identifier: GPL-2.0
/*
 * NA51068's H.264 picture list and reduced copy for open_h26xdec (the
 * rest of h26xd_hw.c is shared with NA51103). Written from the description
 * in docs/h26xdec.md, which records what the vendor h26xdec.ko 0x00102b00
 * (LLD_H264DEC_TriggerBin) programs. Hardware independent: also built on
 * the host (tests/h26xdec68_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "../../na51103/h26xdec/h26xd_hw.h"

/*
 * ratio: the kflow SUB_YUV value (KDRV_VDODEC_H26X_SUB_RATIO): 2 a half
 * each way, 4 a quarter, 8 half the width and a quarter of the height,
 * 16 a quarter of the width and half the height. code: 0x1894's bits 1
 * (quarter height) and 2 (quarter width). The copy's lines are 16-byte
 * aligned and its UV follows its Y at a 16-line aligned height, as the
 * vendor places it. NA51068 has no compressed copy.
 */
int h264d_sub_layout(u32 ratio, int compress, u32 mbs_w, u32 mbs_h,
		     u32 *code, u32 *stride, u32 *height)
{
	u32 hs, vs;

	switch (ratio) {
	case 2:
		hs = 1;
		vs = 1;
		break;
	case 4:
		hs = 2;
		vs = 2;
		break;
	case 8:
		hs = 1;
		vs = 2;
		break;
	case 16:
		hs = 2;
		vs = 1;
		break;
	default:
		return 0;
	}
	if (compress)
		return 0;
	*code = (vs == 2 ? 2 : 0) | (hs == 2 ? 4 : 0);
	*stride = (((mbs_w << 4) >> hs) + 15) & ~15u;
	*height = (((mbs_h << 4) >> vs) + 15) & ~15u;
	return 1;
}

static void h264d_reset_ll(struct h26xd_ll *ll)
{
	h26xd_ll_write(ll, H264D_BIN_CTRL, 0);
	h26xd_ll_write(ll, H264D_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_CTRL, 1);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 2);
}

void h264d_build_ll(struct h26xd_ll *ll, const struct h264d_pic_cfg *c)
{
	h26xd_ll_link_next(ll);
	h26xd_ll_write(ll, H26XD_AUX_MODE, 2);
	h26xd_ll_write(ll, H26XD_CORE_CTRL, 0);
	h26xd_ll_write(ll, H264D_INT_FLG, 0x1f);
	h264d_reset_ll(ll);
	h26xd_ll_write(ll, H264D_MISC_URI, 0);
	h26xd_ll_write(ll, H264D_DB_URI, 0x8000);
	h26xd_ll_write(ll, H264D_2ND_SRAM, 3);
	/* the vendor's watchdog value; its interrupt stays off (0x1038 bit 4) */
	h26xd_ll_write(ll, H264D_WD_LOAD, 0x7fffffff);
	h26xd_ll_write(ll, H264D_INT_EN, 0x07);
	h26xd_ll_write(ll, H264D_RPIC_DPB_ADDR, c->rpic_dpb_pa);
	h26xd_ll_write(ll, H264D_BIN_LIST, c->bin_list);
	h26xd_ll_write(ll, H264D_SUB_CTRL, c->sub_ctrl);
	h26xd_ll_write(ll, H264D_SUB_Y, c->sub_y);
	h26xd_ll_write(ll, H264D_SUB_UV, c->sub_uv);
	h26xd_ll_write(ll, H264D_SUB_STRIDE, c->sub_stride);
	h26xd_ll_write(ll, H264D_PIC_SIZE, c->pic_size);
	h26xd_ll_write(ll, H264D_SEQ_CFG, c->seq_cfg);
	h26xd_ll_write(ll, H264D_PIC_CFG_I, c->pic_cfg_i);
	h26xd_ll_write(ll, H264D_PIC_CFG_II, c->pic_cfg_ii);
	h26xd_ll_write(ll, H264D_TOP_POC, (u32)c->top_poc);
	h26xd_ll_write(ll, H264D_BOTTOM_POC, (u32)c->bottom_poc);
	h26xd_ll_write(ll, H264D_LINE_OFFSET, c->line_offset);
	h26xd_ll_write(ll, H264D_SCALING_ADDR, c->qmat_pa);
	h26xd_ll_write(ll, H264D_RPIC_LIST_ADDR, c->rpic_list_pa);
	h26xd_ll_write(ll, H264D_BSDMA_ADDR, c->bsdma_pa);
	h26xd_ll_write(ll, H264D_DEC_MAX_LEN, c->dec_max_len);
	h26xd_ll_write(ll, H264D_REC_Y, c->y);
	h26xd_ll_write(ll, H264D_REC_UV, c->uv);
	h26xd_ll_write(ll, H264D_REC_COL, c->col);
	h26xd_ll_write(ll, H264D_BSDMA_VALID, 1);
	h26xd_ll_write(ll, H264D_MVY_RANGE, 0x2000);
	h26xd_ll_write(ll, H264D_CONCEAL_OPT, H264D_CONCEAL_ALL);
	/* 0xf without co-located write-out (the vendor's disable_mv_wo) */
	h26xd_ll_write(ll, H264D_EOS_ERR_MODE, 7 | (c->col ? 0 : H264D_EOS_NO_COL_WO));
	h264d_reset_ll(ll);
	h26xd_ll_write(ll, H264D_CTRL, 2);
	h26xd_ll_end(ll);
}
