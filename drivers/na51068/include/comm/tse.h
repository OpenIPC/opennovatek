/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 TS demuxer engine (TSE), the kernel interface nvt_tse.ko
 * (open_nvt_tse) exports. Names and values follow the NT9832x SDK's GPL
 * header comm/tse.h (Novatek, 2016).
 */
#ifndef _NA51068_TSE_H
#define _NA51068_TSE_H

#include <linux/types.h>

#define TSE_CFG_MASK		0x10000000
#define TSE_DEMUX_MASK		0x40000000
#define TSDE_PID_CNT		32
#define TSE_TS_PACKET_SIZE	188

/* TSE_CFG_ID */
enum {
	TSE_CFG_ID_FREQ = TSE_CFG_MASK,	/* MHz: 240, 300 or 320 */
	TSE_CFG_ID_MAX,
	TSDEMUX_CFG_ID_SYNC_BYTE = TSE_DEMUX_MASK,	/* default 0x47 */
	TSDEMUX_CFG_ID_ADAPTATION_FLAG,			/* default 0 */
	TSDEMUX_CFG_ID_PID0_ENABLE,			/* .. PID31_ENABLE */
	TSDEMUX_CFG_ID_PID0_VALUE = TSDEMUX_CFG_ID_PID0_ENABLE + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_CONTINUITY0_MODE = TSDEMUX_CFG_ID_PID0_VALUE + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_CONTINUITY0_VALUE = TSDEMUX_CFG_ID_CONTINUITY0_MODE + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_CONTINUITY0_LAST = TSDEMUX_CFG_ID_CONTINUITY0_VALUE + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_IN_INFO = TSDEMUX_CFG_ID_CONTINUITY0_LAST + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_OUT0_INFO,			/* .. OUT31_INFO */
	TSDEMUX_CFG_ID_OUT0_TOTAL_LEN = TSDEMUX_CFG_ID_OUT0_INFO + TSDE_PID_CNT,
	TSDEMUX_CFG_ID_MAX = TSDEMUX_CFG_ID_OUT0_TOTAL_LEN + TSDE_PID_CNT,
};

/* a buffer list: kernel virtual addresses, word aligned */
typedef struct _TSE_BUF_INFO {
	u32 addr;
	u32 size;
	struct _TSE_BUF_INFO *pnext;
} TSDE_BUF_INFO, *PTSDE_BUF_INFO;

enum { TSE_MODE_TSDEMUX, TSE_MODE_MAX_NUM };

/* ER values: 0 E_OK, negative errors */
int tse_open(void);
int tse_close(void);
bool tse_isOpened(void);
int tse_start(bool wait, u32 mode);
int tse_waitDone(void);
int tse_setConfig(u32 cfg_id, u32 value);	/* *_INFO: value is a PTSDE_BUF_INFO */
u32 tse_getConfig(u32 cfg_id);

#endif
