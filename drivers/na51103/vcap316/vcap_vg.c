// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: the em (videograph) entity "vcap0" (TYPE_CAPTURE,
 * 1 chip, 16 engines = vi * 4 + ch, 4 minors = paths): putjob, stop, the
 * completion callbacks with their output properties, notifications, and
 * /proc/videograph/vcap0. docs/vcap316-sw.md section 3.
 *
 * em calls putjob with its ops lock held and interrupts off; every job of
 * the chain becomes an item queued on its (channel, path) FIFO. Items are
 * completed in the order they were put per (engine, minor) by the
 * callback tasklet, which calls into em without the host lock held.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <plat/nvt_jiffies.h>
#include <comm/log.h>
#include "vcap_int.h"

int vcap_vg_buf_clean = 1;	/* /proc/videograph/vcap0/buf_clean */
int vcap_vg_timestamp = 1;	/* 0 system time, 1 capture timer */
int vcap_vg_repeat_dummy;	/* frame-rate up-conversion with dummy jobs */
int vcap_vg_group_mode;		/* 1: Wait_Old_Version_Done */
int vcap_vg_group_thres;	/* accepted, kept (its effect is not known) */
static int vg_dbglevel;
static atomic_t vg_alloc = ATOMIC_INIT(0);

#define vg_log(l, fmt, ...) do { \
	if (vg_dbglevel >= (l)) \
		printm("VC", fmt, ##__VA_ARGS__); \
} while (0)

static struct vcap_host *entity_host(void *entity)
{
	return container_of((struct video_entity_t *)entity, struct vcap_host, entity);
}

/*
 * fd -> (channel, path). With vi_dup, paths 4..7 of a channel are paths
 * 0..3 of the same channel on the VI's twin, which sees the same input.
 */
static bool fd_valid(struct vcap_host *h, u32 fd, int *ch, int *p)
{
	u32 minors = vcap_vi_dup ? 2 * VCAP_PATH_MAX : VCAP_PATH_MAX;
	int twin;

	if (EM_FD_TYPE(fd) != TYPE_CAPTURE || EM_FD_CHIP(fd) != 0 ||
	    EM_FD_ENGINE(fd) >= VCAP_CH_MAX || EM_FD_MINOR(fd) >= minors)
		return false;
	*ch = EM_FD_ENGINE(fd);
	*p = EM_FD_MINOR(fd);
	if (*p >= VCAP_PATH_MAX) {
		twin = vcap_kdrv_vi_twin(*ch / 4);
		if (twin < 0)
			return false;
		*ch = twin * 4 + *ch % 4;
		*p -= VCAP_PATH_MAX;
	}
	return true;
}

/* under the host lock */
void vcap_vg_item_done(struct vcap_host *h, struct vcap_item *it, int state, u32 cap_time)
{
	struct vcap_dev *d = h->dev;

	it->state = state;
	it->cap_time = cap_time;
	it->sys_time = get_nvt_jiffies();
	if (d) {
		it->fps = d->ch[it->ch].in.fps;
		it->prog = d->ch[it->ch].in.prog;
	}
	vg_log(2, "job#%u trigger %s ch#%d-p%d\n", it->job->id,
	       state == ITEM_FINISH ? "finish" : "fail", it->ch, it->path);
	tasklet_schedule(&h->cb_tasklet);
}

/*
 * Group jobs (group_id != 0) with group_info mode 1: a job chain waits
 * (KEEP) while a chain of the same group with an older version has not
 * been called back yet, and goes to the device when the last such does.
 * Host lock held.
 */
static bool group_older_pending(struct vcap_host *h, struct vcap_item *root)
{
	struct vcap_item *r;

	list_for_each_entry(r, &h->group_list, group_node) {
		if (r == root)
			break;
		if (r->job->group_id == root->job->group_id && r->job->ver < root->job->ver)
			return true;
	}
	return false;
}

void vcap_vg_group_release(struct vcap_host *h)
{
	struct vcap_item *r, *it;
	unsigned long flags;
	bool any = false;

	spin_lock_irqsave(&h->lock, flags);
	list_for_each_entry(r, &h->group_list, group_node) {
		if (!r->held || (vcap_vg_group_mode == 1 && group_older_pending(h, r)))
			continue;
		for (it = r; it; it = it->chain) {
			if (!it->held)
				continue;
			it->held = false;
			if (vcap_dev_putjob(h, it->ch, it->path, it))
				vcap_vg_item_done(h, it, ITEM_FAIL, 0);
			else
				any = true;
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	if (any)
		tasklet_hi_schedule(&h->tasklet);
}

static int vcap_vg_putjob(void *data)
{
	struct video_entity_job_t *root = data, *j;
	struct vcap_host *h;
	struct vcap_item *ri = NULL, *it, *prev = NULL;
	unsigned long flags;
	int accepted = 0, n = 0, created = 0, ch, p, err;
	bool hold = false;

	if (!root || !root->entity)
		return -1;
	h = entity_host(root->entity);
	if (root->entity != &h->entity) {
		vcap_err("put job fail(invalid entity)\n");
		return -1;
	}
	for (j = root; j; j = j->next_job)
		n++;
	for (j = root; j; j = j->next_job) {
		it = kmem_cache_zalloc(vcap_item_cache, GFP_ATOMIC);
		if (!it) {
			/* the rest of the chain is never completed: em times it out */
			vcap_err("put job#%u: no memory\n", j->id);
			if (ri) {
				spin_lock_irqsave(&h->lock, flags);
				ri->pending -= n - created;
				spin_unlock_irqrestore(&h->lock, flags);
			}
			return -1;
		}
		atomic_inc(&vg_alloc);
		created++;
		INIT_LIST_HEAD(&it->node);
		it->job = j;
		INIT_LIST_HEAD(&it->group_node);
		if (prev)
			prev->chain = it;
		prev = it;
		it->root = ri ? ri : it;
		if (!ri) {
			ri = it;
			ri->pending = n;
		}
		if (!fd_valid(h, j->fd, &ch, &p)) {
			vcap_err("put job fail(invalid param) fd %#x\n", j->fd);
			printm("VC", "put job#%u fail: fd %#x\n", j->id, j->fd);
			ch = p = 0;
			it->ch = it->path = 0;
			it->state = ITEM_FAIL;
		} else {
			it->ch = ch;
			it->path = p;
			vcap_job_parse(j->in_prop.p, j->in_prop.max_p_num, &it->prm);
			err = vcap_job_check(&it->prm, j->out_buf.buf[0].addr_pa,
					     j->out_buf.buf[0].size);
			if (err) {
				vcap_err("job#%u ch#%d-p%d: %s (pa %#lx fmt %#x dst %ux%u bg %ux%u)\n",
					 j->id, ch, p, vcap_job_err_str(err),
					 (unsigned long)j->out_buf.buf[0].addr_pa, it->prm.fmt, it->prm.dst_w,
					 it->prm.dst_h, it->prm.bg_w, it->prm.bg_h);
				printm("VC", "job#%u: %s\n", j->id, vcap_job_err_str(err));
				it->state = ITEM_FAIL;
			} else {
				video_preprocess(j, NULL);
			}
		}
		spin_lock_irqsave(&h->lock, flags);
		list_add_tail(&it->node, &h->minor_list[ch][p]);
		if (it == ri && vcap_vg_group_mode == 1 && root->group_id) {
			list_add_tail(&ri->group_node, &h->group_list);
			hold = group_older_pending(h, ri);
			if (hold)
				vg_log(1, "pending new version group job#%u (group %d ver %u) to wait old version job finish\n",
				       j->id, root->group_id, j->ver);
		}
		if (it->state != ITEM_FAIL && hold) {
			h->last_fd[ch][p] = j->fd;
			it->held = true;
			it->state = ITEM_STANDBY;
			accepted++;
		} else if (it->state != ITEM_FAIL) {
			h->last_fd[ch][p] = j->fd;
			if (vcap_dev_putjob(h, ch, p, it)) {
				vcap_err("job#%u ch#%d-p%d: not accepted (no device or queue full)\n",
					 j->id, ch, p);
				it->state = ITEM_FAIL;
			} else {
				accepted++;
				vg_log(2, "put job#%u to engine %d minor %d\n", j->id, ch, p);
			}
		}
		spin_unlock_irqrestore(&h->lock, flags);
	}
	if (accepted)
		tasklet_hi_schedule(&h->tasklet);
	if (accepted < n)
		tasklet_schedule(&h->cb_tasklet);
	return accepted ? 0 : -1;
}

static int vcap_vg_stop(unsigned int fd)
{
	struct vcap_host *h = vcap_hosts[0];
	struct vcap_item *it;
	unsigned long flags;
	int ch, p, r;

	if (!h)
		return -1;
	if (EM_FD_TYPE(fd) != TYPE_CAPTURE) {
		vcap_err("invalid entity type (fd %#x)\n", fd);
		return -1;
	}
	if (!fd_valid(h, fd, &ch, &p)) {
		vcap_err("invalid entity chip#%u engine#%u minor#%u (%#x)\n", EM_FD_CHIP(fd),
			 EM_FD_ENGINE(fd), EM_FD_MINOR(fd), fd);
		return -1;
	}
	spin_lock_irqsave(&h->lock, flags);
	r = vcap_dev_stop(h, ch, p);
	list_for_each_entry(it, &h->minor_list[ch][p], node)
		if (it->held) {
			it->held = false;
			vcap_vg_item_done(h, it, ITEM_FAIL, 0);
		}
	h->last_fd[ch][p] = 0;
	spin_unlock_irqrestore(&h->lock, flags);
	tasklet_schedule(&h->cb_tasklet);
	return r;
}

static void add_prop(struct video_entity_job_t *j, int *i, int id, u32 v)
{
	if (*i >= (int)j->out_prop.max_p_num)
		return;
	j->out_prop.p[*i].pch = 0;
	j->out_prop.p[*i].id = id;
	j->out_prop.p[*i].value = v;
	(*i)++;
}

static void item_complete(struct vcap_item *it)
{
	struct video_entity_job_t *j = it->job;
	int fail = it->state != ITEM_FINISH, i = 0;

	if (j->out_prop.p && j->out_prop.max_p_num) {
		add_prop(j, &i, 0x008, it->fps);		/* src_frame_rate */
		add_prop(j, &i, 0x400, it->prog ? 0 : 1);	/* frame_interlace */
		add_prop(j, &i, 0x402, 0);			/* flip_status */
		add_prop(j, &i, 0x407, it->dummy ? EM_PROPERTY_NULL_VALUE : it->repeat);	/* repeat_status */
		add_prop(j, &i, 0x406, fail && vcap_vg_buf_clean);	/* buf_clean */
		add_prop(j, &i, 0x512, 0);			/* yuv_range */
		if (i < (int)j->out_prop.max_p_num) {
			j->out_prop.p[i].pch = 0;
			j->out_prop.p[i].id = 0;
			j->out_prop.p[i].value = EM_PROPERTY_NULL_VALUE;
		}
	}
	video_postprocess(j, NULL);
	j->status = fail ? JOB_STATUS_FAIL : JOB_STATUS_FINISH;
	j->root_time = vcap_vg_timestamp && it->cap_time ? it->cap_time : it->sys_time;
	vg_log(2, "job#%u callback %s\n", j->id, fail ? "fail" : "finish");
}

static void item_free(struct vcap_item *it)
{
	kmem_cache_free(vcap_item_cache, it);
	atomic_dec(&vg_alloc);
}

static void vcap_vg_cb_tasklet(unsigned long data)
{
	struct vcap_host *h = (struct vcap_host *)data;
	struct vcap_item *it, *n;
	unsigned long flags;
	bool release = false;
	LIST_HEAD(done);
	int ch, p;

	spin_lock_irqsave(&h->lock, flags);
	for (ch = 0; ch < VCAP_CH_MAX; ch++)
		for (p = 0; p < VCAP_PATH_MAX; p++)
			list_for_each_entry_safe(it, n, &h->minor_list[ch][p], node) {
				if (it->state != ITEM_FINISH && it->state != ITEM_FAIL)
					break;
				list_move_tail(&it->node, &done);
			}
	spin_unlock_irqrestore(&h->lock, flags);

	list_for_each_entry_safe(it, n, &done, node) {
		struct vcap_item *root = it->root;

		list_del(&it->node);
		item_complete(it);
		if (it != root)
			item_free(it);
		else
			root->processed = true;
		if (--root->pending == 0) {
			struct video_entity_job_t *rj = root->job;

			if (!list_empty(&root->group_node)) {
				spin_lock_irqsave(&h->lock, flags);
				list_del_init(&root->group_node);
				spin_unlock_irqrestore(&h->lock, flags);
				release = true;
			}
			item_free(root);
			if (rj->callback)
				rj->callback(rj);
		}
	}
	if (release)
		vcap_vg_group_release(h);
}

void vcap_vg_notify(struct vcap_host *h, int ch, int path, int type)
{
	u32 fd = 0;
	int p;

	if (!h->registered || ch < 0 || ch >= VCAP_CH_MAX)
		return;
	if (path >= 0 && path < VCAP_PATH_MAX)
		fd = h->last_fd[ch][path];
	for (p = 0; !fd && path < 0 && p < VCAP_PATH_MAX; p++)
		fd = h->last_fd[ch][p];
	if (fd)
		video_entity_notify(&h->entity, fd, type, 1);
}

/* ---- log.ko hooks ---- */

static int vcap_panic_handler(int unused)
{
	struct vcap_host *h = vcap_hosts[0];
	unsigned long flags;
	int ch, p;

	printk("<<< PANIC!! Processing Start >>>\n");
	if (h) {
		spin_lock_irqsave(&h->lock, flags);
		if (h->dev)
			for (ch = 0; ch < VCAP_CH_MAX; ch++)
				for (p = 0; p < VCAP_PATH_MAX; p++)
					if (h->dev->ch[ch].path[p].state == PATH_START)
						vcap_dev_stop(h, ch, p);
		spin_unlock_irqrestore(&h->lock, flags);
	}
	printk("<<< PANIC!! Processing End >>>\n");
	return 0;
}

static const char *const state_name[] = { "None", "STANDBY", "ONGOING", "FINISH", "FAIL", "KEEP" };

static int vcap_printout_handler(int unused)
{
	struct vcap_host *h = vcap_hosts[0];
	struct vcap_item *it;
	unsigned long flags;
	int ch, p;

	printm("VC", "<<< PrintOut Start >>>\n");
	if (h) {
		spin_lock_irqsave(&h->lock, flags);
		for (ch = 0; ch < VCAP_CH_MAX; ch++)
			for (p = 0; p < VCAP_PATH_MAX; p++)
				list_for_each_entry(it, &h->minor_list[ch][p], node)
					printm("VC", "ch#%d-p%d pending job#%u chip:0 engine:%d minor:%d type:%c status:%s call:%d root:%u\n",
					       ch, p, it->job->id, ch, p, it->job->next_job ? 'M' : 'S',
					       state_name[it->state % 6], it == it->root, it->root->job->id);
		spin_unlock_irqrestore(&h->lock, flags);
	}
	printm("VC", "<<< PrintOut End >>>\n");
	return 0;
}

/* ---- registration ---- */

int vcap_vg_init(struct vcap_host *h)
{
	int ch, p;

	for (ch = 0; ch < VCAP_CH_MAX; ch++)
		for (p = 0; p < VCAP_PATH_MAX; p++)
			INIT_LIST_HEAD(&h->minor_list[ch][p]);
	tasklet_init(&h->cb_tasklet, vcap_vg_cb_tasklet, (unsigned long)h);
	INIT_LIST_HEAD(&h->group_list);
	memset(&h->entity, 0, sizeof(h->entity));
	h->ops.putjob = vcap_vg_putjob;
	h->ops.stop = vcap_vg_stop;
	h->entity.type = TYPE_CAPTURE;
	snprintf(h->entity.name, sizeof(h->entity.name), "%s", h->name);
	h->entity.chips = 1;
	h->entity.engines = VCAP_CH_MAX;
	/* the vendor registers 9 engines x 8 minors with vi_dup; engine = vi * 4 + ch needs 16 */
	h->entity.minors = vcap_vi_dup ? 2 * VCAP_PATH_MAX : VCAP_PATH_MAX;
	h->entity.ops = &h->ops;
	if (video_entity_register(&h->entity)) {
		vcap_err("%s: video_entity_register failed\n", h->name);
		return -EBUSY;
	}
	h->registered = true;
	register_panic_notifier(vcap_panic_handler);
	register_printout_notifier(vcap_printout_handler);
	vcap_vg_proc_init(h);
	return 0;
}

void vcap_vg_close(struct vcap_host *h)
{
	vcap_vg_proc_remove(h);
	unregister_panic_notifier(vcap_panic_handler);
	unregister_printout_notifier(vcap_printout_handler);
	/* jobs the device stop failed go back to em while the entity is known */
	vcap_vg_group_mode = 0;
	vcap_vg_group_release(h);	/* no device: held jobs fail */
	tasklet_kill(&h->cb_tasklet);
	vcap_vg_cb_tasklet((unsigned long)h);
	if (h->registered)
		video_entity_deregister(&h->entity);
	h->registered = false;
}

/* ---- /proc/videograph/vcap0 ---- */

static int int_show(struct seq_file *m, void *v)
{
	int *val = m->private;

	if (val == &vg_dbglevel)
		seq_printf(m, "Log level = %d (0:emerge 1:error 2:debug)\n", *val);
	else if (val == &vcap_vg_timestamp)
		seq_printf(m, "Timestamp mode = %d (0:system timer 1:capture timer)\n", *val);
	else
		seq_printf(m, "%d\n", *val);
	return 0;
}

static int int_open(struct inode *inode, struct file *file)
{
	return single_open(file, int_show, PDE_DATA(inode));
}

static ssize_t int_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos)
{
	int *val = ((struct seq_file *)file->private_data)->private;
	char s[16];
	int v;

	if (count >= sizeof(s))
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	if (kstrtoint(strim(s), 0, &v) == 0)
		*val = val == &vg_dbglevel ? v : !!v;
	return count;
}

static const struct proc_ops int_ops = {
	.proc_open = int_open,
	.proc_read = seq_read,
	.proc_write = int_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int info_show(struct seq_file *m, void *v)
{
	seq_printf(m, "VG_Malloc_Count: %d\n", atomic_read(&vg_alloc));
	return 0;
}

static int job_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = m->private;
	struct vcap_item *it;
	unsigned long flags;
	int ch, p;

	seq_puts(m, "Chip Engine Minor JobID(S/M) Status\n");
	spin_lock_irqsave(&h->lock, flags);
	for (ch = 0; ch < VCAP_CH_MAX; ch++)
		for (p = 0; p < VCAP_PATH_MAX; p++)
			list_for_each_entry(it, &h->minor_list[ch][p], node)
				seq_printf(m, "%4d %6d %5d %8u(%c) %s\n", 0, ch, p, it->job->id,
					   it->job->next_job || it->root != it ? 'M' : 'S',
					   state_name[it->state % 6]);
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int info_open(struct inode *inode, struct file *file)
{
	return single_open(file, info_show, PDE_DATA(inode));
}

static int job_open(struct inode *inode, struct file *file)
{
	return single_open(file, job_show, PDE_DATA(inode));
}

static const struct proc_ops info_ops = {
	.proc_open = info_open, .proc_read = seq_read,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static const struct proc_ops job_ops = {
	.proc_open = job_open, .proc_read = seq_read,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static int group_info_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = m->private;
	struct vcap_item *r;
	unsigned long flags;

	seq_printf(m, "Run mode: %s  version threshold: %d\n",
		   vcap_vg_group_mode ? "Wait_Old_Version_Done" : "Normal", vcap_vg_group_thres);
	seq_puts(m, "Group  JobID  Ver       State\n");
	spin_lock_irqsave(&h->lock, flags);
	list_for_each_entry(r, &h->group_list, group_node)
		seq_printf(m, "%-6d %-6u %-9u %s\n", r->job->group_id, r->job->id, r->job->ver,
			   r->held ? "KEEP" : state_name[r->state % 6]);
	spin_unlock_irqrestore(&h->lock, flags);
	seq_puts(m, "\necho [mode 0:Normal 1:Wait_Old_Version_Done] [thres] > group_info\n");
	return 0;
}

static int group_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, group_info_show, PDE_DATA(inode));
}

static ssize_t group_info_write(struct file *file, const char __user *buf, size_t count,
				loff_t *ppos)
{
	struct vcap_host *h = ((struct seq_file *)file->private_data)->private;
	int mode, thres = vcap_vg_group_thres, n;
	char s[32];

	if (count >= sizeof(s))
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	n = sscanf(s, "%d %d", &mode, &thres);
	if (n >= 1 && mode >= 0 && mode < 2) {
		bool rerun = (vcap_vg_group_mode == 1 && mode != 1) || thres != vcap_vg_group_thres;

		vcap_vg_group_mode = mode;
		vcap_vg_group_thres = thres;
		if (rerun)
			vcap_vg_group_release(h);
	}
	return count;
}

static const struct proc_ops group_info_ops = {
	.proc_open = group_info_open, .proc_read = seq_read, .proc_write = group_info_write,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

int vcap_vg_proc_init(struct vcap_host *h)
{
	char path[32];

	snprintf(path, sizeof(path), "videograph/%s", h->name);
	h->vg_dir = proc_mkdir(path, NULL);
	if (!h->vg_dir) {
		vcap_wrn("no /proc/videograph (load open_log first)\n");
		return -ENOENT;
	}
	proc_create_data("info", 0444, h->vg_dir, &info_ops, h);
	proc_create_data("job", 0444, h->vg_dir, &job_ops, h);
	proc_create_data("dbglevel", 0644, h->vg_dir, &int_ops, &vg_dbglevel);
	proc_create_data("buf_clean", 0644, h->vg_dir, &int_ops, &vcap_vg_buf_clean);
	proc_create_data("timestamp", 0644, h->vg_dir, &int_ops, &vcap_vg_timestamp);
	proc_create_data("repeat_dummy", 0644, h->vg_dir, &int_ops, &vcap_vg_repeat_dummy);
	proc_create_data("group_info", 0644, h->vg_dir, &group_info_ops, h);
	return 0;
}

void vcap_vg_proc_remove(struct vcap_host *h)
{
	proc_remove(h->vg_dir);
	h->vg_dir = NULL;
}
