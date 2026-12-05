/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_ai's view of a compiled network ("nvt_model.bin", the
 * NN_GEN_MODEL_HEAD / NN_GEN_MODE_CTRL tables of Novatek's GPL nn_net.h,
 * NT9856x SDK vendor/ai2 kflow 02.11, CNN_FMT_V4 layout as the NA51103
 * App's models use), and what kflow does to its parameter area before
 * the engines can run it (docs/ai.md, "The net"): the tagged addresses in
 * the input / output tables and in each layer's link-list program become
 * physical ones, the programs' "next ll" commands point into the kernel's
 * copy, and each run puts the input buffers into the first layer's
 * program. Free of kernel calls (host-tested): it works on a byte buffer,
 * every field is a fixed-width little-endian u32, so the same code serves
 * AArch32 and AArch64 builds; nothing kernel-side is ever stored in the
 * buffer (the vendor's AArch32 kflow stores kernel pointers in it).
 */
#ifndef _KFLOW_AI_NET_H_
#define _KFLOW_AI_NET_H_

#include <kdrv_ai/kdrv_ai_ll.h>

#define KAI_HEAD_SIZE		44	/* NN_GEN_MODEL_HEAD, CNN_FMT_V4 */
#define KAI_MCTRL_SIZE		92	/* NN_GEN_MODE_CTRL, CNN_FMT_V4 */
#define KAI_NN_DATA_SIZE	16	/* NN_DATA: pa, va, size, fmt */
#define KAI_IMEM_MAX		8	/* NN_IMEM_NUM */

/* NN_GEN_MODEL_HEAD words */
enum {
	KAI_H_CHIP_ID, KAI_H_GENTOOL, KAI_H_MCTRL_NUM, KAI_H_LAYER_NUM,
	KAI_H_MODEL_SIZE, KAI_H_PARM_SIZE, KAI_H_IO_BUFF_SIZE, KAI_H_IOMEM_SIZE,
	KAI_H_IDLIST_SIZE, KAI_H_EXTERNAL_SIZE, KAI_H_BUFINFO_SIZE,
};

/* NN_GEN_MODE_CTRL words */
enum {
	KAI_M_TRIG, KAI_M_ENG, KAI_M_MODE, KAI_M_LAYER, KAI_M_NN_LAYER,
	KAI_M_ADDR, KAI_M_SIZE, KAI_M_IMEM, KAI_M_IMEM_CNT, KAI_M_OMEM,
	KAI_M_OMEM_CNT, KAI_M_TOT_TRIG, KAI_M_IN_BUFINFO, KAI_M_IN_BUFINFO_CNT,
	KAI_M_OUT_BUFINFO, KAI_M_OUT_BUFINFO_CNT, KAI_M_PREV_NUM, KAI_M_PREV,
	KAI_M_NEXT_NUM, KAI_M_NEXT, KAI_M_CYCLE, KAI_M_IN_ATTR, KAI_M_OUT_ATTR,
};

/* NN_GEN_TRIG_SRC */
#define KAI_TRIG_APP		0
#define KAI_TRIG_LL		1
#define KAI_TRIG_COMMON		2
#define KAI_TRIG_USER		3

/* NN_GEN_ENG_TYPE (non-MATLAB numbering) */
#define KAI_GEN_ENG_VPE		0
#define KAI_GEN_ENG_CNN		1
#define KAI_GEN_ENG_NUE		2
#define KAI_GEN_ENG_CPU		3
#define KAI_GEN_ENG_DSP		4
#define KAI_GEN_ENG_CNN2	5
#define KAI_GEN_ENG_NUE2	6

/* NN_MODE values that use multi-list programs */
#define KAI_NN_DEPTHWISE	23
#define KAI_NN_CORR		30

/* where the net's memory is: physical bases and the user's mappings */
struct kai_net_mem {
	u64 parm_pa;		/* the kernel's copy of the parameters (kerl_parm) */
	u64 model_pa;		/* the weights (user_model) */
	u64 buf_pa;		/* the I/O buffer (user_buff) */
	u32 model_va, buf_va;	/* the user's mappings of them (NN_DATA.va) */
	int physical;		/* the user library had mapped the copy (kai_net_unmap) */
};

/* the user's parameters (user_parm) and the buffers its addresses may point into */
struct kai_net_user {
	u32 parm_va;		/* user_parm in the user's process */
	u64 parm_pa;
	u64 model_pa, buf_pa;
	u32 model_size, buf_size;
};

/* a layer as kflow runs it */
struct kai_layer {
	u32 trig, gen_eng, mode, layer;
	u32 eng;		/* enum kdrv_ai_eng, from the LL head */
	u32 ll_off;		/* the program's offset in the parameters */
	u32 ll_size;
};

static inline u32 kai_rd32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

static inline void kai_wr32(u8 *p, u32 v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

static inline u64 kai_rd64(const u8 *p)
{
	return kai_rd32(p) | (u64)kai_rd32(p + 4) << 32;
}

static inline void kai_wr64(u8 *p, u64 v)
{
	kai_wr32(p, (u32)v);
	kai_wr32(p + 4, (u32)(v >> 32));
}

/* a model head's word, a mode-control entry's word */
static inline u32 kai_head(const u8 *parm, unsigned int w)
{
	return kai_rd32(parm + 4 * w);
}

static inline u32 kai_mctrl(const u8 *parm, unsigned int i, unsigned int w)
{
	return kai_rd32(parm + KAI_HEAD_SIZE + i * KAI_MCTRL_SIZE + 4 * w);
}

/*
 * Check that the parameters hold a model this code understands, within
 * size bytes: the tables, each layer's LL head and program. 0 or -EINVAL
 * (-22), with *why set to a reason.
 */
int kai_net_check(const u8 *parm, u32 size, const char **why);

/* layer i's program (an LL layer), 0; -EINVAL for any other kind of layer */
int kai_net_layer(const u8 *parm, u32 size, u32 i, struct kai_layer *l);

/*
 * What PARS_MODEL does to the kernel's copy (once per copy): the I/O
 * tables' tagged pa / va, each LL program's address commands, and its
 * next-ll addresses (offsets in the parameters) made physical. Returns
 * the number of addresses that carried an unknown tag (left as they
 * were), or -EINVAL.
 */
int kai_net_patch(u8 *parm, u32 size, const struct kai_net_mem *mem);

/*
 * The parameters as libvendor_ai 02.05 (the AHB80N04R-MH-V3 App) hands
 * them in are already mapped for its own process: the mode-control
 * entries' table pointers and the LL heads' program addresses are its
 * virtual addresses in user_parm, the programs' tagged addresses
 * physical, the programs of a run of same-engine layers chained by
 * "next ll" commands into user_parm (physical), and the first layer's
 * input addresses its own (the blocks after the first of a multi-list
 * program keep their tags). This turns such a copy back into the model
 * file's form -- offsets in the parameters, inputs 0 -- so that
 * kai_net_patch() handles both: physical addresses carry no tag. Returns
 * 1 for a user-mapped copy, 0 for one in the file's form (left as it is).
 */
int kai_net_unmap(u8 *parm, u32 size, const struct kai_net_user *u);

/*
 * INPUT_INIT / INPUT_UNINIT (vendor nvt_ai_set_input / nvt_ai_clr_input):
 * add (sign +1) or take back (sign -1) the run's input buffers -- up to
 * KAI_IMEM_MAX NN_DATA records, imem -- to the first layer's program
 * (CNN: its SAI0; NUE2: SAI0..2) and its input table. 0 or -EINVAL.
 */
int kai_net_input(u8 *parm, u32 size, const u8 *imem, unsigned int n, int sign);

#endif
