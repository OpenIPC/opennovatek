/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 H.26x decoder hardware interface of open_h26xdec: register
 * offsets, the link-list command format and the per-picture H.264 register
 * image. See docs/h26xdec.md for the description these follow (the NA51068
 * SDK's GPL H264Dec_Reg.h / H264Dec_LLD.h for the register fields, the
 * vendor NA51103 h26xdec.ko for the offsets and sequences). Hardware
 * independent (builds lists in memory); built on the host by
 * tests/h26xdec_test.c.
 */
#ifndef _H26XDEC_H26XD_HW_H_
#define _H26XDEC_H26XD_HW_H_

#include "h264_ps.h"
#include <kdrv_videodec/h26xd_chip.h>

/* the 40 KiB window at 0xf0600000 */
#define H26XD_REG_SIZE		0xa000
#define H26XD_CORE_CTRL		0x0000	/* engine mode */
#define H26XD_CORE_INT_STS	0x0034
#define H26XD_CORE_INT_MASK	0x003c
#define H26XD_CORE_BUSY		0x0058
/* H.264 core (H264DEC_BIN_REG of the SDK, at 0x1000) */
#define H264D_CTRL		0x1000	/* bit 0 reset (self-clearing), bit 1 start, bit 16 done */
#define H264D_PIC_SIZE		0x1004
#define H264D_LINE_OFFSET	0x1008
#define H264D_SEQ_CFG		0x100c
#define H264D_PIC_CFG_I		0x1010
#define H264D_PIC_CFG_II	0x1014
#define H264D_SCALING_ADDR	0x1018
#define H264D_TOP_POC		0x101c
#define H264D_BOTTOM_POC	0x1020
#define H264D_RPIC_DPB_ADDR	0x1024
#define H264D_RPIC_LIST_ADDR	0x1028
#define H264D_BSDMA_ADDR	0x102c
#define H264D_DEC_MAX_LEN	0x1030
#define H264D_INT_EN		0x1038
#define H264D_INT_FLG		0x103c	/* bit 0 done, 1 bsdma end, 2 error, 3 warning, 4 timeout */
#define H264D_REC_Y		0x1040
#define H264D_REC_UV		0x1044
#define H264D_REC_COL		0x1048
#define H264D_MISC_URI		0x104c
#define H264D_DB_URI		0x1050
#define H264D_2ND_SRAM		0x1054
#define H264D_BSDMA_VALID	0x1068
#define H264D_CHECKSUM		0x1080
#define H264D_VERSION		0x1084
#define H264D_ERR_STATUS	0x1098
#define H264D_CONCEALED_MB	0x10c4
#define H264D_MVY_RANGE		0x10c8
#define H264D_CONCEAL_OPT	0x10d0
#define H264D_EOS_ERR_MODE	0x10d8
#define H264D_WD_LOAD		0x1100
#define H264D_SRAM_PW_CFG	0x1104
/* the auxiliary block at 0x1800 */
#define H26XD_AUX_MODE		0x1800	/* 2: H.264 job, 0: H.265 */
#define H264D_BIN_CFG		0x1808
#define H264D_BIN_LIST		0x180c
#define H264D_BIN_CTRL		0x1814	/* bit 0 reset, bit 1 start */
#define H26XD_JOB_INT_ACK	0x1848
#define H26XD_JOB_INT_STS	0x184c
#define H264D_SUB_CTRL		0x1894
#define H264D_SUB_Y		0x1898
#define H264D_SUB_UV		0x189c
#define H264D_SUB_STRIDE	0x18a0
/* H.265 stages */
#define H265D_AD_CTRL		0x2000
#define H265D_BIN_CTRL		0x2800
/* the link-list wrapper */
#define H26XD_LL_CTRL		0x3000	/* 1 reset, 2 fire */
#define H26XD_LL_ADDR		0x3004
#define H26XD_LL_STS		0x3008	/* bit 31: reset done */
#define H26XD_LL_LAST_CMD	0x3018	/* job id in [27:20] */
#define H26XD_LL_LAST_VAL	0x301c	/* 0xfffffff0 once a job's end ran */
#define H26XD_LL_CFG		0x302c	/* [15:8] set before a list */

#define H264D_INT_DONE		0x01
#define H264D_INT_BSDMA_END	0x02
#define H264D_INT_ERROR		0x04
#define H264D_INT_WARNING	0x08
#define H264D_INT_TIMEOUT	0x10
#define H264D_CONCEAL_ALL	0xffff0005	/* H264_ERROR_RESILIENCE_OPT */

/* ---- link lists ---- */

#define H26XD_LL_OP_WRITE	0x0
#define H26XD_LL_OP_POLL	0x8
#define H26XD_LL_OP_LINK	0xc
#define H26XD_LL_OP_SPECIAL_WRITE 0x2	/* write the value saved in a slot */
#define H26XD_LL_OP_SPECIAL_READ  0x6	/* save the register into a slot (0..7) */
#define H26XD_LL_END		0xfffffff0u

struct h26xd_ll {
	u32 *buf;		/* CPU view */
	u32 pa;			/* bus address of buf[0] */
	u32 n;			/* words used */
	u32 max;		/* words */
	u8 job;			/* job id, [27:20] of every command */
	int overflow;
};

void h26xd_ll_init(struct h26xd_ll *ll, u32 *buf, u32 pa, u32 max_words, u8 job);
void h26xd_ll_write(struct h26xd_ll *ll, u32 reg, u32 val);
/* wait until (reg & mask) == 0 (the reset bits) */
void h26xd_ll_poll_clear(struct h26xd_ll *ll, u32 reg, u32 mask);
/* job header: link to the command right after it */
void h26xd_ll_link_next(struct h26xd_ll *ll);
void h26xd_ll_end(struct h26xd_ll *ll);
/* special read / write: the value word is the wrapper slot */
void h26xd_ll_special(struct h26xd_ll *ll, u32 op, u32 reg, u8 slot);

/* ---- H.264 picture ---- */

#define H264D_QMAT_SIZE		224
#define H264D_RPIC_ENTRIES	16
#define H264D_RPIC_DPB_SIZE	(H264D_RPIC_ENTRIES * 20)
#define H264D_RPIC_LIST_SIZE	0x6c
#define H264D_BSDMA_CHUNK	0x40000
#define H264D_BSDMA_MAX		64
#define H264D_BSDMA_SIZE	(4 + 8 * H264D_BSDMA_MAX)

struct h264d_ref {
	s32 top_poc, bottom_poc;
	u32 y, uv, col;
	u8 long_term;
	u16 frame_num;		/* entry word 0 (16 bits): frame_num, LongTermFrameIdx if long-term */
};

struct h264d_pic_cfg {
	u32 pic_size, seq_cfg, pic_cfg_i, pic_cfg_ii;
	s32 top_poc, bottom_poc;
	u32 line_offset;
	u32 qmat_pa, rpic_dpb_pa, rpic_list_pa, bsdma_pa;
	u32 dec_max_len;
	u32 y, uv, col;		/* col 0: no co-located write-out */
	u32 bin_list;		/* 0x180c */
	u32 hw_timeout;		/* 0: none */
	/* reduced copy ("extra write") */
	u32 sub_ctrl, sub_y, sub_uv, sub_stride;
};

/*
 * Co-located (MB info) write-out: 80 bytes a macroblock at REC_COL, for
 * every picture, read back for the B pictures' direct modes. The vendor's
 * default (disable_mv_wo 1) has none: REC_COL and the reference table's
 * col 0, EOS_ERR_MODE bit 3 set.
 */
#define H264D_COL_MB_BYTES	80
#define H264D_EOS_NO_COL_WO	0x8
/*
 * The REC_COL address of a picture of sps's size: pa when write-out is on
 * and the size there holds the picture's MB info, else 0 (none written).
 */
u64 h264d_col_size(const struct h264_sps *sps);	/* bytes of a picture's MB info */
u32 h264d_col_addr(const struct h264_sps *sps, int write_out, u32 pa, u32 size);

u32 h264d_seq_cfg(const struct h264_sps *sps);
u32 h264d_pic_cfg_i(const struct h264_pps *pps);
u32 h264d_pic_cfg_ii(const struct h264_pps *pps);
u32 h264d_pic_size(const struct h264_sps *sps);

/* {count, {addr, len}[count]} over the whole access unit; returns its length or 0 */
u32 h264d_build_bsdma(u32 desc[1 + 2 * H264D_BSDMA_MAX], u32 pa, u32 len);
/* the same over a bitstream in two pieces (a wrapped ring buffer); len2 may be 0 */
u32 h264d_build_bsdma2(u32 desc[1 + 2 * H264D_BSDMA_MAX], u32 pa, u32 len, u32 pa2, u32 len2);
/* the reference frame table: n entries, padded to 16 with the last */
void h264d_build_rpic_dpb(u32 tbl[H264D_RPIC_ENTRIES * 5], const struct h264d_ref *refs, int n);
/*
 * The list block: the picture's initial lists (h264_dpb_init_lists), n
 * indices each of refs[]: B slices' 0 and 1, P slices' 0. The hardware
 * reads the slice headers, takes the list of the slice's type and applies
 * its modifications itself. Returns the 0x180c word.
 */
u32 h264d_build_rpic_list(u32 blk[H264D_RPIC_LIST_SIZE / 4], const struct h264d_ref *refs,
			  const int *l0, const int *l1, const int *lp, int n);
/*
 * A compressed (SCE) reduced copy as the vendor lays it out from the plain
 * copy's 16-aligned line: its width 32-aligned (sub_bg_dim.w, what
 * kflow_vpe takes for the source width) and lines of 3/4 of that,
 * 16-aligned (the line offset; UV after lines * that)
 */
void h26xd_sub_sce(u32 plain_stride, u32 *bg_w, u32 *stride);
/* the reduced copy's register values and the size the decoder reports */
struct h26xd_sub {
	u32 ctrl;		/* H.264 0x1894 / H.265 0x1d0 */
	u32 y, uv, stride;	/* stride: both halves of 0x18a0 / 0x1dc */
	u32 bg_w, bg_h;		/* sub_bg_dim */
};
/*
 * The copy of a plain layout (plain_stride x height, control word ctrl) at
 * pa, compressed when sce (ctrl | H26XD_CHIP_SUB_SCE, h26xd_sub_sce()'s
 * line offset); 0 when it does not fit size bytes
 */
int h26xd_sub_cfg(u32 ctrl, u32 plain_stride, u32 height, int sce, u32 pa, u32 size,
		  struct h26xd_sub *s);
/* sub-copy parameters for a ratio (2, 4, 32, 64); 0 when unsupported */
int h264d_sub_layout(u32 ratio, int compress, u32 mbs_w, u32 mbs_h,
		     u32 *code, u32 *stride, u32 *height);

/* one picture's list, as the vendor's LLD_H264DEC_TriggerBin orders it */
void h264d_build_ll(struct h26xd_ll *ll, const struct h264d_pic_cfg *c);

#endif
