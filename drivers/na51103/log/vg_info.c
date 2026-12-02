// SPDX-License-Identifier: GPL-2.0
/*
 * util_*: the fd -> name/bindfd/vch/pch table of the videograph entities
 * (vpd and em fill it), /proc/videograph/bindfd_all and the
 * /proc/videograph/debug/entity_by_* lookups.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/namei.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <comm/log.h>
#include "log_int.h"
#include "vg_info_core.h"

static VOS_LIST_HEAD(vg_info_list);
static DEFINE_SPINLOCK(vg_info_lock);

#define VGI_LOCKED(stmt) ({ \
	unsigned long __flags; \
	typeof(stmt) __r; \
	spin_lock_irqsave(&vg_info_lock, __flags); \
	__r = (stmt); \
	spin_unlock_irqrestore(&vg_info_lock, __flags); \
	__r; \
})

static int vgi_get_int(enum vgi_key key, int v, const char *name, int field_off)
{
	vg_info_item_t *it;
	unsigned long flags;
	int r = -1;

	spin_lock_irqsave(&vg_info_lock, flags);
	it = vgi_find(&vg_info_list, key, v, name);
	if (it)
		r = *(int *)((char *)it + field_off);
	spin_unlock_irqrestore(&vg_info_lock, flags);
	return r;
}

static char *vgi_get_name(enum vgi_key key, int v)
{
	vg_info_item_t *it = VGI_LOCKED(vgi_find(&vg_info_list, key, v, NULL));

	return it ? it->name : NULL;
}

int util_find_vg_info_item_by_fd(int fd)
{
	return VGI_LOCKED(vgi_find(&vg_info_list, VGI_FD, fd, NULL)) ? 0 : -1;
}
EXPORT_SYMBOL(util_find_vg_info_item_by_fd);

#define VGI_GET_BY_FD(fn, field) \
int fn(int fd) \
{ \
	return vgi_get_int(VGI_FD, fd, NULL, offsetof(vg_info_item_t, field)); \
} \
EXPORT_SYMBOL(fn)

#define VGI_GET_BY_NAME(fn, field) \
int fn(char *name) \
{ \
	return vgi_get_int(VGI_NAME, 0, name, offsetof(vg_info_item_t, field)); \
} \
EXPORT_SYMBOL(fn)

VGI_GET_BY_FD(util_get_graph_type_by_fd, graph_type);
VGI_GET_BY_FD(util_get_bindfd_by_fd, bindfd);
VGI_GET_BY_FD(util_get_vch_by_fd, vch);
VGI_GET_BY_FD(util_get_pch_by_fd, pch);
VGI_GET_BY_NAME(util_get_fd_by_name, fd);
VGI_GET_BY_NAME(util_get_graph_type_by_name, graph_type);
VGI_GET_BY_NAME(util_get_bindfd_by_name, bindfd);
VGI_GET_BY_NAME(util_get_vch_by_name, vch);
VGI_GET_BY_NAME(util_get_pch_by_name, pch);

char *util_get_name_by_fd(int fd)
{
	return vgi_get_name(VGI_FD, fd);
}
EXPORT_SYMBOL(util_get_name_by_fd);

char *util_get_name_by_bindfd(int bindfd)
{
	return vgi_get_name(VGI_BINDFD, bindfd);
}
EXPORT_SYMBOL(util_get_name_by_bindfd);

char *util_get_name_by_vch(int vch)
{
	return vgi_get_name(VGI_VCH, vch);
}
EXPORT_SYMBOL(util_get_name_by_vch);

char *util_get_name_by_pch(int pch)
{
	return vgi_get_name(VGI_PCH, pch);
}
EXPORT_SYMBOL(util_get_name_by_pch);

unsigned int util_get_fd_by_bindfd(int bindfd, int type)
{
	return VGI_LOCKED(vgi_fd_by_bindfd(&vg_info_list, bindfd, type));
}
EXPORT_SYMBOL(util_get_fd_by_bindfd);

static int vgi_set_field(int fd, enum vgi_field f, int v, const char *name)
{
	vg_info_item_t *spare = NULL;
	unsigned long flags;
	int r;

	if (f == VGI_SET_NAME ? !name[0] : (unsigned int)v == VG_INFO_UNSET)
		return -1;
	if (!VGI_LOCKED(vgi_find(&vg_info_list, VGI_FD, fd, NULL))) {
		if (!fd) {
			printm("VG", "Fail to add new info_item with fd = 0.\n");
			pr_err("Fail to add new info_item with fd = 0.\n");
			damnit("VG");
			return 0;
		}
		spare = kmalloc(sizeof(*spare), GFP_KERNEL);
		if (!spare) {
			printm("VG", "Fail to allocate vg_info_item.\n");
			pr_err("Fail to allocate vg_info_item.\n");
			damnit("VG");
			return 0;
		}
	}
	spin_lock_irqsave(&vg_info_lock, flags);
	r = vgi_set(&vg_info_list, fd, f, v, name, spare);
	spin_unlock_irqrestore(&vg_info_lock, flags);
	if (r != 0)
		kfree(spare);	/* updated an item that appeared meanwhile */
	return r;
}

int util_set_graph_type_by_fd(int fd, int graph_type)
{
	return vgi_set_field(fd, VGI_SET_GRAPH_TYPE, graph_type, NULL);
}
EXPORT_SYMBOL(util_set_graph_type_by_fd);

int util_set_bindfd_by_fd(int fd, int bindfd)
{
	return vgi_set_field(fd, VGI_SET_BINDFD, bindfd, NULL);
}
EXPORT_SYMBOL(util_set_bindfd_by_fd);

int util_set_name_by_fd(int fd, char *name)
{
	return vgi_set_field(fd, VGI_SET_NAME, 0, name);
}
EXPORT_SYMBOL(util_set_name_by_fd);

int util_set_vch_by_fd(int fd, int vch)
{
	return vgi_set_field(fd, VGI_SET_VCH, vch, NULL);
}
EXPORT_SYMBOL(util_set_vch_by_fd);

int util_set_pch_by_fd(int fd, int pch)
{
	return vgi_set_field(fd, VGI_SET_PCH, pch, NULL);
}
EXPORT_SYMBOL(util_set_pch_by_fd);

int util_del_vg_info_item(vg_info_item_t *item)
{
	unsigned long flags;
	int r;

	spin_lock_irqsave(&vg_info_lock, flags);
	r = vgi_unlink(item);
	spin_unlock_irqrestore(&vg_info_lock, flags);
	if (r) {
		printm("VG", "Invalid vg_info_item(0x%p).\n", item);
		pr_err("Invalid vg_info_item(0x%p).\n", item);
		damnit("VG");
		return -1;
	}
	kfree(item);
	return 0;
}

int util_del_info_by_fd(int fd)
{
	vg_info_item_t *it;
	unsigned long flags;
	int r = -1;

	spin_lock_irqsave(&vg_info_lock, flags);
	it = vgi_find(&vg_info_list, VGI_FD, fd, NULL);
	if (it)
		r = vgi_unlink(it);
	spin_unlock_irqrestore(&vg_info_lock, flags);
	if (it && !r)
		kfree(it);
	return it ? r : -1;
}
EXPORT_SYMBOL(util_del_info_by_fd);

int util_is_file_exist(char *full_pathname)
{
	struct path path;
	int r;

	if (!full_pathname)
		return 0;
	if (kern_path(full_pathname, LOOKUP_FOLLOW, &path))
		return 0;
	r = !d_is_dir(path.dentry);
	path_put(&path);
	return r;
}
EXPORT_SYMBOL(util_is_file_exist);

/* /proc/videograph/bindfd_all */

static const char entity_hdr[] =
	"hdal_path(IN_OUT)    name                fd          vch  \n";

static int bindfd_all_show(struct seq_file *m, void *v)
{
	static const char *const titles[] = {
		"Liveview/Playback:\n", "\nEncode:\n", "\nAudio:\n"
	};
	vg_info_item_t *it;
	unsigned long flags;
	char line[96];
	int type;

	seq_puts(m, "---------------------------------------------------\n"
		    "hdal_path(IN_OUT) Describe:\n\n"
		    "    +----------------------------------- hdal_path\n"
		    "    |                 +----------------- device_id\n"
		    "    |                 |    +------------ in_id\n"
		    "    |                 |    |  +--------- out_id\n"
		    "    |                 |    |  |   +----- in\n"
		    "    |                 |    |  |   | +--- out\n"
		    "    V                 V    V  V   V V\n"
		    "  0x21000901(8_0) = 0x2100 09 01 (8_0)\n\n");
	/* seq_printf may not sleep here: the lock is a spinlock */
	spin_lock_irqsave(&vg_info_lock, flags);
	for (type = TYPE_DISPLAY; type <= TYPE_AUDIO; type++) {
		bool first = true;

		vos_list_for_each_entry(it, &vg_info_list, list) {
			if (it->graph_type != type)
				continue;
			if (first) {
				seq_puts(m, titles[type]);
				seq_puts(m, entity_hdr);
				seq_puts(m, "--------------------------------------------------------\n");
				first = false;
			}
			vgi_format(it, line, sizeof(line));
			seq_puts(m, line);
		}
	}
	spin_unlock_irqrestore(&vg_info_lock, flags);
	return 0;
}

static int bindfd_all_open(struct inode *inode, struct file *file)
{
	return single_open(file, bindfd_all_show, NULL);
}

static const struct proc_ops bindfd_all_ops = {
	.proc_open = bindfd_all_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* /proc/videograph/debug/entity_by_*: write a key, matches go to the kernel log */

static void entity_print(enum vgi_key key, int v, const char *name, size_t nlen)
{
	vg_info_item_t *it;
	unsigned long flags;
	char line[96];
	bool first = true;

	spin_lock_irqsave(&vg_info_lock, flags);
	vos_list_for_each_entry(it, &vg_info_list, list) {
		bool hit;

		switch (key) {
		case VGI_FD:
			hit = it->fd == v;
			break;
		case VGI_BINDFD:
			hit = it->bindfd == v;
			break;
		case VGI_PCH:
			hit = it->pch == v;
			break;
		case VGI_NAME:
			hit = !strncmp(it->name, name, nlen);
			break;
		default:
			hit = false;
		}
		if (!hit)
			continue;
		if (first)
			pr_info("%s", entity_hdr);
		first = false;
		vgi_format(it, line, sizeof(line));
		pr_info("%s", line);
	}
	spin_unlock_irqrestore(&vg_info_lock, flags);
}

static ssize_t entity_write(struct file *file, const char __user *ubuf,
			    size_t count, loff_t *ppos)
{
	enum vgi_key key = (enum vgi_key)(uintptr_t)PDE_DATA(file_inode(file));
	char buf[64];
	unsigned int v;
	size_t n;

	if (key == VGI_NAME) {
		/* the name without its trailing newline */
		if (!count || count - 1 > INFO_MAX_NAME_LEN) {
			pr_err("ERR: count %zd >= max %d\n", count, INFO_MAX_NAME_LEN + 1);
			return -EINVAL;
		}
		n = count - 1;
		if (copy_from_user(buf, ubuf, n))
			return -EFAULT;
		buf[n] = '\0';
		entity_print(key, 0, buf, n);
		return count;
	}
	if (count >= sizeof(buf)) {
		pr_err("count %zd > max %zu\n", count, sizeof(buf));
		return -EINVAL;
	}
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	if (sscanf(buf, "%x", &v) != 1) {
		pr_err("Failed to get hexadecimal number.\n");
		return -EINVAL;
	}
	entity_print(key, v, NULL, 0);
	return count;
}

static int entity_show(struct seq_file *m, void *v)
{
	return 0;
}

static int entity_open(struct inode *inode, struct file *file)
{
	return single_open(file, entity_show, NULL);
}

static const struct proc_ops entity_ops = {
	.proc_open = entity_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = entity_write,
	.proc_release = single_release,
};

static const struct {
	const char *name;
	enum vgi_key key;
} entity_files[] = {
	{ "entity_by_name", VGI_NAME },
	{ "entity_by_hdal_path", VGI_BINDFD },
	{ "entity_by_fd", VGI_FD },
	{ "entity_by_pch", VGI_PCH },
};

int vg_info_init(struct proc_dir_entry *vg_dir, struct proc_dir_entry *debug_dir)
{
	unsigned int i;

	if (!proc_create("bindfd_all", 0444, vg_dir, &bindfd_all_ops))
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(entity_files); i++)
		if (!proc_create_data(entity_files[i].name, 0644, debug_dir, &entity_ops,
				      (void *)(uintptr_t)entity_files[i].key))
			return -ENOMEM;
	return 0;
}

void vg_info_exit(void)
{
	vg_info_item_t *it, *n;

	/* the proc files go with their directories */
	vos_list_for_each_entry_safe(it, n, &vg_info_list, list) {
		vos_list_del(&it->list);
		kfree(it);
	}
}
