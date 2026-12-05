// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * A fake NA51103 kernel for the host tests: replaces src/hd_sys.c. It
 * answers the ioctls the library makes at start-up with a 1920x1080@60
 * display and records the graph descriptions and bitstream entries the
 * library sends, for the tests to check.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "fake_sys.h"
#include "hdal_int.h"
#include "kapi.h"

struct fake_kernel fk;

static int fd_of(const char *path)
{
	if (!strcmp(path, "/dev/vpd")) return 10;
	if (!strcmp(path, "/dev/ms")) return 11;
	if (!strcmp(path, "/dev/nvtmem0")) return 12;
	if (!strcmp(path, "/dev/hdal_lcd300_0")) return 13;
	if (!strncmp(path, "/dev/fb", 7)) return fk.mp_done ? 20 + (path[7] - '0') : -1;
	return -1;
}

int hd_sys_open(const char *path, int flags)
{
	int fd = fd_of(path);

	if (fd < 0)
		errno = ENOENT;
	return fd;
}

int hd_sys_close(int fd)
{
	return 0;
}

static void platform_info(vpd_sys_info_t *si)
{
	vpd_lcd_sys_info_t l;
	unsigned char *b = (unsigned char *)si;

	memset(si, 0, sizeof(*si));
	memset(&l, 0, sizeof(l));
	l.word[0] = 0x00601e00;		/* display type 0x60, chip 0, 60 fps */
	l.fb0_win.width = l.desk_res.width = l.output_type.width = 1920;
	l.fb0_win.height = l.desk_res.height = l.output_type.height = 1080;
	l.lcd_fmt = 0x10;
	memcpy(b + offsetof(vpd_sys_info_t, lcd_info), &l, sizeof(l));
	b[KAPI_LP64 ? 0x2066 + 72 : 0x2066] = 1;	/* one chip */
}

int hd_sys_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	fk.nr_ioctls++;
	switch (cmd) {
	case VPD_GET_PLATFORM_VERSION:
		memset(arg, 0, sizeof(vpd_version_t));
		((vpd_version_t *)arg)->version = fk.version ? fk.version : VPD_GMLIB_VERSION;
		return 0;
	case VPD_GET_PLATFORM_INFO:
		platform_info(arg);
		return 0;
	case VPD_SET_GRAPH: {
		vpd_graph_t *g = arg;

		free(fk.graph);
		fk.graph = malloc(g->len);
		memcpy(fk.graph, arg, g->len);
		fk.graph_len = g->len;
		fk.nr_set_graph++;
		if (!g->id)
			g->id = 1;
		return 0;
	}
	case VPD_APPLY:
		fk.apply_mask = *(int *)arg;
		fk.nr_apply++;
		return 0;
	case VPD_PUT_COPY_MULTI_DIN: {
		vpd_put_copy_multi_bs_t *h = arg;

		fk.din_nr = h->nr_bs;
		memcpy(fk.din, (void *)(uintptr_t)h->multi_bs, h->nr_bs * sizeof(vpd_multi_din_t));
		return 0;
	}
	case VPD_SET_MEM_INIT:
		memcpy(&fk.mem, arg, sizeof(fk.mem));
		fk.mem_init = 1;
		return 0;
	case NVTMEM_GET_DTS_HDAL_BASE: {
		struct nvtmem_hdal_base *hb = arg;

		memset(hb, 0, sizeof(*hb));
		hb->base[0] = 0x11800000;
		hb->size[0] = 0x2e800000;
		return 0;
	}
	case USR_MS_ALLOC_BUFFER: {
		ms_alloc_info_t *a = arg;

		strcpy(fk.last_pool, a->info.pool_name);
		a->info.addr_pa = 0x20000000;
		return 0;
	}
	case VPD_GET_MEM_INIT_STATE:
		*(int *)arg = fk.mem_state;	/* what a test sets */
		return 0;
	case VPD_GET_HDAL_DDR_INFO: {
		kulong *w = arg;

		memset(arg, 0, sizeof(kulong) * 32);
		w[1] = 0x11800000;		/* DDR 0: start, end */
		w[2] = 0x40000000;
		return 0;
	}
	case _IOWR('V', 73, int[6]): {	/* VPD_ALLOC_USR_PROC_FD: type << 24 | chip << 20 | minor */
		int *f = arg;

		f[4] = f[0] << 24 | f[1] << 20 | f[3];
		return 0;
	}
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 4, 8):	/* USR_PROC_CREATE_CB_QUEUE */
		*(kulong *)arg = 0x8d9e0000 + 0x100 * fk.next_fd++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 7, KAPI_LP64 ? 48 : 40): {	/* QUERY_STATUS */
		uint32_t *w = arg;

		fk.nr_status++;
		w[KAPI_LP64 ? 8 : 7] = fk.status_left;
		w[KAPI_LP64 ? 9 : 8] = fk.status_done;
		return 0;
	}
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 11, 440):
		memcpy(fk.trig_dec, arg, 440);
		fk.nr_trig_dec++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 10, 352):
		memcpy(fk.trig_vpe, arg, 352);
		fk.nr_trig_vpe++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 16, 192):
		memcpy(fk.trig_lcd, arg, 192);
		fk.nr_trig_lcd++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 32, 88):
		memcpy((char *)arg + 8, fk.recv_dec + 8, 80);
		fk.nr_recv++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'U', 31, 32):
		memcpy((char *)arg + 8, fk.recv_vpe + 8, 24);
		fk.nr_recv++;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 22, 248):
		memcpy(fk.vg_get, arg, 248);
		memcpy((char *)arg + 12, fk.vg_reply + 12, 228);	/* buffer, frame info, enc info */
		fk.nr_vg_get++;
		return 1;
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 23, 248):
		memcpy(fk.vg_rel, arg, 248);
		fk.nr_vg_rel++;
		return 0;
	case VPD_UPDATE_ENTITY_SETTING: {
		int len = ((int *)arg)[1];

		memcpy(fk.update, arg, len < (int)sizeof(fk.update) ? len : (int)sizeof(fk.update));
		fk.nr_update++;
		return 0;
	}
	default:
		/* everything else succeeds with zeroed output */
		if (arg && ((cmd >> 30) & 2) && !((cmd >> 30) & 1))
			memset(arg, 0, (cmd >> 16) & 0x3fff);
		return 0;
	}
}

void *hd_sys_mmap(size_t len, int fd, uint64_t off)
{
	return calloc(1, len);
}

int hd_sys_munmap(void *p, size_t len)
{
	free(p);
	return 0;
}

ssize_t hd_sys_read(int fd, void *buf, size_t len)
{
	return 0;
}

int hd_sys_poll_in(int fd, int timeout_ms)
{
	return 0;
}

int hd_sys_access(const char *path)
{
	return -1;
}
