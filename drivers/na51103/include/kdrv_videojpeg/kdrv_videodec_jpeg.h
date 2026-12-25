/* SPDX-License-Identifier: GPL-2.0 */
/*
 * From the Novatek NA51068 HDAL SDK (code/hdal/drivers/k_driver/include/kdrv_videojpeg/kdrv_videodec_jpeg.h),
 * plus the JPEG decode job, result and software-decoder layouts and the
 * three-argument trigger of NA51103's kdrv_jpg.ko (docs/jpeg.md): the kdrv API between the encoder/decoder drivers and the
 * kflow modules.  open_kdrv_venc / open_kdrv_jpg implement it, kflow_videoenc
 * and kflow_videodec use it.
 */
/**
 * @file kdrv_videodec_jpeg.h
 * @brief type definition of KDRV API.
 * @author ALG2
 * @date in the year 2019
 */

#ifndef __KDRV_VIDEODEC_JPEG_H__
#define __KDRV_VIDEODEC_JPEG_H__

#include "kwrap/type.h"
#include "kdrv_type.h"

typedef enum {
	KDRV_VDODEC_ID_1,							///< video decoder ID 1
	KDRV_VDODEC_ID_MAX,              			///< video decoder ID maximum
	ENUM_DUMMY4WORD(KDRV_VDODEC_ID)
} KDRV_VDODEC_ID;

typedef enum {
	KDRV_VDODEC_YUV420 = 0,
	KDRV_VDODEC_YUV422,
	ENUM_DUMMY4WORD(KDRV_VDODEC_YUVFMT)
} KDRV_VDODEC_YUVFMT;

/*********** decode init ***********/
typedef struct {
	UINT32 width;								///<[w] decode image width
	UINT32 height;								///<[w] decode image heght
	UINT32 desc_addr;							///<[w] decode header address (sps + pps)
	UINT32 desc_size;							///<[w] decode header size
	UINT32 buf_addr;							///<[w] decoder internal buffer starting address
	UINT32 buf_size;							///<[w] decoder internal buffer size
	UINT32 display_width;						///<[w] display source width, e.g. 720 x 480, uiWidth = 736, uiDisplayWidth = 720
} KDRV_VDODEC_INIT;

/*********** decode one frame ***********/
typedef struct {
	UINT32 bs_addr;								///<[w] bit-stream address
	UINT32 bs_size;								///<[w] bit-stream size
	UINT32 y_addr;								///<[w] raw y address
	UINT32 c_addr;								///<[w] raw uv address
	UINT32 raw_size;							///<[w] raw buffer size
	UINT32 jpeg_hdr_addr;						///<[w] bit-stream header address (JPEG)
	UINT32 uiWidth;								///<[r] return decoded image width
	UINT32 uiHeight;							///<[r] return decoded image height
	UINT32 yuv_fmt;								///<[r] return decoded image format
	UINT32 errorcode;							///<[r] return error code
	UINT32 fd;                                  ///<[w] record kflow fd
	UINT32 job_id;
	//KDRV_VDODEC_REFFRMCB vRefFrmCb;
} KDRV_VDODEC_PARAM;

typedef struct {
	UINT32 hdr_bs_addr;		///< [input]  : decode sps/pps heeader biststream addr
	UINT32 hdr_bs_len;		///< [input]  : decode sps/pps heeader biststream size
	UINT32 width;			///< [output] : return width
	UINT32 height;			///< [output] : return height
	UINT32 size;			///< [output] : return memory requirement size
} KDRV_VDODEC_MEM_INFO;

typedef struct {
	BOOL   present_flag;													///< VUI present flag, 0 : vui not encoded, 1 : vui encoded and parameter return as below.
	UINT32 sar_width;                                                       ///< Horizontal size of the sample aspect ratio. default: 0, range: 0~65535
	UINT32 sar_height;                                                      ///< Vertical size of the sample aspect rat. default: 0, range: 0~65535
	UINT8 matrix_coef;                                                      ///< Matrix coefficients are used to derive the luma and Chroma signals from green, blue, and red primaries. default: 2, range: 0~255
	UINT8 transfer_characteristics;                                         ///< The opto-electronic transfers characteristic of the source pictures. default: 2, range: 0~255
	UINT8 colour_primaries;                                                 ///< Chromaticity coordinates the source primaries. default: 2, range: 0~255
	UINT8 video_format;                                                     ///< Indicate the representation of pictures. default: 5, range: 0~7
	UINT8 color_range;                                                      ///< Indicate the black level and range of the luma and Chroma signals. default: 0, range: 0~1 (0: Not full range, 1: Full range)
	BOOL timing_present_flag;                                               ///< timing info present flag. default: 0, range: 0~1 (0: disable, 1: enable)
} KDRV_VDODEC_VUI_INFO;

typedef enum {
	VDODEC_SET_INIT,							///< set init decode info
	VDODEC_SET_CODEC,						    ///< set channel codec type
	VDODEC_SET_JPEG_FREQ,						///< set JPEG engine frequency
	VDODEC_SET_CLOSE,							///< set video decode channe close
	VDODEC_SET_CB_FUNC,				         	///< set video decode callback
	ENUM_DUMMY4WORD(KDRV_VDODEC_SET_PARAM_ID)
} KDRV_VDODEC_SET_PARAM_ID;

typedef enum {
	VDODEC_GET_JPEG_FREQ, 						///< get JPEG engine frequency
	VDODEC_GET_MEM_SIZE,						///< get video memory size
	VDODEC_GET_VUI_INFO,
	VDODEC_GET_JPEG_INFO,
	ENUM_DUMMY4WORD(KDRV_VDODEC_GET_PARAM_ID)
}KDRV_VDODEC_GET_PARAM_ID;

/*!
 * @fn INT32 kdrv_videodec_open(UINT32 chip, UINT32 engine)
 * @brief open hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videodec_jpeg_open(UINT32 chip, UINT32 engine);

/*!
 * @fn INT32 kdrv_videodec_close(UINT32 chip, UINT32 engine)
 * @brief close hardware engine
 * @param chip		the chip id of hardware
 * @param engine	the engine id of hardware
 * @return return 0 on success, -1 on error
 */
//INT32 kdrv_videodec_close(UINT32 chip, UINT32 engine);
INT32 kdrv_videodec_jpeg_close(UINT32 handle);

/*!
 * @fn INT32 kdrv_videodec_trigger(KDRV_VDODEC_ID handler, KDRV_VDODEC_PARAM *p_dec_param,
								  USR_CALLBACK_FUNC *p_cb_func,
								  VOID *user_data);
 * @brief trigger hardware engine
 * @param handler 				the handler of hardware
 * @param p_enc_info		 	the decode one frame settings
 * @param p_cb_func 			the callback function
 * @param user_data 			the private user data
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videodec_jpeg_trigger(UINT32 handle, VOID *p_param, VOID *p_user_data);
						  //KDRV_CALLBACK_FUNC *p_cb_func,
						  //VOID *p_user_data);

/*!
 * @fn INT32 kdrv_videodec_get(UINT32 handler, DEC_ID id, VOID *param)
 * @brief set parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videodec_jpeg_get(UINT32 handle, KDRV_VDODEC_GET_PARAM_ID parm_id, VOID *param);

/*!
 * @fn INT32 kdrv_videodec_set(KDRV_VDODEC_ID handler, DEC_ID id, VOID *param)
 * @brief get parameters to hardware engine
 * @param handler	the handler of hardware
 * @param id 		the id of parameters
 * @param param 	the parameters
 * @return return 0 on success, -1 on error
 */
INT32 kdrv_videodec_jpeg_set(UINT32 handle, KDRV_VDODEC_SET_PARAM_ID parm_id, VOID *param);


/*
 * NA51103 kdrv_jpg.ko JPEG decode (docs/jpeg.md). kdrv_videodec_jpeg_trigger
 * (handle, KDRV_VDOJPGD_PARAM *, user_data) queues one picture; the
 * callback set with VDODEC_SET_CB_FUNC (KDRV_CALLBACK_FUNC) gets
 * (KDRV_VDOJPGD_RESULT *, user_data). Without a callback it waits.
 */
/*
 * Offsets are the AArch32 ones; the kernel virtual addresses are longs
 * (the vendor AArch64 kflow_videodec.ko 0x01002200 fills an NBD-style
 * block with the addresses as longs; the layout here is ours, both ends
 * being open modules).
 */
typedef struct {
	UINT32 reserved0;		///< 0x00
	UINT32 bs_ddr_id;		///< [w] 0x04
	UINT32 bs_addr[2];		///< [w] 0x08 bitstream physical address; [1]: the part that wrapped the ring buffer (its start), 0 none
	UINT32 bs_from_ep;		///< [w] 0x10 bitstream in a PCIe endpoint's memory (not supported)
	UINT32 bs_size[2];		///< [w] 0x14
	UINT32 dst_ddr_id;		///< [w] 0x1c
	UINT32 y_addr;			///< [w] 0x20 output Y physical address
	UINT32 c_addr;			///< [r] 0x24 output CbCr: y_addr + ALIGN64(w) * ALIGN16(h)
	unsigned long y_addr_va;	///< [w] 0x28 output kernel virtual address (software decoder)
	UINT32 raw_size;		///< [w] 0x2c output buffer size
	unsigned long bs_addr_va;	///< [w] 0x30 bitstream kernel virtual address
	UINT32 width;			///< [r] 0x34
	UINT32 height;			///< [r] 0x38
	UINT32 yuv_fmt;			///< [r] 0x3c 4: YUV420, 1: YUV422
	UINT32 reserved16;
	UINT32 reserved17;
	UINT32 job_id;			///< [w] 0x48
} KDRV_VDOJPGD_PARAM;

typedef struct {
	UINT32 status;			///< 0 or 0xffff (KDRV_VDOJPGE_FAIL)
	UINT32 job_id;
	UINT32 width, height;		///< picture
	UINT32 bg_width, bg_height;	///< buffer: ALIGN64(width) x ALIGN16(height)
	UINT32 dst_fmt;			///< 4 (vendor constant)
} KDRV_VDOJPGD_RESULT;

/* kdrv_videodec_jpeg_get ids of NA51103 (VDODEC_GET_MEM_SIZE / _JPEG_INFO there) */
#define VDODEC_GET_JPEG_SHIFT_OFFSET	VDODEC_GET_MEM_SIZE	/* 1: KDRV_VDOJPGD_SHIFT */
#define VDODEC_GET_JPEG_CHIP_INFO	VDODEC_GET_JPEG_INFO	/* 3: KDRV_VDOJPGE_CHIP_INFO */

typedef struct {			/* 16 bytes (AArch64 kdrv_jpg.ko: 32, offset at 24) */
	unsigned long bs_addr_va;	///< [w] JPEG
	unsigned long bs_addr_pa;	///< [w]
	unsigned long bs_size;		///< [w]
	UINT32 offset;			///< [r] move the JPEG this far so its scan data is word aligned
} KDRV_VDOJPGD_SHIFT;

/*
 * kdrv_videodec_jpeg_set ids of the AArch64 kdrv_jpg.ko (0.3.57-1): the
 * work buffer its engine decodes 4:2:2 pictures into (module parameter
 * hw_dec_yuv422) before converting them to 4:2:0; from user space through
 * kflow_videodec's VDODEC_IOCTL_SET/RELEASE_JPEG_WK_BUF. chip and engine
 * must be 0, addr_pa and size not 0; release names the buffer set.
 */
#define VDODEC_SET_YUV422_WORKBUF	5
#define VDODEC_RELEASE_YUV422_WORKBUF	6

typedef struct {			/* 12 bytes (AArch64: 16) */
	UINT8 chip;
	UINT8 engine;
	UINT32 size;
	unsigned long addr_pa;
} KDRV_VDOJPGD_WORKBUF;

/* the software decoder kdrv_jpgdec.ko registers with jpeg_register_func() */
typedef struct JpgSWDec_s {
	unsigned int img_width;		///< [r]
	unsigned int img_height;	///< [r]
	unsigned int bg_width;		///< [r]
	unsigned int bg_height;		///< [r]
	unsigned int uv_swap;		///< [w] jpeg_dec_uv_swap
	unsigned char *jpeg_hdr_addr;	///< [w] JPEG (kernel virtual)
	unsigned int bs_size;		///< [w]
	unsigned char *yuv_addr_va;	///< [w] output, YUV420 semi-planar
	unsigned int raw_size;		///< [w]
	int error_type;			///< [r] 0: ok
} JpgSWDec;

typedef struct {
	int (*jpg_sw_dec)(JpgSWDec *dec_param);
} JPEG_SW_DEC_FUNC;

int jpeg_register_func(JPEG_SW_DEC_FUNC *func);
void jpeg_deregister_func(void);

#endif
