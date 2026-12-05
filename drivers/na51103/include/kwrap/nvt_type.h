/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Basic VOS types (uITRON-style names used throughout the HDAL code).
 *
 * Kernel side the fixed-width names map to the kernel's own types; user
 * space (the tools) gets <stdint.h> types. The targets are AArch32 (long
 * and pointers 32 bits) and AArch64 (LP64); VOS_LEGACY_ARCH32 selects the
 * types that the SDK keeps 32 bits wide in the 32-bit build only
 * (VOS_ADDR, VOS_FILE, MEM_RANGE), as the NS02501 SDK's kwrap does.
 */
#ifndef _VOS_NVT_TYPE_H_
#define _VOS_NVT_TYPE_H_

#include <kwrap/platform.h>
#include <nvt_abi.h>

#define VOS_LEGACY_ARCH32	(!NVT_ABI_64)

#if defined(__KERNEL__)
#include <linux/types.h>
typedef s8	INT8;
typedef s16	INT16;
typedef s32	INT32;
typedef s64	INT64;
typedef u8	UINT8;
typedef u16	UINT16;
typedef u32	UINT32;
typedef u64	UINT64;
#else
#include <stdint.h>
typedef int8_t		INT8;
typedef int16_t		INT16;
typedef int32_t		INT32;
typedef int64_t		INT64;
typedef uint8_t		UINT8;
typedef uint16_t	UINT16;
typedef uint32_t	UINT32;
typedef uint64_t	UINT64;
#endif

typedef INT8	B;
typedef INT16	H;
typedef INT32	W;
typedef UINT8	UB;
typedef UINT16	UH;
typedef UINT32	UW;
typedef INT8	VB;
typedef INT16	VH;
typedef INT32	VW;

typedef void	*VP;		/* pointer to anything */
typedef void	(*FP)(void);	/* code address */

typedef int		ID;	/* object id */
typedef int		ER;	/* error code, see error_no.h */
typedef int		PRI;	/* priority */
typedef unsigned int	ATR;	/* object attribute */
typedef int		TMO;	/* timeout */

typedef void		VOID;
typedef char		CHAR;
typedef float		FLOAT;
typedef double		DOUBLE;
typedef unsigned int	UINT;
typedef int		INT;
typedef unsigned int	BOOL;
typedef unsigned long	ULONG;

#ifndef DISABLE
#define DISABLE	0
#endif
#ifndef ENABLE
#define ENABLE	1
#endif
#ifndef FALSE
#define FALSE	0
#endif
#ifndef TRUE
#define TRUE	1
#endif
#ifndef NULL
#define NULL	((void *)0)
#endif

/* Event flag patterns are 32 bits wide on this platform. */
#define FLGPTN_TYPE_32	0
#define FLGPTN_TYPE_64	1
#define FLGPTN_TYPE	FLGPTN_TYPE_32
typedef unsigned int	FLGPTN;
typedef unsigned int	*PFLGPTN;
#define FLGPTN_BIT(n)	((FLGPTN)(1u << (n)))
#define FLGPTN_BIT_ALL	((FLGPTN)0xFFFFFFFFu)

#define ASSERT_CONCAT_(a, b)	a##b
#define ASSERT_CONCAT(a, b)	ASSERT_CONCAT_(a, b)
#define STATIC_ASSERT(expr) \
	enum { ASSERT_CONCAT(VOS_STATIC_ASSERT_, __COUNTER__) = 1 / (expr) }

/* Pads an enum to 32 bits. */
#define ENUM_DUMMY4WORD(name)	E_##name = 0x10000000

#define MAKEFOURCC(ch0, ch1, ch2, ch3) \
	((UINT32)(UINT8)(ch0) | ((UINT32)(UINT8)(ch1) << 8) | \
	 ((UINT32)(UINT8)(ch2) << 16) | ((UINT32)(UINT8)(ch3) << 24))

/* base must be a power of two */
#define ALIGN_FLOOR(value, base)	((value) & ~((base) - 1))
#define ALIGN_ROUND(value, base)	ALIGN_FLOOR((value) + ((base) / 2), base)
#define ALIGN_CEIL(value, base)		ALIGN_FLOOR((value) + ((base) - 1), base)

/* Creation records (uITRON); only the fields marked are used by VOS. */
typedef struct t_csem {
	VP	exinf;
	ATR	sematr;
	INT	isemcnt;	/* initial count */
	INT	maxsem;
} T_CSEM;

typedef struct t_ctsk {
	VP	exinf;
	ATR	tskatr;
	FP	task;
	PRI	itskpri;
	INT	stksz;
	VP	istack;
} T_CTSK;

struct flg {
	volatile UB	f_stat;
	UB		f_type;
	UH		f_rsvd;
	FLGPTN		f_flgs;
	FLGPTN		f_setptn;
	FLGPTN		f_clrptn;
};

typedef struct t_cflg {
	VP	exinf;
	ATR	flgatr;
	FLGPTN	iflgptn;	/* initial pattern */
} T_CFLG;

typedef struct t_cmbx {
	VP	exinf;
	ATR	mbxatr;
} T_CMBX;

typedef struct t_cmpf {
	VP	exinf;
	ATR	mpfatr;
	INT	mpfcnt;
	INT	blfsz;
} T_CMPF;

typedef UB	T_MSG;

#endif /* _VOS_NVT_TYPE_H_ */
