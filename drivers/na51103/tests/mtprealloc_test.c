// SPDX-License-Identifier: GPL-2.0
/* Host tests for mtprealloc's slot mapping (mtprealloc/mtprealloc_slots.c). */
#include "host.h"
#include "../mtprealloc/mtprealloc_slots.c"

static void test_sizes(void)
{
	unsigned long total = 0;
	int i;

	for (i = 0; i < MTPREALLOC_NSLOTS; i++)
		total += mtprealloc_slot_size(i);
	CHECK_EQ(total, 70 * 0x3804 + 2 * 0xf04 + 8 * 0x6000 + 0x400);
	CHECK_EQ(mtprealloc_slot_size(69), 0x3804);
	CHECK_EQ(mtprealloc_slot_size(70), 0xf04);
	CHECK_EQ(mtprealloc_slot_size(71), 0xf04);
	CHECK_EQ(mtprealloc_slot_size(72), 0x6000);
	CHECK_EQ(mtprealloc_slot_size(79), 0x6000);
	CHECK_EQ(mtprealloc_slot_size(80), 0x400);
	CHECK_EQ(mtprealloc_slot_size(81), 0);
	CHECK_EQ(mtprealloc_slot_size(-1), 0);
}

/* The calls mt7601Usta's RTMPAllocTxRxRingMemory makes. */
static void test_mt7601_calls(void)
{
	int seen[MTPREALLOC_NSLOTS] = { 0 };
	int type, index, s;

	for (type = 0; type < 4; type++)
		for (index = 0; index < 14; index++) {
			s = mtprealloc_slot(0x3804, index, type);
			CHECK_EQ(s, type * 14 + index);
			if (s >= 0)
				CHECK(!seen[s]++);
		}
	CHECK_EQ(mtprealloc_slot(0xf04, 0, 0x46), 70);
	CHECK_EQ(mtprealloc_slot(0xf04, 0, 0x47), 71);
	for (type = 0x48; type < 0x50; type++)
		CHECK_EQ(mtprealloc_slot(0x6000, 0, type), type);
	CHECK_EQ(mtprealloc_slot(0x400, 0, 0x50), 80);
	/* type 4 exists too */
	CHECK_EQ(mtprealloc_slot(0x100, 13, 4), 69);
}

static void test_rejects(void)
{
	CHECK_EQ(mtprealloc_slot(0x3805, 0, 0), -1);	/* too big */
	CHECK_EQ(mtprealloc_slot(0xf05, 0, 0x46), -1);
	CHECK_EQ(mtprealloc_slot(0x6001, 0, 0x48), -1);
	CHECK_EQ(mtprealloc_slot(0x401, 0, 0x50), -1);
	CHECK_EQ(mtprealloc_slot(0x100, 14, 0), -1);	/* index out of range */
	CHECK_EQ(mtprealloc_slot(0x100, -1, 0), -1);
	CHECK_EQ(mtprealloc_slot(0x100, 0, 5), -1);	/* unknown types */
	CHECK_EQ(mtprealloc_slot(0x100, 0, 0x45), -1);
	CHECK_EQ(mtprealloc_slot(0x100, 0, 0x51), -1);
	CHECK_EQ(mtprealloc_slot(0x100, 0, -1), -1);
	CHECK_EQ(mtprealloc_slot(-1, 0, 0x50), -1);
	/* index is ignored above the TX types */
	CHECK_EQ(mtprealloc_slot(0x400, 7, 0x50), 80);
}

int main(void)
{
	test_sizes();
	test_mt7601_calls();
	test_rejects();
	TEST_DONE();
}
