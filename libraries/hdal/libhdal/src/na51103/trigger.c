// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: user-trigger plumbing. Every opened path gets an em fd of its
 * entity type (VPD_ALLOC_USR_PROC_FD) and a result queue, as the vendor
 * library does at open; at close its jobs are stopped and the queue goes.
 *
 * The trigger jobs themselves (USR_PROC_TRIGGER_DECODE / _VPE / _LCD) are
 * not implemented yet: those calls return HD_ERR_NOT_SUPPORT.
 */
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

typedef struct {
	unsigned int type;
	int chip, engine, minor;
	int fd;
} KAPI_PACKED usr_proc_fd_t;
KAPI_SIZE(usr_proc_fd_t, 24, 24);

typedef struct {
	kulong queue_handle;
} KAPI_PACKED usr_proc_queue_info_t;

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	int mode;
} KAPI_PACKED usr_proc_stop_trigger_t;
KAPI_SIZE(usr_proc_stop_trigger_t, 32, 32);

#define VPD_ALLOC_USR_PROC_FD		_IOWR('V', 73, usr_proc_fd_t)
#define USR_PROC_CREATE_CB_QUEUE	_IOWR('U', 4, usr_proc_queue_info_t)
#define USR_PROC_DESTROY_CB_QUEUE	_IOWR('U', 5, usr_proc_queue_info_t)
#define USR_PROC_STOP_TRIGGER		_IOWR('U', 6, usr_proc_stop_trigger_t)
#define USR_PROC_STOP_FD_BUF_CLEAR	2

int hd_chip_usr_fd(unsigned int em_type, unsigned int chip, unsigned int engine, unsigned int minor)
{
	usr_proc_fd_t f;

	memset(&f, 0, sizeof(f));
	f.type = em_type;
	f.chip = chip;
	f.engine = engine;
	f.minor = minor;
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_ALLOC_USR_PROC_FD, &f, 0) < 0)
		return 0;
	return f.fd;
}

int hd_chip_usr_queue(unsigned long *handle)
{
	usr_proc_queue_info_t q;

	memset(&q, 0, sizeof(q));
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_CREATE_CB_QUEUE, &q, 0) < 0) {
		*handle = 0;
		return -1;
	}
	*handle = q.queue_handle;
	return 0;
}

void hd_chip_usr_close(int fd, unsigned long queue)
{
	if (fd) {
		usr_proc_stop_trigger_t s;

		memset(&s, 0, sizeof(s));
		s.usr_proc_fd.fd = fd;
		s.mode = USR_PROC_STOP_FD_BUF_CLEAR;
		hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_STOP_TRIGGER, &s, 0);
	}
	if (queue) {
		usr_proc_queue_info_t q;

		q.queue_handle = queue;
		hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_DESTROY_CB_QUEUE, &q, 0);
	}
}

HD_RESULT hd_chip_trigger_decode(unsigned int out, const HD_VIDEODEC_BS *bs, HD_VIDEO_FRAME *frame, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_chip_trigger_vpe(unsigned int dev, unsigned int out, const HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *outf,
			      INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_chip_trigger_lcd(unsigned int dev, unsigned int in, const HD_VIDEO_FRAME *frame, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}
