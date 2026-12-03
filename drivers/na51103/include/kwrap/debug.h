/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS debug print helpers.
 *
 * A source file selects its verbosity before including this header:
 *
 *	#define __MODULE__ my_module
 *	#define __DBGLVL__ 2		(0 FATAL ... 7 VALUE, fixed at build time)
 *	#include <kwrap/debug.h>
 *
 * or __DBGLVL__ 8 (NVT_DBG_USER), in which case the level is read at run
 * time from "unsigned int <__MODULE__>_debug_level", which the module
 * defines. The default is NVT_DBG_WRN.
 */
#ifndef _VOS_DEBUG_H_
#define _VOS_DEBUG_H_

#include <kwrap/type.h>

#if defined(__KERNEL__)
#include <linux/printk.h>
#include <linux/compiler.h>
#define vk_pr_warn	pr_warn
#define vk_printk	printk
#define vk_print_isr	printk
#define vos_dump_stack	dump_stack
#else
#include <stdio.h>
#define vk_pr_warn	printf
#define vk_printk	printf
#define vk_print_isr	printf
#ifndef unlikely
#define unlikely(x)	(x)
#endif
#ifndef KERN_EMERG
#define KERN_EMERG	""
#endif
#define vos_dump_stack()	do { } while (0)
#endif

#define NVT_DBG_FATAL	0
#define NVT_DBG_ERR	1
#define NVT_DBG_WRN	2
#define NVT_DBG_UNIT	3
#define NVT_DBG_FUNC	4
#define NVT_DBG_IND	5
#define NVT_DBG_MSG	6
#define NVT_DBG_VALUE	7
#define NVT_DBG_USER	8

#define _TOKEN_BIND(a, b)	a ## b
#define TOKEN_BIND(a, b)	_TOKEN_BIND(a, b)

#ifndef __MODULE__
#define __MODULE__	vos_unnamed
#endif

#ifndef __DBGLVL__
#define __DBGLVL__	NVT_DBG_WRN
#endif

#if (__DBGLVL__ == NVT_DBG_USER)
#define _NVT_DBG_CURRENT_	TOKEN_BIND(__MODULE__, _debug_level)
extern unsigned int _NVT_DBG_CURRENT_;
#define nvt_dbg(level, fmt, args...) do { \
	if (unlikely(NVT_DBG_##level <= _NVT_DBG_CURRENT_)) \
		vk_pr_warn(fmt, ##args); \
} while (0)
#else
#define _NVT_DBG_CURRENT_	__DBGLVL__
#define nvt_dbg(level, fmt, args...) do { \
	if (NVT_DBG_##level <= _NVT_DBG_CURRENT_) \
		vk_pr_warn(fmt, ##args); \
} while (0)
#endif

/* Colour escapes are not used on the console of these boards. */
#define DBG_COLOR_GRAY		""
#define DBG_COLOR_RED		""
#define DBG_COLOR_YELLOW	""
#define DBG_COLOR_CYAN		""
#define DBG_COLOR_GREEN		""
#define DBG_COLOR_MAGENTA	""
#define DBG_COLOR_BLUE		""
#define DBG_COLOR_WHITE		""
#define DBG_COLOR_HI_GRAY	""
#define DBG_COLOR_HI_RED	""
#define DBG_COLOR_HI_YELLOW	""
#define DBG_COLOR_HI_CYAN	""
#define DBG_COLOR_HI_GREEN	""
#define DBG_COLOR_HI_MAGENTA	""
#define DBG_COLOR_HI_BLUE	""
#define DBG_COLOR_HI_WHITE	""
#define DBG_COLOR_FATAL		""
#define DBG_COLOR_ERR		""
#define DBG_COLOR_WRN		""
#define DBG_COLOR_UNIT		""
#define DBG_COLOR_FUNC		""
#define DBG_COLOR_IND		""
#define DBG_COLOR_MSG		""
#define DBG_COLOR_VALUE		""
#define DBG_COLOR_USER		""
#define DBG_COLOR_END		""

#define DBG_FATAL(fmt, args...)		nvt_dbg(FATAL, "FATAL:%s() " fmt, __func__, ##args)
#define DBG_ERR(fmt, args...)		nvt_dbg(ERR, "ERR:%s() " fmt, __func__, ##args)
#define DBG_WRN(fmt, args...)		nvt_dbg(WRN, "WRN:%s() " fmt, __func__, ##args)
#define DBG_UNIT(fmt, args...)		nvt_dbg(UNIT, "UNIT:%s() " fmt, __func__, ##args)
#define DBG_FUNC_BEGIN(fmt, args...)	nvt_dbg(FUNC, "%s():begin " fmt, __func__, ##args)
#define DBG_FUNC(fmt, args...)		nvt_dbg(FUNC, "%s(): " fmt, __func__, ##args)
#define DBG_FUNC_END(fmt, args...)	nvt_dbg(FUNC, "%s():end " fmt, __func__, ##args)
#define DBG_IND(fmt, args...)		nvt_dbg(IND, "%s() " fmt, __func__, ##args)
#define DBG_MSG(fmt, args...)		nvt_dbg(MSG, fmt, ##args)
#define DBG_VALUE(fmt, args...)		nvt_dbg(VALUE, fmt, ##args)
#define DBG_USER(fmt, args...)		nvt_dbg(USER, fmt, ##args)
#define DBG_DUMP(fmt, args...)		vk_pr_warn(fmt, ##args)
#define DBG_ISR(fmt, args...)		vk_print_isr(fmt, ##args)

#define CHKPNT		vk_pr_warn("CHK: %d, %s\r\n", __LINE__, __func__)
#define DBGD(x)		vk_pr_warn("%s=%d\r\n", #x, x)
#define DBGH(x)		vk_pr_warn("%s=0x%08X\r\n", #x, x)

#define PROFILE_TASK_BUSY()
#define PROFILE_TASK_IDLE()

#define ASSERT(x) do { \
	if (x) \
		break; \
	vk_printk(KERN_EMERG "### ASSERTION FAILED %s: %s: %d: %s\n", \
		  __FILE__, __func__, __LINE__, #x); \
	vos_dump_stack(); \
	vos_debug_halt(); \
} while (0)

/* Halts the system (kernel_halt()); used by ASSERT(). */
void vos_debug_halt(void);
/* Hex+ASCII dump of [addr, addr+length) to the console. Addresses at or
 * above 0xF0000000 are taken as physical register addresses and mapped. */
void debug_dumpmem(ULONG addr, ULONG length);
/* Writes [addr, addr+length) to a file. */
void debug_dumpmem2file(ULONG addr, ULONG length, CHAR *filename);
/* printk-like; goes to the hook registered with debug_kmsg_register(). */
void debug_kmsg(char *fmtstr, ...) __attribute__((format(printf, 1, 2)));
void debug_kmsg_register(void (*fp)(const char *fmtstr, ...));

#endif /* _VOS_DEBUG_H_ */
