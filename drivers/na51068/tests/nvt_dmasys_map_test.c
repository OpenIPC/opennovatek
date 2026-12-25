// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_nvt_dmasys (NA51068): the DDR map from ddr_chip_mapping. */
#include "host.h"
#include "../nvt_dmasys/dmasys_map.h"

int main(void)
{
	struct dmasys_map m;
	const u32 ahb[] = { 0, 0, 0, 0x10000000 };
	const u32 two[] = { 0, 0, 0, 0x20000000, 1, 0, 0x40000000, 0x10000000, 7 };

	/* AHB80N04R-MH: one 256 MiB DDR */
	dmasys_map_parse(&m, ahb, 4);
	CHECK_EQ(m.n, 1);
	CHECK(dmasys_map_find(&m, 0) != NULL);
	CHECK(dmasys_map_find(&m, 1) == NULL);
	CHECK(dmasys_map_range_ok(&m, 0, 0x09600000, 0x1000));
	CHECK(dmasys_map_range_ok(&m, 0, 0x0ffff000, 0x1000));
	CHECK(!dmasys_map_range_ok(&m, 0, 0x0ffff000, 0x1001));
	CHECK(!dmasys_map_range_ok(&m, 1, 0, 32));

	/* two DDRs and a stray cell */
	dmasys_map_parse(&m, two, 9);
	CHECK_EQ(m.n, 2);
	CHECK(dmasys_map_range_ok(&m, 1, 0x40000000, 0x10000000));
	CHECK(!dmasys_map_range_ok(&m, 1, 0x3ffffff0, 0x20));
	CHECK(!dmasys_map_range_ok(&m, 1, 0xfffffff0, 0x20));	/* no wrap */

	/* no node: one DDR 0 of unknown size, every range accepted */
	dmasys_map_parse(&m, NULL, 0);
	CHECK_EQ(m.n, 1);
	CHECK(dmasys_map_range_ok(&m, 0, 0xfff00000, 0x100000));
	CHECK(!dmasys_map_find(&m, 2));

	return test_failures ? 1 : 0;
}
