/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: basic types, result codes, unit/port ids, video and audio
 * frame and bitstream descriptors.
 *
 * This header declares the same public API as Novatek's HDAL (names, values
 * and structure layouts are what applications compile against); the text is
 * ours. It builds for 32- and 64-bit targets:
 *
 *  - UINT32/INT32 are always 32 bits (uint32_t/int32_t). Novatek's older
 *    headers made them "long", which is 64 bits on AArch64.
 *  - Physical addresses and memory-block handles are UINTPTR (pointer sized),
 *    as in Novatek's later 64-bit HDAL. On 32-bit ARM UINTPTR is 32 bits, so
 *    every layout there is the vendor's 32-bit layout.
 */
#ifndef _HD_TYPE_H_
#define _HD_TYPE_H_

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "hd_chip.h"

#ifndef TRUE
#define TRUE	1
#endif
#ifndef FALSE
#define FALSE	0
#endif
#ifndef NULL
#define NULL	((void *)0)
#endif

/* Alignment helpers; base must be a power of two. */
#define ALIGN_FLOOR(value, base)	((value) & ~((base) - 1))
#define ALIGN_ROUND(value, base)	ALIGN_FLOOR((value) + ((base) / 2), base)
#define ALIGN_CEIL(value, base)		ALIGN_FLOOR((value) + ((base) - 1), base)

#define ALIGN_ROUND_64(a)	ALIGN_ROUND(a, 64)
#define ALIGN_ROUND_32(a)	ALIGN_ROUND(a, 32)
#define ALIGN_ROUND_16(a)	ALIGN_ROUND(a, 16)
#define ALIGN_ROUND_8(a)	ALIGN_ROUND(a, 8)
#define ALIGN_ROUND_4(a)	ALIGN_ROUND(a, 4)
#define ALIGN_CEIL_64(a)	ALIGN_CEIL(a, 64)
#define ALIGN_CEIL_32(a)	ALIGN_CEIL(a, 32)
#define ALIGN_CEIL_16(a)	ALIGN_CEIL(a, 16)
#define ALIGN_CEIL_8(a)		ALIGN_CEIL(a, 8)
#define ALIGN_CEIL_4(a)		ALIGN_CEIL(a, 4)
#define ALIGN_FLOOR_64(a)	ALIGN_FLOOR(a, 64)
#define ALIGN_FLOOR_32(a)	ALIGN_FLOOR(a, 32)
#define ALIGN_FLOOR_16(a)	ALIGN_FLOOR(a, 16)
#define ALIGN_FLOOR_8(a)	ALIGN_FLOOR(a, 8)
#define ALIGN_FLOOR_4(a)	ALIGN_FLOOR(a, 4)

/* Compile-time check usable at file scope (pre-C11 style). */
#define ASSERT_CONCAT_(a, b)	a##b
#define ASSERT_CONCAT(a, b)	ASSERT_CONCAT_(a, b)
#if defined(__COUNTER__)
#define STATIC_ASSERT(expr) \
	enum { ASSERT_CONCAT(FAILED_STATIC_ASSERT_, __COUNTER__) = 1 / (expr) }
#else
#define STATIC_ASSERT(expr) \
	enum { ASSERT_CONCAT(FAILED_STATIC_ASSERT_, __LINE__) = 1 / (expr) }
#endif

/* Last enumerator of every HDAL enum: forces a 4-byte enum. */
#define ENUM_DUMMY4WORD(name)	E_##name = 0x10000000

typedef void			VOID;
typedef int			BOOLEAN;
typedef uint64_t		UINT64;
typedef int64_t			INT64;
typedef uint32_t		UINT32;
typedef int32_t			INT32;
typedef uint16_t		UINT16;
typedef int16_t			INT16;
typedef uint8_t			UINT8;
typedef int8_t			INT8;
typedef unsigned int		UINT;
typedef signed int		INT;
typedef float			FLOAT;
typedef double			DOUBLE;
typedef char			CHAR;
typedef unsigned int		BOOL;
typedef uintptr_t		UINTPTR;	/* physical address / handle */
typedef intptr_t		INTPTR;
typedef unsigned long		ULONG;
typedef signed long		LONG;

#define MAKE_UINT16_UINT16(h, l) \
	(((((UINT32)(h)) & 0x0000ffff) << 16) | (((UINT32)(l)) & 0x0000ffff))
#define GET_HI_UINT32(v)	((UINT32)((v) >> 32))
#define GET_LO_UINT32(v)	((UINT32)(v))
#define GET_HI_UINT16(v)	((((UINT32)(v)) >> 16) & 0x0000ffff)
#define GET_LO_UINT16(v)	(((UINT32)(v)) & 0x0000ffff)
#define MAKEFOURCC(ch0, ch1, ch2, ch3) \
	((UINT32)(UINT8)(ch0) | ((UINT32)(UINT8)(ch1) << 8) | \
	 ((UINT32)(UINT8)(ch2) << 16) | ((UINT32)(UINT8)(ch3) << 24))

/* Points and rectangles, unsigned and signed. */
typedef struct _HD_UPOINT {
	UINT32 x;
	UINT32 y;
} HD_UPOINT;

typedef struct _HD_URECT {
	UINT32 x;
	UINT32 y;
	UINT32 w;
	UINT32 h;
} HD_URECT;

typedef struct _HD_IPOINT {
	INT32 x;
	INT32 y;
} HD_IPOINT;

typedef struct _HD_IRECT {
	INT32 x;
	INT32 y;
	INT32 w;
	INT32 h;
} HD_IRECT;

/* A physical buffer: start (page aligned) and size. */
typedef struct _HD_BUFINFO {
	UINTPTR phy_addr;
	UINT32 buf_size;
} HD_BUFINFO;

/* Result of every HDAL call: 0 or a negative error. */
typedef enum _HD_RESULT {
	HD_OK			= 0,
	HD_ERR_NOT_SUPPORT	= -1,	/* not supported by this unit or build */

	HD_ERR_NG		= -10,	/* generic failure */
	HD_ERR_SYS		= -11,	/* operating-system call failed */
	HD_ERR_DRV		= -12,	/* kernel driver refused */
	HD_ERR_NOT_ALLOW	= -13,
	HD_ERR_ABORT		= -14,
	HD_ERR_TIMEDOUT		= -15,
	HD_ERR_FAIL		= -19,

	HD_ERR_INIT		= -20,	/* already initialised */
	HD_ERR_UNINIT		= -21,	/* not initialised */
	HD_ERR_STATE		= -22,	/* wrong state for this call */
	HD_ERR_TERM		= -23,
	HD_ERR_NOT_OPEN		= -24,
	HD_ERR_ALREADY_OPEN	= -25,
	HD_ERR_NOT_START	= -26,
	HD_ERR_ALREADY_START	= -27,
	HD_ERR_NOT_BIND		= -28,
	HD_ERR_ALREADY_BIND	= -29,

	HD_ERR_UNIQUE		= -30,
	HD_ERR_DEV		= -31,	/* bad device id */
	HD_ERR_IO		= -32,	/* bad in/out id */
	HD_ERR_PATH		= -33,	/* bad path id */
	HD_ERR_PARAM		= -34,	/* bad parameter id or value */
	HD_ERR_INV		= -35,
	HD_ERR_LIMIT		= -36,	/* out of the supported range */
	HD_ERR_NULL_PTR		= -37,
	HD_ERR_NO_CONFIG	= -38,
	HD_ERR_NO_DRV_CONFIG	= -39,

	HD_ERR_RESOURCE		= -40,
	HD_ERR_NOT_AVAIL	= -41,
	HD_ERR_NOT_FOUND	= -42,
	HD_ERR_EOL		= -43,
	HD_ERR_IN_USE		= -44,
	HD_ERR_NOT_USE		= -45,
	HD_ERR_LOCKED		= -46,
	HD_ERR_DELETED		= -47,

	HD_ERR_HEAP		= -50,
	HD_ERR_NOMEM		= -51,
	HD_ERR_NOBUF		= -52,
	HD_ERR_SIGN		= -53,	/* descriptor has the wrong signature */
	HD_ERR_BAD_DATA		= -54,
	HD_ERR_OVERRUN		= -55,
	HD_ERR_UNDERRUN		= -56,

	HD_ERR_INLINE_SUCCESS	= -90,
	HD_ERR_INTERMEDIATE	= -91,
	HD_ERR_DEFERRED_SUCCESS	= -92,
	HD_ERR_DEFERRED		= -93,
	HD_ERR_INV_PTR		= -94,
	HD_ERR_USER		= -99,	/* first unit-specific code */
} HD_RESULT;

/*
 * Units ("DAL") and their devices. A unit device is base + device index;
 * the 32-bit port ids below are (unit device << 16) | port.
 */
typedef unsigned int HD_DAL;

#define HD_DAL_AUDIOCAP_COUNT	16
#define HD_DAL_AUDIOOUT_COUNT	16
#define HD_DAL_AUDIOENC_COUNT	16
#define HD_DAL_AUDIODEC_COUNT	16
#define HD_DAL_VIDEOCAP_COUNT	64
#define HD_DAL_VIDEOPROC_COUNT	512
#define HD_DAL_VIDEOOUT_COUNT	16
#define HD_DAL_VIDEOENC_COUNT	16
#define HD_DAL_VIDEODEC_COUNT	16
#define HD_DAL_GFX_COUNT	16

#define HD_DAL_AUDIOCAP_BASE	0x1000
#define HD_DAL_AUDIOOUT_BASE	0x1100
#define HD_DAL_AUDIOENC_BASE	0x1200
#define HD_DAL_AUDIODEC_BASE	0x1300
#define HD_DAL_VIDEOCAP_BASE	0x2000
#define HD_DAL_VIDEOOUT_BASE	0x2100
#define HD_DAL_VIDEOENC_BASE	0x2200
#define HD_DAL_VIDEODEC_BASE	0x2300
#define HD_DAL_VIDEOPROC_BASE	0x2400
#define HD_DAL_VIDEOPROC_EXTEND_BASE	0x2500	/* videoproc devices 256..511 */

#define HD_DAL_AUDIOCAP(did)	(HD_DAL_AUDIOCAP_BASE + (did))
#define HD_DAL_AUDIOOUT(did)	(HD_DAL_AUDIOOUT_BASE + (did))
#define HD_DAL_AUDIOENC(did)	(HD_DAL_AUDIOENC_BASE + (did))
#define HD_DAL_AUDIODEC(did)	(HD_DAL_AUDIODEC_BASE + (did))
#define HD_DAL_VIDEOCAP(did)	(HD_DAL_VIDEOCAP_BASE + (did))
#define HD_DAL_VIDEOOUT(did)	(HD_DAL_VIDEOOUT_BASE + (did))
#define HD_DAL_VIDEOENC(did)	(HD_DAL_VIDEOENC_BASE + (did))
#define HD_DAL_VIDEODEC(did)	(HD_DAL_VIDEODEC_BASE + (did))
#define HD_DAL_VIDEOPROC(did)	(HD_DAL_VIDEOPROC_BASE + (did))

#define HD_DAL_AUDIOCAP_MAX	(HD_DAL_AUDIOCAP_BASE + HD_DAL_AUDIOCAP_COUNT - 1)
#define HD_DAL_AUDIOOUT_MAX	(HD_DAL_AUDIOOUT_BASE + HD_DAL_AUDIOOUT_COUNT - 1)
#define HD_DAL_AUDIOENC_MAX	(HD_DAL_AUDIOENC_BASE + HD_DAL_AUDIOENC_COUNT - 1)
#define HD_DAL_AUDIODEC_MAX	(HD_DAL_AUDIODEC_BASE + HD_DAL_AUDIODEC_COUNT - 1)
#define HD_DAL_VIDEOCAP_MAX	(HD_DAL_VIDEOCAP_BASE + HD_DAL_VIDEOCAP_COUNT - 1)
#define HD_DAL_VIDEOOUT_MAX	(HD_DAL_VIDEOOUT_BASE + HD_DAL_VIDEOOUT_COUNT - 1)
#define HD_DAL_VIDEOENC_MAX	(HD_DAL_VIDEOENC_BASE + HD_DAL_VIDEOENC_COUNT - 1)
#define HD_DAL_VIDEODEC_MAX	(HD_DAL_VIDEODEC_BASE + HD_DAL_VIDEODEC_COUNT - 1)
#define HD_DAL_VIDEOPROC_MAX	(HD_DAL_VIDEOPROC_BASE + HD_DAL_VIDEOPROC_COUNT - 1)

/* Answer of every unit's *_PARAM_DEVCOUNT query. */
typedef struct _HD_DEVCOUNT {
	UINT32 max_dev_count;
} HD_DEVCOUNT;

/*
 * Port ids: bits 31..16 the unit device, then either 0xffff (the device's
 * control port), (input + 1) << 8, or output + 1.
 */
typedef unsigned int HD_IO;

#define HD_OUT_BASE	0x01
#define HD_OUT_MAX	(HD_OUT_BASE + 128 - 1)
#define HD_OUT(i)	(HD_OUT_BASE + (i))
#define HD_IN_BASE	0x01
#define HD_IN_MAX	(HD_IN_BASE + 128 - 1)
#define HD_IN(i)	(HD_IN_BASE + (i))
#define HD_CTRL		0xffff

#define HD_PORT_CTRL_(dal)	(((dal) << 16) | HD_CTRL)
#define HD_PORT_IN_(dal, i)	(((dal) << 16) | ((HD_IN(i) & 0x00ff) << 8))
#define HD_PORT_OUT_(dal, o)	(((dal) << 16) | (HD_OUT(o) & 0x00ff))

#define HD_VIDEOCAP_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_VIDEOCAP(dev_id))
#define HD_VIDEOCAP_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_VIDEOCAP(dev_id), in_id)
#define HD_VIDEOCAP_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_VIDEOCAP(dev_id), out_id)
#define HD_VIDEOOUT_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_VIDEOOUT(dev_id))
#define HD_VIDEOOUT_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_VIDEOOUT(dev_id), in_id)
#define HD_VIDEOOUT_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_VIDEOOUT(dev_id), out_id)
#define HD_VIDEOENC_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_VIDEOENC(dev_id))
#define HD_VIDEOENC_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_VIDEOENC(dev_id), in_id)
#define HD_VIDEOENC_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_VIDEOENC(dev_id), out_id)
#define HD_VIDEODEC_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_VIDEODEC(dev_id))
#define HD_VIDEODEC_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_VIDEODEC(dev_id), in_id)
#define HD_VIDEODEC_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_VIDEODEC(dev_id), out_id)
#define HD_VIDEOPROC_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_VIDEOPROC(dev_id))
#define HD_VIDEOPROC_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_VIDEOPROC(dev_id), in_id)
#define HD_VIDEOPROC_OUT(dev_id, out_id)	HD_PORT_OUT_(HD_DAL_VIDEOPROC(dev_id), out_id)
#define HD_AUDIOCAP_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_AUDIOCAP(dev_id))
#define HD_AUDIOCAP_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_AUDIOCAP(dev_id), in_id)
#define HD_AUDIOCAP_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_AUDIOCAP(dev_id), out_id)
#define HD_AUDIOOUT_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_AUDIOOUT(dev_id))
#define HD_AUDIOOUT_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_AUDIOOUT(dev_id), in_id)
#define HD_AUDIOOUT_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_AUDIOOUT(dev_id), out_id)
#define HD_AUDIOENC_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_AUDIOENC(dev_id))
#define HD_AUDIOENC_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_AUDIOENC(dev_id), in_id)
#define HD_AUDIOENC_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_AUDIOENC(dev_id), out_id)
#define HD_AUDIODEC_CTRL(dev_id)		HD_PORT_CTRL_(HD_DAL_AUDIODEC(dev_id))
#define HD_AUDIODEC_IN(dev_id, in_id)		HD_PORT_IN_(HD_DAL_AUDIODEC(dev_id), in_id)
#define HD_AUDIODEC_OUT(dev_id, out_id)		HD_PORT_OUT_(HD_DAL_AUDIODEC(dev_id), out_id)

#define HD_GET_DEV(id)		((id) >> 16)
#define HD_GET_IN(id)		(((id) & 0xff00) >> 8)
#define HD_GET_OUT(id)		((id) & 0x00ff)
#define HD_GET_CTRL(id)		((id) & 0xffff)

/* An opened path: (unit device << 16) | (input << 8) | output, or a ctrl port. */
typedef UINT32 HD_PATH_ID;

typedef enum _HD_ISP_ID {
	HD_ISP_0 = 0,
	HD_ISP_1 = 1,
	HD_ISP_2 = 2,
	HD_ISP_3 = 3,
	HD_ISP_4 = 4,
	HD_ISP_5 = 5,
	HD_ISP_6 = 6,
	HD_ISP_7 = 7,
	HD_ISP_DONT_CARE = 0xffff,
	ENUM_DUMMY4WORD(HD_ISP_ID)
} HD_ISP_ID;

/* Device capability bits (SYSCAPS dev_caps). */
typedef enum _HD_DEVICE_CAPS {
	HD_CAPS_DEVCONFIG	= 0x00000001,
	HD_CAPS_DRVCONFIG	= 0x00000002,
	HD_CAPS_PATHCONFIG	= 0x00000004,
	HD_CAPS_LISTFUNC	= 0x00000008,
	HD_CAPS_ALL		= 0x000000ff,
	ENUM_DUMMY4WORD(HD_DEVICE_CAPS)
} HD_DEVICE_CAPS;

/* Video port capability bits (SYSCAPS in_caps/out_caps). */
typedef enum _HD_VIDEO_CAPS {
	HD_VIDEO_CAPS_AUTO_SYNC		= 0x00000001,
	HD_VIDEO_CAPS_RAW		= 0x00000002,
	HD_VIDEO_CAPS_COMPRESS		= 0x00000004,
	HD_VIDEO_CAPS_MB		= 0x00000008,
	HD_VIDEO_CAPS_YUV400		= 0x00000010,
	HD_VIDEO_CAPS_YUV420		= 0x00000020,
	HD_VIDEO_CAPS_YUV422		= 0x00000040,
	HD_VIDEO_CAPS_YUV444		= 0x00000080,
	HD_VIDEO_CAPS_CROP_WIN		= 0x00000100,
	HD_VIDEO_CAPS_CROP_AUTO		= 0x00000200,
	HD_VIDEO_CAPS_CAST_WIN		= 0x00000400,
	HD_VIDEO_CAPS_DIR_ROTATE180	= 0x00000800,
	HD_VIDEO_CAPS_SCALE_UP		= 0x00001000,
	HD_VIDEO_CAPS_SCALE_DOWN	= 0x00002000,
	HD_VIDEO_CAPS_FRC_UP		= 0x00004000,
	HD_VIDEO_CAPS_FRC_DOWN		= 0x00008000,
	HD_VIDEO_CAPS_DIR_MIRRORX	= 0x00010000,
	HD_VIDEO_CAPS_DIR_MIRRORY	= 0x00020000,
	HD_VIDEO_CAPS_DIR_ROTATER	= 0x00040000,
	HD_VIDEO_CAPS_DIR_ROTATEL	= 0x00080000,
	HD_VIDEO_CAPS_STAMP		= 0x00100000,
	HD_VIDEO_CAPS_MASK		= 0x00200000,
	HD_VIDEO_CAPS_ALL		= 0x00ffffff,
	ENUM_DUMMY4WORD(HD_VIDEO_CAPS)
} HD_VIDEO_CAPS;

/* Audio port capability bits. */
typedef enum _HD_AUDIO_CAPS {
	HD_AUDIO_CAPS_AUTO_SYNC		= 0x00000001,
	HD_AUDIO_CAPS_BITS_8		= 0x00000010,
	HD_AUDIO_CAPS_BITS_16		= 0x00000020,
	HD_AUDIO_CAPS_CH_MONO		= 0x00000100,
	HD_AUDIO_CAPS_CH_STEREO		= 0x00000200,
	HD_AUDIO_CAPS_CH_STEREO_PLANER	= 0x00000400,
	HD_AUDIO_CAPS_BITS_UP		= 0x00001000,
	HD_AUDIO_CAPS_BITS_DOWN		= 0x00002000,
	HD_AUDIO_CAPS_RESAMPLE_UP	= 0x00004000,
	HD_AUDIO_CAPS_RESAMPLE_DOWN	= 0x00008000,
	HD_AUDIO_CAPS_ALL		= 0x00ffffff,
	ENUM_DUMMY4WORD(HD_AUDIO_CAPS)
} HD_AUDIO_CAPS;

/* Chain of extra descriptors hanging off a frame or bitstream. */
typedef struct _HD_METADATA {
	UINT32 sign;
	struct _HD_METADATA *p_next;
} HD_METADATA;

typedef struct _HD_DIM {
	UINT32 w;
	UINT32 h;
} HD_DIM;

/*
 * Pixel formats. The value encodes: bits 31..28 the class (icon, index,
 * ARGB, RLE, raw, YUV, compressed NVX, NRX), 27..24 the plane count, 23..16
 * bits per pixel, 15..0 the layout (for raw: the Bayer start pixel).
 */
typedef enum _HD_VIDEO_PXLFMT {
	HD_VIDEO_PXLFMT_NONE		= 0,
	HD_VIDEO_PXLFMT_I1_ICON		= 0x01010001,
	HD_VIDEO_PXLFMT_I2_ICON		= 0x01020002,
	HD_VIDEO_PXLFMT_I4_ICON		= 0x01040004,
	HD_VIDEO_PXLFMT_I8_ICON		= 0x01080008,
	HD_VIDEO_PXLFMT_I1		= 0x11010001,
	HD_VIDEO_PXLFMT_I2		= 0x11020002,
	HD_VIDEO_PXLFMT_I4		= 0x11040004,
	HD_VIDEO_PXLFMT_I8		= 0x11080008,
	HD_VIDEO_PXLFMT_RGB888_PLANAR	= 0x23180888,
	HD_VIDEO_PXLFMT_RGB888		= 0x21180888,
	HD_VIDEO_PXLFMT_RGB565		= 0x21100565,
	HD_VIDEO_PXLFMT_RGBA5551	= 0x21105551,
	HD_VIDEO_PXLFMT_ARGB1555	= 0x21101555,
	HD_VIDEO_PXLFMT_ARGB4444	= 0x21104444,
	HD_VIDEO_PXLFMT_A4		= 0x21044000,
	HD_VIDEO_PXLFMT_ARGB4565	= 0x22404565,
	HD_VIDEO_PXLFMT_A8		= 0x21088000,
	HD_VIDEO_PXLFMT_ARGB8565	= 0x22188565,
	HD_VIDEO_PXLFMT_ARGB8888	= 0x21208888,
	HD_VIDEO_PXLFMT_RGB888_RLE	= 0x31180888,
	HD_VIDEO_PXLFMT_RGB565_RLE	= 0x31100565,
	HD_VIDEO_PXLFMT_RGBA5551_RLE	= 0x31105551,
	HD_VIDEO_PXLFMT_ARGB1555_RLE	= 0x31101555,
	HD_VIDEO_PXLFMT_ARGB8888_RLE	= 0x31208888,
	HD_VIDEO_PXLFMT_RAW8		= 0x41080000,
	HD_VIDEO_PXLFMT_RAW10		= 0x410a0000,
	HD_VIDEO_PXLFMT_RAW12		= 0x410c0000,
	HD_VIDEO_PXLFMT_RAW14		= 0x410e0000,
	HD_VIDEO_PXLFMT_RAW16		= 0x41100000,
	HD_VIDEO_PXLFMT_RAW8_SHDR2	= 0x42080000,
	HD_VIDEO_PXLFMT_RAW10_SHDR2	= 0x420a0000,
	HD_VIDEO_PXLFMT_RAW12_SHDR2	= 0x420c0000,
	HD_VIDEO_PXLFMT_RAW14_SHDR2	= 0x420e0000,
	HD_VIDEO_PXLFMT_RAW16_SHDR2	= 0x42100000,
	HD_VIDEO_PXLFMT_RAW8_SHDR3	= 0x43080000,
	HD_VIDEO_PXLFMT_RAW10_SHDR3	= 0x430a0000,
	HD_VIDEO_PXLFMT_RAW12_SHDR3	= 0x430c0000,
	HD_VIDEO_PXLFMT_RAW14_SHDR3	= 0x430e0000,
	HD_VIDEO_PXLFMT_RAW16_SHDR3	= 0x43100000,
	HD_VIDEO_PXLFMT_RAW8_SHDR4	= 0x44080000,
	HD_VIDEO_PXLFMT_RAW10_SHDR4	= 0x440a0000,
	HD_VIDEO_PXLFMT_RAW12_SHDR4	= 0x440c0000,
	HD_VIDEO_PXLFMT_RAW14_SHDR4	= 0x440e0000,
	HD_VIDEO_PXLFMT_RAW16_SHDR4	= 0x44100000,
	HD_VIDEO_PXLFMT_Y8		= 0x51080400,
	HD_VIDEO_PXLFMT_YUV400		= HD_VIDEO_PXLFMT_Y8,
	HD_VIDEO_PXLFMT_YUV420_PLANAR	= 0x530c0420,
	HD_VIDEO_PXLFMT_YUV420		= 0x520c0420,	/* Y plane + interleaved UV */
	HD_VIDEO_PXLFMT_YUV422_PLANAR	= 0x53100422,
	HD_VIDEO_PXLFMT_YUV422		= 0x52100422,
	HD_VIDEO_PXLFMT_YUV422_ONE	= 0x51100422,	/* packed, one plane */
	HD_VIDEO_PXLFMT_YUV444_PLANAR	= 0x53180444,
	HD_VIDEO_PXLFMT_YUV444		= 0x52180444,
	HD_VIDEO_PXLFMT_YUV444_ONE	= 0x51180444,
	HD_VIDEO_PXLFMT_YUV420_W8	= 0x520ca420,
	HD_VIDEO_PXLFMT_YUV420_MB	= 0x510cb420,
	HD_VIDEO_PXLFMT_YUV420_MB2	= 0x510cc420,
	HD_VIDEO_PXLFMT_YUV420_NVX1_H264 = 0x610c0420,
	HD_VIDEO_PXLFMT_YUV420_NVX1_H265 = 0x610c1420,
	HD_VIDEO_PXLFMT_YUV420_NVX2	= 0x610c2420,
	HD_VIDEO_PXLFMT_YUV420_NVX3	= 0x610c3420,
	HD_VIDEO_PXLFMT_YUV422_NVX3	= 0x61103422,
	HD_VIDEO_PXLFMT_NRX8		= 0xf1080000,
	HD_VIDEO_PXLFMT_NRX10		= 0xf10a0000,
	HD_VIDEO_PXLFMT_NRX12		= 0xf10c0000,
	HD_VIDEO_PXLFMT_NRX14		= 0xf10e0000,
	HD_VIDEO_PXLFMT_NRX16		= 0xf1100000,
	HD_VIDEO_PXLFMT_NRX8_SHDR2	= 0xf2080000,
	HD_VIDEO_PXLFMT_NRX10_SHDR2	= 0xf20a0000,
	HD_VIDEO_PXLFMT_NRX12_SHDR2	= 0xf20c0000,
	HD_VIDEO_PXLFMT_NRX14_SHDR2	= 0xf20e0000,
	HD_VIDEO_PXLFMT_NRX16_SHDR2	= 0xf2100000,
	HD_VIDEO_PXLFMT_NRX8_SHDR3	= 0xf3080000,
	HD_VIDEO_PXLFMT_NRX10_SHDR3	= 0xf30a0000,
	HD_VIDEO_PXLFMT_NRX12_SHDR3	= 0xf30c0000,
	HD_VIDEO_PXLFMT_NRX14_SHDR3	= 0xf30e0000,
	HD_VIDEO_PXLFMT_NRX16_SHDR3	= 0xf3100000,
	HD_VIDEO_PXLFMT_NRX8_SHDR4	= 0xf4080000,
	HD_VIDEO_PXLFMT_NRX10_SHDR4	= 0xf40a0000,
	HD_VIDEO_PXLFMT_NRX12_SHDR4	= 0xf40c0000,
	HD_VIDEO_PXLFMT_NRX14_SHDR4	= 0xf40e0000,
	HD_VIDEO_PXLFMT_NRX16_SHDR4	= 0xf4100000,
	ENUM_DUMMY4WORD(HD_VIDEO_PXLFMT)
} HD_VIDEO_PXLFMT;

#define HD_VIDEO_PXLFMT_DEFALUT		HD_VIDEO_PXLFMT_YUV420	/* sic: HDAL's spelling */
#define HD_VIDEO_PXLFMT_CLASS_MASK	0xf0000000
#define HD_VIDEO_PXLFMT_PLANE_MASK	0x0f000000
#define HD_VIDEO_PXLFMT_BPP_MASK	0x00ff0000
#define HD_VIDEO_PXLFMT_PIX_MASK	0x0000ffff
#define HD_VIDEO_PXLFMT_CLASS_ICON	0x0
#define HD_VIDEO_PXLFMT_CLASS_I		0x1
#define HD_VIDEO_PXLFMT_CLASS_ARGB	0x2
#define HD_VIDEO_PXLFMT_CLASS_RLE	0x3
#define HD_VIDEO_PXLFMT_CLASS_RAW	0x4
#define HD_VIDEO_PXLFMT_CLASS_YUV	0x5
#define HD_VIDEO_PXLFMT_CLASS_NVX	0x6
#define HD_VIDEO_PXLFMT_CLASS_NRX	0xf
#define HD_VIDEO_PXLFMT_CLASS(pxlfmt)	(((pxlfmt) & HD_VIDEO_PXLFMT_CLASS_MASK) >> 28)
#define HD_VIDEO_PXLFMT_PLANE(pxlfmt)	(((pxlfmt) & HD_VIDEO_PXLFMT_PLANE_MASK) >> 24)
#define HD_VIDEO_PXLFMT_BPP(pxlfmt)	(((pxlfmt) & HD_VIDEO_PXLFMT_BPP_MASK) >> 16)

/* Raw start pixel (low 16 bits of a RAW/NRX format). */
#define HD_VIDEO_PIX_BAYER_MASK		0xff00
#define HD_VIDEO_PIX_RGGB		0x0100
#define HD_VIDEO_PIX_RGGB_R		0x0100
#define HD_VIDEO_PIX_RGGB_GR		0x0101
#define HD_VIDEO_PIX_RGGB_GB		0x0102
#define HD_VIDEO_PIX_RGGB_B		0x0103
#define HD_VIDEO_PIX_RCCB		0x0200
#define HD_VIDEO_PIX_RCCB_RC		0x0200
#define HD_VIDEO_PIX_RCCB_CR		0x0201
#define HD_VIDEO_PIX_RCCB_CB		0x0202
#define HD_VIDEO_PIX_RCCB_BC		0x0203
#define HD_VIDEO_PIX_RGBIR		0x0300
#define HD_VIDEO_PIX_RGBIR_RIR		0x0300
#define HD_VIDEO_PIX_RGBIR_RG		0x0301
#define HD_VIDEO_PIX_RGBIR44		0x0400
#define HD_VIDEO_PIX_RGBIR44_RGBG_GIGI	0x0400
#define HD_VIDEO_PIX_RGBIR44_GBGR_IGIG	0x0401
#define HD_VIDEO_PIX_RGBIR44_GIGI_BGRG	0x0402
#define HD_VIDEO_PIX_RGBIR44_IGIG_GRGB	0x0403
#define HD_VIDEO_PIX_RGBIR44_BGRG_GIGI	0x0404
#define HD_VIDEO_PIX_RGBIR44_GRGB_IGIG	0x0405
#define HD_VIDEO_PIX_RGBIR44_GIGI_RGBG	0x0406
#define HD_VIDEO_PIX_RGBIR44_IGIG_GBGR	0x0407
#define HD_VIDEO_PXLFMT_PIX(pxlfmt)	((pxlfmt) & HD_VIDEO_PXLFMT_PIX_MASK)
#define HD_VIDEO_PXLFMT_TYPE(pxlfmt) \
	((pxlfmt) & (HD_VIDEO_PXLFMT_CLASS_MASK | HD_VIDEO_PXLFMT_PLANE_MASK | HD_VIDEO_PXLFMT_BPP_MASK))
#define HD_VIDEO_PXLFMT_MAKE_RAW(bpp, plane, stpx) \
	((HD_VIDEO_PXLFMT_CLASS_RAW << 28) | ((plane) << 24) | \
	 (((bpp) << 16) & HD_VIDEO_PXLFMT_BPP_MASK) | ((stpx) & HD_VIDEO_PXLFMT_PIX_MASK))
#define HD_VIDEO_PXLFMT_MAKE_NRX(bpp, plane, stpx) \
	((HD_VIDEO_PXLFMT_CLASS_NRX << 28) | ((plane) << 24) | \
	 (((bpp) << 16) & HD_VIDEO_PXLFMT_BPP_MASK) | ((stpx) & HD_VIDEO_PXLFMT_PIX_MASK))

/* Plane indexes into HD_VIDEO_FRAME's per-plane arrays. */
#define HD_VIDEO_MAX_PLANE	4
#define HD_VIDEO_PINDEX_I	0
#define HD_VIDEO_PINDEX_R	0
#define HD_VIDEO_PINDEX_G	1
#define HD_VIDEO_PINDEX_B	2
#define HD_VIDEO_PINDEX_A	3
#define HD_VIDEO_PINDEX_RGB	0
#define HD_VIDEO_PINDEX_ARGB	0
#define HD_VIDEO_PINDEX_Y	0
#define HD_VIDEO_PINDEX_U	1
#define HD_VIDEO_PINDEX_V	2
#define HD_VIDEO_PINDEX_UV	1
#define HD_VIDEO_PINDEX_YUV	0
#define HD_VIDEO_PINDEX_RAW	0
#define HD_VIDEO_PINDEX_NRX	0

/* Direction: mirror bits on top, rotation in degrees << 16 below. */
typedef unsigned int HD_VIDEO_DIR;
#define HD_VIDEO_DIR_NONE		0x00000000
#define HD_VIDEO_DIR_MIRRORX		0x10000000
#define HD_VIDEO_DIR_MIRRORY		0x20000000
#define HD_VIDEO_DIR_MIRRORXY		0x30000000
#define HD_VIDEO_DIR_ROTATE_MASK	0x01ffffff
#define HD_VIDEO_DIR_ROTATE_0		0x00000000
#define HD_VIDEO_DIR_ROTATE_90		0x005A0000
#define HD_VIDEO_DIR_ROTATE_180		0x00B40000
#define HD_VIDEO_DIR_ROTATE_270		0x010E0000
#define HD_VIDEO_DIR_ROTATE_360		0x01680000
#define HD_VIDEO_DIR_ROTATE(n)		((UINT32)((n) * 0x10000))
#define HD_VIDEO_DIR_DEFAULT		HD_VIDEO_DIR_NONE

/* Frame-rate conversion: destination rate << 16 | source rate. */
typedef unsigned int HD_VIDEO_FRC;
#define HD_VIDEO_FRC_RATIO(dst_fr, src_fr)	MAKE_UINT16_UINT16(dst_fr, src_fr)

typedef enum _HD_CROP_MODE {
	HD_CROP_OFF = 0,
	HD_CROP_ON,
	HD_CROP_AUTO,
	HD_CROP_MODE_MAX,
	ENUM_DUMMY4WORD(HD_CROP_MODE)
} HD_CROP_MODE;

/* A crop rectangle inside a coordinate space of size coord. */
typedef struct _HD_VIDEO_CROP {
	HD_DIM coord;
	HD_IRECT rect;
} HD_VIDEO_CROP;

typedef struct _HD_PALETTE_TBL {
	UINT32 sign;
	HD_METADATA *p_next;
	UINT32 reserved[1];
	HD_VIDEO_PXLFMT pxlfmt;
	UINT32 table_size;
	UINT32 *p_table;
} HD_PALETTE_TBL;

/*
 * A video frame in physical memory. sign is MAKEFOURCC('V','F','R','M');
 * pw/ph are plane sizes in pixels, loff the line offsets in bytes,
 * blk the memory block the frame lives in.
 */
typedef struct _HD_VIDEO_FRAME {
	UINT32 sign;
	HD_METADATA *p_next;
	UINT32 ddr_id;
	HD_VIDEO_PXLFMT pxlfmt;
	HD_DIM dim;
	UINT64 count;
	UINT64 timestamp;
	UINT32 pw[HD_VIDEO_MAX_PLANE];
	UINT32 ph[HD_VIDEO_MAX_PLANE];
	UINT32 loff[HD_VIDEO_MAX_PLANE];
	UINTPTR phy_addr[HD_VIDEO_MAX_PLANE];
	ULONG poc_info;
	ULONG reserved[7];
	UINTPTR blk;
} HD_VIDEO_FRAME;

typedef enum _HD_VIDEO_CODEC {
	HD_CODEC_TYPE_JPEG = 0,
	HD_CODEC_TYPE_H264,
	HD_CODEC_TYPE_H265,
	HD_CODEC_TYPE_RAW,
	HD_CODEC_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_VIDEO_CODEC)
} HD_VIDEO_CODEC;

typedef enum _H264_NALU_TYPE {
	H264_NALU_TYPE_SLICE = 1,
	H264_NALU_TYPE_DPA,
	H264_NALU_TYPE_DPB,
	H264_NALU_TYPE_DPC,
	H264_NALU_TYPE_IDR = 5,
	H264_NALU_TYPE_SEI,
	H264_NALU_TYPE_SPS = 7,
	H264_NALU_TYPE_PPS = 8,
	H264_NALU_TYPE_AUD,
	H264_NALU_TYPE_EOSEQ,
	H264_NALU_TYPE_EOSTREAM,
	H264_NALU_TYPE_FILL,
	H264_NALU_TYPE_SPSEXT,
	H264_NALU_TYPE_AUXILIARY,
	H264_NALU_TYPE_MAX,
	ENUM_DUMMY4WORD(H264_NALU_TYPE)
} H264_NALU_TYPE;

typedef enum _H265_NALU_TYPE {
	H265_NALU_TYPE_SLICE = 1,
	H265_NALU_TYPE_IDR = 19,
	H265_NALU_TYPE_VPS = 32,
	H265_NALU_TYPE_SPS = 33,
	H265_NALU_TYPE_PPS = 34,
	H265_NALU_TYPE_AUD = 35,
	H265_NALU_TYPE_EOS_NUT = 36,
	H265_NALU_TYPE_EOB_NUT = 37,
	H265_NALU_TYPE_SEI_PREFIX = 39,
	H265_NALU_TYPE_SEI_SUFFIX = 40,
	H265_NALU_TYPE_MAX,
	ENUM_DUMMY4WORD(H265_NALU_TYPE)
} H265_NALU_TYPE;

typedef enum _JPEG_PACK_TYPE {
	JPEG_PACK_TYPE_PIC,
	JPEG_PACK_TYPE_MAX,
	ENUM_DUMMY4WORD(JPEG_PACK_TYPE)
} JPEG_PACK_TYPE;

typedef union _HD_NALU_TYPE {
	H264_NALU_TYPE h264_type;
	JPEG_PACK_TYPE jpeg_type;
	H265_NALU_TYPE h265_type;
} HD_NALU_TYPE;

typedef enum _HD_SVC_LAYER_TYPE {
	HD_SVC_LAYER_1X = 0,
	HD_SVC_LAYER_2X,
	HD_SVC_LAYER_4X,
	HD_SVC_LAYER_MAX,
	ENUM_DUMMY4WORD(HD_SVC_LAYER_TYPE)
} HD_SVC_LAYER_TYPE;

typedef enum _HD_VIDEO_EVBR_STATE {
	HD_EVBR_STATE_MOTION = 0,
	HD_EVBR_STATE_STILL = 1,
	HD_EVBR_STATE_MAX,
	ENUM_DUMMY4WORD(HD_VIDEO_EVBR_STATE)
} HD_VIDEO_EVBR_STATE;

typedef enum _HD_FRAME_TYPE {
	HD_FRAME_TYPE_IDR,
	HD_FRAME_TYPE_I,
	HD_FRAME_TYPE_P,
	HD_FRAME_TYPE_KP,
	HD_FRAME_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_FRAME_TYPE)
} HD_FRAME_TYPE;

typedef struct _HD_VIDEO_BS_PSNR_INFO {
	UINT32 y_mse;
	UINT32 u_mse;
	UINT32 v_mse;
} HD_VIDEO_BS_PSNR_INFO;

typedef struct _HD_VIDEO_H264_BLOCK_PARTITION_INFO {
	UINT32 intra_16x16_mb_num;
	UINT32 intra_8x8_mb_Num;
	UINT32 intra_4x4_mb_num;
	UINT32 inter_mb_num;
	UINT32 skip_mb_num;
} HD_VIDEO_H264_BLOCK_PARTITION_INFO;

typedef struct _HD_VIDEO_H265_BLOCK_PARTITION_INFO {
	UINT32 intra_32x32_cu_num;
	UINT32 intra_16x16_cu_num;
	UINT32 intra_8x8_cu_num;
	UINT32 inter_64x64_cu_num;
	UINT32 inter_32x32_cu_num;
	UINT32 inter_16x16_cu_num;
	UINT32 skip_cu_num;
	UINT32 merge_cu_num;
} HD_VIDEO_H265_BLOCK_PARTITION_INFO;

typedef union _HD_VIDEO_BS_BLOCK_PARTITION_INFO {
	HD_VIDEO_H264_BLOCK_PARTITION_INFO h264_info;
	HD_VIDEO_H265_BLOCK_PARTITION_INFO h265_info;
} HD_VIDEO_BS_BLOCK_PARTITION_INFO;

/* One packet (NAL group) of an encoded picture. */
typedef struct _HD_VIDEO_BS_DATA {
	HD_NALU_TYPE pack_type;
	UINTPTR phy_addr;
	UINT32 size;
} HD_VIDEO_BS_DATA;

#define VENC_BS_PACK_MAX	4

/* Encoder output; sign is MAKEFOURCC('V','S','T','M'). */
typedef struct _HD_VIDEOENC_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	HD_VIDEO_CODEC vcodec_format;
	UINT32 pack_num;
	UINT64 timestamp;
	HD_FRAME_TYPE frame_type;
	HD_SVC_LAYER_TYPE svc_layer_type;
	HD_VIDEO_BS_DATA video_pack[VENC_BS_PACK_MAX];
	HD_VIDEO_BS_PSNR_INFO psnr_info;
	HD_VIDEO_BS_BLOCK_PARTITION_INFO blk_info;
	HD_VIDEO_EVBR_STATE evbr_state;
	UINT32 qp;
	UINT32 ddr_id;
	UINTPTR blk;
	UINT32 motion_ratio;
} HD_VIDEOENC_BS;

/* Decoder input; sign is MAKEFOURCC('V','S','T','M'). */
typedef struct _HD_VIDEODEC_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	HD_VIDEO_CODEC vcodec_format;
	UINT64 count;
	UINT64 timestamp;
	UINT32 ddr_id;
	UINTPTR phy_addr;
	UINT32 size;
	UINTPTR blk;
} HD_VIDEODEC_BS;

typedef enum _HD_AUDIO_SR {
	HD_AUDIO_SR_8000 = 8000,
	HD_AUDIO_SR_11025 = 11025,
	HD_AUDIO_SR_12000 = 12000,
	HD_AUDIO_SR_16000 = 16000,
	HD_AUDIO_SR_22050 = 22050,
	HD_AUDIO_SR_24000 = 24000,
	HD_AUDIO_SR_32000 = 32000,
	HD_AUDIO_SR_44100 = 44100,
	HD_AUDIO_SR_48000 = 48000,
	HD_AUDIO_SR_MAX_CNT = 9,
	ENUM_DUMMY4WORD(HD_AUDIO_SR)
} HD_AUDIO_SR;

typedef enum _HD_AUDIO_BIT_WIDTH {
	HD_AUDIO_BIT_WIDTH_8 = 8,
	HD_AUDIO_BIT_WIDTH_16 = 16,
	HD_AUDIO_BIT_WIDTH_MAX_CNT = 2,
	ENUM_DUMMY4WORD(HD_AUDIO_BIT_WIDTH)
} HD_AUDIO_BIT_WIDTH;

typedef enum _HD_AUDIO_SOUND_MODE {
	HD_AUDIO_SOUND_MODE_MONO = 1,
	HD_AUDIO_SOUND_MODE_STEREO = 2,
	HD_AUDIO_SOUND_MODE_STEREO_PLANAR = 3,
	HD_AUDIO_SOUND_MODE_MAX_CNT = 3,
	ENUM_DUMMY4WORD(HD_AUDIO_SOUND_MODE)
} HD_AUDIO_SOUND_MODE;

typedef enum _HD_AUDIO_MONO {
	HD_AUDIO_MONO_LEFT = 0,
	HD_AUDIO_MONO_RIGHT = 1,
	HD_AUDIO_MONO_MAX_CNT = 2,
	ENUM_DUMMY4WORD(HD_AUDIO_MONO)
} HD_AUDIO_MONO;

#define HD_AUDIO_MAX_CH	2

/* PCM audio; sign is MAKEFOURCC('A','F','R','M'). */
typedef struct _HD_AUDIO_FRAME {
	UINT32 sign;
	HD_METADATA *p_next;
	UINT32 ddr_id;
	UINT32 size;
	UINTPTR phy_addr[HD_AUDIO_MAX_CH];
	HD_AUDIO_BIT_WIDTH bit_width;
	HD_AUDIO_SOUND_MODE sound_mode;
	HD_AUDIO_SR sample_rate;
	UINT32 reserved1;
	UINT64 count;
	UINT64 timestamp;
	UINTPTR blk;
} HD_AUDIO_FRAME;

typedef enum _HD_AUDIO_CODEC {
	HD_AUDIO_CODEC_PCM = 1,
	HD_AUDIO_CODEC_AAC = 2,
	HD_AUDIO_CODEC_ADPCM = 3,
	HD_AUDIO_CODEC_ULAW = 4,
	HD_AUDIO_CODEC_ALAW = 5,
	HD_AUDIO_CODEC_MAX_CNT = 5,
	ENUM_DUMMY4WORD(HD_AUDIO_CODEC)
} HD_AUDIO_CODEC;

typedef struct _HD_AUDIO_CODEC_INFO {
	UINT32 is_support;
	HD_AUDIO_SR support_sr[HD_AUDIO_SR_MAX_CNT];
	HD_AUDIO_BIT_WIDTH support_bit[HD_AUDIO_BIT_WIDTH_MAX_CNT];
	HD_AUDIO_SOUND_MODE support_mode[HD_AUDIO_SOUND_MODE_MAX_CNT];
} HD_AUDIO_CODEC_INFO;

/* Encoded audio; sign is MAKEFOURCC('A','S','T','M'). */
typedef struct _HD_AUDIO_BS {
	UINT32 sign;
	HD_METADATA *p_next;
	HD_AUDIO_CODEC acodec_format;
	UINT64 timestamp;
	UINT32 size;
	UINT32 ddr_id;
	UINTPTR phy_addr;
	UINTPTR blk;
} HD_AUDIO_BS;

/*
 * On-screen graphics ports: they follow the 128 ports of a unit device.
 * Stamps and masks of a videoenc input (HD_VIDEOENC_IN(dev, HD_STAMP(i)),
 * HD_MASK(i)), of a videoout window (HD_VIDEOOUT_OUT(dev, HD_STAMP_EX(i)),
 * HD_MASK_EX(i)) and of a videocap channel (HD_VIDEOCAP_OUT(dev,
 * HD_MASK(i))). The counts are the chip's (hd_chip.h; each vendor library
 * takes exactly these ports): NA51103 32 extended stamps and 16 masks,
 * NA51068 64 and 8, which moves the masks.
 */
#if HD_CHIP == HD_CHIP_NA51068
#define HD_STAMP_EX_NUM		64
#define HD_MASK_NUM		8
#else
#define HD_STAMP_EX_NUM		32
#define HD_MASK_NUM		16
#endif
#define HD_STAMP_BASE		(HD_IN_MAX + 1)
#define HD_STAMP_MAX		(HD_STAMP_BASE + 32 - 1)
#define HD_STAMP(i)		(HD_STAMP_BASE + (i))
#define HD_STAMP_EX_BASE	(HD_STAMP_MAX + 1)
#define HD_STAMP_EX_MAX		(HD_STAMP_EX_BASE + HD_STAMP_EX_NUM - 1)
#define HD_STAMP_EX(i)		(HD_STAMP_EX_BASE + (i))
#define HD_MASK_BASE		(HD_STAMP_EX_MAX + 1)
#define HD_MASK_MAX		(HD_MASK_BASE + HD_MASK_NUM - 1)
#define HD_MASK(i)		(HD_MASK_BASE + (i))
#define HD_MASK_EX_BASE		(HD_MASK_MAX + 1)
#define HD_MASK_EX_MAX		(HD_MASK_EX_BASE + 16 - 1)
#define HD_MASK_EX(i)		(HD_MASK_EX_BASE + (i))

typedef enum _HD_OSG_MASK_TYPE {
	HD_OSG_MASK_TYPE_NULL,
	HD_OSG_MASK_TYPE_SOLID,
	HD_OSG_MASK_TYPE_HOLLOW,
	HD_OSG_MASK_TYPE_INVERSE,
	HD_OSG_MASK_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_OSG_MASK_TYPE)
} HD_OSG_MASK_TYPE;

typedef enum _HD_OSG_BUF_TYPE {
	HD_OSG_BUF_TYPE_NULL,
	HD_OSG_BUF_TYPE_SINGLE,
	HD_OSG_BUF_TYPE_PING_PONG,
	HD_OSG_BUF_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_OSG_BUF_TYPE)
} HD_OSG_BUF_TYPE;

typedef enum _HD_OSG_ALIGN_TYPE {
	HD_OSG_ALIGN_TYPE_TOP_LEFT,
	HD_OSG_ALIGN_TYPE_TOP_MIDDLE,
	HD_OSG_ALIGN_TYPE_TOP_RIGHT,
	HD_OSG_ALIGN_TYPE_CENTER_LEFT,
	HD_OSG_ALIGN_TYPE_CENTER_MIDDLE,
	HD_OSG_ALIGN_TYPE_CENTER_RIGHT,
	HD_OSG_ALIGN_TYPE_BOTTOM_LEFT,
	HD_OSG_ALIGN_TYPE_BOTTOM_MIDDLE,
	HD_OSG_ALIGN_TYPE_BOTTOM_RIGHT,
	HD_OSG_ALIGN_TYPE_MAX,
	ENUM_DUMMY4WORD(HD_OSG_ALIGN_TYPE)
} HD_OSG_ALIGN_TYPE;

typedef enum _HD_OSG_COPY_HW {
	HD_OSG_COPY_HW_NULL,
	HD_OSG_COPY_HW_CPU,
	HD_OSG_COPY_HW_DMA,
	HD_OSG_COPY_HW_MAX,
	ENUM_DUMMY4WORD(HD_OSG_COPY_HW)
} HD_OSG_COPY_HW;

typedef struct _HD_OSG_STAMP_BUF {
	HD_OSG_BUF_TYPE type;
	UINT32 size;
	UINTPTR p_addr;
	UINT8 ddr_id;
} HD_OSG_STAMP_BUF;

typedef struct _HD_OSG_STAMP_IMG {
	HD_VIDEO_PXLFMT fmt;
	HD_DIM dim;
	UINTPTR p_addr;
	UINT8 ddr_id;
	HD_OSG_COPY_HW copy;
} HD_OSG_STAMP_IMG;

typedef struct _HD_OSG_STAMP_ATTR {
	HD_OSG_ALIGN_TYPE align_type;
	UINT32 alpha;
	HD_IPOINT position;
	UINT32 colorkey_en;
	UINT32 colorkey_val;
	UINT32 qp_en;
	UINT32 qp_fix;
	UINT32 qp_val;
	UINT32 layer;
	UINT32 region;
	UINT8 gcac_enable;
	UINT8 gcac_blk_width;
	UINT8 gcac_blk_height;
} HD_OSG_STAMP_ATTR;

typedef struct _HD_OSG_MASK_ATTR {
	HD_OSG_MASK_TYPE type;
	UINT32 color;
	UINT32 alpha;
	HD_UPOINT position[4];
	UINT32 thickness;
} HD_OSG_MASK_ATTR;

typedef struct _HD_OSG_MOSAIC_ATTR {
	HD_OSG_MASK_TYPE type;
	UINT32 alpha;
	UINT32 mosaic_blk_w;
	UINT32 mosaic_blk_h;
	HD_UPOINT position[4];
} HD_OSG_MOSAIC_ATTR;

typedef struct _HD_OSG_PALETTE_TBL {
	UINT8 pal_y[8];
	UINT8 pal_cb[8];
	UINT8 pal_cr[8];
} HD_OSG_PALETTE_TBL;

/* HD_CTRL_ID, HD_IN_ID, HD_OUT_ID, HD_OSG_ID: the named ports. */
#include "hd_ids.h"

#endif /* _HD_TYPE_H_ */
