// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd on NA51068: the NA51068 user ABI in front of the shared
 * /dev/vpd handler. Each ioctl whose structure differs from NA51103's is
 * converted (vpd68_conv.c) into a kernel buffer in NA51103 layout, run
 * through the shared handler on that buffer (vpd_kernel_ioctl(): no
 * address limit is raised) and converted back; the rest passes straight
 * through. Pointers inside the structures (bitstreams, pictures) are the
 * caller's user memory, which the handler checks and copies under the
 * caller's own limit. See vpd/README.md for the list.
 */
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/printk.h>
#include <linux/bitops.h>
#include <kwrap/cpu.h>
#include <nvt_drv_sys.h>
#include <linux/module.h>
#include <linux/math64.h>
#include "../../na51103/vpd/vpd_int.h"
#include <kflow_common/vpd68.h>

long vpd103_ioctl(struct file *file, unsigned int cmd, unsigned long arg);

#define VPD68_MAX_MULTI		256	/* as the shared handler */
#define VPD68_VPE_GROUP		16
#define VPD68_GRAPH_MAX		0x1000000
#define VPD68_UPDATE_MAX	(sizeof(vpd_update_entity_t) + 8192)

/* the shared handler on a converted structure (and its converted array) */
static long kcall(struct file *f, unsigned int cmd, void *k, void *array)
{
	return vpd_kernel_ioctl(f, cmd, k, array);
}

#define UARG(a)	((void __user *)(a))

/* ---- user triggers ---- */

#define TRIGGER(name, t68, t103, cmd103, to)				\
static long name(struct file *f, unsigned long arg)			\
{									\
	t68 s;								\
	t103 *d;							\
	long r;								\
									\
	if (copy_from_user(&s, UARG(arg), sizeof(s)))			\
		return -EFAULT;						\
	d = kmalloc(sizeof(*d), GFP_KERNEL);				\
	if (!d)								\
		return -ENOMEM;						\
	to(&s, d);							\
	r = kcall(f, cmd103, d, NULL);					\
	kfree(d);							\
	return r;							\
}

TRIGGER(trig_capture, usr68_proc_trigger_capture_t, usr_proc_trigger_capture_t,
	USR_PROC_TRIGGER_CAPTURE, usr68_to_capture)
TRIGGER(trig_osg, usr68_proc_trigger_osg_t, usr_proc_trigger_osg_t,
	USR_PROC_TRIGGER_OSG, usr68_to_osg)
TRIGGER(trig_lcd, usr68_proc_trigger_lcd_t, usr_proc_trigger_lcd_t,
	USR_PROC_TRIGGER_LCD, usr68_to_lcd)
TRIGGER(trig_au_grab, usr68_proc_trigger_au_grab_t, usr_proc_trigger_au_grab_t,
	USR_PROC_TRIGGER_AU_GRAB, usr68_to_au_grab)
TRIGGER(trig_au_render, usr68_proc_trigger_au_render_t, usr_proc_trigger_au_render_t,
	USR_PROC_TRIGGER_AU_RENDER, usr68_to_au_render)

static long trig_decode(struct file *f, unsigned long arg)
{
	usr68_proc_trigger_decode_t *s;
	usr_proc_trigger_decode_t *d;
	long r = -ENOMEM;

	s = kmalloc(sizeof(*s), GFP_KERNEL);
	d = kmalloc(sizeof(*d), GFP_KERNEL);
	if (!s || !d)
		goto out;
	r = -EFAULT;
	if (copy_from_user(s, UARG(arg), sizeof(*s)))
		goto out;
	usr68_to_decode(s, d);
	r = kcall(f, USR_PROC_TRIGGER_DECODE, d, NULL);
	usr68_from_decode(d, s);
	if (copy_to_user(UARG(arg), s, sizeof(*s)))
		r = -EFAULT;
out:
	kfree(d);
	kfree(s);
	return r;
}

static long trig_encode(struct file *f, unsigned long arg)
{
	usr68_proc_trigger_adv_encode_t *s;
	usr_proc_trigger_adv_encode_t *d;
	long r = -ENOMEM;

	s = kmalloc(sizeof(*s), GFP_KERNEL);
	d = kmalloc(sizeof(*d), GFP_KERNEL);
	if (!s || !d)
		goto out;
	r = -EFAULT;
	if (copy_from_user(s, UARG(arg), sizeof(*s)))
		goto out;
	usr68_to_encode(s, d);
	r = kcall(f, USR_PROC_TRIGGER_ADV_ENCODE, d, NULL);
	usr68_from_encode(d, s);
	if (copy_to_user(UARG(arg), s, sizeof(*s)))
		r = -EFAULT;
out:
	kfree(d);
	kfree(s);
	return r;
}

/*
 * A vpe job group: the trigger and the ones its p_next chain names (at most
 * vpe_num of them for PUSH_LIST), converted into one kernel array chained
 * in order (the shared handler reads it in place).
 */
static_assert(VPD68_VPE_GROUP == VPD_MAX_VPE_GROUP, "the shared handler's group size");
static long trig_vpe(struct file *f, unsigned long arg, int push_list)
{
	usr68_proc_trigger_vpe_t *s;
	usr_proc_trigger_vpe_t *d;
	unsigned long src = arg;
	int n = 0, i;
	long r = -ENOMEM;

	s = kmalloc(sizeof(*s), GFP_KERNEL);
	d = kcalloc(VPD68_VPE_GROUP, sizeof(*d), GFP_KERNEL);
	if (!s || !d)
		goto out;
	do {
		if (copy_from_user(s, UARG(src), sizeof(*s))) {
			r = -EFAULT;
			goto out;
		}
		usr68_to_vpe(s, &d[n]);
		src = s->p_next;
		n++;
	} while (src && n < VPD68_VPE_GROUP && (!push_list || n < (int)d[0].vpe_num));
	for (i = 0; i < n; i++)
		d[i].p_next = i + 1 < n ? (unsigned int)(unsigned long)&d[i + 1] : 0;
	r = kcall(f, push_list ? USR_PROC_PUSH_LIST_VPE : USR_PROC_TRIGGER_VPE, d, NULL);
out:
	kfree(d);
	kfree(s);
	return r;
}

/* ---- results: queue_handle and wait_ms in, the rest out ---- */

#define RECV(name, t68, t103, cmd103, from)				\
static long name(struct file *f, unsigned long arg)			\
{									\
	t68 s;								\
	t103 d;								\
	long r;								\
									\
	if (copy_from_user(&s, UARG(arg), sizeof(s)))			\
		return -EFAULT;						\
	memset(&d, 0, sizeof(d));					\
	d.queue_handle = s.queue_handle;				\
	d.wait_ms = s.wait_ms;						\
	d.fd = s.fd;							\
	r = kcall(f, cmd103, &d, NULL);					\
	from(&d, &s);							\
	if (copy_to_user(UARG(arg), &s, sizeof(s)))			\
		return -EFAULT;						\
	return r;							\
}

RECV(recv_vpe, usr68_proc_vpe_cb_info_t, usr_proc_vpe_cb_info_t,
     USR_PROC_RECV_DATA_VPE, usr68_from_vpe_cb)
RECV(recv_dec, usr68_proc_dec_cb_info_t, usr_proc_dec_cb_info_t,
     USR_PROC_RECV_DATA_DEC, usr68_from_dec_cb)
RECV(recv_enc, usr68_proc_adv_enc_cb_info_t, usr_proc_adv_enc_cb_info_t,
     USR_PROC_RECV_DATA_ADV_ENC, usr68_from_enc_cb)
RECV(recv_lcd, usr68_proc_lcd_cb_info_t, usr_proc_lcd_cb_info_t,
     USR_PROC_RECV_DATA_LCD, usr68_from_lcd_cb)
RECV(recv_osg, usr68_proc_osg_cb_info_t, usr_proc_osg_cb_info_t,
     USR_PROC_RECV_DATA_OSG, usr68_from_osg_cb)

/* ---- graphs ---- */

static long set_graph(struct file *f, unsigned long arg)
{
	vpd_graph_t h;
	void *in = NULL, *out = NULL;
	unsigned int *work = NULL;
	int len;
	long r;

	if (copy_from_user(&h, UARG(arg), sizeof(h)))
		return -EFAULT;
	if (h.len < (int)sizeof(h) || h.len > VPD68_GRAPH_MAX)
		return -EINVAL;
	in = kvmalloc(h.len, GFP_KERNEL);
	work = kvmalloc(VPD68_GRAPH_WORK_WORDS * sizeof(*work), GFP_KERNEL);
	r = -ENOMEM;
	if (!in || !work)
		goto out;
	r = -EFAULT;
	if (copy_from_user(in, UARG(arg), h.len))
		goto out;
	r = -EINVAL;
	len = vpd68_graph_out_len(in, h.len, work);
	if (len < 0 || len > VPD68_GRAPH_MAX)
		goto out;
	r = -ENOMEM;
	out = kvmalloc(len, GFP_KERNEL);
	if (!out)
		goto out;
	r = -EINVAL;
	if (vpd68_to_graph(in, h.len, out, len, work) < 0)
		goto out;
	r = kcall(f, VPD_SET_GRAPH, out, NULL);
	if (!r && put_user(((vpd_graph_t *)out)->id,
			   (int __user *)((char __user *)UARG(arg) + offsetof(vpd_graph_t, id))))
		r = -EFAULT;
out:
	kvfree(work);
	kvfree(out);
	kvfree(in);
	return r;
}

/*
 * The SDK's layout (the channel last) into NA51103's. The shared handler
 * copies the picture from in_buf, the caller's user memory; a picture
 * that is not user memory is refused here first (EFAULT, before the
 * handler's display checks).
 */
static long clear_window(struct file *f, unsigned long arg)
{
	vpd68_clr_win_t s;
	vpd_clr_win_t d;
	unsigned int size;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	vpd68_to_clr_win(&s, &d);
	size = vpd_clrwin_size(d.in_fmt, d.in_width > 0 ? d.in_width & ~1 : 0,
			       d.in_height > 0 ? d.in_height & ~1 : 0);
	if (size && !vpd_user_ok(d.in_buf, size))
		return -EFAULT;
	return kcall(f, VPD_CLEAR_WINDOW, &d, NULL);
}

static long update_entity(struct file *f, unsigned long arg)
{
	vpd_update_entity_t *u, *v = NULL;
	int len, s68, s;
	long r;

	if (get_user(len, (int __user *)((char __user *)UARG(arg) +
					  offsetof(vpd_update_entity_t, len))))
		return -EFAULT;
	if (len < (int)sizeof(*u) || len > (int)VPD68_UPDATE_MAX)
		return -EINVAL;
	u = kmalloc(len, GFP_KERNEL);
	if (!u)
		return -ENOMEM;
	r = -EFAULT;
	if (copy_from_user(u, UARG(arg), len))
		goto out;
	vpd68_to_update_head(u);
	s68 = vpd68_entity_data_size(u->entity.type);
	s = vpd_entity_data_size(u->entity.type);
	if (s68 == s || s68 < 0 || s < 0) {
		r = kcall(f, VPD_UPDATE_ENTITY_SETTING, u, NULL);
		goto out;
	}
	r = -EINVAL;
	if (u->entity_offs < offsetof(vpd_update_entity_t, entity_offs) ||
	    u->entity_offs > (unsigned int)len || s68 > len - (int)u->entity_offs)
		goto out;
	r = -ENOMEM;
	v = kzalloc(sizeof(*v) + s, GFP_KERNEL);
	if (!v)
		goto out;
	memcpy(v, u, sizeof(*v));
	vpd68_to_entity_data(u->entity.type, (char *)u + u->entity_offs, v + 1);
	v->entity_offs = sizeof(*v);
	v->len = sizeof(*v) + s;
	r = kcall(f, VPD_UPDATE_ENTITY_SETTING, v, NULL);
out:
	kfree(v);
	kfree(u);
	return r;
}

/* ---- system information, pools ---- */

static DEFINE_MUTEX(info_lock);
static unsigned char *sys_info68;	/* the whole NA51068 block, as last set */

/*
 * The audio part from open_kflow_audio's /proc/audio/au_info, as the
 * vendor's slvsys_init() at load and on VPD_ENV_UPDATE (the HDAL's
 * pif_env_update()): libhdal's audio capture and output count their
 * ports there ("audiocap port is not enough" with the part left zero).
 */
static void sys_info68_audio(void)
{
	struct file *f = filp_open("/proc/audio/au_info", O_RDONLY, 0);
	loff_t pos = 0;
	ssize_t n = -ENOENT;
	char *buf;

	buf = kmalloc(PAGE_SIZE, GFP_KERNEL);
	if (buf && !IS_ERR(f))
		n = kernel_read(f, buf, PAGE_SIZE - 1, &pos);
	if (!IS_ERR(f))
		filp_close(f, NULL);
	if (buf) {
		buf[n > 0 ? n : 0] = 0;
		vpd68_au_info_build(sys_info68, buf);	/* all unused without the file */
	}
	kfree(buf);
}

static long platform_info(struct file *f, unsigned int cmd, unsigned long arg)
{
	vpd_sys_info_t *k;
	long r;

	k = vzalloc(sizeof(*k));
	if (!k)
		return -ENOMEM;
	mutex_lock(&info_lock);
	r = -ENOMEM;
	if (!sys_info68) {
		sys_info68 = vzalloc(VPD68_SYS_INFO_SIZE);
		if (sys_info68)
			sys_info68_audio();
	}
	if (!sys_info68)
		goto out;
	if (cmd == VPD68_UPDATE_PLATFORM_INFO) {
		r = -EFAULT;
		if (copy_from_user(sys_info68, UARG(arg), VPD68_SYS_INFO_SIZE))
			goto out;
		/*
		 * the shared part as is; NA51103's own tail (its audio records,
		 * smaller than NA51068's) stays as it is: NA51068's are kept
		 * here, in sys_info68
		 */
		r = kcall(f, VPD_GET_PLATFORM_INFO, k, NULL);
		if (r)
			goto out;
		memcpy(k, sys_info68, VPD68_SYS_INFO_SHARED);
		memcpy(k->rest + sizeof(k->rest) - VPD68_SYS_INFO_TAIL,
		       sys_info68 + VPD68_SYS_INFO_TAIL_OFF, VPD68_SYS_INFO_TAIL);
		r = kcall(f, VPD_UPDATE_PLATFORM_INFO, k, NULL);
	} else {
		r = kcall(f, VPD_GET_PLATFORM_INFO, k, NULL);
		memcpy(sys_info68, k, VPD68_SYS_INFO_SHARED);
		/* the common tail: chip_num and the rest NA51103's vpd keeps */
		memcpy(sys_info68 + VPD68_SYS_INFO_TAIL_OFF,
		       k->rest + sizeof(k->rest) - VPD68_SYS_INFO_TAIL, VPD68_SYS_INFO_TAIL);
		if (copy_to_user(UARG(arg), sys_info68, VPD68_SYS_INFO_SIZE))
			r = -EFAULT;
	}
out:
	mutex_unlock(&info_lock);
	vfree(k);
	return r;
}

static long env_update(struct file *f, unsigned long arg)
{
	long r = vpd103_ioctl(f, VPD_ENV_UPDATE, arg);	/* the chip and display parts */

	mutex_lock(&info_lock);
	if (!sys_info68)
		sys_info68 = vzalloc(VPD68_SYS_INFO_SIZE);
	if (sys_info68)
		sys_info68_audio();
	mutex_unlock(&info_lock);
	return r;
}

static long sys_spec(struct file *f, unsigned long arg)
{
	vpd_sys_spec_info_t k;
	vpd68_sys_spec_info_t s;
	long r;

	memset(&k, 0, sizeof(k));
	r = kcall(f, VPD_GET_SYS_SPEC_INFO, &k, NULL);
	vpd68_from_spec_info(&k, &s);
	if (copy_to_user(UARG(arg), &s, sizeof(s)))
		return -EFAULT;
	return r;
}

static long set_mem_init68(struct file *f, unsigned long arg)
{
	vpd68_mem_init_t *s;
	vpd_mem_init_t *d;
	long r = -ENOMEM;
	int i;

	s = vmalloc(sizeof(*s));
	d = vzalloc(sizeof(*d));
	if (!s || !d)
		goto out;
	r = -EFAULT;
	if (copy_from_user(s, UARG(arg), sizeof(*s)))
		goto out;
	for (i = 0; i < VPD_MAX_POOL_NUM; i++)
		vpd68_to_pool_info(&s->pool_info[i], &d->pool_info[i]);
	r = kcall(f, VPD_SET_MEM_INIT, d, NULL);
out:
	vfree(d);
	vfree(s);
	return r;
}

/* the SDK's libhdal (NT9832x v1.02.024): its 44-byte entries */
static long set_mem_init_sdk(struct file *f, unsigned long arg)
{
	vpd68_sdk_mem_init_t *s;
	vpd_mem_init_t *d;
	long r = -ENOMEM;
	int i;

	s = vmalloc(sizeof(*s));
	d = vzalloc(sizeof(*d));
	if (!s || !d)
		goto out;
	r = -EFAULT;
	if (copy_from_user(s, UARG(arg), sizeof(*s)))
		goto out;
	for (i = 0; i < VPD_MAX_POOL_NUM; i++)
		vpd68_sdk_to_pool_info(&s->pool_info[i], &d->pool_info[i]);
	r = kcall(f, VPD_SET_MEM_INIT, d, NULL);
out:
	vfree(d);
	vfree(s);
	return r;
}

static long pool_info_sdk(struct file *f, unsigned long arg)
{
	vpd68_sdk_pool_size_info_t s;
	vpd_pool_size_info_t d;
	long r;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	vpd68_sdk_to_pool_info(&s, &d);
	r = kcall(f, VPD_GET_POOL_INFO, &d, NULL);
	vpd68_sdk_from_pool_info(&d, &s);
	if (copy_to_user(UARG(arg), &s, sizeof(s)))
		return -EFAULT;
	return r;
}

static long pool_info(struct file *f, unsigned long arg)
{
	vpd68_pool_size_info_t s;
	vpd_pool_size_info_t d;
	long r;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	vpd68_to_pool_info(&s, &d);
	r = kcall(f, VPD_GET_POOL_INFO, &d, NULL);
	vpd68_from_pool_info(&d, &s);
	if (copy_to_user(UARG(arg), &s, sizeof(s)))
		return -EFAULT;
	return r;
}

/* ---- datain / dataout ---- */

static long poll68(struct file *f, unsigned long arg)
{
	vpd_poll_t p;
	vpd68_poll_obj_t *s = NULL;
	vpd_poll_obj_t *d = NULL;
	unsigned int user, i;
	long r;

	if (copy_from_user(&p, UARG(arg), sizeof(p)))
		return -1;
	if (!p.nr_poll || p.nr_poll > VPD68_MAX_MULTI)
		return -1;
	r = -1;
	s = kmalloc_array(p.nr_poll, sizeof(*s), GFP_KERNEL);
	d = kcalloc(p.nr_poll, sizeof(*d), GFP_KERNEL);
	if (!s || !d)
		goto out;
	user = p.poll_objs;
	if (copy_from_user(s, UARG(user), p.nr_poll * sizeof(*s)))
		goto out;
	for (i = 0; i < p.nr_poll; i++)
		vpd68_to_poll_obj(&s[i], &d[i]);
	p.poll_objs = 0;	/* the array goes alongside */
	r = kcall(f, VPD_POLL, &p, d);
	for (i = 0; i < p.nr_poll; i++)
		vpd68_from_poll_obj(&d[i], &s[i]);
	if (copy_to_user(UARG(user), s, p.nr_poll * sizeof(*s)))
		r = -1;
out:
	kfree(d);
	kfree(s);
	return r;
}

static long multi_dout(struct file *f, unsigned long arg)
{
	vpd_get_copy_multi_bs_t g;
	vpd68_multi_dout_t *s = NULL;
	vpd_multi_dout_t *d = NULL;
	unsigned int user, i;
	long r;

	if (copy_from_user(&g, UARG(arg), sizeof(g)))
		return -1;
	if (!g.nr_bs || g.nr_bs > VPD68_MAX_MULTI)
		return -1;
	r = -1;
	s = vmalloc(g.nr_bs * sizeof(*s));
	d = vzalloc(g.nr_bs * sizeof(*d));
	if (!s || !d)
		goto out;
	user = g.multi_bs;
	if (copy_from_user(s, UARG(user), g.nr_bs * sizeof(*s)))
		goto out;
	for (i = 0; i < g.nr_bs; i++) {
		memcpy(d[i].user_private, s[i].user_private, sizeof(s[i].user_private));
		vpd68_to_get_copy_dout(&s[i].dout, &d[i].dout);
	}
	g.multi_bs = 0;		/* the entries go alongside; their buffers are the caller's */
	r = kcall(f, VPD_GET_COPY_MULTI_DOUT, &g, d);
	for (i = 0; i < g.nr_bs; i++)
		vpd68_from_get_copy_dout(&d[i].dout, &s[i].dout);
	if (copy_to_user(UARG(user), s, g.nr_bs * sizeof(*s)))
		r = -1;
out:
	vfree(d);
	vfree(s);
	return r;
}

static long multi_din(struct file *f, unsigned long arg)
{
	vpd_put_copy_multi_bs_t p;
	vpd68_multi_din_t *s = NULL;
	vpd_multi_din_t *d = NULL;
	unsigned int user, i;
	long r;

	if (copy_from_user(&p, UARG(arg), sizeof(p)))
		return -1;
	if (!p.nr_bs || p.nr_bs > VPD68_MAX_MULTI)
		return -1;
	r = -1;
	s = vmalloc(p.nr_bs * sizeof(*s));
	d = vzalloc(p.nr_bs * sizeof(*d));
	if (!s || !d)
		goto out;
	user = p.multi_bs;
	if (copy_from_user(s, UARG(user), p.nr_bs * sizeof(*s)))
		goto out;
	for (i = 0; i < p.nr_bs; i++) {
		memcpy(d[i].user_private, s[i].user_private, sizeof(s[i].user_private));
		vpd68_to_put_copy_din(&s[i].din, &d[i].din);
	}
	p.multi_bs = 0;		/* the entries go alongside; their bitstreams are the caller's */
	r = kcall(f, VPD_PUT_COPY_MULTI_DIN, &p, d);
	for (i = 0; i < p.nr_bs; i++)
		vpd68_from_put_copy_din(&d[i].din, &s[i].din);
	if (copy_to_user(UARG(user), s, p.nr_bs * sizeof(*s)))
		r = -1;
out:
	vfree(d);
	vfree(s);
	return r;
}

/* ---- pulled buffers ---- */

static long vg_buffer(struct file *f, unsigned int cmd103, unsigned long arg)
{
	vpd68_vg_buffer_t s;
	vpd_vg_buffer_t d;
	long r;

	unsigned int fd, em;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	vpd68_to_vg_buffer(&s, &d);
	/*
	 * entity_fd is the entity's sn (the HDAL takes it from the graph or
	 * the platform information): the em fd it stands for, when a graph
	 * set one up; any other value (an fd VPD_ALLOC_USR_PROC_FD gave) as
	 * it is. A capture channel past 0 (engine 4, 8, ...) was waited for
	 * on an fd no job runs on (-15).
	 */
	fd = d.entity_fd;
	em = fd ? vpd_sn_em_fd(fd) : 0;
	if (em)
		d.entity_fd = em;
	r = kcall(f, cmd103, &d, NULL);
	d.entity_fd = fd;
	vpd68_from_vg_buffer(&d, &s);
	if (copy_to_user(UARG(arg), &s, sizeof(s)))
		return -EFAULT;
	return r;
}

static long pull_out(struct file *f, unsigned long arg)
{
	vpd68_pull_t *s;
	vpd_pull_t *d;
	long r = -1;

	s = kmalloc(sizeof(*s), GFP_KERNEL);
	d = kmalloc(sizeof(*d), GFP_KERNEL);
	if (!s || !d)
		goto out;
	if (copy_from_user(s, UARG(arg), sizeof(*s))) {
		r = 0;		/* as the shared handler */
		goto out;
	}
	vpd68_to_pull(s, d);
	r = kcall(f, VPD_PULL_OUT_BUFFER, d, NULL);
	vpd68_from_pull(d, s);
	if (copy_to_user(UARG(arg), s, sizeof(*s)))
		r = -1;
out:
	kfree(d);
	kfree(s);
	return r;
}

/* VPD_RELEASE_OUT_BUFFER: the vendor reads a 232-byte vpd_get_copy_dout_t */
static long release_out(struct file *f, unsigned long arg)
{
	vpd68_get_copy_dout_t s;
	vpd_get_copy_dout_t d;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	vpd68_to_get_copy_dout(&s, &d);
	return kcall(f, VPD_RELEASE_OUT_BUFFER, &d, NULL);
}

/* ---- NA51068 only ---- */

static long flush_by_cpu(struct file *f, unsigned long arg)
{
	vpd68_flush_data_by_cpu_t s;
	vpd_flush_data_t d;

	if (copy_from_user(&s, UARG(arg), sizeof(s)))
		return -EFAULT;
	/* the cache maintenance itself is the same on either CPU here */
	d.dir = s.dir;
	d.addr_va = s.addr_va;
	d.size = s.size;
	return kcall(f, VPD_FLUSH, &d, NULL);
}

static long accepted(unsigned int cmd)
{
	static unsigned long once[4];

	if (!test_and_set_bit(_IOC_NR(cmd) & 127, once))
		pr_info("vpd: ioctl %c %u accepted, not implemented\n", _IOC_TYPE(cmd), _IOC_NR(cmd));
	return 0;
}

long vpd68_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case USR68_PROC_TRIGGER_CAPTURE:	return trig_capture(f, arg);
	case USR68_PROC_TRIGGER_VPE:		return trig_vpe(f, arg, 0);
	case USR68_PROC_PUSH_LIST_VPE:		return trig_vpe(f, arg, 1);
	case USR68_PROC_TRIGGER_DECODE:		return trig_decode(f, arg);
	case USR68_PROC_TRIGGER_ADV_ENCODE:	return trig_encode(f, arg);
	case USR68_PROC_TRIGGER_OSG:		return trig_osg(f, arg);
	case USR68_PROC_TRIGGER_LCD:		return trig_lcd(f, arg);
	case USR68_PROC_TRIGGER_AU_GRAB:	return trig_au_grab(f, arg);
	case USR68_PROC_TRIGGER_AU_RENDER:	return trig_au_render(f, arg);
	case USR68_PROC_RECV_DATA_VPE:		return recv_vpe(f, arg);
	case USR68_PROC_RECV_DATA_DEC:		return recv_dec(f, arg);
	case USR68_PROC_RECV_DATA_ADV_ENC:	return recv_enc(f, arg);
	case USR68_PROC_RECV_DATA_LCD:		return recv_lcd(f, arg);
	case USR68_PROC_RECV_DATA_OSG:		return recv_osg(f, arg);
	case VPD_SET_GRAPH:			return set_graph(f, arg);
	case VPD_UPDATE_ENTITY_SETTING:		return update_entity(f, arg);
	case VPD_CLEAR_WINDOW:			return clear_window(f, arg);
	case VPD68_GET_PLATFORM_INFO:
	case VPD68_UPDATE_PLATFORM_INFO:	return platform_info(f, cmd, arg);
	case VPD68_GET_SYS_SPEC_INFO:		return sys_spec(f, arg);
	case VPD_ENV_UPDATE:			return env_update(f, arg);
	case VPD68_SET_MEM_INIT:		return set_mem_init68(f, arg);
	case VPD68_GET_POOL_INFO:		return pool_info(f, arg);
	case VPD68_SDK_SET_MEM_INIT:		return set_mem_init_sdk(f, arg);
	case VPD68_SDK_GET_POOL_INFO:		return pool_info_sdk(f, arg);
	case VPD68_CLEAR_ALL_BLK:		return vpd103_ioctl(f, VPD_CLEAR_ALL_BLK, arg);
	case VPD_POLL:				return poll68(f, arg);
	case VPD_GET_COPY_MULTI_DOUT:		return multi_dout(f, arg);
	case VPD_PUT_COPY_MULTI_DIN:		return multi_din(f, arg);
	case VPD68_GET_VG_BUFFER:		return vg_buffer(f, VPD_GET_VG_BUFFER, arg);
	case VPD68_RELEASE_VG_BUFFER:		return vg_buffer(f, VPD_RELEASE_VG_BUFFER, arg);
	case VPD68_PULL_OUT_BUFFER:		return pull_out(f, arg);
	case VPD68_RELEASE_OUT_BUFFER:		return release_out(f, arg);
	case VPD68_FLUSH_BY_CPU:		return flush_by_cpu(f, arg);
	case VPD_GET_JIFFIES_U64: {
		/* NA51068's vpd answers with nvt_jiffies in ms (64 bits) */
		u64 v = get_nvt_jiffies_u64();

		return copy_to_user(UARG(arg), &v, sizeof(v)) ? -EFAULT : 0;
	}
	case VPD68_ADJUST_TIMESTAMP:
	case VPD68_SET_USR_ENV_SETTING:
	case VPD68_ADJUST_CVBS_VISION:		return accepted(cmd);
	}
	return vpd103_ioctl(f, cmd, arg);
}

/*
 * NA51068's vpd exports vplib_get_timeval(): the current time on the
 * nvt_jiffies (ms) clock that vplib_timeval_to_jiffies() maps back.
 */
void vplib_get_timeval(vplibTimeval_t *tv)
{
	u64 ms = get_nvt_jiffies_u64();

	tv->tv_sec = (unsigned int)div_u64(ms, 1000);
	tv->tv_usec = (unsigned int)(ms - (u64)tv->tv_sec * 1000) * 1000;
}
EXPORT_SYMBOL(vplib_get_timeval);
