/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_vpd, the part without kernel services: walking and checking a graph
 * description, the vendor's em fd slot table, entity data to em parameter
 * words, entity features to gs modes, pool parameters, notifications, the
 * time helpers and the user-trigger structure conversions. Built into the
 * module and, through tests/vpd_test.c, on the host.
 */
#ifndef VPD_LIB_H
#define VPD_LIB_H

#include <kflow_common/vpd.h>
#include <kflow_common/em.h>
#include <kflow_common/gs.h>

/* ---- graph description ---- */

/* the size of the entity data that follows a vpd_entity_t, by entity type; -1 unknown */
int vpd_entity_data_size(unsigned int type);
const char *vpd_entity_type_name(unsigned int type);

/*
 * Checks a graph description of len bytes (header included): every entity
 * and line inside, magics right, entity data inside, entity types known,
 * links pointing at entities, at most max_entities entities. Returns the
 * number of entities, or a negative error (-EINVAL style: -1 bad header,
 * -2 entity, -3 line, -4 link, -5 too many).
 */
int vpd_graph_check(const void *graph, unsigned int len, int max_entities);

/* the next entity after prev (NULL: the first), NULL at the end; graph must be checked */
vpd_entity_t *vpd_graph_next_entity(void *graph, vpd_entity_t *prev);
/* the entity's data (after the vpd_entity_t) */
void *vpd_entity_data(vpd_entity_t *e);

struct vpd_line {
	unsigned int line_idx;
	unsigned int link_nr;
	vpd_entity_t *in[VPD_MAX_LINE_ENTITY_NUM];
	vpd_entity_t *out[VPD_MAX_LINE_ENTITY_NUM];
	unsigned int next_offs;		/* walking state, 0 at the end */
};

/* fills *line with the next line (start with line->next_offs = 0 and first = 1); 0 at the end */
int vpd_graph_next_line(void *graph, struct vpd_line *line, int first);

/* ---- em fds ---- */

/* em entity type of an entity sn (sn[31:24]); 0 if em has no such type */
unsigned int vpd_em_type(unsigned int type);

/*
 * The vendor's fixed slot of an em channel (type, chip, engine, minor), in
 * one table of VPD_FD_SLOTS: each type has its own range and limits (capture
 * 4 chips x 32 engines x 8 minors, vpe 2 engines x 256, encoders 128 minors,
 * datain 384, dataout 512, ...). -1 when out of range or an unknown type.
 */
#define VPD_FD_SLOTS	8800
int vpd_fd_slot(unsigned int em_type, int chip, int engine, int minor);

/* ---- entity data to em parameters ---- */

/* the buffer type if em accepts it, else 0 */
unsigned int vpd_buf_type(unsigned int fmt);
unsigned int vpd_pack(unsigned int hi, unsigned int lo);	/* hi << 16 | (lo & 0xffff) */
unsigned int vpd_flip_rotate(unsigned int flip, unsigned int rotate);
unsigned int vpd_didn(unsigned int di, unsigned int dn, unsigned int shrp, unsigned int false_color);

/*
 * The em_set_param() data of an entity, as the vendor builds it: words of
 * the em type's struct video_data_*_t, unset ones VPLIB_NULL_VALUE. words
 * must hold VPD_EM_DATA_WORDS (em copies its own size from it). Also
 * returns the pch and vch vpd registers for the fd (util_set_*_by_fd).
 * Returns the number of words written, or -1 (bad type or values; *err
 * says which: 1 bad buffer format, 2 bad pch, 3 bad display).
 */
#define VPD_EM_DATA_WORDS	256
struct vpd_em_data {
	unsigned int w[VPD_EM_DATA_WORDS];
	int pch;
	int vch;
	int err;
};
int vpd_build_em_data(vpd_entity_t *e, struct vpd_em_data *d);

/* ---- entity features to gs ---- */

struct vpd_gs_mode {
	int mode;
	int value1;
};

/*
 * The gs entity modes an entity's feature flags ask for, in the vendor's
 * order; returns the count (at most 16).
 */
int vpd_feature_modes(int feature, struct vpd_gs_mode *modes);
/*
 * VPD_FLAG_REFERENCE_CLOCK: the fps of the entity's clock, as the vendor's
 * vplib_get_reference_clock_fps_by_fd (a display's or a dataout's
 * src_frame_rate; 0 for other types: gs then ticks at 100)
 */
int vpd_reference_clock_fps(vpd_entity_t *e);
/* whether vpd applies an entity's features on a link from (as_out = 0) or to (1) it */
int vpd_feature_on_link(unsigned int type, int as_out);
/* gs group priority of an entity with VPD_FLAG_GROUP */
int vpd_group_priority(vpd_entity_t *e);

/* ---- pools ---- */

const char *vpd_pool_name(unsigned int type);
const char *vpd_user_pool_name(unsigned int type);
int vpd_pool_is_variable(unsigned int type);
/* option and flag of a pool member for gs_create_hybrid_buffer_pool */
void vpd_pool_option(unsigned int type, int quiet, int *option, int *flag);
/* members of a mem-init entry (the pool and its shared pools), 0 if unused, -1 if bad */
int vpd_pool_members(const vpd_pool_size_info_t *p, unsigned int *types);

/* ---- notifications ---- */

/* the INFO_TYPE_* for an em notify_type, 0 if vpd does not pass it on */
int vpd_notify_info_type(int em_notify);
/* the VPD_*_ENTITY_TYPE of an em fd's type (for general_notify) */
unsigned int vpd_entity_type_of_em(unsigned int em_type);

/* ---- time (vplib exports) ---- */

typedef struct {
	unsigned int tv_sec;
	unsigned int tv_usec;
} vplibTimeval_t;

unsigned long long vplib_timeval_to_jiffies(vplibTimeval_t *timeval);
int vplib_get_din_timestamp(vplibTimeval_t *last_timeval, vplibTimeval_t *cur_timeval,
			    int lcdFrameTime);

/* ---- user triggers ---- */

/* the usr_trigger_capture() arguments for a capture trigger */
void vpd_usr_capture_args(const usr_proc_trigger_capture_t *t, usr_param_cap_src_t *src,
			  usr_param_cap_dst_t *dst, usr_param_cap_t *cap);
/* one usr_param_vpe_t of a vpe trigger (buffers and callbacks left to the caller) */
void vpd_usr_vpe_param(const usr_proc_trigger_vpe_t *t, usr_param_vpe_t *p);

/* the decoder's frame info as usr_trigger_video_decode() wants it (codec as em's src_fmt) */
void vpd_usr_decode_info(const usr_proc_trigger_decode_t *t, usr_video_frame_info_t *i);
/* encode parameters; pointers point into t */
void vpd_usr_h26x_param(usr_proc_trigger_adv_encode_t *t, usr_video_adv_h26xenc_param_t *p);
void vpd_usr_jpeg_param(const usr_proc_trigger_adv_encode_t *t, usr_video_jpeg_encode_param_t *p);

/* result queue item types (vendor numbering) */
#define VPD_CB_CAP		0
#define VPD_CB_VPE		1
#define VPD_CB_DEC		2
#define VPD_CB_ENC		3
#define VPD_CB_OSG		4
#define VPD_CB_LCD		5
#define VPD_CB_AU_GRAB		6
#define VPD_CB_AU_RENDER	7
#define VPD_CB_TYPES		8

/* bytes of usr_proc's cb_info of each type kept in a queue item */
int vpd_cb_info_size(int type);
/*
 * Fills a USR_PROC_RECV_DATA_* result (queue_handle/wait_ms untouched)
 * from a usr_*_cb_info of the given type; returns the result size or -1.
 */
int vpd_usr_recv_fill(int type, const void *cb_info, unsigned long user_data, void *out);

/* ---- dataout bitstreams ---- */

/* what a dataout job's input properties say about its bitstream */
struct vpd_dout_info {
	unsigned int bs_len;		/* stream_sz, or the channel's au_buf_len */
	unsigned int bs_offset;		/* stream_offset (mv data first), or au_buf_offset * pch */
	unsigned int au_bs_offset;	/* au_bs_offset/len: a second audio bitstream */
	unsigned int au_bs_len;
	unsigned long long timestamp;	/* timestamp_h/l */
	int has_timestamp;
	int slice_type;			/* -1 unset */
	int identifier;			/* audio channel, -1 unset */
	unsigned int checksum;
	unsigned int ref_frame;
	unsigned int codec;		/* 1 h264, 2 h265, 0 unknown */
	unsigned int md_offset;
	unsigned int slice_offset[4];
	unsigned int sps_to_svc[5];
	unsigned int mb[5];
	unsigned int cu[8];
	unsigned int psnr_qp_evbr[5];
	unsigned int motion_ratio;
	/* watched for changes (new_bs flags) */
	unsigned int frame_rate, fps_ratio, gop, dim, bitrate;
	unsigned int seen;		/* VPD_DOUT_SEEN_* */
};
#define VPD_DOUT_SEEN_RATE	(1 << 0)
#define VPD_DOUT_SEEN_RATIO	(1 << 1)
#define VPD_DOUT_SEEN_GOP	(1 << 2)
#define VPD_DOUT_SEEN_DIM	(1 << 3)
#define VPD_DOUT_SEEN_BITRATE	(1 << 4)

void vpd_dout_parse(const struct video_property_t *p, int n, struct vpd_dout_info *i);

/* the last settings of a dataout channel, for new_bs */
struct vpd_dout_last {
	unsigned int frame_rate, fps_ratio, gop, dim, bitrate;
};
/* VPD_FLAG_NEW_* for what changed since last (and records it) */
unsigned int vpd_dout_changes(const struct vpd_dout_info *i, struct vpd_dout_last *last);

/* where the job's bitstream is */
struct vpd_dout_mem {
	unsigned long va, va2;		/* kernel addresses of in_buf.buf[0], [1] */
	unsigned int pa, size;		/* in_buf.buf[0] */
	unsigned int pa2, size2;	/* in_buf.buf[1] (wrap) */
	unsigned int ddr_id;
};
/* 0, or -1 when the bitstream does not lie inside the buffer(s): nothing to copy */
int vpd_dout_fill(const struct vpd_dout_info *i, const struct vpd_dout_mem *m,
		  unsigned long long timestamp_us, unsigned int new_bs, vpd_dout_bs_t *o);

/* ---- buffers pulled from an entity ---- */

struct vpd_vgbuf {
	unsigned int ddr[2], pa[2], size[2], btype[2], mtype[2];
	unsigned long hdr[2];		/* em's buf_header_addr (a kernel address) */
	unsigned int w, h, bg_w, bg_h;
	unsigned long long timestamp;
	int has_timestamp;
	unsigned int extra;		/* property 0x40c */
	usr_enc_info enc;
};

/*
 * What a pre- (post = 0: the job's input) or postprocess (1: its output)
 * hook of an entity of em type t keeps of the job: the buffers, the
 * picture size, timestamp and, for encoders, the bitstream description.
 * buf0/buf1 are the job's in or out buffers. 0, -1 when a needed size is
 * missing, -2 for a type that does not hand buffers out.
 */
int vpd_vgbuf_take(unsigned int t, int post, const struct video_properties_t *in,
		   const struct video_properties_t *out, const struct video_buf_t *buf0,
		   const struct video_buf_t *buf1, struct vpd_vgbuf *b);
void vpd_vgbuf_fill(const struct vpd_vgbuf *b, vpd_vg_buffer_t *o);

/*
 * The platform info's audio part (in vpd_sys_info_t's rest[], from 6652):
 * 10 grab entries of 80 bytes, then 10 render entries of 76, built from
 * /proc/videograph/kflow_audioio/vg_info. The text is not modified.
 */
#define VPD_AU_GRAB_OFF		0
#define VPD_AU_GRAB_SIZE	80
#define VPD_AU_GRAB_NUM		10
#define VPD_AU_RENDER_OFF	800
#define VPD_AU_RENDER_SIZE	76
#define VPD_AU_RENDER_NUM	10
void vpd_au_info_build(unsigned char *au, const char *text);

/*
 * The vendor build open_vpd stands in for (module parameter vendor_build):
 * Xiongmai ships vpd v2.133 (Aug 2023, AHB80N04R-MH-V3; the default) and
 * v2.132 (Feb 2023, YK-NBD80N32RA-KL-V3), each with a libhdal of its own
 * that lays some structures out differently.
 */
#define VPD_BUILD_V2133		0
#define VPD_BUILD_V2132		1
#define VPD_BUILD_V2136		2	/* the aarch64 build: the only one in AArch64 */
extern int vpd_build;
/* AArch64: 32-bit callers' datain entries are v2.132's (1) or v2.133's (0) */
extern int vpd_compat_din_v2132;
/*
 * AArch32: "v2.133" or "v2.132" (NULL or "": v2.133). AArch64: native
 * callers always v2.136; the name says what 32-bit callers get ("v2.132",
 * "v2.133"; NULL, "" or "v2.136": v2.133). 0, -1 for anything else.
 */
int vpd_set_vendor_build(const char *name);
const char *vpd_vendor_build_name(void);

/*
 * VPD_PUT_COPY_MULTI_DIN entries: vpd_multi_din_t (v2.133, 192 bytes) or
 * vpd_multi_din_v2132_t (176). vpd_din_entry_size: the user's stride;
 * vpd_din_from_user: one user entry into the vpd_multi_din_t open_vpd
 * works on (a v2.132 entry has no second fragment), with the vendor's
 * copies out of the tail (reserved[0..1] the user's timestamp, [2] the
 * user flag, [4] din_buf.reserved); vpd_din_out_offsets: where in a user
 * entry vpd writes back fail_job_count and time_ofs (all it writes).
 */
/*
 * The user-trigger and VG-buffer structures of the v2.132 build: its
 * usr_buffer_info_t lacks the word at +16 (60 bytes, as the SDK), so each
 * structure with buffers is 4 bytes shorter per buffer before its padding
 * to 8. The ioctl numbers carry the sizes, so both layouts can be served
 * at once, except USR_PROC_TRIGGER_LCD and _OSG, whose sizes come out the
 * same (vendor_build decides). vpd_usr_from_v2132 expands a v2.132
 * structure (src, ssize bytes) into the v2.133 one (dst, dsize; bufs: the
 * v2.133 offsets of its n buffers, ascending); vpd_usr_to_v2132 is the
 * inverse.
 */
void vpd_usr_from_v2132(void *dst, size_t dsize, const void *src, size_t ssize,
			const unsigned short *bufs, int n);
void vpd_usr_to_v2132(void *dst, size_t dsize, const void *src, size_t ssize,
		      const unsigned short *bufs, int n);

/*
 * The encoder's v2.132 structures. USR_PROC_TRIGGER_ADV_ENCODE is 744
 * bytes: the three buffers one word shorter (as above) and no
 * force_keyframe word after enc_type (v2.133 +264); vpd_enc_from_v2132
 * expands it, VPD_V2132_ENC_OUT_OFS is where out_bs_length (then
 * out_slice_type) lies in it. Dataout bitstreams: v2.132's vpd_dout_bs_t is
 * 168 bytes (no ddr_id, bs_pa, second part; see vpd_bs_to_v2132),
 * vpd_get_copy_dout_t 232, a VPD_GET_COPY_MULTI_DOUT entry 456 (224 private
 * + 232) and VPD_PULL_OUT_BUFFER's buffer 456: channel_fd +0, the
 * bitstream words up to motion_ratio +48, ddr_id +208, bs_pa +212, bs_len
 * +216, timeout_ms +220, the dout +224; VPD_RELEASE_OUT_BUFFER takes that
 * 232-byte dout. The ioctl numbers of both say 248.
 *
 * Both builds are AArch32 ones, so these work on byte images of the
 * AArch32 v2.133 structures (the AArch32 build's own; in AArch64 what its
 * 32-bit callers send, vpd_compat.c): t32 a usr_proc_trigger_adv_encode_t
 * (VPD32_ENC bytes), bs32 a vpd_dout_bs_t (192), d32 a vpd_get_copy_dout_t
 * (256). The VPD32_* offsets below are checked by vpd_abi.c.
 */
#define VPD_V2132_ENC_SIZE	744
#define VPD_V2132_ENC_OUT_OFS	728
#define VPD_V2132_DOUT_SIZE	232
#define VPD_V2132_MULTI_DOUT	456
#define VPD_V2132_PULL_SIZE	456
#define VPD32_BUF		64	/* usr_buffer_info_t */
#define VPD32_ONE_BUF		4	/* capture, osg, lcd, audio: the buffer after fd */
#define VPD32_VPE_BUFS		4, 68	/* in_frame_buffer, out_frame_buffer */
#define VPD32_DEC_BUFS		4, 68, 132, 196, 260, 324	/* in_bs .. ref_frame_buffer */
#define VPD32_VG_BUF		12	/* vpd_vg_buffer_t.buffer_info */
#define VPD32_ENC		760	/* usr_proc_trigger_adv_encode_t */
#define VPD32_ENC_BUFS		4, 68, 196	/* in_frame, max_out_bs, ref_frame */
#define VPD32_ENC_KEYFRAME	264	/* force_keyframe */
#define VPD32_ENC_OUT		744	/* out_bs_length, then out_slice_type */
#define VPD32_DOUT		256	/* vpd_get_copy_dout_t */
void vpd_enc_from_v2132(void *t32, const void *src);
void vpd_bs_to_v2132(unsigned int *k, const void *bs32);
void vpd_dout_from_v2132(void *d32, const void *src);
void vpd_dout_to_v2132(void *dst, const void *d32);

/*
 * Clear window: a picture (YUV420 semi-planar 0x10 or YUV422 packed U Y V Y
 * 0x20) scaled (nearest sample) into a rectangle of a display frame of either
 * format. The rectangle and the picture's size are made even; the part out
 * of the frame is left. 0, or -1 for a format it does not know.
 */
#define VPD_CLRWIN_YUV420	0x10
#define VPD_CLRWIN_YUV422	0x20
unsigned int vpd_clrwin_size(unsigned int fmt, unsigned int w, unsigned int h);
int vpd_clrwin_paint(unsigned char *frame, unsigned int fmt, unsigned int fw, unsigned int fh,
		     const unsigned char *pic, unsigned int pfmt, unsigned int pw, unsigned int ph,
		     int x, int y, int w, int h);
/* rows j0..j1-1 of the rectangle only (as vpd_clrwin_paint() paints them): a long paint in pieces */
int vpd_clrwin_paint_rows(unsigned char *frame, unsigned int fmt, unsigned int fw, unsigned int fh,
			  const unsigned char *pic, unsigned int pfmt, unsigned int pw, unsigned int ph,
			  int x, int y, int w, int h, int j0, int j1);
/* a one-colour picture: 1 and its Y, Cb, Cr; else 0 */
int vpd_clrwin_uniform(const unsigned char *pic, unsigned int fmt, unsigned int w, unsigned int h,
		       unsigned char *yuv);
/* the rectangle as DMA blocks (byte offset in the frame, line offset, bytes a line, lines, fill pattern) */
struct vpd_clrwin_block {
	unsigned int off, lineoffset, width, height, pattern;
};
int vpd_clrwin_blocks(unsigned int fmt, unsigned int fw, unsigned int fh, int x, int y, int w, int h,
		      const unsigned char *yuv, struct vpd_clrwin_block *b);
/* the painted rectangle of one frame into another of the same format and size */
int vpd_clrwin_copy(unsigned char *dst, const unsigned char *src, unsigned int fmt, unsigned int fw,
		    unsigned int fh, int x, int y, int w, int h);

unsigned int vpd_din_entry_size(void);
void vpd_din_from_user(vpd_multi_din_t *m, const void *entry);
void vpd_din_out_offsets(unsigned int *fail_job_count, unsigned int *time_ofs);

/*
 * VPD_SET_HDAL_MODULE_INFO m into the record VPD_GET_HDAL_MODULE_INFO
 * returns (layout: VPD_HDAL_INFO_* in vpd.h)
 */
void vpd_hdal_info_set(vpd_hdal_module_info_t *rec, const vpd_hdal_module_info_t *m);

#endif
