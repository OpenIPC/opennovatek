// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: the USR_PROC_* ioctls. A trigger goes to open_usr_proc's
 * usr_trigger_*(); with a queue handle its result is put on that queue by
 * the callback and fetched with the matching USR_PROC_RECV_DATA_*.
 */
#include <linux/delay.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <kwrap/cpu.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <kflow_common/usr.h>
#include "vpd_int.h"

#define VPD_MAX_VPE_GROUP	16

/* what a callback needs to put the result */
struct vpd_cb_ctx {
	void *queue;
	int type;		/* VPD_CB_* */
	unsigned long user_data;
	int put;		/* 0: count the job done without a result */
};

/* a queue item: usr_proc's cb_info, then the user's p_user_data */
struct vpd_cb_item {
	unsigned long user_data;
	unsigned char info[];
};

/* runs from em's completion (may be atomic) */
static int vpd_usr_callback(void *cb_info, void *user_data)
{
	struct vpd_cb_ctx *c = user_data;
	struct vpd_cb_item *it;
	int size;

	if (!c)
		return 0;
	if (c->put && (size = vpd_cb_info_size(c->type)) > 0) {
		it = kmalloc(sizeof(*it) + size, GFP_ATOMIC);
		if (it) {
			it->user_data = c->user_data;
			memcpy(it->info, cb_info, size);
			if (vg_put_to_queue(c->queue, c->type, it) < 0)
				kfree(it);
		} else {
			vg_skip_to_queue(c->queue, c->type);
		}
	} else {
		vg_skip_to_queue(c->queue, c->type);
	}
	kfree(c);
	return 0;
}

static int lcd_nop_callback(void *cb_info, void *user_data)
{
	return 0;
}

static usr_callback_func_t queue_cb = { .callback = vpd_usr_callback };
static usr_callback_func_t lcd_nop_cb = { .callback = lcd_nop_callback };

/*
 * Result queue handles given to user space: small numbers (slot + 1), not
 * kernel addresses, so that they fit a 32-bit caller's word as well as a
 * 64-bit one (the vendor hands out the address; libhdal only passes the
 * handle back).
 */
#define VPD_USER_QUEUES	256
static void *user_queues[VPD_USER_QUEUES];
static DEFINE_SPINLOCK(user_queues_lock);

static unsigned long uq_add(void *q)
{
	unsigned long flags, h = 0;
	int i;

	spin_lock_irqsave(&user_queues_lock, flags);
	for (i = 0; i < VPD_USER_QUEUES; i++)
		if (!user_queues[i]) {
			user_queues[i] = q;
			h = i + 1;
			break;
		}
	spin_unlock_irqrestore(&user_queues_lock, flags);
	return h;
}

/* the queue of a handle, NULL if none; del: forget the handle too */
static void *uq_get(unsigned long h, bool del)
{
	unsigned long flags;
	void *q = NULL;

	if (!h || h > VPD_USER_QUEUES)
		return NULL;
	spin_lock_irqsave(&user_queues_lock, flags);
	q = user_queues[h - 1];
	if (del)
		user_queues[h - 1] = NULL;
	spin_unlock_irqrestore(&user_queues_lock, flags);
	return q;
}

/* NULL with *err 0: no queue (synchronous); NULL with *err < 0: bad queue */
static struct vpd_cb_ctx *new_ctx(unsigned long queue, int type, unsigned long user_data, int put,
				  int *err)
{
	struct vpd_cb_ctx *c;

	void *q;

	*err = 0;
	if (!queue)
		return NULL;
	q = uq_get(queue, false);
	if (!q || !vpd_queue_valid(q)) {
		*err = -EINVAL;
		return NULL;
	}
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c) {
		*err = -ENOMEM;
		return NULL;
	}
	c->queue = q;
	c->type = type;
	c->user_data = user_data;
	c->put = put;
	vg_add_count_to_queue(c->queue);
	return c;
}

/* the trigger was refused: no callback will come */
static void drop_ctx(struct vpd_cb_ctx *c)
{
	if (!c)
		return;
	vg_del_count_to_queue(c->queue);
	kfree(c);
}

static long trigger_capture(void __user *arg)
{
	usr_proc_trigger_capture_t t;
	usr_param_cap_src_t src;
	usr_param_cap_dst_t dst;
	usr_param_cap_t cap;
	struct vpd_cb_ctx *c;
	int err, r;

	if (copy_from_user(&t, arg, sizeof(t)))
		return -EFAULT;
	c = new_ctx(t.queue_handle, VPD_CB_CAP, t.p_user_data, 1, &err);
	if (err)
		return -2;
	vpd_usr_capture_args(&t, &src, &dst, &cap);
	r = usr_trigger_capture(t.fd, &t.out_frame_buffer, &src, &dst, &cap,
				c ? &queue_cb : NULL, c);
	if (r < 0) {
		drop_ctx(c);
		printm("VP", "trigger capture fd %#x failed (%d)\n", t.fd, r);
		return -1;
	}
	return 0;
}

/* a vpe job group: the trigger, then up to 15 more through p_next */
static long trigger_vpe(void __user *arg, int push_list)
{
	usr_proc_trigger_vpe_t *t;
	usr_param_vpe_t *p;
	unsigned int *fds;
	unsigned long next = 0;
	int n = 0, i, err, r;
	long ret = 0;

	t = kcalloc(VPD_MAX_VPE_GROUP, sizeof(*t), GFP_KERNEL);
	p = kcalloc(VPD_MAX_VPE_GROUP, sizeof(*p), GFP_KERNEL);
	fds = kcalloc(VPD_MAX_VPE_GROUP, sizeof(*fds), GFP_KERNEL);
	if (!t || !p || !fds) {
		ret = -ENOMEM;
		goto out;
	}
	do {
		void __user *src = n ? (void __user *)(unsigned long)next : arg;

		if (copy_from_user(&t[n], src, sizeof(t[n]))) {
			ret = -EFAULT;
			goto out;
		}
		next = t[n].p_next;
		n++;
	} while (next && n < VPD_MAX_VPE_GROUP && (!push_list || n < (int)t[0].vpe_num));
	if (!t[0].queue_handle) {
		printm("VP", "trigger vpe fd %#x: no queue handle\n", t[0].fd);
		ret = -1;
		goto out;
	}
	/* open_usr_proc reports a group once, with the head job: one result per group */
	for (i = 0; i < n; i++) {
		struct vpd_cb_ctx *c = NULL;

		if (!i) {
			c = new_ctx(t[0].queue_handle, VPD_CB_VPE, t[0].p_user_data, 1, &err);
			if (err) {
				ret = -2;
				goto out;
			}
		}
		vpd_usr_vpe_param(&t[i], &p[i]);
		/* the group shares the first job's input and frame infos */
		p[i].p_in_frame_buffer = &t[0].in_frame_buffer;
		p[i].p_out_frame_buffer = &t[i].out_frame_buffer;
		p[i].p_in_frame_info = &t[0].in_frame_info;
		p[i].p_out_frame_info = &t[0].out_frame_info;
		p[i].p_cb_func = &queue_cb;
		p[i].private = c;
		p[i].next = (!push_list && i + 1 < n) ? &p[i + 1] : NULL;
		fds[i] = t[i].fd;
	}
	if (push_list)
		r = usr_push_list_vpe(fds, p, n);
	else
		r = usr_trigger_vpe(t[0].fd, p);
	if (r < 0) {
		drop_ctx(p[0].private);
		printm("VP", "trigger vpe fd %#x failed (%d)\n", t[0].fd, r);
		ret = -1;
	}
out:
	kfree(fds);
	kfree(p);
	kfree(t);
	return ret;
}

static long trigger_osg(void __user *arg)
{
	usr_proc_trigger_osg_t t;
	usr_osg_param_t op;
	struct vpd_cb_ctx *c;
	int err, r;

	if (copy_from_user(&t, arg, sizeof(t)))
		return -EFAULT;
	c = new_ctx(t.queue_handle, VPD_CB_OSG, t.p_user_data, 1, &err);
	if (err)
		return -3;
	op.direction = t.direction;
	r = usr_trigger_osg(t.fd, &t.in_frame_buffer, &t.in_frame_info, &op,
			    c ? &queue_cb : NULL, c);
	if (r < 0) {
		drop_ctx(c);
		return -1;
	}
	return 0;
}

static long trigger_lcd(void __user *arg)
{
	usr_proc_trigger_lcd_t t;
	struct vpd_cb_ctx *c;
	int err, r;

	if (copy_from_user(&t, arg, sizeof(t)))
		return -EFAULT;
	c = new_ctx(t.queue_handle, VPD_CB_LCD, t.p_user_data, t.is_cb_put_queue, &err);
	if (err)
		return -3;
	/* without a queue the job still runs asynchronously, its result dropped */
	r = usr_trigger_lcd(t.fd, &t.in_frame_buffer, &t.in_frame_info, &t.lcd_param,
			    c ? &queue_cb : &lcd_nop_cb, c);
	if (r < 0) {
		drop_ctx(c);
		return -1;
	}
	return 0;
}

static long trigger_au_grab(void __user *arg)
{
	usr_proc_trigger_au_grab_t t;
	struct vpd_cb_ctx *c;
	int err, r;

	if (copy_from_user(&t, arg, sizeof(t)))
		return -EFAULT;
	c = new_ctx(t.queue_handle, VPD_CB_AU_GRAB, t.p_user_data, 1, &err);
	if (err)
		return -2;
	r = usr_trigger_au_grab(t.fd, &t.out_frame_buffer, &t.au_grab_param,
				c ? &queue_cb : NULL, c);
	if (r < 0) {
		drop_ctx(c);
		return -1;
	}
	return 0;
}

static long trigger_au_render(void __user *arg)
{
	usr_proc_trigger_au_render_t t;
	struct vpd_cb_ctx *c;
	int err, r;

	if (copy_from_user(&t, arg, sizeof(t)))
		return -EFAULT;
	if (EM_FD_TYPE(t.fd) != TYPE_AU_RENDER) {
		printm("VP", "trigger au_render: fd %#x is not an audio render fd\n", t.fd);
		return -5;
	}
	if (!t.in_frame_buffer.addr_va && t.in_frame_buffer.addr_pa) {
		t.in_frame_buffer.addr_va = ms_user_pa_to_va(t.in_frame_buffer.addr_pa,
							     t.in_frame_buffer.ddr_id);
		if (!t.in_frame_buffer.addr_va)
			return -4;
	}
	c = new_ctx(t.queue_handle, VPD_CB_AU_RENDER, t.p_user_data, t.is_cb_put_queue, &err);
	if (err)
		return -3;
	r = usr_trigger_au_render(t.fd, &t.in_frame_buffer, &t.au_render_param,
				  c ? &queue_cb : NULL, c);
	if (r < 0) {
		drop_ctx(c);
		return -1;
	}
	return 0;
}

/*
 * A user buffer given by physical address only: its kernel address, from
 * ms (pool memory) or the linear map. 0 if neither (the vendor then
 * ioremapped it; not done here).
 */
static unsigned long buf_va(usr_buffer_info_t *b)
{
	if (b->addr_va || !b->addr_pa)
		return b->addr_va;
	if (!ms_check_user_buffer((void *)(unsigned long)b->addr_pa, b->ddr_id))
		b->addr_va = ms_user_pa_to_va(b->addr_pa, b->ddr_id);
	else if (pfn_valid(b->addr_pa >> PAGE_SHIFT))
		b->addr_va = (unsigned long)phys_to_virt(b->addr_pa);
	return b->addr_va;
}

static long trigger_decode(void __user *arg)
{
	usr_proc_trigger_decode_t *t;
	usr_video_frame_info_t info;
	struct vpd_cb_ctx *c;
	int err, r;
	long ret = 0;

	t = kmalloc(sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	if (copy_from_user(t, arg, sizeof(*t))) {
		kfree(t);
		return -EFAULT;
	}
	if (t->in_bs_buffer.addr_pa && !buf_va(&t->in_bs_buffer)) {
		ret = -6;
		goto out;
	}
	if (t->in_bs_buffer.addr_va && t->in_bs_buffer.size > 0)
		vos_cpu_dcache_sync(t->in_bs_buffer.addr_va, ALIGN(t->in_bs_buffer.size, 64),
				    VOS_DMA_BIDIRECTIONAL);
	if ((t->out_frame_buffer.addr_pa && !buf_va(&t->out_frame_buffer)) ||
	    (t->out_frame_buffer.addr_pa2 && !t->out_frame_buffer.addr_va2)) {
		ret = -4;
		goto out;
	}
	vpd_usr_decode_info(t, &info);
	c = new_ctx(t->queue_handle, VPD_CB_DEC, t->p_user_data, 1, &err);
	if (err) {
		ret = -3;
		goto out;
	}
	r = usr_trigger_video_decode(t->fd, &t->in_bs_buffer, &t->out_frame_buffer,
				     &t->ref_frame_buffer, &t->vps_buffer, &t->sps_buffer,
				     &t->pps_buffer, &info, c ? &queue_cb : NULL, c);
	if (r < 0) {
		drop_ctx(c);
		printm("VP", "trigger decode fd %#x failed (%d)\n", t->fd, r);
		ret = -1;
	}
	/* synchronous: the decoded type and size go back */
	t->decoded_out_frame_info.type = info.type;
	t->decoded_out_frame_info.dim = info.dim;
	if (copy_to_user(&((usr_proc_trigger_decode_t __user *)arg)->decoded_out_frame_info,
			 &t->decoded_out_frame_info, sizeof(t->decoded_out_frame_info)))
		ret = -EFAULT;
out:
	kfree(t);
	return ret;
}

static long trigger_encode(void __user *arg)
{
	usr_proc_trigger_adv_encode_t *t;
	usr_video_adv_h26xenc_param_t hp;
	usr_video_jpeg_encode_param_t jp;
	usr_rc_enc_out out = { 0, 0 };
	struct vpd_cb_ctx *c;
	int err, r;
	long ret = 0;

	t = kmalloc(sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	if (copy_from_user(t, arg, sizeof(*t))) {
		kfree(t);
		return -EFAULT;
	}
	if (t->max_out_bs_buffer.addr_pa && !t->max_out_bs_buffer.addr_va) {
		t->max_out_bs_buffer.addr_va = ms_user_pa_to_va(t->max_out_bs_buffer.addr_pa,
								  t->max_out_bs_buffer.ddr_id);
		if (!t->max_out_bs_buffer.addr_va) {
			ret = -5;
			goto out;
		}
	}
	c = new_ctx(t->queue_handle, VPD_CB_ENC, t->p_user_data, 1, &err);
	if (err) {
		ret = -3;
		goto out;
	}
	if (t->enc_type) {
		vpd_usr_h26x_param(t, &hp);
		r = usr_trigger_video_adv_h26x_encode(t->fd, &t->in_frame_buffer,
						      &t->max_out_bs_buffer, &t->ref_frame_buffer,
						      &hp, &out, c ? &queue_cb : NULL, c);
	} else {
		vpd_usr_jpeg_param(t, &jp);
		r = usr_trigger_video_jpeg_encode(t->fd, &t->in_frame_buffer,
						  &t->max_out_bs_buffer, &t->ref_frame_buffer,
						  &jp, &out, c ? &queue_cb : NULL, c);
	}
	if (r < 0) {
		drop_ctx(c);
		printm("VP", "trigger encode fd %#x failed (%d)\n", t->fd, r);
		ret = -1;
	}
	/* synchronous: bitstream length and slice type */
	if (put_user(out.out_bs_length, &((usr_proc_trigger_adv_encode_t __user *)arg)->out_bs_length) ||
	    put_user(out.slice_type, &((usr_proc_trigger_adv_encode_t __user *)arg)->out_slice_type))
		ret = -EFAULT;
out:
	kfree(t);
	return ret;
}

/* USR_PROC_RECV_DATA_*: wait for and copy out one result of the type */
static long recv_data(void __user *arg, int type, size_t size, size_t wait_offs, int qerr)
{
	unsigned char out[sizeof(usr_proc_au_grab_cb_info_t)];
	struct vpd_cb_item *it = NULL;
	unsigned long queue;
	int wait_ms, got = -1, r;

	if (size > sizeof(out) || copy_from_user(out, arg, size))
		return -EFAULT;
	memcpy(&queue, out, sizeof(queue));
	memcpy(&wait_ms, out + wait_offs, sizeof(wait_ms));
	r = vg_get_from_queue(uq_get(queue, false), &got, (void **)&it, wait_ms);
	if (r)		/* empty, timeout or bad handle */
		return qerr;
	if (got != type) {
		printm("VP", "recv: wrong result type %d (want %d)\n", got, type);
		kfree(it);
		return -2;
	}
	vpd_usr_recv_fill(type, it->info, it->user_data, out);
	kfree(it);
	return copy_to_user(arg, out, size) ? -EFAULT : 0;
}

static long stop_trigger(void __user *arg)
{
	usr_proc_stop_trigger_t s;
	unsigned int fd;
	int i, r;

	if (copy_from_user(&s, arg, sizeof(s)))
		return -EFAULT;
	fd = s.usr_proc_fd.fd;
	if (!fd)
		return -1;
	switch (s.mode) {
	case USR_PROC_STOP_FD:
		return usr_stop_fd(fd);
	case USR_PROC_STOP_FD_DOWNSTREAM:
		r = sch_reset_entity(fd, 1);
		return r != -1 ? r : usr_stop_fd(fd);
	case USR_PROC_STOP_FD_BUF_CLEAR:
		r = usr_stop_fd(fd);
		for (i = 0; i < 100 && em_query_buffer(fd); i++)
			usleep_range(1000, 1100);
		if (i == 100) {
			vpd_err("stop fd %#x: buffers not cleared\n", fd);
			return -1;
		}
		return r;
	}
	return -1;
}

static long query_status(void __user *arg)
{
	usr_proc_queue_status_t s;

	if (copy_from_user(&s, arg, sizeof(s)))
		return -EFAULT;
	if (!s.usr_proc_fd.fd || !s.queue_handle)
		return -1;
	if (vg_get_count_of_queue(uq_get(s.queue_handle, false), &s.left_frames,
				  &s.done_frames) < 0)
		return -1;
	return copy_to_user(arg, &s, sizeof(s)) ? -EFAULT : 0;
}

static long fd_ioctl(unsigned int cmd, void __user *arg)
{
	usr_proc_fd_t f;

	if (copy_from_user(&f, arg, sizeof(f)))
		return -EFAULT;
	if (cmd == USR_PROC_FREE_USER_FD)
		return usr_free_fd(f.fd);
	f.fd = usr_alloc_fd(f.type, f.chip, f.engine, f.minor);
	if (copy_to_user(arg, &f, sizeof(f)))
		return -EFAULT;
	return f.fd ? 0 : -1;
}

static long queue_ioctl(unsigned int cmd, void __user *arg)
{
	usr_proc_queue_info_t q;
	void *h;

	if (copy_from_user(&q, arg, sizeof(q)))
		return -EFAULT;
	if (cmd == USR_PROC_DESTROY_CB_QUEUE) {
		int r = vg_destroy_queue(uq_get(q.queue_handle, false));

		if (!r)		/* -ETIME keeps the queue (and its handle) */
			uq_get(q.queue_handle, true);
		return r;
	}
	h = vg_create_queue();
	if (!h)
		return -ENOMEM;
	q.queue_handle = uq_add(h);
	if (!q.queue_handle || copy_to_user(arg, &q, sizeof(q))) {
		uq_get(q.queue_handle, true);
		vg_destroy_queue(h);
		return q.queue_handle ? -EFAULT : -ENOMEM;
	}
	return 0;
}

long vpd_ioctl_usr(unsigned int cmd, void __user *arg)
{
	switch (cmd) {
	case USR_PROC_ALLOC_USER_FD:
	case USR_PROC_ALLOC_USER_FD_HDAL:
	case USR_PROC_FREE_USER_FD:
		return fd_ioctl(cmd, arg);
	case USR_PROC_CREATE_CB_QUEUE:
	case USR_PROC_DESTROY_CB_QUEUE:
		return queue_ioctl(cmd, arg);
	case USR_PROC_STOP_TRIGGER:
		return stop_trigger(arg);
	case USR_PROC_QUERY_STATUS:
		return query_status(arg);
	case USR_PROC_TRIGGER_CAPTURE:
		return trigger_capture(arg);
	case USR_PROC_TRIGGER_VPE:
		return trigger_vpe(arg, 0);
	case USR_PROC_PUSH_LIST_VPE:
		return trigger_vpe(arg, 1);
	case USR_PROC_TRIGGER_OSG:
		return trigger_osg(arg);
	case USR_PROC_TRIGGER_LCD:
		return trigger_lcd(arg);
	case USR_PROC_TRIGGER_AU_GRAB:
		return trigger_au_grab(arg);
	case USR_PROC_TRIGGER_AU_RENDER:
		return trigger_au_render(arg);
	case USR_PROC_TRIGGER_DECODE:
		return trigger_decode(arg);
	case USR_PROC_TRIGGER_ADV_ENCODE:
		return trigger_encode(arg);
	case USR_PROC_RECV_DATA_CAPTURE:
		return recv_data(arg, VPD_CB_CAP, sizeof(usr_proc_cap_cb_info_t),
				 offsetof(usr_proc_cap_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_VPE:
		return recv_data(arg, VPD_CB_VPE, sizeof(usr_proc_vpe_cb_info_t),
				 offsetof(usr_proc_vpe_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_DEC:
		return recv_data(arg, VPD_CB_DEC, sizeof(usr_proc_dec_cb_info_t),
				 offsetof(usr_proc_dec_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_ADV_ENC:
		return recv_data(arg, VPD_CB_ENC, sizeof(usr_proc_adv_enc_cb_info_t),
				 offsetof(usr_proc_adv_enc_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_LCD:
		return recv_data(arg, VPD_CB_LCD, sizeof(usr_proc_lcd_cb_info_t),
				 offsetof(usr_proc_lcd_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_OSG:
		return recv_data(arg, VPD_CB_OSG, sizeof(usr_proc_osg_cb_info_t),
				 offsetof(usr_proc_osg_cb_info_t, wait_ms), -1);
	case USR_PROC_RECV_DATA_AU_GRAB:
		return recv_data(arg, VPD_CB_AU_GRAB, sizeof(usr_proc_au_grab_cb_info_t),
				 offsetof(usr_proc_au_grab_cb_info_t, wait_ms), -15);
	case USR_PROC_RECV_DATA_AU_RENDER:
		return recv_data(arg, VPD_CB_AU_RENDER, sizeof(usr_proc_au_render_cb_info_t),
				 offsetof(usr_proc_au_render_cb_info_t, wait_ms), -15);
	}
	return -ENOTTY;
}
