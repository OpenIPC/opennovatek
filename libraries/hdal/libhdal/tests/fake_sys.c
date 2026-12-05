// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * A fake NA51103 kernel for the host tests: replaces src/hd_sys.c. It
 * answers the ioctls the library makes at start-up with a 1920x1080@60
 * display and records the graph descriptions and bitstream entries the
 * library sends, for the tests to check.
 */
#include <errno.h>
#include <stddef.h>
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
	if (!strcmp(path, "/dev/videoenc")) return 14;
	if (!strcmp(path, "/dev/vcap0")) return 15;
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
	int i;

	memset(si, 0, sizeof(*si));
	memset(&l, 0, sizeof(l));
	l.word[0] = 0x00601e00;		/* display type 0x60, chip 0, 60 fps */
	l.fb0_win.width = l.desk_res.width = l.output_type.width = 1920;
	l.fb0_win.height = l.desk_res.height = l.output_type.height = 1080;
	l.lcd_fmt = 0x10;
	memcpy(b + offsetof(vpd_sys_info_t, lcd_info), &l, sizeof(l));
	b[KAPI_LP64 ? 0x2066 + 72 : 0x2066] = 1;	/* one chip */
	/* the capture channels: unused (vcapch -1), then channel n = VI n, 4 paths, 25 fps, 1280x720 */
	for (i = 0; i < 128; i++) {
		vpd_cap_sys_info_t c;

		memset(&c, 0, sizeof(c));
		c.word[0] = 0x1ff;
		c.word[1] = 0x1ff;
		if (i < fk.caps) {
			c.word[0] = (4 * i) | 4 << 11 | 1 << 15 | 25 << 18;
			c.word[1] = i;
			c.word[2] = 1280 | 720 << 16;
			c.engine_minor = 0x10000000 | (4 * i) << 12;
			c.ability[0] = 0x8c210;
			c.ability[1] = 4088;
		}
		memcpy(b + offsetof(vpd_sys_info_t, cap_info) + i * sizeof(c), &c, sizeof(c));
	}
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
	case VPD_ALLOC_USR_PROC_FD: {	/* type << 24 | chip << 20 | minor */
		int *f = arg;

		f[4] = f[0] << 24 | f[1] << 20 | f[3];
		return 0;
	}
	case USR_PROC_CREATE_CB_QUEUE:
		*(kulong *)arg = 0x8d9e0000 + 0x100 * fk.next_fd++;
		return 0;
	case USR_PROC_QUERY_STATUS: {
		usr_proc_queue_status_t *q = arg;

		fk.nr_status++;
		q->left_frames = fk.status_left;
		q->done_frames = fk.status_done;
		return 0;
	}
	case USR_PROC_TRIGGER_DECODE:
		memcpy(&fk.trig_dec, arg, sizeof(fk.trig_dec));
		fk.nr_trig_dec++;
		return 0;
	case USR_PROC_TRIGGER_VPE:
		memcpy(&fk.trig_vpe, arg, sizeof(fk.trig_vpe));
		fk.nr_trig_vpe++;
		return 0;
	case USR_PROC_TRIGGER_LCD:
		memcpy(&fk.trig_lcd, arg, sizeof(fk.trig_lcd));
		fk.nr_trig_lcd++;
		return 0;
	case USR_PROC_RECV_DATA_DEC:	/* the answer, the queue and wait kept */
		memcpy(&((usr_recv_dec_t *)arg)->fd, &fk.recv_dec.fd, sizeof(fk.recv_dec) - offsetof(usr_recv_dec_t, fd));
		fk.nr_recv++;
		return 0;
	case USR_PROC_RECV_DATA_VPE:
		memcpy(&((usr_recv_vpe_t *)arg)->fd, &fk.recv_vpe.fd, sizeof(fk.recv_vpe) - offsetof(usr_recv_vpe_t, fd));
		fk.nr_recv++;
		return 0;
	case VPD_GET_VG_BUFFER: {	/* buffer, frame info, enc info */
		vpd_vg_buffer_t *v = arg;

		memcpy(&fk.vg_get, arg, sizeof(fk.vg_get));
		memcpy(&v->buf, &fk.vg_reply.buf, offsetof(vpd_vg_buffer_t, post_handling) - offsetof(vpd_vg_buffer_t, buf));
		fk.nr_vg_get++;
		return 1;
	}
	case VPD_RELEASE_VG_BUFFER:
		memcpy(&fk.vg_rel, arg, sizeof(fk.vg_rel));
		fk.nr_vg_rel++;
		return 0;
	case VPD_GET_POOL_INFO:			/* every pool exists */
		((vpd_pool_size_info_t *)arg)->size = 0x100000;
		return 0;
	case _IOC(_IOC_READ | _IOC_WRITE, 'e', 102, 288): {	/* encoder limits, as open_kflow_videoenc's */
		static const uint32_t spec[] = { 208, 144, 4096, 4096, 16, 8, 32, 8,
						 208, 144, 4096, 4096, 16, 8, 32, 8, 0x30000 };

		memset(arg, 0, 288);
		memcpy(arg, spec, sizeof(spec));
		return 0;
	}
	case H26X_ENC_IOC_SET_BUFFER_INFO:
		if (fk.nr_ref < 8)
			memcpy(&fk.ref_bufs[fk.nr_ref], arg, sizeof(fk.ref_bufs[0]));
		fk.nr_ref++;
		return 0;
	case USR_PROC_TRIGGER_ADV_ENCODE:
		memcpy(&fk.trig_enc, arg, sizeof(fk.trig_enc));
		fk.nr_trig_enc++;
		return 0;
	case USR_PROC_RECV_DATA_ADV_ENC:
		memcpy(&((usr_recv_enc_t *)arg)->fd, &fk.recv_enc.fd, sizeof(fk.recv_enc) - offsetof(usr_recv_enc_t, fd));
		fk.nr_recv++;
		return 0;
	case VPD_PULL_OUT_BUFFER:	/* the number says a VG buffer; the pull structure is passed */
		memcpy(&fk.pull_in, arg, sizeof(fk.pull_in));
		memcpy(((vpd_pull_t *)arg)->bs, fk.pull.bs, sizeof(fk.pull) - offsetof(vpd_pull_t, bs));
		fk.nr_pull++;
		return 0;
	case VPD_RELEASE_OUT_BUFFER:	/* its dout part */
		memcpy(&fk.release, arg, sizeof(fk.release));
		fk.nr_release++;
		return 0;
	case VPD_POLL: {
		vpd_poll_t *h = arg;
		vpd_poll_obj_t *o = (vpd_poll_obj_t *)(uintptr_t)h->poll_objs;
		uint32_t i;

		fk.nr_poll++;
		for (i = 0; i < h->nr_poll && i < 4; i++) {
			fk.poll_objs[i] = o[i];
			if (fk.poll_ready && o[i].event == 1) {
				o[i].r_event = 1;
				o[i].r_bs_len = 1234;
				o[i].r_keyframe = 1;
			}
		}
		if (!fk.poll_ready) {
			errno = EINTR;
			return -1;
		}
		return 0;
	}
	case VPD_GET_COPY_MULTI_DOUT: {
		vpd_get_copy_multi_bs_t *h = arg;

		fk.nr_getcp++;
		if (fk.dout)
			memcpy((void *)(uintptr_t)h->multi_bs, fk.dout, h->nr_bs * sizeof(vpd_multi_dout_t));
		return h->nr_bs;
	}
	case VPD_REQUEST_KEYFRAME:
		memcpy(&fk.keyframe, arg, sizeof(fk.keyframe));
		fk.nr_keyframe++;
		return 0;
	case VPD_ENV_UPDATE:
		fk.nr_env++;
		return 0;
	case VCAP_IOC_HW_ABILITY:
		memset(arg, 0, VCAP_ABILITY_SIZE);
		((uint32_t *)arg)[VCAP_ABILITY_SC_H_RATIO / 4] = 16;
		((uint32_t *)arg)[VCAP_ABILITY_SC_V_RATIO / 4] = 16;
		((uint32_t *)arg)[VCAP_ABILITY_DMA_FMT / 4] = 0xf;
		return 0;
	case VCAP_IOC_HW_LIMIT:
		memset(arg, 0, VCAP_LIMIT_SIZE);
		((uint16_t *)arg)[VCAP_LIMIT_SC_W_MIN / 2] = 64;
		((uint16_t *)arg)[VCAP_LIMIT_SC_H_MIN / 2] = 1;
		((uint16_t *)arg)[VCAP_LIMIT_SC_W_MAX / 2] = 4096;
		((uint16_t *)arg)[VCAP_LIMIT_SC_H_MAX / 2] = 4096;
		return 0;
	case VCAP_IOC_HOST_INIT:
		memcpy(&fk.vcap_host, arg, sizeof(fk.vcap_host));
		fk.nr_vcap++;
		return 0;
	case VCAP_IOC_VI_REGISTER:
		memcpy(&fk.vcap_vi, arg, sizeof(fk.vcap_vi));
		fk.nr_vcap++;
		return 0;
	case VCAP_IOC_VI_GET_INFO:
		fk.vcap_vi.chip = ((vcap_ioc_vi_t *)arg)->chip;
		memcpy(arg, &fk.vcap_vi, sizeof(fk.vcap_vi));
		return 0;
	case VCAP_IOC_VI_CH_GET_NORM: {
		vcap_ioc_norm_t *n = arg;

		memcpy(&n->cap_width, &fk.vcap_norm.cap_width, sizeof(*n) - 8);
		return 0;
	}
	case VCAP_IOC_VI_CH_SET_NORM:
		memcpy(&fk.vcap_norm, arg, sizeof(fk.vcap_norm));
		fk.nr_vcap++;
		return 0;
	case VCAP_IOC_VI_CH_SET_PARAM:
	case VCAP_IOC_VI_VPORT_SET_PARAM:
		memcpy(&fk.vcap_param, arg, sizeof(fk.vcap_param));
		fk.nr_vcap++;
		return 0;
	case VCAP_IOC_VI_CH_GET_PARAM:
	case VCAP_IOC_VI_VPORT_GET_PARAM:
		((vcap_ioc_param_t *)arg)->value = fk.vcap_param.value;
		return 0;
	case USR_PROC_TRIGGER_CAPTURE:
		memcpy(&fk.trig_cap, arg, sizeof(fk.trig_cap));
		fk.nr_trig_cap++;
		return 0;
	case USR_PROC_RECV_DATA_CAPTURE: {
		usr_recv_cap_t *r = arg;

		fk.recv_cap.queue_handle = r->queue_handle;
		fk.recv_cap.wait_ms = r->wait_ms;
		fk.recv_cap.fd = r->fd;
		memcpy(r, &fk.recv_cap, sizeof(*r));
		fk.nr_recv++;
		return 0;
	}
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
