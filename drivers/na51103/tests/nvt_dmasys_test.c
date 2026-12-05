// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_nvt_dmasys: splitting into HWCOPY jobs. */
#include "host.h"
#include "../nvt_dmasys/dmasys_logic.h"
#include <nvt_abi.h>
#include <comm/nvt_dmasys.h>

/* /dev/dma_util: the host is LP64, so the AArch64 numbers */
NVT_ABI_SIZE(dma_util_t, 0x18, 0x28);
NVT_ABI_OFFSET(dma_util_t, pattern, 0x14, 0x24);
NVT_ABI_VALUE(DMA_UTIL_DO_DMA_MEMSET, 0x40186802, 0x40286802);

struct rec {
	int n, fail_at;
	u32 dst[8], src[8], len[8];
};

static int job(void *ctx, u32 dst, u32 src, u32 len)
{
	struct rec *r = ctx;

	if (r->n == r->fail_at)
		return -6;
	r->dst[r->n] = dst;
	r->src[r->n] = src;
	r->len[r->n] = len;
	r->n++;
	return 0;
}

int main(void)
{
	struct rec r = { .fail_at = -1 };

	CHECK_EQ(dmasys_split(0x1000, 0x2000, 0, job, &r), 0);
	CHECK_EQ(r.n, 0);

	CHECK_EQ(dmasys_split(0x1000, 0x2000, 4096, job, &r), 0);
	CHECK_EQ(r.n, 1);
	CHECK_EQ(r.len[0], 4096);

	memset(&r, 0, sizeof(r));
	r.fail_at = -1;
	CHECK_EQ(dmasys_split(0x10000000, 0x20000000, DMASYS_CHUNK * 2 + 64, job, &r), 0);
	CHECK_EQ(r.n, 3);
	CHECK_EQ(r.len[0], DMASYS_CHUNK);
	CHECK_EQ(r.len[1], DMASYS_CHUNK);
	CHECK_EQ(r.len[2], 64);
	CHECK_EQ(r.dst[1], 0x10000000 + DMASYS_CHUNK);
	CHECK_EQ(r.src[2], 0x20000000 + 2 * DMASYS_CHUNK);

	memset(&r, 0, sizeof(r));
	r.fail_at = 1;
	CHECK_EQ(dmasys_split(0, 0, DMASYS_CHUNK * 3, job, &r), -6);
	CHECK_EQ(r.n, 1);	/* stops at the first failing job */

	memset(&r, 0, sizeof(r));
	r.fail_at = -1;
	CHECK_EQ(dmasys_split(0, 0, DMASYS_CHUNK, job, &r), 0);
	CHECK_EQ(r.n, 1);
	TEST_DONE();
}
