// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/nvt_vos: flag, sem and task tables, a help text and a command file.
 *
 *	cat /proc/nvt_vos/flag		in-use event flags and their waiters
 *	cat /proc/nvt_vos/sem		in-use semaphores
 *	cat /proc/nvt_vos/task		VOS task table
 *	echo tskcell > /proc/nvt_vos/cmd	task table to the kernel log
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <kwrap/flag.h>
#include <kwrap/semaphore.h>
#include <kwrap/task.h>
#include "kwrap_internal.h"

static struct proc_dir_entry *proc_root;

/* the VOS dump functions print through a plain printf-like callback */
static DEFINE_MUTEX(proc_dump_lock);
static struct seq_file *proc_dump_sf;

static __printf(1, 2) int proc_dump_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	seq_vprintf(proc_dump_sf, fmt, ap);
	va_end(ap);
	return 0;
}

static int show_with(struct seq_file *sf, void (*fn)(vos_dump_fn))
{
	mutex_lock(&proc_dump_lock);
	proc_dump_sf = sf;
	fn(proc_dump_printf);
	proc_dump_sf = NULL;
	mutex_unlock(&proc_dump_lock);
	return 0;
}

static void dump_flags(vos_dump_fn d)
{
	vos_flag_dump(d);
}

static void dump_sems(vos_dump_fn d)
{
	vos_sem_dump(d, 1);
}

static int flag_show(struct seq_file *sf, void *v)
{
	return show_with(sf, dump_flags);
}

static int sem_show(struct seq_file *sf, void *v)
{
	return show_with(sf, dump_sems);
}

static int task_show(struct seq_file *sf, void *v)
{
	return show_with(sf, vos_task_dump_table);
}

static int help_show(struct seq_file *sf, void *v)
{
	seq_puts(sf, "Usage1: cat /proc/" KWRAP_NAME "/{flag,sem,task}\n");
	seq_puts(sf, "Usage2: echo CMD > /proc/" KWRAP_NAME "/cmd\n");
	seq_puts(sf, "CMD could be:\n");
	seq_puts(sf, "  tskcell   dump the VOS task table to the kernel log\n");
	seq_puts(sf, "  test_vos  self test (not included in this build)\n");
	return 0;
}

static int cmd_show(struct seq_file *sf, void *v)
{
	return 0;
}

static ssize_t cmd_write(struct file *file, const char __user *ubuf, size_t len, loff_t *ppos)
{
	char buf[64];

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	strim(buf);

	if (!strcmp(buf, "tskcell"))
		vos_task_dump(printk);
	else if (!strcmp(buf, "test_vos"))
		pr_info("nvt_vos: the self test is not part of open_kwrap\n");
	else
		return -EINVAL;
	return len;
}

#define VOS_PROC_FOPS(name, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, name##_show, NULL); \
} \
static const struct proc_ops name##_fops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = write_fn, \
}

VOS_PROC_FOPS(flag, NULL);
VOS_PROC_FOPS(sem, NULL);
VOS_PROC_FOPS(task, NULL);
VOS_PROC_FOPS(help, NULL);
VOS_PROC_FOPS(cmd, cmd_write);

int vos_proc_init(void)
{
	proc_root = proc_mkdir(KWRAP_NAME, NULL);
	if (!proc_root)
		return -ENOMEM;
	if (!proc_create("cmd", 0644, proc_root, &cmd_fops) ||
	    !proc_create("help", 0444, proc_root, &help_fops) ||
	    !proc_create("flag", 0444, proc_root, &flag_fops) ||
	    !proc_create("sem", 0444, proc_root, &sem_fops) ||
	    !proc_create("task", 0444, proc_root, &task_fops)) {
		proc_remove(proc_root);
		proc_root = NULL;
		return -ENOMEM;
	}
	return 0;
}

void vos_proc_exit(void)
{
	proc_remove(proc_root);
	proc_root = NULL;
}
