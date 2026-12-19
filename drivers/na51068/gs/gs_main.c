// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103, behind NA51068's GS_IOC_GET_LEFT_FRAMES: the SDK's
 * 16-byte gs_left_frames_t (entity_fd, number_of_frames, done_frames,
 * dti_buf_cnt) instead of NA51103's 24 bytes.
 */
#include <linux/fs.h>
static long gs68_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
#define GS_IOCTL_ENTRY gs68_ioctl
/*
 * No frame copy engine wired here yet (NA51068 has no HWCOPY; its FTDMAC030
 * is open_nvt_dmasys's): keep_frame stays off, every window is drawn on
 * every tick.
 */
#define GS_NO_HWCOPY
#include "../../na51103/gs/gs_main.c"
#include <kflow_common/vpd68.h>

static long gs68_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	gs68_left_frames_t l;
	gs_left_frames_t k;
	long r;

	if (cmd != GS68_IOC_GET_LEFT_FRAMES)
		return gs_ioctl(file, cmd, arg);
	if (copy_from_user(&l, (void __user *)arg, sizeof(l)))
		return -EFAULT;
	memset(&k, 0, sizeof(k));
	k.entity_fd = l.entity_fd;
	k.left_frames = l.number_of_frames;
	k.done_frames = l.done_frames;
	k.head_buf_cnt = l.dti_buf_cnt;
	r = gs_left_frames(&k);
	l.number_of_frames = k.left_frames;
	l.done_frames = k.done_frames;
	l.dti_buf_cnt = k.head_buf_cnt;
	if (copy_to_user((void __user *)arg, &l, sizeof(l)))
		return -EFAULT;
	return r;
}
