/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The NA51103 AI drivers' user-space ABI: /dev/nvt_ai_module0 (kdrv_ai
 * 01.04.2212210) and /dev/kflow_ai_net (kflow_ai 02.10.2212121), as the
 * AHB80N04R-MH-V3 App's libvendor_ai (statically linked) calls them.
 *
 * The structures and command numbers follow Novatek's kflow_ai_net.h of
 * the NT9856x SDK v1.01.007 (vendor/ai2, kflow 02.11, distributed with
 * the GPL kflow_ai module; Copyright Novatek Microelectronics Corp.),
 * checked against the sizes the App encodes in its ioctl numbers. One
 * difference: this build's memory descriptor has a fourth word (the
 * SDK's NA51068 "blk"), so a map descriptor is 68 bytes, not 52.
 *
 * NA51068's kdrv_ai (CHIP_NA51068; the NT9832x SDK's ai_ioctl.h and
 * kdrv_ai.h, 01.11) has the same user link-list commands, numbers and
 * layouts; its version and GET_VER's number differ.
 */
#ifndef _KFLOW_AI_NET_ABI_H_
#define _KFLOW_AI_NET_ABI_H_

#include <kwrap/ioctl.h>

#ifdef __KERNEL__
#include <linux/types.h>
typedef u32 kai_u32;
typedef s32 kai_s32;
#else
#include <stdint.h>
typedef uint32_t kai_u32;
typedef int32_t kai_s32;
#endif

/* ---- versions the App checks ---- */

/*
 * libvendor_ai parses "MM.mm.rest" as hex: kdrv_ai must be major 1,
 * minor 2 or more; kflow_ai major 2, minor 5 or more. These are the
 * vendor modules' own (modinfo version=).
 */
#ifdef CHIP_NA51068
/* the NT9832x SDK's kdrv_ai (kdrv_ai_version.h) */
#define KDRV_AI_IMPL_VERSION		"01.11.2104270"
#else
#define KDRV_AI_IMPL_VERSION		"01.04.2212210"
#endif
#define KFLOW_AI_IMPL_VERSION		"02.10.2212121"
/* kdrv_ai's ai_net_supported_num default: networks the modules serve */
#define KFLOW_AI_NET_MAX		16

/* ---- /dev/nvt_ai_module0 ('M') ---- */

#define AI_IOC_COMMON_TYPE		'M'
/*
 * the arg is the caller's buffer for the version string (a 32-bit
 * pointer): number 35 (0xc0044d23); 36 in the NT9832x SDK's ai_ioctl.h,
 * whose 35 is NUE2_IOC_GET_PARM_SIZE
 */
#ifdef CHIP_NA51068
#define AI_IOC_GET_VER			_VOS_IOWR(AI_IOC_COMMON_TYPE, 36, kai_u32)	/* 0xc0044d24 */
#else
#define AI_IOC_GET_VER			_VOS_IOWR(AI_IOC_COMMON_TYPE, 35, kai_u32)	/* 0xc0044d23 */
#endif

/*
 * Running a link-list program from user space, as the vendor's kdrv_ai
 * does for a caller that builds its own (OpenIPC/nvtnpu-models' .nvtm
 * networks: FORMAT.md there). The commands and structures of the GPL
 * ai_ioctl.h / kdrv_ai.h (NT9856x SDK); every field a 32-bit word but
 * SET_LL's head pointer. Engines: 0 CNN, 1 NUE, 2 NUE2 (3, CNN2, runs on
 * the CNN). The flow, for net n:
 *
 *   SET_MAP_ADDR {user_pa, user_va, kerl_pa, kerl_va, n}: the buffer the
 *     program lies in; the head's parm_addr is a kerl_va address in it
 *   ENG_INIT / ENG_UNINIT, OPEN / CLOSE {engine}: accepted (the engines
 *     are set up when the module binds)
 *   SET_MODE {mode 1 (link list), engine, n}: the only mode
 *   SET_LL {head pointer, 1 head, engine, n}: the head, read from the
 *     caller's memory (the vendor turns the pointer into a kernel one
 *     through the mapping; this driver copies it)
 *   TRIGGER {0 (blocking), timeout ms, 0, engine, n}: runs the head's
 *     program, at parm_addr - kerl_va + kerl_pa, on its engine and waits:
 *     0, -EIO for a list error, -ETIMEDOUT
 */
#define AI_IOC_OPEN			_VOS_IOWR(AI_IOC_COMMON_TYPE, 7, kai_u32)	/* 0xc0044d07 */
#define AI_IOC_CLOSE			_VOS_IOWR(AI_IOC_COMMON_TYPE, 8, kai_u32)
#define AI_IOC_SET_MODE			_VOS_IOWR(AI_IOC_COMMON_TYPE, 10, kai_u32)
#define AI_IOC_SET_LL			_VOS_IOWR(AI_IOC_COMMON_TYPE, 12, kai_u32)
#define AI_IOC_TRIGGER			_VOS_IOWR(AI_IOC_COMMON_TYPE, 16, kai_u32)
#define AI_IOC_SET_MAP_ADDR		_VOS_IOWR(AI_IOC_COMMON_TYPE, 19, kai_u32)
#define AI_IOC_ENG_INIT			_VOS_IOWR(AI_IOC_COMMON_TYPE, 21, kai_u32)
#define AI_IOC_ENG_UNINIT		_VOS_IOWR(AI_IOC_COMMON_TYPE, 22, kai_u32)

#define AI_TRIG_MODE_LL			1

typedef struct _AI_DRV_MAP_MEMINFO {
	kai_u32 user_pa;
	kai_u32 user_va;
	kai_u32 kerl_pa;
	kai_u32 kerl_va;
	kai_u32 net_id;
} AI_DRV_MAP_MEMINFO;

typedef struct _AI_DRV_MODEINFO {
	kai_u32 mode;
	kai_u32 engine;
	kai_u32 net_id;
} AI_DRV_MODEINFO;

/* KDRV_AI_LL_HEAD: what SET_LL's pointer points at */
typedef struct _AI_DRV_LL_HEAD {
	kai_u32 mode;			/* the first layer's AI mode (1, neural) */
	kai_u32 parm_addr;		/* the program, in the SET_MAP_ADDR mapping's kerl_va */
	kai_u32 parm_size;		/* its bytes */
	kai_u32 eng;			/* the engine it runs on */
} AI_DRV_LL_HEAD;

/* SET_LL from 32-bit user space (and the vendor's own layout) */
typedef struct _AI_DRV_LLINFO {
	kai_u32 p_head;
	kai_u32 head_cnt;
	kai_u32 engine;
	kai_u32 net_id;
} AI_DRV_LLINFO;

/* SET_LL from 64-bit user space: the pointer is 64 bits */
typedef struct _AI_DRV_LLINFO64 {
	unsigned long long p_head;
	kai_u32 head_cnt;
	kai_u32 engine;
	kai_u32 net_id;
	kai_u32 pad;
} AI_DRV_LLINFO64;

typedef struct _AI_DRV_TRIGINFO {
	kai_u32 is_nonblock;		/* must be 0 */
	kai_u32 time_out_ms;		/* 0: the module's default */
	kai_u32 is_isr_trigger;
	kai_u32 engine;
	kai_u32 net_id;
} AI_DRV_TRIGINFO;

/* ---- /dev/kflow_ai_net ('f') ---- */

typedef struct _VENDOR_AIS_FLOW_MEM_PARM {
	kai_u32 pa;
	kai_u32 va;
	kai_u32 size;
	kai_s32 blk;
} VENDOR_AIS_FLOW_MEM_PARM;

typedef struct _VENDOR_AIS_FLOW_MAP_MEM_PARM {
	VENDOR_AIS_FLOW_MEM_PARM user_parm;
	VENDOR_AIS_FLOW_MEM_PARM user_model;
	VENDOR_AIS_FLOW_MEM_PARM user_buff;
	VENDOR_AIS_FLOW_MEM_PARM kerl_parm;
} VENDOR_AIS_FLOW_MAP_MEM_PARM;

typedef struct _VENDOR_AIS_FLOW_MAP_MEM_INFO {
	VENDOR_AIS_FLOW_MAP_MEM_PARM parm;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_MAP_MEM_INFO;

typedef struct _VENDOR_AIS_FLOW_CORE_INFO {
	kai_u32 info;		/* CORE_INIT: nue2 << 16 | cnn << 8 | nue channels */
} VENDOR_AIS_FLOW_CORE_INFO;

typedef struct _VENDOR_AIS_FLOW_JOBLIST_INFO {
	kai_u32 proc_id;
	kai_u32 max_job_cnt;
	kai_u32 job_cnt;
	kai_u32 bind_cnt;
	kai_u32 ddr_id;
} VENDOR_AIS_FLOW_JOBLIST_INFO;

typedef struct _VENDOR_AIS_FLOW_JOB_INFO {
	kai_u32 proc_id;
	kai_u32 job_id;
	kai_u32 info;
	kai_u32 info2;
	kai_u32 engine_id;
	kai_u32 engine_op;
	kai_u32 schd_parm;
	kai_s32 wait_ms;
	kai_s32 rv;
} VENDOR_AIS_FLOW_JOB_INFO;

/* WAI_CPU / WAI_DSP: a job for a user-space CPU / DSP layer, or none (stopped) */
typedef struct _VENDOR_AIS_FLOW_CPU_WAI {
	kai_u32 proc_id;
	kai_u32 job_id;
} VENDOR_AIS_FLOW_CPU_WAI;
#define KFLOW_AI_WAI_STOPPED		0xffffffff

/* PUSH_JOB / PULL_JOB markers in job_id */
#define KFLOW_AI_JOB_BEGIN		0xf0000001
#define KFLOW_AI_JOB_END		0xf0000002
#define KFLOW_AI_JOB_READY		0xf0000003
#define KFLOW_AI_JOB_PULL		0xf0000004
/* PULL_JOB info: 0 the last job (HD_ERR_EOL), 1 one done (HD_OK), -1 failed (HD_ERR_FAIL) */
#define KFLOW_AI_PULL_EOL		0
#define KFLOW_AI_PULL_OK		1
#define KFLOW_AI_PULL_FAIL		0xffffffff
#define KFLOW_AI_PULL_TIMEOUT		0xfffffffe

typedef struct _VENDOR_AIS_FLOW_PROC_PARM {
	kai_u32 is_nonblock;
	kai_u32 time_out_ms;
	kai_u32 net_addr;
	kai_u32 start_layer;
	kai_u32 end_layer;
} VENDOR_AIS_FLOW_PROC_PARM;

typedef struct _VENDOR_AIS_FLOW_PROC_INFO {
	VENDOR_AIS_FLOW_PROC_PARM parm;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_PROC_INFO;

typedef struct _VENDOR_AIS_FLOW_UPDATE_INFO {
	kai_u32 layer;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_UPDATE_INFO;

typedef struct _VENDOR_AIS_FLOW_LL_BASE {
	kai_u32 eng;
	kai_u32 addr;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_LL_BASE;

typedef struct _VENDOR_AIS_FLOW_MEM_OFS {
	kai_u32 eng;
	kai_u32 ofs;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_MEM_OFS;

typedef struct _VENDOR_AIS_FLOW_VERS {
	kai_u32 proc_id;
	kai_u32 chip_id;
	kai_u32 gentool_vers;
	kai_s32 rv;
} VENDOR_AIS_FLOW_VERS;

typedef struct _VENDOR_AIS_FLOW_ID {
	kai_u32 net_id;
	kai_u32 ai_support_net_max;
} VENDOR_AIS_FLOW_ID;

typedef struct _VENDOR_AIS_MEM_INFO {
	kai_u32 value[8];
} VENDOR_AIS_MEM_INFO;

typedef struct _VENDOR_AIS_FLOW_UPDATE_NET_INFO {
	VENDOR_AIS_FLOW_MAP_MEM_PARM map_parm;
	kai_u32 net_info_pa;
	kai_u32 net_info_size;
	kai_u32 model_id;
	kai_u32 net_id;
} VENDOR_AIS_FLOW_UPDATE_NET_INFO;

#define VENDOR_AI_VERSION_LEN		20
typedef struct _KFLOW_AI_IOC_VERSION {
	kai_u32 vendor_ai_version;
	char vendor_ai_impl_version[VENDOR_AI_VERSION_LEN];
} KFLOW_AI_IOC_VERSION;

typedef struct _KFLOW_AI_IOC_DEBUG_INFO {
	kai_u32 kcmd_proc_id;
	kai_u32 kcmd_proc_trace;
	kai_u32 kcmd_group_dump_bmp;
	kai_u32 kcmd_iomem_dump_bmp;
	kai_s32 kcmd_set_preserve_bufid;
} KFLOW_AI_IOC_DEBUG_INFO;

#define KFLOW_AI_MAX_CMD_LENGTH		200
typedef struct _KFLOW_AI_IOC_CMD_OUT {
	kai_u32 proc_id;
	char str[KFLOW_AI_MAX_CMD_LENGTH];
	kai_u32 len;
} KFLOW_AI_IOC_CMD_OUT;

#define KFLOW_AI_CORE_MAX		16
typedef struct _VENDOR_AIS_CORE_UT {
	char name[8];
	kai_u32 time;
	kai_u32 util;
} VENDOR_AIS_CORE_UT;

typedef struct _VENDOR_AIS_PERF_UT {
	kai_u32 core_count;
	VENDOR_AIS_CORE_UT core[KFLOW_AI_CORE_MAX];
} VENDOR_AIS_PERF_UT;

#define VENDOR_AIS_FLOW_IOC_MAGIC			'f'
#define VENDOR_AIS_FLOW_IOC_VERS			_VOS_IOWR('f',  1, VENDOR_AIS_FLOW_VERS)
#define VENDOR_AIS_FLOW_IOC_GET_VER			_VOS_IOWR('f',  2, kai_u32)	/* a 32-bit pointer */
#define VENDOR_AIS_FLOW_IOC_GET_NUM			_VOS_IOWR('f',  3, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_MEM_INFO			_VOS_IOWR('f',  4, VENDOR_AIS_MEM_INFO)
#define VENDOR_AIS_FLOW_IOC_NET_RESET			_VOS_IOWR('f', 10, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_NET_INIT			_VOS_IOWR('f', 11, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_NET_UNINIT			_VOS_IOWR('f', 12, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_NET_LOCK			_VOS_IOWR('f', 13, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_NET_UNLOCK			_VOS_IOWR('f', 14, VENDOR_AIS_FLOW_ID)
#define VENDOR_AIS_FLOW_IOC_REMAP_ADDR			_VOS_IOWR('f', 15, VENDOR_AIS_FLOW_MAP_MEM_INFO)
#define VENDOR_AIS_FLOW_IOC_UNMAP_ADDR			_VOS_IOWR('f', 16, VENDOR_AIS_FLOW_MAP_MEM_INFO)
#define VENDOR_AIS_FLOW_IOC_PARS_MODEL			_VOS_IOWR('f', 17, VENDOR_AIS_FLOW_MAP_MEM_INFO)
#define VENDOR_AIS_FLOW_IOC_UNPARS_MODEL		_VOS_IOWR('f', 18, VENDOR_AIS_FLOW_MAP_MEM_INFO)
/* 19 / 20: VENDOR_AIS_FLOW_PROC_INPUT_INFO, 140 bytes here */
#define VENDOR_AIS_FLOW_PROC_INPUT_SIZE			140
#define VENDOR_AIS_FLOW_IOC_INPUT_INIT			_IOC(_IOC_READ | _IOC_WRITE, 'f', 19, VENDOR_AIS_FLOW_PROC_INPUT_SIZE)
#define VENDOR_AIS_FLOW_IOC_INPUT_UNINIT		_IOC(_IOC_READ | _IOC_WRITE, 'f', 20, VENDOR_AIS_FLOW_PROC_INPUT_SIZE)
#define VENDOR_AIS_FLOW_IOC_UPDATE_PARM			_VOS_IOWR('f', 21, VENDOR_AIS_FLOW_UPDATE_INFO)
#define VENDOR_AIS_FLOW_IOC_LL_BASE			_VOS_IOWR('f', 22, VENDOR_AIS_FLOW_LL_BASE)
#define VENDOR_AIS_FLOW_IOC_MEM_OFS			_VOS_IOWR('f', 23, VENDOR_AIS_FLOW_MEM_OFS)
#define VENDOR_AIS_FLOW_IOC_PROC_UPDATE_INFO		_VOS_IOWR('f', 26, VENDOR_AIS_FLOW_PROC_INFO)
#define VENDOR_AIS_FLOW_IOC_RESTORE_UPDATE_INFO		_VOS_IOWR('f', 27, VENDOR_AIS_FLOW_PROC_INFO)
#define VENDOR_AIS_FLOW_IOC_PROC_UPDATE_BATCH_INFO	_VOS_IOWR('f', 28, VENDOR_AIS_FLOW_UPDATE_NET_INFO)
#define VENDOR_AIS_FLOW_IOC_RESTORE_UPDATE_BATCH_INFO	_VOS_IOWR('f', 29, VENDOR_AIS_FLOW_UPDATE_NET_INFO)
#define VENDOR_AIS_FLOW_IOC_CORE_RESET			_VOS_IOWR('f', 30, VENDOR_AIS_FLOW_CORE_INFO)
#define VENDOR_AIS_FLOW_IOC_CORE_INIT			_VOS_IOWR('f', 31, VENDOR_AIS_FLOW_CORE_INFO)
#define VENDOR_AIS_FLOW_IOC_CORE_UNINIT			_VOS_IOWR('f', 32, VENDOR_AIS_FLOW_CORE_INFO)
#define VENDOR_AIS_FLOW_IOC_NEW_JOBLIST			_VOS_IOWR('f', 33, VENDOR_AIS_FLOW_JOBLIST_INFO)
#define VENDOR_AIS_FLOW_IOC_DEL_JOBLIST			_VOS_IOWR('f', 34, VENDOR_AIS_FLOW_JOBLIST_INFO)
#define VENDOR_AIS_FLOW_IOC_DUMP_JOBLIST		_VOS_IOWR('f', 35, VENDOR_AIS_FLOW_JOBLIST_INFO)
#define VENDOR_AIS_FLOW_IOC_CLR_JOB3			_VOS_IOWR('f', 38, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_CORE_CFGSCHD		_VOS_IOWR('f', 39, VENDOR_AIS_FLOW_CORE_INFO)
#define VENDOR_AIS_FLOW_IOC_CLR_JOB			_VOS_IOWR('f', 40, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_SET_JOB			_VOS_IOWR('f', 41, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_BIND_JOB			_VOS_IOWR('f', 42, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_UNBIND_JOB			_VOS_IOWR('f', 43, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_PUSH_JOB			_VOS_IOWR('f', 44, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_PULL_JOB			_VOS_IOWR('f', 45, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_LOCK_JOB			_VOS_IOWR('f', 46, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_UNLOCK_JOB			_VOS_IOWR('f', 47, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_SET_JOB2			_VOS_IOWR('f', 48, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_SET_JOB3			_VOS_IOWR('f', 49, VENDOR_AIS_FLOW_JOB_INFO)
#define VENDOR_AIS_FLOW_IOC_WAI_CPU			_VOS_IOWR('f', 52, VENDOR_AIS_FLOW_CPU_WAI)
#define VENDOR_AIS_FLOW_IOC_SIG_CPU			_VOS_IOWR('f', 53, VENDOR_AIS_FLOW_CPU_WAI)
#define VENDOR_AIS_FLOW_IOC_WAI_DSP			_VOS_IOWR('f', 54, VENDOR_AIS_FLOW_CPU_WAI)
#define VENDOR_AIS_FLOW_IOC_SIG_DSP			_VOS_IOWR('f', 55, VENDOR_AIS_FLOW_CPU_WAI)
#define VENDOR_AIS_FLOW_IOC_CORE_CFGCHK			_VOS_IOWR('f', 56, VENDOR_AIS_FLOW_CORE_INFO)
#define KFLOW_AI_IOC_CMD_OUT_INIT			_VOS_IOWR('f', 60, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_CMD_OUT_UNINIT			_VOS_IOWR('f', 61, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_CMD_OUT_PROG_DEBUG			_VOS_IOWR('f', 62, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_CMD_OUT_RUN_DEBUG			_VOS_IOWR('f', 63, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_CMD_OUT_WAI			_VOS_IOWR('f', 64, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_CMD_OUT_SIG			_VOS_IOWR('f', 65, KFLOW_AI_IOC_CMD_OUT)
#define KFLOW_AI_IOC_SET_VERSION			_VOS_IOWR('f', 66, KFLOW_AI_IOC_VERSION)
#define KFLOW_AI_IOC_GET_DEBUG_INFO			_VOS_IOWR('f', 67, KFLOW_AI_IOC_DEBUG_INFO)
#define KFLOW_AI_IOC_CMD_PERF_UT_BEGIN			_VOS_IOWR('f', 68, kai_u32)
#define KFLOW_AI_IOC_CMD_PERF_UT_END			_VOS_IOWR('f', 69, VENDOR_AIS_PERF_UT)
#define KFLOW_AI_IOC_CMD_DMA_ABORT			_VOS_IOWR('f', 80, kai_u32)	/* a 32-bit pointer */
#define VENDOR_AIS_FLOW_IOC_GET_FC_CMD_SIZE		_VOS_IOWR('f', 90, kai_u32)	/* a 32-bit pointer */
#define VENDOR_AIS_FLOW_IOC_SET_FC_LL_CMD		_VOS_IOWR('f', 91, kai_u32)	/* a 32-bit pointer */

#endif /* _KFLOW_AI_NET_ABI_H_ */
