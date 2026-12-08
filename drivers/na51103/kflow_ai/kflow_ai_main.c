// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: /dev/kflow_ai_net, the AI network flow (vendor
 * hdal/kflow_ai/kflow_ai.ko 02.10.2212121), running libvendor_ai's
 * networks on the NA51103 engines through open_kdrv_ai.
 *
 * The set-up commands are answered as the vendor's module does
 * (kflow_ai_state.c); the network's memory, model patching, job graph
 * and runs are kflow_ai_run.c / kflow_ai_net.c / kflow_ai_graph.c. The
 * device layout and the ioctl handling follow Novatek's GPL
 * kflow_ai_net_ioctl.c (NT9856x SDK, kflow 02.11); the command structures
 * are include/kflow_ai/kflow_ai_net_abi.h (fixed-width fields).
 */
#include <linux/cdev.h>
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include "kflow_ai_run.h"

#define KAI_NAME		"kflow_ai_net"
#define KAI_MINORS		(KFLOW_AI_NET_MAX + 2)

static int kflow_ai_debug;
module_param(kflow_ai_debug, int, 0644);
MODULE_PARM_DESC(kflow_ai_debug, "1: log every ioctl, 2: and its arguments");

static struct {
	dev_t devt;
	struct cdev cdev;
	struct class *cls;
	struct device *dev[KAI_MINORS];
} kai_dev;

static struct kai_state kai;
static DEFINE_MUTEX(kai_lock);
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

#define KAI_IN(var) do { \
	if (copy_from_user(&(var), argp, sizeof(var))) \
		return -EFAULT; \
} while (0)
#define KAI_OUT(var) (copy_to_user(argp, &(var), sizeof(var)) ? -EFAULT : 0)

static struct kai_knet *kai_knet(kai_u32 id)
{
	return id < KFLOW_AI_NET_MAX ? &kai_knets[id] : NULL;
}

static long kai_pull(void __user *argp)
{
	VENDOR_AIS_FLOW_JOB_INFO j;
	struct kai_knet *k;
	long ret;

	KAI_IN(j);
	k = kai_knet(j.proc_id);
	if (!k)
		return -EINVAL;
	j.rv = 0;
	if (j.job_id != KFLOW_AI_JOB_PULL)
		return KAI_OUT(j);		/* begin / end / ready markers */
	ret = kai_knet_pull(k, &j);
	if (ret)
		return ret;
	if (j.info == KFLOW_AI_PULL_FAIL)
		pr_info_ratelimited("kflow_ai: proc[%u] network failed\n", j.proc_id);
	return KAI_OUT(j);
}

/*
 * WAI_CPU / WAI_DSP: the next layer of that kind (a queue each, as the
 * vendor's kflow_ai_cpu_wait / kflow_ai_dsp_wait), or 0xffffffff once
 * the network is stopped. Waits without kai_lock, takes the job with it.
 */
static long kai_cpu_wait(void __user *argp, int dsp)
{
	VENDOR_AIS_FLOW_CPU_WAI w;
	struct kai_knet *k;
	u32 stop;
	long ret;

	KAI_IN(w);
	k = kai_knet(w.proc_id);
	if (!k)
		return -EINVAL;
	stop = READ_ONCE(k->stop);
	for (;;) {
		ret = kai_knet_cpu_wait(k, dsp, stop);
		if (ret)
			return ret;
		mutex_lock(&kai_lock);
		ret = kai_knet_cpu_take(k, dsp, &w.job_id);
		mutex_unlock(&kai_lock);
		if (!ret)
			break;
		if (READ_ONCE(k->stop) != stop) {
			w.job_id = KFLOW_AI_WAI_STOPPED;
			break;
		}
	}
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

static void kai_trace(unsigned int nr, unsigned int cmd, void __user *argp)
{
	u32 w[64];
	unsigned int i, n = _IOC_SIZE(cmd) / 4;
	char line[600];
	int at = 0;

	if (!n || n > ARRAY_SIZE(w) || copy_from_user(w, argp, n * 4))
		return;
	for (i = 0; i < n && at < (int)sizeof(line) - 12; i++)
		at += scnprintf(line + at, sizeof(line) - at, " %x", w[i]);
	pr_info("kflow_ai: T %u:%s\n", nr, line);
}

/* every network closed, its waiters out (NET_UNINIT / NET_RESET / CORE_UNINIT) */
static void kai_close_all(void)
{
	unsigned int i;

	for (i = 0; i < KFLOW_AI_NET_MAX; i++) {
		kai_knet_stop(&kai_knets[i]);
		kai_knet_free_list(&kai_knets[i]);
		kai_knet_unmap(&kai_knets[i]);
	}
}

static long kai_job_cmd(unsigned int cmd, void __user *argp)
{
	VENDOR_AIS_FLOW_JOB_INFO j;
	struct kai_knet *k;
	long ret = 0;

	KAI_IN(j);
	k = kai_knet(j.proc_id);
	/* every job command names a network: refuse one outside them */
	if (!k)
		return -EINVAL;
	switch (cmd) {
	case VENDOR_AIS_FLOW_IOC_SET_JOB:
	case VENDOR_AIS_FLOW_IOC_SET_JOB2:
	case VENDOR_AIS_FLOW_IOC_SET_JOB3:
		if (!kai_job_ok(&kai, j.proc_id, j.job_id) || !k->has_list ||
		    kai_graph_set(&k->g, j.job_id, kai_knet_layer_of(k, j.info), j.engine_id,
				  j.engine_op))
			pr_err("kflow_ai: proc[%u] SET_JOB, invalid job_id=%u\n", j.proc_id, j.job_id);
		break;
	case VENDOR_AIS_FLOW_IOC_CLR_JOB:
	case VENDOR_AIS_FLOW_IOC_CLR_JOB3:
		if (k->has_list)
			kai_graph_clr(&k->g, j.job_id);
		break;
	case VENDOR_AIS_FLOW_IOC_BIND_JOB:
		if (!k->has_list || kai_graph_bind(&k->g, j.job_id, j.info))
			pr_err("kflow_ai: proc[%u] BIND_JOB %u -> %u refused\n", j.proc_id,
			       j.job_id, j.info);
		break;
	case VENDOR_AIS_FLOW_IOC_UNBIND_JOB: {
		/* the vendor's kflow_ai_core_sum_job: source and dest jobs */
		kai_u32 i, src = 0, dst = 0;

		for (i = 0; k->has_list && i < k->g.max_jobs; i++) {
			kai_u32 b, par = 0, chi = 0;

			if (!k->g.job[i].set)
				continue;
			for (b = 0; b < k->g.nbind; b++) {
				par += k->g.bind_to[b] == i;
				chi += k->g.bind_from[b] == i;
			}
			src += !par;
			dst += !chi;
		}
		j.info = src;
		j.info2 = dst;
		/* the vendor copies a JOBLIST_INFO's worth back */
		return copy_to_user(argp, &j, sizeof(VENDOR_AIS_FLOW_JOBLIST_INFO)) ? -EFAULT : 0;
	}
	case VENDOR_AIS_FLOW_IOC_LOCK_JOB:
	case VENDOR_AIS_FLOW_IOC_UNLOCK_JOB:
		kai_lock_job(&kai, &j);
		break;
	case VENDOR_AIS_FLOW_IOC_PUSH_JOB:
		if (j.job_id == KFLOW_AI_JOB_BEGIN || j.job_id == KFLOW_AI_JOB_END) {
			kai.net[j.proc_id].pushing = j.job_id == KFLOW_AI_JOB_BEGIN;
			break;
		}
		if (j.job_id >= 0xf0000000)
			break;
		if (!kai_job_ok(&kai, j.proc_id, j.job_id) || kai_knet_push(k, j.job_id)) {
			j.wait_ms = -1;		/* the vendor's answer for a job it does not know */
			pr_err_ratelimited("kflow_ai: proc[%u] PUSH_JOB %u refused\n", j.proc_id,
					   j.job_id);
		} else {
			j.wait_ms = 0;
		}
		break;
	default:
		break;
	}
	ret = KAI_OUT(j);
	return ret;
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
	if (kflow_ai_debug >= 2)
		kai_trace(nr, cmd, argp);

	/* the waits: no lock held */
	switch (cmd) {
	case VENDOR_AIS_FLOW_IOC_PULL_JOB:
		return kai_pull(argp);
	case KFLOW_AI_IOC_CMD_OUT_WAI:
		return kai_cmd_wait(argp);
	case VENDOR_AIS_FLOW_IOC_WAI_CPU:
	case VENDOR_AIS_FLOW_IOC_WAI_DSP:
		return kai_cpu_wait(argp, cmd == VENDOR_AIS_FLOW_IOC_WAI_DSP ? KAI_SW_DSP : KAI_SW_CPU);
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
	case VENDOR_AIS_FLOW_IOC_SIG_CPU:
	case VENDOR_AIS_FLOW_IOC_SIG_DSP: {
		/* under kai_lock: not while the job list or the buffers change */
		VENDOR_AIS_FLOW_CPU_WAI s;
		struct kai_knet *k;
		int dsp = cmd == VENDOR_AIS_FLOW_IOC_SIG_DSP;

		if (copy_from_user(&s, argp, sizeof(s))) {
			ret = -EFAULT;
			break;
		}
		k = kai_knet(s.proc_id);
		if (k && kai_knet_cpu_sig(k, dsp, s.job_id))
			pr_err_ratelimited("kflow_ai: proc[%u] SIG_%s, invalid job_id=%u\n",
					   s.proc_id, dsp ? "DSP" : "CPU", s.job_id);
		break;
	}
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

		if (copy_from_user(&id, argp, sizeof(id))) {
			ret = -EFAULT;
			break;
		}
		/*
		 * Init, uninit and reset are for all networks (the id is not
		 * read); nvt_ai_init_net answers the networks supported, which
		 * libvendor_ai checks.
		 */
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_INIT) {
			kai_get_num(&kai, &id);
			kai_net_init(&kai);
		}
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_UNINIT || cmd == VENDOR_AIS_FLOW_IOC_NET_RESET) {
			kai_close_all();
			kai_net_uninit(&kai);
		}
		if (cmd == VENDOR_AIS_FLOW_IOC_NET_RESET || cmd == VENDOR_AIS_FLOW_IOC_NET_INIT)
			ret = KAI_OUT(id);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_REMAP_ADDR:
	case VENDOR_AIS_FLOW_IOC_UNMAP_ADDR:
	case VENDOR_AIS_FLOW_IOC_PARS_MODEL:
	case VENDOR_AIS_FLOW_IOC_UNPARS_MODEL: {
		VENDOR_AIS_FLOW_MAP_MEM_INFO m;
		struct kai_knet *k;

		if (copy_from_user(&m, argp, sizeof(m))) {
			ret = -EFAULT;
			break;
		}
		k = kai_knet(m.net_id);
		if (!k) {
			ret = -EINVAL;
			break;
		}
		if (cmd == VENDOR_AIS_FLOW_IOC_REMAP_ADDR) {
			kai_map(&kai, &m);
			if (kai_knet_map(k, &m.parm))
				pr_err("kflow_ai: proc[%u] REMAP_ADDR: cannot map parm 0x%x+0x%x model 0x%x buff 0x%x+0x%x kerl 0x%x+0x%x\n",
				       m.net_id, m.parm.user_parm.pa, m.parm.user_parm.size,
				       m.parm.user_model.pa, m.parm.user_buff.pa, m.parm.user_buff.size,
				       m.parm.kerl_parm.pa, m.parm.kerl_parm.size);
			ret = KAI_OUT(m);
		} else if (cmd == VENDOR_AIS_FLOW_IOC_UNMAP_ADDR) {
			kai_knet_stop(k);
			kai_knet_unmap(k);
			kai_unmap(&kai, m.net_id);
		} else if (cmd == VENDOR_AIS_FLOW_IOC_PARS_MODEL) {
			kai_knet_abort(k);
			kai.net[m.net_id].parsed = !kai_knet_parse(k);
		} else {
			kai_knet_abort(k);
			k->parsed = 0;
			kai.net[m.net_id].parsed = 0;
		}
		break;
	}
	case VENDOR_AIS_FLOW_IOC_INPUT_INIT:
	case VENDOR_AIS_FLOW_IOC_INPUT_UNINIT: {
		/* VENDOR_AIS_FLOW_PROC_INPUT_INFO: net_addr, NN_DATA imem[8], net_id, proc_idx */
		u8 in[VENDOR_AIS_FLOW_PROC_INPUT_SIZE];
		struct kai_knet *k;

		if (copy_from_user(in, argp, sizeof(in))) {
			ret = -EFAULT;
			break;
		}
		k = kai_knet(kai_rd32(in + 4 + KAI_IMEM_MAX * KAI_NN_DATA_SIZE));
		if (!k) {
			ret = -EINVAL;
			break;
		}
		if (kai_knet_input(k, in + 4, cmd == VENDOR_AIS_FLOW_IOC_INPUT_INIT))
			pr_err_ratelimited("kflow_ai: proc[%u] input %s refused\n", k->id,
					   cmd == VENDOR_AIS_FLOW_IOC_INPUT_INIT ? "init" : "uninit");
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
	case VENDOR_AIS_FLOW_IOC_CORE_UNINIT: {
		unsigned int i;

		for (i = 0; i < KFLOW_AI_NET_MAX; i++) {
			kai_knet_stop(&kai_knets[i]);
			kai_knet_abort(&kai_knets[i]);
		}
		if (cmd == VENDOR_AIS_FLOW_IOC_CORE_RESET)
			for (i = 0; i < KDRV_AI_ENG_CNN2; i++)
				kdrv_ai_engine_reset(i);
		kai_core_uninit(&kai);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_NEW_JOBLIST:
	case VENDOR_AIS_FLOW_IOC_DEL_JOBLIST:
	case VENDOR_AIS_FLOW_IOC_DUMP_JOBLIST: {
		VENDOR_AIS_FLOW_JOBLIST_INFO l;
		struct kai_knet *k;

		if (copy_from_user(&l, argp, sizeof(l))) {
			ret = -EFAULT;
			break;
		}
		k = kai_knet(l.proc_id);
		if (k && cmd == VENDOR_AIS_FLOW_IOC_NEW_JOBLIST) {
			if (kai_new_joblist(&kai, &l) ||
			    kai_knet_new_list(k, l.max_job_cnt, l.bind_cnt))
				pr_err("kflow_ai: proc[%u] NEW_JOBLIST of %u jobs refused\n",
				       l.proc_id, l.max_job_cnt);
		} else if (k && cmd == VENDOR_AIS_FLOW_IOC_DEL_JOBLIST) {
			kai_knet_stop(k);
			kai_knet_free_list(k);
			kai_del_joblist(&kai, &l);
		}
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
	case VENDOR_AIS_FLOW_IOC_PUSH_JOB:
		ret = kai_job_cmd(cmd, argp);
		break;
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
		kai_u32 size = 0;	/* no FC command buffer: the models' FC layers are LL ones */

		ret = KAI_OUT(size);
		break;
	}
	case VENDOR_AIS_FLOW_IOC_UPDATE_PARM: {
		VENDOR_AIS_FLOW_UPDATE_INFO u;
		struct kai_knet *k;
		int err;

		if (copy_from_user(&u, argp, sizeof(u))) {
			ret = -EFAULT;
			break;
		}
		k = kai_knet(u.net_id);
		if (!k) {
			ret = -EINVAL;
			break;
		}
		err = kai_knet_update(k, u.layer);
		if (err)
			pr_err_ratelimited("kflow_ai: proc[%u] layer %u update refused: %d\n",
					   k->id, u.layer, err);
		break;
	}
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
		/* the App does not use these (its layers are all link-list ones) */
		if (nr < ARRAY_SIZE(kai_unknown_seen) && !kai_unknown_seen[nr]) {
			kai_unknown_seen[nr] = true;
			pr_info("kflow_ai: ioctl %u accepted, nothing to do\n", nr);
		}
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
	return ret;
}

#ifdef CONFIG_COMPAT
/*
 * 32-bit user space on an AArch64 kernel (an AArch32 libvendor_ai): the
 * same commands and layouts -- every field is a 32-bit word -- with the
 * pointer argument widened.
 */
static long kai_ioctl_compat(struct file *file, unsigned int cmd, unsigned long arg)
{
	return kai_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations kai_fops = {
	.owner		= THIS_MODULE,
	.open		= kai_open,
	.release	= kai_release,
	.unlocked_ioctl	= kai_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= kai_ioctl_compat,
#endif
};

/* ---- /proc/kflow_ai_net ---- */

static int kai_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	mutex_lock(&kai_lock);
	seq_printf(m, "open_kflow_ai %s (ABI of kflow_ai %s), libvendor_ai %08x %s\n",
		   KFLOW_AI_IMPL_VERSION, KFLOW_AI_IMPL_VERSION, kai.lib.vendor_ai_version,
		   kai.lib.vendor_ai_impl_version);
	seq_printf(m, "engines: CNN %s, NUE %s, NUE2 %s (open_kdrv_ai)\n",
		   kdrv_ai_eng_present(KDRV_AI_ENG_CNN) ? "on" : "absent",
		   kdrv_ai_eng_present(KDRV_AI_ENG_NUE) ? "on" : "absent",
		   kdrv_ai_eng_present(KDRV_AI_ENG_NUE2) ? "on" : "absent");
	seq_printf(m, "core: %s, nue2 %u cnn %u nue %u; mem info 0x%x; networks: %s\n",
		   kai.core_inited ? "on" : "off", (kai.core_info >> 16) & 0xff,
		   (kai.core_info >> 8) & 0xff, kai.core_info & 0xff, kai.mem_info,
		   kai.net_inited ? "init" : "not init");
	seq_puts(m, "net map parse layers jobs/max binds dest runs ok failed lists last_ms engine_ms updates state  model pa+size\n");
	for (i = 0; i < KFLOW_AI_NET_MAX; i++) {
		struct kai_knet *k = &kai_knets[i];

		if (!k->mapped && !k->has_list && !k->g.runs)
			continue;
		seq_printf(m, "%3u %3u %5u %6u %4u/%-4u %5u %4u %4u %4llu %6llu %5llu %7llu %9llu %7llu %-6s 0x%08x+%u%s\n",
			   i, k->mapped, k->parsed, k->layers, k->g.nset, k->g.max_jobs, k->g.nbind,
			   k->g.ndest, k->g.runs, k->oks, k->fails, k->submitted,
			   div_u64(k->run_ns, 1000000), div_u64(k->engine_ns, 1000000), k->updates,
			   k->g.running ? "run" : k->result_ready ? "done" : "idle",
			   k->map.user_model.pa, k->map.user_model.size,
			   k->mem.physical ? " (mapped by the user library)" : "");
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
	kai_knet_init_all();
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
	pr_info("kflow_ai %s (open): /dev/%s, %u networks on CNN / NUE / NUE2 (open_kdrv_ai)\n",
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

	kai_close_all();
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
MODULE_DESCRIPTION("AI network flow (/dev/kflow_ai_net) on the NA51103 engines");
MODULE_VERSION(KFLOW_AI_IMPL_VERSION);
