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

#define KAPI_PACKED	__attribute__((packed, aligned(8)))
#define KAPI_LP64	(UINTPTR_MAX > 0xffffffffu)
/* compile-time size check: AArch32 value, AArch64 value */
#define KAPI_SIZE(t, s32, s64) \
	_Static_assert(sizeof(t) == (KAPI_LP64 ? (s64) : (s32)), "size of " #t)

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
	unsigned int cmd;		/* 1: pid (arg0 add/remove, arg3 pid); 4: share flag */
	unsigned int arg[19];
} vpd_hdal_module_info_t;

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
#define VPD_DISP_ENTITY		7
#define VPD_H26X_ENTITY		5
#define VPD_MJPEG_ENTITY	6
#define VPD_DIN_ENTITY		8
#define VPD_DOUT_ENTITY		9
#define VPD_OSG_ENTITY		12

/* entity data sizes of the encoder's entities (data words written one by one) */
#define VPD_H26X_DATA_SIZE	732	/* the h26x_param_set at +0x108 */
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

/* vpd pool types of graph pools */
#define VPD_POOL_DISP_IN(n)	(n)	/* disp0_in .. disp5_in */
#define VPD_POOL_DISP_DEC_IN	24
#define VPD_POOL_DISP_DEC_OUT	25
#define VPD_POOL_DISP_DEC_OUT_RATIO 26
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
 * Bitstreams into datain entities (VPD_PUT_COPY_MULTI_DIN). The entry is the
 * v2.132 one (the vendor library of these boards and Herospeed's both use
 * it; AArch64 v2.136 has the same fields at native width): the library's
 * private words, then what vpd reads.
 */
typedef struct {
	kulong va;
	kulong pa;
	unsigned int size;
	unsigned int used_size;
	unsigned int user_flag;
	int fail_job_count;		/* out */
	unsigned int reserved;
	int time_ofs;			/* out */
	uint64_t timestamp __attribute__((packed, aligned(4)));
	uint64_t ap_timestamp __attribute__((packed, aligned(4)));
	kulong priv;
} __attribute__((packed, aligned(4))) vpd_din_buf_t;
KAPI_SIZE(vpd_din_buf_t, 52, 64);

typedef struct {
	vpd_channel_fd_t channel_fd;
	unsigned int bs_len;
	kulong bs_buf;			/* user pointer: the kernel copies from it */
	unsigned int time_align_by_user;
	int timeout_ms;
	vpd_din_buf_t din_buf;
	unsigned int reserved[10];
} KAPI_PACKED vpd_put_copy_din_t;
KAPI_SIZE(vpd_put_copy_din_t, 128, 152);

typedef struct {
	int lib_private[KAPI_LP64 ? 14 : 12];
	vpd_put_copy_din_t din;
} vpd_multi_din_t;
KAPI_SIZE(vpd_multi_din_t, 176, 208);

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
#define VPD_CLEAR_BLK_BY_POOL	_IOC(_IOC_READ | _IOC_WRITE, 'V', 86, 36)
/* the size field says 16; the kernel writes 8 x 16 bytes (32-bit words) */
#define VPD_GET_HDAL_DDR_INFO	_IOC(_IOC_READ | _IOC_WRITE, 'V', 87, 16)

#endif
