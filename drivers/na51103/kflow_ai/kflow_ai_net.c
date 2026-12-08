// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: a compiled network's parameter area -- checks, address
 * patching, the run's input (kflow_ai_net.h). Free of kernel calls.
 *
 * The rules, worked out from what the vendor's kflow_ai 02.10 does to the
 * area (nvt_ai_pars_net / nvt_ai_map_ai_ll_addr / nvt_ai_map_ai_multi_ll_addr
 * / nvt_ai_set_input; documented in docs/ai.md, written fresh here):
 *
 *  - an address with 0x20000000 set is the weights' base + its low 28
 *    bits, with 0x40000000 set the I/O buffer's; 0 and untagged ones stay;
 *  - the I/O tables (NN_DATA arrays a mode-control entry's iomem points
 *    at; the stripes of a layer share them, so once per layer): pa from
 *    the physical bases, va from the user's mappings;
 *  - an LL layer's head (KDRV_AI_LL_HEAD at its addr) gives the program's
 *    offset, size and engine; the program's first commands set the
 *    engine's DMA addresses (CNN 7, NUE 8, NUE2 6), each mapped; a multi-
 *    list program (depthwise, correlation) has a block of them after each
 *    "next ll", which itself becomes physical; the program's last command,
 *    a null or a "next ll", has its address made physical if it has one;
 *  - the first layer's input addresses are 0 in the model; each run adds
 *    the input buffers to them, and takes them back after.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <string.h>
#endif
#include "kflow_ai_net.h"

static int in_area(u32 size, u32 off, u32 len)
{
	return off <= size && len <= size - off;
}

/* a mode-control entry's I/O tables inside the parameters */
static int io_ok(const u8 *parm, u32 size, u32 i)
{
	u32 io = kai_mctrl(parm, i, KAI_M_IMEM), ic = kai_mctrl(parm, i, KAI_M_IMEM_CNT);
	u32 oo = kai_mctrl(parm, i, KAI_M_OMEM), oc = kai_mctrl(parm, i, KAI_M_OMEM_CNT);

	return ic <= 64 && oc <= 64 && (!ic || in_area(size, io, ic * KAI_NN_DATA_SIZE)) &&
	       (!oc || in_area(size, oo, oc * KAI_NN_DATA_SIZE));
}

int kai_net_check(const u8 *parm, u32 size, const char **why)
{
	u32 n, i;

	*why = "too small for a model head, or 2 GiB or more";
	if (size < KAI_HEAD_SIZE || size >= 0x80000000u)	/* offsets + strides stay in u32 */
		return -EINVAL;
	n = kai_head(parm, KAI_H_MCTRL_NUM);
	*why = "no layers, or the mode-control table past the parameters";
	if (!n || n > 4096 || !in_area(size, KAI_HEAD_SIZE, n * KAI_MCTRL_SIZE))
		return -EINVAL;
	for (i = 0; i < n; i++) {
		u32 trig = kai_mctrl(parm, i, KAI_M_TRIG);
		struct kai_layer l;

		*why = "an I/O table past the parameters";
		if (!io_ok(parm, size, i))
			return -EINVAL;
		if (trig != KAI_TRIG_LL)
			continue;
		*why = "an LL layer's head or program past the parameters, or a bad engine";
		if (kai_net_layer(parm, size, i, &l))
			return -EINVAL;
	}
	*why = "";
	return 0;
}

int kai_net_layer(const u8 *parm, u32 size, u32 i, struct kai_layer *l)
{
	u32 n = kai_head(parm, KAI_H_MCTRL_NUM), head;

	if (i >= n)
		return -EINVAL;
	l->trig = kai_mctrl(parm, i, KAI_M_TRIG);
	l->gen_eng = kai_mctrl(parm, i, KAI_M_ENG);
	l->mode = kai_mctrl(parm, i, KAI_M_MODE);
	l->layer = kai_mctrl(parm, i, KAI_M_LAYER);
	if (l->trig != KAI_TRIG_LL)
		return -EINVAL;
	head = kai_mctrl(parm, i, KAI_M_ADDR);
	if (!in_area(size, head, sizeof(struct kai_ll_head)))
		return -EINVAL;
	l->eng = kai_rd32(parm + head + 12);
	l->ll_off = kai_rd32(parm + head + 4);
	l->ll_size = kai_rd32(parm + head + 8);
	if (l->eng > 3 || (l->ll_off & 3) || l->ll_size < 8 || (l->ll_size & 7) ||
	    !in_area(size, l->ll_off, l->ll_size))
		return -EINVAL;
	return 0;
}

/* map the value of the update at off; the count of unknown tags */
static int map_cmd(u8 *parm, u32 off, const struct kai_net_mem *mem)
{
	u64 c = kai_rd64(parm + off);
	u32 v = kai_ll_val(c);
	int bad;

	if (kai_ll_type(c) != KAI_LL_UPD && kai_ll_type(c) != KAI_LL_SUPD)
		return 0;
	bad = kai_map_tagged(&v, mem->model_pa, mem->buf_pa);
	kai_wr64(parm + off, (c & 0xFFFFFFFF00000000ull) | v);
	return bad;
}

/* a next ll / null command's address, an offset in the parameters, made physical */
static void map_next(u8 *parm, u32 off, const struct kai_net_mem *mem)
{
	u64 c = kai_rd64(parm + off);
	u32 a = kai_ll_addr(c);

	if (a)
		kai_wr64(parm + off, kai_ll_set_addr(c, (u32)(mem->parm_pa + a)));
}

static int patch_ll(u8 *parm, const struct kai_layer *l, const struct kai_net_mem *mem)
{
	unsigned int n = kai_ll_addr_cmds(l->eng), skip = kai_ll_block_skip(l->eng), k;
	u32 end = l->ll_off + l->ll_size - 8, at = l->ll_off;
	int multi = l->mode == KAI_NN_DEPTHWISE || l->mode == KAI_NN_CORR, bad = 0;

	/* the program's last command: null or next ll, its address physical */
	map_next(parm, end, mem);
	for (;;) {
		u32 blk = at;

		for (k = 0; k < n && at + 8 * k < end; k++)
			bad += map_cmd(parm, at + 8 * k, mem);
		if (!multi)
			break;
		/* the next "next ll" after this block starts the next block */
		for (at = blk + 8 * skip; at < end; at += 8)
			if (kai_ll_type(kai_rd64(parm + at)) == KAI_LL_NEXTLL)
				break;
		if (at >= end)
			break;
		map_next(parm, at, mem);
		at += 8;
	}
	return bad;
}

static int patch_data(u8 *p, const struct kai_net_mem *mem)
{
	u32 pa = kai_rd32(p), va = kai_rd32(p + 4);
	int bad = kai_map_tagged(&pa, mem->model_pa, mem->buf_pa);

	bad += kai_map_tagged(&va, mem->model_va, mem->buf_va);
	kai_wr32(p, pa);
	kai_wr32(p + 4, va);
	return bad;
}

int kai_net_patch(u8 *parm, u32 size, const struct kai_net_mem *mem)
{
	u32 n, i, k, last_layer = 0xFFFFFFFF;
	const char *why;
	int bad = 0;

	if (kai_net_check(parm, size, &why))
		return -EINVAL;
	n = kai_head(parm, KAI_H_MCTRL_NUM);
	for (i = 0; i < n; i++) {
		u32 layer = kai_mctrl(parm, i, KAI_M_LAYER);
		struct kai_layer l;

		/*
		 * The tables and programs are patched in place, and a model
		 * whose areas overlap the mode-control table could change the
		 * entries still to come: each entry's tables are checked again
		 * as they are used (kai_net_layer() checks the program).
		 */
		if (!io_ok(parm, size, i))
			return -EINVAL;
		/* the I/O tables: a layer's stripes share them */
		if (layer != last_layer) {
			u32 io = kai_mctrl(parm, i, KAI_M_IMEM), ic = kai_mctrl(parm, i, KAI_M_IMEM_CNT);
			u32 oo = kai_mctrl(parm, i, KAI_M_OMEM), oc = kai_mctrl(parm, i, KAI_M_OMEM_CNT);

			for (k = 0; k < ic; k++)
				bad += patch_data(parm + io + k * KAI_NN_DATA_SIZE, mem);
			for (k = 0; k < oc; k++)
				bad += patch_data(parm + oo + k * KAI_NN_DATA_SIZE, mem);
			last_layer = layer;
		}
		if (!kai_net_layer(parm, size, i, &l))
			bad += patch_ll(parm, &l, mem);
	}
	return bad;
}

static int in_range(u64 a, u64 base, u64 size)
{
	return a >= base && a - base < size;
}

/* the first layer's input address commands: SAI0 (CNN), SAI0..2 (NUE2) */
static unsigned int input_cmds(const struct kai_layer *l)
{
	return l->eng == KDRV_AI_ENG_NUE2 ? 3 : 1;
}

int kai_net_unmap(u8 *parm, u32 size, const struct kai_net_user *u)
{
	static const unsigned int ptr[] = {
		KAI_M_ADDR, KAI_M_IMEM, KAI_M_OMEM, KAI_M_IN_BUFINFO, KAI_M_OUT_BUFINFO,
	};
	u32 n, i, k, at;

	if (size < KAI_HEAD_SIZE || u->parm_va < size || u->parm_pa < size)
		return 0;
	n = kai_head(parm, KAI_H_MCTRL_NUM);
	if (!n || n > 4096 || !in_area(size, KAI_HEAD_SIZE, n * KAI_MCTRL_SIZE) ||
	    !in_range(kai_mctrl(parm, 0, KAI_M_ADDR), u->parm_va, size))
		return 0;		/* the file's form: offsets */
	for (i = 0; i < n; i++) {
		u8 *m = parm + KAI_HEAD_SIZE + i * KAI_MCTRL_SIZE;
		struct kai_layer l;

		for (k = 0; k < sizeof(ptr) / sizeof(ptr[0]); k++) {
			u32 v = kai_rd32(m + 4 * ptr[k]);

			if (in_range(v, u->parm_va, size))
				kai_wr32(m + 4 * ptr[k], v - u->parm_va);
		}
		if (kai_mctrl(parm, i, KAI_M_TRIG) != KAI_TRIG_LL)
			continue;
		/* the LL head's program address */
		at = kai_mctrl(parm, i, KAI_M_ADDR);
		if (!in_area(size, at, sizeof(struct kai_ll_head)))
			continue;
		if (in_range(kai_rd32(parm + at + 4), u->parm_va, size))
			kai_wr32(parm + at + 4, kai_rd32(parm + at + 4) - u->parm_va);
		if (kai_net_layer(parm, size, i, &l))
			continue;
		/* the program's next ll / next update addresses into user_parm */
		for (at = l.ll_off; at < l.ll_off + l.ll_size; at += 8) {
			u64 c = kai_rd64(parm + at);
			u32 t = kai_ll_type(c);

			if ((t == KAI_LL_NEXTLL || t == KAI_LL_NEXTUPD) &&
			    in_range(kai_ll_addr(c), u->parm_pa, size))
				kai_wr64(parm + at, kai_ll_set_addr(c, (u32)(kai_ll_addr(c) - u->parm_pa)));
		}
		/*
		 * The first layer's inputs: whatever libvendor_ai left there
		 * (not an address in the weights or the buffer) is cleared,
		 * INPUT_INIT puts the run's buffers in.
		 */
		if (i)
			continue;
		for (k = 0; k < input_cmds(&l) && 8 * (k + 1) <= l.ll_size; k++) {
			u64 c = kai_rd64(parm + l.ll_off + 8 * k);
			u32 v = kai_ll_val(c);

			if (kai_ll_type(c) == KAI_LL_UPD && !in_range(v, u->model_pa, u->model_size) &&
			    !in_range(v, u->buf_pa, u->buf_size))
				kai_wr64(parm + l.ll_off + 8 * k, c & 0xFFFFFFFF00000000ull);
		}
	}
	return 1;
}

int kai_net_input(u8 *parm, u32 size, const u8 *imem, unsigned int n, int sign)
{
	u32 tbl, cnt, k;
	struct kai_layer l;
	int pass;

	if (n > KAI_IMEM_MAX || kai_net_layer(parm, size, 0, &l) || !io_ok(parm, size, 0))
		return -EINVAL;
	/*
	 * The program's address updates: SAI0 (CNN), SAI0..2 (NUE2). Every
	 * input's command is checked (inside the program, an update) before
	 * any is changed: a refused input leaves the program as it was.
	 */
	for (pass = 0; pass < 2; pass++) {
		for (k = 0; k < input_cmds(&l) && k < n; k++) {
			const u8 *d = imem + k * KAI_NN_DATA_SIZE;
			u32 off = l.ll_off + 8 * k, pa = kai_rd32(d);
			u64 c;

			if (!kai_rd32(d + 8) || !pa)	/* size, pa: an input there */
				continue;
			if (8 * (k + 1) > l.ll_size)
				return -EINVAL;
			c = kai_rd64(parm + off);
			if (kai_ll_type(c) != KAI_LL_UPD)
				return -EINVAL;
			if (pass)
				kai_wr64(parm + off, (c & 0xFFFFFFFF00000000ull) |
					 (u32)(kai_ll_val(c) + (sign > 0 ? pa : 0u - pa)));
		}
	}
	/* and the first layer's input table */
	tbl = kai_mctrl(parm, 0, KAI_M_IMEM);
	cnt = kai_mctrl(parm, 0, KAI_M_IMEM_CNT);
	for (k = 0; k < n && k < cnt; k++) {
		const u8 *d = imem + k * KAI_NN_DATA_SIZE;

		if (!kai_rd32(d + 8) || !kai_rd32(d))
			continue;
		if (sign > 0)
			memcpy(parm + tbl + k * KAI_NN_DATA_SIZE, d, KAI_NN_DATA_SIZE);
		else
			memset(parm + tbl + k * KAI_NN_DATA_SIZE, 0, KAI_NN_DATA_SIZE);
	}
	return 0;
}
