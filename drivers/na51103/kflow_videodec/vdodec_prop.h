/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_videodec: the hardware-independent part (vdodec_prop.c, also
 * built on the host by tests/kflow_videodec_test.c): codec detection,
 * job properties to kdrv parameters, kdrv results to output properties,
 * the hardware spec and the user-info checks.
 */
#ifndef _KFLOW_VIDEODEC_VDODEC_PROP_H_
#define _KFLOW_VIDEODEC_VDODEC_PROP_H_

#include <kflow_common/em.h>
#include <kdrv_videodec/kdrv_videodec.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>

/* engine argument of kdrv_videodec_jpeg_open(): handle = ... | 0x3300 << 8 | ... */
#define KDRV_VDODEC_ENGINE_JPEG	0x3300
#include <kflow_videodec/kflow_videodec.h>
#include <kflow_videodec/vdodec_chip.h>

#define VDODEC_CODEC_JPEG	KDRV_VDODEC_CODEC_JPEG
#define VDODEC_CODEC_H264	KDRV_VDODEC_CODEC_H264
#define VDODEC_CODEC_H265	KDRV_VDODEC_CODEC_H265
#define VDODEC_CODEC_NUM	3

#define VDODEC_CHN_PER_CHIP	64
#define VDODEC_IDX(chip, chn)	((chip) * VDODEC_CHN_PER_CHIP + (chn))
#define VDODEC_DEFAULT_MAX_REF	3
#define VDODEC_SRC_TYPE_DEC	0x90	/* SRC_FMT low byte: 0x90 + 1 + codec */

/* property ids this entity reads or writes besides em.h's */
#define VDODEC_ID_SUB_YUV_RATIO	0x500
#define VDODEC_ID_YUV_WIDTH_THRD 0x501
#define VDODEC_ID_MAX_REF_NUM	0x511
#define VDODEC_ID_SUB_BG_DIM	0x513
#define VDODEC_ID_SUB_PACK	0x516
#define VDODEC_ID_USER_FLAG	0x40c

/* error codes of the parsers, for messages and tests */
#define VDODEC_ERR_NO_PROP	-1	/* no property list */
#define VDODEC_ERR_MISSING	-2	/* a required property is missing */
#define VDODEC_ERR_ALIGN	-3	/* DST_BG_DIM not aligned */
#define VDODEC_ERR_SUB_RATIO	-4	/* unsupported SUB_YUV ratio */
#define VDODEC_ERR_CODEC	-5
#define VDODEC_ERR_SIZE		-6	/* zero picture size */
#define VDODEC_ERR_SPLIT_BS	-7	/* bitstream longer than in bufs 0 and 1 */
#define VDODEC_ERR_OUT_SIZE	-8	/* frame + MB info past the end of out buf 0 */

/* engine argument of the kdrv open for a codec, or 0 */
unsigned int vdodec_codec_engine(int codec);
/* codec of a job from its ID_SRC_FMT input property, or -1 */
int vdodec_job_codec(const struct video_entity_job_t *job);
/* KDRV buffer type to vpd buffer type */
unsigned int vdodec_vpd_buf_type(unsigned int kdrv_type);
const char *vdodec_codec_name(int codec);

/*
 * Input properties and buffers of an H.26x job to the kdrv parameters
 * (all of *prm except frame_id, codec_type and fd); *user_flag gets
 * property 0x40c if present. Returns 0 or VDODEC_ERR_*; *missing gets
 * the bit mask of required properties seen (1 bs length, 2 width
 * threshold, 4 bg dim).
 */
int vdodec_h26x_parse(KDRV_VDODEC_H26X_PARAM *prm, const struct video_entity_job_t *job,
		      int codec, unsigned int *user_flag, unsigned int *seen);
int vdodec_jpeg_parse(VDODEC_JPEG_PARAM *prm, const struct video_entity_job_t *job,
		      unsigned int *user_flag);

/* sub copy ratio as numerator | denominator << 16 (property 0x517), or -1 */
int vdodec_sub_ratio_fraction(unsigned int ratio, unsigned int *value);

/*
 * The output properties of a finished job into props (pch bytes kept).
 * Returns the number written before the end marker, or < 0 if the list
 * is too short or the result is not usable (VDODEC_ERR_SUB_RATIO,
 * VDODEC_ERR_SIZE for a zero sub_bg_dim with a ratio set).
 */
int vdodec_h26x_out_props(struct video_properties_t *props, const KDRV_VDODEC_H26X_CB_DATA *r);
int vdodec_jpeg_out_props(struct video_properties_t *props, const VDODEC_JPEG_RESULT *r);

void vdodec_fill_hw_spec(KFLOW_VIDEODEC_HW_SPEC_INFO *spec);

/* VDODEC_IOCTL_GET_USER_INFO fd checks: 0, or the reason as VDODEC_ERR_* */
int vdodec_user_info_check(unsigned int fd);

#endif
