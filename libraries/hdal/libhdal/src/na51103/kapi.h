/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * The NA51103 HDAL kernel interface as this library uses it: the ioctls of
 * /dev/vpd, /dev/ms, /dev/nvtmem0, /dev/log_vg, /dev/vdodec_ioctl and the
 * display devices, with the structures they take.
 *
 * Written for this library from the documented ABI (opennovatek
 * drivers/na51103/docs, the sizes pinned by its vpd_abi.c, and the vendor
 * library's behaviour). It is the same interface the vendor modules and the
 * open modules serve.
 *
 * Widths: fields that are pointers, longs or addresses in the kernel's
 * structures are "unsigned long" here, so one source gives the AArch32
 * layout (what an AArch32 kernel, or an AArch64 kernel's compat path, takes)
 * and the AArch64 one. The structures the kernel declares packed and 8-byte
 * aligned are declared the same way. Sizes in comments: AArch32 / AArch64.
 */
#ifndef HDAL_NA51103_KAPI_H
#define HDAL_NA51103_KAPI_H

#include <stdint.h>
#include <sys/ioctl.h>

#include <hdal_chip.h>	/* what the chip built for changes (VCAP_IOC_VERSION) */

#define KAPI_PACKED	__attribute__((packed, aligned(8)))
#define KAPI_LP64	(UINTPTR_MAX > 0xffffffffu)
/* compile-time size check: AArch32 value, AArch64 value */
#define KAPI_SIZE(t, s32, s64) \
	_Static_assert(sizeof(t) == (KAPI_LP64 ? (s64) : (s32)), "size of " #t)
/* compile-time offset check: AArch32 value, AArch64 value */
#define KAPI_OFFS(t, f, o32, o64) \
	_Static_assert(__builtin_offsetof(t, f) == (KAPI_LP64 ? (o64) : (o32)), "offset of " #t "." #f)
/* a value of each width */
#define KAPI_W(v32, v64)	(KAPI_LP64 ? (v64) : (v32))

typedef unsigned long kulong;	/* kernel unsigned long / pointer / address */

/* ------------------------------------------------------------------ */
/* /dev/log_vg: version registration of the library                    */

#define LOGVG_SET_HDAL_VERSION	0x9971	/* arg: u32 */
#define LOGVG_SET_IMPL_VERSION	0x9972	/* arg: u32 */
#define LOGVG_GET_HDAL_DBGMODE	0x9973	/* arg: u32 out */
#define LOGVG_MAP_SIZE		0x78000

/* ------------------------------------------------------------------ */
/* /dev/nvtmem0: mapping type, cache maintenance, HDAL memory           */

struct nvtmem_hdal_base {
	uintptr_t ddr_id[8];
	uintptr_t base[8];
	kulong size[8];
};
KAPI_SIZE(struct nvtmem_hdal_base, 96, 192);

struct nvtmem_vaddr_info {
	uintptr_t vaddr;
	kulong length;
	unsigned int dir;	/* 0 both, 1 to device (clean), 2 from device (inval.) */
};

#define NVTMEM_ALLOC_CACHEABLE		0x1
#define NVTMEM_ALLOC_BUFFERABLE		0x4
#define NVTMEM_ALLOC_MAP_ONLY		0x1000
#define NVTMEM_ALLOC_TYPE		_IOW('M', 4, uintptr_t)
#define NVTMEM_MEMORY_SYNC		_IOWR('M', 6, struct nvtmem_vaddr_info)
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, struct nvtmem_hdal_base)

/* ------------------------------------------------------------------ */
/* /dev/ms: pool buffers                                               */

typedef struct {
	int ddr_id;
	kulong addr_pa;
	kulong addr_va;
	int size;
	kulong addr_pa2;
	kulong addr_va2;
	int size2;
	char pool_name[32];
	unsigned int alloc_tag;
} ms_buffer_info_t;
KAPI_SIZE(ms_buffer_info_t, 64, 88);

typedef struct {
	ms_buffer_info_t info;
	char user_name[32];
} ms_alloc_info_t;
KAPI_SIZE(ms_alloc_info_t, 96, 120);

typedef struct {
	kulong addr_pa;
	int ddr_id;
	char pool_name[32];
	unsigned int free_size;
} ms_query_size_t;
KAPI_SIZE(ms_query_size_t, 44, 48);

typedef struct {
	unsigned int size;
	unsigned int nr;
	unsigned int range;
} ms_layout_attr_t;

typedef struct {
	kulong layout_attr;		/* user pointer to ms_layout_attr_t[] */
	int layout_attr_nr;
	int user_del_layout;
	char pool_name[32];
} ms_fixed_pool_layout_t;
KAPI_SIZE(ms_fixed_pool_layout_t, 44, 48);

typedef struct {
	int buf_info_nr;
	kulong buf_info;		/* user pointer to {kulong pa; u32 size}[] */
	char pool_name[32];
} ms_pool_buf_info_t;
KAPI_SIZE(ms_pool_buf_info_t, 40, 48);

#define MS_ALLOC_TAG_USER		0x4	/* what a user trigger's buffer is freed with */
#define MS_ALLOC_TAG_HDAL		0x20
#define USR_MS_ALLOC_BUFFER		_IOWR('M', 1, ms_alloc_info_t)
#define USR_MS_FREE_BUFFER		_IOWR('M', 2, ms_alloc_info_t)
#define USR_MS_GET_BUFFER_SZ		_IOWR('M', 3, ms_query_size_t)	/* free_size: the buffer's size */
#define USR_MS_POOL_LAYOUT		_IOWR('M', 4, ms_fixed_pool_layout_t)
#define USR_MS_GET_POOL_BUF_INFO	_IOWR('M', 5, ms_pool_buf_info_t)
#define USR_MS_GET_POOL_SIZE		_IOWR('M', 6, ms_query_size_t)

/* ------------------------------------------------------------------ */
/* /dev/vdodec_ioctl: decoder work buffers                              */

typedef struct {
	unsigned int chip_id;
	kulong addr_pa;
	unsigned int size;
	unsigned int ddr_no;
} vdodec_buffer_info_t;
KAPI_SIZE(vdodec_buffer_info_t, 16, 24);

#define VDODEC_IOCTL_SET_H265D_CABAC_BUF	_IOW('d', 130, vdodec_buffer_info_t)

/* ------------------------------------------------------------------ */
/* /dev/vpd: platform, memory, graphs, bitstreams, user triggers        */

#define VPD_GMLIB_VERSION	0x010e	/* gmlib "1.14": the only version accepted */
/*
 * The user ABI of the vpd (its build, as its module version says): AArch32
 * v2.132 or v2.133, chosen at run time (abi.c); AArch64 always v2.136.
 */
#define VPD_ABI_V2132		132
#define VPD_ABI_V2133		133
#define VPD_ABI_V2136		136
#define VPD_NULL		0xfefefefeu	/* "not set" in entity data */
#define VPD_ENTITY_MAGIC	0x454e5459u	/* "ENTY" */
#define VPD_LINE_MAGIC		0x4c494e45u	/* "LINE" */
#define VPD_MAX_GRAPH_ID	8
#define VPD_MAX_POOL_NUM	128

typedef struct {
	unsigned int version;
	char date[16];
	char time[16];
} vpd_version_t;
KAPI_SIZE(vpd_version_t, 36, 36);

typedef struct {
	unsigned int dbg_level;
	unsigned int dbg_mode;
	unsigned int quiet;
} vpd_gmlib_dbg_t;

typedef struct {
	char name[48];
	unsigned int id;
	unsigned int width;
	unsigned int height;
} vpd_lcd_res_info_t;

typedef struct {
	unsigned int word[3];
	int reserved[4];
} vpd_chip_info_t;

typedef struct {
	unsigned int word[3];
	unsigned int engine_minor;
	unsigned int ability[2];
	int reserved[4];
} vpd_cap_sys_info_t;

/*
 * One display. word[0]: [3] special output mode, [5:4] chip, [15:7] fps,
 * [23:16] em entity type of the display (0x60..), see platform.c.
 */
typedef struct {
	unsigned int word[2];
	vpd_lcd_res_info_t fb0_win;	/* the video plane */
	vpd_lcd_res_info_t desk_res;	/* the output resolution */
	vpd_lcd_res_info_t output_type;
	kulong fb_vaddr;
	int active;
	unsigned int lcd_fmt;
	unsigned int max_pixel_per_bits;
	unsigned int reserved[6];
} vpd_lcd_sys_info_t;
KAPI_SIZE(vpd_lcd_sys_info_t, 228, 240);

typedef struct {
	unsigned int graph_type;
	char graph_name[48];
	vpd_chip_info_t chip_info[4];
	vpd_cap_sys_info_t cap_info[128];
	vpd_lcd_sys_info_t lcd_info[6];
	unsigned char rest[1676];	/* byte 0x2066 - 6652 (AArch32): chip count */
} KAPI_PACKED vpd_sys_info_t;
KAPI_SIZE(vpd_sys_info_t, 8328, 8400);

typedef struct {
	unsigned char data[280];	/* qp -> ratio tables, h264/h265/jpeg */
} vpd_sys_spec_info_t;

typedef struct {
	unsigned int ddr_id;
	unsigned int type;		/* vpd pool type */
	unsigned int attr;		/* the HDAL pool type */
	unsigned int size;		/* 0 ends the list */
	kulong start_addr;
	unsigned int blk_size;
	unsigned int blk_cnt;
	unsigned int shared_pool[5];
	unsigned int add_to_ms;
} vpd_pool_size_info_t;
KAPI_SIZE(vpd_pool_size_info_t, 52, 56);

typedef struct {
	vpd_pool_size_info_t pool_info[VPD_MAX_POOL_NUM];
	kulong ddr_info[32];		/* per DDR: {id, start, end, size} */
} vpd_mem_init_t;
KAPI_SIZE(vpd_mem_init_t, 6784, 7424);

typedef struct {
	unsigned int cmd;		/* 1: pid (arg0 add/remove, arg3 pid); 4: share flag (arg0) */
	unsigned int arg[19];
} vpd_hdal_module_info_t;
KAPI_SIZE(vpd_hdal_module_info_t, 80, 80);
#define VPD_HDAL_CMD_PID	1
#define VPD_HDAL_CMD_SHARE	4
/* what a GET answers (the vendor library's reading): bit 0 of arg[1]: a pid is registered; arg[11]: the share flag */
#define VPD_HDAL_INFO_PIDS	1
#define VPD_HDAL_INFO_SHARE	11

/* VPD_SET/GET_CHK_TRI_BUF_INFO: whether vpd checks a user trigger's in / out buffers (per trigger type) */
typedef struct {
	unsigned int type;		/* < 16 */
	unsigned int chk_in;
	unsigned int chk_out;
} vpd_chk_trigger_buf_t;
KAPI_SIZE(vpd_chk_trigger_buf_t, 12, 12);

typedef struct {
	int id;
	kulong g_array;			/* user pointer to int[9] */
} KAPI_PACKED vpd_query_graph_t;
KAPI_SIZE(vpd_query_graph_t, 8, 16);

typedef struct {
	kulong va;
	kulong pa;
	int cached;
} vpd_get_usr_va_info_t;
KAPI_SIZE(vpd_get_usr_va_info_t, 12, 24);

/* graph description */
typedef struct {
	int line_idx;
	int id;
	long entity_fd;
	int gs_ver_id;
	int reserve;
} vpd_channel_fd_t;
KAPI_SIZE(vpd_channel_fd_t, 20, 24);

typedef struct {
	unsigned int type;
	char name[64];
	int width;
	int height;
	int fps;
	int vch;
	unsigned int dst_fmt;
	int gs_flow_rate;
	int is_duplicate;
	unsigned int ddr_id;
	unsigned int size;
	unsigned int win_size;
	unsigned int count_decuple;
	unsigned int max_counts;
	unsigned int min_counts;
	int enable;
} vpd_pool_t;
KAPI_SIZE(vpd_pool_t, 124, 124);

typedef struct {
	unsigned int type;
	int feature;
	int group_id;
	vpd_pool_t pool[4];
	int sn;
	kulong e;			/* user pointer to the entity data */
	kulong priv;
	unsigned int ap_bindfd;
	int extra_buffers;
	int max_buffer_size;
} vpd_entity_t;
KAPI_SIZE(vpd_entity_t, 532, 544);

typedef struct {
	int valid;
	char name[20];
	int len;
	int id;
	int buf_size;
	unsigned int type;
	int entity_nr;
	int line_nr;
	kulong group;
	kulong gs_priv;
	kulong entity_priv;
	unsigned int entity_offs;
	unsigned int line_offs;
} KAPI_PACKED vpd_graph_t;
KAPI_SIZE(vpd_graph_t, 72, 80);

/*
 * VPD_UPDATE_ENTITY_SETTING: the channel (line index +8, graph id +12, the
 * entity's em fd +20 where the vendor library puts it) then the graph id
 * again (+28); vpd finds the entity by line index and graph id.
 */
typedef struct {
	unsigned int magic;
	int len;
	vpd_channel_fd_t channel_fd;
	int id;
	vpd_entity_t entity;
	unsigned int entity_offs;
} KAPI_PACKED vpd_update_entity_t;
KAPI_SIZE(vpd_update_entity_t, 568, 584);

/* entity types */
#define VPD_DEC_ENTITY		2
#define VPD_VPE_1_ENTITY	3
#define VPD_CAP_ENTITY		1
#define VPD_DISP_ENTITY		7
#define VPD_H26X_ENTITY		5
#define VPD_MJPEG_ENTITY	6
#define VPD_DIN_ENTITY		8
#define VPD_DOUT_ENTITY		9
#define VPD_OSG_ENTITY		12
#define VPD_DI_ENTITY		14

/* entity data sizes of the encoder's entities (data words written one by one) */
#define VPD_MJPEG_DATA_SIZE	68
#define VPD_DOUT_DATA_SIZE	24

/* entity features */
#define VPD_FLAG_OUTBUF_MAX_CNT		(1 << 0)
#define VPD_FLAG_HIGH_PRIORITY		(1 << 2)
#define VPD_FLAG_STOP_WHEN_APPLY	(1 << 3)
#define VPD_FLAG_NEED_INBUF		(1 << 4)
#define VPD_FLAG_FLOW_BY_TICK		(1 << 5)
#define VPD_FLAG_ONE_BY_TICK		(1 << 6)
#define VPD_FLAG_REFERENCE_CLOCK	(1 << 8)
#define VPD_FLAG_GROUP			(1 << 10)
#define VPD_FLAG_DONT_CARE_CB_FAIL	(1 << 11)
#define VPD_FLAG_DIR_CB			(1 << 12)
#define VPD_FLAG_ENODE_ENABLE		(1 << 13)
#define VPD_FLAG_SYNC_TUNING		(1 << 14)
#define VPD_FLAG_DIN_PICTURES		(1 << 19)	/* the vendor's, on a datain of YUV pictures; meaning not known */

/* vpd pool types of graph pools */
#define VPD_POOL_DISP_IN(n)	(n)	/* disp0_in .. disp5_in */
#define VPD_POOL_DISP_CAP_OUT(n)	(6 + (n))	/* disp0_cap_out .. disp5_cap_out */
#define VPD_POOL_DISP_DEC_IN	24
#define VPD_POOL_DISP_DEC_OUT	25
#define VPD_POOL_DISP_DEC_OUT_RATIO 26
#define VPD_POOL_ENC_CAP_OUT	27
#define VPD_POOL_ENC_SCL_OUT	28
#define VPD_POOL_ENC_OUT	29
#define VPD_POOL_COMMON		33
#define VPD_POOL_USER_BLK	34
#define VPD_POOL_END		35

/* vpd buffer types (frame formats inside the kernel) */
#define VPD_BUF_DATA		0x90

typedef struct { int x, y; } kapi_pos_t;
typedef struct { int w, h; } kapi_dim_t;
typedef struct { int x, y, w, h; } kapi_rect_t;

/* the capture entity's data (128 bytes) */
typedef struct {
	unsigned int pch;
	unsigned int cap_vch;
	unsigned int path;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int dst_fmt;
	kapi_dim_t src_bg_dim;		/* the channel's input */
	kapi_dim_t dst_bg_dim;		/* the picture */
	kapi_rect_t dst_rect;
	kapi_rect_t crop_rect;		/* of the input */
	unsigned int target_fps;
	unsigned int fps_ratio;		/* den [15:0] num [31:16] */
	unsigned int method;
	int dma_number;
	int drc_mode;
	int auto_aspect_ratio;
	int dummy_skip;
	int frame_retrieve_when_overrun;
	unsigned int flip_mode;
	int is_right_extend;
	int palette_idx;
	unsigned int ext_manual_h;
	unsigned int ext_manual_v;
	unsigned int md_offset;
} vpd_cap_entity_t;
KAPI_SIZE(vpd_cap_entity_t, 128, 128);

typedef struct {
	int pch;
	unsigned int fmt;
	kapi_dim_t buf_dim;
	kapi_dim_t dim;
	int attr_vch;
	int is_audio;
	unsigned int side_info_offset;
	unsigned int side_info_size;
} vpd_din_entity_t;
KAPI_SIZE(vpd_din_entity_t, 40, 40);

typedef struct {
	int pch;
	int attr_vch;
	kapi_pos_t dst_pos;
	kapi_dim_t dst_bg_dim;
	unsigned int dst_fmt;
	unsigned int yuv_width_threshold;
	unsigned int sub_yuv_ratio;
	unsigned int max_ref_num;
	unsigned int codec_type;
	unsigned int dec_out_mode;
	unsigned int dec_out_mode2;
} vpd_dec_entity_t;
KAPI_SIZE(vpd_dec_entity_t, 52, 52);

typedef struct {
	int attr_vch;
	int pch_count;
	int engine_nu;
	int predict_enable;
	unsigned int pch;
	unsigned int src_fmt;
	int is_dynamic_src_rect;
	kapi_dim_t src_bg_dim;
	kapi_rect_t crop_rect;
	kapi_dim_t crop_bg_dim;
	kapi_rect_t crop_rect2;
	kapi_dim_t crop_bg_dim2;
	kapi_rect_t src_rect;
	kapi_rect_t src_rect2;
	unsigned int buf_offset;
	unsigned int buf_size;
	unsigned int src_x_offset;
	unsigned int dst_fmt;
	kapi_dim_t dst_bg_dim;
	kapi_dim_t dup_dst_bg_dim;
	int dup_src_region;
	kapi_rect_t dst_rect;
	kapi_rect_t dst_rect2;
	kapi_rect_t hole;
	unsigned int draw_sequence;
	unsigned int di_mode;
	unsigned int dn_mode;
	unsigned int shrp_mode;
	unsigned int spnr;
	unsigned int tmnr;
	unsigned int sharpness;
	unsigned int false_color;
	unsigned int flip_mode;
	unsigned int rotate_mode;
	unsigned int aspect_ratio_palette;
	unsigned int cas_scl_ratio;
	unsigned int cas_scl_offset;
	unsigned int copy_raw_enable;
	unsigned int is_combined_job;
	unsigned int sub_ratio_thld;
	unsigned int extra;	/* the newer builds' 268-byte entity: one word more */
} vpd_vpe_entity_t;
KAPI_SIZE(vpd_vpe_entity_t, 268, 268);

typedef struct {
	int attr_vch;
	unsigned int src_fmt;
	kapi_dim_t src_bg_dim;
	unsigned int param;
} vpd_osg_entity_t;
KAPI_SIZE(vpd_osg_entity_t, 20, 20);

/* the deinterlacer (kflow_dei) after a capture */
typedef struct {
	int attr_vch;
	int pch_count;
	int engine_nu;
	int predict_enable;
	unsigned int pch;
	unsigned int src_fmt;
	kapi_dim_t src_dim;
	unsigned int dst_fmt;
	kapi_dim_t dst_dim;
	unsigned int di_mode;		/* 3: temporal and spatial */
	unsigned int dn_mode;		/* 3: temporal and spatial */
} vpd_di_entity_t;
KAPI_SIZE(vpd_di_entity_t, 52, 52);

typedef struct {
	int lcd_vch;
	unsigned int src_fmt;
	kapi_dim_t src_bg_dim;
	kapi_rect_t src_rect;
	kapi_rect_t disp1_rect;
	unsigned int src_frame_rate;
	unsigned int feature;
} vpd_disp_entity_t;
KAPI_SIZE(vpd_disp_entity_t, 56, 56);

/*
 * Bitstreams into datain entities (VPD_PUT_COPY_MULTI_DIN): the library's
 * private words, then what vpd reads. AArch32 the v2.133 entry (192 bytes:
 * the buffer has a second fragment, va2 .. total; v2.132 has not, 176 bytes,
 * see abi.c); AArch64 v2.136 has the v2.132 fields at native width.
 */
typedef struct {
	kulong va;
	kulong pa;
	unsigned int size;
#if !KAPI_LP64
	uint32_t va2, pa2, size2, total;	/* v2.133 */
#endif
	unsigned int used_size;
	unsigned int user_flag;
	int fail_job_count;		/* out */
	unsigned int reserved;
	int time_ofs;			/* out */
	uint64_t timestamp __attribute__((packed, aligned(4)));
	uint64_t ap_timestamp __attribute__((packed, aligned(4)));
	kulong priv;
} __attribute__((packed, aligned(4))) vpd_din_buf_t;
KAPI_SIZE(vpd_din_buf_t, 68, 64);

typedef struct {
	vpd_channel_fd_t channel_fd;
	unsigned int bs_len;
	kulong bs_buf;			/* user pointer: the kernel copies from it */
	unsigned int time_align_by_user;
	int timeout_ms;
	vpd_din_buf_t din_buf;
	unsigned int reserved[10];
} KAPI_PACKED vpd_put_copy_din_t;
KAPI_SIZE(vpd_put_copy_din_t, 144, 152);

typedef struct {
	int lib_private[KAPI_LP64 ? 14 : 12];
	vpd_put_copy_din_t din;
} vpd_multi_din_t;
KAPI_SIZE(vpd_multi_din_t, 192, 208);	/* v2.132: 176 */
KAPI_OFFS(vpd_multi_din_t, din.din_buf.used_size, 112, 120);


typedef struct {
	int nr_bs;
	int timeout_ms;
	kulong multi_bs;		/* user pointer to vpd_multi_din_t[nr_bs] */
} __attribute__((packed)) vpd_put_copy_multi_bs_t;
KAPI_SIZE(vpd_put_copy_multi_bs_t, 12, 16);

#define VPD_TIME_ALIGN_ENABLE	0xfefe01feu
#define VPD_TIME_ALIGN_DISABLE	0xfefe07feu
#define VPD_TIME_ALIGN_USER	0xfefe09feu

/* VPD_CLEAR_WINDOW: show a still picture (user memory) in a display rectangle */
typedef struct {
	vpd_channel_fd_t channel_fd;	/* zero */
	int in_width;
	int in_height;
	unsigned int in_fmt;		/* 0x10 YUV420, 0x20 YUV422 */
	kulong in_buf;			/* user virtual address of the picture */
	int lcd_vch;
	int out_x, out_y, out_w, out_h;
	unsigned int mode;		/* 0 at the next apply, 1 at once */
	unsigned int reserved[5];
} KAPI_PACKED vpd_clr_win_t;
KAPI_SIZE(vpd_clr_win_t, 80, 88);

#define VPD_CLEAR_WINDOW	_IOW('V', 40, vpd_clr_win_t)

/* VPD_GET_CLEAR_STATE: is a display ready for a clear window (no clear pending) */
typedef struct {
	int lcd_vch;
	int clrwin_stat;		/* out: 1 ready */
	int reserved[4];
} vpd_get_clr_win_t;
KAPI_SIZE(vpd_get_clr_win_t, 24, 24);
#define VPD_GET_CLEAR_STATE	_IOW('V', 42, vpd_get_clr_win_t)

/* VPD_DRAW_LINE / VPD_GET_DRAW_LINE: a display's lines (24 bytes each) */
typedef struct {
	kulong lines;			/* user pointer to line_nu entries */
	unsigned int line_nu;		/* set: the count; get: the room in, the count out */
	unsigned int lcd_id;
	unsigned int reserved[5];
} KAPI_PACKED vpd_draw_lines_t;
KAPI_SIZE(vpd_draw_lines_t, 32, 40);
#define VPD_LINE_SIZE		24
#define VPD_DRAW_LINE		_IOW('V', 43, vpd_draw_lines_t)
#define VPD_GET_DRAW_LINE	_IOW('V', 44, vpd_draw_lines_t)
#define VPD_SET_GRAPH		_IOWR('V', 1, vpd_graph_t)
#define VPD_APPLY		_IOW('V', 2, int)
#define VPD_PUT_COPY_MULTI_DIN	_IOWR('V', 5, vpd_put_copy_multi_bs_t)
#define VPD_UPDATE_ENTITY_SETTING _IOWR('V', 6, vpd_update_entity_t)
#define VPD_GET_GMLIB_DBG_MODE	_IOR('V', 50, vpd_gmlib_dbg_t)
#define VPD_GET_PLATFORM_INFO	_IOR('V', 52, vpd_sys_info_t)
#define VPD_UPDATE_PLATFORM_INFO _IOW('V', 53, vpd_sys_info_t)
#define VPD_GET_PLATFORM_VERSION _IOR('V', 54, vpd_version_t)
#define VPD_ENV_UPDATE		_IOC(_IOC_READ, 'V', 56, 8)
#define VPD_GET_SYS_SPEC_INFO	_IOR('V', 61, vpd_sys_spec_info_t)
#define VPD_QUERY_GRAPH		_IOR('V', 71, vpd_query_graph_t)
#define VPD_SET_MEM_INIT	_IOW('V', 74, vpd_mem_init_t)
#define VPD_SET_MEM_UNINIT	_IOW('V', 75, int)
#define VPD_GET_POOL_INFO	_IOWR('V', 76, vpd_pool_size_info_t)
#define VPD_GET_JIFFIES_U64	_IOWR('V', 79, uint64_t)
#define VPD_GET_USR_VA_INFO	_IOWR('V', 81, vpd_get_usr_va_info_t)
#define VPD_GET_MEM_INIT_STATE	_IOWR('V', 82, int)
#define VPD_SET_HDAL_MODULE_INFO _IOWR('V', 83, vpd_hdal_module_info_t)
#define VPD_GET_HDAL_MODULE_INFO _IOWR('V', 84, vpd_hdal_module_info_t)
#define VPD_CLEAR_ALL_BLK	_IOWR('V', 85, int)
#define VPD_SET_CHK_TRI_BUF_INFO _IOWR('V', 88, vpd_chk_trigger_buf_t)
#define VPD_GET_CHK_TRI_BUF_INFO _IOWR('V', 89, vpd_chk_trigger_buf_t)
#define VPD_CLEAR_BLK_BY_POOL	_IOC(_IOC_READ | _IOC_WRITE, 'V', 86, 36)
/*
 * the size field says 16 / 32; the kernel writes 8 entries {id, start, end,
 * size} of its word size (128 / 256 bytes)
 */
#define VPD_GET_HDAL_DDR_INFO	_IOC(_IOC_READ | _IOC_WRITE, 'V', 87, KAPI_W(16, 32))

/* ------------------------------------------------------------------ */
/* /dev/vpd: user triggers and buffers of running lines                */
/*
 * AArch32: the vpd v2.133 layouts (the AHB80N04R-MH-V3 vendor vpd and App,
 * open_vpd with vendor_build=v2.133): a buffer description is 64 bytes, a
 * word after its size. The older v2.132 layouts (the NBD80N32RA-KL-V3 and
 * Herospeed vendor libraries and vpds, open_vpd with vendor_build=v2.132:
 * that word missing, 60 bytes) are these with words left out: abi.c turns
 * one into the other when the kernel speaks v2.132 (chosen at run time).
 * AArch64: the vpd v2.136 layouts (NBD80N36RA-KL-V3 aarch64 vpd, the open
 * AArch64 open_vpd): the v2.133 ones with longs for addresses, queue
 * handles and user data (a buffer description of 88 bytes).
 * The structures the kernel declares packed are packed here too.
 */

/* a buffer (usr_buffer_info_t): 64 / 88 bytes */
typedef struct {
	int ddr_id;
	kulong addr_pa;
	kulong addr_va;
	int size;
	unsigned int reserved;		/* v2.133, v2.136 (not in v2.132) */
	kulong addr_pa2;
	kulong addr_va2;
	int size2;
	char pool_name[32];
} usr_buf_t;
KAPI_SIZE(usr_buf_t, 64, 88);
KAPI_OFFS(usr_buf_t, size, 12, 24);
KAPI_OFFS(usr_buf_t, addr_pa2, 20, 32);

/* a picture's description (usr_video_frame_info_t, 64 bytes both) */
typedef struct {
	uint32_t type;			/* vpd buffer type */
	uint32_t w, h;
	uint32_t bg_w, bg_h;		/* VG buffers: the buffer's size */
	uint32_t poc_info;
	uint32_t src_fmt;		/* decode: the codec */
	uint32_t pad;
	uint64_t timestamp;
	uint32_t sub_yuv_ratio;
	uint32_t pathid;
	uint32_t dec_out_mode;
	uint32_t max_ref_num;
	uint32_t extra[2];
} __attribute__((packed)) usr_frame_info_t;
KAPI_SIZE(usr_frame_info_t, 64, 64);

typedef struct {
	unsigned int type;
	int chip, engine, minor;
	int fd;
} KAPI_PACKED usr_proc_fd_t;
KAPI_SIZE(usr_proc_fd_t, 24, 24);

typedef struct {
	kulong queue_handle;
} KAPI_PACKED usr_proc_queue_info_t;
KAPI_SIZE(usr_proc_queue_info_t, 8, 8);

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	int mode;
} KAPI_PACKED usr_proc_stop_trigger_t;
KAPI_SIZE(usr_proc_stop_trigger_t, 32, 32);

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	kulong queue_handle;
	unsigned int left_frames;
	unsigned int done_frames;
	unsigned int dti_buf_cnt;
} KAPI_PACKED usr_proc_queue_status_t;
KAPI_SIZE(usr_proc_queue_status_t, 40, 48);

typedef struct {
	uint32_t fd;
	usr_buf_t in_bs, out, vps, sps, pps, ref;
	usr_frame_info_t info;
	kulong queue_handle;
	kulong p_user_data;
} KAPI_PACKED usr_trigger_decode_t;
KAPI_SIZE(usr_trigger_decode_t, 464, 616);
KAPI_OFFS(usr_trigger_decode_t, info, 388, 532);
KAPI_OFFS(usr_trigger_decode_t, queue_handle, 452, 596);

typedef struct {
	uint32_t x, y, w, h;
} usr_rect_t;

typedef struct {
	uint32_t fd;
	usr_buf_t in, out;
	usr_frame_info_t in_info, out_info;
	usr_rect_t src_rect, dst_rect;
	uint32_t transform_enable, flip_mode, rotate_mode;
	uint32_t quality_enable, di_mode, dn_mode, shrp_mode, false_color;
	kulong queue_handle;
	kulong p_user_data;
	kulong p_next;
	uint32_t vpe_num;
	uint32_t uv_swap;
	uint32_t sub_ratio_thld;
	uint32_t side_info_ofs;
	uint32_t side_info_size;
	uint32_t tail;			/* v2.132 / v2.133: (padding), v2.136: vpe_slice; "not set" all */
} KAPI_PACKED usr_trigger_vpe_t;
KAPI_SIZE(usr_trigger_vpe_t, 360, 424);
KAPI_OFFS(usr_trigger_vpe_t, src_rect, 260, 308);
KAPI_OFFS(usr_trigger_vpe_t, queue_handle, 324, 372);
KAPI_OFFS(usr_trigger_vpe_t, p_next, 332, 388);
KAPI_OFFS(usr_trigger_vpe_t, side_info_size, 352, 412);

typedef struct {
	uint32_t fd;
	usr_buf_t in;
	usr_frame_info_t info;
	uint32_t lcd_ch, src_fps, src_fmt, src_xy;
	uint32_t src_w, src_h, bg_w, bg_h, disp1_w, disp1_h, disp1_xy, feature;
	uint32_t is_cb_put_queue;
	kulong queue_handle;
	kulong p_user_data;
} KAPI_PACKED usr_trigger_lcd_t;
KAPI_SIZE(usr_trigger_lcd_t, 192, 224);	/* v2.132: the same size, the fields from lcd_ch on 4 bytes earlier */
KAPI_OFFS(usr_trigger_lcd_t, queue_handle, 184, 208);

/* results (USR_PROC_RECV_DATA_*): queue_handle and wait_ms in */
typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t w, h, w2, h2, bg_w, bg_h, bg_w2, bg_h2;
	uint32_t buf_type, buf_type2;
	kulong addr_pa, addr_pa2;
	uint32_t poc_info;
	uint32_t ddr_id;
	kulong p_user_data;
	uint64_t timestamp;
} KAPI_PACKED usr_recv_dec_t;
KAPI_SIZE(usr_recv_dec_t, 88, 104);
KAPI_OFFS(usr_recv_dec_t, p_user_data, 72, 84);
KAPI_OFFS(usr_recv_dec_t, timestamp, 76, 92);

typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	uint32_t ddr_id;
	kulong addr_pa;
	int32_t status;
	kulong p_user_data;
} KAPI_PACKED usr_recv_vpe_t;
KAPI_SIZE(usr_recv_vpe_t, 32, 40);

/* VPD_GET/RELEASE_VG_BUFFER: 256 / 280 bytes (v2.132: 248) */
typedef struct {
	uint32_t bind_fd;
	uint32_t entity_type;
	uint32_t entity_fd;
	usr_buf_t buf;
	usr_frame_info_t info;
	uint32_t enc_info[26];
	uint32_t post_handling;
	int32_t timeout_ms;
	uint32_t reserved;
} KAPI_PACKED vpd_vg_buffer_t;
KAPI_SIZE(vpd_vg_buffer_t, 256, 280);
KAPI_OFFS(vpd_vg_buffer_t, info, 76, 100);
KAPI_OFFS(vpd_vg_buffer_t, post_handling, 244, 268);

/*
 * USR_PROC_TRIGGER_CAPTURE: one picture of a capture path into a buffer,
 * 224 / 256 bytes (v2.132: 216). dst_bg_w/h is the buffer's picture size (the capture
 * refuses a job whose picture does not fit it); ext_manual_h/v the border
 * left and right / above and below. AArch64: the size is the aarch64 vendor
 * vpd's ioctl number; the fields as its other v2.136 structures lay them out.
 */
typedef struct {
	uint32_t fd;
	usr_buf_t out;
	usr_frame_info_t info;		/* type, w, h (the picture), pathid */
	uint32_t src_bg_w, src_bg_h;	/* the channel's input */
	uint32_t ch, path, frame_rate;
	uint32_t scale_enable;		/* 1: src_crop / dst_rect apply */
	usr_rect_t src_crop, dst_rect;
	uint32_t flip_mode;
	uint32_t ext_manual_h, ext_manual_v;
	uint32_t cap_method;
	uint32_t dst_bg_w, dst_bg_h;
	kulong queue_handle;
	kulong p_user_data;
} KAPI_PACKED usr_trigger_cap_t;
KAPI_SIZE(usr_trigger_cap_t, 224, 256);
KAPI_OFFS(usr_trigger_cap_t, src_bg_w, 132, 156);
KAPI_OFFS(usr_trigger_cap_t, cap_method, 200, 224);
KAPI_OFFS(usr_trigger_cap_t, queue_handle, 212, 236);

/* USR_PROC_RECV_DATA_CAPTURE: 48 / 56 bytes */
typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint64_t timestamp;		/* ms */
	kulong addr_pa;
	uint32_t w, h, fmt;
	kulong p_user_data;
} KAPI_PACKED usr_recv_cap_t;
KAPI_SIZE(usr_recv_cap_t, 48, 56);
KAPI_OFFS(usr_recv_cap_t, addr_pa, 24, 28);

#define VPD_ALLOC_USR_PROC_FD		_IOWR('V', 73, usr_proc_fd_t)
#define VPD_GET_VG_BUFFER		_IOWR('V', 22, vpd_vg_buffer_t)
#define VPD_RELEASE_VG_BUFFER		_IOWR('V', 23, vpd_vg_buffer_t)
#define USR_PROC_CREATE_CB_QUEUE	_IOWR('U', 4, usr_proc_queue_info_t)
#define USR_PROC_DESTROY_CB_QUEUE	_IOWR('U', 5, usr_proc_queue_info_t)
#define USR_PROC_STOP_TRIGGER		_IOWR('U', 6, usr_proc_stop_trigger_t)
#define USR_PROC_QUERY_STATUS		_IOWR('U', 7, usr_proc_queue_status_t)
#define USR_PROC_TRIGGER_CAPTURE	_IOWR('U', 14, usr_trigger_cap_t)
#define USR_PROC_RECV_DATA_CAPTURE	_IOWR('U', 30, usr_recv_cap_t)
#define USR_PROC_TRIGGER_VPE		_IOWR('U', 10, usr_trigger_vpe_t)
#define USR_PROC_TRIGGER_DECODE		_IOWR('U', 11, usr_trigger_decode_t)
#define USR_PROC_PUSH_LIST_VPE		_IOWR('U', 12, usr_trigger_vpe_t)
#define USR_PROC_TRIGGER_LCD		_IOWR('U', 16, usr_trigger_lcd_t)
#define USR_PROC_RECV_DATA_VPE		_IOWR('U', 31, usr_recv_vpe_t)
#define USR_PROC_RECV_DATA_DEC		_IOWR('U', 32, usr_recv_dec_t)

/* ------------------------------------------------------------------ */
/* /dev/vcap0: the capture host (vcap316)                               */

/*
 * Every structure starts with the interface version 0x301; the rest is the
 * HDAL structure of the same name (HD_VIDEOCAP_HOST, _VI, _VI_VPORT,
 * _VI_CH_PARAM, _VI_CH_NORM3), so the library copies those after it. No
 * pointers or longs: the same in AArch32 and AArch64.
 */
#ifndef VCAP_IOC_VERSION
#define VCAP_IOC_VERSION	0x301
#endif

typedef struct {
	uint32_t version;
	unsigned char host, pad[3];
	uint32_t nr_of_vi;
	struct {
		unsigned char chip, vcap, vi, mode;
		uint32_t reserved;
	} vi[32];
	uint32_t md;			/* enable [0], mb_x_num_max [12:1], mb_y_num_max [24:13], buf_src [25] */
	uint32_t reserved[8];
} vcap_ioc_host_t;
KAPI_SIZE(vcap_ioc_host_t, 0x130, 0x130);

typedef struct {
	uint32_t version;
	unsigned char host, pad[3];
} vcap_ioc_host_id_t;

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, pad;
	uint32_t src, format, tdm, id_extract, latch_edge;
	uint32_t reserved[4];
	struct {
		uint32_t data_swap, clk_pin, clk_inv, clk_dly, clk_pdly;
		uint32_t reserved[4];
	} vport[2];
} vcap_ioc_vi_t;
KAPI_SIZE(vcap_ioc_vi_t, 0x74, 0x74);

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, pad;
} vcap_ioc_vi_id_t;

/* VI_VPORT_*_PARAM and VI_CH_*_PARAM: {chip, vcap, vi, vport / ch}, pid, value */
typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, port;
	uint32_t pid, value;
	uint32_t reserved[4];
} vcap_ioc_param_t;
KAPI_SIZE(vcap_ioc_param_t, 0x20, 0x20);

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, ch;
	uint32_t cap_width, cap_height, org_width, org_height, fps;
	uint32_t format, prog, data_rate, data_latch, horiz_dup, data_src;
	uint32_t reserved[7];
} vcap_ioc_norm_t;
KAPI_SIZE(vcap_ioc_norm_t, 0x50, 0x50);

/* HW_ABILITY (0x58) and HW_LIMIT (0x124): read as words / halfwords */
#define VCAP_ABILITY_SIZE	0x58
#define VCAP_ABILITY_SC_H_RATIO	0x14	/* u32: the scaler's down-scale ratio limits */
#define VCAP_ABILITY_SC_V_RATIO	0x18
#define VCAP_ABILITY_DMA_FMT	0x3c	/* u32: 1 YUV422, 2 YUV420, 4 YUV422 SCE, 8 YUV420 SCE, 0x10/0x20 MB */
#define VCAP_LIMIT_SIZE		0x124
#define VCAP_LIMIT_SC_W_MIN	0x5c	/* u16: source crop width / height limits */
#define VCAP_LIMIT_SC_H_MIN	0x5e
#define VCAP_LIMIT_SC_W_MAX	0x60
#define VCAP_LIMIT_SC_H_MAX	0x62

/* privacy masks: an entity fd to its capture ids, a mask window and its enable per path, the palette */
typedef struct {
	uint32_t version;
	uint32_t fd;			/* in: a capture path's entity fd */
	unsigned char chip, vcap, vi, ch;	/* out */
	unsigned char path, pad[3];
} vcap_ioc_vg_fd_t;
KAPI_SIZE(vcap_ioc_vg_fd_t, 0x10, 0x10);

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, ch;
	unsigned char path, pad[3];
	uint32_t win_idx, win_enb;
	uint32_t reserved[4];
} vcap_ioc_mask_ctrl_t;
KAPI_SIZE(vcap_ioc_mask_ctrl_t, 0x24, 0x24);

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, vi, ch;
	uint32_t win_idx;
	uint32_t x, y, w, h;
	uint32_t bg_w, bg_h;		/* the channel's input */
	uint32_t color;			/* palette entry */
	uint32_t alpha;			/* 0..7 */
	uint32_t reserved[4];
} vcap_ioc_mask_win_t;
KAPI_SIZE(vcap_ioc_mask_win_t, 0x3c, 0x3c);

typedef struct {
	uint32_t version;
	unsigned char chip, vcap, pad[2];
	uint32_t p_id;
	uint32_t color;			/* cr << 16 | cb << 8 | y */
	uint32_t reserved;
} vcap_ioc_palette_t;
KAPI_SIZE(vcap_ioc_palette_t, 0x14, 0x14);

#define VCAP_IOC_VG_FD_CONVERT		_IOR('V', 5, vcap_ioc_vg_fd_t)
#define VCAP_IOC_PALETTE_GET_COLOR	_IOR('V', 32, vcap_ioc_palette_t)
#define VCAP_IOC_PALETTE_SET_COLOR	_IOW('V', 33, vcap_ioc_palette_t)
#define VCAP_IOC_MASK_CTRL		_IOW('V', 70, vcap_ioc_mask_ctrl_t)
#define VCAP_IOC_MASK_SET_WIN		_IOW('V', 72, vcap_ioc_mask_win_t)

#define VCAP_IOC_HOST_INIT		_IOW('V', 2, vcap_ioc_host_t)
#define VCAP_IOC_HOST_UNINIT		_IOW('V', 3, uint32_t[2])
#define VCAP_IOC_HW_ABILITY		_IOC(_IOC_READ, 'V', 7, VCAP_ABILITY_SIZE)
#define VCAP_IOC_HW_LIMIT		_IOC(_IOC_READ, 'V', 8, VCAP_LIMIT_SIZE)
#define VCAP_IOC_VI_REGISTER		_IOW('V', 10, vcap_ioc_vi_t)
#define VCAP_IOC_VI_DEREGISTER		_IOW('V', 11, uint32_t[2])
#define VCAP_IOC_VI_VPORT_GET_PARAM	_IOR('V', 12, vcap_ioc_param_t)
#define VCAP_IOC_VI_VPORT_SET_PARAM	_IOW('V', 13, vcap_ioc_param_t)
#define VCAP_IOC_VI_GET_INFO		_IOR('V', 14, vcap_ioc_vi_t)
#define VCAP_IOC_VI_CH_GET_NORM		_IOR('V', 20, vcap_ioc_norm_t)
#define VCAP_IOC_VI_CH_SET_NORM		_IOW('V', 21, vcap_ioc_norm_t)
#define VCAP_IOC_VI_CH_GET_PARAM	_IOR('V', 22, vcap_ioc_param_t)
#define VCAP_IOC_VI_CH_SET_PARAM	_IOW('V', 23, vcap_ioc_param_t)

/* ------------------------------------------------------------------ */
/* the encoder: /dev/videoenc, and its user trigger and bitstreams      */

/* H26X_ENC_IOC_SET_BUFFER_INFO: a reference buffer, 20 / 24 bytes */
typedef struct {
	unsigned int buf_id;
	unsigned int chip_id;
	kulong addr_pa;
	unsigned int size;
	unsigned int ddr_no;
} h26x_ref_buffer_t;
KAPI_SIZE(h26x_ref_buffer_t, 20, 24);

#define KFLOW_VIDEOENC_IOC_FD_OPEN	_IOWR('e', 100, uint32_t[2])
#define KFLOW_VIDEOENC_IOC_FD_CLOSE	_IOWR('e', 101, uint32_t[2])
#define KFLOW_VIDEOENC_IOC_GET_HW_SPEC	_IOC(_IOC_READ | _IOC_WRITE, 'e', 102, 288)
#define KFLOW_VIDEOENC_IOC_GET_H26X_PARAM _IOC(_IOC_READ | _IOC_WRITE, 'e', 104, 168)
#define H26X_ENC_IOC_SET_BUFFER_INFO	_IOW('e', 140, h26x_ref_buffer_t)

/* H26X_ENC_IOC_SET_INFO_BUFFER_INFO: a block of the encoder's info pool (32-bit words, both widths: not traced on AArch64) */
typedef struct {
	unsigned int chip_id;
	unsigned int addr_pa;
	unsigned int size;
} h26x_info_buffer_t;
KAPI_SIZE(h26x_info_buffer_t, 12, 12);
#define H26X_ENC_IOC_SET_INFO_BUFFER_INFO _IOW('e', 150, h26x_info_buffer_t)

/*
 * The H.26x parameter set (h26x_param_set): 468 / 480 bytes. The user QP
 * map's address is a long, so in AArch64 usr_qp is at 176 (its address at
 * 184) and everything after it 12 bytes further on.
 */
#define H26X_SET_SIZE		KAPI_W(468, 480)
#define H26X_SET_USR_QP		KAPI_W(172, 176)
#define H26X_SET_QP_MAP		KAPI_W(176, 184)
#define H26X_SET_TAIL		KAPI_W(0, 12)	/* the shift of slice_split .. param_ver */
#define H26X_SET_PARAM_VER	(464 + H26X_SET_TAIL)

/* the encoder entity's data: the set at 0x108 (h26x 732 / 744 bytes) */
#define VPD_H26X_DATA_SIZE	(0x108 + H26X_SET_SIZE)

/*
 * USR_PROC_TRIGGER_ADV_ENCODE: 760 / 856 bytes. v2.132 (744 bytes) has no
 * force_keyframe word after enc_type (v2.133 and v2.136 do); the word before
 * the frame rate ratio is the source frame rate.
 */
typedef struct {
	uint32_t fd;
	usr_buf_t in, out;
	usr_frame_info_t info;
	usr_buf_t ref;
	uint32_t enc_type;		/* 0 JPEG, 1 H.264, 2 H.265 */
	uint32_t force_keyframe;	/* not in v2.132 */
	uint32_t src_frame_rate;
	uint32_t fps_ratio;		/* num[15:0] den[31:16] */
	unsigned char param[H26X_SET_SIZE];	/* h26x_param_set or the JPEG block */
	int32_t out_bs_length;		/* out (synchronous) */
	int32_t out_slice_type;
	kulong queue_handle;
	kulong p_user_data;
} KAPI_PACKED usr_trigger_enc_t;
KAPI_SIZE(usr_trigger_enc_t, 760, 856);
KAPI_OFFS(usr_trigger_enc_t, info, 132, 180);
KAPI_OFFS(usr_trigger_enc_t, enc_type, 260, 332);
KAPI_OFFS(usr_trigger_enc_t, param, 276, 348);
KAPI_OFFS(usr_trigger_enc_t, queue_handle, 752, 836);

/* USR_PROC_RECV_DATA_ADV_ENC: 152 / 160 bytes */
typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	kulong addr_pa;
	uint32_t bs_info;		/* JPEG: the picture's offset in the buffer */
	uint32_t ddr_id;
	uint32_t bs_len;
	kulong p_user_data;
	uint32_t qp, evbr_state, frame_type, slice_type;
	uint32_t sps_offset, pps_offset, vps_offset, bs_offset, svc_layer_type;
	uint32_t mb[5];			/* H.264: intra 16/8/4, inter, skip */
	uint32_t cu[8];			/* H.265 */
	uint32_t psnr[3];
	uint32_t motion_ratio;
	uint64_t timestamp;
} KAPI_PACKED usr_recv_enc_t;
KAPI_SIZE(usr_recv_enc_t, 152, 160);
KAPI_OFFS(usr_recv_enc_t, qp, 36, 48);
KAPI_OFFS(usr_recv_enc_t, sps_offset, 52, 64);
KAPI_OFFS(usr_recv_enc_t, timestamp, 140, 152);

#define USR_PROC_TRIGGER_ADV_ENCODE	_IOWR('U', 17, usr_trigger_enc_t)
#define USR_PROC_RECV_DATA_ADV_ENC	_IOWR('U', 33, usr_recv_enc_t)

/* VPD_POLL: 56 / 64-byte objects behind a 12 / 16-byte header */
typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id of the dataout's line */
	kulong fd;
	uint32_t event;			/* 1 read */
	uint32_t r_event, r_bs_len, r_extra_len, r_keyframe;
	uint32_t r_ts[2];
	uint32_t reserved;
} vpd_poll_obj_t;
KAPI_SIZE(vpd_poll_obj_t, 56, 64);

typedef struct {
	int32_t timeout_ms;
	uint32_t nr_poll;
	kulong poll_objs;		/* user pointer to vpd_poll_obj_t[nr_poll] */
} vpd_poll_t;
KAPI_SIZE(vpd_poll_t, 12, 16);

/*
 * A dataout bitstream's description: v2.133 192 bytes (a 16-word head:
 * extra va / length, DDR id, va, pa, length, a second part's va / pa /
 * length where the buffer wrapped, new_bs, codec, slice type, ref frame,
 * reserved, checksum, reserved), v2.136 200 bytes (another head, the
 * physical address with the DDR id in [3:0] at 48). v2.132 (168 bytes) has
 * the v2.133 head without DDR id, pa, the second part and the last word.
 * From the time stamp on alike.
 */
typedef struct {
#if KAPI_LP64
	kulong extra_va;
	uint32_t extra_len;
	uint32_t ddr_id;
	kulong bs_va;
	uint32_t bs_len;
	uint32_t new_bs;
	uint32_t codec;
	uint32_t bitstream_type;	/* slice type */
	uint32_t ref_frame;
	uint32_t reserved11;
	kulong bs_pa;
	uint32_t checksum;
	uint32_t reserved15;
#else
	uint32_t extra_va;
	uint32_t extra_len;
	uint32_t ddr_id;
	uint32_t bs_va;
	uint32_t bs_pa;
	uint32_t bs_len;
	uint32_t bs2_va;
	uint32_t bs2_pa;
	uint32_t bs2_len;
	uint32_t new_bs;
	uint32_t codec;
	uint32_t bitstream_type;
	uint32_t ref_frame;
	uint32_t reserved13;
	uint32_t checksum;
	uint32_t reserved15;
#endif
	uint32_t timestamp[2];
	uint32_t slice_offset[4];
	uint32_t sps_offset, pps_offset, vps_offset, bs_offset, svc_layer_type;
	uint32_t mb[5];
	uint32_t cu[8];
	uint32_t psnr[3];
	uint32_t qp, evbr_state, motion_ratio;
	kulong priv;
	kulong reserved;
} vpd_dout_bs_t;
KAPI_SIZE(vpd_dout_bs_t, 192, 200);
KAPI_OFFS(vpd_dout_bs_t, timestamp, 64, 64);
KAPI_OFFS(vpd_dout_bs_t, sps_offset, 88, 88);
KAPI_OFFS(vpd_dout_bs_t, motion_ratio, 180, 180);

/* VPD_GET_COPY_MULTI_DOUT: one dataout's next bitstream, copied (256 / 280 bytes; v2.132 232) */
typedef struct {
	vpd_channel_fd_t channel_fd;	/* line_idx, id in */
	vpd_dout_bs_t bs;		/* out */
	uint32_t bs_buf_len;		/* in: the room; -2: out, the size needed in bs.bs_len */
	kulong bs_buf;			/* user pointer */
	uint32_t extra_buf_len;
	kulong extra_buf;
	uint32_t reserved1;
	int32_t retval;			/* 0, -1 no dataout, -2 bs_buf too small, -4 none */
	int32_t priv;
	uint32_t reserved[4];
} KAPI_PACKED vpd_dout_t;
KAPI_SIZE(vpd_dout_t, 256, 280);
KAPI_OFFS(vpd_dout_t, bs_buf_len, 212, 224);
KAPI_OFFS(vpd_dout_t, retval, 232, 252);

typedef struct {
	int32_t user_private[KAPI_W(56, 60)];	/* gmlib's */
	vpd_dout_t dout;
} vpd_multi_dout_t;
KAPI_SIZE(vpd_multi_dout_t, 480, 520);	/* v2.132: 456 */

typedef struct {
	uint32_t nr_bs;
	kulong multi_bs;		/* user pointer to vpd_multi_dout_t[nr_bs] */
} vpd_get_copy_multi_bs_t;
KAPI_SIZE(vpd_get_copy_multi_bs_t, 8, 16);

/*
 * VPD_PULL_OUT_BUFFER: the next bitstream of a dataout, by address, until
 * VPD_RELEASE_OUT_BUFFER (with the dout part). The numbers carry the VG
 * buffer's size (256 / 280; v2.132 248); the kernel reads and writes 520 /
 * 544 bytes (v2.132 456: the shorter description, no second part, no
 * reserved words before the dout).
 */
typedef struct {
	vpd_channel_fd_t channel_fd;
	uint32_t reserved1[KAPI_W(7, 8)];
	unsigned char bs[184];		/* out: vpd_dout_bs_t to motion_ratio, addresses 0 */
	uint32_t ddr_id;
#if KAPI_LP64
	uint32_t reserved3;
#endif
	kulong bs_pa;
	uint32_t bs_len;
#if !KAPI_LP64
	uint32_t bs2_pa;		/* v2.133: the rest, where the buffer wrapped */
	uint32_t bs2_len;
#endif
	int32_t timeout_ms;
#if !KAPI_LP64
	uint32_t reserved2[2];
#endif
	vpd_dout_t dout;
} KAPI_PACKED vpd_pull_t;
KAPI_SIZE(vpd_pull_t, 520, 544);
KAPI_OFFS(vpd_pull_t, bs, 48, 56);
KAPI_OFFS(vpd_pull_t, ddr_id, 232, 240);
KAPI_OFFS(vpd_pull_t, timeout_ms, 252, 260);
KAPI_OFFS(vpd_pull_t, dout, 264, 264);

#define VPD_POLL		_IOWR('V', 3, vpd_poll_t)
#define VPD_GET_COPY_MULTI_DOUT	_IOWR('V', 4, vpd_get_copy_multi_bs_t)
#define VPD_REQUEST_KEYFRAME	_IOW('V', 20, vpd_channel_fd_t)
#define VPD_PULL_OUT_BUFFER	_IOWR('V', 24, vpd_vg_buffer_t)
#define VPD_RELEASE_OUT_BUFFER	_IOWR('V', 25, vpd_vg_buffer_t)

/* ------------------------------------------------------------------ */
/* audio: /dev/kflow_audioio, the vpd's audio entities and triggers    */
/*
 * /dev/kflow_audioio ('a', every command _IOWR): a device is named by
 * {is_tx, chip, dev} (dev: the kflow's record or playback device, the
 * platform information's audio entry). Same layouts AArch32 / AArch64.
 */
typedef struct {
	uint32_t in_align, out_align;	/* bytes */
} kflow_au_hw_spec_t;
KAPI_SIZE(kflow_au_hw_spec_t, 8, 8);

typedef struct {
	uint32_t is_tx, chip, dev;
	uint32_t sample_rate;		/* 0: unchanged (SET) */
	uint32_t sample_size;		/* bits */
	uint32_t channel_type;		/* 1 mono, 2 stereo */
	uint32_t minor;
	uint32_t target_rate;		/* the rate the user wants (resampling) */
} kflow_au_basic_t;
KAPI_SIZE(kflow_au_basic_t, 32, 32);

typedef struct {
	uint32_t is_tx, chip, dev;
	uint32_t volume;		/* 0..100 */
} kflow_au_volume_t;
KAPI_SIZE(kflow_au_volume_t, 16, 16);

typedef struct {
	uint32_t rx_chip, rx_dev, rx_ch;
	uint32_t tx_chip, tx_dev;
	uint32_t enable;
} kflow_au_livesound_t;
KAPI_SIZE(kflow_au_livesound_t, 24, 24);

#define KFLOW_AUDIOIO_IOC_FD_OPEN	_IOWR('a', 1, uint32_t)
#define KFLOW_AUDIOIO_IOC_FD_CLOSE	_IOWR('a', 2, uint32_t)
#define KFLOW_AUDIOIO_IOC_HW_SPEC_INFO	_IOWR('a', 3, kflow_au_hw_spec_t)
#define KFLOW_AUDIOIO_IOC_SET_VOLUME	_IOWR('a', 20, kflow_au_volume_t)
#define KFLOW_AUDIOIO_IOC_LIVESOUND	_IOWR('a', 21, kflow_au_livesound_t)
#define KFLOW_AUDIOIO_IOC_GET_BASIC	_IOWR('a', 22, kflow_au_basic_t)
#define KFLOW_AUDIOIO_IOC_SET_BASIC	_IOWR('a', 23, kflow_au_basic_t)

/*
 * The platform information's audio part (vpd_sys_info_t.rest): 10 record
 * ("grab") entries of 80 bytes, then 10 playback ("render") entries of 76.
 * Word 0 of an entry: id [9:0] (0x3ff: unused), chip [13:10], the kflow
 * device [17:14], [19:18] set for a multi-channel (TDM) record device. A
 * grab entry then has the kdrv engine, the looped-back playback engine,
 * rate, bits, channels (1 mono, 2 stereo) and the TDM channel count; a
 * render entry the engine, rate, bits, channels, channel count and a name.
 */
#define VPD_AU_GRAB_OFF		0
#define VPD_AU_GRAB_SIZE	80
#define VPD_AU_RENDER_OFF	800
#define VPD_AU_RENDER_SIZE	76
#define VPD_AU_ENTRIES		10

#define VPD_AU_GRAB_ENTITY	10
#define VPD_AU_RENDER_ENTITY	11
#define VPD_POOL_AU_ENC_GRAB_OUT 31
#define VPD_POOL_AU_DEC_RENDER_IN 32

/* the audio record entity (au_grab, em 0x81): 1592 bytes */
#define VPD_AU_MAX_PCH		65
typedef struct {
	uint32_t au_group_no;
	uint32_t sample_rate, sample_bits, tracks;
	uint32_t ch_bmp, ch_bmp2;
	uint32_t frame_samples;
	int32_t pch_count;
	struct {
		uint32_t pch, vch, enc_type, bitrate, buf_offset, buf_size;
	} pch_param[VPD_AU_MAX_PCH];
} vpd_au_grab_entity_t;
KAPI_SIZE(vpd_au_grab_entity_t, 1592, 1592);

/* the audio playback entity (au_render, em 0x80): 40 bytes */
typedef struct {
	uint32_t src_vch;
	uint32_t ch_bmp, ch_bmp2;
	uint32_t resample_ratio;	/* 100 */
	uint32_t encode_type;
	int32_t block_size;
	int32_t sync_with_lcd_vch;
	int32_t sample_rate, sample_bits;
	uint32_t tracks;
} vpd_au_render_entity_t;
KAPI_SIZE(vpd_au_render_entity_t, 40, 40);

/*
 * USR_PROC_TRIGGER_AU_RENDER: one buffer of PCM played on a playback
 * device; USR_PROC_TRIGGER_AU_GRAB: one buffer recorded (each channel of
 * ch_bmp frame_samples samples, planes one after the other). 104 / 136
 * bytes (v2.132: 96, the buffer description 4 bytes shorter).
 */
typedef struct {
	uint32_t ch_bmp, sample_rate, bit_width, mode, codec_type;
} usr_au_render_param_t;

typedef struct {
	uint32_t ch_bmp, sample_rate, bit_width, mode, codec_type, frame_samples;
} usr_au_grab_param_t;

typedef struct {
	uint32_t fd;
	usr_buf_t in;
	usr_au_render_param_t param;
	kulong queue_handle;
	kulong p_user_data;
	int32_t is_cb_put_queue;
#if !KAPI_LP64
	uint32_t pad;
#endif
} KAPI_PACKED usr_trigger_au_render_t;
KAPI_SIZE(usr_trigger_au_render_t, 104, 136);
KAPI_OFFS(usr_trigger_au_render_t, queue_handle, 88, 112);

typedef struct {
	uint32_t fd;
	usr_buf_t out;
	usr_au_grab_param_t param;
	kulong queue_handle;
	kulong p_user_data;
#if !KAPI_LP64
	uint32_t pad;
#endif
} KAPI_PACKED usr_trigger_au_grab_t;
KAPI_SIZE(usr_trigger_au_grab_t, 104, 136);
KAPI_OFFS(usr_trigger_au_grab_t, queue_handle, 92, 116);

/* USR_PROC_RECV_DATA_AU_GRAB: 280 / 288 bytes */
#define USR_AU_GRAB_MAX_CH	32
typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t timestamp;
	struct {
		uint32_t offset, size;
	} ch[USR_AU_GRAB_MAX_CH];
	kulong p_user_data;
} KAPI_PACKED usr_recv_au_grab_t;
KAPI_SIZE(usr_recv_au_grab_t, 280, 288);

/* USR_PROC_RECV_DATA_AU_RENDER: 24 / 32 bytes */
typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	kulong p_user_data;
} KAPI_PACKED usr_recv_au_render_t;
KAPI_SIZE(usr_recv_au_render_t, 24, 32);

#define USR_PROC_TRIGGER_AU_GRAB	_IOWR('U', 18, usr_trigger_au_grab_t)
#define USR_PROC_RECV_DATA_AU_RENDER	_IOWR('U', 37, usr_recv_au_render_t)
#define USR_PROC_TRIGGER_AU_RENDER	_IOWR('U', 19, usr_trigger_au_render_t)
#define USR_PROC_RECV_DATA_AU_GRAB	_IOWR('U', 36, usr_recv_au_grab_t)

/* ------------------------------------------------------------------ */
/* /dev/kflow_gfx: the SSCA scaler and the AGE 2D engine (hd_gfx)      */

/*
 * Each ioctl carries job_num (1..256) jobs as arrays the kernel reads;
 * addresses in them are physical (the engines'), the arrays' pointers
 * user ones. An array the operation does not use may be 0.
 */
typedef struct {
	unsigned int job_num;
	kulong p_in;			/* gfx_ssca_img_t[job_num] */
	kulong p_out;
} gfx_ssca_ioc_t;
KAPI_SIZE(gfx_ssca_ioc_t, 12, 24);

typedef struct {
	kulong addr[2];			/* Y (or the packed plane), UV of 4:2:0 */
	uint8_t ddr_id;
	uint8_t rsv0;
	uint16_t width;
	uint16_t height;
	uint16_t lofs;			/* line offset, both planes */
	unsigned int fmt;		/* GFX_SSCA_FMT_* */
	unsigned int data_type;		/* 0 full range */
	uint8_t alpha;			/* in: alpha for YUV in, ARGB out; out: alpha threshold */
	uint8_t rsv1[3];
} gfx_ssca_img_t;
KAPI_SIZE(gfx_ssca_img_t, 28, 40);

#define GFX_SSCA_FMT_Y8		0
#define GFX_SSCA_FMT_VYUY	1
#define GFX_SSCA_FMT_UYVY	2
#define GFX_SSCA_FMT_YUYV	3
#define GFX_SSCA_FMT_420_VU	6	/* NV21 */
#define GFX_SSCA_FMT_ARGB8888	7
#define GFX_SSCA_FMT_ARGB1555	8

typedef struct {
	unsigned int job_num;
	kulong p_src1;			/* gfx_age_src1_t[]: copy, rotate */
	kulong p_src2;			/* gfx_age_src2_t[]: copy (blend), rect, line */
	kulong p_blend;			/* gfx_age_blend_t[]: copy */
	kulong p_dst;			/* gfx_age_dst_t[]: all */
} gfx_age_ioc_t;
KAPI_SIZE(gfx_age_ioc_t, 20, 40);

typedef struct {
	uint8_t en;
	uint8_t rsv0[3];
	kulong addr[3];
	uint8_t ddr_id;
	uint8_t rsv1;
	uint16_t width;
	uint16_t height;
	uint16_t lofs[3];
	unsigned int fmt;		/* GFX_AGE_FMT_* */
	unsigned int type;		/* 0 full range */
	unsigned int op;		/* 0 as it is, 1 turned / mirrored */
	unsigned int mode;		/* op 1: 1..7 */
	unsigned int rsv2;
	uint8_t alpha[2];		/* a 1-bit alpha's two values */
	uint8_t rsv3[2];
} gfx_age_src1_t;
KAPI_SIZE(gfx_age_src1_t, 52, 72);

typedef struct {
	uint8_t en;
	uint8_t pat_en;			/* a colour, not a picture */
	uint8_t rsv0[2];
	kulong addr[3];
	uint8_t ddr_id;
	uint8_t rsv1;
	uint16_t width;
	uint16_t height;
	uint16_t lofs[3];
	unsigned int fmt;
	unsigned int type;
	unsigned int mode;		/* 0 one colour (data[0..3]: B G R A) */
	uint8_t data[64];
	uint8_t ext[2];
	uint8_t rsv2[2];
} gfx_age_src2_t;
KAPI_SIZE(gfx_age_src2_t, 108, 128);

typedef struct {
	uint8_t en;
	uint8_t src1_alpha;
	uint8_t rsv0[14];
	unsigned int mode;		/* 2: source 1 over source 2 */
	uint8_t rsv1[12];
	unsigned int type;		/* 0 plain alpha blending */
	uint8_t rsv2[8];
} gfx_age_blend_t;
KAPI_SIZE(gfx_age_blend_t, 44, 44);

typedef struct {
	kulong addr[3];
	uint8_t ddr_id;
	uint8_t rsv0[3];
	unsigned int fmt;
	uint16_t lofs[3];
	uint16_t rsv1;
	unsigned int type;
	uint8_t dith_en;
	uint8_t key[6];
	uint8_t rsv2;
} gfx_age_dst_t;
KAPI_SIZE(gfx_age_dst_t, 40, 56);

/* the engine's pixel formats as user space names them */
#define GFX_AGE_FMT_ARGB8888	0x03040003u
#define GFX_AGE_FMT_ARGB1555	0x05040005u
#define GFX_AGE_FMT_RGBA5551	0x07040007u
#define GFX_AGE_FMT_BGR888	0x09040009u
#define GFX_AGE_FMT_RGB888	0x09440009u
#define GFX_AGE_FMT_R_G_B	0x0c44000cu
#define GFX_AGE_FMT_YUV444	0x10000010u
#define GFX_AGE_FMT_YUV_A	0x10040010u
#define GFX_AGE_FMT_Y_VU_420	0x19100011u
#define GFX_AGE_FMT_Y8		0x21000019u
#define GFX_AGE_FMT_UYVY	0x2400001cu

typedef struct {
	unsigned int max_scale_ratio;
	unsigned int min_w, min_h, max_w, max_h, w_align, h_align;
} gfx_syscaps_t;
KAPI_SIZE(gfx_syscaps_t, 28, 28);

#define IOCTL_GFX_SCA			_IOWR('G', 1, gfx_ssca_ioc_t)
#define IOCTL_GFX_AGE_COPY		_IOWR('G', 2, gfx_age_ioc_t)
#define IOCTL_GFX_AGE_DRAW_RECT		_IOWR('G', 3, gfx_age_ioc_t)
#define IOCTL_GFX_AGE_DRAW_LINE		_IOWR('G', 4, gfx_age_ioc_t)
#define IOCTL_GFX_AGE_ROTATE		_IOWR('G', 5, gfx_age_ioc_t)
#define IOCTL_GFX_GET_SYSCAPS		_IOWR('G', 6, gfx_syscaps_t)

/* ------------------------------------------------------------------ */
/* /dev/kflow_osg: stamps (graphic windows), masks and mosaics, drawn  */
/* by the OSG engine into the pictures of an osg entity (type 0x41)    */

typedef struct {
	uint8_t enable;
	unsigned int osg_idx;
	struct {			/* the graphic */
		uint8_t type;		/* 0 ARGB1555, 1 ARGB8888, 2/3/4 1/2/4-bit palette */
		unsigned int width, height;
		kulong pa_addr;
		unsigned int ddr_id;
	} grap;
	struct {			/* where */
		unsigned int pos_x, pos_y;
		uint8_t bg_alpha, fg_alpha;	/* 0..7 */
		unsigned int align_type;	/* OSG_ALIGN_* */
	} disp;
	struct {			/* colour key */
		unsigned int enable, ref_alpha, pal_sel;
	} ckey;
} osg_window_info_t;
KAPI_SIZE(osg_window_info_t, 56, 72);
KAPI_OFFS(osg_window_info_t, disp, 0x1c, 0x28);

typedef struct {
	unsigned int fd;		/* the osg entity: 0x41 << 24 | chip << 20 | minor */
	int num;
	kulong p_win;			/* osg_window_info_t[num] */
} osg_multi_window_t;
KAPI_SIZE(osg_multi_window_t, 12, 16);

typedef struct {
	uint8_t enable;
	uint8_t mosaic_en;
	uint8_t rsv0[2];
	unsigned int mask_idx;
	unsigned int pos[4][2];		/* top left, top right, bottom right, bottom left: x, y */
	unsigned int align_type;
	unsigned int alpha;		/* 0..255 */
	uint8_t line_hit_opt;		/* 1: hollow */
	uint8_t pal_sel;		/* mask palette entry */
	uint8_t border;			/* 0..3: 2/4/6/8 pixels */
	uint8_t blk_w, blk_h;		/* mosaic blocks: 8, 16, 32, 64 */
	uint8_t rsv1[3];
} osg_mask_win_t;
KAPI_SIZE(osg_mask_win_t, 56, 56);

typedef struct {
	unsigned int fd;
	int num;
	kulong p_win;			/* osg_mask_win_t[num] */
} osg_multi_mask_t;
KAPI_SIZE(osg_multi_mask_t, 12, 16);

typedef struct {
	int v[16][4];			/* graphic: a r g b; mask: y0 y1 cb cr */
} osg_table_t;
KAPI_SIZE(osg_table_t, 256, 256);

#define OSG_ALIGN_TOP_LEFT		0
#define OSG_ALIGN_TOP_CENTER		1
#define OSG_ALIGN_TOP_RIGHT		2
#define OSG_ALIGN_BOTTOM_LEFT		3
#define OSG_ALIGN_BOTTOM_CENTER		4
#define OSG_ALIGN_BOTTOM_RIGHT		5
#define OSG_ALIGN_CENTER		6

#define IOCTL_OSG_SET_MULTI_WINDOW	_IOWR('K', 2, osg_multi_window_t)
#define IOCTL_OSG_SET_MULTI_MASK	_IOWR('K', 3, osg_multi_mask_t)
#define IOCTL_OSG_SET_GRAPH_PALETTE	_IOWR('K', 4, osg_table_t)
#define IOCTL_OSG_SET_MASK_PALETTE	_IOWR('K', 6, osg_table_t)
#define IOCTL_OSG_GET_GRAPH_PALETTE	_IOWR('K', 104, osg_table_t)
#define IOCTL_OSG_GET_MASK_PALETTE	_IOWR('K', 106, osg_table_t)

/* the OSG user trigger: the windows of the fd's channel drawn into the picture, in place */
typedef struct {
	uint32_t fd;
	usr_buf_t in;
	usr_frame_info_t info;
	uint32_t direction;		/* 0 */
	kulong queue_handle;
	kulong p_user_data;
} KAPI_PACKED usr_trigger_osg_t;
KAPI_SIZE(usr_trigger_osg_t, 144, 176);	/* v2.132: the same size, the fields from info on 4 bytes earlier */
KAPI_OFFS(usr_trigger_osg_t, direction, 132, 156);

typedef struct {
	kulong queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	kulong addr_pa;
	int32_t status;			/* 1: done */
	kulong p_user_data;
} KAPI_PACKED usr_recv_osg_t;
KAPI_SIZE(usr_recv_osg_t, 24, 40);

#define USR_PROC_TRIGGER_OSG		_IOWR('U', 15, usr_trigger_osg_t)
#define USR_PROC_RECV_DATA_OSG		_IOWR('U', 35, usr_recv_osg_t)

/* /dev/kflow_vpe: a videoproc output's privacy masks (VPE mask windows 0..7) */
typedef struct {
	int32_t fd;			/* the vpe entity: 0x40 << 24 | chip << 20 | minor */
	int32_t mask_idx;
	int32_t enable;
	int32_t mask_area;		/* 0 inside, 1 outside, 2 the line */
	int32_t point[4][2];
} vpe_mask_win_t;
KAPI_SIZE(vpe_mask_win_t, 48, 48);

typedef struct {
	int32_t fd, mask_idx, mosaic_en, alpha, pal_sel;
} vpe_mask_param_t;
KAPI_SIZE(vpe_mask_param_t, 20, 20);

typedef struct {
	int32_t fd, blk_w, blk_h;
} vpe_mask_mosaic_t;

/* the numbers encode a pointer-sized argument; the structure is behind it */
#define VPE_IOC_GET_MASK_WIN_INFO	_IOWR('v', 201, kulong)
#define VPE_IOC_SET_MASK_WIN_INFO	_IOW('v', 201, kulong)
#define VPE_IOC_GET_MASK_PARAM_INFO	_IOWR('v', 202, kulong)
#define VPE_IOC_SET_MASK_PARAM_INFO	_IOW('v', 202, kulong)
#define VPE_IOC_SET_MASK_MOSAIC_SIZE	_IOW('v', 204, kulong)

/* /dev/kflow_vpe: pattern images (five, global: no fd), a vpe's pattern selection */
typedef struct {
	uint32_t index;			/* 0..4 */
	uint32_t type;			/* vpd buffer type */
	uint32_t ddr_id;
	uint32_t buf_addr;
	uint32_t buf_size;
	uint16_t width, height;
} vpe_pat_img_t;
KAPI_SIZE(vpe_pat_img_t, 24, 24);

#define VPE_PATTERN_SEL_OFF	0xffffffffu
typedef struct {
	int32_t fd;			/* the vpe entity */
	uint32_t index;			/* 0..4, or VPE_PATTERN_SEL_OFF */
	uint8_t x, y, w, h;		/* percent of the output window */
	uint16_t bg_color_sel;
	uint16_t pad;
	uint32_t crop_en;		/* HD_VIDEOPROC_PATTERN_CROP_ENABLE: crop_* below */
	uint16_t crop_x, crop_y, crop_w, crop_h;
} vpe_pat_sel_t;
KAPI_SIZE(vpe_pat_sel_t, 28, 28);

/* a vpe's scaling work buffer (scaling down beyond 8 times), its UV swap */
typedef struct {
	int32_t fd;
	uint32_t ddr_id;
	uint32_t pbuf_addr;
	uint32_t pbuf_size;
} vpe_sca_buf_t;
KAPI_SIZE(vpe_sca_buf_t, 16, 16);

typedef struct {
	int32_t fd;
	int32_t uv_swap;
} vpe_uv_swap_t;

/* the engine's limits for a source / destination format pair (GET_HW_SPEC_INFO) */
typedef struct {
	uint32_t feature;		/* in: 1 rotated by 90 / 270 */
	uint32_t src_fmt, dst_fmt;	/* in: vpd buffer types */
	uint16_t src_min_w, src_min_h, src_max_w, src_max_h;
	uint8_t src_align[6];		/* bg w h, x y w h */
	uint16_t dst_min_w, dst_min_h, dst_max_w, dst_max_h;
	uint8_t dst_align[10];		/* bg w h, hole x y w h, x y w h */
	uint8_t src_valid, dst_valid, reserved[2];
} vpe_hw_info_t;
KAPI_SIZE(vpe_hw_info_t, 48, 48);

#define VPE_IOC_SET_SCA_WK_BUF		_IOW('v', 180, kulong)
#define VPE_IOC_GET_SCA_WK_BUF		_IOWR('v', 180, kulong)
#define VPE_IOC_SET_SCA_UV_SWAP		_IOW('v', 182, kulong)
#define VPE_IOC_SET_PATTERN_IMAGE	_IOW('v', 207, kulong)
#define VPE_IOC_GET_PATTERN_IMAGE	_IOWR('v', 207, kulong)
#define VPE_IOC_SET_PATTERN_SEL		_IOW('v', 208, kulong)
#define VPE_IOC_GET_PATTERN_SEL		_IOWR('v', 208, kulong)
#define VPE_IOC_GET_HW_SPEC_INFO	_IOWR('v', 219, vpe_hw_info_t)

/* /dev/videoenc: the H.26x encoder's own OSD (stamps) and masks, a channel's (its em fd) */
typedef struct {
	uint32_t fd;
	uint8_t osg_idx, enable;
	struct {
		uint8_t type;		/* 0 ARGB1555, 1 ARGB8888, 2 ARGB4444, 3 RGB565, 4..6 1/2/4-bit */
		uint32_t width, height, pa_addr;
		uint16_t line_offset;
	} grap;
	struct {
		uint8_t mode;		/* 0 OSD */
		uint32_t pos_x, pos_y;
		uint8_t bg_alpha, fg_alpha;	/* 0..7 */
	} disp;
	struct {
		uint8_t enable, blk_w, blk_h;
	} gcac;
} venc_osg_win_t;
KAPI_SIZE(venc_osg_win_t, 48, 48);
KAPI_OFFS(venc_osg_win_t, disp, 28, 28);

typedef struct {
	uint32_t fd;
	uint8_t mask_idx, enable, mosaic_en, line_hit_opt;	/* line_hit_opt: 0 inside, 1 outside, 2 the border */
	uint32_t alpha;
	uint32_t pos[4][2];
	uint8_t pal_sel;
} venc_mask_win_t;
KAPI_SIZE(venc_mask_win_t, 48, 48);

typedef struct {
	uint32_t fd;
	uint8_t pal_y[8], pal_cb[8], pal_cr[8];
} venc_mask_pal_t;
KAPI_SIZE(venc_mask_pal_t, 28, 28);

typedef struct {
	uint32_t fd;
	uint8_t blk_w, blk_h;
} venc_mosaic_t;
KAPI_SIZE(venc_mosaic_t, 8, 8);

#define H26X_ENC_IOC_SET_MASK_WIN	_IOW('e', 120, venc_mask_win_t)
#define H26X_ENC_IOC_SET_MASK_PAL	_IOW('e', 121, venc_mask_pal_t)
#define H26X_ENC_IOC_GET_MASK_PAL	_IOWR('e', 121, venc_mask_pal_t)
#define H26X_ENC_IOC_SET_MASK_MOSAIC	_IOW('e', 122, venc_mosaic_t)
#define H26X_ENC_IOC_SET_OSG_WIN	_IOW('e', 131, venc_osg_win_t)
#define JPEG_ENC_IOC_SET_OSG_WIN	_IOW('e', 150, venc_osg_win_t)

#endif
