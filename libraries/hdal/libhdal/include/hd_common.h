/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: library start-up, the video memory pools and memory helpers.
 *
 * hd_common_init() must come first; hd_common_mem_init() then lays the
 * fixed pools (a list of block size x count per pool type and DDR) over the
 * media memory the kernel reserved ("hdal-memory"). Units take their
 * buffers from those pools; applications take blocks with
 * hd_common_mem_get_block() and map them with hd_common_mem_mmap().
 */
#ifndef _HD_COMMON_H_
#define _HD_COMMON_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Chip count in hd_common_init()'s configuration (count - 1). */
#define HD_CHIP_COUNT_1	0
#define HD_CHIP_COUNT_2	1
#define HD_CHIP_COUNT_3	2
#define HD_CHIP_COUNT_4	3
#define HD_CHIP_COUNT_5	4
#define HD_CHIP_COUNT_6	5
#define HD_CHIP_COUNT_7	6
#define HD_CHIP_COUNT_8	7

typedef enum _HD_COMMON_DRAM_SIZE {
	HD_COMMON_DRAM_SIZE_16MB,
	HD_COMMON_DRAM_SIZE_32MB,
	HD_COMMON_DRAM_SIZE_64MB,
	HD_COMMON_DRAM_SIZE_128MB,
	HD_COMMON_DRAM_SIZE_256MB,
	HD_COMMON_DRAM_SIZE_384MB,
	HD_COMMON_DRAM_SIZE_512MB,
	HD_COMMON_DRAM_SIZE_768MB,
	HD_COMMON_DRAM_SIZE_1024MB,
	HD_COMMON_DRAM_SIZE_1280MB,
	HD_COMMON_DRAM_SIZE_1536MB,
	HD_COMMON_DRAM_SIZE_1792MB,
	HD_COMMON_DRAM_SIZE_2048MB,
	HD_COMMON_DRAM_SIZE_3072MB,
	HD_COMMON_DRAM_SIZE_4096MB,
	HD_COMMON_DRAM_SIZE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_DRAM_SIZE)
} HD_COMMON_DRAM_SIZE;

typedef enum _HD_COMMON_VIDEO_IN_TYPE {
	HD_COMMON_VIDEO_IN_NONE = 0x00,
	HD_COMMON_VIDEO_IN_BT656_1MUX,
	HD_COMMON_VIDEO_IN_BT656_2MUX,
	HD_COMMON_VIDEO_IN_BT656_4MUX,
	HD_COMMON_VIDEO_IN_BT1120,
	HD_COMMON_VIDEO_IN_MIPI_CSI,
	HD_COMMON_VIDEO_IN_LVDS,
	HD_COMMON_VIDEO_IN_SLVS_EC,
	HD_COMMON_VIDEO_IN_P_RAW,
	HD_COMMON_VIDEO_IN_P_AHD,
	HD_COMMON_VIDEO_IN_MIPI_VX1,
	HD_COMMON_VIDEO_IN_P_RAW_VX1,
	HD_COMMON_VIDEO_IN_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_VIDEO_IN_TYPE)
} HD_COMMON_VIDEO_IN_TYPE;

/* Display interface of a videoout device (HD_VIDEOOUT_MODE.output_type). */
typedef enum _HD_COMMON_VIDEO_OUT_TYPE {
	HD_COMMON_VIDEO_OUT_TYPE_NONE = 0x00,
	HD_COMMON_VIDEO_OUT_RGB888,
	HD_COMMON_VIDEO_OUT_MIPI_DSI,
	HD_COMMON_VIDEO_OUT_HDMI,
	HD_COMMON_VIDEO_OUT_VGA,
	HD_COMMON_VIDEO_OUT_CVBS,
	HD_COMMON_VIDEO_OUT_LVDS_,
	HD_COMMON_VIDEO_OUT_SLVS_EC,
	HD_COMMON_VIDEO_OUT_LCD,
	HD_COMMON_VIDEO_OUT_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_VIDEO_OUT_TYPE)
} HD_COMMON_VIDEO_OUT_TYPE;

typedef enum _HD_COMMON_AUDIO_IN_TYPE {
	HD_COMMON_AUDIO_IN_NULL = 0x00,
	HD_COMMON_AUDIO_IN_AUIN,
	HD_COMMON_AUDIO_IN_I2S,
	HD_COMMON_AUDIO_IN_I2S_MASTER,
	HD_COMMON_AUDIO_IN_I2S_SLAVE,
	HD_COMMON_AUDIO_IN_SPDIF,
	HD_COMMON_AUDIO_IN_SIF,
	HD_COMMON_AUDIO_IN_VIF,
	HD_COMMON_AUDIO_IN_DECODER,
	HD_COMMON_AUDIO_IN_HDMI,
	HD_COMMON_AUDIO_IN_AUX,
	HD_COMMON_AUDIO_IN_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_AUDIO_IN_TYPE)
} HD_COMMON_AUDIO_IN_TYPE;

typedef enum _HD_COMMON_AUDIO_OUT_TYPE {
	HD_COMMON_AUDIO_OUT_NULL,
	HD_COMMON_AUDIO_OUT_I2S_TX,
	HD_COMMON_AUDIO_OUT_I2S_DAC,
	HD_COMMON_AUDIO_OUT_I2S_HP,
	HD_COMMON_AUDIO_OUT_SPDIF,
	HD_COMMON_AUDIO_OUT_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_AUDIO_OUT_TYPE)
} HD_COMMON_AUDIO_OUT_TYPE;

/* Multi-chip (PCIe) ids; NA51103 boards have one chip. */
typedef enum _HD_COMMON_PCIE_CHIP {
	COMMON_PCIE_CHIP_RC,
	COMMON_PCIE_CHIP_EP0,
	COMMON_PCIE_CHIP_EP1,
	COMMON_PCIE_CHIP_EP2,
	COMMON_PCIE_CHIP_EP3,
	COMMON_PCIE_CHIP_EP4,
	COMMON_PCIE_CHIP_EP5,
	COMMON_PCIE_CHIP_EP6,
	COMMON_PCIE_CHIP_EP7,
	COMMON_PCIE_CHIP_EP8,
	COMMON_PCIE_CHIP_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_PCIE_CHIP)
} HD_COMMON_PCIE_CHIP;

typedef enum _HD_COMMON_PCIE_PARAM_ID {
	COMMON_PCIE_PARAM_GET_READ_MAX,
	COMMON_PCIE_PARAM_GET_WRITE_MAX,
	COMMON_PCIE_PARAM_SET_BUF_CONTIGUOUS,
	COMMON_PCIE_PARAM_SET_MEMSHARE,
	COMMON_PCIE_PARAM_SET_INTERRUPT_FIRE,
	COMMON_PCIE_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_PCIE_PARAM_ID)
} HD_COMMON_PCIE_PARAM_ID;

#define HD_COMMON_MEM_MAX_POOL_NUM	128
#define HD_COMMON_MEM_SHARED_POOL_NUM	1
#define HD_COMMON_MEM_MAX_MMAP_NUM	1024

/* A memory block handle; HD_COMMON_MEM_VB_INVALID_BLK on failure. */
typedef UINTPTR HD_COMMON_MEM_VB_BLK;
#define HD_COMMON_MEM_VB_INVALID_BLK	((HD_COMMON_MEM_VB_BLK)-1)

/*
 * Pool types. 1..36 are the pools units take buffers from (display input,
 * capture output, encoder input/output, decoder in/out, audio, ...);
 * 100 on are pools for user blocks and special memories.
 */
typedef enum _HD_COMMON_MEM_POOL_TYPE {
	HD_COMMON_MEM_COMMON_POOL = 1,
	HD_COMMON_MEM_DISP0_IN_POOL,
	HD_COMMON_MEM_DISP1_IN_POOL,
	HD_COMMON_MEM_DISP2_IN_POOL,
	HD_COMMON_MEM_DISP3_IN_POOL,
	HD_COMMON_MEM_DISP4_IN_POOL,
	HD_COMMON_MEM_DISP5_IN_POOL,
	HD_COMMON_MEM_DISP0_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP1_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP2_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP3_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP4_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP5_CAP_OUT_POOL,
	HD_COMMON_MEM_DISP0_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP1_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP2_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP3_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP4_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP5_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_DISP0_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP1_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP2_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP3_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP4_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP5_ENC_OUT_POOL,
	HD_COMMON_MEM_DISP_DEC_IN_POOL,
	HD_COMMON_MEM_DISP_DEC_OUT_POOL,
	HD_COMMON_MEM_DISP_DEC_OUT_RATIO_POOL,
	HD_COMMON_MEM_ENC_CAP_OUT_POOL,
	HD_COMMON_MEM_ENC_SCL_OUT_POOL,
	HD_COMMON_MEM_ENC_OUT_POOL,
	HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL,
	HD_COMMON_MEM_AU_DEC_AU_RENDER_IN_POOL,
	HD_COMMON_MEM_ENC_REF_POOL,
	HD_COMMON_MEM_DEC_TILE_POOL,
	HD_COMMON_MEM_FLOW_MD_POOL,
	HD_COMMON_MEM_USER_BLK,
	HD_COMMON_MEM_USER_POOL_BEGIN = 100,
	HD_COMMON_MEM_GLOBAL_MD_POOL,
	HD_COMMON_MEM_TMNR_MOTION_POOL,
	HD_COMMON_MEM_OSG_POOL,
	HD_COMMON_MEM_GFX_POOL,
	HD_COMMON_MEM_DSP_POOL,
	HD_COMMON_MEM_CNN_POOL,
	HD_COMMON_MEM_DISP0_FB_POOL,
	HD_COMMON_MEM_DISP1_FB_POOL,
	HD_COMMON_MEM_DISP2_FB_POOL,
	HD_COMMON_MEM_DISP3_FB_POOL,
	HD_COMMON_MEM_DISP4_FB_POOL,
	HD_COMMON_MEM_DISP5_FB_POOL,
	HD_COMMON_MEM_USER_DEFINIED_POOL,
	ENUM_DUMMY4WORD(HD_COMMON_MEM_POOL_TYPE)
} HD_COMMON_MEM_POOL_TYPE;

typedef enum {
	DDR_ID_SYSTEM = 0,
	DDR_ID0 = DDR_ID_SYSTEM,
	DDR_ID1 = 1,
	DDR_ID2 = 2,
	DDR_ID3 = 3,
	DDR_ID4 = 4,
	DDR_ID5 = 5,
	DDR_ID6 = 6,
	DDR_ID7 = 7,
	DDR_ID_MAX,
} HD_COMMON_MEM_DDR_ID;

/* One fixed pool: blk_cnt blocks of blk_size bytes on DDR ddr_id. */
typedef struct _HD_COMMON_MEM_POOL_INFO {
	HD_COMMON_MEM_DDR_ID ddr_id;
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 blk_size;
	UINT32 blk_cnt;
	UINTPTR start_addr;		/* 0: placed by the kernel */
	HD_COMMON_MEM_POOL_TYPE shared_pool[HD_COMMON_MEM_SHARED_POOL_NUM];
} HD_COMMON_MEM_POOL_INFO;

/* The pool list; it ends at the first entry with blk_size or type 0. */
typedef struct _HD_COMMON_MEM_CONFIG {
	HD_COMMON_MEM_POOL_INFO pool_info[HD_COMMON_MEM_MAX_POOL_NUM];
} HD_COMMON_MEM_INIT_CONFIG;

/* HD_COMMON_MEM_PARAM_VIRT_INFO: the physical address behind va. */
typedef struct _HD_COMMON_MEM_VIRT_INFO {
	const void *va;		/* [in] */
	UINTPTR pa;		/* [out] */
	BOOL cached;		/* [out] */
} HD_COMMON_MEM_VIRT_INFO;

typedef enum {
	HD_COMMON_MEM_MEM_TYPE_CACHE = 0,
	HD_COMMON_MEM_MEM_TYPE_NONCACHE = 1,
	HD_COMMON_MEM_MEM_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_MEM_MEM_TYPE)
} HD_COMMON_MEM_MEM_TYPE;

typedef enum _HD_COMMON_MEM_PARAM_ID {
	HD_COMMON_MEM_PARAM_INIT_CONFIG,	/* HD_COMMON_MEM_INIT_CONFIG */
	HD_COMMON_MEM_PARAM_POOL_CONFIG,	/* HD_COMMON_MEM_POOL_INFO (by type, ddr) */
	HD_COMMON_MEM_PARAM_VIRT_INFO,		/* HD_COMMON_MEM_VIRT_INFO */
	HD_COMMON_MEM_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_COMMON_MEM_PARAM_ID)
} HD_COMMON_MEM_PARAM_ID;

/* ---- start-up ---- */
HD_RESULT hd_common_init(UINT32 sys_config_type);
HD_RESULT hd_common_uninit(void);

/* ---- memory ---- */
HD_RESULT hd_common_mem_init(HD_COMMON_MEM_INIT_CONFIG *p_mem_config);
/* Bytes needed for a frame/bitstream described by an HDAL descriptor. */
UINT32 hd_common_mem_calc_buf_size(void *p_hd_data);
/* Map physical memory (page aligned) into this process. NULL on error. */
void *hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE mem_type, UINTPTR phy_addr, UINT32 size);
HD_RESULT hd_common_mem_munmap(void *virt_addr, unsigned int size);
HD_RESULT hd_common_mem_flush_cache(void *virt_addr, unsigned int size);
HD_COMMON_MEM_VB_BLK hd_common_mem_get_block(HD_COMMON_MEM_POOL_TYPE pool_type, UINT32 blk_size,
					     HD_COMMON_MEM_DDR_ID ddr);
HD_RESULT hd_common_mem_release_block(HD_COMMON_MEM_VB_BLK blk);
UINTPTR hd_common_mem_blk2pa(HD_COMMON_MEM_VB_BLK blk);
/* Contiguous memory outside the pools, named for /proc; cached mapping. */
HD_RESULT hd_common_mem_alloc(CHAR *name, UINTPTR *phy_addr, void **virt_addr, UINT32 size,
			      HD_COMMON_MEM_DDR_ID ddr);
HD_RESULT hd_common_mem_free(UINTPTR phy_addr, void *virt_addr);
HD_RESULT hd_common_mem_get(HD_COMMON_MEM_PARAM_ID id, VOID *p_param);
HD_RESULT hd_common_dmacopy(HD_COMMON_MEM_DDR_ID src_ddr, UINTPTR src_phy_addr,
			    HD_COMMON_MEM_DDR_ID dst_ddr, UINTPTR dst_phy_addr, UINT32 len);
HD_RESULT hd_common_mem_uninit(void);

/* ---- multi-chip ---- */
HD_RESULT hd_common_pcie_init(void);
HD_RESULT hd_common_pcie_open(char *name, HD_COMMON_PCIE_CHIP chip_id, int chan_id, int mode);
HD_RESULT hd_common_pcie_close(HD_COMMON_PCIE_CHIP chip_id, int chan_id);
INT hd_common_pcie_get_chip_num(VOID);
HD_RESULT hd_common_pcie_get(HD_COMMON_PCIE_CHIP chip_id, int chan_id, HD_COMMON_PCIE_PARAM_ID id, void *parm);
HD_RESULT hd_common_pcie_set(HD_COMMON_PCIE_CHIP chip_id, int chan_id, HD_COMMON_PCIE_PARAM_ID id, void *parm);
int hd_common_pcie_recv(HD_COMMON_PCIE_CHIP chip_id, int chan_id, unsigned char *pbuf, unsigned int len);
int hd_common_pcie_send(HD_COMMON_PCIE_CHIP chip_id, int chan_id, unsigned char *pbuf, unsigned int len);
HD_RESULT hd_common_pcie_uninit(void);

/*
 * ---- NA51103 ----
 * What Novatek's NA51103 library has beyond the NA51068 API (no
 * hd_common_sysconfig / hd_common_get_sysconfig there: hd_common_init's
 * argument is not used).
 */

/* the direction of a cache operation */
typedef enum _HD_COMMON_MEM_DMA_DIR {
	HD_COMMON_MEM_DMA_BIDIRECTIONAL,	/* clean and invalidate */
	HD_COMMON_MEM_DMA_TO_DEVICE,		/* clean: the CPU wrote, a device reads */
	HD_COMMON_MEM_DMA_FROM_DEVICE,		/* invalidate: a device wrote, the CPU reads */
	ENUM_DUMMY4WORD(HD_COMMON_MEM_DMA_DIR)
} HD_COMMON_MEM_DMA_DIR;
HD_RESULT hd_common_mem_cache_sync(void *virt_addr, unsigned int size, HD_COMMON_MEM_DMA_DIR dir);

/*
 * Processes sharing one HDAL: every process calls hd_common_share_init(1)
 * before hd_common_init; the first lays out the pools and runs the
 * graphs, a later one ("secondary") uses the same pools and devices
 * without setting anything up again (and without releasing the first's
 * graphs, which hd_common_init otherwise takes for those of a dead
 * process). hd_common_init / hd_common_uninit register and unregister the
 * process (add_pid / del_pid); check_pid says whether another process
 * shares (*p_shared 1), get_checkvpd the share flag.
 */
HD_RESULT hd_common_share_init(UINT32 enable);
HD_RESULT hd_common_add_pid(void);
HD_RESULT hd_common_del_pid(void);
HD_RESULT hd_common_check_pid(UINT32 reserved, UINT32 *p_shared);
HD_RESULT hd_common_get_checkvpd(UINT32 *p_flag);

/* a pool's own block layout: blocks of a few sizes (each larger than the one before) */
typedef struct _HD_COMMON_MEM_LAYOUT_ATTR {
	UINT32 size;		/* bytes of a block */
	UINT32 nr;		/* blocks of this size */
	UINT32 range;		/* at most size / 3 */
} HD_COMMON_MEM_LAYOUT_ATTR;

/* a block of a pool in use */
typedef struct _HD_COMMON_MEM_BUF_INFO {
	UINTPTR phy_addr;
	UINT32 buf_size;
} HD_COMMON_MEM_BUF_INFO;

/* the pools of DDR 0; the common pool: HD_OK, nothing done */
HD_RESULT hd_common_pool_layout(HD_COMMON_MEM_POOL_TYPE type, INT32 attr_nr,
				HD_COMMON_MEM_LAYOUT_ATTR *p_attr, UINT32 user_del);
HD_RESULT hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_POOL_TYPE type, INT32 *p_nr,
					  HD_COMMON_MEM_BUF_INFO *p_buf);
/* free bytes of a pool (0 for the common pool, which clear_pool_blk refuses: HD_ERR_SYS) */
HD_RESULT hd_common_get_pool_size(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr, UINT32 *p_size);
/* give back every block (of every pool / of one pool) the processes hold */
HD_RESULT hd_common_clear_all_blk(void);
HD_RESULT hd_common_clear_pool_blk(HD_COMMON_MEM_POOL_TYPE type, HD_COMMON_MEM_DDR_ID ddr);

/* vpd's checks of a user trigger type's buffers (type < 16; in, out: 0 / 1); get: p[0] type, p[1..2] out */
HD_RESULT hd_common_set_chk_trigger_buf(UINT32 type, UINT32 chk_in, UINT32 chk_out);
HD_RESULT hd_common_get_chk_trigger_buf(UINT32 *p);

/*
 * Start batching: single hd_*_start calls are queued and carried out
 * together when max_queue_pathid are queued or start_wait ms (1..499,
 * default 100) after the first.
 */
HD_RESULT hd_common_set_start_wait(UINT32 ms);
HD_RESULT hd_common_get_start_wait(UINT32 *p_ms);
HD_RESULT hd_common_set_max_queue_pathid(UINT32 n);
HD_RESULT hd_common_get_max_queue_pathid(UINT32 *p_n);
HD_RESULT hd_common_get_all_queue_pathid(UINT32 *p_nu, UINT32 *p_list);

/*
 * Extended pool types (what Novatek's libvendor_media registers): a name
 * for a type outside the HDAL's; hd_common_mem_init gives a pool of such a
 * type named HD_COMMON_MEM_ENC_INFO_POOL... to the encoder and leaves any
 * other out. set: HD_ERR_NOT_ALLOW for an HDAL type, HD_ERR_NOT_AVAIL with
 * ten registered; idx: -1 if never registered; remove: HD_ERR_NOT_FOUND
 * (a removed type keeps its slot: idx and remove still find it, as the
 * vendor's).
 */
INT32 common_set_extended_pool(INT32 type, CHAR *name);
INT32 common_get_extended_pool_type_idx(INT32 type);
INT32 common_remove_extended_pool_type(INT32 type);

#ifdef __cplusplus
}
#endif

#endif
