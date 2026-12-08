// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: buffers handed to user space.
 *
 * VPD_GET_VG_BUFFER: an em hook on the entity's next job keeps that job's
 * input or output buffer (reserved in ms and tagged in gs so the graph
 * does not reuse it) and hands its address and description back;
 * VPD_RELEASE_VG_BUFFER gives it back. A display's input (post_handling
 * 0) is the picture on the screen, its newest job's frame, taken at once
 * (em_peek_putjob()): the display holds that job until the next picture,
 * so a line that is paused still answers with what it shows, as the
 * vendor's, whose display repeats the shown picture every tick. A
 * scaler's output (post_handling 1) of a line that ends at a display is
 * its next job's, or, when none comes within VG_SHOWN_MS (the line is
 * paused), the display's shown frame, which holds what the scaler last
 * wrote (the vendor's scaler too redoes its job every tick). At most VPD_VG_SLOTS fds wait at a
 * time, one request per fd.
 *
 * VPD_PULL_OUT_BUFFER: the next bitstream of a dataout, by physical
 * address, without copying; VPD_RELEASE_OUT_BUFFER finishes it.
 */
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <nvt_drv_sys.h>
#include "vpd_int.h"

#define VPD_VG_SLOTS	16
#define VG_IDLE		0
#define VG_WAIT		1
#define VG_ERROR	2
#define VG_RESERVE_FAIL	3
#define VG_GOT		4

#define VG_SHOWN_MS	150	/* a scaler's pull waits this long for a job of its own */

struct vg_slot {
	unsigned int fd;
	int used;
	int state;
	int post;
	struct vpd_vgbuf buf;
};

static struct vg_slot slots[VPD_VG_SLOTS];
static DEFINE_SPINLOCK(vg_lock);
static DECLARE_WAIT_QUEUE_HEAD(vg_wait);

static struct vg_slot *find(unsigned int fd)
{
	int i;

	for (i = 0; i < VPD_VG_SLOTS; i++)
		if (slots[i].used && slots[i].fd == fd)
			return &slots[i];
	return NULL;
}

/* a held buffer by its address (libhdal's release names the buffer, not the fd) */
static struct vg_slot *find_pa(unsigned int pa)
{
	int i;

	for (i = 0; i < VPD_VG_SLOTS; i++)
		if (slots[i].used && slots[i].state == VG_GOT && pa && slots[i].buf.pa[0] == pa)
			return &slots[i];
	return NULL;
}

/*
 * The v2.132 build's vpd_vg_buffer_t is 248 bytes: its buffer description
 * (at +12) lacks a word (see vpd_usr_from_v2132()); both are served.
 */
#define VPD_GET_VG_BUFFER_V2132		_IOC(_IOC_READ | _IOC_WRITE, 'V', 22, 248)
#define VPD_RELEASE_VG_BUFFER_V2132	_IOC(_IOC_READ | _IOC_WRITE, 'V', 23, 248)
static const unsigned short vg_bufs[] = { offsetof(vpd_vg_buffer_t, buffer_info) };

static int vg_get_user(vpd_vg_buffer_t *v, void __user *arg, int v2132)
{
	unsigned char u[248];

	if (!v2132)
		return copy_from_user(v, arg, sizeof(*v)) ? -1 : 0;
	if (copy_from_user(u, arg, sizeof(u)))
		return -1;
	vpd_usr_from_v2132(v, sizeof(*v), u, sizeof(u), vg_bufs, 1);
	return 0;
}

static int vg_put_user(void __user *arg, const vpd_vg_buffer_t *v, int v2132)
{
	unsigned char u[248];

	if (!v2132)
		return copy_to_user(arg, v, sizeof(*v)) ? -1 : 0;
	vpd_usr_to_v2132(u, sizeof(u), v, sizeof(*v), vg_bufs, 1);
	return copy_to_user(arg, u, sizeof(u)) ? -1 : 0;
}

static int is_varlen(unsigned int t)
{
	return (t & ~2u) == TYPE_H26X_ENC || t == 0x30 || t == TYPE_DATAOUT;
}

/* gives back buffer i's ms reservation */
static int ms_unreserve(unsigned int fd, const struct vpd_vgbuf *b, int i)
{
	if (is_varlen(EM_FD_TYPE(fd)))
		return ms_release_varlen_buffer((void *)(unsigned long)b->pa[i], MS_USR);
	if (b->mtype[i] == TYPE_FIX_MEM)
		return ms_release_buffer((void *)(unsigned long)b->pa[i], MS_USR, b->ddr[i]);
	return 0;
}

/*
 * Tags buffer i in gs and reserves it in ms (fixed buffers only as the
 * first one); 0, or -1 with neither left held. *tagged: this call set the
 * gs tag (sch_set_reserve_tag() gives 1 for a buffer someone else tagged,
 * ~0 for one gs does not know).
 */
static int reserve_one(struct vg_slot *s, int i, int *tagged)
{
	struct vpd_vgbuf *b = &s->buf;
	unsigned int tag = sch_set_reserve_tag(b->pa[i], 1);
	int r = 0;

	*tagged = 0;
	if (tag == 1)
		return -1;
	if (b->mtype[i] == 0x2001)
		r = ms_reserve_varlen_buffer((void *)(unsigned long)b->hdr[i], MS_USR);
	else if (!i && b->mtype[i] == TYPE_FIX_MEM)
		r = ms_reserve_buffer((void *)(unsigned long)b->pa[i], MS_USR, b->ddr[i], s->fd);
	if (r < 0) {
		if (!tag)
			sch_set_reserve_tag(b->pa[i], 0);
		return -1;
	}
	*tagged = !tag;
	return 0;
}

/* reserve what the hook took; 0, or -1 with nothing held (the vendor: state 3) */
static int reserve(struct vg_slot *s)
{
	struct vpd_vgbuf *b = &s->buf;
	int tagged0, tagged1;

	if (reserve_one(s, 0, &tagged0) < 0)
		return -1;
	/* an encoder bitstream that wrapped: the second buffer too */
	if (b->size[1] && (EM_FD_TYPE(s->fd) & ~2u) == TYPE_H26X_ENC &&
	    reserve_one(s, 1, &tagged1) < 0) {
		/* undo reserve_one(s, 0) */
		if (b->mtype[0] == 0x2001)
			ms_release_varlen_buffer((void *)(unsigned long)b->pa[0], MS_USR);
		else if (b->mtype[0] == TYPE_FIX_MEM)
			ms_release_buffer((void *)(unsigned long)b->pa[0], MS_USR, b->ddr[0]);
		if (tagged0)
			sch_set_reserve_tag(b->pa[0], 0);
		return -1;
	}
	return 0;
}

static int hook(int fd, int ver, void *in_prop, void *out_prop, void *in_buf0, void *out_buf0,
		void *in_buf1, void *out_buf1, unsigned int root_time, void *priv)
{
	struct vg_slot *s;
	unsigned long flags;
	int r, post;

	spin_lock_irqsave(&vg_lock, flags);
	s = find(fd);
	if (!s || s->state != VG_WAIT) {
		spin_unlock_irqrestore(&vg_lock, flags);
		return 0;
	}
	post = s->post;
	r = vpd_vgbuf_take(EM_FD_TYPE(fd), post, in_prop, out_prop,
			   post ? out_buf0 : in_buf0, post ? out_buf1 : in_buf1, &s->buf);
	if (!r && !s->buf.has_timestamp)
		s->buf.timestamp = (unsigned long long)root_time * 1000;	/* ms -> us */
	if (r)
		s->state = VG_ERROR;
	else
		s->state = reserve(s) ? VG_RESERVE_FAIL : VG_GOT;
	spin_unlock_irqrestore(&vg_lock, flags);
	wake_up_interruptible(&vg_wait);
	return 0;
}

/*
 * The display's newest job (em_peek_putjob) for slot priv, a scaler's
 * pull: the frame it shows, its input buffer
 */
static int hook_shown(int fd, int ver, void *in_prop, void *out_prop, void *in_buf0, void *out_buf0,
		      void *in_buf1, void *out_buf1, unsigned int root_time, void *priv)
{
	struct vg_slot *s = priv;
	unsigned long flags;

	spin_lock_irqsave(&vg_lock, flags);
	if (s->used && s->state == VG_WAIT &&
	    !vpd_vgbuf_take(EM_FD_TYPE(fd), 0, in_prop, out_prop, in_buf0, in_buf1, &s->buf)) {
		if (!s->buf.has_timestamp)
			s->buf.timestamp = (unsigned long long)root_time * 1000;
		if (!reserve(s))
			s->state = VG_GOT;
	}
	spin_unlock_irqrestore(&vg_lock, flags);
	return 0;
}

/* the display a scaler's line ends at (scaler -> [osg ->] display), 0 if none */
static unsigned int line_display(unsigned int fd)
{
	ENTITY_FD k[8];
	unsigned int f = fd;
	int hop, n, i;

	for (hop = 0; hop < 3; hop++) {
		n = gs_query_entity_fd(f, DOWN_STREAM, k, ARRAY_SIZE(k));
		if (n <= 0)
			return 0;
		for (i = 0; i < n; i++)
			if (EM_FD_TYPE(k[i]) >= TYPE_DISPLAY0 && EM_FD_TYPE(k[i]) <= TYPE_DISPLAY3)
				return k[i];
		f = k[0];
	}
	return 0;
}

static int hook_pre(int fd, int ver, void *in_prop, void *out_prop, void *in_buf0, void *out_buf0,
		    void *in_buf1, void *out_buf1, unsigned int root_time, void *priv)
{
	return hook(fd, ver, in_prop, out_prop, in_buf0, out_buf0, in_buf1, out_buf1, root_time,
		    priv);
}

/* vg_lock held; the caller then drops the hook with unhook() (em takes its own lock) */
static void slot_free(struct vg_slot *s)
{
	s->used = 0;
	s->state = VG_IDLE;
}

static void unhook(unsigned int fd, int post)
{
	em_dequeue_postprocess(fd, post ? hook : hook_pre);	/* no-op if it already ran */
}

/* untags and gives back a reserved buffer (and the wrapped second one) */
static int release_buf(unsigned int fd, const struct vpd_vgbuf *b)
{
	unsigned int t = EM_FD_TYPE(fd);
	int ret = 0, i;

	for (i = 0; i < 2; i++) {
		if (!b->pa[i] || (i && !b->size[i]))
			continue;
		sch_set_reserve_tag(b->pa[i], 0);
		ret = ms_unreserve(fd, b, i);
		if (ret < 0)
			vpd_err("fd %#x: release of %#x failed (%d)\n", fd, b->pa[i], ret);
		if (!is_varlen(t) || !b->size[1])
			break;
	}
	return ret;
}

/* the vendor registers both as postprocess hooks; the "pre" one reads the input buffer */
static long get_vg_buffer(void __user *arg, int v2132)
{
	vpd_vg_buffer_t v;
	struct vg_slot *s = NULL;
	struct vpd_vgbuf b;
	unsigned long flags, deadline, shown_at;
	int i, state;

	if (vg_get_user(&v, arg, v2132))
		return -1;
	spin_lock_irqsave(&vg_lock, flags);
	if (find(v.entity_fd)) {
		spin_unlock_irqrestore(&vg_lock, flags);
		vpd_err("fd %#x: one buffer request at a time\n", v.entity_fd);
		return -1;
	}
	for (i = 0; i < VPD_VG_SLOTS; i++)
		if (!slots[i].used) {
			s = &slots[i];
			s->used = 1;
			s->fd = v.entity_fd;
			s->state = VG_WAIT;
			s->post = v.post_handling ? 1 : 0;
			break;
		}
	spin_unlock_irqrestore(&vg_lock, flags);
	if (!s)
		return -1;
	/* a display's shown picture: its newest job, if one is at the display */
	if (!s->post && EM_FD_TYPE(v.entity_fd) >= TYPE_DISPLAY0 &&
	    EM_FD_TYPE(v.entity_fd) <= TYPE_DISPLAY3 &&
	    em_peek_putjob(v.entity_fd, hook_pre, s) == 0) {
		spin_lock_irqsave(&vg_lock, flags);
		if (s->state != VG_GOT)
			s->state = VG_WAIT;	/* not taken: wait for the next job instead */
		spin_unlock_irqrestore(&vg_lock, flags);
	}
	if (READ_ONCE(s->state) == VG_GOT) {
		/* the shown picture, taken at once: no hook to queue */
	} else if (em_queue_postprocess(v.entity_fd, 0, s->post ? hook : hook_pre, s) < 0) {
		spin_lock_irqsave(&vg_lock, flags);
		s->used = 0;
		spin_unlock_irqrestore(&vg_lock, flags);
		return -1;
	}
	deadline = jiffies + msecs_to_jiffies(v.timeout_ms < 0 ? 8000 : v.timeout_ms);
	shown_at = s->post && EM_FD_TYPE(v.entity_fd) == TYPE_VPE ?
		   jiffies + msecs_to_jiffies(VG_SHOWN_MS) : 0;
	for (;;) {
		long left = (long)(deadline - jiffies);

		state = READ_ONCE(s->state);
		if (state == VG_WAIT && shown_at && time_after_eq(jiffies, shown_at)) {
			/* no job of its own: the paused line's frame on the screen */
			unsigned int disp = line_display(v.entity_fd);

			shown_at = 0;
			if (disp)
				em_peek_putjob(disp, hook_shown, s);
			state = READ_ONCE(s->state);
		}
		if (state != VG_WAIT || left <= 0)
			break;
		if (shown_at && (long)(shown_at - jiffies) < left)
			left = (long)(shown_at - jiffies) > 0 ? (long)(shown_at - jiffies) : 1;
		if (wait_event_interruptible_timeout(vg_wait, READ_ONCE(s->state) != VG_WAIT,
						     left) < 0)
			break;
	}
	spin_lock_irqsave(&vg_lock, flags);
	state = s->state;
	if (state == VG_GOT)
		vpd_vgbuf_fill(&s->buf, &v);
	spin_unlock_irqrestore(&vg_lock, flags);
	if (state != VG_GOT) {
		spin_lock_irqsave(&vg_lock, flags);
		slot_free(s);
		spin_unlock_irqrestore(&vg_lock, flags);
		unhook(v.entity_fd, v.post_handling ? 1 : 0);
		return state == VG_WAIT ? -15 : -1;
	}
	/* the slot stays (reserved buffer) until the release */
	if (!vg_put_user(arg, &v, v2132))
		return 1;
	/* no one can release a buffer it was not told about */
	spin_lock_irqsave(&vg_lock, flags);
	b = s->buf;
	slot_free(s);
	spin_unlock_irqrestore(&vg_lock, flags);
	unhook(v.entity_fd, v.post_handling ? 1 : 0);
	release_buf(v.entity_fd, &b);
	return -EFAULT;
}

static long release_vg_buffer(void __user *arg, int v2132)
{
	vpd_vg_buffer_t v;
	struct vg_slot *s;
	struct vpd_vgbuf b;
	unsigned long flags;
	unsigned int fd;
	int i;

	if (vg_get_user(&v, arg, v2132))
		return 0;
	spin_lock_irqsave(&vg_lock, flags);
	/* by the entity's fd, or (libhdal: fd 0) by the buffer */
	s = v.entity_fd ? find(v.entity_fd) : find_pa(v.buffer_info.addr_pa);
	if (!s || s->state != VG_GOT) {
		spin_unlock_irqrestore(&vg_lock, flags);
		return -1;
	}
	b = s->buf;
	i = s->post;
	fd = s->fd;
	slot_free(s);
	spin_unlock_irqrestore(&vg_lock, flags);
	unhook(fd, i);
	return release_buf(fd, &b);
}

/* ---- pull / release a dataout bitstream ---- */

/*
 * v2.132: a 456-byte buffer (vpd_lib.h): channel_fd and timeout_ms in;
 * the bitstream words, ddr_id, bs_pa, bs_len and the dout to release it
 * with out. That build has no second part: a bitstream that wrapped round
 * its buffer is reported with its first part only (and logged).
 */
#define VPD_PULL_OUT_BUFFER_V2132	_IOC(_IOC_READ | _IOC_WRITE, 'V', 24, 248)
#define VPD_RELEASE_OUT_BUFFER_V2132	_IOC(_IOC_READ | _IOC_WRITE, 'V', 25, 248)

static int pull_to_v2132(void __user *arg, const vpd_pull_t *p, const vpd_dout_bs_t *bs)
{
	unsigned char *u = kzalloc(VPD_V2132_PULL_SIZE, GFP_KERNEL);
	vpd_get_copy_dout_t d;
	unsigned int k[42];
	int r;

	if (!u)
		return -ENOMEM;
	if (bs->bs2_len)
		printm("VP", "pull out buffer: a wrapped bitstream (%u + %u) for a v2.132 caller\n",
		       bs->bs_len, bs->bs2_len);
	memcpy(u, &p->channel_fd, sizeof(p->channel_fd));
	vpd_bs_to_v2132(k, bs);
	k[3] = bs->bs_len;
	memcpy(u + 48, k, 160);
	memcpy(u + 208, &bs->ddr_id, 4);
	memcpy(u + 212, &bs->bs_pa, 4);
	memcpy(u + 216, &bs->bs_len, 4);
	memcpy(u + 220, &p->timeout_ms, 4);
	memset(&d, 0, sizeof(d));
	d.channel_fd = p->channel_fd;
	d.bs = *bs;
	vpd_dout_to_v2132(u + 224, &d);
	r = copy_to_user(arg, u, VPD_V2132_PULL_SIZE) ? -EFAULT : 0;
	kfree(u);
	return r;
}

static long pull_out_buffer(void __user *arg, int v2132)
{
	vpd_pull_t *p;
	vpd_dout_bs_t bs;
	unsigned long deadline;
	unsigned int fd = 0;
	long ret = -4;

	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p)
		return -1;
	if (v2132) {
		if (copy_from_user(&p->channel_fd, arg, sizeof(p->channel_fd)) ||
		    copy_from_user(&p->timeout_ms, (char __user *)arg + 220, 4)) {
			kfree(p);
			return 0;
		}
	} else if (copy_from_user(p, arg, sizeof(*p))) {
		kfree(p);
		return 0;
	}
	deadline = jiffies + msecs_to_jiffies(p->timeout_ms < 0 ? 8000 : p->timeout_ms);
	for (;;) {
		unsigned int gen = atomic_read(&vpd_dt_gen);
		long left;

		mutex_lock(&vpd_lock);
		fd = vpd_channel_fd(p->channel_fd.id, p->channel_fd.line_idx, 0);
		if (fd && dt_acquire(fd)) {
			ret = dt_get(fd, &bs) ? -1 : 0;
			mutex_unlock(&vpd_lock);
			break;
		}
		mutex_unlock(&vpd_lock);
		left = (long)(deadline - jiffies);
		if (!fd || left <= 0)
			break;
		if (wait_event_interruptible_timeout(vpd_dt_wait, atomic_read(&vpd_dt_gen) != gen,
						     left) < 0)
			break;
	}
	if (!ret) {
		p->ddr_id = bs.ddr_id;
		p->bs_pa = bs.bs_pa;
		p->bs_len = bs.bs_len;
#if NVT_ABI_64
		/*
		 * v2.136 has no second part here: only the first is described.
		 * A 32-bit caller's layout has one: its converted call keeps it
		 * in bs's kernel-only words, for vpd_compat_pull_out().
		 */
		if (bs.bs2_len && !vpd_converted_call()) {
			printm("VP", "pull out buffer: %u wrapped bytes not described (graph %#x line %d)\n",
			       bs.bs2_len, p->channel_fd.id, p->channel_fd.line_idx);
			bs.bs2_len = bs.bs2_pa = 0;
		}
		bs.bs_pa |= bs.ddr_id & 0xf;	/* as v2.136 hands it out */
#else
		p->bs2_pa = bs.bs2_pa;
		p->bs2_len = bs.bs2_len;
#endif
		bs.bs_va = bs.bs2_va = bs.extra_va = 0;
		memcpy(p->bs, &bs, sizeof(p->bs));
		p->channel_fd.gs_ver_id = fd;
		/* the part the caller hands back to VPD_RELEASE_OUT_BUFFER, as the v2.132 one */
		memset(&p->dout, 0, sizeof(p->dout));
		p->dout.channel_fd = p->channel_fd;
		p->dout.bs = bs;
		if (v2132)
			ret = pull_to_v2132(arg, p, &bs);
		else if (copy_to_user(arg, p, sizeof(*p)))
			ret = -EFAULT;
	} else if (ret == -4) {
		printm("VP", "pull out buffer: timeout (graph %#x line %d)\n", p->channel_fd.id,
		       p->channel_fd.line_idx);
	}
	kfree(p);
	return ret;
}

/* finishes the oldest pulled bitstream of the channel */
static long release_out_buffer(void __user *arg, int v2132)
{
	vpd_get_copy_dout_t d;
	unsigned int fd;

	if (v2132) {
		unsigned char u[VPD_V2132_DOUT_SIZE];

		if (copy_from_user(u, arg, sizeof(u)))
			return 0;
		vpd_dout_from_v2132(&d, u);
	} else if (copy_from_user(&d, arg, sizeof(d))) {
		return 0;
	}
	mutex_lock(&vpd_lock);
	fd = vpd_channel_fd(d.channel_fd.id, d.channel_fd.line_idx, 0);
	mutex_unlock(&vpd_lock);
	if (!fd)
		return -1;
	d.bs.priv = 0;
	return dt_put(fd, &d.bs, 1);
}

long vpd_ioctl_vgbuf(unsigned int cmd, void __user *arg)
{
	switch (cmd) {
	case VPD_GET_VG_BUFFER:		return get_vg_buffer(arg, 0);
	case VPD_RELEASE_VG_BUFFER:	return release_vg_buffer(arg, 0);
#if !NVT_ABI_64	/* AArch32 numbers: vpd_compat.c converts them in AArch64 */
	case VPD_GET_VG_BUFFER_V2132:	return get_vg_buffer(arg, 1);
	case VPD_RELEASE_VG_BUFFER_V2132: return release_vg_buffer(arg, 1);
#endif
	case VPD_PULL_OUT_BUFFER:	return pull_out_buffer(arg, 0);
	case VPD_RELEASE_OUT_BUFFER:	return release_out_buffer(arg, 0);
#if !NVT_ABI_64
	case VPD_PULL_OUT_BUFFER_V2132:	return pull_out_buffer(arg, 1);
	case VPD_RELEASE_OUT_BUFFER_V2132: return release_out_buffer(arg, 1);
#endif
	}
	return -ENOTTY;
}

/* module exit: requests left behind */
void vpd_vgbuf_exit(void)
{
	int i;

	for (i = 0; i < VPD_VG_SLOTS; i++)
		if (slots[i].used) {
			slot_free(&slots[i]);
			unhook(slots[i].fd, slots[i].post);
		}
}
