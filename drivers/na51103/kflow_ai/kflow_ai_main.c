// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: /dev/kflow_ai_net, the AI network flow's user-space ABI
 * (vendor hdal/kflow_ai/kflow_ai.ko 02.10.2212121), without the engines.
 *
 * libvendor_ai (linked into the NVR App) opens its networks through this
 * device: version checks, memory map and model parse, the core's engines,
 * job lists. All of that is answered as the vendor does, so the App's
 * AI set-up succeeds. Running a network needs the CNN / NUE / NUE2
 * engines (kdrv_ai), which are not implemented: a pushed network is
 * pulled back failed, PULL_JOB info -1 (HD_ERR_FAIL), the vendor's answer
 * when its engines fail one. The device layout and the ioctl handling
 * follow Novatek's GPL kflow_ai_net_ioctl.c (NT9856x SDK, kflow 02.11).
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include "kflow_ai_state.h"

#define KAI_NAME		"kflow_ai_net"
#define KAI_MINORS		(KFLOW_AI_NET_MAX + 2)

static int kflow_ai_debug;
module_param(kflow_ai_debug, int, 0644);
MODULE_PARM_DESC(kflow_ai_debug, "1: log every ioctl");

static struct {
	dev_t devt;
	struct cdev cdev;
	struct class *cls;
	struct device *dev[KAI_MINORS];
} kai_dev;

static struct kai_state kai;
static DEFINE_MUTEX(kai_lock);
static DECLARE_WAIT_QUEUE_HEAD(kai_pull_wq);	/* PULL_JOB waits for a push */
static DECLARE_WAIT_QUEUE_HEAD(kai_cmd_wq);	/* CMD_OUT_WAI waits for SIG */
static unsigned int kai_cmd_sig;
static bool kai_unknown_seen[128];

static int kai_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int kai_release(struct inode *inode, struct file *file)
{
	return 0;
}

/* copy in what the command carries (its size), run fn, copy it back */
#define KAI_IN(var) do { \
	if (copy_from_user(&(var), argp, sizeof(var))) \
		return -EFAULT; \
} while (0)
#define KAI_OUT(var) (copy_to_user(argp, &(var), sizeof(var)) ? -EFAULT : 0)

static long kai_pull(void __user *argp)
{
	VENDOR_AIS_FLOW_JOB_INFO j, w;
	int r;

	KAI_IN(j);
	for (;;) {
		w = j;
		mutex_lock(&kai_lock);
		r = kai_pull_job(&kai, &w);
		mutex_unlock(&kai_lock);
		if (!r)
			break;
		/* nothing pushed yet: wait for a network, as the vendor's queue */
		if (wait_event_interruptible(kai_pull_wq, kai_pull_ready(&kai, j.proc_id)))
			return -ERESTARTSYS;
	}
	if (w.rv == -3)
		pr_info_ratelimited("kflow_ai: proc[%u] network failed: the NPU engines are not implemented\n",
				    j.proc_id);
	return KAI_OUT(w);
}

static DECLARE_WAIT_QUEUE_HEAD(kai_cpu_wq);	/* WAI_CPU / WAI_DSP */

static long kai_cpu_wait(void __user *argp)
{
	VENDOR_AIS_FLOW_CPU_WAI w;
	kai_u32 token;

	KAI_IN(w);
	mutex_lock(&kai_lock);
	token = kai_cpu_token(&kai, w.proc_id);
	mutex_unlock(&kai_lock);
	/* no layer is ever handed out: sleep until the network or core closes */
	if (wait_event_interruptible(kai_cpu_wq, kai_cpu_stopped(&kai, w.proc_id, token)))
		return -ERESTARTSYS;
	w.job_id = KFLOW_AI_WAI_STOPPED;
	return KAI_OUT(w);
}

static long kai_cmd_wait(void __user *argp)
{
	KFLOW_AI_IOC_CMD_OUT c;
	unsigned int seen = READ_ONCE(kai_cmd_sig);

	KAI_IN(c);
	/* kernel debug output for the library's printing thread: there is none */
	if (wait_event_interruptible(kai_cmd_wq, READ_ONCE(kai_cmd_sig) != seen))
		return -ERESTARTSYS;
	c.len = 0;
	c.str[0] = 0;
	return KAI_OUT(c);
}

static long kai_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	unsigned int nr = _IOC_NR(cmd);
	long ret = 0;

	if (_IOC_TYPE(cmd) != VENDOR_AIS_FLOW_IOC_MAGIC)
		return -ENOIOCTLCMD;
	if (nr < ARRAY_SIZE(kai.calls))
		kai.calls[nr]++;
	if (kflow_ai_debug)
		pr_info("kflow_ai: ioctl %u (0x%08x)\n", nr, cmd);

	switch (cmd) {
	case VENDOR_AIS_FLOW_IOC_PULL_JOB:
		return kai_pull(argp);
	case KFLOW_AI_IOC_CMD_OUT_WAI:
		return kai_cmd_wait(argp);
	case VENDOR_AIS_FLOW_IOC_WAI_CPU:
	case VENDOR_AIS_FLOW_IOC_WAI_DSP:
		return kai_cpu_wait(argp);
	case VENDOR_AIS_FLOW_IOC_SIG_CPU:
	case VENDOR_AIS_FLOW_IOC_SIG_DSP:
		return 0;	/* no layer was handed out to finish */
	case KFLOW_AI_IOC_CMD_OUT_SIG:
		WRITE_ONCE(kai_cmd_sig, kai_cmd_sig + 1);
		wake_up_interruptible(&kai_cmd_wq);
		return 0;
	case VENDOR_AIS_FLOW_IOC_GET_VER: {
		static const char ver[32] = KFLOW_AI_IMPL_VERSION;

		/* the argument is the caller's buffer */
		return copy_to_user(argp, ver, sizeof(KFLOW_AI_IMPL_VERSION)) ? -EFAULT : 0;
	}
	default:
		break;
	}

	mutex_lock(&kai_lock);
	switch (cmd) {
	case VENDOR_AIS_FLOW_IOC_VERS: {
		VENDOR_AIS_FLOW_VERS v;

		if (copy_from_user(&v, argp, sizeof(v))) {
			ret = -EFAULT;
			break;
		}
		kai_vers(&kai, &v);
		ret = KAI_OUT(v);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_GET_NUM: {
		VENDOR_AIS_FLOW_ID id;

		if (copy_from_user(&id, argp, sizeof(id))) {
			ret = -EFAULT;
			break;
		}
		kai_get_num(&kai, &id);
		ret = KAI_OUT(id);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_MEM_INFO: {
		VENDOR_AIS_MEM_INFO m;

		if (copy_from_user(&m, argp, sizeof(m))) {
			ret = -EFAULT;
			break;
		}
		kai.mem_info = m.value[0];
		break;
	}
	case VENDOR_AIS_FLOW_IOC_NET_RESET:
	case VENDOR_AIS_FLOW_IOC_NET_INIT:
	case VENDOR_AIS_FLOW_IOC_NET_UNINIT:
	case VENDOR_AIS_FLOW_IOC_NET_LOCK:
	case VENDOR_AIS_FLOW_IOC_NET_UNLOCK: {
		VENDOR_AIS_FLOW_ID id;
		struct kai_net *n;

		if (copy_from_user(&id, argp, sizeof(id))) {
			ret = -EFAULT;
			break;
		}
		n = kai_net(&kai, id.net_id);
		/* nvt_ai_init_net: the networks supported, which libvendor_ai checks */
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_INIT)
			kai_get_num(&kai, &id);
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_INIT && n)
			n->inited = 1;
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_UNINIT && n)
			n->inited = 0;
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_UNINIT || cmd == VENDOR_AIS_FLOW_IOC_NET_RESET)
			kai_cpu_stop(&kai, KFLOW_AI_NET_MAX);
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_RESET || cmd == VENDOR_AIS_FLOW_IOC_NET_INIT)
			ret = KAI_OUT(id);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_REMAP_ADDR:
	case VENDOR_AIS_FLOW_IOC_UNMAP_ADDR:
	case VENDOR_AIS_FLOW_IOC_PARS_MODEL:
	case VENDOR_AIS_FLOW_IOC_UNPARS_MODEL: {
		VENDOR_AIS_FLOW_MAP_MEM_INFO m;
		struct kai_net *n;

		if (copy_from_user(&m, argp, sizeof(m))) {
			ret = -EFAULT;
			break;
		}
		n = kai_net(&kai, m.net_id);
		if (cmd == VENDOR_AIS_FLOW_IOC_REMAP_ADDR) {
			kai_map(&kai, &m);
			ret = KAI_OUT(m);
		} else if (cmd == VENDOR_AIS_FLOW_IOC_UNMAP_ADDR) {
			kai_unmap(&kai, m.net_id);
		} else if (n) {
			/* the vendor patches the model's link lists here; no engine reads them */
			n->parsed = cmd == VENDOR_AIS_FLOW_IOC_PARS_MODEL;
		}
		break;
	}
	case VENDOR_AIS_FLOW_IOC_CORE_INIT: {
		VENDOR_AIS_FLOW_CORE_INFO c;

		if (copy_from_user(&c, argp, sizeof(c))) {
			ret = -EFAULT;
			break;
		}
		kai_core_init(&kai, &c);
		ret = KAI_OUT(c);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_CORE_RESET:
	case VENDOR_AIS_FLOW_IOC_CORE_UNINIT:
		kai_core_uninit(&kai);
		break;
	case VENDOR_AIS_FLOW_IOC_NEW_JOBLIST:
	case VENDOR_AIS_FLOW_IOC_DEL_JOBLIST:
	case VENDOR_AIS_FLOW_IOC_DUMP_JOBLIST: {
		VENDOR_AIS_FLOW_JOBLIST_INFO l;

		if (copy_from_user(&l, argp, sizeof(l))) {
			ret = -EFAULT;
			break;
		}
		if (cmd == VENDOR_AIS_FLOW_IOC_NEW_JOBLIST)
			kai_new_joblist(&kai, &l);
		else if (cmd == VENDOR_AIS_FLOW_IOC_DEL_JOBLIST)
			kai_del_joblist(&kai, &l);
		ret = KAI_OUT(l);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_SET_JOB:
	case VENDOR_AIS_FLOW_IOC_SET_JOB2:
	case VENDOR_AIS_FLOW_IOC_SET_JOB3:
	case VENDOR_AIS_FLOW_IOC_BIND_JOB:
	case VENDOR_AIS_FLOW_IOC_UNBIND_JOB:
	case VENDOR_AIS_FLOW_IOC_CLR_JOB:
	case VENDOR_AIS_FLOW_IOC_CLR_JOB3:
	case VENDOR_AIS_FLOW_IOC_LOCK_JOB:
	case VENDOR_AIS_FLOW_IOC_UNLOCK_JOB:
	case VENDOR_AIS_FLOW_IOC_PUSH_JOB: {
		VENDOR_AIS_FLOW_JOB_INFO j;

		if (copy_from_user(&j, argp, sizeof(j))) {
			ret = -EFAULT;
			break;
		}
		/* every job command names a network: refuse one outside them */
		if (!kai_net(&kai, j.proc_id)) {
			ret = -EINVAL;
			break;
		}
		switch (cmd) {
		case VENDOR_AIS_FLOW_IOC_SET_JOB:
		case VENDOR_AIS_FLOW_IOC_SET_JOB2:
		case VENDOR_AIS_FLOW_IOC_SET_JOB3:
			if (kai_set_job(&kai, &j))
				pr_err("kflow_ai: proc[%u] SET_JOB, invalid job_id=%u\n",
				       j.proc_id, j.job_id);
			break;
		case VENDOR_AIS_FLOW_IOC_BIND_JOB:
			kai_bind_job(&kai, &j);
			break;
		case VENDOR_AIS_FLOW_IOC_UNBIND_JOB:
			kai_sum_job(&kai, &j);
			break;
		case VENDOR_AIS_FLOW_IOC_LOCK_JOB:
		case VENDOR_AIS_FLOW_IOC_UNLOCK_JOB:
			kai_lock_job(&kai, &j);
			break;
		case VENDOR_AIS_FLOW_IOC_PUSH_JOB:
			if (kai_push_job(&kai, &j))
				wake_up_interruptible(&kai_pull_wq);
			break;
		default:
			break;
		}
		/* the vendor copies a JOBLIST_INFO's worth back for UNBIND */
		if (cmd == VENDOR_AIS_FLOW_IOC_UNBIND_JOB)
			ret = copy_to_user(argp, &j, sizeof(VENDOR_AIS_FLOW_JOBLIST_INFO)) ? -EFAULT : 0;
		else
			ret = KAI_OUT(j);
		break;
	}
	case KFLOW_AI_IOC_SET_VERSION:
		if (copy_from_user(&kai.lib, argp, sizeof(kai.lib)))
			ret = -EFAULT;
		kai.lib.vendor_ai_impl_version[VENDOR_AI_VERSION_LEN - 1] = 0;
		break;
	case KFLOW_AI_IOC_GET_DEBUG_INFO: {
		KFLOW_AI_IOC_DEBUG_INFO d;

		memset(&d, 0, sizeof(d));
		ret = KAI_OUT(d);
		break;
	}
	case KFLOW_AI_IOC_CMD_PERF_UT_END: {
		VENDOR_AIS_PERF_UT p;

		memset(&p, 0, sizeof(p));
		ret = KAI_OUT(p);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_GET_FC_CMD_SIZE: {
		kai_u32 size = 0;	/* no FC link list without the NUE engine */

		ret = KAI_OUT(size);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_INPUT_INIT:
	case VENDOR_AIS_FLOW_IOC_INPUT_UNINIT:
	case VENDOR_AIS_FLOW_IOC_UPDATE_PARM:
	case VENDOR_AIS_FLOW_IOC_LL_BASE:
	case VENDOR_AIS_FLOW_IOC_MEM_OFS:
	case VENDOR_AIS_FLOW_IOC_PROC_UPDATE_INFO:
	case VENDOR_AIS_FLOW_IOC_RESTORE_UPDATE_INFO:
	case VENDOR_AIS_FLOW_IOC_PROC_UPDATE_BATCH_INFO:
	case VENDOR_AIS_FLOW_IOC_RESTORE_UPDATE_BATCH_INFO:
	case VENDOR_AIS_FLOW_IOC_CORE_CFGSCHD:
	case VENDOR_AIS_FLOW_IOC_CORE_CFGCHK:
	case KFLOW_AI_IOC_CMD_OUT_INIT:
	case KFLOW_AI_IOC_CMD_OUT_UNINIT:
	case KFLOW_AI_IOC_CMD_OUT_PROG_DEBUG:
	case KFLOW_AI_IOC_CMD_OUT_RUN_DEBUG:
	case KFLOW_AI_IOC_CMD_PERF_UT_BEGIN:
	case KFLOW_AI_IOC_CMD_DMA_ABORT:
	case VENDOR_AIS_FLOW_IOC_SET_FC_LL_CMD:
		/* state the engines would use: accepted, nothing to set up */
		break;
	default:
		if (nr < ARRAY_SIZE(kai_unknown_seen) && !kai_unknown_seen[nr]) {
			kai_unknown_seen[nr] = true;
			pr_warn("kflow_ai: ioctl %u (0x%08x, %u bytes) not known, accepted\n",
				nr, cmd, _IOC_SIZE(cmd));
		}
		break;
	}
	mutex_unlock(&kai_lock);
	if (cmd == VENDOR_AIS_FLOW_IOC_CORE_RESET || cmd == VENDOR_AIS_FLOW_IOC_CORE_UNINIT ||
	    cmd == VENDOR_AIS_FLOW_IOC_DEL_JOBLIST || cmd == VENDOR_AIS_FLOW_IOC_UNMAP_ADDR ||
	    cmd == VENDOR_AIS_FLOW_IOC_NET_UNINIT || cmd == VENDOR_AIS_FLOW_IOC_NET_RESET)
		wake_up_interruptible(&kai_cpu_wq);
	return ret;
}

static const struct file_operations kai_fops = {
	.owner		= THIS_MODULE,
	.open		= kai_open,
	.release	= kai_release,
	.unlocked_ioctl	= kai_ioctl,
};

/* ---- /proc/kflow_ai_net ---- */

static int kai_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	mutex_lock(&kai_lock);
	seq_printf(m, "open_kflow_ai %s (ABI of kflow_ai %s), libvendor_ai %08x %s\n",
		   KFLOW_AI_IMPL_VERSION, KFLOW_AI_IMPL_VERSION, kai.lib.vendor_ai_version,
		   kai.lib.vendor_ai_impl_version);
	seq_puts(m, "engines: not implemented (networks are reported failed)\n");
	seq_printf(m, "core: %s, nue2 %u cnn %u nue %u; mem info 0x%x\n",
		   kai.core_inited ? "on" : "off", (kai.core_info >> 16) & 0xff,
		   (kai.core_info >> 8) & 0xff, kai.core_info & 0xff, kai.mem_info);
	seq_puts(m, "net init map parse list jobs/max binds procs fails pending  model pa+size\n");
	for (i = 0; i < KFLOW_AI_NET_MAX; i++) {
		struct kai_net *n = &kai.net[i];

		if (!n->inited && !n->mapped && !n->has_list && !n->procs)
			continue;
		seq_printf(m, "%3u %4u %3u %5u %4u %4u/%-4u %5u %5u %5u %7u  0x%08x+%u\n", i,
			   n->inited, n->mapped, n->parsed, n->has_list, n->set_jobs,
			   n->max_job_cnt, n->binds, n->procs, n->fails, n->pending,
			   n->map.user_model.pa, n->map.user_model.size);
	}
	seq_puts(m, "ioctl calls:");
	for (i = 0; i < ARRAY_SIZE(kai.calls); i++)
		if (kai.calls[i])
			seq_printf(m, " %u:%u", i, kai.calls[i]);
	seq_putc(m, '\n');
	mutex_unlock(&kai_lock);
	return 0;
}

static int kai_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, kai_info_show, NULL);
}

static const struct proc_ops kai_info_ops = {
	.proc_open	= kai_info_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static struct proc_dir_entry *kai_proc;

static int __init kflow_ai_init(void)
{
	int ret, i;

	kai_reset(&kai);
	ret = alloc_chrdev_region(&kai_dev.devt, 0, KAI_MINORS, KAI_NAME);
	if (ret)
		return ret;
	cdev_init(&kai_dev.cdev, &kai_fops);
	kai_dev.cdev.owner = THIS_MODULE;
	ret = cdev_add(&kai_dev.cdev, kai_dev.devt, KAI_MINORS);
	if (ret)
		goto err_region;
	kai_dev.cls = class_create(THIS_MODULE, KAI_NAME);
	if (IS_ERR(kai_dev.cls)) {
		ret = PTR_ERR(kai_dev.cls);
		goto err_cdev;
	}
	/* as the vendor: kflow_ai_net, then kflow_ai_net1 .. kflow_ai_net17 */
	for (i = 0; i < KAI_MINORS; i++) {
		dev_t d = MKDEV(MAJOR(kai_dev.devt), MINOR(kai_dev.devt) + i);

		kai_dev.dev[i] = i ? device_create(kai_dev.cls, NULL, d, NULL, KAI_NAME "%d", i) :
				     device_create(kai_dev.cls, NULL, d, NULL, KAI_NAME);
		if (IS_ERR(kai_dev.dev[i])) {
			ret = PTR_ERR(kai_dev.dev[i]);
			while (i--)
				device_destroy(kai_dev.cls, MKDEV(MAJOR(kai_dev.devt),
								  MINOR(kai_dev.devt) + i));
			goto err_class;
		}
	}
	kai_proc = proc_mkdir(KAI_NAME, NULL);
	if (kai_proc)
		proc_create("info", 0444, kai_proc, &kai_info_ops);
	pr_info("kflow_ai %s (open): /dev/%s, %u networks; NPU engines not implemented\n",
		KFLOW_AI_IMPL_VERSION, KAI_NAME, KFLOW_AI_NET_MAX);
	return 0;

err_class:
	class_destroy(kai_dev.cls);
err_cdev:
	cdev_del(&kai_dev.cdev);
err_region:
	unregister_chrdev_region(kai_dev.devt, KAI_MINORS);
	return ret;
}

static void __exit kflow_ai_exit(void)
{
	int i;

	if (kai_proc)
		proc_remove(kai_proc);
	for (i = 0; i < KAI_MINORS; i++)
		device_destroy(kai_dev.cls, MKDEV(MAJOR(kai_dev.devt), MINOR(kai_dev.devt) + i));
	class_destroy(kai_dev.cls);
	cdev_del(&kai_dev.cdev);
	unregister_chrdev_region(kai_dev.devt, KAI_MINORS);
}

module_init(kflow_ai_init);
module_exit(kflow_ai_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("AI network flow ABI (/dev/kflow_ai_net), no engines");
MODULE_VERSION(KFLOW_AI_IMPL_VERSION);
