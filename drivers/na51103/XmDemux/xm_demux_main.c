// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmDemux: /dev/xm_demux and XmDemuxApi_*(), replacing the vendor's
 * XmDemux.ko. See README.md for the ioctls.
 */
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include <xm/xm_common.h>
#include <xm/xm_compat.h>
#include <xm/xm_demux.h>

#include "xm_demux_core.h"
#include "xm_demux_hw.h"

/* protects xm_demux_reqs and serialises pin programming */
static DEFINE_MUTEX(xm_demux_lock);
static LIST_HEAD(xm_demux_reqs);

static const struct xm_demux_hw *xm_hw = &xm_demux_hw_na51103;

static void xm_demux_copy_req(struct xm_demux_request *dst,
			      const struct xm_demux_request *src)
{
	*dst = *src;
	dst->func_name[sizeof(dst->func_name) - 1] = '\0';
	dst->owner[sizeof(dst->owner) - 1] = '\0';
}

static void xm_demux_print_node(const char *who, const struct xm_demux_node *n)
{
	pr_info("@%s->DemuxRequest_print, FuncName:%s, process:%s, tgid:%d, pid:%d, aOwnerName:%s, DemuxCtrlMask: 0x%X.\n",
		who, n->req.func_name, n->comm, n->tgid, n->pid, n->req.owner,
		n->req.ctrl_mask);
}

int XmDemuxApi_request(const struct xm_demux_request *ureq, int fixed)
{
	struct xm_demux_node *node, *other;
	struct xm_demux_request req;
	int ret;

	if (!ureq)
		return -EINVAL;
	xm_demux_copy_req(&req, ureq);

	mutex_lock(&xm_demux_lock);
	ret = xm_demux_apply(xm_hw, req.func_name, req.ctrl_mask);
	if (ret) {
		pr_err("xm_demux: cannot demux %s: %d\n", req.func_name, ret);
		goto out;
	}

	if (xm_demux_find(&xm_demux_reqs, req.func_name, req.owner))
		goto out;

	other = xm_demux_find_name(&xm_demux_reqs, req.func_name);
	if (other)
		pr_warn("xm_demux: %s requested by %s, already owned by %s\n",
			req.func_name, req.owner, other->req.owner);

	node = kzalloc(sizeof(*node), GFP_KERNEL);
	if (!node) {
		ret = -ENOMEM;
		goto out;
	}
	node->req = req;
	node->fixed = fixed;
	node->tgid = task_tgid_nr(current);
	node->pid = task_pid_nr(current);
	get_task_comm(node->comm, current);
	list_add_tail(&node->list, &xm_demux_reqs);
out:
	mutex_unlock(&xm_demux_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(XmDemuxApi_request);

int XmDemuxApi_cancelRequest(const struct xm_demux_request *ureq)
{
	struct xm_demux_request req;
	struct xm_demux_node *node;

	if (!ureq)
		return -EINVAL;
	xm_demux_copy_req(&req, ureq);

	mutex_lock(&xm_demux_lock);
	node = xm_demux_find(&xm_demux_reqs, req.func_name, req.owner);
	if (node) {
		list_del(&node->list);
		kfree(node);
	}
	mutex_unlock(&xm_demux_lock);

	if (!node) {
		pr_debug("xm_demux: cancel: no request %s for %s\n",
			 req.func_name, req.owner);
		return -ENOENT;
	}
	return 0;
}
EXPORT_SYMBOL_GPL(XmDemuxApi_cancelRequest);

/* drop all (only_user: user-space, i.e. non-fixed) records */
static void xm_demux_drop(bool only_user)
{
	struct xm_demux_node *node, *tmp;

	mutex_lock(&xm_demux_lock);
	list_for_each_entry_safe(node, tmp, &xm_demux_reqs, list) {
		if (only_user && node->fixed)
			continue;
		list_del(&node->list);
		kfree(node);
	}
	mutex_unlock(&xm_demux_lock);
}

static void xm_demux_print(void)
{
	struct xm_demux_node *node;

	mutex_lock(&xm_demux_lock);
	list_for_each_entry(node, &xm_demux_reqs, list)
		xm_demux_print_node("DemuxRequestMgr_print()", node);
	mutex_unlock(&xm_demux_lock);
}

/*
 * XM_DEMUX_GET_INFO's entries for mgr (a kernel copy; mgr->infos is not
 * touched). Returns a kcalloc'ed array of *count entries or an ERR_PTR.
 */
static struct xm_demux_info *xm_demux_collect(struct xm_demux_info_mgr *mgr,
					      int *count)
{
	char (*names)[XM_DEMUX_NAME_LEN] = NULL;
	struct xm_demux_info *infos;
	struct xm_demux_node *node;
	int n, i;

	mgr->pattern[sizeof(mgr->pattern) - 1] = '\0';
	if (mgr->entries <= 0)
		return ERR_PTR(-EINVAL);

	if (xm_demux_is_pattern(mgr->pattern)) {
		n = min(mgr->entries, XM_DEMUX_MAX_NAMES);
		names = kcalloc(n, sizeof(*names), GFP_KERNEL);
		if (!names)
			return ERR_PTR(-ENOMEM);
		n = xm_demux_enumerate(mgr->pattern, names, n);
		if (!n) {
			infos = ERR_PTR(-ENOENT);
			goto out_names;
		}
	} else {
		n = 1;
	}

	infos = kcalloc(n, sizeof(*infos), GFP_KERNEL);
	if (!infos) {
		infos = ERR_PTR(-ENOMEM);
		goto out_names;
	}

	mutex_lock(&xm_demux_lock);
	for (i = 0; i < n; i++) {
		struct xm_demux_info *info = &infos[i];

		strscpy(info->func_name, names ? names[i] : mgr->pattern,
			sizeof(info->func_name));
		xm_demux_query(xm_hw, info->func_name, &info->info);
		node = xm_demux_find_name(&xm_demux_reqs, info->func_name);
		if (node)
			strscpy(info->owner, node->req.owner,
				sizeof(info->owner));
	}
	mutex_unlock(&xm_demux_lock);
	*count = n;

out_names:
	kfree(names);
	return infos;
}

static long xm_demux_get_info(struct xm_demux_info_mgr __user *umgr)
{
	struct xm_demux_info_mgr mgr;
	struct xm_demux_info *infos;
	int count;
	long ret = 0;

	if (copy_from_user(&mgr, umgr, sizeof(mgr)))
		return -EFAULT;
	if (!mgr.infos)
		return -EINVAL;
	infos = xm_demux_collect(&mgr, &count);
	if (IS_ERR(infos))
		return PTR_ERR(infos);

	mgr.entries = count;
	if (copy_to_user(umgr, &mgr, sizeof(mgr)) ||
	    copy_to_user((void __user *)mgr.infos, infos,
			 count * sizeof(*infos)))
		ret = -EFAULT;
	kfree(infos);
	return ret;
}

static long xm_demux_ioctl(struct file *file, unsigned int cmd,
			   unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_demux_request req;

	switch (cmd) {
	case XM_DEMUX_REQUEST:
		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		return XmDemuxApi_request(&req, 0);

	case XM_DEMUX_CANCEL_REQUEST:
		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		return XmDemuxApi_cancelRequest(&req);

	case XM_DEMUX_REGISTER_FIXED: {
		struct xm_demux_fixed fixed;

		/* a no-op in the vendor module too */
		if (copy_from_user(&fixed, uarg, sizeof(fixed)))
			return -EFAULT;
		return 0;
	}

	case XM_DEMUX_PRINT:
		xm_demux_print();
		return 0;

	case XM_DEMUX_GET_INFO:
		return xm_demux_get_info(uarg);

	case XM_DEMUX_CLEAR:
		xm_demux_drop(true);
		return 0;

	case XM_DEMUX_IS_SUPPORTED:
		return 1;
	}
	return -ENOTTY;
}

#if NVT_HAVE_COMPAT
/* the AArch32 layouts of the GET_INFO / REGISTER_FIXED arguments */
struct xm_demux_fixed32 {
	char  func_name[XM_DEMUX_NAME_LEN];
	u32   ctrl_mask;
};

struct xm_demux_func_info32 {
	s32   id;
	u32   state;
	char  desc[XM_DEMUX_NAME_LEN];
	u32   reserved;
};

struct xm_demux_info32 {
	char  func_name[XM_DEMUX_NAME_LEN];
	char  owner[XM_DEMUX_OWNER_LEN];
	struct xm_demux_func_info32 info;
};

struct xm_demux_info_mgr32 {
	char  pattern[XM_DEMUX_NAME_LEN];
	s32   entries;
	compat_uptr_t infos;
};

NVT_COMPAT_SIZE(struct xm_demux_fixed32, 0x44);
NVT_COMPAT_SIZE(struct xm_demux_func_info32, 0x4c);
NVT_COMPAT_SIZE(struct xm_demux_info32, 0x9c);
NVT_COMPAT_OFFSET(struct xm_demux_info32, info, 0x50);
NVT_COMPAT_SIZE(struct xm_demux_info_mgr32, 0x48);
NVT_COMPAT_OFFSET(struct xm_demux_info_mgr32, infos, 0x44);

#define XM_DEMUX_REGISTER_FIXED32 XM_IOC32(XM_DEMUX_REGISTER_FIXED, struct xm_demux_fixed32)
#define XM_DEMUX_GET_INFO32	XM_IOC32(XM_DEMUX_GET_INFO, struct xm_demux_info32)
static_assert(XM_DEMUX_REGISTER_FIXED32 == 0x40444403);
static_assert(XM_DEMUX_GET_INFO32 == 0xc09c4405);

static long xm_demux_get_info32(struct xm_demux_info_mgr32 __user *umgr)
{
	struct xm_demux_info_mgr32 mgr32;
	struct xm_demux_info_mgr mgr;
	struct xm_demux_info32 *out;
	struct xm_demux_info *infos;
	int count, i;
	long ret = 0;

	if (copy_from_user(&mgr32, umgr, sizeof(mgr32)))
		return -EFAULT;
	if (!mgr32.infos)
		return -EINVAL;
	memcpy(mgr.pattern, mgr32.pattern, sizeof(mgr.pattern));
	mgr.entries = mgr32.entries;
	mgr.infos = NULL;
	infos = xm_demux_collect(&mgr, &count);
	if (IS_ERR(infos))
		return PTR_ERR(infos);

	out = kcalloc(count, sizeof(*out), GFP_KERNEL);
	if (!out) {
		kfree(infos);
		return -ENOMEM;
	}
	for (i = 0; i < count; i++) {
		memcpy(out[i].func_name, infos[i].func_name, sizeof(out[i].func_name));
		memcpy(out[i].owner, infos[i].owner, sizeof(out[i].owner));
		out[i].info.id = infos[i].info.id;
		out[i].info.state = infos[i].info.state;
		memcpy(out[i].info.desc, infos[i].info.desc, sizeof(out[i].info.desc));
		out[i].info.reserved = infos[i].info.reserved;
	}
	mgr32.entries = count;
	if (copy_to_user(umgr, &mgr32, sizeof(mgr32)) ||
	    copy_to_user(compat_ptr(mgr32.infos), out, count * sizeof(*out)))
		ret = -EFAULT;
	kfree(out);
	kfree(infos);
	return ret;
}

/*
 * A 32-bit caller: REQUEST, CANCEL, PRINT, CLEAR and IS_SUPPORTED are laid
 * out (and numbered) alike in both widths; GET_INFO and REGISTER_FIXED
 * carry longs / a pointer.
 */
static long xm_demux_compat_ioctl(struct file *file, unsigned int cmd,
				  unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);

	switch (cmd) {
	case XM_DEMUX_REGISTER_FIXED32: {
		struct xm_demux_fixed32 fixed;

		/* a no-op in the vendor module too */
		return copy_from_user(&fixed, uarg, sizeof(fixed)) ? -EFAULT : 0;
	}
	case XM_DEMUX_GET_INFO32:
		return xm_demux_get_info32(uarg);
	case XM_DEMUX_REGISTER_FIXED:	/* the AArch64 numbers: not for 32-bit callers */
	case XM_DEMUX_GET_INFO:
		return -ENOTTY;
	}
	return xm_demux_ioctl(file, cmd, (unsigned long)uarg);
}
#endif

static const struct file_operations xm_demux_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= xm_demux_ioctl,
	NVT_COMPAT_IOCTL(xm_demux_compat_ioctl)
	.llseek		= noop_llseek,
};

static struct miscdevice xm_demux_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= XM_DEMUX_DEV_NAME,
	.fops	= &xm_demux_fops,
};

static int __init xm_demux_init(void)
{
	int ret;

	ret = xm_demux_hw_init();
	if (ret)
		return ret;
	ret = misc_register(&xm_demux_misc);
	if (ret) {
		xm_demux_hw_exit();
		return ret;
	}
	return 0;
}

static void __exit xm_demux_exit(void)
{
	misc_deregister(&xm_demux_misc);
	xm_demux_drop(false);
	xm_demux_hw_exit();
}

module_init(xm_demux_init);
module_exit(xm_demux_exit);

MODULE_DESCRIPTION("Xiongmai pin demultiplexing for NA51103 (open XmDemux)");
MODULE_LICENSE("GPL");
