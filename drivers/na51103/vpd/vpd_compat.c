// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd in AArch64: 32-bit callers (the AArch32 libhdal on the AArch64
 * kernel). Their ioctls carry the AArch32 numbers and layouts (vpd_abi.c's
 * 32-bit pins); each one that differs is converted (vpd_compat_lib.c) into
 * a kernel buffer in the native layout, run through the one native handler
 * with the address limit raised, so that its copy_{from,to}_user() reach
 * the kernel buffer, and converted back -- as NA51068's front does with
 * its own ABI (vpd_abi68.c). User pointers inside the structures still
 * name the caller's memory, which those copies reach as before (no PAN on
 * these Cortex-A53 kernels: CONFIG_ARM64_PAN is off, CONFIG_SET_FS on).
 * Commands laid out alike pass straight through.
 */
#include <linux/kernel.h>
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <nvt_compat.h>
#include "vpd_int.h"
#include "vpd_compat_lib.h"

#if NVT_HAVE_COMPAT

#if defined(CONFIG_ARM64_PAN) || !defined(CONFIG_SET_FS)
#error "the 32-bit front needs set_fs() and no PAN (see the top of this file)"
#endif

#define VPD32_MAX_MULTI		256	/* as the native handler */
#define VPD32_VPE_GROUP		16
#define VPD32_GRAPH_MAX		0x1000000

static long kcall(struct file *f, unsigned int cmd, void *k)
{
	mm_segment_t fs = get_fs();
	long r;

	set_fs(KERNEL_DS);
	r = vpd_native_ioctl(f, cmd, (unsigned long)k);
	set_fs(fs);
	return r;
}

/* ---- one structure ---- */

static long conv_cmd(struct file *f, const struct vpd_compat_cmd *c, void __user *u)
{
	size_t n32 = c->size32, n64 = vpd_seg_size(c->seg, 1);
	unsigned int groups = c->flags & VPD_CC_VPE ? VPD32_VPE_GROUP : 1, i = 0;
	unsigned char *b32, *b64;
	long r = -ENOMEM;

	b32 = kzalloc(n32, GFP_KERNEL);
	b64 = kcalloc(groups, n64, GFP_KERNEL);
	if (!b32 || !b64)
		goto out;
	if (c->flags & VPD_CC_VPE) {
		/* the job group: the first trigger and the ones its p_next names */
		void __user *src = u;
		usr_proc_trigger_vpe_t *t = (void *)b64;
		unsigned long next;

		do {
			r = -EFAULT;
			if (copy_from_user(b32, src, n32))
				goto out;
			vpd_seg_in(c->seg, b32, &t[i]);
			t[i].vpe_slice = VPLIB_NULL_VALUE;	/* not in the AArch32 layout */
			next = t[i].p_next;
			src = compat_ptr(next);
			i++;
		} while (next && i < groups &&
			 (c->cmd != USR_PROC_PUSH_LIST_VPE || i < t[0].vpe_num));
		for (groups = 0; groups < i; groups++)
			t[groups].p_next = groups + 1 < i ? (unsigned long)&t[groups + 1] : 0;
		r = kcall(f, c->cmd, b64);
		goto out;	/* nothing comes back */
	}
	r = -EFAULT;
	if (copy_from_user(b32, u, n32))
		goto out;
	vpd_seg_in(c->seg, b32, b64);
	r = kcall(f, c->cmd, b64);
	if ((_IOC_DIR(c->cmd) & _IOC_READ) || (c->flags & VPD_CC_OUT)) {
		vpd_seg_out(c->seg, b64, b32);
		if (copy_to_user(u, b32, n32))
			r = -EFAULT;
	}
out:
	kfree(b64);
	kfree(b32);
	return r;
}

/* ---- graphs ---- */

static long set_graph32(struct file *f, void __user *u)
{
	unsigned int len32, len64, cap;
	void *g32 = NULL, *g64 = NULL;
	long r;

	if (get_user(len32, (unsigned int __user *)((char __user *)u + 24)))
		return -EFAULT;
	if (len32 < VPD32_GRAPH || len32 > VPD32_GRAPH_MAX)
		return -EINVAL;
	cap = vpd_compat_graph_cap(len32);
	g32 = kvmalloc(len32, GFP_KERNEL);
	g64 = kvmalloc(cap, GFP_KERNEL);
	r = -ENOMEM;
	if (!g32 || !g64)
		goto out;
	r = -EFAULT;
	if (copy_from_user(g32, u, len32))
		goto out;
	r = -EINVAL;
	if (vpd_compat_graph(g32, len32, g64, cap, &len64)) {
		vpd_err("set_graph (32-bit): bad description\n");
		goto out;
	}
	r = kcall(f, VPD_SET_GRAPH, g64);
	if (!r && put_user(((vpd_graph_t *)g64)->id, (int __user *)((char __user *)u + 28)))
		r = -EFAULT;
out:
	kvfree(g64);
	kvfree(g32);
	return r;
}

/*
 * AArch32: magic 0, len 4, id 8, channel_fd 12, entity 32, entity_offs 564,
 * the entity data at entity_offs.
 */
static long update_entity32(struct file *f, void __user *u)
{
	unsigned char *u32 = NULL, *n = NULL;
	unsigned int len32, offs, type, nlen;
	int s32, s64;
	long r;

	if (get_user(len32, (unsigned int __user *)((char __user *)u + 4)))
		return -EFAULT;
	if (len32 < VPD32_UPDATE || len32 > VPD32_UPDATE + 8192)
		return -EINVAL;
	u32 = kmalloc(len32, GFP_KERNEL);
	r = -ENOMEM;
	if (!u32)
		goto out;
	r = -EFAULT;
	if (copy_from_user(u32, u, len32))
		goto out;
	memcpy(&type, u32 + 32, 4);
	memcpy(&offs, u32 + 564, 4);
	s32 = vpd_compat_entity_size(type);
	s64 = vpd_entity_data_size(type);
	r = -EINVAL;
	if (s32 < 0 || s64 < 0 || offs < 564 || offs + s32 > len32)
		goto out;
	nlen = sizeof(vpd_update_entity_t) + s64;
	n = kzalloc(nlen, GFP_KERNEL);
	r = -ENOMEM;
	if (!n)
		goto out;
	memcpy(n, u32, 12);
	vpd_seg_in(vpd_seg_chfd, u32 + 12, n + offsetof(vpd_update_entity_t, channel_fd));
	vpd_seg_in(vpd_seg_entity, u32 + 32, n + offsetof(vpd_update_entity_t, entity));
	vpd_compat_entity_in(type, u32 + offs, n + sizeof(vpd_update_entity_t));
	((vpd_update_entity_t *)n)->len = nlen;
	((vpd_update_entity_t *)n)->entity_offs = sizeof(vpd_update_entity_t);
	r = kcall(f, VPD_UPDATE_ENTITY_SETTING, n);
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
		return -EFAULT;
	if (!h[1] || h[1] > VPD32_MAX_MULTI)
		return -1;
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
	p.poll_objs = (unsigned long)a64;
	r = kcall(f, VPD_POLL, &p);
	for (i = 0; i < h[1]; i++)
		vpd_seg_out(vpd_seg_pollobj, a64 + i * sizeof(vpd_poll_obj_t), a32 + i * VPD32_POLL_OBJ);
	if (copy_to_user(compat_ptr(h[2]), a32, h[1] * VPD32_POLL_OBJ))
		r = -1;
out:
	kvfree(a64);
	kvfree(a32);
	return r;
}

/* VPD_GET_COPY_MULTI_DOUT: { nr_bs, multi_bs } and nr_bs 480-byte entries */
static long getcp32(struct file *f, void __user *u)
{
	u32 h[2];
	vpd_get_copy_multi_bs_t g;
	unsigned char *a32 = NULL, *a64 = NULL;
	unsigned int i;
	long r;

	if (copy_from_user(h, u, sizeof(h)))
		return -1;
	if (!h[0] || h[0] > VPD32_MAX_MULTI)
		return -1;
	a32 = kvmalloc_array(h[0], VPD32_MULTI_DOUT, GFP_KERNEL);
	a64 = kvcalloc(h[0], sizeof(vpd_multi_dout_t), GFP_KERNEL);
	r = -1;
	if (!a32 || !a64 || copy_from_user(a32, compat_ptr(h[1]), h[0] * VPD32_MULTI_DOUT))
		goto out;
	for (i = 0; i < h[0]; i++)
		vpd_seg_in(vpd_seg_mdout, a32 + i * VPD32_MULTI_DOUT,
			   a64 + i * sizeof(vpd_multi_dout_t));
	g.nr_bs = h[0];
	g.multi_bs = (unsigned long)a64;
	r = kcall(f, VPD_GET_COPY_MULTI_DOUT, &g);
	for (i = 0; i < h[0]; i++)
		vpd_seg_out(vpd_seg_mdout, a64 + i * sizeof(vpd_multi_dout_t),
			    a32 + i * VPD32_MULTI_DOUT);
	if (copy_to_user(compat_ptr(h[1]), a32, h[0] * VPD32_MULTI_DOUT))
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
		return -1;
	a32 = kvmalloc_array(h[0], es, GFP_KERNEL);
	a64 = kvcalloc(h[0], sizeof(*a64), GFP_KERNEL);
	r = -1;
	if (!a32 || !a64 || copy_from_user(a32, compat_ptr(h[2]), h[0] * es))
		goto out;
	for (i = 0; i < h[0]; i++)
		vpd_compat_din_in(a32 + i * es, vpd_compat_din_v2132, &a64[i]);
	p.nr_bs = h[0];
	p.timeout_ms = (int)h[1];
	p.multi_bs = (unsigned long)a64;
	r = kcall(f, VPD_PUT_COPY_MULTI_DIN, &p);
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
	r = kcall(f, VPD_PULL_OUT_BUFFER, n);
	vpd_compat_pull_out(n, p32);
	if (copy_to_user(u, p32, VPD32_PULL))
		r = -EFAULT;
out:
	kfree(n);
	kfree(p32);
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
	r = kcall(f, VPD_GET_HDAL_DDR_INFO, w);
	if (r)
		return r;
	for (i = 0; i < 32; i++)
		v[i] = w[i];
	return copy_to_user(u, v, sizeof(v)) ? -EFAULT : 0;
}

/* ---- the entry ---- */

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

long vpd_compat_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *u = compat_ptr(arg);
	const struct vpd_compat_cmd *c;

	switch (cmd) {
	case VPD32_SET_GRAPH:			return set_graph32(f, u);
	case VPD32_UPDATE_ENTITY_SETTING:	return update_entity32(f, u);
	case VPD32_POLL:			return poll32(f, u);
	case VPD32_GET_COPY_MULTI_DOUT:		return getcp32(f, u);
	case VPD32_PUT_COPY_MULTI_DIN:		return putcp32(f, u);
	case VPD32_PULL_OUT_BUFFER:		return pull32(f, u);
	case VPD32_GET_HDAL_DDR_INFO:		return ddr_info32(f, u);
	}
	c = vpd_compat_find(cmd);
	if (c)
		return conv_cmd(f, c, u);
	return vpd_native_ioctl(f, cmd, (unsigned long)u);	/* laid out alike */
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
