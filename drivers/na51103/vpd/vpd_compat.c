// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd in AArch64: 32-bit callers (the AArch32 libhdal on the AArch64
 * kernel). Their ioctls carry the AArch32 numbers and layouts (vpd_abi.c's
 * 32-bit pins); each one that differs is converted (vpd_compat_lib.c) into
 * a kernel buffer in the native layout, run through the one native handler
 * on that buffer (vpd_kernel_ioctl(): the structure, and the arrays of
 * VPD_POLL and the multi copies, are read and written in place; no address
 * limit is raised) and converted back -- as NA51068's front does with its
 * own ABI (vpd_abi68.c). User pointers inside the structures still name
 * the caller's memory: the handler reaches them with copy_{from,to}_user()
 * under the caller's own limit, so a kernel address there fails as it
 * does for a native caller. Commands laid out alike pass straight through.
 */
#include <linux/kernel.h>
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/printk.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <nvt_compat.h>
#include "vpd_int.h"
#include "vpd_compat_lib.h"

#if NVT_HAVE_COMPAT

#define VPD32_MAX_MULTI		256	/* as the native handler */
#define VPD32_VPE_GROUP		16

/*
 * A refused graph description or entity update always says which check
 * failed (the caller's offset, the value, what it was checked against).
 * compat_dbg 1: so do the other refusals, and the refused structure is
 * dumped too (its first 512 bytes, as little-endian words); a converted
 * description the native check refuses is dumped in both forms.
 * compat_dbg 2: also what the caller sent with every command that fails
 * (timeouts and -EAGAIN aside).
 */
static unsigned int compat_dbg;
module_param(compat_dbg, uint, 0644);
MODULE_PARM_DESC(compat_dbg, "32-bit callers: 1 dump refused structures, 2 also failing converted commands");

#define DUMP_MAX	512

static void dump32(const char *what, const void *p, size_t n)
{
	pr_err("vpd: %s (32-bit), %zu bytes%s:\n", what, n, n > DUMP_MAX ? ", the first 512" : "");
	print_hex_dump(KERN_ERR, "vpd32 ", DUMP_PREFIX_OFFSET, 16, 4, p, min_t(size_t, n, DUMP_MAX),
		       false);
}

/* why a 32-bit structure was refused; with compat_dbg its bytes too */
static void refused(const char *cmd, const struct vpd_compat_err *e, const void *p, size_t n)
{
	vpd_err("%s (32-bit): refused: %s at %#x (%#x, against %#x)\n", cmd, e->what, e->at,
		e->val, e->lim);
	if (compat_dbg && p)
		dump32(cmd, p, n);
}

static long refuse(const char *cmd, const char *what, unsigned int at, unsigned int val,
		   unsigned int lim, const void *p, size_t n, long r)
{
	struct vpd_compat_err e = { what, at, val, lim };

	refused(cmd, &e, p, n);
	return r;
}

/* compat_dbg 2: a converted command failed (timeouts and "nothing yet" aside) */
static void failed(unsigned int cmd32, long r, const void *p, size_t n)
{
	char what[40];

	if (compat_dbg < 2 || r >= 0 || r == -4 || r == -EAGAIN || !p)
		return;
	snprintf(what, sizeof(what), "ioctl %#x returned %ld", cmd32, r);
	dump32(what, p, n);
}

#define VPD32_SET_GRAPH			_IOWR('V', 1, char[VPD32_GRAPH])
#define VPD32_POLL			_IOWR('V', 3, char[12])
#define VPD32_GET_COPY_MULTI_DOUT	_IOWR('V', 4, char[8])
#define VPD32_PUT_COPY_MULTI_DIN	_IOWR('V', 5, char[12])
#define VPD32_UPDATE_ENTITY_SETTING	_IOWR('V', 6, char[VPD32_UPDATE])
#define VPD32_PULL_OUT_BUFFER		_IOWR('V', 24, char[256])
#define VPD32_GET_HDAL_DDR_INFO		_IOWR('V', 87, char[16])
static_assert(VPD32_SET_GRAPH == 0xc0485601 && VPD32_POLL == 0xc00c5603 &&
	      VPD32_GET_COPY_MULTI_DOUT == 0xc0085604 && VPD32_PUT_COPY_MULTI_DIN == 0xc00c5605 &&
	      VPD32_UPDATE_ENTITY_SETTING == 0xc2385606 && VPD32_PULL_OUT_BUFFER == 0xc1005618 &&
	      VPD32_GET_HDAL_DDR_INFO == 0xc0105657, "the AArch32 numbers (vpd_abi.c)");

/* the native handler on a converted structure (and its converted array) */
static long kcall(struct file *f, unsigned int cmd, void *k, void *array)
{
	return vpd_kernel_ioctl(f, cmd, k, array);
}

/* a vpe group: the native handler reads the converted entries in place, in order */
static_assert(VPD32_VPE_GROUP == VPD_MAX_VPE_GROUP, "the native handler's group size");

/* ---- one structure ---- */

/* a v2.132 structure (x) into the v2.133 image b32 */
static void v2132_in(const struct vpd_compat_v2132 *x, const void *raw, void *b32, size_t n32)
{
	if (x->flags & VPD_CV_ENC)
		vpd_enc_from_v2132(b32, raw);
	else
		vpd_usr_from_v2132(b32, n32, raw, x->size, x->bufs, x->nbuf);
}

/*
 * c: the command (v2.133 layout); x: NULL, or the v2.132 layout the caller
 * sent instead (expanded to the v2.133 image first, and back).
 */
static long conv_cmd(struct file *f, const struct vpd_compat_cmd *c,
		     const struct vpd_compat_v2132 *x, void __user *u)
{
	size_t n32 = c->size32, n64 = vpd_seg_size(c->seg, 1), nraw = x ? x->size : n32;
	unsigned int groups = c->flags & VPD_CC_VPE ? VPD32_VPE_GROUP : 1, i = 0;
	unsigned char *b32, *b64, *raw;
	long r = -ENOMEM;

	b32 = kzalloc(n32, GFP_KERNEL);
	raw = x ? kzalloc(nraw, GFP_KERNEL) : b32;
	b64 = kcalloc(groups, n64, GFP_KERNEL);
	if (!b32 || !raw || !b64)
		goto out;
	if (c->flags & VPD_CC_VPE) {
		/*
		 * The job group: the first trigger and the ones its p_next
		 * names, or (p_next 0, vpe_num > 1) the vpe_num entries that
		 * follow it, as libhdal sends them (the native handler's rule)
		 */
		void __user *src = u;
		usr_proc_trigger_vpe_t *t = (void *)b64;
		unsigned long next;
		int consecutive = 0;

		for (;;) {
			r = -EFAULT;
			if (copy_from_user(raw, src, nraw))
				goto out;
			if (x)
				v2132_in(x, raw, b32, n32);
			vpd_seg_in(c->seg, b32, &t[i]);
			t[i].vpe_slice = VPLIB_NULL_VALUE;	/* not in the AArch32 layout */
			next = t[i].p_next;
			i++;
			if (i == 1)
				consecutive = !next && t[0].vpe_num > 1;
			if (i >= groups)
				break;
			if (consecutive ? i >= t[0].vpe_num :
					  !next || (c->cmd == USR_PROC_PUSH_LIST_VPE && i >= t[0].vpe_num))
				break;
			src = consecutive ? (char __user *)u + i * nraw : compat_ptr(next);
		}
		for (groups = 0; groups < i; groups++)
			t[groups].p_next = groups + 1 < i ? (unsigned long)&t[groups + 1] : 0;
		r = kcall(f, c->cmd, b64, NULL);
		failed(x ? vpd_compat_v2132_cmd32(x) : vpd_compat_cmd32(c), r, raw, nraw);	/* the last job read */
		goto out;	/* nothing comes back */
	}
	r = -EFAULT;
	if (copy_from_user(raw, u, nraw))
		goto out;
	if (x)
		v2132_in(x, raw, b32, n32);
	vpd_seg_in(c->seg, b32, b64);
	r = kcall(f, c->cmd, b64, NULL);
	failed(x ? vpd_compat_v2132_cmd32(x) : vpd_compat_cmd32(c), r, raw, nraw);	/* before it is overwritten */
	if (x && (x->flags & VPD_CV_ENC)) {
		/* the synchronous result only: bitstream length and slice type (as the AArch32 build) */
		vpd_seg_out(c->seg, b64, b32);
		if (copy_to_user((char __user *)u + VPD_V2132_ENC_OUT_OFS, b32 + VPD32_ENC_OUT, 8))
			r = -EFAULT;
	} else if ((_IOC_DIR(c->cmd) & _IOC_READ) || (c->flags & VPD_CC_OUT)) {
		vpd_seg_out(c->seg, b64, b32);
		if (x)
			vpd_usr_to_v2132(raw, nraw, b32, n32, x->bufs, x->nbuf);
		if (copy_to_user(u, raw, nraw))
			r = -EFAULT;
	}
out:
	kfree(b64);
	if (raw != b32)
		kfree(raw);
	kfree(b32);
	return r;
}

/* ---- graphs ---- */

static long set_graph32(struct file *f, void __user *u)
{
	unsigned int hd[VPD32_GRAPH / 4], len32, len64;
	struct vpd_compat_err e;
	void *g32 = NULL, *g64 = NULL;
	unsigned int *o64 = NULL;
	long r;

	if (copy_from_user(hd, u, sizeof(hd)))
		return -EFAULT;
	len32 = hd[VPD32_GRAPH_LEN / 4];
	/* the AArch32 build's limits, at the caller's size */
	if (len32 < VPD32_GRAPH || len32 >= vpd_graph_max_len(hd[VPD32_GRAPH_TYPE / 4]))
		return refuse("set_graph", "len (the graph type's limit)", VPD32_GRAPH_LEN, len32,
			      vpd_graph_max_len(hd[VPD32_GRAPH_TYPE / 4]), hd, sizeof(hd), -EINVAL);
	g32 = kvmalloc(len32, GFP_KERNEL);
	o64 = kvmalloc(VPD_COMPAT_GRAPH_SCRATCH(len32), GFP_KERNEL);
	r = -ENOMEM;
	if (!g32 || !o64)
		goto out;
	r = -EFAULT;
	if (copy_from_user(g32, u, len32))
		goto out;
	r = -EINVAL;
	memset(&e, 0, sizeof(e));
	if (vpd_compat_graph(g32, len32, o64, NULL, 0, &len64, &e)) {
		refused("set_graph", &e, g32, len32);
		goto out;
	}
	g64 = kvmalloc(len64, GFP_KERNEL);
	r = -ENOMEM;
	if (!g64)
		goto out;
	r = -EINVAL;
	if (vpd_compat_graph(g32, len32, o64, g64, len64, &len64, &e)) {
		refused("set_graph", &e, g32, len32);
		goto out;
	}
	r = kcall(f, VPD_SET_GRAPH, g64, NULL);
	if (r && compat_dbg) {
		/* the native check refused the converted form (its line says why) */
		dump32("set_graph: the caller's description", g32, len32);
		pr_err("vpd: set_graph: converted, %u bytes:\n", len64);
		print_hex_dump(KERN_ERR, "vpd64 ", DUMP_PREFIX_OFFSET, 16, 4, g64,
			       min_t(size_t, len64, DUMP_MAX), false);
	}
	if (!r && put_user(((vpd_graph_t *)g64)->id,
			   (int __user *)((char __user *)u + VPD32_GRAPH_ID)))
		r = -EFAULT;
out:
	kvfree(g64);
	kvfree(o64);
	kvfree(g32);
	return r;
}

/*
 * AArch32: magic 0, len 4, channel_fd 8, id 28, entity 32, entity_offs 564,
 * the entity data at entity_offs. The AArch32 build's checks, at the
 * caller's sizes; the native handler checks magic and type again.
 */
static long update_entity32(struct file *f, void __user *u)
{
	unsigned char *u32 = NULL, *n = NULL;
	unsigned int len32, offs, type, nlen;
	int s32, s64;
	long r;

	if (get_user(len32, (unsigned int __user *)((char __user *)u + VPD32_UPDATE_LEN)))
		return -EFAULT;
	if (len32 < VPD32_UPDATE || len32 > VPD32_UPDATE + 8192)
		return compat_dbg ? refuse("update_entity", "len", VPD32_UPDATE_LEN, len32,
					   VPD32_UPDATE, NULL, 0, -EINVAL) : -EINVAL;
	u32 = kmalloc(len32, GFP_KERNEL);
	r = -ENOMEM;
	if (!u32)
		goto out;
	r = -EFAULT;
	if (copy_from_user(u32, u, len32))
		goto out;
	memcpy(&type, u32 + VPD32_UPDATE_ENTITY, 4);
	memcpy(&offs, u32 + VPD32_UPDATE_DATA_OFFS, 4);
	s32 = vpd_compat_entity_size(type);
	s64 = vpd_entity_data_size(type);
	r = -EINVAL;
	if (s32 < 0 || s64 < 0) {
		refuse("update_entity", "entity type", VPD32_UPDATE_ENTITY, type,
		       VPD_TOTAL_ENTITY_CNT, u32, len32, 0);
		goto out;
	}
	if (offs < VPD32_UPDATE_DATA_OFFS || offs > len32 || len32 - offs < (unsigned int)s32 ||
	    VPD32_UPDATE_DATA_OFFS + s32 > len32) {
		refuse("update_entity", "entity_offs (data outside len)", VPD32_UPDATE_DATA_OFFS,
		       offs, len32, u32, len32, 0);
		goto out;
	}
	nlen = sizeof(vpd_update_entity_t) + s64;
	n = kzalloc(nlen, GFP_KERNEL);
	r = -ENOMEM;
	if (!n)
		goto out;
	memcpy(n, u32, VPD32_UPDATE_CHFD);	/* magic, len */
	vpd_seg_in(vpd_seg_chfd, u32 + VPD32_UPDATE_CHFD,
		   n + offsetof(vpd_update_entity_t, channel_fd));
	memcpy(n + offsetof(vpd_update_entity_t, id), u32 + VPD32_UPDATE_ID, 4);
	vpd_seg_in(vpd_seg_entity, u32 + VPD32_UPDATE_ENTITY,
		   n + offsetof(vpd_update_entity_t, entity));
	vpd_compat_entity_in(type, u32 + offs, n + sizeof(vpd_update_entity_t));
	((vpd_update_entity_t *)n)->len = nlen;
	((vpd_update_entity_t *)n)->entity_offs = sizeof(vpd_update_entity_t);
	r = kcall(f, VPD_UPDATE_ENTITY_SETTING, n, NULL);
	failed(VPD32_UPDATE_ENTITY_SETTING, r, u32, len32);
out:
	kfree(n);
	kfree(u32);
	return r;
}

/* ---- arrays behind a pointer ---- */

/* VPD_POLL: { timeout_ms, nr_poll, poll_objs } and nr_poll 56-byte objects */
static long poll32(struct file *f, void __user *u)
{
	u32 h[3];
	vpd_poll_t p;
	unsigned char *a32 = NULL, *a64 = NULL;
	unsigned int i;
	long r;

	if (copy_from_user(h, u, sizeof(h)))
		return -1;	/* as the native handler */
	if (!h[1] || h[1] > VPD32_MAX_MULTI)
		return compat_dbg ? refuse("poll", "nr_poll", 4, h[1], VPD32_MAX_MULTI, h,
					   sizeof(h), -1) : -1;
	a32 = kvmalloc_array(h[1], VPD32_POLL_OBJ, GFP_KERNEL);
	a64 = kvcalloc(h[1], sizeof(vpd_poll_obj_t), GFP_KERNEL);
	r = -ENOMEM;
	if (!a32 || !a64)
		goto out;
	r = -EFAULT;
	if (copy_from_user(a32, compat_ptr(h[2]), h[1] * VPD32_POLL_OBJ))
		goto out;
	for (i = 0; i < h[1]; i++)
		vpd_seg_in(vpd_seg_pollobj, a32 + i * VPD32_POLL_OBJ, a64 + i * sizeof(vpd_poll_obj_t));
	p.timeout_ms = (int)h[0];
	p.nr_poll = h[1];
	p.poll_objs = 0;	/* the array goes alongside */
	r = kcall(f, VPD_POLL, &p, a64);
	for (i = 0; i < h[1]; i++)
		vpd_seg_out(vpd_seg_pollobj, a64 + i * sizeof(vpd_poll_obj_t), a32 + i * VPD32_POLL_OBJ);
	if (copy_to_user(compat_ptr(h[2]), a32, h[1] * VPD32_POLL_OBJ))
		r = -1;
out:
	kvfree(a64);
	kvfree(a32);
	return r;
}

/*
 * VPD_GET_COPY_MULTI_DOUT: { nr_bs, multi_bs } and nr_bs entries of the
 * AArch32 build vendor_build names (v2.133: 480 bytes; v2.132: 456, its
 * 232-byte dout after the same 224 private bytes, vpd_dout_*_v2132)
 */
static long getcp32(struct file *f, void __user *u)
{
	u32 h[2];
	vpd_get_copy_multi_bs_t g;
	int v2132 = vpd_compat_din_v2132;
	unsigned int es = v2132 ? VPD_V2132_MULTI_DOUT : VPD32_MULTI_DOUT;
	unsigned int po = VPD32_MULTI_DOUT - VPD32_DOUT;	/* the private part */
	unsigned char *a32 = NULL, *a64 = NULL, e[VPD32_MULTI_DOUT];
	unsigned int i;
	long r;

	if (copy_from_user(h, u, sizeof(h)))
		return -1;
	if (!h[0] || h[0] > VPD32_MAX_MULTI)
		return compat_dbg ? refuse("get_copy_multi_dout", "nr_bs", 0, h[0],
					   VPD32_MAX_MULTI, h, sizeof(h), -1) : -1;
	a32 = kvmalloc_array(h[0], es, GFP_KERNEL);
	a64 = kvcalloc(h[0], sizeof(vpd_multi_dout_t), GFP_KERNEL);
	r = -1;
	if (!a32 || !a64 || copy_from_user(a32, compat_ptr(h[1]), h[0] * es))
		goto out;
	for (i = 0; i < h[0]; i++) {
		const unsigned char *s32 = a32 + i * es;

		if (v2132) {
			memcpy(e, s32, po);
			vpd_dout_from_v2132(e + po, s32 + po);
			s32 = e;
		}
		vpd_seg_in(vpd_seg_mdout, s32, a64 + i * sizeof(vpd_multi_dout_t));
	}
	g.nr_bs = h[0];
	g.multi_bs = 0;
	r = kcall(f, VPD_GET_COPY_MULTI_DOUT, &g, a64);
	for (i = 0; i < h[0]; i++) {
		unsigned char *d32 = a32 + i * es;

		if (v2132) {
			memcpy(e, d32, po);
			vpd_dout_from_v2132(e + po, d32 + po);
			vpd_seg_out(vpd_seg_mdout, a64 + i * sizeof(vpd_multi_dout_t), e);
			memcpy(d32, e, po);
			vpd_dout_to_v2132(d32 + po, e + po);
		} else {
			vpd_seg_out(vpd_seg_mdout, a64 + i * sizeof(vpd_multi_dout_t), d32);
		}
	}
	if (copy_to_user(compat_ptr(h[1]), a32, h[0] * es))
		r = -1;
out:
	kvfree(a64);
	kvfree(a32);
	return r;
}

/*
 * VPD_PUT_COPY_MULTI_DIN: { nr_bs, timeout_ms, multi_bs } and nr_bs entries
 * of the AArch32 build vendor_build names (v2.133: 192 bytes, v2.132: 176)
 */
static long putcp32(struct file *f, void __user *u)
{
	u32 h[3];
	vpd_put_copy_multi_bs_t p;
	unsigned int es = vpd_compat_din_v2132 ? VPD32_MULTI_DIN_V2132 : VPD32_MULTI_DIN_V2133;
	unsigned char *a32 = NULL;
	vpd_multi_din_v2132_t *a64 = NULL;
	unsigned int i;
	long r;

	if (copy_from_user(h, u, sizeof(h)))
		return -1;
	if (!h[0] || h[0] > VPD32_MAX_MULTI)
		return compat_dbg ? refuse("put_copy_multi_din", "nr_bs", 0, h[0],
					   VPD32_MAX_MULTI, h, sizeof(h), -1) : -1;
	a32 = kvmalloc_array(h[0], es, GFP_KERNEL);
	a64 = kvcalloc(h[0], sizeof(*a64), GFP_KERNEL);
	r = -1;
	if (!a32 || !a64 || copy_from_user(a32, compat_ptr(h[2]), h[0] * es))
		goto out;
	for (i = 0; i < h[0]; i++)
		vpd_compat_din_in(a32 + i * es, vpd_compat_din_v2132, &a64[i]);
	p.nr_bs = h[0];
	p.timeout_ms = (int)h[1];
	p.multi_bs = 0;
	r = kcall(f, VPD_PUT_COPY_MULTI_DIN, &p, a64);
	failed(VPD32_PUT_COPY_MULTI_DIN, r, a32, (size_t)h[0] * es);
	for (i = 0; i < h[0]; i++)
		vpd_compat_din_out(&a64[i], vpd_compat_din_v2132, a32 + i * es);
	if (copy_to_user(compat_ptr(h[2]), a32, h[0] * es))
		r = -1;
out:
	kvfree(a64);
	kvfree(a32);
	return r;
}

/* VPD_PULL_OUT_BUFFER: the number says 256 bytes, 520 are copied */
static long pull32(struct file *f, void __user *u)
{
	unsigned char *p32;
	vpd_pull_t *n;
	long r = -ENOMEM;

	p32 = kmalloc(VPD32_PULL, GFP_KERNEL);
	n = kmalloc(sizeof(*n), GFP_KERNEL);
	if (!p32 || !n)
		goto out;
	r = -EFAULT;
	if (copy_from_user(p32, u, VPD32_PULL))
		goto out;
	vpd_compat_pull_in(p32, n);
	r = kcall(f, VPD_PULL_OUT_BUFFER, n, NULL);
	failed(VPD32_PULL_OUT_BUFFER, r, p32, VPD32_PULL);
	vpd_compat_pull_out(n, p32);
	if (copy_to_user(u, p32, VPD32_PULL))
		r = -EFAULT;
out:
	kfree(n);
	kfree(p32);
	return r;
}

/*
 * v2.132: VPD_PULL_OUT_BUFFER / VPD_RELEASE_OUT_BUFFER under numbers of
 * their own (both say 248 bytes); the pull's buffer is 456 bytes, its
 * release takes the 232-byte dout (vpd_lib.h). Through the v2.133 images
 * of both, as the AArch32 build serves them.
 */
#define VPD32_PULL_OUT_BUFFER_V2132	_IOC(_IOC_READ | _IOC_WRITE, 'V', 24, 248)
#define VPD32_RELEASE_OUT_BUFFER_V2132	_IOC(_IOC_READ | _IOC_WRITE, 'V', 25, 248)

static long pull32_v2132(struct file *f, void __user *u)
{
	unsigned char *p32, *o;
	vpd_pull_t *n;
	long r = -ENOMEM;

	p32 = kzalloc(VPD32_PULL, GFP_KERNEL);
	o = kzalloc(VPD_V2132_PULL_SIZE, GFP_KERNEL);
	n = kmalloc(sizeof(*n), GFP_KERNEL);
	if (!p32 || !o || !n)
		goto out;
	r = 0;			/* as the AArch32 build: nothing read, nothing done */
	if (copy_from_user(o, u, VPD_V2132_PULL_SIZE))
		goto out;
	vpd_compat_pull_from_v2132(o, p32);
	vpd_compat_pull_in(p32, n);
	r = kcall(f, VPD_PULL_OUT_BUFFER, n, NULL);
	failed(VPD32_PULL_OUT_BUFFER_V2132, r, p32, VPD32_PULL);
	if (r)
		goto out;
	vpd_compat_pull_out(n, p32);
	vpd_compat_pull_to_v2132(p32, o);
	if (copy_to_user(u, o, VPD_V2132_PULL_SIZE))
		r = -EFAULT;
out:
	kfree(n);
	kfree(o);
	kfree(p32);
	return r;
}

static long release32_v2132(struct file *f, void __user *u)
{
	unsigned char d132[VPD_V2132_DOUT_SIZE], d32[VPD32_DOUT];
	vpd_get_copy_dout_t d;
	long r;

	if (copy_from_user(d132, u, sizeof(d132)))
		return 0;	/* as the AArch32 build */
	vpd_dout_from_v2132(d32, d132);
	memset(&d, 0, sizeof(d));
	vpd_seg_in(vpd_seg_dout, d32, &d);
	r = kcall(f, VPD_RELEASE_OUT_BUFFER, &d, NULL);
	failed(VPD32_RELEASE_OUT_BUFFER_V2132, r, d132, sizeof(d132));
	return r;
}

/* VPD_GET_HDAL_DDR_INFO: the 32 words of VPD_SET_MEM_INIT's tail */
static long ddr_info32(struct file *f, void __user *u)
{
	unsigned long w[32];
	u32 v[32];
	long r;
	int i;

	memset(w, 0, sizeof(w));
	r = kcall(f, VPD_GET_HDAL_DDR_INFO, w, NULL);
	if (r)
		return r;
	for (i = 0; i < 32; i++)
		v[i] = w[i];
	return copy_to_user(u, v, sizeof(v)) ? -EFAULT : 0;
}

/* ---- the entry ---- */

long vpd_compat_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *u = compat_ptr(arg);
	const struct vpd_compat_cmd *c;
	const struct vpd_compat_v2132 *x;
	long r;

	switch (cmd) {
	case VPD32_PULL_OUT_BUFFER_V2132:	return pull32_v2132(f, u);
	case VPD32_RELEASE_OUT_BUFFER_V2132:	return release32_v2132(f, u);
	case VPD32_SET_GRAPH:			return set_graph32(f, u);
	case VPD32_UPDATE_ENTITY_SETTING:	return update_entity32(f, u);
	case VPD32_POLL:			return poll32(f, u);
	case VPD32_GET_COPY_MULTI_DOUT:		return getcp32(f, u);
	case VPD32_PUT_COPY_MULTI_DIN:		return putcp32(f, u);
	case VPD32_PULL_OUT_BUFFER:		return pull32(f, u);
	case VPD32_GET_HDAL_DDR_INFO:		return ddr_info32(f, u);
	}
	x = vpd_compat_find_v2132(cmd, vpd_compat_din_v2132);
	if (x) {
		c = vpd_compat_find_native(x->cmd);
		return c ? conv_cmd(f, c, x, u) : -ENOTTY;
	}
	c = vpd_compat_find(cmd);
	if (c)
		return conv_cmd(f, c, NULL, u);
	r = vpd_native_ioctl(f, cmd, (unsigned long)u);	/* laid out alike */
	if (compat_dbg >= 2 && r < 0 && r != -4 && r != -EAGAIN && (_IOC_DIR(cmd) & _IOC_WRITE)) {
		unsigned char b[DUMP_MAX];
		size_t n = min_t(size_t, _IOC_SIZE(cmd), sizeof(b));

		if (!copy_from_user(b, u, n))
			failed(cmd, r, b, n);
	}
	return r;
}

/* every list against both numbers: the module does not load on a mismatch */
int vpd_compat_check(void)
{
	unsigned int i;
	int bad = 0;

	for (i = 0; i < vpd_compat_ncmds; i++) {
		const struct vpd_compat_cmd *c = &vpd_compat_cmds[i];

		if (vpd_seg_size(c->seg, 0) != c->size32 ||
		    vpd_seg_size(c->seg, 1) != _IOC_SIZE(c->cmd)) {
			pr_err("open_vpd: 32-bit layout of %#x: %zu/%zu, want %u/%u\n", c->cmd,
			       vpd_seg_size(c->seg, 0), vpd_seg_size(c->seg, 1), c->size32,
			       _IOC_SIZE(c->cmd));
			bad = 1;
		}
	}
	for (i = 0; i < vpd_compat_v2132_ncmds; i++) {
		const struct vpd_compat_v2132 *x = &vpd_compat_v2132_cmds[i];
		const struct vpd_compat_cmd *c = vpd_compat_find_native(x->cmd);

		/* the v2.133 entry it expands to, a word less per buffer (+ force_keyframe) */
		if (!c || (x->flags & VPD_CV_SAME ? x->size != c->size32 :
			   x->size + x->nbuf * 4 + (x->flags & VPD_CV_ENC ? 4 : 0) > c->size32 ||
			   vpd_compat_v2132_cmd32(x) == vpd_compat_cmd32(c))) {
			pr_err("open_vpd: v2.132 layout of %#x does not match\n", x->cmd);
			bad = 1;
		}
	}
	if (vpd_seg_size(vpd_seg_mdout, 0) != VPD32_MULTI_DOUT ||
	    vpd_seg_size(vpd_seg_mdout, 1) != sizeof(vpd_multi_dout_t) ||
	    vpd_seg_size(vpd_seg_pollobj, 0) != VPD32_POLL_OBJ ||
	    vpd_seg_size(vpd_seg_pollobj, 1) != sizeof(vpd_poll_obj_t) ||
	    vpd_seg_size(vpd_seg_graph, 0) != VPD32_GRAPH ||
	    vpd_seg_size(vpd_seg_graph, 1) != sizeof(vpd_graph_t) ||
	    vpd_seg_size(vpd_seg_entity, 0) != VPD32_ENTITY ||
	    vpd_seg_size(vpd_seg_entity, 1) != sizeof(vpd_entity_t) ||
	    vpd_seg_size(vpd_seg_sig, 0) != VPD32_SIG ||
	    vpd_seg_size(vpd_seg_sig, 1) != sizeof(vpd_sig_info_t)) {
		pr_err("open_vpd: 32-bit layouts do not match\n");
		bad = 1;
	}
	return bad ? -EINVAL : 0;
}

#endif /* NVT_HAVE_COMPAT */
