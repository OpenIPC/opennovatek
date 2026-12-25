/* SPDX-License-Identifier: GPL-2.0 */
/*
 * HWCOPY register map and request -> register programming, free of kernel
 * dependencies so tests/kdrv_hwcopy_test.c can run it against a fake
 * register file. See docs/hdal-core.md, "HWCOPY engine".
 */
#ifndef KDRV_HWCOPY_LOGIC_H
#define KDRV_HWCOPY_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <comm/hwcopy.h>
#include <kwrap/error_no.h>

#define HWCP_START		0x00	/* write 1: start the programmed operation */
#define HWCP_CTRL		0x04
#define   HWCP_CTRL_MODE	0x3u	/* [1:0] HWCOPY_CMD */
#define   HWCP_CTRL_BIT6	(1u << 6)	/* cleared at first open, meaning unknown */
#define HWCP_INTEN		0x08	/* [0] done interrupt enable */
#define HWCP_INTSTS		0x0c	/* [0] done, write 1 to clear */
#define   HWCP_INT_DONE		(1u << 0)
#define HWCP_SRC_LOFF		0x14	/* [16:0] source line offset, block copy */
#define HWCP_LINES		0x18	/* [13:0] block height */
#define HWCP_WIDTH		0x1c	/* [13:0] block width in bytes */
#define HWCP_DST_LOFF		0x24	/* [16:0] destination line offset, block modes */
#define HWCP_LENGTH		0x28	/* [25:0] linear length in bytes */
#define HWCP_PATTERN		0x2c	/* 32-bit fill pattern */
#define HWCP_SRC_ADDR_L		0x40
#define HWCP_SRC_ADDR_H		0x44	/* [3:0] address bits 35:32 */
#define HWCP_DST_ADDR_L		0x48
#define HWCP_DST_ADDR_H		0x4c	/* [3:0] address bits 35:32 */

#define HWCP_LOFF_MASK		0x1ffffu
#define HWCP_DIM_MASK		0x3fffu
#define HWCP_LENGTH_MASK	0x3ffffffu
#define HWCP_LENGTH_MAX		HWCP_LENGTH_MASK

#define HWCP_QUEUE_LEN		16	/* pending requests per engine (vendor: 16) */

/* a validated request, owned by the driver's queue */
struct hwcp_job {
	u32 cmd;
	bool has_src, has_dst;
	struct hwcopy_mem src, dst;	/* next pointers not used */
	u32 pattern, length;
};

struct hwcp_write {
	u32 off, val;
};

#define HWCP_MAX_WRITES		12

/*
 * Copy and check a caller's request. The vendor accepts at most two
 * buffers (one of each type) and requires 4-byte aligned line offsets
 * for the block modes; it also rejects a linear set of length 0 and a
 * block set without width or height. The open driver additionally
 * requires the buffers each mode reads and writes and nonzero sizes.
 */
static inline int hwcp_job_from_request(struct hwcp_job *job,
					const struct hwcopy_request *req)
{
	const struct hwcopy_mem *m;
	int n = 0;

	if (!req)
		return E_NOEXS;
	memset(job, 0, sizeof(*job));
	if ((u32)req->cmd > HWCOPY_BLOCK_COPY)
		return E_PAR;
	job->cmd = req->cmd;
	for (m = req->mem; m; m = m->next) {
		if (++n > 2)
			return E_PAR;
		if (m->type == HWCOPY_MEM_SRC && !job->has_src) {
			job->src = *m;
			job->src.next = NULL;
			job->has_src = true;
		} else if (m->type == HWCOPY_MEM_DST && !job->has_dst) {
			job->dst = *m;
			job->dst.next = NULL;
			job->has_dst = true;
		} else {
			return E_PAR;
		}
	}
	if (req->data) {
		job->pattern = req->data->pattern;
		job->length = req->data->length;
	}
	if (!job->has_dst)
		return E_PAR;
	switch (job->cmd) {
	case HWCOPY_LINEAR_SET:
		if (!job->length || job->length > HWCP_LENGTH_MAX || !req->data)
			return E_PAR;
		break;
	case HWCOPY_LINEAR_COPY:
		if (!job->has_src || !job->length || job->length > HWCP_LENGTH_MAX)
			return E_PAR;
		break;
	case HWCOPY_BLOCK_SET:
		if (!req->data || !job->dst.width || !job->dst.height ||
		    job->dst.width > HWCP_DIM_MASK || job->dst.height > HWCP_DIM_MASK ||
		    (job->dst.lineoffset & 3) || job->dst.lineoffset > HWCP_LOFF_MASK)
			return E_PAR;
		break;
	case HWCOPY_BLOCK_COPY:
		/* the block size is taken from the source */
		if (!job->has_src || !job->src.width || !job->src.height ||
		    job->src.width > HWCP_DIM_MASK || job->src.height > HWCP_DIM_MASK ||
		    (job->src.lineoffset & 3) || (job->dst.lineoffset & 3) ||
		    job->src.lineoffset > HWCP_LOFF_MASK ||
		    job->dst.lineoffset > HWCP_LOFF_MASK)
			return E_PAR;
		break;
	}
	return E_OK;
}

/*
 * The register writes that start a job, in the vendor's order: buffer
 * addresses (and line offsets), sizes, pattern, mode, start. ctrl is the
 * current value of HWCP_CTRL. Returns the number of writes.
 */
static inline int hwcp_program(const struct hwcp_job *job, u32 ctrl,
			       struct hwcp_write *w)
{
	int n = 0;

#define HWCP_W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	if (job->has_src) {
		HWCP_W(HWCP_SRC_ADDR_L, job->src.addr);
		HWCP_W(HWCP_SRC_ADDR_H, 0);	/* 32-bit physical addresses */
		if (job->cmd == HWCOPY_BLOCK_COPY)
			HWCP_W(HWCP_SRC_LOFF, job->src.lineoffset & HWCP_LOFF_MASK);
	}
	HWCP_W(HWCP_DST_ADDR_L, job->dst.addr);
	HWCP_W(HWCP_DST_ADDR_H, 0);
	if (job->cmd == HWCOPY_BLOCK_SET || job->cmd == HWCOPY_BLOCK_COPY)
		HWCP_W(HWCP_DST_LOFF, job->dst.lineoffset & HWCP_LOFF_MASK);

	switch (job->cmd) {
	case HWCOPY_LINEAR_SET:
		HWCP_W(HWCP_LENGTH, job->length & HWCP_LENGTH_MASK);
		HWCP_W(HWCP_PATTERN, job->pattern);
		break;
	case HWCOPY_BLOCK_SET:
		HWCP_W(HWCP_LINES, job->dst.height & HWCP_DIM_MASK);
		HWCP_W(HWCP_WIDTH, job->dst.width & HWCP_DIM_MASK);
		HWCP_W(HWCP_PATTERN, job->pattern);
		break;
	case HWCOPY_LINEAR_COPY:
		HWCP_W(HWCP_LENGTH, job->length & HWCP_LENGTH_MASK);
		break;
	case HWCOPY_BLOCK_COPY:
		HWCP_W(HWCP_LINES, job->src.height & HWCP_DIM_MASK);
		HWCP_W(HWCP_WIDTH, job->src.width & HWCP_DIM_MASK);
		break;
	}
	HWCP_W(HWCP_CTRL, (ctrl & ~HWCP_CTRL_MODE) | job->cmd);
	HWCP_W(HWCP_START, 1);
#undef HWCP_W
	return n;
}

#endif /* KDRV_HWCOPY_LOGIC_H */
