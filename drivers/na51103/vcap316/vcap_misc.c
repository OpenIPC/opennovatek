// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: /dev/vcap0, a misc device whose 50 ioctls are thin
 * wrappers of the kdrv API (docs/vcap316-sw.md section 4). Every structure
 * starts with the version 0x301; failures are -EFAULT, as the vendor's.
 */
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "vcap_int.h"

#define VCAP_IOC_MAGIC	'V'

static int vcap_misc_open(struct inode *inode, struct file *file)
{
	struct vcap_host *h = vcap_hosts[0];

	if (!h)
		return -EINVAL;
	file->private_data = h;
	return 0;
}

static int vcap_misc_release(struct inode *inode, struct file *file)
{
	return 0;
}

/* the index bytes most structures carry after the version */
struct idx4 {
	u32 version;
	u8 chip, vcap, vi, ch;
};

static long dispatch(unsigned int cmd, void *buf)
{
	struct idx4 *x = buf;
	u8 c = x->chip, v = x->vcap, vi = x->vi, ch = x->ch;

	switch (cmd) {
	case VCAP_IOC_HW_ABILITY:
		return vcap_kdrv_get_hw_ability(buf);
	case VCAP_IOC_HW_LIMIT:
		return vcap_kdrv_get_hw_limit(buf);
	case VCAP_IOC_HOST_INIT: {
		struct vcap_ioc_host_t *h = buf;

		return vcap_kdrv_host_init(h->host, h);
	}
	case VCAP_IOC_HOST_UNINIT:
		vcap_kdrv_host_uninit(((struct vcap_ioc_host_id_t *)buf)->host);
		return 0;
	case VCAP_IOC_VG_FD_MAKE: {
		struct vcap_ioc_vg_fd_t *f = buf;

		f->fd = vcap_kdrv_vg_fd_make(f->chip, f->vcap, f->vi, f->ch, f->path);
		return f->fd ? 0 : -1;
	}
	case VCAP_IOC_VG_FD_CONVERT: {
		struct vcap_ioc_vg_fd_t *f = buf;

		return vcap_kdrv_vg_fd_convert(f->fd, &f->chip, &f->vcap, &f->vi, &f->ch, &f->path);
	}
	case VCAP_IOC_VG_GET_INFO: {
		struct vcap_ioc_vg_info_t *i = buf;

		return vcap_kdrv_vg_get_info(i->host, i);
	}
	case VCAP_IOC_VI_REGISTER:
		return vcap_kdrv_vi_register(c, v, vi, buf);
	case VCAP_IOC_VI_DEREGISTER:
		vcap_kdrv_vi_deregister(c, v, vi);
		return 0;
	case VCAP_IOC_VI_GET_INFO:
		return vcap_kdrv_get_vi_info(c, v, vi, buf);
	case VCAP_IOC_VI_VPORT_GET_PARAM: {
		struct vcap_ioc_vi_vport_param_t *p = buf;

		return vcap_kdrv_get_vi_vport_param(c, v, vi, p->vport, p->pid, p);
	}
	case VCAP_IOC_VI_VPORT_SET_PARAM: {
		struct vcap_ioc_vi_vport_param_t *p = buf;

		return vcap_kdrv_set_vi_vport_param(c, v, vi, p->vport, p->pid, p);
	}
	case VCAP_IOC_VI_CH_GET_NORM:
		return vcap_kdrv_get_vi_ch_norm(c, v, vi, ch, buf);
	case VCAP_IOC_VI_CH_SET_NORM:
		return vcap_kdrv_set_vi_ch_norm(c, v, vi, ch, buf);
	case VCAP_IOC_VI_CH_GET_PARAM:
		return vcap_kdrv_get_vi_ch_param(c, v, vi, ch, ((struct vcap_ioc_vi_ch_param_t *)buf)->pid, buf);
	case VCAP_IOC_VI_CH_SET_PARAM:
		return vcap_kdrv_set_vi_ch_param(c, v, vi, ch, ((struct vcap_ioc_vi_ch_param_t *)buf)->pid, buf);
	case VCAP_IOC_VI_CH_PATH_GET_PARAM:
		return vcap_kdrv_get_vi_ch_path_param(c, v, vi, ch, ((struct vcap_ioc_path_param_t *)buf)->pid, buf);
	case VCAP_IOC_VI_CH_PATH_SET_PARAM:
		return vcap_kdrv_set_vi_ch_path_param(c, v, vi, ch, ((struct vcap_ioc_path_param_t *)buf)->pid, buf);
	case VCAP_IOC_SCALER_GET_PARAM:
		return vcap_kdrv_get_scaler_param(c, v, vi, ch, ((struct vcap_ioc_path_param_t *)buf)->pid, buf);
	case VCAP_IOC_SCALER_SET_PARAM:
		return vcap_kdrv_set_scaler_param(c, v, vi, ch, ((struct vcap_ioc_path_param_t *)buf)->pid, buf);
	case VCAP_IOC_DMA_GET_PARAM:
		return vcap_kdrv_get_dma_param(c, v, ((struct vcap_ioc_dma_param_t *)buf)->pid, buf);
	case VCAP_IOC_DMA_SET_PARAM:
		return vcap_kdrv_set_dma_param(c, v, ((struct vcap_ioc_dma_param_t *)buf)->pid, buf);
	case VCAP_IOC_PALETTE_GET_COLOR:
		return vcap_kdrv_get_palette_color(c, v, buf);
	case VCAP_IOC_PALETTE_SET_COLOR:
		return vcap_kdrv_set_palette_color(c, v, buf);
	case VCAP_IOC_MD_CTRL:
		return vcap_kdrv_set_md_ctrl(c, v, vi, ch, buf);
	case VCAP_IOC_MD_GET_INFO:
		return vcap_kdrv_get_md_info(c, v, vi, ch, buf);
	case VCAP_IOC_MD_GET_PARAM:
		return vcap_kdrv_get_md_param(c, v, vi, ch, ((struct vcap_ioc_md_param_t *)buf)->pid, buf);
	case VCAP_IOC_MD_SET_PARAM:
		return vcap_kdrv_set_md_param(c, v, vi, ch, ((struct vcap_ioc_md_param_t *)buf)->pid, buf);
	case VCAP_IOC_MD_SET_MB_LEVEL:
		return vcap_kdrv_set_md_mb_level(c, v, vi, ch, buf);
	case VCAP_IOC_MD_BUFFER_ASSIGN:
		/* physical memory of the caller's choosing, cleared and DMA'd: as /dev/mem */
		if (!capable(CAP_SYS_RAWIO))
			return -EPERM;
		return vcap_kdrv_md_buffer_assign(c, v, vi, ch, buf);
	case VCAP_IOC_MD_BUFFER_RELEASE:
		return vcap_kdrv_md_buffer_release(c, v, vi, ch);
	case VCAP_IOC_MD_RESET:
		return vcap_kdrv_set_md_reset(c, v, vi, ch, buf);
	case VCAP_IOC_MD_GET_MB_SIZE:
		return vcap_kdrv_get_md_mb_size(c, v, vi, ch, buf);
	case VCAP_IOC_MD_SET_MB_SIZE:
		return vcap_kdrv_set_md_mb_size(c, v, vi, ch, buf);
	case VCAP_IOC_TD_GET_INFO:
		return vcap_kdrv_get_td_info(c, v, vi, ch, buf);
	case VCAP_IOC_TD_GET_PARAM:
		return vcap_kdrv_get_td_param(c, v, vi, ch, ((struct vcap_ioc_td_param_t *)buf)->pid, buf);
	case VCAP_IOC_TD_SET_PARAM:
		return vcap_kdrv_set_td_param(c, v, vi, ch, ((struct vcap_ioc_td_param_t *)buf)->pid, buf);
	case VCAP_IOC_MASK_CTRL:
		return vcap_kdrv_set_mask_ctrl(c, v, vi, ch, buf);
	case VCAP_IOC_MASK_GET_WIN:
		return vcap_kdrv_get_mask_win(c, v, vi, ch, buf);
	case VCAP_IOC_MASK_SET_WIN:
		return vcap_kdrv_set_mask_win(c, v, vi, ch, buf);
	case VCAP_IOC_HOST_GET_SCALER_RULE: {
		struct vcap_ioc_host_scaler_rule_t *r = buf;

		return vcap_kdrv_host_get_scaler_rule(r->host, r);
	}
	case VCAP_IOC_HOST_SET_SCALER_RULE: {
		struct vcap_ioc_host_scaler_rule_t *r = buf;

		return vcap_kdrv_host_set_scaler_rule(r->host, r);
	}
	case VCAP_IOC_HOST_GET_FRAME_FILTER: {
		struct vcap_ioc_host_frame_filter_t *f = buf;

		return vcap_kdrv_host_get_frame_filter(f->host, f);
	}
	case VCAP_IOC_HOST_SET_FRAME_FILTER: {
		struct vcap_ioc_host_frame_filter_t *f = buf;

		return vcap_kdrv_host_set_frame_filter(f->host, f);
	}
	case VCAP_IOC_PATGEN_GET_INFO:
		return vcap_kdrv_get_patgen_info(c, v, buf);
	case VCAP_IOC_PATGEN_GET_PARAM:
		return vcap_kdrv_get_patgen_param(c, v, ((struct vcap_ioc_chip_param_t *)buf)->pid, buf);
	case VCAP_IOC_PATGEN_SET_PARAM:
		return vcap_kdrv_set_patgen_param(c, v, ((struct vcap_ioc_chip_param_t *)buf)->pid, buf);
#if VCAP_IOC_HAS_MISC
	case VCAP_IOC_MISC_GET_PARAM:
		return vcap_kdrv_get_misc_param(c, v, ((struct vcap_ioc_chip_param_t *)buf)->pid, buf);
	case VCAP_IOC_MISC_SET_PARAM:
		return vcap_kdrv_set_misc_param(c, v, ((struct vcap_ioc_chip_param_t *)buf)->pid, buf);
#endif
	}
	return -ENOIOCTLCMD;
}

static const unsigned int known_cmds[] = {
	VCAP_IOC_HOST_INIT, VCAP_IOC_HOST_UNINIT, VCAP_IOC_VG_FD_MAKE, VCAP_IOC_VG_FD_CONVERT,
	VCAP_IOC_VG_GET_INFO, VCAP_IOC_HW_ABILITY, VCAP_IOC_HW_LIMIT, VCAP_IOC_VI_REGISTER,
	VCAP_IOC_VI_DEREGISTER, VCAP_IOC_VI_VPORT_GET_PARAM, VCAP_IOC_VI_VPORT_SET_PARAM,
	VCAP_IOC_VI_GET_INFO, VCAP_IOC_VI_CH_GET_NORM, VCAP_IOC_VI_CH_SET_NORM,
	VCAP_IOC_VI_CH_GET_PARAM, VCAP_IOC_VI_CH_SET_PARAM, VCAP_IOC_VI_CH_PATH_GET_PARAM,
	VCAP_IOC_VI_CH_PATH_SET_PARAM, VCAP_IOC_DMA_GET_PARAM, VCAP_IOC_DMA_SET_PARAM,
	VCAP_IOC_PALETTE_GET_COLOR, VCAP_IOC_PALETTE_SET_COLOR, VCAP_IOC_SCALER_GET_PARAM,
	VCAP_IOC_SCALER_SET_PARAM, VCAP_IOC_MD_CTRL, VCAP_IOC_MD_GET_INFO, VCAP_IOC_MD_GET_PARAM,
	VCAP_IOC_MD_SET_PARAM, VCAP_IOC_MD_SET_MB_LEVEL, VCAP_IOC_MD_BUFFER_ASSIGN,
	VCAP_IOC_MD_BUFFER_RELEASE, VCAP_IOC_MD_RESET, VCAP_IOC_MD_GET_MB_SIZE,
	VCAP_IOC_MD_SET_MB_SIZE, VCAP_IOC_TD_GET_INFO, VCAP_IOC_TD_GET_PARAM, VCAP_IOC_TD_SET_PARAM,
	VCAP_IOC_MASK_CTRL, VCAP_IOC_MASK_GET_WIN, VCAP_IOC_MASK_SET_WIN,
	VCAP_IOC_HOST_GET_SCALER_RULE, VCAP_IOC_HOST_SET_SCALER_RULE,
	VCAP_IOC_HOST_GET_FRAME_FILTER, VCAP_IOC_HOST_SET_FRAME_FILTER, VCAP_IOC_PATGEN_GET_INFO,
	VCAP_IOC_PATGEN_GET_PARAM, VCAP_IOC_PATGEN_SET_PARAM,
#if VCAP_IOC_HAS_MISC
	VCAP_IOC_MISC_GET_PARAM, VCAP_IOC_MISC_SET_PARAM,
#endif
};

static bool cmd_known(unsigned int cmd)
{
	int i;

	BUILD_BUG_ON(ARRAY_SIZE(known_cmds) != 47 + 2 * VCAP_IOC_HAS_MISC);	/* and VER: the vendor's 50 */
	for (i = 0; i < ARRAY_SIZE(known_cmds); i++)
		if (known_cmds[i] == cmd)
			return true;
	return false;
}

static long vcap_misc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *ua = (void __user *)arg;
	u32 size = VCAP_IOC_SIZE(cmd);
	u8 stack[0x40];
	void *buf;
	long r;

	if (_IOC_TYPE(cmd) != VCAP_IOC_MAGIC)
		return -ENOIOCTLCMD;
	if (cmd == VCAP_IOC_VER) {
		u32 ver = VCAP_IOC_VERSION;	/* the structures' version (NA51103: = kdrv) */

		return copy_to_user(ua, &ver, sizeof(ver)) ? -EFAULT : 0;
	}
	if (!cmd_known(cmd))
		return -ENOIOCTLCMD;
	buf = size <= sizeof(stack) ? stack : kmalloc(size, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	if (copy_from_user(buf, ua, size)) {
		r = -EFAULT;
		goto out;
	}
	if (!vcap_ioc_version_ok(((struct vcap_ioc_hdr_t *)buf)->version)) {
		vcap_err("ioctl command[%x] version(%08x) not compatible(%08x)\n", cmd,
			 ((struct vcap_ioc_hdr_t *)buf)->version, VCAP_IOC_VERSION);
		r = -EFAULT;
		goto out;
	}
	r = dispatch(cmd, buf);
	if (r) {
		r = -EFAULT;
		goto out;
	}
	if (VCAP_IOC_IS_READ(cmd) && copy_to_user(ua, buf, size))
		r = -EFAULT;
out:
	if (buf != stack)
		kfree(buf);
	return r;
}

static const struct file_operations vcap_misc_fops = {
	.owner = THIS_MODULE,
	.open = vcap_misc_open,
	.release = vcap_misc_release,
	.unlocked_ioctl = vcap_misc_ioctl,
};

int vcap_misc_register(struct vcap_host *h)
{
	h->misc.minor = MISC_DYNAMIC_MINOR;
	h->misc.name = h->name;
	h->misc.fops = &vcap_misc_fops;
	return misc_register(&h->misc);
}

void vcap_misc_deregister(struct vcap_host *h)
{
	misc_deregister(&h->misc);
}
