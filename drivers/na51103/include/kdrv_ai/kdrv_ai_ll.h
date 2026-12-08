/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The AI engines' link-list command words and the vendor's LL head, as
 * the NA51103 engines fetch them (the same format as NA51089's; Novatek's
 * GPL kdrv_ai cnn_ll_cmd.c / nue_ll_cmd.c / nue2_ll_cmd.c of the NT9856x
 * SDK, rtos tree, name the encoders). Free of kernel calls: host-tested.
 *
 *   update   8 << 60 | byte enables << 44 | offset << 32 | value
 *   +fire    bit 60 set too: the job's last update (supd)
 *   +offset  bit 59 set too: value + the list base register (oupd)
 *   next upd 4 << 60 | address << 8: go on reading at address
 *   next ll  2 << 60 | address << 8 | table index: this job is set up, run
 *            it, then the list at address
 *   null     table index: the last job is set up; the list ends
 *
 * Addresses are 32 bits ([39:8]); NA51103 adds bits 35:32 per address in
 * registers of its own, which DRAM below 4 GiB leaves 0.
 */
#ifndef _KDRV_AI_KDRV_AI_LL_H_
#define _KDRV_AI_KDRV_AI_LL_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#endif

/* the vendor's KDRV_AI_ENG numbering (LL heads' eng field) */
enum kdrv_ai_eng {
	KDRV_AI_ENG_CNN = 0,
	KDRV_AI_ENG_NUE = 1,
	KDRV_AI_ENG_NUE2 = 2,
	KDRV_AI_ENG_CNN2 = 3,	/* not on NA51103: runs on the CNN */
	KDRV_AI_ENG_MAX
};

enum kai_ll_type {
	KAI_LL_NULL = 0,
	KAI_LL_NEXTLL = 2,
	KAI_LL_NEXTUPD = 4,
	KAI_LL_UPD = 8,
	KAI_LL_SUPD = 9,
	KAI_LL_BAD = 15,
};

static inline u64 kai_ll_upd(u8 be, u16 reg, u32 val)
{
	return (u64)8 << 60 | (u64)(be & 0xF) << 44 | (u64)(reg & 0xFFF) << 32 | val;
}

static inline u64 kai_ll_nextll(u32 addr, u8 tbl)
{
	return (u64)2 << 60 | (u64)addr << 8 | tbl;
}

static inline u64 kai_ll_nextupd(u32 addr)
{
	return (u64)4 << 60 | (u64)addr << 8;
}

static inline u64 kai_ll_null(u8 tbl)
{
	return tbl;
}

static inline enum kai_ll_type kai_ll_type(u64 c)
{
	switch (c >> 60) {
	case 0:
		return KAI_LL_NULL;
	case 2:
		return KAI_LL_NEXTLL;
	case 4:
		return KAI_LL_NEXTUPD;
	case 8:			/* with bit 59: offset update */
		return KAI_LL_UPD;
	case 9:
		return KAI_LL_SUPD;
	default:
		return KAI_LL_BAD;
	}
}

static inline u32 kai_ll_reg(u64 c)
{
	return (c >> 32) & 0xFFF;
}

static inline u32 kai_ll_val(u64 c)
{
	return (u32)c;
}

/* a next ll / next upd's address, and the same command pointing elsewhere */
static inline u32 kai_ll_addr(u64 c)
{
	return (u32)(c >> 8);
}

static inline u64 kai_ll_set_addr(u64 c, u32 addr)
{
	return (c & 0xFFFFFF00000000FFull) | (u64)addr << 8;
}

/*
 * The vendor's KDRV_AI_LL_HEAD, which a model's mode-control entry points
 * at for a link-list layer: four 32-bit words in the model (fixed width:
 * the same on AArch32 and AArch64 builds).
 */
struct kai_ll_head {
	u32 mode;		/* the layer's kdrv_ai mode (1 neural, 9 preproc, ...) */
	u32 parm_addr;		/* the program: an offset in the model's parameters */
	u32 parm_size;		/* its bytes, the null command included */
	u32 eng;		/* enum kdrv_ai_eng */
};

/*
 * The address registers a list program sets first, in order, which the
 * model leaves as tagged offsets (NN_GEN_MODEL_ADDR_TYPE 0x2.., the
 * weights; NN_GEN_BUF_ADDR_TYPE 0x4.., the I/O buffer) for the net's
 * memory to replace: CNN SAI0, SAI7, SAO0, SAO1, SAI4, SAI5, SAI6; NUE
 * eight; NUE2 SAI0..2, SAO0..2. A multi-list layer (depthwise,
 * correlation) repeats them after each next ll.
 */
static inline unsigned int kai_ll_addr_cmds(u32 eng)
{
	switch (eng) {
	case 0:
	case 3:
		return 7;
	case 1:
		return 8;
	case 2:
		return 6;
	default:
		return 0;
	}
}

/* the multi-list layers' block stride, in commands, before the next ll is looked for */
static inline unsigned int kai_ll_block_skip(u32 eng)
{
	switch (eng) {
	case 0:
	case 3:
		return 9;
	case 1:
		return 12;
	case 2:
		return 16;
	default:
		return 0;
	}
}

#define KAI_ADDR_TYPE_MASK	0xF0000000u
#define KAI_ADDR_MASK		0x0FFFFFFFu
#define KAI_ADDR_MODEL		0x20000000u	/* NN_GEN_MODEL_ADDR_TYPE */
#define KAI_ADDR_BUF		0x40000000u	/* NN_GEN_BUF_ADDR_TYPE */

/*
 * A tagged model address to a real one: model / buffer base + offset;
 * anything else is left as it is (0, untagged). Returns 1 when a set
 * type bit was neither tag (the vendor logs those and keeps them).
 */
static inline int kai_map_tagged(u32 *a, u64 model, u64 buf)
{
	u32 v = *a;

	if (v & KAI_ADDR_MODEL) {
		*a = (u32)(model + (v & KAI_ADDR_MASK));
		return 0;
	}
	if (v & KAI_ADDR_BUF) {
		*a = (u32)(buf + (v & KAI_ADDR_MASK));
		return 0;
	}
	return v && (v & KAI_ADDR_TYPE_MASK);
}

#endif
