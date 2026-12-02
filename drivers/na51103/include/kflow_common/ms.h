/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Memory-service object caches of the vendor ms.ko (kflow_common/ms), as
 * called by usr_proc. ms.ko is not replaced yet and its vendor build does
 * not load on 5.10: modules that want these at run time take them with
 * symbol_get() (see usr_proc/usr_em.c) instead of linking against them.
 */
#ifndef _KFLOW_COMMON_MS_H_
#define _KFLOW_COMMON_MS_H_

/*
 * A cache of size-byte objects with reserve_count preallocated, growing on
 * demand when can_extend; name shows up in ms's /proc files.
 */
void *ms_cache_create(int size, int reserve_count, int can_extend, char *name);
int ms_cache_destroy(void *p_cache);
void *ms_cache_alloc(void *p_cache, int size);
int ms_cache_free(void *p_cache, void *buffer);

#endif /* _KFLOW_COMMON_MS_H_ */
