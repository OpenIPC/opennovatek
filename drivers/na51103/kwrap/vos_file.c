// SPDX-License-Identifier: GPL-2.0
/*
 * VOS file access for kernel code. A VOS_FILE is the struct file pointer;
 * buffers are kernel memory (kernel_read/kernel_write).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/namei.h>
#include <linux/stat.h>
#include <kwrap/file.h>
#include "kwrap_internal.h"

static struct file *vfile(VOS_FILE f)
{
	BUILD_BUG_ON(sizeof(VOS_FILE) != sizeof(struct file *));
	return (struct file *)(uintptr_t)f;
}

VOS_FILE vos_file_open(const char *pathname, int flags, vos_mode_t mode)
{
	struct file *f = filp_open(pathname, flags, mode);

	if (IS_ERR(f)) {
		vos_err(rtos_file_debug_level, "open [%s] failed, ret %ld\n", pathname, PTR_ERR(f));
		return VOS_FILE_INVALID;
	}
	return (VOS_FILE)(uintptr_t)f;
}
EXPORT_SYMBOL(vos_file_open);

int vos_file_read(VOS_FILE vos_file, void *p_buf, vos_size_t count)
{
	struct file *f = vfile(vos_file);

	return kernel_read(f, p_buf, count, &f->f_pos);
}
EXPORT_SYMBOL(vos_file_read);

int vos_file_write(VOS_FILE vos_file, const void *p_buf, vos_size_t count)
{
	struct file *f = vfile(vos_file);

	return kernel_write(f, p_buf, count, &f->f_pos);
}
EXPORT_SYMBOL(vos_file_write);

vos_off_t vos_file_lseek(VOS_FILE vos_file, vos_off_t offset, int whence)
{
	return vfs_llseek(vfile(vos_file), (loff_t)offset, whence);
}
EXPORT_SYMBOL(vos_file_lseek);

int vos_file_fsync(VOS_FILE vos_file)
{
	return vfs_fsync(vfile(vos_file), 0);
}
EXPORT_SYMBOL(vos_file_fsync);

int vos_file_close(VOS_FILE vos_file)
{
	struct file *f = vfile(vos_file);

	if (vos_file == VOS_FILE_INVALID || !f)
		return -1;
	/* data is synced before close, as the vendor does */
	if (vfs_fsync(f, 0) && rtos_file_debug_level >= 2)
		pr_warn("vos_file_close: fsync failed on %pD\n", f);
	return filp_close(f, NULL) ? -1 : 0;
}
EXPORT_SYMBOL(vos_file_close);

static int fill_stat(const struct path *path, struct vos_stat *p_stat)
{
	struct kstat ks;

	if (vfs_getattr(path, &ks, STATX_BASIC_STATS, AT_STATX_SYNC_AS_STAT))
		return -1;
	p_stat->st_mode = ks.mode;
	p_stat->st_size = ks.size;
	return 0;
}

int vos_file_fstat(VOS_FILE vos_file, struct vos_stat *p_stat)
{
	if (!p_stat || vos_file == VOS_FILE_INVALID)
		return -1;
	return fill_stat(&vfile(vos_file)->f_path, p_stat);
}
EXPORT_SYMBOL(vos_file_fstat);

int vos_file_stat(const char *pathname, struct vos_stat *p_stat)
{
	struct path path;
	int ret;

	if (!p_stat || kern_path(pathname, LOOKUP_FOLLOW, &path))
		return -1;
	ret = fill_stat(&path, p_stat);
	path_put(&path);
	return ret;
}
EXPORT_SYMBOL(vos_file_stat);
