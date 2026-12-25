/* SPDX-License-Identifier: GPL-2.0 */
/*
 * From the Novatek NA51068 HDAL SDK (code/hdal/drivers/k_driver/include/kdrv_videoenc/kdrv_videoenc.h),
 * unchanged: the kdrv API between the encoder/decoder drivers and the
 * kflow modules.  open_kdrv_venc / open_kdrv_jpg implement it, kflow_videoenc
 * and kflow_videodec use it.
 */

/**
 * @file kdrv_videoenc.h
 * @brief type definition of KDRV API.
 * @author ALG2
 * @date in the year 2019
 */

#ifndef __KDRV_VIDEOENC_H__
#define __KDRV_VIDEOENC_H__

#include "kdrv_type.h"

typedef struct {
	INT32 (*callback)(VOID *callback_info, VOID *user_data);
	INT32 (*reserve_buf)(UINT32 phy_addr, int ddr_id);
	INT32 (*free_buf)(UINT32 phy_addr, int ddr_id);
} KDRV_VDOENC_CALLBACK_FUNC;

typedef enum {
	VDOENC_TYPE_H264 = 0,
	VDOENC_TYPE_H265,
} KDRV_VDOENC_TYPE;

typedef enum {
    KDRV_VDOENC_OK = 0,
    KDRV_VDOENC_FAIL = 0xffff
} KDRV_VDOENC_STATUS;

typedef enum {
    KDRV_VODENC_I_SLICE = 0,
    KDRV_VODENC_P_SLICE,
    KDRV_VODENC_KP_SLICE,
} KDRV_VDOENC_SLICE_TYPE;

/*********** video encode ************/
typedef enum {
	KDRV_VDOENC_DAR_DEFAULT,         		///< default video display aspect ratio (the same as encoded image)
	KDRV_VDOENC_DAR_16_9,            		///< 16:9 video display aspect ratio
	KDRV_VDOENC_DAR_MAX,             		///< maximum video display aspect ratio
	ENUM_DUMMY4WORD(KDRV_VDOENC_DAR)
} KDRV_H26XENC_DAR;

typedef enum {
	KDRV_VDOENC_SVC_DISABLE = 0,       		///< disable SVC
	KDRV_VDOENC_SVC_2X,          			///< enable  SVC_2X (SVC layer 1)
	KDRV_VDOENC_SVC_4X,          			///< enable  SVC_2X (SVC layer 2)
	KDRV_VDOENC_SVC_MAX,             		///< SVC setting maximum
	ENUM_DUMMY4WORD(KDRV_VDOENC_SVC)
} KDRV_VDOENC_SVC;

typedef enum {
	KDRV_VDOENC_PROFILE_BASELINE,
	KDRV_VDOENC_PROFILE_MAIN,
	KDRV_VDOENC_PROFILE_HIGH,
	KDRV_VDOENC_PROFILE_MAX,
} KDRV_H26XENC_PROFILE;

typedef enum {
	KDRV_VDOENC_CAVLC = 0,
	KDRV_VDOENC_CABAC,
	ENUM_DUMMY4WORD(KDRV_VDOENC_ENTROPY)
}KDRV_VDOENC_ENTROPY;

/************ rate control ************/
typedef enum {
	VDOENC_RC_MODE_CBR = 1,
	VDOENC_RC_MODE_VBR = 2,
	VDOENC_RC_MODE_FIX_QP = 3,
	VDOENC_RC_MODE_EVBR = 4
} KDRV_VDOENC_RC_MODE;

typedef struct {
	UINT32 enable;				///< [r/w] enable CBR. 0: disable, 1: enable, defulat: 0
	UINT32 static_time;			///< [r/w] Rate control's static time.      default:  0, range: 0~20
	UINT32 byte_rate;			///< [r/w] Byte rate (byte rate per second)
	UINT32 frame_rate;			///< [r/w] Frame rate
	UINT32 gop;					///< [r/w] Gop Size
	UINT32 init_i_qp;			///< [r/w] Rate control's init I qp.        default: 26, range: 0~51
	UINT32 min_i_qp;			///< [r/w] Rate control's min I qp.         default:  1, range: 0~51
	UINT32 max_i_qp;			///< [r/w] Rate control's max I qp.         default: 51, range: 0~51
	UINT32 init_p_qp;			///< [r/w] Rate control's init P qp.        default: 26, range: 0~51
	UINT32 min_p_qp;			///< [r/w] Rate control's min P qp.         default:  1, range: 0~51
	UINT32 max_p_qp;			///< [r/w] Rate control's max P qp.         default: 51, range: 0~51
	INT32  ip_weight;			///< [r/w] Rate control's I/P frame weight. default:  0, range: -100~100
	/* NA51103 additions (the vendor kflow fills them from the parameter set) */
	UINT32 key_p_period;		///< key P frame period, 0: none
	INT32  kp_weight;		///< key P / P size weight, -100..100
	INT32  p2_weight;		///< SVC layer weights
	INT32  p3_weight;
	INT32  lt_weight;		///< long-term reference frame weight
	INT32  motion_aq_st;		///< motion AQ strength
	UINT32 max_frame_size;		///< largest frame, bytes, 0: none
} KDRV_VDOENC_CBR;

typedef struct {
	UINT32 enable;				///< [r/w] enable VBR. 0: disable, 1: enable, defulat: 0
	UINT32 static_time;			///< [r/w] Rate control's static time.      default:  0, range: 0~20
	UINT32 byte_rate;			///< [r/w] Byte rate (byte rate per second)
	UINT32 frame_rate;			///< [r/w] Frame rate
	UINT32 gop;					///< [r/w] Gop Size
	UINT32 init_i_qp;			///< [r/w] Rate control's init I qp.        default: 26, range: 0~51
	UINT32 min_i_qp;			///< [r/w] Rate control's min I qp.         default:  1, range: 0~51
	UINT32 max_i_qp;			///< [r/w] Rate control's max I qp.         default: 51, range: 0~51
	UINT32 init_p_qp;			///< [r/w] Rate control's init P qp.        default: 26, range: 0~51
	UINT32 min_p_qp;			///< [r/w] Rate control's min P qp.         default:  1, range: 0~51
	UINT32 max_p_qp;			///< [r/w] Rate control's max P qp.         default: 51, range: 0~51
	INT32  ip_weight;			///< [r/w] Rate control's I/P frame weight. default:  0, range: -100~100
	UINT32 change_pos;			///< [r/w] Early limit bitate.              default:  0, range: 0~100 (0: disable)
	/* NA51103 additions (the vendor kflow fills them from the parameter set) */
	UINT32 key_p_period;		///< key P frame period, 0: none
	INT32  kp_weight;		///< key P / P size weight, -100..100
	INT32  p2_weight;		///< SVC layer weights
	INT32  p3_weight;
	INT32  lt_weight;		///< long-term reference frame weight
	INT32  motion_aq_st;		///< motion AQ strength
	UINT32 max_frame_size;		///< largest frame, bytes, 0: none
} KDRV_VDOENC_VBR;

typedef struct {
	UINT32 enable;				///< [r/w] enable EVBR. 0: disable, 1: enable, defulat: 0
	UINT32 static_time;			///< [r/w] Rate control's static time.      default:  0, range: 0~20
	UINT32 byte_rate;			///< [r/w] Byte rate (byte rate per second)
	UINT32 frame_rate;			///< [r/w] Frame rate
	UINT32 gop;					///< [r/w] Gop Size
    UINT32 key_p_period;		///< [r/w] Key P frame interval.  default: frame rate*2, range: 0~4096
	UINT32 init_i_qp;			///< [r/w] Rate control's init I qp.        default: 26, range: 0~51
	UINT32 min_i_qp;			///< [r/w] Rate control's min I qp.         default:  1, range: 0~51
	UINT32 max_i_qp;			///< [r/w] Rate control's max I qp.         default: 51, range: 0~51
	UINT32 init_p_qp;			///< [r/w] Rate control's init P qp.        default: 26, range: 0~51
	UINT32 min_p_qp;			///< [r/w] Rate control's min P qp.         default:  1, range: 0~51
	UINT32 max_p_qp;			///< [r/w] Rate control's max P qp.         default: 51, range: 0~51
	INT32  ip_weight;			///< [r/w] Rate control's I/P frame weight. default:  0, range: -100~100
    INT32  kp_weight;		///< [r/w] Rate control's KP/P frame weight. default: 0, range: -100~100
    INT32  motion_aq_st;		///< [r/w] Motion aq strength for smart ROI. default: -6, range: -15~15
    UINT32 still_frm_cnd;		///< [r/w] Condition of still environment of EVBR. default: 100, range: 1~4096
    UINT32 motion_ratio_thd;	///< [r/w] Threshold of motion ratio to decide motion frame and still frame. default: 30, range: 1~100
	UINT32 i_psnr_cnd;			///< [r/w] Still mode qp of I frame.        default: 28, range: 0~51
	UINT32 p_psnr_cnd;			///< [r/w] Still mode qp of P frame.        default: 36, range: 0~51
	UINT32 kp_psnr_cnd;		///< [r/w] Still mode qp of key P frame.    default: 30, range: 0~51
	/* NA51103 additions */
	INT32  p2_weight;
	INT32  p3_weight;
	INT32  lt_weight;
	UINT32 max_frame_size;		///< largest frame, bytes, 0: none
} KDRV_VDOENC_EVBR;

typedef struct {
	UINT32 enable;				///< [r/w] enable fixQP. 0: disable, 1: enable, defulat: 0
	UINT32 fix_i_qp;            ///< [r/w] Fix qp of I frame. default: 26, range: 0~51
	UINT32 fix_p_qp;            ///< [r/w] Fix qp of P frame. default: 26, range: 0~51
	UINT32 frame_rate;			///< [r/w] Frame rate
} KDRV_VDOENC_FIXQP;

typedef struct {
	KDRV_VDOENC_RC_MODE     rc_mode;    ///< rate control mode. default: 1, range: 1~4 (1: CBR, 2: VBR, 3: FixQP, 4: EVBR)
	union {
		KDRV_VDOENC_CBR     cbr;        ///< parameter of rate control mode CBR
		KDRV_VDOENC_VBR     vbr;        ///< parameter of rate control mode VBR
		KDRV_VDOENC_FIXQP   fixqp;      ///< parameter of rate control mode FixQP
		KDRV_VDOENC_EVBR    evbr;       ///< parameter of rate control mode EVBR
	} rc_param;
}KDRV_VDOENC_RATE_CONTROL;

/************ row rc ************/
typedef struct {
	BOOL            enable;             ///< [r/w] enable row rc. default: 1, range: 0~1 (0: disable, 1: enable)
	UINT8           i_qp_range;         ///< [r/w] qp range of I frame for row-level rata control. default: 2, range: 0~15
	UINT8           i_qp_step;          ///< [r/w] qp step  of I frame for row-level rata control. default: 1, range: 0~15
	UINT8           p_qp_range;         ///< [r/w] qp range of P frame for row-level rata control. default: 4, range: 0~15
	UINT8           p_qp_step;          ///< [r/w] qp step  of P frame for row-level rata control. default: 1, range: 0~15
	UINT8           min_i_qp;           ///< [r/w] min qp of I frame for row-level rata control. default:  1, range: 0~51
	UINT8           max_i_qp;           ///< [r/w] max qp of I frame for row-level rata control. default: 51, range: 0~51
	UINT8           min_p_qp;           ///< [r/w] min qp of P frame for row-level rata control. default:  1, range: 0~51
	UINT8           max_p_qp;           ///< [r/w] max qp of P frame for row-level rata control. default: 51, range: 0~51
} KDRV_VDOENC_ROW_RC;

/************ encode set param ************/
/********* user-defined QP map *******/
typedef struct {
	BOOL            enable;             ///< [w] enable user qp. default: 0, range: 0~1 (0: disable, 1: enable)
	UINT8*          qp_map_addr;        ///< [w] buffer address of user qp map. two bytes per cu16
											///< bit[0:5] qp value (default: 0; if qp mode is 3 then qp value means fixed qp [range: 0~51], otherwise qp value means delta qp [range: -32~31])
	UINT32			qp_map_size;		///<[w] [520]user qp map size
	UINT32			qp_map_loft;		///<[w] [520]user qp map lineoffset
}KDRV_VDOENC_USR_QP;

/************ aq ************/
#define KDRV_H26XENC_AQ_MAP_TABLE_NUM   30 ///< AP table num
typedef struct {
	BOOL            enable;              ///< [r/w] AQ enable. default: 0, range: 0~1 (0: disable, 1: enable)
	UINT8           i_str;              ///< [r/w] aq strength of I frame. default: 3, range: 1~8
	UINT8           p_str;              ///< [r/w] aq strength of P frame. default: 1, range: 1~8
	INT8            max_delta_qp;       ///< [r/w] max delta qp of aq. default: -6, range: 0 ~ 8
	INT8            min_delta_qp;       ///< [r/w] min delta qp of aq. default:  6, range:  -8 ~ 0
	UINT8           depth;              ///< NVR only. AQ depth. default: 2, range(H.264): 2, range(H.265): 0~2 (0: cu64, 1: cu32, 2: cu16)
	INT16           thd_table[KDRV_H26XENC_AQ_MAP_TABLE_NUM];
} KDRV_VDOENC_AQ;

/************ roi ************/
typedef struct {
	BOOL            enable;             ///< [r/w] enable roi qp. default: 0, range: 0~1 (0: disable, 1: enable)
	UINT16          coord_X;            ///< [r/w] coordinate x of roi. range: 0~encode width -1
	UINT16          coord_Y;            ///< [r/w] coordinate y of roi. range: 0~encode height-1
	UINT16          width;              ///< [r/w]  width of roi. range: 0~encode width -1
	UINT16          height;             ///< [r/w] height of roi. range: 0~encode height-1
	INT8            qp;                 ///< [r/w] qp value. default: 0; if qp mode is 3 then qp value means fixed qp (range: 0~51), otherwise qp value means delta qp (range: -32~31)
	UINT8			qp_mode;			///< [r/w] [520]qp mode , TODO
} KDRV_VDOENC_ROI_WIN;

typedef struct {
	//UINT8           roi_qp_mode;        ///< [r/w][520][RESERVED, remove to each window] roi qp mode.  default: 0, range: 0~1 (0: delta qp, 1: fixed qp)
	KDRV_VDOENC_ROI_WIN    st_roi[10]; ///< [r/w] roi window settings. ROIs can be overlaid, and the priority of the ROIs is based on index number, index 0 is highest priority and index 9 is lowest.	
	UINT32 uiDeltaQp;	// [RESERVED] //
	UINT32 uiRoiCount;	// [RESERVED] //
} KDRV_VDOENC_ROI;

/************ multi slice ************/
typedef struct  {
	BOOL	enable;            			///< [r/w] enable multiple slice. default: 0, range: 0~1 (0: disable, 1: enable)
	UINT32	slice_row_num;     			///< [r/w] number of macroblock/ctu rows occupied by a slice, range: 1 ~ number of macroblock/ctu row
} KDRV_VDOENC_SLICE_SPLIT;

/************ gdr ************/
typedef struct {
	BOOL            enable;             ///< [r/w] enable gdr. default: 0, range: 0~1 (0: disable, 1: enable)
	UINT32          period;             ///< [r/w] intra refresh period. default: 0, range: 0~0xFFFFFFFF (0: always refresh, others: intra refresh frame period)
	UINT32          number;             ///< [r/w] intra refresh row number. default: 1, range: 1 ~ number of macroblock/ctu row
	
	//BOOL            gdr_qp_enable;      ///< [r/w] enable gdr qp. default: 0, range: 0~1 (0: disable, 1: enable)
	//UINT8           gdr_qp;             ///< [r/w] gdr qp. default: 0, range: 0~51
} KDRV_VDOENC_GDR;

/************ source decompression  ************/
typedef struct {
	BOOL enable;						///< [r/w] y and cbcr decompression enable.
	UINT32 width;
	UINT32 height;
	UINT32 y_lofst;
	UINT32 c_lofst;
} KDRV_VDOENC_SDC;

/************ osg ************/
typedef struct {
	UINT8  rgb2yuv[3][3];
} KDRV_VDOENC_OSG_RGB;

typedef struct {
	UINT8 idx;
	
	UINT8 alpha;
	UINT8 red;
	UINT8 green;
	UINT8 blue;	
} KDRV_VDOENC_OSG_PAL;

typedef struct {
	UINT8  type;        // 0: argb1555, 1: argb8888
	UINT16 width;
	UINT16 height;
	UINT16 line_offset; // line offset of osg graph, must be multiple of 4
	unsigned long addr;	// physical (the user's H26XENC_OSG_GRAP.pa_addr)
} KDRV_VDOENC_OSG_GRAP;

typedef struct {
	UINT8  mode;    // 0: display OSG, 1: display mask
	UINT16 str_x;
	UINT16 str_y;
	UINT8  bg_alpha;    // 0~255
	UINT8  fg_alpha;    // 0~255
	UINT8  mask_type;   // 0: solid, 1: hollow
	UINT8  mask_bd_size;    // hollow border size. 0: 2-pixel, 1: 4-pixel, 2: 6-pixel, 3: 8-pixel
	UINT8  mask_y[2];   // mask palette of y0 & y1
	UINT8  mask_cb;     // mask palette of cb
	UINT8  mask_cr;     // mask palette of cr
} KDRV_VDOENC_OSG_DISP;
/*
typedef struct {
	BOOL enable;

	UINT8 blk_width;
	UINT8 blk_height;
	UINT8 blk_num;
	UINT8 org_color_level;
	UINT8 inv_color_level;
	UINT8 nor_diff_th;
	UINT8 inv_diff_th;
	UINT8 sta_only_mode;
	UINT8 full_eval_mode;
	UINT8 eval_lum_targ;
} KDRV_VDOENC_OSG_GCAC;

typedef struct {
	UINT8 lpm_mode;
	UINT8 tnr_mode;
	UINT8 fro_mode;
	UINT8 qp_mode;
	INT8  qp;
} KDRV_VDOENC_OSG_QPMAP;
*/
typedef struct {
	BOOL  enable;   // color key enable
	BOOL  alpha_en; // look alpha
	UINT8 alpha;    // alpha value
	UINT8 red;      // red value
	UINT8 green;    // green value
	UINT8 blue;	    // blue value
} KDRV_VDOENC_OSG_COLOR_KEY;

typedef struct {
	UINT8 layer_idx;
	UINT8 win_idx;
	
	BOOL enable;

	KDRV_VDOENC_OSG_GRAP st_grap;
	KDRV_VDOENC_OSG_DISP st_disp;
	//KDRV_VDOENC_OSG_GCAC st_gcac; // Tuba 20191120: remove gcac (HW not support)
	//KDRV_VDOENC_OSG_QPMAP st_qp_map;
	int qp_value;   // delta qp of OSG
	KDRV_VDOENC_OSG_COLOR_KEY st_key;
} KDRV_VDOENC_OSG_WIN;

/************ mask ************/
typedef struct {
	UINT8 mosaic_blk_w;       ///< [r/w] mosaic block width. range: 0 ~ 255
	UINT8 mosaic_blk_h;       ///< [r/w] mosaic block height. range: 0 ~ 255
} KDRV_VDOENC_MASK_MOSAIC;

typedef struct {
    uint8_t pal_y[8];           ///< [r/w] palette colors y. range: 0 ~ 255
    uint8_t pal_cb[8];          ///< [r/w] palette colors cb. range: 0 ~ 255
    uint8_t pal_cr[8];          ///< [r/w] palette colors cr. range: 0 ~ 255
} KDRV_VDOENC_MASK_PALETTE;

typedef struct {
	uint32_t pos_x;             ///< [r/w] mask window postion x. range: 0 ~ encode width - 1
	uint32_t pos_y;             ///< [r/w] mask window postion y. range: 0 ~ encode height - 1
} KDRV_VDOENC_MASK_POS;

typedef struct {
	uint8_t mask_idx;           ///< [r/w] index of mask. default: 0, range: 0~7
	uint8_t enable;             ///< [r/w] enable mask window. default: 0, range: 0~1 (0: disable, 1: enable)
	uint8_t mosaic_en;          ///< [r/w] mask window de-identified method. range: 0~1 (0: orignial, 1: mosaic)
	uint8_t line_hit_opt;       ///< [r/w] mask window line hit operation. 0: and(inside), 1: or(outside), 2: border
	uint32_t alpha;             ///< [r/w] mask window blending alpha. range : 0 ~ 256
	KDRV_VDOENC_MASK_POS st_pos[4]; ///< [r/w] mask window position configure settings.
	uint8_t pal_sel;
} KDRV_VDOENC_MASK_WIN;
/************ end encode set param ************/

/************ encode get param ************/
/************ get memory info ********/
typedef struct {
	UINT32 width;							///< [w] encode frame width
	UINT32 height;							///< [w] encode frame height
	UINT32 svc_layer;						///< [w] encode svc layer
	UINT32 ltr_interval;					///< [w] encode long-term interval
	BOOL   tile_mode_en;                    ///< [w] encode tile mode enable
	UINT32 size;							///< [r]     return encode memory require size
} KDRV_VDOENC_MEM_INFO;

typedef struct {
	UINT32 width;							///< [w] encode frame width
	UINT32 height;							///< [w] encode frame height
	BOOL   tmnr_ycc_enable;                 ///< [w] tmnr ycc enable
	UINT32 size;							///< [r]  return encode memory require size
} KDRV_VDOENC_TMNR_MEM_INFO;

/************ get sps/pps ********/
typedef struct {
	uintptr_t addr;		// kernel virtual address of the headers
	UINT32 size;
}KDRV_VDOENC_DESC;
/************ end encode get param ************/




/************ RESERVED  *****************/
/************ source decompress *****************/
typedef struct {
        UINT32 sideinfo_addr;                                   ///< [w] source decompress sideinfo addr
        UINT32 ktable_0;                                                ///< [w] source decompress ktable0
        UINT32 ktable_1;                                                ///< [w] source decompress ktable1
        UINT32 ktable_2;                                                ///< [w] source decompress ktable2
        UINT32 stripe_num;                                              ///< [w] source decompress stripe number
        UINT32 stripe_01_size;                                  ///< [w] source decompress stripe01 size, [12:0] stripe0 size, [28:16] stripe1 size
        UINT32 stripe_23_size;                                  ///< [w] source decomppres stripe23 size, [12:0] stripe2 size, [28:16] stripe3 size
} KDRV_H26XENC_SRC_COMPRESS_INFO;

/************ smart roi ************/
typedef struct {
	UINT32 class;						///< [r/w] smart roi window class type.
	UINT32 scoure;						///< [r/w] smart roi window score.
	UINT32 coord_x;						///< [r/w] coordinate x of roi. range: 0~encode width -1
	UINT32 coord_y;						///< [r/w] coordinate y of roi. range: 0~encode height-1
	UINT32 width;			            ///< [r/w]  width of roi. range: 0~encode width -1
	UINT32 height;						///< [r/w] height of roi. range: 0~encode height-1
} KDRV_H26XENC_SMART_ROI_WIN;

typedef struct {
	UINT32 roi_num;					///< [w] smart roi window number. default: 0, range: 0 ~ 9
	KDRV_H26XENC_SMART_ROI_WIN roi_win[10];	///< [w] smart roi window settings.
} KDRV_H26XENC_SMART_ROI_INFO;

/************ MD bitmap info ************/
typedef struct {
	UINT32 mb_width_num;				///< [w] number of motion detect window width.
	UINT32 mb_height_num;				///< [w] number of motion detect window height.
	UINT32 mb_width;					///< [w] width of motion detect window.
	UINT32 mb_height;					///< [w] height of motion detect window.
	UINT8  *p_md_bitmap;  				///< [w] motion detect map.
} KDRV_VDOENC_MD_INFO;

/************ reference buffer info ************/
typedef struct {
    UINT32 buf_id;
    UINT32 chip_id;
    unsigned long addr_pa;	/* as H26XENC_REF_BUFFER_INFO */
    UINT32 size;
    UINT32 ddr_no;
} KDRV_VDOENC_REF_BUF_INFO;

/************ info buffer (NA51103, h26x_enc_set_info_pool) ************/
typedef struct {
    unsigned long addr_pa;
    UINT32 size;
} KDRV_VDOENC_INFO_BUF_INFO;

/************ tmnr info ************/
typedef struct {
    UINT8 luma_dn_en;             ///< Y channel TMNR on/off. default: 1, range: 0~1 (0: disable, 1: enable)
    UINT8 chroma_dn_en;           ///<  CbCr channel TMNR on/off. default: 1, range: 0~1 (0: disable, 1: enable)
    UINT8 tmnr_fcs_en;            ///<  TMNR False Color Supression enable. default:0, range: 0~1 (Note: chroma_dn_en shoulde be 1)
    UINT8 nr_str_y_3d;            ///<  Y channel temporal NR strength. default: 4, range: 0~32
    UINT8 nr_str_y_2d;            ///<  Y channel  spatial NR strength. default: 4, range: 0~32
    UINT8 nr_str_c_3d;            ///<  CbCr channel temporal NR strength. default: 4, range: 0~32
    UINT8 nr_str_c_2d;            ///<  CbCr channel  spatial NR strength. default: 4, range: 0~32
    UINT8 blur_str_y;             ///<  Difference Y image blurred strength. default: 1, range 0~2 (0: No blur, 1: low-strength blur, 2: high-strength blur)
    UINT8 center_wzero_y_2d_en;   ///<  Apply zero to center weight of Y  spatial Bilateral filter. default: 1, range 0~1
    UINT8 center_wzero_y_3d_en;   ///<  Apply zero to center weight of Y temporal Bilateral filter. default: 1, range 0~1
    UINT8 small_vibrat_supp_y_en; ///<  Y channel small vibration suppression ON/OFF. default: 0, range 0~1
    UINT8 avoid_residue_th_y;     ///< Y channel temporal absolute difference bigger than this threshold will not be suppressed to zero after NR. default: 1, range 1~4
    UINT8 avoid_residue_th_c;     ///<  CbCr channel temporal absolute difference bigger than this threshold will not be suppressed to zero after NR. default: 1, range 1~4
    UINT32 y_base[8];             ///<  Y channel noise model parameter: base noise level. default: {100,100,100,100,100,100,100,100}, range: 0~255*64
    UINT8 motion_level_th_y_k1;   ///<  Y channel motion level threshold 1 adjustment. default:  8, range: 0~32
    UINT8 motion_level_th_y_k2;   ///<  Y channel motion level threshold 2 adjustment. default: 16, range: 0~32 (Note: K2 > K1)
    UINT8 motion_level_th2_y_k1;  ///<  Y channel motion level threshold 1 adjustment. default:  8, range: 0~32
    UINT8 motion_level_th2_y_k2;  ///<  Y channel motion level threshold 2 adjustment. default: 16, range: 0~32 (Note: K2 > K1)
    UINT8 motion_level_th_c_k1;   ///<  CbCr channel motion level threshold 1 adjustment. default:  8, range: 0~32
    UINT8 motion_level_th_c_k2;   ///<  CbCr channel motion level threshold 2 adjustment. default: 16, range: 0~32 (Note: K2 > K1)
    UINT32 y_coefa[8];            ///<  Y channel noise model parameter: slope of line. default: {8,8,8,8,8,8,8,8}, range: 0~48
    UINT32 y_coefb[8];            ///<  Y channel noise model parameter: intercept of line. default: {100,100,100,80,70,50,50,50}, range: 0~255*64
    UINT32 y_std[8];              ///<  Y channel noise model parameter: noise standard deviation. default: {20,20,20,20,20,20,20,20}, range: 0~255*64
    UINT32 cb_mean[8];            ///<  Cb channel noise model parameter: noise mean. default: {100,100,100,100,100,100,100,100}, range: 0~255*25
    UINT32 cb_std[8];             ///<  Cb channel nosie model parameter: noise standard deviation. default: {20,20,20,20,20,20,20,20}, range 0~255*25
    UINT32 cr_mean[8];            ///<  Cr channel noise model parameter: noise mean. default: {100,100,100,100,100,100,100,100}, range: 0~255*25
    UINT32 cr_std[8];             ///<  Cr channel nosie model parameter: noise standard deviation. default: {20,20,20,20,20,20,20,20}, range 0~255*25
    UINT8 lut_y_3d_1_th[4];       ///<  LUT of Y channel 3D_1 filter. default: {11,33,55,77}, range: 0~127
    UINT8 lut_y_3d_2_th[4];       ///<  LUT of Y channel 3D_2 filter. default: {40,14, 7, 3}, range: 0~127
    UINT8 lut_y_2d_th[4];         ///<  LUT of Y channel 2D   filter. default: {11,33,55,77}, range: 0~127
    UINT8 lut_c_3d_th[4];         ///<  LUT of CbCr channel 3D filter. default: {37,19,11, 7}, range: 0~127
    UINT8 lut_c_2d_th[4];         ///<  LUT of CbCr channel 2D filter. default: {11,33,55,77}, range: 0~127
    UINT8 tmnr_fcs_str;           ///<  TMNR_False Color Supression strength. default: 4, range: 0~15
    UINT8 tmnr_fcs_th;            ///<  TMNR False Color Supression threshold. default: 32, range: 0~255

    UINT8 ref_cmpr_en;            ///< TMNR reference compression enable. range: 0~1
    UINT8 err_compensate;
    UINT8 dithering_enable;       ///<  TMNR source dithering enable. range: 0~1
    UINT8 dithering_bit_y;        ///<  TMNR source dithering y. range: 1~32
    UINT8 dithering_bit_cb;       ///<  TMNR source dithering cb. range: 1~32 
    UINT8 dithering_bit_cr;       ///<  TMNR source dithering cr. range: 1~32
} KDRV_VODENC_TMNR_PARAM;

/************ module info ************/
typedef struct {
	unsigned int max_width;
	unsigned int max_height;
	unsigned int max_chip;
	unsigned int max_chn_id;
	unsigned int max_act_chn;
} KDRV_VDOENC_MODULE_INFO;

/************ end RESERVED  *****************/

/*********** encode init ***********/
typedef struct {
    KDRV_VDOENC_TYPE codec_type;
	uintptr_t buf_addr;						///< [w] encode buffer addr (kernel virtual)
	UINT32 buf_size;                        ///< [w] encode buffer size
	UINT32 width;                           ///< [w] frame uiWidth
	UINT32 height;                          ///< [w] frame uiHeight
	UINT32 byte_rate;                       ///< [w] byte rate
	UINT32 frame_rate;                      ///< [w] frame rate
	UINT32 gop;								///< [w] GOP
	UINT32 init_i_qp;                       ///< [w] I Qp initial value
	UINT32 min_i_qp;                        ///< [w] I Qp min value
	UINT32 max_i_qp;                        ///< [w] I Qp max value
	UINT32 init_p_qp;                       ///< [w] P Qp initial value
	UINT32 min_p_qp;                        ///< [w] P Qp min value
	UINT32 max_p_qp;                        ///< [w] P Qp max value
	UINT32 user_qp_en; 						///< [w] use user Qp (0:default, 1:enable)
	UINT32 static_time;       				///< [w] rc static time (unit: sec)
	INT32  ip_weight;						///< [w] rc I/P weight
	KDRV_H26XENC_DAR e_dar;                 ///< [w] video display aspect ratio
	KDRV_VDOENC_SVC e_svc;                 ///< [w] SVC Layer
	UINT32 ltr_interval;      				///< [w] long-term reference frame interval (range: 0 ~ 4095)
	UINT32 ltr_pre_ref;                     ///< [w] long-term reference setting (0:all long-term reference to IDR frame, 1:reference latest long-term reference frame)
	UINT32 rotate;           	            ///< [w] rotate (0:disable, 1:CCW, 2:CW)
	UINT32 fast_search; 					///< [w] fast Search (0:small range, 1:big range)
	KDRV_H26XENC_PROFILE e_profile;			///< [w] profile
	UINT32 multi_layer;						///< [w] multi temporary layer
	UINT32 color_range; 					///< [w] color range (0:tv range (15-235), 1:full range (0-255))
	UINT32 project_mode;					///< [w] prj mode for brc (0:IPCam, 1:DVCam)
	UINT32 sei_idf_en;						///< [w] add SEI ID data (0: disable, 1:enable)
	KDRV_VDOENC_ENTROPY e_entropy;			///< entropy mode (0 : cavlc (H264 only), 1 : cabac)
	UINT8  level_idc;						///< level idc
	UINT32 sar_width;						///< Sample Aspect Ratio width, ex: 1920 x 1080, width = 1920 
	UINT32 sar_height;						///< Sample Aspect Ratio height, ex: 1920 x 1080, height = 1080 (not 1088)
	BOOL   gray_en;							///< encode gray enable (0 : disable , 1 : enable)	
	UINT8  disable_db;						///< disable_filter_idc (1'b0=Filter, 1'b1=No Filter, 2'b10 = Slice Mode, 3'b100 = Tile Mode(h265 only))
	INT8   db_alpha; 		  				///< deblocking Alpha & C0 offset div. 2, {-6, -5, ... 0, +1, .. +6}
	INT8   db_beta;			  				///< deblocking Beta offset div. 2, {-6, -5, ... 0, +1, .. +6}
	BOOL   bVUIEn;							///< encode VUI header(0:disable, 1 : enable)
	UINT8  matrix_coef;						///< matrix_coef of VUI header
	UINT8  transfer_characteristics;		///< transfer_characteristics of VUI header
	UINT8  colour_primaries;				///< colour_primaries of VUI header
	UINT8  video_format;					///< video_format of VUI header
	BOOL   time_present_flag;				///< time_present_flag of VUI header, if frame_rate = 0, default disable time_present_flag
	// 680
	UINT32 uiRecCompressEn;					///< [NOT USE, PLEASE USE bFBCEn]H26x reconstruct compression (ECLS)
	// [520] //
	BOOL bFBCEn;							///< reconstruct compression control (0:disalbe, 1:enable)
	BOOL bTileEn;                           ///< tile mode control (0:disable, 1:enable)
	INT8 chrm_qp_idx;
	INT8 sec_chrm_qp_idx;
	BOOL hw_padding_en;
	BOOL sao_en;                          ///< Sample Adaptive Offset (0: enable, 1: disable)
	BOOL sao_luma_flag;                   ///< sao luma flag
	BOOL sao_chroma_flag;                 ///< sao chroma flag
} KDRV_VDOENC_INIT;

/************ encode one frame info *******************/
typedef struct {
	UINT32 y_addr;										///< [w] encoding y address
	UINT32 c_addr;                                    	///< [w] encoding cb address
	UINT32 y_line_offset;                               ///< [w] Y line offset
	UINT32 c_line_offset;                              	///< [w] UV line offset
	UINT32 src_ddr_id;
	UINT32 bs_addr_pa;
    //UINT32 bs_addr_va;
    UINT32 bs_size;
    UINT32 bs_ddr_id;
    /*
	UINT32 bs_start_addr;                               ///< [w] output bit-stream start address if enc space not enough
	UINT32 bs_addr_1;                                   ///< [w] 1st output bit-stream address
	UINT32 bs_size_1;                                   ///< [w] 1st output bit-stream size
	UINT32 bs_addr_2;                                   ///< [w] 2nd output bit-stream address
	UINT32 bs_size_2;                                   ///< [w] 2nd output bit-stream size
	UINT32 bs_end_addr;                                 ///< [w] output bit-stream end address
	*/
	UINT32 src_out_en;                              	///< [w] enable/disable src output
	UINT32 src_out_y_addr;                            	///< [w] src output Y address
	UINT32 src_out_c_addr;                              ///< [w] src output UV address
	UINT32 src_out_y_line_offset;                       ///< [w] src output Y line offset
	UINT32 src_out_c_line_offset;                       ///< [w] src output UV line offset
	UINT32 bs_shift;                                   	///< [w] I frame need VPS(not 4-byte align), BS should shift
	// 520 source compression different with 510/680 , do not use src_cmps_en and src_cmps_info, use src_cmps_y_en and src_cmps_c_en//
	UINT32 src_cmps_en;                            		///< [==== RESERVED ===== ] [w] src compression	
	KDRV_H26XENC_SRC_COMPRESS_INFO src_cmps_info;   	///< [==== RESERVED ===== ][w] src compression info
	UINT32 raw_y_addr;                                  ///< [r] RAW Yaddr
	UINT32 svc_hdr_size;                                ///< [==== RESERVED ===== ][r] SVC header size
	UINT32 temproal_id;                                	///< [r] SVC temporal layer ID (0, 1, 2)
	UINT32 frm_type; 									///< [==== RESERVED ===== ][r] (0:P, 1:B, 2:I, 3:IDR, 4:KP)
	UINT32 re_encode_en;								///< [r] output: re-encode or not
	UINT32 nxt_frm_type;								///< [r] suggest next frame type
	UINT32 base_qp;										///< [r] base qo
	UINT32 encode_time;                                 ///<  [==== RESERVED ===== ]HW encode time(unit: us)
	// for 520 //
	BOOL   src_cbcr_iv;
	BOOL   src_out_mode;
	UINT32 nalu_len_addr;
	UINT32 time_stamp;
	BOOL   skip_frm_en;
	KDRV_VDOENC_SDC st_sdc;								/// < [w] source decompression parameter
	BOOL   src_d2d_en;									/// < [w] source d2d enable, 0: disable, 1 : enable
	UINT8  src_d2d_mode;								/// < [w] h265 only, source d2d mode, (0: codec 1 tile ISP 1 strip, 1: codec 1 tile ISP 2 strip, 2: codec 2 tile ISP 1 strip, 3 : codec 2 tile ISP 2 strip, 4 : codec 3 tile ISP 3 strip)
} KDRV_VDOENC_PARAM;

typedef struct {
    KDRV_VDOENC_STATUS status;
    UINT32 job_id;

    KDRV_VDOENC_SLICE_TYPE slice_type;
    UINT32 bs_len;
    INT32 vps_offset;
    INT32 sps_offset;
    INT32 pps_offset;
    INT32 bs_offset;
    UINT32 svc_layer;

    UINT32 inter_mb_cnt;
    UINT32 intra16_mb_cnt;
    UINT32 intra8_mb_cnt;
    UINT32 intra4_mb_cnt;
    UINT32 skip_mb_cnt;

    UINT32 intra32_cu_num;
    UINT32 intra16_cu_num;
    UINT32 intra8_cu_num;
    UINT32 inter64_cu_num;
    UINT32 inter32_cu_num;
    UINT32 inter16_cu_num;
    UINT32 skip_cu_num;
    UINT32 merge_cu_num;

    UINT32 y_psne_mse;
    UINT32 u_psne_mse;
    UINT32 v_psne_mse;

    UINT32 frame_qp;
    UINT32 evbr_still_state;
    UINT32 motion_ratio;
}KDRV_VDOENC_RESULT;

typedef struct {
    UINT32 frame_id;
    KDRV_VDOENC_PARAM param;
    KDRV_VDOENC_RESULT result;
    VOID *user_priv;
}KDRV_VDOENC_FRAME;


#define KDRV_VDOENC_MAX_SUPPORT_FMT_COUNT 5
typedef struct {
    struct {
		KDRV_DIM min_dim;
		KDRV_DIM max_dim;
		KDRV_DIM_ALIGN_LEVEL  align;
		KDRV_DIM_ALIGN_LEVEL  align_compress;
		KDRV_DIM_ALIGN_LEVEL  align_rotate;
		KDRV_PIX_FMT support_pixfmt[KDRV_VDOENC_MAX_SUPPORT_FMT_COUNT];
    } h264;
    struct {
		KDRV_DIM min_dim;
		KDRV_DIM max_dim;
		KDRV_DIM_ALIGN_LEVEL  align;
		KDRV_DIM_ALIGN_LEVEL  align_compress;
		KDRV_DIM_ALIGN_LEVEL  align_rotate;
		KDRV_PIX_FMT support_pixfmt[KDRV_VDOENC_MAX_SUPPORT_FMT_COUNT];
    } h265;
}KDRV_VDOENC_HW_SPEC_INFO;

typedef enum {
	VDOENC_SET_CBR, 						///< set CBR info
	VDOENC_SET_EVBR, 						///< set EVBR info
	VDOENC_SET_VBR, 						///< set VBR info
	VDOENC_SET_FIXQP, 						///< set FIXQP info
	VDOENC_SET_ROWRC, 						///< set ROWRC info
	VDOENC_SET_QPMAP, 						///< set QP Map
	VDOENC_SET_AQ, 							///< set AQ info
	VDOENC_SET_3DNR,						///< set 3DNR info
	VDOENC_SET_3DNRCB, 						///< set 3DNR setting callback
	VDOENC_SET_ROI, 						///< set ROI info
	VDOENC_SET_SMART_ROI, 					///< set Smart ROI info (from OD)
	VDOENC_SET_MD, 							///< set MD info
	VDOENC_SET_SLICESPLIT,					///< set Slice Split info
	VDOENC_SET_GDR,							///< set intra refresh
	VDOENC_SET_RESET_IFRAME, 				///< set reset i frame
	VDOENC_SET_DUMPINFO, 					///< set dump info
	VDOENC_SET_RESET, 						///< set reset
	VDOENC_SET_COE,					    	///< set COE info
	VDOENC_SET_INIT,						///< set init encode info
	VDOENC_SET_OSG_RGB,						/// < set osg rgb
	VDOENC_SET_OSG_PAL,						/// < set osg pal
	VDOENC_SET_OSG_WIN,						/// < set osg window
    VDOENC_SET_MASK_MOSAIC,					/// < set mask mosaic info
    VDOENC_SET_MASK_PAL,					/// < set mask palatte
    VDOENC_SET_MASK_WIN,					/// < set mask info
    VDOENC_SET_TMNR_EN,						/// < set TMNR enable
    VDOENC_SET_TMNR_PARAM,					/// < set TMNR info
    VDOENC_SET_CB_FUN,						/// < set callback function
    VDOENC_SET_REF_BUF,                     /// < set ref buffer (KDRV_VDOENC_REF_BUF_INFO)
    VDOENC_SET_RELEASE_REF_BUF,             /// < release ref buffer
    VDOENC_SET_STOP,						/// < stop encode
    VDOENC_SET_INFO_BUF,					/// < NA51103: info buffer pool (KDRV_VDOENC_INFO_BUF_INFO, id = chip)
	ENUM_DUMMY4WORD(KDRV_VDOENC_SET_PARAM_ID)
} KDRV_VDOENC_SET_PARAM_ID;

typedef enum {
	VDOENC_GET_MEM_SIZE,					///< get codec reference needed size
	VDOENC_GET_TMNR_MEM_SIZE,               ///< get tmnr needed size
	VDOENC_GET_DESC, 						///< get header description
	VDOENC_GET_ISIFRAME, 					///< check whether is I frame
	VDOENC_GET_GOPNUM, 						///< get gop number
	VDOENC_GET_CBR, 						///< get CBR info
	VDOENC_GET_EVBR, 						///< get EVBR info
	VDOENC_GET_VBR, 						///< get VBR info
	VDOENC_GET_FIXQP, 						///< get FIXQP info
	VDOENC_GET_ROWRC,
	VDOENC_GET_AQ, 							///< get AQ info
	VDOENC_GET_QPMAP,						///< get USR QP MAP info
	VDOENC_GET_ROI,							///< get ROI info
	VDOENC_GET_SLICESPLIT,
	VDOENC_GET_RC, 							///< get RC info
	VDOENC_GET_3DNR, 						///< get 3DNR info
	VDOENC_GET_GDR,                                                 ///< get GDR info
	VDOENC_GET_COE, 						///< get COE info
    VDOENC_GET_OSG_RGB,						/// < get osg rgb
	VDOENC_GET_OSG_WIN,						/// < get osg window
    VDOENC_GET_MASK_MOSAIC,
    VDOENC_GET_MASK_PAL,
    VDOENC_GET_MASK_WIN,
    VDOENC_GET_TMNR_EN,
    VDOENC_GET_TMNR_PARAM,
    VDOENC_GET_REF_BUF,
    VDOENC_GET_SPEC_INFO,
    VDOENC_GET_MODULE_INFO,
	ENUM_DUMMY4WORD(KDRV_VDOENC_GET_PARAM_ID)
} KDRV_VDOENC_GET_PARAM_ID;
/*!
 * @fn INT32 kdrv_videoenc_open(UINT32 chip, UINT32 engine)
 * @brief open hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_open(UINT32 chip, UINT32 engine);

/*!
 * @fn INT32 kdrv_videoenc_close(UINT32 chip, UINT32 engine)
 * @brief close hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_close(UINT32 id);

/*!
 * @fn INT32 kdrv_videoenc_trigger(KDRV_VDOENC_ID handler, KDRV_H26XENC_PARAM *p_enc_param,
								  VOID *p_cb_func,
								  VOID *user_data);
 * @brief trigger hardware engine
 * @param handler 				the handler of hardware
 * @param p_enc_param		 	the encode one frame settings
 * @param p_cb_func 			the callback function
 * @param user_data 			the private user data
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_trigger(UINT32 id, void *p_param);

/*!
 * @fn INT32 kdrv_videoenc_get(KDRV_VDOENC_ID handler, DEC_ID id, VOID *param)
 * @brief set parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_get(UINT32 id, KDRV_VDOENC_GET_PARAM_ID parm_id, VOID *param);

/*!
 * @fn INT32 kdrv_videoenc_set(KDRV_VDOENC_ID handler, DEC_ID id, VOID *param)
 * @brief get parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_set(UINT32 id, KDRV_VDOENC_SET_PARAM_ID parm_id, VOID *param);


#endif
