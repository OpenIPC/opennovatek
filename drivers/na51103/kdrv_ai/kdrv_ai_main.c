// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ai: the NA51103 AI engines' driver (vendor hdal/kdrv_ai/
 * kdrv_ai.ko 01.04.2212210), and NA51068's (01.11.2104270). It binds the
 * board's "nvt,kdrv_ai" node (NA51103: NUE 0xF0420000, NUE2 0xF0430000,
 * CNN 0xF0400000; SPI 72 / 73 / 75. NA51068: 0xFECC0000, 0xFEC20000,
 * 0xFEC40000; SPI 3 / 94 / 2),
 * sets the three engines up (kdrv_ai_eng.c: clocks, SRAM, reset, link-list
 * jobs, interrupts, timeouts) for open_kflow_ai (include/kdrv_ai/
 * kdrv_ai.h), and creates /dev/nvt_ai_module0 with the version ioctl
 * libvendor_ai checks before it opens a network. The device layout
 * follows Novatek's GPL kdrv_ai ai_main.c / ai_ioctl.c (NT9856x SDK,
 * kdrv_ai 01.16).
 */
#include <linux/cdev.h>
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/atomic.h>
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <kflow_ai/kflow_ai_net_abi.h>
#include "kdrv_ai_int.h"

#define KDRV_AI_NAME		"nvt_ai_module"

static int ai_net_supported_num = KFLOW_AI_NET_MAX;
module_param(ai_net_supported_num, int, 0444);
MODULE_PARM_DESC(ai_net_supported_num, "set ai_net_supported_number");

static struct {
	dev_t devt;
	struct cdev cdev;
	struct class *cls;
	struct device *dev;
	unsigned int calls[256];
	bool unknown_seen[256];
	struct proc_dir_entry *proc;
	atomic64_t ll_runs, ll_errors;
} kai;

/*
 * User-space link lists (the vendor's SET_MAP_ADDR ... TRIGGER): each
 * open file's own set-up per net and engine, so that one caller can
 * neither change nor rerun another's.
 */
struct kai_user {
	struct mutex lock;
	struct kai_user_net {
		bool mapped;
		u32 kerl_pa, kerl_va;
		bool ll_mode[KDRV_AI_ENG_MAX];
		bool head_set[KDRV_AI_ENG_MAX];
		AI_DRV_LL_HEAD head[KDRV_AI_ENG_MAX];
	} net[KFLOW_AI_NET_MAX];
};

int kdrv_ai_drv_get_net_supported_num(void)
{
	return ai_net_supported_num;
}
EXPORT_SYMBOL(kdrv_ai_drv_get_net_supported_num);

static int kdrv_ai_open(struct inode *inode, struct file *file)
{
	struct kai_user *u = kzalloc(sizeof(*u), GFP_KERNEL);

	if (!u)
		return -ENOMEM;
	mutex_init(&u->lock);
	file->private_data = u;
	return 0;
}

static int kdrv_ai_release(struct inode *inode, struct file *file)
{
	kfree(file->private_data);
	return 0;
}

#define KAI_USER_TIMEOUT_MAX_MS	60000

/* the vendor's engine number as this driver's (CNN2 runs on the CNN) */
static int kai_user_eng(u32 e)
{
	if (e == KDRV_AI_ENG_CNN2)
		return KDRV_AI_ENG_CNN;
	if (e >= KDRV_AI_ENG_CNN2 || !kdrv_ai_eng_present(e))
		return -EINVAL;
	return e;
}

static struct kai_user_net *kai_user_net(struct kai_user *u, u32 id)
{
	int max = clamp_t(int, ai_net_supported_num, 0, KFLOW_AI_NET_MAX);

	return id < (u32)max ? &u->net[id] : NULL;
}

/*
 * The vendor's commands for a link-list program built in user space
 * (kflow_ai_net_abi.h): the mapping, the mode and the head are kept per
 * open file, net and engine, TRIGGER runs the head's program with kdrv_ai_run() and
 * waits. The program's own addresses are physical, as it was relocated
 * against the buffer; only the head's parm_addr goes through the mapping.
 * The engine fetches and writes whatever the program names, as with the
 * vendor's driver, so these commands need CAP_SYS_RAWIO.
 */
static long kai_user_ll(struct kai_user *u, unsigned int cmd, void __user *arg, bool ptr32)
{
	struct kai_user_net *n;
	int eng, ret = 0;

	switch (_IOC_NR(cmd)) {
	case _IOC_NR(AI_IOC_ENG_INIT):
	case _IOC_NR(AI_IOC_ENG_UNINIT):
		return 0;		/* the engines are set up at probe */
	case _IOC_NR(AI_IOC_OPEN):
	case _IOC_NR(AI_IOC_CLOSE): {
		u32 e;

		if (get_user(e, (u32 __user *)arg))
			return -EFAULT;
		return kai_user_eng(e) < 0 ? -EINVAL : 0;
	}
	case _IOC_NR(AI_IOC_SET_MAP_ADDR): {
		AI_DRV_MAP_MEMINFO m;

		if (copy_from_user(&m, arg, sizeof(m)))
			return -EFAULT;
		n = kai_user_net(u, m.net_id);
		if (!n)
			return -EINVAL;
		mutex_lock(&u->lock);
		n->kerl_pa = m.kerl_pa;
		n->kerl_va = m.kerl_va;
		n->mapped = true;
		mutex_unlock(&u->lock);
		return 0;
	}
	case _IOC_NR(AI_IOC_SET_MODE): {
		AI_DRV_MODEINFO m;

		if (copy_from_user(&m, arg, sizeof(m)))
			return -EFAULT;
		n = kai_user_net(u, m.net_id);
		eng = kai_user_eng(m.engine);
		if (!n || eng < 0 || m.mode != AI_TRIG_MODE_LL)
			return -EINVAL;	/* the link list is the only mode served */
		mutex_lock(&u->lock);
		n->ll_mode[eng] = true;
		mutex_unlock(&u->lock);
		return 0;
	}
	case _IOC_NR(AI_IOC_SET_LL): {
		AI_DRV_LL_HEAD h;
		u64 p;
		u32 cnt, e, id;

		if (ptr32) {
			AI_DRV_LLINFO l;

			if (copy_from_user(&l, arg, sizeof(l)))
				return -EFAULT;
			p = l.p_head, cnt = l.head_cnt, e = l.engine, id = l.net_id;
		} else {
			AI_DRV_LLINFO64 l;

			if (copy_from_user(&l, arg, sizeof(l)))
				return -EFAULT;
			p = l.p_head, cnt = l.head_cnt, e = l.engine, id = l.net_id;
		}
		n = kai_user_net(u, id);
		eng = kai_user_eng(e);
		if (!n || eng < 0 || cnt != 1)
			return -EINVAL;	/* one head: the program chains its layers itself */
		if (ptr32)
			p = (u32)p;	/* a 32-bit pointer, whatever the upper word held */
		if (copy_from_user(&h, u64_to_user_ptr(p), sizeof(h)))
			return -EFAULT;
		if (!h.parm_size || (h.parm_size & 7))
			return -EINVAL;
		mutex_lock(&u->lock);
		n->head[eng] = h;
		n->head_set[eng] = true;
		mutex_unlock(&u->lock);
		return 0;
	}
	case _IOC_NR(AI_IOC_TRIGGER): {
		AI_DRV_TRIGINFO t;
		AI_DRV_LL_HEAD h;
		u64 pa;

		if (copy_from_user(&t, arg, sizeof(t)))
			return -EFAULT;
		n = kai_user_net(u, t.net_id);
		eng = kai_user_eng(t.engine);
		if (!n || eng < 0 || t.is_nonblock || t.is_isr_trigger)
			return -EINVAL;	/* blocking, no ISR callback: as nvtm runs */
		mutex_lock(&u->lock);
		if (!n->ll_mode[eng] || !n->head_set[eng]) {
			mutex_unlock(&u->lock);
			return -EINVAL;
		}
		h = n->head[eng];
		if (n->mapped && h.parm_addr < n->kerl_va) {
			mutex_unlock(&u->lock);
			return -EINVAL;	/* below the mapping */
		}
		pa = n->mapped ? (u64)(h.parm_addr - n->kerl_va) + n->kerl_pa : h.parm_addr;
		mutex_unlock(&u->lock);
		/* NA51103's CNN takes 36-bit list addresses, the others 32-bit ones */
		if (!pa || (pa & 3) || pa + h.parm_size > kai_eng_addr_limit(kai_engs[eng].d))
			return -EINVAL;
		/* the wait is not interruptible: at most a minute (0: the default) */
		ret = kdrv_ai_run(eng, pa, min_t(u32, t.time_out_ms, KAI_USER_TIMEOUT_MAX_MS));
		atomic64_inc(&kai.ll_runs);
		if (ret)
			atomic64_inc(&kai.ll_errors);
		return ret;
	}
	}
	return -ENOIOCTLCMD;
}

static long kai_ioctl(struct file *file, unsigned int cmd, unsigned long arg, bool ptr32)
{
	unsigned int nr = _IOC_NR(cmd);
	long ret;

	if (_IOC_TYPE(cmd) != AI_IOC_COMMON_TYPE)
		return -ENOIOCTLCMD;
	kai.calls[nr]++;
	if (cmd == AI_IOC_GET_VER) {
		static const char ver[32] = KDRV_AI_IMPL_VERSION;

		/* the argument is the caller's buffer, as the vendor's */
		return copy_to_user((void __user *)arg, ver,
				    sizeof(KDRV_AI_IMPL_VERSION)) ? -EFAULT : 0;
	}
	if (cmd == AI_IOC_OPEN || cmd == AI_IOC_CLOSE || cmd == AI_IOC_SET_MODE ||
	    cmd == AI_IOC_SET_LL || cmd == AI_IOC_TRIGGER || cmd == AI_IOC_SET_MAP_ADDR ||
	    cmd == AI_IOC_ENG_INIT || cmd == AI_IOC_ENG_UNINIT) {
		/* the engine fetches and writes what the list names: raw memory access */
		if (!capable(CAP_SYS_RAWIO))
			return -EPERM;
		ret = kai_user_ll(file->private_data, cmd, (void __user *)arg, ptr32);
		if (ret != -ENOIOCTLCMD)
			return ret;
	}
	/*
	 * The vendor's other commands (application mode, register access,
	 * non-blocking triggers ...); libvendor_ai in the App does not use
	 * them: its networks run through /dev/kflow_ai_net.
	 */
	if (!kai.unknown_seen[nr]) {
		kai.unknown_seen[nr] = true;
		pr_warn("kdrv_ai: ioctl %u (0x%08x) not supported (networks run through /dev/kflow_ai_net)\n",
			nr, cmd);
	}
	return -EIO;
}

static long kdrv_ai_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	/* a 32-bit kernel's user space has 32-bit pointers too */
	return kai_ioctl(file, cmd, arg, sizeof(void *) == 4);
}

#ifdef CONFIG_COMPAT
/*
 * 32-bit user space on an AArch64 kernel (an AArch32 libvendor_ai): the
 * same commands and layouts -- every field is a 32-bit word -- with the
 * pointer argument widened.
 */
static long kdrv_ai_ioctl_compat(struct file *file, unsigned int cmd, unsigned long arg)
{
	return kai_ioctl(file, cmd, (unsigned long)compat_ptr(arg), true);
}
#endif

static const struct file_operations kdrv_ai_fops = {
	.owner		= THIS_MODULE,
	.open		= kdrv_ai_open,
	.release	= kdrv_ai_release,
	.unlocked_ioctl	= kdrv_ai_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= kdrv_ai_ioctl_compat,
#endif
};

static int kdrv_ai_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	seq_printf(m, "open_kdrv_ai %s (ABI of kdrv_ai %s)\n", KDRV_AI_IMPL_VERSION,
		   KDRV_AI_IMPL_VERSION);
	seq_puts(m, "engine window          irq  clock  lists     errors timeouts resets busy_ms  queued state\n");
	for (i = 0; i < ARRAY_SIZE(kai_engs); i++) {
		struct kai_eng *e = &kai_engs[i];

		if (!e->d)
			continue;
		if (!e->base) {
			seq_printf(m, "%-6s (absent)\n", e->d->name);
			continue;
		}
		seq_printf(m, "%-6s 0x%08llx+0x%-4llx %-4d %-6s %-9llu %-6llu %-8llu %-6llu %-8llu %-6u %s\n",
			   e->d->name, (unsigned long long)e->phys, (unsigned long long)e->size,
			   e->irq, e->clk ? "on" : "-", e->jobs, e->errors, e->timeouts,
			   e->resets, div_u64(e->busy_ns, 1000000), e->queued,
			   e->cur ? "running" : "idle");
	}
	seq_printf(m, "user link lists: %lld runs, %lld failed\n",
		   (long long)atomic64_read(&kai.ll_runs), (long long)atomic64_read(&kai.ll_errors));
	seq_puts(m, "ioctl calls:");
	for (i = 0; i < ARRAY_SIZE(kai.calls); i++)
		if (kai.calls[i])
			seq_printf(m, " %u:%u", i, kai.calls[i]);
	seq_putc(m, '\n');
	return 0;
}

static int kdrv_ai_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, kdrv_ai_info_show, NULL);
}

static const struct proc_ops kdrv_ai_info_ops = {
	.proc_open	= kdrv_ai_info_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int kdrv_ai_probe(struct platform_device *pdev)
{
	int ret, i, up = 0;

	for (i = 0; i < KDRV_AI_ENG_CNN2; i++) {
		ret = kai_eng_init(pdev, i);
		if (ret == -EPROBE_DEFER)	/* probed again once the interrupt is there */
			goto err_eng;
		if (!ret)
			up++;
	}
	ret = alloc_chrdev_region(&kai.devt, 0, 1, KDRV_AI_NAME);
	if (ret)
		goto err_eng;
	cdev_init(&kai.cdev, &kdrv_ai_fops);
	kai.cdev.owner = THIS_MODULE;
	ret = cdev_add(&kai.cdev, kai.devt, 1);
	if (ret)
		goto err_region;
	kai.cls = class_create(THIS_MODULE, KDRV_AI_NAME);
	if (IS_ERR(kai.cls)) {
		ret = PTR_ERR(kai.cls);
		goto err_cdev;
	}
	kai.dev = device_create(kai.cls, &pdev->dev, kai.devt, NULL, KDRV_AI_NAME "%d", 0);
	if (IS_ERR(kai.dev)) {
		ret = PTR_ERR(kai.dev);
		goto err_class;
	}
	kai.proc = proc_mkdir("kdrv_ai", NULL);
	if (kai.proc)
		proc_create("info", 0444, kai.proc, &kdrv_ai_info_ops);
	dev_info(&pdev->dev, "kdrv_ai %s (open, " KAI_SOC "): /dev/%s0; %d of 3 engines (CNN, NUE, NUE2)\n",
		 KDRV_AI_IMPL_VERSION, KDRV_AI_NAME, up);
	return 0;

err_class:
	class_destroy(kai.cls);
err_cdev:
	cdev_del(&kai.cdev);
err_region:
	unregister_chrdev_region(kai.devt, 1);
err_eng:
	for (i = 0; i < KDRV_AI_ENG_CNN2; i++)
		kai_eng_exit(i);
	return ret;
}

static int kdrv_ai_remove(struct platform_device *pdev)
{
	int i;

	if (kai.proc)
		proc_remove(kai.proc);
	device_destroy(kai.cls, kai.devt);
	class_destroy(kai.cls);
	cdev_del(&kai.cdev);
	unregister_chrdev_region(kai.devt, 1);
	for (i = 0; i < KDRV_AI_ENG_CNN2; i++)
		kai_eng_exit(i);
	return 0;
}

static const struct of_device_id kdrv_ai_of_match[] = {
	{ .compatible = "nvt,kdrv_ai" },
	{ }
};
MODULE_DEVICE_TABLE(of, kdrv_ai_of_match);

static struct platform_driver kdrv_ai_driver = {
	.probe	= kdrv_ai_probe,
	.remove	= kdrv_ai_remove,
	.driver	= {
		.name		= "kdrv_ai",
		.of_match_table	= kdrv_ai_of_match,
	},
};
module_platform_driver(kdrv_ai_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION(KAI_SOC " AI engines (CNN, NUE, NUE2): link-list jobs; /dev/nvt_ai_module0");
MODULE_VERSION(KDRV_AI_IMPL_VERSION);
