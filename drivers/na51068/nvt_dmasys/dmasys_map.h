/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The DDR map of open_nvt_dmasys on NA51068, from the device tree's
 * ddr_chip_mapping/mapping cells: <ddr_id chip_id start size> per DDR.
 * Without the node (or with a malformed one) the table is one DDR, id 0 on
 * chip 0 at 0, of unknown size, as the vendor's default. Also built on the
 * host by tests/nvt_dmasys_map_test.c.
 */
#ifndef NA51068_DMASYS_MAP_H
#define NA51068_DMASYS_MAP_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define DMASYS_MAP_MAX	8	/* MAX_DDR_NR */

struct dmasys_ddr {
	u32 ddr_id, chip_id, start, size;	/* size 0: unknown */
};

struct dmasys_map {
	int n;
	struct dmasys_ddr ddr[DMASYS_MAP_MAX];
};

/* cells: n u32 from the property (n a multiple of 4, else the extra is ignored) */
static inline void dmasys_map_parse(struct dmasys_map *m, const u32 *cells, int n)
{
	int i;

	m->n = 0;
	for (i = 0; i + 4 <= n && m->n < DMASYS_MAP_MAX; i += 4) {
		struct dmasys_ddr *d = &m->ddr[m->n++];

		d->ddr_id = cells[i];
		d->chip_id = cells[i + 1];
		d->start = cells[i + 2];
		d->size = cells[i + 3];
	}
	if (!m->n) {
		m->n = 1;
		m->ddr[0].ddr_id = 0;
		m->ddr[0].chip_id = 0;
		m->ddr[0].start = 0;
		m->ddr[0].size = 0;
	}
}

static inline const struct dmasys_ddr *dmasys_map_find(const struct dmasys_map *m, int ddr_id)
{
	int i;

	for (i = 0; i < m->n; i++)
		if ((int)m->ddr[i].ddr_id == ddr_id)
			return &m->ddr[i];
	return NULL;
}

/* [pa, pa + size) lies in that DDR (always, when its size is unknown) */
static inline bool dmasys_map_range_ok(const struct dmasys_map *m, int ddr_id, u32 pa, u32 size)
{
	const struct dmasys_ddr *d = dmasys_map_find(m, ddr_id);

	if (!d)
		return false;
	if (!d->size)
		return true;
	return pa >= d->start && (u64)pa + size <= (u64)d->start + d->size;
}

#endif
