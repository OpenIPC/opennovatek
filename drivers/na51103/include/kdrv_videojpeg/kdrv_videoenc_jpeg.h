/* SPDX-License-Identifier: GPL-2.0 */
/*
 * From the Novatek NA51068 HDAL SDK (code/hdal/drivers/k_driver/include/kdrv_videojpeg/kdrv_videoenc_jpeg.h),
 * with the parameter / result layouts and parameter ids of NA51103's
 * kdrv_jpg.ko + kflow_videoenc.ko (docs/jpeg.md): the kdrv API between the encoder/decoder drivers and the
 * kflow modules.  open_kdrv_venc / open_kdrv_jpg implement it, kflow_videoenc
 * and kflow_videodec use it.
 */

/**
 * @file kdrv_videoenc.h
 * @brief type definition of KDRV API.
 * @author ALG2
 * @date in the year 2018
 */

#ifndef __KDRV_VIDEOENC_JPEG_H__
#define __KDRV_VIDEOENC_JPEG_H__

#include "kdrv_type.h"

typedef enum {
    KDRV_VDOJPGE_OK = 0,
    KDRV_VDOJPGE_FAIL = 0xffff
} KDRV_VDOJPGE_STATUS;

/*********** jpeg encode ************/
typedef enum {
	KDRV_JPEGYUV_FORMAT_422,				///< [r/w] JPEG input format is YUV422
	KDRV_JPEGYUV_FORMAT_420,				///< [r/w] JPEG input format is YUV420
	KDRV_JPEGYUV_FORMAT_420MB	   		    ///< [r/w] JPEG input format is YUV420mb
} KDRV_JPEGYUV_FORMAT;

typedef struct {
	UINT32 retstart_interval;				///< [r/w] JPEG restart interval. default: 0, range: 0~65536
	UINT32 encode_width;					///< [r/w] JPEG encode width.
	UINT32 encode_height;					///< [r/w] JPEG encode height.
	KDRV_JPEGYUV_FORMAT in_fmt;				///< [r/w] JPEG input YUV format.0: YUV422,1:YUV420
} KDRV_JPEG_INFO;

/************ encode one frame info *******************/
/*
 * NA51103 layout (108 bytes, 27 words), as the vendor kflow_videoenc.ko
 * fills it and kdrv_jpg.ko reads it; every NA51068 member name is kept.
 * Words 1, 9, 24 and 26 are not filled by the vendor kflow. The kernel
 * virtual addresses are longs (AArch64: 0x78 bytes; the offsets in the
 * comments are the AArch32 ones); physical addresses stay 32 bits (the
 * engine's DMA addresses are).
 */
typedef struct {
	UINT32 job_id;					///< [w] 0x00
	UINT32 chn_id;					///< [w] 0x04 (not used by kdrv_jpg)
	UINT32 y_addr;					///< [w] 0x08 Y physical address
	UINT32 c_addr;					///< [w] 0x0c CbCr (NV12) physical address
	UINT32 y_line_offset;				///< [w] 0x10 Y line offset (bytes, multiple of 4)
	UINT32 c_line_offset;				///< [w] 0x14 CbCr line offset
	UINT32 src_ddr_id;				///< [w] 0x18
	UINT32 bs_addr_pa;				///< [w] 0x1c bitstream buffer physical address
	UINT32 bs_addr_pa2;				///< [w] 0x20 second (ring) buffer, not supported
	UINT32 encode_time;				///< [r] 0x24 (vendor: unused) HW encode time, us
	unsigned long bs_addr_va;			///< [w] 0x28 bitstream buffer kernel virtual address
	unsigned long bs_addr_va2;			///< [w] 0x2c
	UINT32 bs_size;					///< [w] 0x30 bitstream buffer size (> 849 bytes)
	UINT32 bs_size2;				///< [w] 0x34
	UINT32 bs_hdr_size;				///< [r] 0x38 header bytes the driver wrote
	UINT32 bs_ddr_id;				///< [w] 0x3c
	UINT32 bs_offset;				///< [r] 0x40 the JPEG starts this far into the buffer
	UINT32 src_cmps_en;				///< [w] 0x44 source compression, not supported
	UINT32 quality;					///< [w] 0x48 quality 1..100
	UINT32 retstart_interval;			///< [w] 0x4c restart interval in MCUs, 0: none
	UINT32 encode_width;				///< [w] 0x50
	UINT32 encode_height;				///< [w] 0x54
	KDRV_JPEGYUV_FORMAT in_fmt;			///< [w] 0x58 0: YUV422, 1: YUV420
	UINT32 rotation_type;				///< [w] 0x5c 0: none, 1/2/3: hardware rotation
	UINT32 user_data;				///< 0x60
	UINT32 fmt_trans_en;				///< [w] 0x64 4:2:0 source to 4:2:2 stream
	UINT32 engine_idx;				///< 0x68
} KDRV_VDOJPGE_PARAM;

typedef struct {
    KDRV_VDOJPGE_STATUS status;
    UINT32 job_id;

    UINT32 bs_len;					///< header + scan bytes
    UINT32 reserved;					///< 0
    UINT32 bs_offset;					///< as KDRV_VDOJPGE_PARAM.bs_offset
}KDRV_VDOJPGE_RESULT;

/* VDOJPGE_SET_JPEG_RC / VDOJPGE_GET_JPEG_RC (NA51103 vendor layout) */
typedef struct {
	UINT32 enable;					///< 0: fixed quality (the frame's quality)
	UINT32 base_qp;					///< initial quality 1..100
	UINT32 vbr_mode;				///< 0: CBR, 1: VBR
	UINT32 min_quality;				///< 1..100, 0: no limit
	UINT32 max_quality;				///< 1..100, 0: no limit
	UINT32 bitrate;					///< bits per second
	UINT32 frame_rate_base;				///< frame rate = base / incr
	UINT32 frame_rate_incr;
} KDRV_VDOJPGE_RC;

/* VDOJPGE_GET_CHIP_INFO */
typedef struct {
	UINT8 chip;
	UINT8 engine;
	UINT8 chan;
} KDRV_VDOJPGE_CHIP_INFO;

typedef enum {
	VDOJPGE_SET_JPEG_FREQ,					///< 0 set JPEG engine freq
	VDOJPGE_SET_JPEG_INFO,					///< 1
	VDOJPGE_SET_JPEG_RC,					///< 2 KDRV_VDOJPGE_RC
	VDOJPGE_SET_JPEG_CB_FUN,				///< 3 set JPEG callback function, value type is KDRV_CALLBACK_FUNC
	VDOJPGE_SET_JPEG_PARAM	,				///< 4 set JPEG parameters, value type is KDRV_VDOJPGE_PARAM
	VDOJPGE_SET_JPEG_OSG_WIN,				///< 5 (not supported)
	VDOJPGE_SET_JPEG_OSG_RGB,				///< 6 (not supported)
	VDOJPGE_SET_JPEG_OSG_PAL,				///< 7 (not supported)
	ENUM_DUMMY4WORD(KDRV_VDOJPGE_SET_PARAM_ID)
} KDRV_VDOJPGE_SET_PARAM_ID;

typedef enum {
	VDOJPGE_GET_JPEG_RC,					///< 0 KDRV_VDOJPGE_RC
	VDOJPGE_GET_JPEG_OSG_WIN,				///< 1 (not supported)
	VDOJPGE_GET_JPEG_OSG_RGB,				///< 2 (not supported)
	VDOJPGE_GET_JPEG_OSG_PAL,				///< 3 (not supported)
	VDOJPGE_GET_JPEG_FREQ, 					///< 4 get JPEG engine frequency (MHz, UINT32)
	VDOJPGE_GET_CHIP_INFO,					///< 5 KDRV_VDOJPGE_CHIP_INFO
	VDOJPGE_GET_COUNTER,					///< 6 UINT32[4]: put, done, fail, timeout
	ENUM_DUMMY4WORD(KDRV_VDOJPGE_GET_PARAM_ID)
} KDRV_VDOJPGE_GET_PARAM_ID;

extern KDRV_VDOJPGE_RESULT  g_enc_result;
/*!
 * @fn INT32 kdrv_videoenc_jpeg_open(UINT32 chip, UINT32 engine)
 * @brief open hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_jpeg_open(UINT32 chip, UINT32 engine);

/*!
 * @fn INT32 kdrv_videoenc_jpeg_close(UINT32 chip, UINT32 engine)
 * @brief close hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_jpeg_close(UINT32 id);

/*!
 * @fn INT32 kdrv_videoenc_jpeg_trigger(KDRV_VDOJPGE_ID handler, KDRV_H26XENC_PARAM *p_enc_param,
								  VOID *p_cb_func,
								  VOID *user_data);
 * @brief trigger hardware engine
 * @param handler 				the handler of hardware
 * @param p_enc_param		 	the encode one frame settings
 * @param p_cb_func 			the callback function
 * @param user_data 			the private user data
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_jpeg_trigger(UINT32 id, VOID *p_user_data);

/*!
 * @fn INT32 kdrv_videoenc_jpeg_get(KDRV_VDOJPGE_ID handler, DEC_ID id, VOID *param)
 * @brief set parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_jpeg_get(UINT32 id, KDRV_VDOJPGE_GET_PARAM_ID parm_id, VOID *param);

/*!
 * @fn INT32 kdrv_videoenc_jpeg_set(KDRV_VDOJPGE_ID handler, DEC_ID id, VOID *param)
 * @brief get parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videoenc_jpeg_set(UINT32 id, KDRV_VDOJPGE_SET_PARAM_ID parm_id, VOID *param);


/*
 * The engine-level exports of kdrv_jpg.ko (vendor signatures; io_addr is
 * the engine's mapped register base, a pointer-sized value as in the
 * vendor AArch64 build, see jpeg_get_config(JPEG_CONFIG_ID_IOADDR), which
 * can only answer it in AArch32: 0 in AArch64).
 * Return 0 / E_OK on success, negative (E_SYS -5, E_NOSPT -17) on error.
 */
#define JPEG_CONFIG_ID_CHECK_DMA_IDLE	0	/* 1: check DMA idle before a reset */
#define JPEG_CONFIG_ID_FREQ		1	/* engine clock, MHz (240 / 320) */
#define JPEG_CONFIG_ID_IOADDR		2	/* open_kdrv_jpg only: the register base */
INT32 jpeg_open(UINT32 chip, UINT32 engine, unsigned long io_addr);
INT32 jpeg_close(UINT32 chip, UINT32 engine, unsigned long io_addr);
UINT32 jpeg_get_bssize(unsigned long io_addr);
INT32 jpeg_set_config(UINT32 cfg_id, UINT32 value);
UINT32 jpeg_get_config(UINT32 cfg_id);
/* the engine's 7 rho counters (zero coefficients at Q/8 .. 8Q) */
void jpeg_get_brcinfo(UINT32 *p_rho, unsigned long io_addr);

#endif
