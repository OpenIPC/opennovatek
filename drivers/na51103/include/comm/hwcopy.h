/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kdrv_hwcopy: the HWCOPY DMA engine (hwcp@f0330000, "nvt,nvt_hwcopy").
 *
 * A request is one engine operation on physical addresses:
 *
 *	struct hwcopy_mem dst = { .type = HWCOPY_MEM_DST, .addr = dst_pa };
 *	struct hwcopy_mem src = { .type = HWCOPY_MEM_SRC, .addr = src_pa, .next = &dst };
 *	struct hwcopy_data len = { .length = size };
 *	struct hwcopy_request req = { HWCOPY_LINEAR_COPY, &src, &len };
 *
 *	kdrv_hwcopy_open(0);
 *	kdrv_hwcopy_trigger(0, &req, NULL);	(NULL or no callback: waits)
 *	kdrv_hwcopy_close(0);
 *
 * The layouts are those the vendor kdrv_hwcopy.ko and its user
 * nvt_dmasys.ko agree on (32-bit kernel).
 */
#ifndef _COMM_HWCOPY_H_
#define _COMM_HWCOPY_H_

#include <kwrap/nvt_type.h>

/* engine id: 0 = this chip, 1 = the PCIe endpoint's ("device-id" 1) */
#define HWCOPY_ID_MAX		2

/* request command = mode field (register 0x04 [1:0]) */
typedef enum {
	HWCOPY_LINEAR_SET = 0,	/* fill length bytes at dst with a 32-bit pattern */
	HWCOPY_BLOCK_SET = 1,	/* fill a width x height block at dst */
	HWCOPY_LINEAR_COPY = 2,	/* copy length bytes src -> dst */
	HWCOPY_BLOCK_COPY = 3,	/* copy a width x height block src -> dst */
	ENUM_DUMMY4WORD(HWCOPY_CMD)
} HWCOPY_CMD;

typedef enum {
	HWCOPY_MEM_SRC = 0,
	HWCOPY_MEM_DST = 1,
	ENUM_DUMMY4WORD(HWCOPY_MEM_TYPE)
} HWCOPY_MEM_TYPE;

/* one buffer; a request lists at most one source and one destination */
struct hwcopy_mem {
	HWCOPY_MEM_TYPE type;
	UINT32 addr;		/* physical address */
	UINT32 lineoffset;	/* bytes per line, multiple of 4 (block modes) */
	UINT32 width;		/* bytes per line to process (block modes) */
	UINT32 height;		/* lines (block modes) */
	struct hwcopy_mem *next;
};

struct hwcopy_data {
	UINT32 pattern;		/* set modes */
	UINT32 length;		/* linear modes, bytes, < 64 MiB */
};

struct hwcopy_request {
	HWCOPY_CMD cmd;
	struct hwcopy_mem *mem;
	struct hwcopy_data *data;
};

/* KDRV_CALLBACK_FUNC of the HDAL kdrv headers */
#ifndef _KDRV_CALLBACK_FUNC_DEFINED
#define _KDRV_CALLBACK_FUNC_DEFINED
typedef struct {
	INT32 (*callback)(VOID *callback_info, VOID *user_data);
	INT32 (*reserve_buf)(uintptr_t phy_addr, VOID *user_data);
	INT32 (*free_buf)(uintptr_t phy_addr, VOID *user_data);
} KDRV_CALLBACK_FUNC;
#endif

/* what the completion callback's callback_info points to */
struct hwcopy_cb_info {
	UINT32 id;
	INT32 status;		/* E_OK, or E_TMOUT if the engine never finished */
	struct hwcopy_request *request;	/* the caller's request */
};

/* 0, or -1 (bad id, engine not probed) */
INT32 kdrv_hwcopy_open(UINT32 id);
INT32 kdrv_hwcopy_close(UINT32 id);
/*
 * Queue a request (up to 16 per engine). Without a callback, wait for it:
 * returns E_OK, E_NOSPT (bad id), E_NOEXS (no request), E_PAR (bad request),
 * E_SYS (queue full) or E_TMOUT. With p_cb_func->callback set, return at
 * once; the callback runs in the engine's IRQ thread when it is done.
 */
INT32 kdrv_hwcopy_trigger(UINT32 id, struct hwcopy_request *p_request,
			  KDRV_CALLBACK_FUNC *p_cb_func);

#endif /* _COMM_HWCOPY_H_ */
