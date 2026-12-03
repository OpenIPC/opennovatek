// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: open replacement for the vendor vcap316_common.ko
 * 0.4.3, the NA51103 (NT98331) video capture driver. Module init, the
 * host object open_vcap316_host0 builds through vcap_drv_lli_init(), and
 * the /proc/vcap316 root. See README.md and docs/vcap316-*.md.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include "vcap_int.h"

int vcap_vi_dup;
module_param_named(vi_dup, vcap_vi_dup, int, 0444);
MODULE_PARM_DESC(vi_dup, "VI duplication (one VI feeds a twin): 0 off (only off is supported)");

int vcap_frame_filter_param = 0x80;
module_param_named(frame_filter, vcap_frame_filter_param, int, 0444);
MODULE_PARM_DESC(frame_filter, "Errors that still deliver the frame: bit0 VI fifo full, 1 pixel lack, 2 pixel fatal lack, 3 line lack, 4 CM overflow, 5 SD fail, 6 SD job overflow, 7 DMA overflow");

int vcap_cap_pinctrl;
module_param_named(cap_pinctrl, vcap_cap_pinctrl, int, 0444);
MODULE_PARM_DESC(cap_pinctrl, "0: the driver sets the capture pinmux, 1: leave it to the device tree");

int vcap_dbg;

struct vcap_host *vcap_hosts[VCAP_HOST_MAX];
struct kmem_cache *vcap_item_cache;
struct proc_dir_entry *vcap_proc_root;

struct proc_dir_entry *vcap_proc_create_entry(const char *name, umode_t mode,
					      struct proc_dir_entry *parent,
					      const struct proc_ops *fops, void *data)
{
	if (!parent)
		parent = vcap_proc_root;
	if (mode & S_IFDIR)
		return proc_mkdir(name, parent);
	return proc_create_data(name, mode, parent, fops, data);
}
EXPORT_SYMBOL(vcap_proc_create_entry);

void vcap_proc_remove_entry(struct proc_dir_entry *e)
{
	proc_remove(e);
}
EXPORT_SYMBOL(vcap_proc_remove_entry);

int vcap_drv_lli_init(struct platform_device *pdev)
{
	struct vcap_host_pdata *pd = dev_get_platdata(&pdev->dev);
	struct vcap_host *h;
	int id = pdev->id < 0 ? 0 : pdev->id, r;

	if (id >= VCAP_HOST_MAX || vcap_hosts[id])
		return -EINVAL;
	if (!pd) {
		vcap_err("vcap#%d: no platform data\n", id);
		return -EINVAL;
	}
	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->id = id;
	h->pdev = pdev;
	h->pd = *pd;
	snprintf(h->name, sizeof(h->name), "vcap%d", id);
	mutex_init(&h->mlock);
	spin_lock_init(&h->lock);
	h->frame_filter = vcap_frame_filter_param & 0xff;
	h->sync_time_unit = pd->sync_time_div > 0 ? 1000 / pd->sync_time_div : 16;
	vcap_sd_default_rules(h->rules);
	tasklet_init(&h->tasklet, vcap_host_tasklet, (unsigned long)h);

	r = vcap_misc_register(h);
	if (r) {
		vcap_err("%s: misc device: %d\n", h->name, r);
		goto err_free;
	}
	vcap_proc_host_init(h);
	vcap_hosts[id] = h;
	r = vcap_vg_init(h);
	if (r)
		goto err_proc;
	/* normal mode builds the device now; KDRV mode on VCAP_IOC_HOST_INIT */
	if (pd->sys_mode == 0) {
		mutex_lock(&h->mlock);
		r = vcap_dev_construct(h);
		if (!r)
			h->sys_inited = true;
		mutex_unlock(&h->mlock);
		if (r)
			goto err_vg;
	}
	vcap_info("%s: host ready (%s mode, sync tick %u ms)\n", h->name,
		  pd->sys_mode ? "KDRV" : "normal", h->sync_time_unit);
	return 0;

err_vg:
	vcap_vg_close(h);
err_proc:
	vcap_hosts[id] = NULL;
	vcap_proc_host_remove(h);
	vcap_misc_deregister(h);
err_free:
	tasklet_kill(&h->tasklet);
	kfree(h);
	return r;
}
EXPORT_SYMBOL(vcap_drv_lli_init);

int vcap_drv_lli_remove(struct platform_device *pdev)
{
	int id = pdev->id < 0 ? 0 : pdev->id;
	struct vcap_host *h = id < VCAP_HOST_MAX ? vcap_hosts[id] : NULL;

	if (!h || h->pdev != pdev)
		return -EINVAL;
	/* stop the hardware and fail what is queued, call it back, then leave em */
	mutex_lock(&h->mlock);
	vcap_dev_deconstruct(h);
	h->sys_inited = false;
	mutex_unlock(&h->mlock);
	vcap_vg_close(h);
	vcap_misc_deregister(h);
	vcap_proc_host_remove(h);
	tasklet_kill(&h->tasklet);
	vcap_hosts[id] = NULL;
	kfree(h);
	return 0;
}
EXPORT_SYMBOL(vcap_drv_lli_remove);

static int version_show(struct seq_file *m, void *v)
{
	seq_puts(m, "Version : " VCAP_VERSION_STR "\nKDRV_Version : " VCAP_KDRV_VERSION_STR
		 "\nIOCTL_Version: " VCAP_IOC_VERSION_STR "\n");
	return 0;
}

static int version_open(struct inode *inode, struct file *file)
{
	return single_open(file, version_show, NULL);
}

static const struct proc_ops version_ops = {
	.proc_open = version_open, .proc_read = seq_read,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static int __init vcap_common_init(void)
{
	int r;

	pr_info("VCAP316 Version: %s (open)\n", VCAP_VERSION_STR);
	vcap_item_cache = kmem_cache_create("vcap_item", sizeof(struct vcap_item), 0, 0, NULL);
	if (!vcap_item_cache)
		return -ENOMEM;
	vcap_proc_root = proc_mkdir("vcap316", NULL);
	if (!vcap_proc_root) {
		r = -ENOMEM;
		goto err_cache;
	}
	proc_create("version", 0444, vcap_proc_root, &version_ops);
	r = vcap_input_init();
	if (r)
		goto err_proc;
	r = vcap_kdrv_init();
	if (r)
		goto err_input;
	return 0;

err_input:
	vcap_input_exit();
err_proc:
	proc_remove(vcap_proc_root);
err_cache:
	kmem_cache_destroy(vcap_item_cache);
	return r;
}

static void __exit vcap_common_exit(void)
{
	vcap_kdrv_exit();
	vcap_input_exit();
	proc_remove(vcap_proc_root);
	kmem_cache_destroy(vcap_item_cache);
}

module_init(vcap_common_init);
module_exit(vcap_common_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION(VCAP_CHIP_DESC " VCAP316 video capture (open vcap316_common)");
