// SPDX-License-Identifier: GPL-2.0
/*
 * Link lists and the H.264 picture register image of open_h26xdec,
 * written from the description in docs/h26xdec.md. Hardware independent:
 * also built on the host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h26xd_hw.h"

void h26xd_ll_init(struct h26xd_ll *ll, u32 *buf, u32 pa, u32 max_words, u8 job)
{
	ll->buf = buf;
	ll->pa = pa;
	ll->n = 0;
	ll->max = max_words;
	ll->job = job;
	ll->overflow = 0;
}

static void ll_cmd(struct h26xd_ll *ll, u32 w0, u32 w1)
{
	if (ll->n + 2 > ll->max) {
		ll->overflow = 1;
		return;
	}
	ll->buf[ll->n++] = w0;
	ll->buf[ll->n++] = w1;
}

static u32 ll_head(struct h26xd_ll *ll, u32 op, u32 reg)
{
	return (op << 28) | ((u32)ll->job << 20) | (reg & 0x7ffff);
}

void h26xd_ll_write(struct h26xd_ll *ll, u32 reg, u32 val)
{
	ll_cmd(ll, ll_head(ll, H26XD_LL_OP_WRITE, reg), val);
}

void h26xd_ll_poll_clear(struct h26xd_ll *ll, u32 reg, u32 mask)
{
	u32 hi = mask > 0xffff;

	if (hi)
		mask >>= 16;
	/* [31:16] the bits looked at, [15:0] the value wanted; bit 29: upper half */
	ll_cmd(ll, ll_head(ll, H26XD_LL_OP_POLL, reg) | (hi << 29), mask << 16);
}

void h26xd_ll_link_next(struct h26xd_ll *ll)
{
	ll_cmd(ll, ll_head(ll, H26XD_LL_OP_LINK, 0), ll->pa + 4 * (ll->n + 2));
}

void h26xd_ll_special(struct h26xd_ll *ll, u32 op, u32 reg, u8 slot)
{
	ll_cmd(ll, ll_head(ll, op, reg), slot & 7);
}

void h26xd_ll_end(struct h26xd_ll *ll)
{
	ll_cmd(ll, ll_head(ll, H26XD_LL_OP_LINK, 0), H26XD_LL_END);
}

u32 h264d_seq_cfg(const struct h264_sps *sps)
{
	return (sps->chroma_format_idc & 3) |
	       (u32)(sps->poc_type & 3) << 2 |
	       (u32)(sps->log2_max_frame_num & 0xf) << 4 |
	       (u32)(sps->log2_max_poc_lsb & 0xf) << 8 |
	       (u32)sps->delta_pic_order_always_zero << 12 |
	       (u32)sps->frame_mbs_only << 13 |
	       (u32)sps->mb_adaptive_frame_field << 14 |
	       (u32)sps->direct_8x8_inference << 15;
}

u32 h264d_pic_cfg_i(const struct h264_pps *pps)
{
	return pps->entropy_coding_mode |
	       (u32)pps->weighted_pred << 1 |
	       (u32)(pps->weighted_bipred_idc & 3) << 2 |
	       (u32)pps->bottom_field_pic_order_in_frame_present << 4 |
	       (u32)pps->deblocking_filter_control_present << 5 |
	       (u32)pps->constrained_intra_pred << 6 |
	       (u32)pps->redundant_pic_cnt_present << 7 |
	       (u32)(pps->num_ref_idx_l0_default & 0x1f) << 8 |
	       (u32)(pps->num_ref_idx_l1_default & 0x1f) << 13 |
	       (u32)pps->transform_8x8_mode << 18;
}

u32 h264d_pic_cfg_ii(const struct h264_pps *pps)
{
	/* the vendor writes the signed values as bytes; same register bits */
	return ((u8)pps->pic_init_qp) |
	       (u32)(u8)pps->chroma_qp_index_offset << 8 |
	       (u32)(u8)pps->second_chroma_qp_index_offset << 16;
}

u64 h264d_col_size(const struct h264_sps *sps)
{
	return ((u64)sps->pic_width_in_mbs + 1) * ((u64)sps->pic_height_in_map_units + 1) *
	       (sps->frame_mbs_only ? 1 : 2) * H264D_COL_MB_BYTES;
}

u32 h264d_col_addr(const struct h264_sps *sps, int write_out, u32 pa, u32 size)
{
	if (!write_out || !pa || h264d_col_size(sps) > size)
		return 0;
	return pa;
}

u32 h264d_pic_size(const struct h264_sps *sps)
{
	return (sps->pic_width_in_mbs & 0x7f) << 4 | (sps->pic_height_in_map_units & 0x7f) << 20;
}

u32 h264d_build_bsdma2(u32 desc[1 + 2 * H264D_BSDMA_MAX], u32 pa, u32 len, u32 pa2, u32 len2)
{
	u32 n = 0, piece;

	for (piece = 0; piece < 2; piece++) {
		u32 base = piece ? pa2 : pa, l_all = piece ? len2 : len, off = 0;

		while (off < l_all) {
			u32 l = l_all - off < H264D_BSDMA_CHUNK ? l_all - off : H264D_BSDMA_CHUNK;

			if (n == H264D_BSDMA_MAX)
				return 0;
			desc[1 + 2 * n] = base + off;
			desc[2 + 2 * n] = l;
			n++;
			off += l;
		}
	}
	desc[0] = n;
	return n ? len + len2 : 0;
}

u32 h264d_build_bsdma(u32 desc[1 + 2 * H264D_BSDMA_MAX], u32 pa, u32 len)
{
	return h264d_build_bsdma2(desc, pa, len, 0, 0);
}

/* the picture's bottom field is the later one in display order */
static u32 top_first(const struct h264d_ref *r)
{
	return r->top_poc < r->bottom_poc;
}

void h264d_build_rpic_dpb(u32 tbl[H264D_RPIC_ENTRIES * 5], const struct h264d_ref *refs, int n)
{
	int i;

	memset(tbl, 0, H264D_RPIC_DPB_SIZE);
	for (i = 0; i < H264D_RPIC_ENTRIES; i++) {
		const struct h264d_ref *r;

		if (!n)
			break;
		r = &refs[i < n ? i : n - 1];
		/*
		 * the vendor's layout (H264DecModifyDPBFrmBuf, setup_rpic_register):
		 * word 0 the picture's number and, in bit 16, whether its top field
		 * comes first, word 1 the POCs, top in bits 15:0 and bottom in 31:16;
		 * bit 31 of the addresses marks a field picture (none here)
		 */
		tbl[5 * i + 0] = r->frame_num | top_first(r) << 16;
		tbl[5 * i + 1] = ((u32)r->top_poc & 0xffff) | (u32)r->bottom_poc << 16;
		tbl[5 * i + 2] = r->y >> 3;
		tbl[5 * i + 3] = r->uv >> 3;
		tbl[5 * i + 4] = r->col >> 3;
	}
}

u32 h264d_build_rpic_list(u32 blk[H264D_RPIC_LIST_SIZE / 4], const struct h264d_ref *refs,
			  const int *l0, const int *l1, const int *lp, int n)
{
	const int *l[3] = { l0, l1, lp };
	u8 *b = (u8 *)blk;
	int i, k;

	memset(blk, 0, H264D_RPIC_LIST_SIZE);
	if (n <= 0)
		return 0;
	for (k = 0; k < 3; k++) {
		for (i = 0; i < n && i < 32; i++) {
			const struct h264d_ref *r = &refs[l[k][i]];

			b[32 * k + i] = (u8)(l[k][i] | top_first(r) << 5 | (r->long_term ? 0x40 : 0));
		}
		/*
		 * a bit per entry: its picture exists. The vendor sets the
		 * entries past the last reference too; with a bit clear the
		 * hardware conceals whatever refers to that entry
		 */
		blk[24 + k] = 0xffffffff;
	}
	return (blk[0] & 0xf) | (blk[8] & 0xf) << 4 | (blk[16] & 0xf) << 8 | (blk[16] & 0xf00) << 4;
}

void h26xd_sub_sce(u32 plain_stride, u32 *bg_w, u32 *stride)
{
	*bg_w = (plain_stride + 31) & ~31u;
	*stride = (*bg_w * 3 / 4 + 15) & ~15u;
}

int h26xd_sub_cfg(u32 ctrl, u32 plain_stride, u32 height, int sce, u32 pa, u32 size,
		  struct h26xd_sub *s)
{
	u32 bg_w = plain_stride, stride = plain_stride;

	if (sce)
		h26xd_sub_sce(plain_stride, &bg_w, &stride);
	if ((u64)stride * height * 3 / 2 > size)
		return 0;
	s->ctrl = ctrl | (sce ? H26XD_CHIP_SUB_SCE : 0);
	s->y = pa;
	s->uv = pa + stride * height;
	s->stride = stride;
	s->bg_w = bg_w;
	s->bg_h = height;
	return 1;
}

#if !H26XD_CHIP_OWN_LL
int h264d_sub_layout(u32 ratio, int compress, u32 mbs_w, u32 mbs_h,
		     u32 *code, u32 *stride, u32 *height)
{
	u32 w, h;

	switch (ratio) {
	case 2:
		*code = 1;
		w = mbs_w << 3;
		h = mbs_h << 3;
		break;
	case 4:
		*code = 0;
		w = mbs_w << 2;
		h = mbs_h << 2;
		break;
	case 32:
		*code = 2;
		w = mbs_w * 80 >> 3;
		h = mbs_h * 80 >> 3;
		break;
	case 64:
		*code = 3;
		w = mbs_w * 48 >> 2;
		h = mbs_h * 48 >> 2;
		break;
	default:
		return 0;
	}
	if (compress)
		*stride = (((w + 31) & ~31u) * 3 / 4 + 15) & ~15u;
	else
		*stride = (w + 15) & ~15u;
	*height = h;
	return 1;
}

void h264d_build_ll(struct h26xd_ll *ll, const struct h264d_pic_cfg *c)
{
	h26xd_ll_link_next(ll);
	h26xd_ll_write(ll, H26XD_CORE_CTRL, 0);
	h26xd_ll_write(ll, H26XD_AUX_MODE, 2);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_write(ll, H264D_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_CTRL, 1);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 2);
	h26xd_ll_write(ll, H264D_BIN_CFG, 0x15f);
	h26xd_ll_write(ll, H264D_MISC_URI, 0x14000);
	h26xd_ll_write(ll, H264D_DB_URI, 0);
	h26xd_ll_write(ll, H264D_2ND_SRAM, 3);
	h26xd_ll_write(ll, H264D_SRAM_PW_CFG, 0);
	h26xd_ll_write(ll, H264D_INT_EN, c->hw_timeout ? 0x17 : 0x07);
	h26xd_ll_write(ll, H264D_WD_LOAD, c->hw_timeout);
	h26xd_ll_write(ll, H264D_INT_FLG, 0xff);
	h26xd_ll_write(ll, H264D_RPIC_DPB_ADDR, c->rpic_dpb_pa);
	h26xd_ll_write(ll, H264D_BIN_LIST, c->bin_list);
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
	h26xd_ll_write(ll, H264D_MVY_RANGE, 0x800);
	h26xd_ll_write(ll, H264D_CONCEAL_OPT, H264D_CONCEAL_ALL);
	h26xd_ll_write(ll, H264D_EOS_ERR_MODE, 3 | (c->col ? 0 : H264D_EOS_NO_COL_WO));
	h26xd_ll_write(ll, H264D_SUB_CTRL, c->sub_ctrl);
	h26xd_ll_write(ll, H264D_SUB_Y, c->sub_y);
	h26xd_ll_write(ll, H264D_SUB_UV, c->sub_uv);
	/* the Y and the UV line offsets, as the vendor writes them (0x01e001e0 for 480) */
	h26xd_ll_write(ll, H264D_SUB_STRIDE, (c->sub_stride & 0xffff) | c->sub_stride << 16);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_BIN_CTRL, 1);
	h26xd_ll_write(ll, H264D_CTRL, 1);
	h26xd_ll_poll_clear(ll, H264D_CTRL, 1);
	h26xd_ll_write(ll, H264D_BIN_CTRL, 2);
	h26xd_ll_write(ll, H264D_CTRL, 2);
	h26xd_ll_end(ll);
}
#endif
