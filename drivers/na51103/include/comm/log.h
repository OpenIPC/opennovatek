/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_log: the videograph log (printm ring buffer, damnit/dumplog), its
 * notifier hooks and /dev/log_vg. Names and prototypes are those of the
 * HDAL SDK's <comm/util/log.h>; the fd/name bookkeeping (util_*) is in
 * <comm/util/info.h>, the vg_* helpers in <comm/util/vg_*.h>.
 */
#ifndef _COMM_LOG_H_
#define _COMM_LOG_H_

#if defined(__KERNEL__)
#include <linux/compiler.h>
#include <linux/kernel.h>
#endif

#define MAX_STRING_LEN			40

/* /dev/log_vg ioctl commands (plain numbers, not _IO() encoded) */
#define IOCTL_PRINTM			0x9969	/* char[40] in: printm("UR", "(pid)%s") */
#define IOCTL_PRINTM_WITH_PANIC		0x9970	/* same, then damnit("UR") */
#define IOCTL_SET_HDAL_VERSION		0x9971	/* u32 in: /proc/hdal/version */
#define IOCTL_SET_IMPL_VERSION		0x9972	/* u32 in */
#define IOCTL_GET_HDAL_DBGMODE		0x9973	/* u32 out: the /proc/hdal/flow mask */

/* /proc/hdal/flow mask bits (IOCTL_GET_HDAL_DBGMODE) */
#define FLOW_DISABLE_BIT	0
#define FLOW_ERR_BIT		1
#define FLOW_ALL_BIT		2
#define FLOW_CAP_BIT		6
#define FLOW_VPE_BIT		7
#define FLOW_VOUT_BIT		8
#define FLOW_DEC_BIT		9
#define FLOW_ENC_BIT		10
#define FLOW_AUDIO_BIT		11
#define FLOW_LV_BIT		16
#define FLOW_REC_BIT		17
#define FLOW_PB_BIT		18
#define FLOW_CLEARWIN_BIT	19
#define FLOW_NR_BIT		20
#define FLOW_MD_BIT		21
#define FLOW_CROP_BIT		22
#define FLOW_TRIGGER_BIT	23
#define FLOW_GFX_BIT		24
#define FLOW_OSG_BIT		25
#define FLOW_COMMON_BIT		26
#define FLOW_VENDOR_BIT		27
#define FLOW_CHKMEM_BIT		28
#define FLOW_BS_PARSER_BIT	29

#define FLOW_DISABLE_FLAG	(0x1 << FLOW_DISABLE_BIT)
#define FLOW_ERR_FLAG		(0x1 << FLOW_ERR_BIT)
#define FLOW_ALL_FLAG		(0x1 << FLOW_ALL_BIT)
#define FLOW_CAP_FLAG		(0x1 << FLOW_CAP_BIT)
#define FLOW_VPE_FLAG		(0x1 << FLOW_VPE_BIT)
#define FLOW_VOUT_FLAG		(0x1 << FLOW_VOUT_BIT)
#define FLOW_DEC_FLAG		(0x1 << FLOW_DEC_BIT)
#define FLOW_ENC_FLAG		(0x1 << FLOW_ENC_BIT)
#define FLOW_AUDIO_FLAG		(0x1 << FLOW_AUDIO_BIT)
#define FLOW_LV_FLAG		(0x1 << FLOW_LV_BIT)
#define FLOW_REC_FLAG		(0x1 << FLOW_REC_BIT)
#define FLOW_PB_FLAG		(0x1 << FLOW_PB_BIT)
#define FLOW_CLEARWIN_FLAG	(0x1 << FLOW_CLEARWIN_BIT)
#define FLOW_NR_FLAG		(0x1 << FLOW_NR_BIT)
#define FLOW_MD_FLAG		(0x1 << FLOW_MD_BIT)
#define FLOW_CROP_FLAG		(0x1 << FLOW_CROP_BIT)
#define FLOW_TRIGGER_FLAG	(0x1 << FLOW_TRIGGER_BIT)
#define FLOW_GFX_FLAG		(0x1 << FLOW_GFX_BIT)
#define FLOW_OSG_FLAG		(0x1 << FLOW_OSG_BIT)
#define FLOW_COMMON_FLAG	(0x1 << FLOW_COMMON_BIT)
#define FLOW_VENDOR_FLAG	(0x1 << FLOW_VENDOR_BIT)

/*
 * /dev/log_vg mmap area (LOG_SHM_SIZE bytes), written by the HDAL user
 * library and read back through /proc. A "ring" is a 16-byte header
 * { u32 len; u32 rsv; u32 wrap; u32 rsv; } followed by the text: when wrap
 * is 0 the text is data[0..len), else data[wrap..len) then data[0..wrap).
 */
#define LOG_SHM_SIZE			0x78000
#define LOG_SHM_GMLIB_SETTING		0x00000	/* NUL-terminated text */
#define LOG_SHM_GMLIB_FLOW		0x18000	/* ring */
#define LOG_SHM_GMLIB_ERR		0x38000	/* ring */
#define LOG_SHM_HDAL_SETTING		0x40000	/* NUL-terminated text */
#define LOG_SHM_HDAL_FLOW		0x58000	/* ring, len <= 0x1fff0 */

/* dumpbuf_pa() list entry (64 bytes) */
typedef struct {
	unsigned int ddr_id;
	unsigned int pa;
	unsigned int size;
	char filename[50];	/* "" -> buffer.dat */
} dump_info_t;

#if defined(__KERNEL__)
/*
 * Notifier tables. register_panic_notifier() hooks run (with 0) before the
 * log is written after a damnit(); register_printout_notifier() hooks run
 * before every log dump, to printm their state. 20 of each; both return 1.
 */
int register_panic_notifier(int (*func)(int));
int unregister_panic_notifier(int (*func)(int));
int register_printout_notifier(int (*func)(int));
int unregister_printout_notifier(int (*func)(int));
/*
 * Single hooks (1, or -1 if another one is registered; registering NULL
 * clears one). The argument is pointer-sized (the aarch64 vendor log.ko
 * passes the whole x0; it was an int in the 32-bit prototypes) and carries:
 *  master_print: the formatted text (char *) of master_print()
 *  hdal_proc:    the command written to /proc/hdal/setting (char *)
 *  hdal_flow:    the new /proc/hdal/flow mask
 *  gmlib_flow:   the text written to /proc/videograph/gmlib_flow (char *)
 */
int register_master_print_notifier(int (*func)(unsigned long));
int register_hdal_proc_notifier(int (*func)(unsigned long));
int register_hdal_flow_notifier(int (*func)(unsigned long));
int register_gmlib_flow_notifier(int (*func)(unsigned long));

/*
 * Log a line into the ring buffer: "[tttt][MO]text", tttt the low 16 bits
 * of nvt_jiffies (ms) in hex, MO the two-character module tag. Any context.
 */
void printm(char *module, const char *fmt, ...) __printf(2, 3);
/* hand a line to the master print hook, if any */
void master_print(const char *fmt, ...) __printf(1, 2);
/*
 * Fatal error report: log it, run the panic notifiers and the crash_notify
 * script, write the log (see the mode parameter). Only the first one acts.
 */
int damnit(char *module);
/* write the log now, once per boot */
int dumplog(char *module);
/* write count buffers (physical) to <path>/<filename> */
void dumpbuf_pa(dump_info_t *dump_info, unsigned int counts, char *path);
/* write one kernel buffer to <path>/<filename>, asynchronously */
void dumpbuf_va(int ddr_id, unsigned long va, unsigned int size, char *filename, char *path);
/* "v0.7" style version shown by damnit (max 9 characters) */
void register_version(char *ver);
/* 0 normal, 1 or 2: a 100 ms sleep overran by the realtime threshold */
int get_cpu_state(void);
/* ddr id of a physical address in this chip's DDR, or -1 */
int pa2ddrid(unsigned int pa);

#define VG_ASSERT(condition) do { \
	if (unlikely(0 == (condition))) { \
		printk("%s %d:assert error!\n", __func__, __LINE__); \
		damnit("VG"); \
	} \
} while (0)
#endif

#endif /* _COMM_LOG_H_ */
