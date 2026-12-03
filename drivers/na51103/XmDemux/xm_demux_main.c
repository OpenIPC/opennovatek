// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmDemux: /dev/xm_demux and XmDemuxApi_*(), replacing the vendor's
 * XmDemux.ko. See README.md for the ioctls.
 */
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

static long xm_demux_get_info(struct xm_demux_info_mgr __user *umgr)
{
	char (*names)[XM_DEMUX_NAME_LEN] = NULL;
	struct xm_demux_info_mgr mgr;
	struct xm_demux_info *infos;
	struct xm_demux_node *node;
	int count, i;
	long ret = 0;

	if (copy_from_user(&mgr, umgr, sizeof(mgr)))
		return -EFAULT;
	mgr.pattern[sizeof(mgr.pattern) - 1] = '\0';
	if (mgr.entries <= 0 || !mgr.infos)
		return -EINVAL;

	if (xm_demux_is_pattern(mgr.pattern)) {
		count = min(mgr.entries, XM_DEMUX_MAX_NAMES);
		names = kcalloc(count, sizeof(*names), GFP_KERNEL);
		if (!names)
			return -ENOMEM;
		count = xm_demux_enumerate(mgr.pattern, names, count);
		if (!count) {
			ret = -ENOENT;
			goto out_names;
		}
	} else {
		count = 1;
	}

	infos = kcalloc(count, sizeof(*infos), GFP_KERNEL);
	if (!infos) {
		ret = -ENOMEM;
		goto out_names;
	}

	mutex_lock(&xm_demux_lock);
	for (i = 0; i < count; i++) {
		struct xm_demux_info *info = &infos[i];

		strscpy(info->func_name, names ? names[i] : mgr.pattern,
			sizeof(info->func_name));
		xm_demux_query(xm_hw, info->func_name, &info->info);
		node = xm_demux_find_name(&xm_demux_reqs, info->func_name);
		if (node)
			strscpy(info->owner, node->req.owner,
				sizeof(info->owner));
	}
	mutex_unlock(&xm_demux_lock);

	mgr.entries = count;
	if (copy_to_user(umgr, &mgr, sizeof(mgr)) ||
	    copy_to_user((void __user *)mgr.infos, infos,
			 count * sizeof(*infos)))
		ret = -EFAULT;

	kfree(infos);
out_names:
	kfree(names);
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

static const struct file_operations xm_demux_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= xm_demux_ioctl,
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
