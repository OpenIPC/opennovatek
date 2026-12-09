// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: the buffer pools libhdal lays over the video memory
 * (VPD_SET_MEM_INIT): each entry becomes a gs hybrid pool (the pool and
 * its shared pools) with one layout per member, which graphs fill at apply.
 */
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <kflow_common/usr.h>
#include "vpd_int.h"

#define POOL_NAME_LEN	(MS_MAX_NAME_LENGTH + 1)

struct vpd_pool {
	void *pool;			/* gs/ms pool */
	void *layout;
	char name[POOL_NAME_LEN];
};

/* named pool types by DDR; pools of other types (user pools) only in user_pools */
static struct vpd_pool pools[VPD_POOL_TYPE_COUNT][VPD_MAX_DDR_NUM];
static int hybrid_id[VPD_POOL_TYPE_COUNT];
static int next_hybrid = 1;
static vpd_mem_init_t *mem_init;	/* the entries user space gave, NULL before init */

#define MAX_USER_POOLS	64
static struct vpd_pool user_pools[MAX_USER_POOLS];
static int n_user_pools;

void *vpd_pool_handle(unsigned int type, unsigned int ddr)
{
	if (type >= VPD_POOL_TYPE_COUNT || ddr >= VPD_MAX_DDR_NUM)
		return NULL;
	return pools[type][ddr].pool;
}

void *vpd_pool_layout(unsigned int type, unsigned int ddr)
{
	if (type >= VPD_POOL_TYPE_COUNT || ddr >= VPD_MAX_DDR_NUM)
		return NULL;
	return pools[type][ddr].layout;
}

int vpd_pool_hybrid_id(unsigned int type)
{
	return type < VPD_POOL_TYPE_COUNT ? hybrid_id[type] : 0;
}

static struct vpd_pool *pool_slot(unsigned int type, unsigned int ddr)
{
	if (type < VPD_END_POOL)
		return &pools[type][ddr];
	if (n_user_pools < MAX_USER_POOLS)
		return &user_pools[n_user_pools++];
	return NULL;
}

static int create_pool(const vpd_pool_size_info_t *p)
{
	mspool_info_t info[VPD_SHARED_POOL_NUM + 1];
	struct vpd_pool *slot[VPD_SHARED_POOL_NUM + 1];
	unsigned int types[VPD_SHARED_POOL_NUM + 1];
	int n, i, hid;

	n = vpd_pool_members(p, types);
	if (n <= 0)
		return n;
	memset(info, 0, sizeof(info));
	hid = n > 1 ? next_hybrid++ : 0;
	for (i = 0; i < n; i++) {
		slot[i] = pool_slot(types[i], p->ddr_id);
		if (!slot[i] || slot[i]->pool) {
			vpd_err("pool %s ddr%u: %s\n", vpd_pool_name(types[i]), p->ddr_id,
				slot[i] ? "already created" : "too many user pools");
			return -EINVAL;
		}
		if (types[i] < VPD_END_POOL) {
			snprintf(slot[i]->name, POOL_NAME_LEN, "%s_ddr%u", vpd_pool_name(types[i]),
				 p->ddr_id);
			hybrid_id[types[i]] = hid;
		} else if (vpd_user_pool_name(types[i])) {
			snprintf(slot[i]->name, POOL_NAME_LEN, "%s_ddr%u",
				 vpd_user_pool_name(types[i]), p->ddr_id);
		} else {
			snprintf(slot[i]->name, POOL_NAME_LEN, "Pool_type_%u_ddr%u", types[i], p->ddr_id);
		}
		info[i].ddr_vch = p->ddr_id;
		info[i].size = i ? 0 : p->size;
		info[i].type = types[i] < VPD_END_POOL && vpd_pool_is_variable(types[i]) ?
			       POOL_VAR_SIZE : POOL_FIXED_SIZE;
		info[i].name = slot[i]->name;
		vpd_pool_option(types[i], quiet, &info[i].option, &info[i].flag);
		info[i].priv_date = types[i];
	}
	/* the pools' physical addresses are 32 bits in gs and ms (DRAM is the first GiB) */
	if (p->start_addr > U32_MAX) {
		vpd_err("pool %s at %#lx: beyond 4 GiB\n", slot[0]->name, p->start_addr);
		return -EINVAL;
	}
	if (gs_create_hybrid_buffer_pool(info, n, p->start_addr) < 0) {
		vpd_err("gs_create_hybrid_buffer_pool %s (%u KiB at %#lx) failed\n",
			slot[0]->name, p->size >> 10, p->start_addr);
		return -EIO;
	}
	for (i = 0; i < n; i++) {
		slot[i]->pool = info[i].pool;
		if (slot[i]->pool)
			slot[i]->layout = gs_new_pool_layout(slot[i]->pool);
		if (!slot[i]->layout)
			vpd_err("%s: no layout\n", slot[i]->name);
		if (!quiet)
			pr_info("vpd: (%02u)%s DDR%u (%uKB)\n", types[i], slot[i]->name, p->ddr_id,
				info[i].size >> 10);
	}
	return n;
}

/* 0, or gs's error: a pool a graph version still uses stays */
static int destroy_pool(struct vpd_pool *p)
{
	int ret = 0;

	if (p->pool) {
		ret = gs_destroy_buffer_pool(p->pool);
		if (ret < 0 && ret != GS_INVALID_ARGUMENT) {
			vpd_err("pool %s still in use (%d)\n", p->name, ret);
			return ret;
		}
	}
	if (p->layout)
		gs_del_pool_layout(p->layout);
	memset(p, 0, sizeof(*p));
	return 0;
}

/* 0 when every pool is gone */
static int destroy_pools(void)
{
	unsigned int t, d;
	int i, busy = 0;

	for (t = 0; t < VPD_POOL_TYPE_COUNT; t++)
		for (d = 0; d < VPD_MAX_DDR_NUM; d++)
			busy |= destroy_pool(&pools[t][d]) < 0;
	for (i = 0; i < n_user_pools; i++)
		busy |= destroy_pool(&user_pools[i]) < 0;
	if (busy)
		return -1;
	n_user_pools = 0;
	memset(hybrid_id, 0, sizeof(hybrid_id));
	next_hybrid = 1;
	return 0;
}

static long set_mem_init(vpd_arg_t arg)
{
	vpd_mem_init_t *m;
	int i, ret = 0;

	if (mem_init) {
		vpd_err("mem init: already done\n");
		return -EFAULT;
	}
	m = vmalloc(sizeof(*m));
	if (!m)
		return -ENOMEM;
	if (vpd_arg_in(m, arg, sizeof(*m))) {
		vfree(m);
		return -EFAULT;
	}
	if (!quiet)
		pr_info("vpd: DDR  Type   Size       Addr          Name\n");
	for (i = 0; i < VPD_MAX_POOL_NUM && m->pool_info[i].size; i++) {
		ret = create_pool(&m->pool_info[i]);
		if (ret < 0)
			break;
	}
	mem_init = m;	/* kept even on failure: uninit then frees what was made */
	return ret < 0 ? -EFAULT : 0;
}

/* how long an uninit waits for the versions the process replaced to finish */
#define UNINIT_WAIT_MS	2000

/* vpd_lock held (dropped while it waits) */
static long set_mem_uninit(void)
{
	unsigned long end = jiffies + msecs_to_jiffies(UNINIT_WAIT_MS);

	/*
	 * The versions a process replaced at its stop (an empty graph
	 * applied) are deleted once their last jobs are back, from gs's idle
	 * notification, and until then they hold their pools: a capture job
	 * of 1024 samples is out for 128 ms, and the work item can run later
	 * still on a busy CPU. The process' uninit comes right after its
	 * stop, so it waits for them; without that the pools stayed, mem
	 * init with them, and the next process could not lay its own.
	 */
	for (;;) {
		if (!mem_init) {
			pr_info("vpd: HDAL mem already uninit\n");
			return -EFAULT;
		}
		if (!vpd_graph_retire() || time_after(jiffies, end))
			break;
		mutex_unlock(&vpd_lock);
		msleep(10);
		mutex_lock(&vpd_lock);
	}
	/* the clear-window painter may be writing into the display pools' frames */
	vpd_disp_wait_painter();
	if (!mem_init)
		return -EFAULT;
	/* a pool a graph version still uses is kept, and the call fails */
	if (destroy_pools())
		return -EBUSY;
	vfree(mem_init);
	mem_init = NULL;
	return 0;
}

/* in: ddr_id and type; out: the entry user space set (size 0 if none) */
static long get_pool_info(vpd_arg_t arg)
{
	vpd_pool_size_info_t p;
	int i;

	if (vpd_arg_in(&p, arg, sizeof(p)))
		return -EFAULT;
	if (mem_init)
		for (i = 0; i < VPD_MAX_POOL_NUM && mem_init->pool_info[i].size; i++)
			if (mem_init->pool_info[i].ddr_id == p.ddr_id &&
			    mem_init->pool_info[i].type == p.type) {
				p = mem_init->pool_info[i];
				goto found;
			}
	p.size = 0;
	p.start_addr = 0;
found:
	return vpd_arg_out(arg, &p, sizeof(p)) ? -EFAULT : 0;
}

/* arg: a number (the vendor's), not a pointer */
static long clear_all_blk(unsigned long arg)
{
	unsigned int *fds;
	int n, i, ret;

	n = ms_query_reserve_buf_fd(0, NULL);
	if (n > 0) {
		fds = kcalloc(n, sizeof(*fds), GFP_KERNEL);
		if (!fds)
			return -1;
		n = ms_query_reserve_buf_fd(n, fds);
		for (i = 0; i < n; i++)
			usr_stop_fd(fds[i]);
		kfree(fds);
	}
	ret = ms_clear_all_blk(arg);
	if (ret < 0)
		vpd_err("ms_clear_all_blk failed (%d)\n", ret);
	return ret;
}

static long clear_blk_by_pool(vpd_arg_t arg)
{
	vpd_clear_pool_blk_t c;
	unsigned int *fds;
	int n, i, ret;

	if (vpd_arg_in(&c, arg, sizeof(c)))
		return -EFAULT;
	c.pool_name[sizeof(c.pool_name) - 1] = 0;
	n = ms_query_reserve_buf_fd_by_pool(0, NULL, c.pool_name, c.ddr_id);
	if (n > 0) {
		fds = kcalloc(n, sizeof(*fds), GFP_KERNEL);
		if (!fds)
			return -1;
		n = ms_query_reserve_buf_fd_by_pool(n, fds, c.pool_name, c.ddr_id);
		for (i = 0; i < n; i++)
			usr_stop_fd(fds[i]);
		kfree(fds);
	}
	ret = ms_clear_pool_blk(c.pool_name, c.ddr_id);
	if (ret < 0)
		vpd_err("ms_clear_pool_blk %s ddr%u failed (%d)\n", c.pool_name, c.ddr_id, ret);
	return ret;
}

long vpd_ioctl_mem(unsigned int cmd, vpd_arg_t arg)
{
	long ret;
	int state;

	mutex_lock(&vpd_lock);
	switch (cmd) {
	case VPD_SET_MEM_INIT:
		ret = set_mem_init(arg);
		break;
	case VPD_SET_MEM_UNINIT:
		ret = set_mem_uninit();
		break;
	case VPD_GET_POOL_INFO:
		ret = get_pool_info(arg);
		break;
	case VPD_GET_MEM_INIT_STATE:
		state = mem_init != NULL;
		ret = vpd_arg_out(arg, &state, sizeof(state)) ? -EFAULT : 0;
		break;
	case VPD_CLEAR_ALL_BLK:
		ret = clear_all_blk(vpd_arg_value(arg));
		break;
	case VPD_CLEAR_BLK_BY_POOL:
		ret = clear_blk_by_pool(arg);
		break;
	case VPD_GET_HDAL_DDR_INFO:
		/* the tail user space gave with VPD_SET_MEM_INIT (128 bytes, as the vendor) */
		if (!mem_init) {
			pr_info("vpd: HDAL mem not initialized\n");
			ret = -EFAULT;
		} else {
			ret = vpd_arg_out(arg, mem_init->ddr_info, sizeof(mem_init->ddr_info)) ?
			      -EFAULT : 0;
		}
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&vpd_lock);
	return ret;
}

int vpd_proc_pool_show(struct seq_file *m, void *v)
{
	unsigned int t, d;
	int i;

	mutex_lock(&vpd_lock);
	seq_printf(m, "mem init: %s\n", mem_init ? "done" : "no");
	seq_puts(m, "type ddr hybrid name\n");
	for (t = 0; t < VPD_POOL_TYPE_COUNT; t++)
		for (d = 0; d < VPD_MAX_DDR_NUM; d++)
			if (pools[t][d].pool)
				seq_printf(m, "%4u %3u %6d %s\n", t, d, hybrid_id[t], pools[t][d].name);
	for (i = 0; i < n_user_pools; i++)
		seq_printf(m, "user          %s\n", user_pools[i].name);
	mutex_unlock(&vpd_lock);
	return 0;
}

void vpd_mem_exit(void)
{
	if (destroy_pools())
		vpd_err("pools still in use at exit\n");
	vfree(mem_init);
	mem_init = NULL;
}
