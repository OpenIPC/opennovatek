// SPDX-License-Identifier: GPL-2.0
/*
 * open_ms: the buffer-pool half of the vendor ms.ko, NOT IMPLEMENTED yet.
 *
 * The fixed and variable-length pools are configured and used only by the
 * graph service (gs.ko) and vpd.ko, both still closed (and, as 4.19
 * builds, not loadable on 5.10). The pool allocator will be written with
 * them, where it can be exercised. Until then every pool entry point is
 * exported, so modules that link against ms resolve, and fails the way the
 * vendor's does for an unknown pool or buffer: NULL, -1, 0 or "nothing
 * found". The first call of each logs once.
 *
 * ms_mgr_create()/ms_mgr_destroy() succeed (there is a manager, with no
 * pools); ms_phy_address() returns its argument, as the vendor build does.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/errno.h>
#include <comm/log.h>
#include <kflow_common/ms.h>
#include "ms_int.h"

#define NOT_IMPL() do { \
	static bool warned; \
	if (!warned) { \
		warned = true; \
		pr_warn("ms: %s: buffer pools are not implemented by open_ms\n", __func__); \
		printm("MS", "%s: buffer pools not implemented\n", __func__); \
	} \
} while (0)

long ms_pool_ioctl(unsigned int cmd, unsigned long arg)
{
	NOT_IMPL();
	return -EOPNOTSUPP;
}

int ms_mgr_create(void)
{
	return 0;
}
EXPORT_SYMBOL(ms_mgr_create);

void ms_mgr_destroy(void)
{
}
EXPORT_SYMBOL(ms_mgr_destroy);

void *ms_phy_address(void *va)
{
	return va;
}
EXPORT_SYMBOL(ms_phy_address);

int ms_pool_create(int ms_pool_point_array[], int pool_nr, ms_pool_attribute_t *attr_array,
		   int flag_array[], unsigned int start_pa)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_pool_create);

int ms_pool_destroy(ms_pool_t **pool)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_pool_destroy);

void *ms_fixed_buf_alloc(ms_pool_t *pool, unsigned int size, const user_token_t user, char *name,
			 enum MS_TAG alloc_tag, unsigned int alloc_fd)
{
	NOT_IMPL();
	return NULL;
}
EXPORT_SYMBOL(ms_fixed_buf_alloc);

void *ms_varlen_buf_alloc(ms_pool_t *ms_pool, unsigned int slot_id, unsigned int size,
			  unsigned char *need_realloc, const user_token_t user, int can_from_free,
			  enum MS_TAG alloc_tag)
{
	NOT_IMPL();
	return NULL;
}
EXPORT_SYMBOL(ms_varlen_buf_alloc);

int ms_buf_free(void *buf, enum MS_TAG free_tag)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_buf_free);

int ms_reserve_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id, unsigned int fd)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_reserve_buffer);

int ms_release_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_release_buffer);

int ms_reserve_varlen_buffer(void *buf, enum MS_TAG caller)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_reserve_varlen_buffer);

int ms_release_varlen_buffer(void *buf, enum MS_TAG caller)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_release_varlen_buffer);

int ms_varlen_pool_layout_change(ms_pool_t *pool, const ms_varlen_pool_layout_t *layout, int ver)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_varlen_pool_layout_change);

int ms_fixed_pool_layout_change(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_fixed_pool_layout_change);

int ms_clear_fixed_pool_layout(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_clear_fixed_pool_layout);

int ms_clear_varlen_pool_layout(ms_pool_t *ms_pool, const ms_varlen_pool_layout_t *layout,
				int ver)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_clear_varlen_pool_layout);

void ms_notify_fromGs(ms_pool_t *ms_pool, int ver)
{
	NOT_IMPL();
}
EXPORT_SYMBOL(ms_notify_fromGs);

int ms_two_fixed_buf_cancel_wait(ms_pool_t *ms_pool, ms_pool_t *sub_ms_pool,
				 const user_token_t user)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_two_fixed_buf_cancel_wait);

int ms_fixed_buf_start_to_wait(ms_pool_t *ms_pool[], unsigned int size[], void *priv,
			       const user_token_t user, void *cb)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_fixed_buf_start_to_wait);

unsigned int ms_fixed_buf_query_wait(ms_pool_t *ms_pool)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_fixed_buf_query_wait);

int ms_check_job_buf_id(ms_pool_t *ms_pool, unsigned int max_bid, unsigned int min_bid)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_check_job_buf_id);

int ms_varlen_buf_complete(ms_pool_t *pool, unsigned int slot_id, void *buf,
			   unsigned int used_size)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_varlen_buf_complete);

int ms_get_fixed_pool_usage_in_order(ms_pool_t *ms_pool, int *count, fragment_t *fragment_ary)
{
	NOT_IMPL();
	if (count)
		*count = 0;
	return -1;
}
EXPORT_SYMBOL(ms_get_fixed_pool_usage_in_order);

ms_check_result_t ms_check_fixed_buf(ms_pool_t *ms_pool[], unsigned int size[],
				     const user_token_t user, char *name)
{
	NOT_IMPL();
	return MS_ALL_FAIL;
}
EXPORT_SYMBOL(ms_check_fixed_buf);

ms_check_result_t ms_get_fixed_buf_nr(ms_pool_t *ms_pool[], unsigned int size[],
				      unsigned int *pool_nr[], const user_token_t user, char *name)
{
	NOT_IMPL();
	return MS_ALL_FAIL;
}
EXPORT_SYMBOL(ms_get_fixed_buf_nr);

unsigned int ms_get_buf_pa(void *header)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_get_buf_pa);

unsigned int ms_get_buf_va(void *header)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_get_buf_va);

unsigned int ms_get_ddr_id(void *header)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_get_ddr_id);

int ms_get_varbuf_size(void *header, unsigned int index)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_get_varbuf_size);

unsigned int ms_user_pa_to_va(unsigned int user_pa, unsigned int ddrid)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_user_pa_to_va);

int ms_check_user_buffer(void *paddr, int ddr_id)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_check_user_buffer);

int ms_varlen_get_usedbuf_counter(ms_pool_t *ms_pool, unsigned int slot_id)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_varlen_get_usedbuf_counter);

void ms_get_pool_size(ms_pool_t *ms_pool, unsigned int *pool_size)
{
	NOT_IMPL();
	if (pool_size)
		*pool_size = 0;
}
EXPORT_SYMBOL(ms_get_pool_size);

unsigned int ms_get_alloc_fixedbuf_cnt_by_fd(ms_pool_t *ms_pool, unsigned int size,
					     unsigned int alloc_fd)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_get_alloc_fixedbuf_cnt_by_fd);

unsigned int ms_get_fixedpool_unused_size(ms_pool_t *ms_pool)
{
	NOT_IMPL();
	return 0;
}
EXPORT_SYMBOL(ms_get_fixedpool_unused_size);

int ms_set_varlen_pool_ringbuf_state(ms_pool_t *ms_pool, int state)
{
	NOT_IMPL();
	return -1;
}
EXPORT_SYMBOL(ms_set_varlen_pool_ringbuf_state);

/* no pools, so no buffer of any pool is held: nothing to release, no fd to report */
int ms_clear_all_blk(unsigned long arg)
{
	return 0;
}
EXPORT_SYMBOL(ms_clear_all_blk);

int ms_clear_pool_blk(char *pool_name, int ddr_id)
{
	NOT_IMPL();
	return -2;	/* vendor: pool not found */
}
EXPORT_SYMBOL(ms_clear_pool_blk);

int ms_query_reserve_buf_fd(int fd_arry_nr, unsigned int *fd_result)
{
	return 0;
}
EXPORT_SYMBOL(ms_query_reserve_buf_fd);

int ms_query_reserve_buf_fd_by_pool(int fd_arry_nr, unsigned int *fd_result, char *pool_name,
				    unsigned int ddr_id)
{
	NOT_IMPL();
	return -1;	/* vendor: pool not found */
}
EXPORT_SYMBOL(ms_query_reserve_buf_fd_by_pool);

int ms_ioctl_user_get_pool_size(unsigned long arg)
{
	NOT_IMPL();
	return -2;	/* vendor: pool not in ms */
}
EXPORT_SYMBOL(ms_ioctl_user_get_pool_size);
