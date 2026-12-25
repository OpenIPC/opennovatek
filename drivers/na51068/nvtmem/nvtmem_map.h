/* SPDX-License-Identifier: GPL-2.0 */
/*
 * nvtmem's DDR map: the tree's ddr_chip_mapping/mapping property, groups
 * of <ddr id, chip id, start, size>, and what is read out of it. No kernel
 * dependencies (also built by tests/nvtmem_test.c).
 */
#ifndef _NVTMEM_MAP_H
#define _NVTMEM_MAP_H

struct nvtmem_map_entry {
	u32 ddrid, chipid, start, size;
	bool active;
};

struct nvtmem_map {
	struct nvtmem_map_entry e[MAX_DDR_NR];
	u32 hdal_base[MAX_DDR_NR], hdal_size[MAX_DDR_NR];
};

/* fill the map from n u32 cells of "mapping"; no property: one empty DDR 0 */
static inline int nvtmem_map_parse(struct nvtmem_map *m, const u32 *cells, int n)
{
	int i, k = 0;

	memset(m->e, 0, sizeof(m->e));
	if (!cells || n <= 0) {
		m->e[0].active = true;
		return 1;
	}
	for (i = 0; i + 3 < n && k < MAX_DDR_NR; i += 4, k++) {
		m->e[k].ddrid = cells[i];
		m->e[k].chipid = cells[i + 1];
		m->e[k].start = cells[i + 2];
		m->e[k].size = cells[i + 3];
		m->e[k].active = true;
	}
	return k;
}

static inline void nvtmem_map_ddrinfo(const struct nvtmem_map *m, nvtmem_ddrinfo_t *info)
{
	int i;

	memset(info, 0, sizeof(*info));
	for (i = 0; i < MAX_DDR_NR; i++) {
		struct membank_s *b;

		if (!m->e[i].active)
			continue;
		b = &info->bank[info->nr_banks++];
		b->start = m->e[i].start;
		b->size = m->e[i].size;
		b->ddrid = m->e[i].ddrid;
		b->chip = m->e[i].chipid;
	}
}

static inline void nvtmem_map_ddr_all(const struct nvtmem_map *m, struct nvtmem_ddr_all *all)
{
	int i;

	memset(all, 0, sizeof(*all));
	for (i = 0; i < MAX_DDR_NR; i++) {
		if (!m->e[i].active)
			continue;
		all->bank[all->nr_banks].start = m->e[i].start;
		all->bank[all->nr_banks].size = m->e[i].size;
		all->bank[all->nr_banks].ddrid = m->e[i].ddrid;
		all->nr_banks++;
	}
}

/*
 * Where an mmap() of len bytes at physical offset off goes, as the vendor
 * decides it: below the HDAL area, 0 (a fresh CMA buffer, offset 0 being
 * the usual request); inside it, 1 (mapped as is); running past its end or
 * beyond it, -1 (EINVAL).
 */
static inline int nvtmem_map_in_hdal(const struct nvtmem_map *m, u32 off, u32 len)
{
	u64 base = m->hdal_base[0], end = base + m->hdal_size[0];

	if (off < base)
		return 0;
	return ((u64)off + len > end) ? -1 : 1;
}

#endif
