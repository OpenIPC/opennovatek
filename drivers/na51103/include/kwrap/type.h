/* SPDX-License-Identifier: GPL-2.0 */
/* Common VOS types: geometry, memory ranges, alignment helpers. */
#ifndef _VOS_TYPE_H_
#define _VOS_TYPE_H_

#include <kwrap/nvt_type.h>
#include <kwrap/platform.h>

#define __ARM_CORTEX__	0

#define UBITFIELD	unsigned int
#define BITFIELD	signed int

#define NO_TASK_LOCKED	0
#define TASK_LOCKED	1

#define OFF	0
#define ON	1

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

typedef struct {
	UINT32 x;
	UINT32 y;
} UPOINT, *PUPOINT;

typedef struct {
	UINT32 w;
	UINT32 h;
} USIZE, *PUSIZE;

typedef struct {
	UINT32 x;
	UINT32 y;
	UINT32 w;
	UINT32 h;
} URECT, *PURECT;

typedef struct {
	INT32 x;
	INT32 y;
} IPOINT, *PIPOINT;

typedef struct {
	INT32 w;
	INT32 h;
} ISIZE, *PISIZE;

typedef struct {
	INT32 x;
	INT32 y;
	INT32 w;
	INT32 h;
} IRECT, *PIRECT;

#if VOS_LEGACY_ARCH32
typedef struct _MEM_RANGE {
	UINT32 addr;
	UINT32 size;
} MEM_RANGE, *PMEM_RANGE;
#else
typedef struct _MEM_RANGE {
	ULONG addr;
	ULONG size;
} MEM_RANGE, *PMEM_RANGE;
#endif

#endif /* _VOS_TYPE_H_ */
