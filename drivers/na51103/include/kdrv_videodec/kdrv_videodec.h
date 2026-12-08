/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.264 / H.265 decoder driver interface (vendor h26xdec.ko, open_h26xdec.ko
 * here), called by kflow_videodec (open_kflow_videodec.ko).
 *
 * Names follow the NA51068 HDAL SDK's GPL header kdrv_videodec.h. The
 * parameter block is the Xiongmai NA51103 build's, as the vendor
 * kflow_videodec.ko fills it (h26xdec_parse_in_property_to_job_item): it
 * has no hdal_black_screen word and one buffer more than the SDK's.
 * Since both ends are open modules now the layout is ours to keep, but it
 * is kept as the vendor's so the two can be checked against the binaries:
 * addresses are longs, as in the vendor AArch64 build (h26xdec.ko
 * 0x00100902, kflow_videodec.ko 0x01002200: the buffer block is 32 bytes
 * there, the parameter block 0xc0, the CABAC block 40); offsets in the
 * comments are the AArch32 ones. Plain C types: the header also builds on
 * the host.
 */
#ifndef _KDRV_VIDEODEC_KDRV_VIDEODEC_H_
#define _KDRV_VIDEODEC_KDRV_VIDEODEC_H_

/* codec_type (VG_CODEC_TYPE of kflow_common/h26x_param.h) */
#define KDRV_VDODEC_CODEC_JPEG	0
#define KDRV_VDODEC_CODEC_H264	1
#define KDRV_VDODEC_CODEC_H265	2

typedef struct {			/* 16 bytes (AArch64: 32) */
	int ddr_id;
	unsigned long addr_pa;
	unsigned long addr_va;		/* kernel virtual */
	int size;
} KDRV_VDODEC_BUFFER_INFO;

typedef struct {
	unsigned int w;
	unsigned int h;
} KDRV_VDODEC_USIZE;

/* sub (reduced) output ratio, property 0x500 SUB_YUV */
typedef enum {
	VDODEC_SUB_RATIO_DISABLE = 0,
	VDODEC_SUB_RATIO_2x = 2,	/* w 1/2, h 1/2 */
	VDODEC_SUB_RATIO_4x = 4,	/* w 1/4, h 1/4 */
	VDODEC_SUB_RATIO_2x_4x = 8,	/* w 1/2, h 1/4 */
	VDODEC_SUB_RATIO_4x_2x = 16,	/* w 1/4, h 1/2 */
} KDRV_VDODEC_H26X_SUB_RATIO;

typedef enum {
	H26XD_SET_INIT,			/* param: KDRV_VDODEC_H26X_INIT (or NULL) */
	H26XD_SET_CB_FUNC,		/* param: KDRV_VDODEC_H26X_CB_OPS * */
	H265D_SET_CABAC_BUF,		/* param: KDRV_VDODEC_H265_CABAC_BUF */
	H265D_RELEASE_CABAC_BUF,
	H26XD_GET_CHIP_INFO = 4,	/* get */
	H265D_GET_CABAC_BUF_SIZE = 5,	/* get: param unsigned int * */
	H26XD_SET_FLUSH = 0x100,	/* ours (open_h26xdec): process context; returns once the
					 * pictures triggered and the channels closed before it
					 * are done (their callbacks run) */
} KDRV_VDODEC_H26X_PARAM_ID;

/* engine argument of kdrv_videodec_h26x_open(); handle = chip << 24 | engine << 8 | slot */
#define KDRV_VDODEC_ENGINE_H264	0x3100
#define KDRV_VDODEC_ENGINE_H265	0x3200

typedef struct {
	KDRV_VDODEC_BUFFER_INFO cabac_buffer;	/* [w] H.265 hardware work buffer */
	unsigned int chip_id;
	unsigned int ddr_no;
} KDRV_VDODEC_H265_CABAC_BUF;

typedef struct {			/* 0x70 bytes (AArch64: 0xc0) */
	unsigned int frame_id;		/* 0x00 */
	unsigned int codec_type;	/* 0x04 KDRV_VDODEC_CODEC_* */
	unsigned int bs_size;		/* 0x08 property 0x700 */
	unsigned int hdal_max_ref_num;	/* 0x0c property 0x511, default 3 */
	unsigned int fd;		/* 0x10 the em fd */
	unsigned int hdal_rec_bg_dim;	/* 0x14 property 0x103: w << 16 | h, 64-aligned */
	KDRV_VDODEC_BUFFER_INFO in_bs_buffer;		/* 0x18 */
	KDRV_VDODEC_BUFFER_INFO out_frame_buffer;	/* 0x28 Y then UV */
	/*
	 * 0x38: the rest of a bitstream that wrapped its ring buffer (the AHB
	 * flow's in buf 1): bs_size - in_bs_buffer.size bytes; size 0 if none.
	 * The vendor NBD build leaves this word block unused.
	 */
	KDRV_VDODEC_BUFFER_INFO in_bs_buffer2;
	KDRV_VDODEC_BUFFER_INFO mbinfo_buffer;		/* 0x48 right after the picture */
	KDRV_VDODEC_BUFFER_INFO sub_out_frame_buffer;	/* 0x58 */
	unsigned int yuv_width_thrd;	/* 0x68 property 0x501 */
	unsigned char sub_yuv_ratio;	/* 0x6c KDRV_VDODEC_H26X_SUB_RATIO */
	unsigned char reserved_6d;
	unsigned char sub_out_pack;	/* 0x6e 1 when byte 1 of property 0x516 is 0 or 1 */
	unsigned char reserved_6f;
} KDRV_VDODEC_H26X_PARAM;

typedef struct {			/* 0x34 bytes, at +0x70 (+0xc0) of KDRV_VDODEC_H26X_DATA */
	KDRV_VDODEC_USIZE out_dim;	/* picture size */
	KDRV_VDODEC_USIZE out_bg_dim;	/* buffer size */
	KDRV_VDODEC_USIZE sub_bg_dim;	/* sub copy's buffer size */
	unsigned int dst_fmt;		/* 0x18 KDRV buffer types, one per byte ([7:0] main, [15:8] sub) */
	unsigned int frame_rate;	/* 0x1c */
	unsigned int frame_id;		/* 0x20 the param's frame_id (the em job id) */
	unsigned int fd;		/* 0x24 */
	int poc;			/* 0x28 */
	int yuv_range;			/* 0x2c */
	unsigned char sub_yuv_ratio;	/* 0x30 */
	unsigned char frame_interlace;	/* 0x31 */
	signed char status;		/* 0x32 0: picture decoded and output, else failed */
} KDRV_VDODEC_H26X_CB_DATA;

typedef struct {
	KDRV_VDODEC_H26X_PARAM param;
	KDRV_VDODEC_H26X_CB_DATA result;
	unsigned int job_idx;		/* the driver's own */
} KDRV_VDODEC_H26X_DATA;

/* H26XD_GET_CHIP_INFO fills three bytes: chips, engines, channels per chip. */

/*
 * Set once for all handles with kdrv_videodec_h26x_set(0, H26XD_SET_CB_FUNC,
 * &ops) (vendor kflow_videodec's h26xdec_kdrv_cb_ops).
 *
 * callback: once per triggered frame, with &data->result of the
 *   KDRV_VDODEC_H26X_DATA queued with H26XD_SET_INIT; result.frame_id names
 *   the job. Called from process context.
 * reserve_buf: the decoder keeps the frame just decoded (out_frame_buffer
 *   at addr_pa) as a reference after its callback; kflow holds the em
 *   output buffer of job frame_id until free_buf is called for it.
 * free_buf: the reference is no longer needed. The kflow side matches
 *   (addr_pa, frame_id); the middle argument is the decoder's own.
 */
typedef struct {
	int (*callback)(KDRV_VDODEC_H26X_CB_DATA *result);
	int (*reserve_buf)(unsigned int addr_pa, unsigned int priv, unsigned int frame_id);
	int (*free_buf)(unsigned int addr_pa, unsigned int priv, unsigned int frame_id);
} KDRV_VDODEC_H26X_CB_OPS;

int kdrv_videodec_h26x_open(unsigned int chip, unsigned int engine);
int kdrv_videodec_h26x_close(unsigned int handle);
int kdrv_videodec_h26x_trigger(unsigned int handle, void *p_param);
int kdrv_videodec_h26x_set(unsigned int handle, KDRV_VDODEC_H26X_PARAM_ID id, void *param);
int kdrv_videodec_h26x_get(unsigned int handle, KDRV_VDODEC_H26X_PARAM_ID id, void *param);

#endif
