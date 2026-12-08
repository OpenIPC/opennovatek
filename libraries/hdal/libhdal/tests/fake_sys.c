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
#include "v2132.h"

struct fake_kernel fk;

#define FD_SYS_VPD_VERSION	30
#define FD_SYS_OPEN_BUILD	31

int fake_build(void)
{
	if (!fk.build) {
		const char *b = getenv("FAKE_VPD_BUILD");

		fk.build = b && !strcmp(b, "v2.133") ? VPD_ABI_V2133 : VPD_ABI_V2132;
		fk.xm = b && !strcmp(b, "v2.132-xm");
	}
	return KAPI_LP64 ? VPD_ABI_V2136 : fk.build;
}

/* what the sysfs file of fd says */
static const char *sysfs(int fd)
{
	if (!fk.sysfs_set)
		return fd == FD_SYS_VPD_VERSION ? (fake_build() == VPD_ABI_V2133 ? "v2.133\n" : "v2.132\n") : NULL;
	return fd == FD_SYS_VPD_VERSION ? fk.sys_vpd_version : fk.sys_open_build;
}

static int fd_of(const char *path)
{
	if (!strcmp(path, "/dev/vpd")) return 10;
	if (!strcmp(path, "/dev/ms")) return 11;
	if (!strcmp(path, "/dev/nvtmem0")) return 12;
	if (!strcmp(path, "/dev/hdal_lcd300_0")) return 13;
	if (!strcmp(path, "/dev/videoenc")) return 14;
	if (!strcmp(path, "/dev/vcap0")) return 15;
	if (!strcmp(path, "/dev/hdal_lcd200_0")) return 16;
	if (!strcmp(path, "/dev/hdmi20")) return fk.no_hdmi ? -1 : 17;
	if (!strcmp(path, "/dev/tve100")) return 18;
	if (!strcmp(path, "/dev/kflow_audioio")) return fk.no_audio ? -1 : 26;
	if (!strcmp(path, "/dev/kflow_gfx")) return fk.no_gfx ? -1 : 27;
	if (!strcmp(path, "/dev/kflow_osg")) return 28;
	if (!strcmp(path, "/dev/kflow_vpe")) return 29;
	if (!strcmp(path, "/dev/dma_util")) return 30;
	if (!strncmp(path, "/dev/i2c-", 9)) return atoi(path + 9) == fk.vga_bus ? 19 : -1;
	if (!strncmp(path, "/dev/fb", 7)) {
		int n = path[7] - '0';

		return (n < 3 ? !fk.lcd0_absent : fk.lcd1_up) ? 20 + n : -1;
	}
	if (!strcmp(path, "/sys/module/vpd/version")) return sysfs(FD_SYS_VPD_VERSION) ? FD_SYS_VPD_VERSION : -1;
	if (!strcmp(path, "/sys/module/open_vpd/parameters/vendor_build"))
		return sysfs(FD_SYS_OPEN_BUILD) ? FD_SYS_OPEN_BUILD : -1;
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
	if (fk.lcd1_up) {
		/* LCD210: CVBS, the plane 720x480 (NTSC) or 720x576 (PAL), YUV422, 30 fps */
		unsigned int h = fk.lcd_indim_otype[1][0] == 1 ? 576 : 480;

		memset(&l, 0, sizeof(l));
		l.word[0] = 0x00620f01;
		l.fb0_win.width = l.desk_res.width = l.output_type.width = 720;
		l.fb0_win.height = l.desk_res.height = l.output_type.height = h;
		l.lcd_fmt = 0x20;
		memcpy(b + offsetof(vpd_sys_info_t, lcd_info) + sizeof(l), &l, sizeof(l));
	}
	b[KAPI_LP64 ? 0x2066 + 72 : 0x2066] = 1;	/* one chip */
	/* audio: every entry unused, then two record and two playback devices */
	for (i = 0; i < 20; i++) {
		unsigned char *e = si->rest + (i < 10 ? VPD_AU_GRAB_OFF + i * VPD_AU_GRAB_SIZE :
					       VPD_AU_RENDER_OFF + (i - 10) * VPD_AU_RENDER_SIZE);
		static const uint32_t ent[4][7] = {
			{ 0 | 1 << 14, 0x6001, 0, 8000, 16, 1, 16 },		/* record 0: RX dev 1 */
			{ 1 | 5 << 14, 0x6011, 0x7001, 8000, 16, 1, 1 },	/* record 1: its loopback */
			{ 0 | 1 << 14, 0x7001, 8000, 16, 1, 16, 0 },		/* playback 0: TX dev 1 */
			{ 1 | 4 << 14, 0x7004, 48000, 16, 1, 1, 0 },		/* playback 1: HDMI */
		};
		uint32_t w[7] = { 0x3ff };
		int k = i < 2 ? i : i >= 10 && i < 12 ? i - 8 : -1;

		memset(e, 0, i < 10 ? VPD_AU_GRAB_SIZE : VPD_AU_RENDER_SIZE);
		if (k >= 0 && !fk.no_audio)
			memcpy(w, ent[k], sizeof(w));
		memcpy(e, w, sizeof(w));
	}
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

static void raw(unsigned long cmd, const void *arg, size_t len)
{
	fk.raw_cmd = cmd;
	memset(fk.raw, 0, sizeof(fk.raw));
	memcpy(fk.raw, arg, len < sizeof(fk.raw) ? len : sizeof(fk.raw));
}

#if !KAPI_LP64
/*
 * A v2.132 kernel: its structures (v2132.h) into the v2.133 ones the tests
 * read (fk.trig_*, ...), its answers from the v2.133 ones the tests set.
 * The v2.133 numbers it does not know (-ENOTTY).
 */
static void buf_in(void *w, const void *n)
{
	k132_buf_t b;
	usr_buf_t u;

	memcpy(&b, n, sizeof(b));
	memset(&u, 0, sizeof(u));
	u.ddr_id = b.ddr_id;
	u.addr_pa = b.addr_pa;
	u.addr_va = b.addr_va;
	u.size = b.size;
	u.addr_pa2 = b.addr_pa2;
	u.addr_va2 = b.addr_va2;
	u.size2 = b.size2;
	memcpy(u.pool_name, b.pool_name, sizeof(u.pool_name));
	memcpy(w, &u, sizeof(u));
}

static void buf_out(void *n, const void *w)
{
	k132_buf_t b;
	usr_buf_t u;

	memcpy(&u, w, sizeof(u));
	memset(&b, 0, sizeof(b));
	b.ddr_id = u.ddr_id;
	b.addr_pa = u.addr_pa;
	b.addr_va = u.addr_va;
	b.size = u.size;
	b.addr_pa2 = u.addr_pa2;
	b.addr_va2 = u.addr_va2;
	b.size2 = u.size2;
	memcpy(b.pool_name, u.pool_name, sizeof(b.pool_name));
	memcpy(n, &b, sizeof(b));
}

static void bs_in(void *w, const void *n)
{
	k132_dout_bs_t b;
	vpd_dout_bs_t d;

	memcpy(&b, n, sizeof(b));
	memset(&d, 0, sizeof(d));
	d.extra_va = b.extra_va;
	d.extra_len = b.extra_len;
	d.bs_va = b.bs_va;
	d.bs_len = b.bs_len;
	d.new_bs = b.new_bs;
	d.codec = b.codec;
	d.bitstream_type = b.bitstream_type;
	d.ref_frame = b.ref_frame;
	d.reserved13 = b.reserved8;
	d.checksum = b.checksum;
	memcpy(d.timestamp, b.tail, sizeof(b.tail));
	memcpy(w, &d, sizeof(d));
}

/* up to len bytes of it (the pull's description stops before priv) */
static void bs_out(void *n, const void *w, size_t len)
{
	k132_dout_bs_t b;
	vpd_dout_bs_t d;

	memcpy(&d, w, sizeof(d));
	memset(&b, 0, sizeof(b));
	b.extra_va = d.extra_va;
	b.extra_len = d.extra_len;
	b.bs_va = d.bs_va;
	b.bs_len = d.bs_len;
	b.new_bs = d.new_bs;
	b.codec = d.codec;
	b.bitstream_type = d.bitstream_type;
	b.ref_frame = d.ref_frame;
	b.reserved8 = d.reserved13;
	b.checksum = d.checksum;
	memcpy(b.tail, d.timestamp, sizeof(b.tail));
	memcpy(n, &b, len);
}

static void dout_in(vpd_dout_t *w, const k132_dout_t *n)
{
	memset(w, 0, sizeof(*w));
	memcpy(&w->channel_fd, &n->channel_fd, sizeof(n->channel_fd));
	bs_in(&w->bs, &n->bs);
	memcpy(&w->bs_buf_len, &n->bs_buf_len, sizeof(*n) - offsetof(k132_dout_t, bs_buf_len));
}

static void dout_out(k132_dout_t *n, const vpd_dout_t *w)
{
	memcpy(&n->channel_fd, &w->channel_fd, sizeof(n->channel_fd));
	bs_out(&n->bs, &w->bs, sizeof(n->bs));
	memcpy(&n->bs_buf_len, &w->bs_buf_len, sizeof(*n) - offsetof(k132_dout_t, bs_buf_len));
}

static int ioctl_v2132(unsigned long cmd, void *arg, int *ret)
{
	*ret = 0;
	switch (cmd) {
	case K132_TRIGGER_DECODE: {
		const k132_decode_t *n = arg;
		usr_trigger_decode_t *w = &fk.trig_dec;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in_bs, &n->in_bs);
		buf_in(&w->out, &n->out);
		buf_in(&w->vps, &n->vps);
		buf_in(&w->sps, &n->sps);
		buf_in(&w->pps, &n->pps);
		buf_in(&w->ref, &n->ref);
		memcpy(&w->info, &n->info, sizeof(n->info));
		w->queue_handle = n->queue_handle;
		w->p_user_data = n->p_user_data;
		fk.nr_trig_dec++;
		return 1;
	}
	case K132_TRIGGER_VPE: {		/* the group's first job */
		const k132_vpe_t *n = arg;
		usr_trigger_vpe_t *w = &fk.trig_vpe;

		raw(cmd, arg, 16 * sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		buf_in(&w->out, &n->out);
		memcpy(&w->in_info, &n->in_info, sizeof(*n) - offsetof(k132_vpe_t, in_info));
		fk.nr_trig_vpe++;
		return 1;
	}
	case USR_PROC_TRIGGER_OSG: {		/* the same number, the fields after the buffer earlier */
		const k132_osg_t *n = arg;
		usr_trigger_osg_t *w = &fk.trig_osg;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		w->info = n->info;
		w->direction = n->direction;
		w->queue_handle = n->queue_handle;
		w->p_user_data = n->p_user_data;
		fk.nr_trig_osg++;
		return 1;
	}
	case USR_PROC_TRIGGER_LCD: {		/* the same number, the fields after the buffer earlier */
		const k132_lcd_t *n = arg;
		usr_trigger_lcd_t *w = &fk.trig_lcd;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		memcpy(&w->info, &n->info, offsetof(k132_lcd_t, p_user_data) + 4 - offsetof(k132_lcd_t, info));
		fk.nr_trig_lcd++;
		return 1;
	}
	case K132_TRIGGER_AU_RENDER: {
		const k132_au_render_t *n = arg;
		usr_trigger_au_render_t *w = &fk.trig_aur;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		w->param = n->param;
		w->queue_handle = n->queue_handle;
		w->p_user_data = n->p_user_data;
		w->is_cb_put_queue = n->is_cb_put_queue;
		fk.nr_trig_aur++;
		return 1;
	}
	case K132_TRIGGER_AU_GRAB: {
		const k132_au_grab_t *n = arg;
		usr_trigger_au_grab_t *w = &fk.trig_aug;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->out, &n->out);
		w->param = n->param;
		w->queue_handle = n->queue_handle;
		w->p_user_data = n->p_user_data;
		fk.nr_trig_aug++;
		return 1;
	}
	case K132_TRIGGER_CAPTURE: {
		const k132_cap_t *n = arg;
		usr_trigger_cap_t *w = &fk.trig_cap;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->out, &n->out);
		memcpy(&w->info, &n->info, sizeof(*n) - offsetof(k132_cap_t, info));
		fk.nr_trig_cap++;
		return 1;
	}
	case K132X_TRIGGER_ADV_ENCODE: {
		const k132x_enc_t *n = arg;
		usr_trigger_enc_t *w = &fk.trig_enc;

		if (!fk.xm)
			break;
		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		buf_in(&w->out, &n->out);
		memcpy(&w->info, &n->info, sizeof(n->info));
		buf_in(&w->ref, &n->ref);
		memcpy(&w->enc_type, &n->enc_type, sizeof(*n) - offsetof(k132x_enc_t, enc_type));
		fk.nr_trig_enc++;
		return 1;
	}
	case K132_TRIGGER_ADV_ENCODE: {
		const k132_enc_t *n = arg;
		usr_trigger_enc_t *w = &fk.trig_enc;

		if (fk.xm)
			break;
		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		w->fd = n->fd;
		buf_in(&w->in, &n->in);
		buf_in(&w->out, &n->out);
		memcpy(&w->info, &n->info, sizeof(n->info));
		buf_in(&w->ref, &n->ref);
		w->enc_type = n->enc_type;
		memcpy(&w->src_frame_rate, &n->src_frame_rate, sizeof(*n) - offsetof(k132_enc_t, src_frame_rate));
		fk.nr_trig_enc++;
		return 1;
	}
	case K132_GET_VG_BUFFER:
	case K132_RELEASE_VG_BUFFER: {
		k132_vg_t *n = arg;
		vpd_vg_buffer_t *w = cmd == K132_GET_VG_BUFFER ? &fk.vg_get : &fk.vg_rel;

		raw(cmd, arg, sizeof(*n));
		memset(w, 0, sizeof(*w));
		memcpy(w, n, 12);
		buf_in(&w->buf, &n->buf);
		memcpy(&w->info, &n->info, sizeof(*n) - offsetof(k132_vg_t, info));
		if (cmd == K132_RELEASE_VG_BUFFER) {
			fk.nr_vg_rel++;
			return 1;
		}
		fk.nr_vg_get++;
		if (fk.vg_errno) {
			errno = fk.vg_errno;
			*ret = -1;
			return 1;
		}
		buf_out(&n->buf, &fk.vg_reply.buf);
		memcpy(&n->info, &fk.vg_reply.info, offsetof(k132_vg_t, post_handling) - offsetof(k132_vg_t, info));
		*ret = 1;
		return 1;
	}
	case K132_PULL_OUT_BUFFER: {
		k132_pull_t *n = arg;

		raw(cmd, arg, sizeof(*n));
		memset(&fk.pull_in, 0, sizeof(fk.pull_in));
		memcpy(&fk.pull_in.channel_fd, &n->channel_fd, sizeof(n->channel_fd));
		fk.pull_in.timeout_ms = n->timeout_ms;
		bs_out(n->bs, fk.pull.bs, sizeof(n->bs));
		n->ddr_id = fk.pull.ddr_id;
		n->bs_pa = fk.pull.bs_pa;
		n->bs_len = fk.pull.bs_len;
		dout_out(&n->dout, &fk.pull.dout);
		fk.nr_pull++;
		return 1;
	}
	case K132_RELEASE_OUT_BUFFER:
		raw(cmd, arg, 248);
		dout_in(&fk.release, arg);
		fk.nr_release++;
		return 1;
	case VPD_PUT_COPY_MULTI_DIN: {		/* the same number, 176-byte entries */
		vpd_put_copy_multi_bs_t h;
		const k132_din_t *n;
		int i;

		memcpy(&h, arg, sizeof(h));
		n = (const k132_din_t *)(uintptr_t)h.multi_bs;
		raw(cmd, n, h.nr_bs * sizeof(*n));
		fk.din_nr = h.nr_bs;
		for (i = 0; i < h.nr_bs && i < 64; i++) {
			vpd_multi_din_t *w = &fk.din[i];

			memset(w, 0, sizeof(*w));
			memcpy(w, &n[i], offsetof(k132_din_t, va));
			w->din.din_buf.va = n[i].va;
			w->din.din_buf.pa = n[i].pa;
			w->din.din_buf.size = n[i].size;
			memcpy(&w->din.din_buf.used_size, &n[i].used_size, sizeof(*n) - offsetof(k132_din_t, used_size));
		}
		return 1;
	}
	case VPD_GET_COPY_MULTI_DOUT: {		/* the same number, 456-byte entries */
		vpd_get_copy_multi_bs_t h;
		k132_multi_dout_t *n;
		uint32_t i;

		memcpy(&h, arg, sizeof(h));
		n = (k132_multi_dout_t *)(uintptr_t)h.multi_bs;
		fk.nr_getcp++;
		for (i = 0; fk.dout && i < h.nr_bs; i++)
			dout_out(&n[i].dout, &fk.dout[i].dout);
		raw(cmd, n, h.nr_bs * sizeof(*n));	/* as the kernel leaves them */
		*ret = h.nr_bs;
		return 1;
	}
	default:
		break;
	}
	switch (cmd) {
	case K132_TRIGGER_ADV_ENCODE:	/* the other v2.132 layout's */
	case K132X_TRIGGER_ADV_ENCODE:
		printf("fake v2.132%s kernel: no encoder trigger %08lx\n", fk.xm ? "-xm" : "", cmd);
		errno = ENOTTY;
		*ret = -1;
		return 1;
	case USR_PROC_TRIGGER_DECODE:
	case USR_PROC_TRIGGER_VPE:
	case USR_PROC_PUSH_LIST_VPE:
	case USR_PROC_TRIGGER_CAPTURE:
	case USR_PROC_TRIGGER_ADV_ENCODE:
	case USR_PROC_TRIGGER_AU_RENDER:
	case USR_PROC_TRIGGER_AU_GRAB:
	case VPD_GET_VG_BUFFER:
	case VPD_RELEASE_VG_BUFFER:
	case VPD_PULL_OUT_BUFFER:
	case VPD_RELEASE_OUT_BUFFER:
		printf("fake v2.132 kernel: a v2.133 ioctl %08lx\n", cmd);
		errno = ENOTTY;
		*ret = -1;
		return 1;
	default:
		return 0;
	}
}

/* a v2.133 kernel does not know the v2.132 numbers */
static int v2132_number(unsigned long cmd)
{
	switch (cmd) {
	case K132_TRIGGER_DECODE: case K132_TRIGGER_VPE: case K132_PUSH_LIST_VPE: case K132_TRIGGER_CAPTURE:
	case K132_TRIGGER_ADV_ENCODE: case K132X_TRIGGER_ADV_ENCODE: case K132_GET_VG_BUFFER: case K132_RELEASE_VG_BUFFER:
	case K132_PULL_OUT_BUFFER: case K132_RELEASE_OUT_BUFFER: case K132_TRIGGER_AU_RENDER:
	case K132_TRIGGER_AU_GRAB:
		return 1;
	default:
		return 0;
	}
}
#endif

/* the display drivers: /dev/hdal_lcd300_0 (13), /dev/hdal_lcd200_0 (16), /dev/fb0..5 (20..25) */
static int lcd_ioctl(int fd, unsigned long cmd, void *arg)
{
	unsigned int l = fd == 16 || fd >= 23, fb = fd >= 20 ? (fd - 20) % 3 : 0, *u = arg;
	unsigned int magic = (cmd >> 8) & 0xff, nr = cmd & 0xff;

	if (magic != (l ? 'h' : 'g'))
		return errno = ENOTTY, -1;
	fk.nr_lcd_ioctl[l]++;
	switch (nr) {
	case 4:	/* GET_INDIM_OTYPE */
		u[0] = fk.lcd_indim_otype[l][0];
		u[1] = fk.lcd_indim_otype[l][1];
		return 0;
	case 5:
		fk.lcd_indim_otype[l][0] = u[0];
		fk.lcd_indim_otype[l][1] = u[1];
		return 0;
	case 12:
		memcpy(fk.lcd_ckey[l], u, sizeof(fk.lcd_ckey[l]));
		return 0;
	case 14:
		*u = fk.lcd_infmt[l][fb];
		return 0;
	case 15:
		fk.lcd_infmt[l][fb] = *u;
		fk.nr_lcd_set_infmt[l]++;
		return 0;
	case 20:
		if (l)
			*u = fk.lcd_plane_state[1][fb];
		else
			memcpy(u, fk.lcd_plane_state[0], sizeof(fk.lcd_plane_state[0]));
		return 0;
	case 21:
		if (l)
			fk.lcd_plane_state[1][fb] = *u;
		else
			memcpy(fk.lcd_plane_state[0], u, sizeof(fk.lcd_plane_state[0]));
		return 0;
	case 28:
		memcpy(u, fk.lcd_blend[l], l ? 8 : 12);
		return 0;
	case 29:
		memcpy(fk.lcd_blend[l], u, l ? 8 : 12);
		return 0;
	case 31:
		memcpy(u, fk.lcd200_info, sizeof(fk.lcd200_info));
		return 0;
	case 32:
		fk.lcd_dispdev[l] = *u;
		return 0;
	case 33:
		fk.lcd_chipstate = *u;
		return 0;
	case 35:	/* SET_MP_INIT */
		if (l) {
			memcpy(fk.lcd200_mp, arg, (cmd >> 16) & 0x3fff);
			fk.lcd1_up = 1;
			memcpy(fk.lcd_indim_otype[1], arg, 8);
		} else {
			memcpy(fk.lcd300_mp, arg, (cmd >> 16) & 0x3fff);
			fk.lcd0_absent = 0;
			memcpy(fk.lcd_indim_otype[0], arg, 8);
		}
		return 0;
	case 37:	/* LCD310 GET_MP; LCD210 GET_MP_INIT_DONE */
		if (l)
			*u = fk.lcd1_up;
		else
			memcpy(arg, fk.lcd300_mp, (cmd >> 16) & 0x3fff);
		return 0;
	case 38:	/* LCD310 GET_MP_INIT_DONE / GET_CHSCALE; LCD210 GET_MP (all of it) */
		if (l)
			memcpy(arg, fk.lcd200_mp, KAPI_LP64 ? 184 : 168);
		else if (((cmd >> 16) & 0x3fff) == 4)
			*u = !fk.lcd0_absent;
		else
			memcpy(u + 1, fk.lcd_chscale + 1, 24);
		return 0;
	case 39:
		memcpy(fk.lcd_chscale, u, sizeof(fk.lcd_chscale));
		return 0;
	case 52:	/* LCD310: a write-back job queued */
		memcpy(fk.wb_job, arg, (cmd >> 16) & 0x3fff);
		fk.nr_wb_queue++;
		return 0;
	case 53:	/* ... and taken: { width, height, 0.., paddr, 0.. } */
		if (!fk.nr_wb_queue)
			return errno = ENOENT, -1;
		memset(arg, 0, (cmd >> 16) & 0x3fff);
		memcpy(arg, fk.wb_job, 8);
		memcpy((char *)arg + 24, fk.wb_job + 24, KAPI_LP64 ? 8 : 4);
		fk.nr_wb_queue--;
		return 0;
	default:
		if (arg && ((cmd >> 30) & 2) && !((cmd >> 30) & 1))
			memset(arg, 0, (cmd >> 16) & 0x3fff);
		return 0;
	}
}

/* /dev/hdmi20 (17), /dev/tve100 (18), the VGA monitor's I2C bus (19) */
static int edid_ioctl(int fd, unsigned long cmd, void *arg)
{
	unsigned char *b = arg;

	if (fd == 17 && (cmd & 0xff) == 1) {
		memset(b, 0, 0x1408);
		memcpy(b + 0x1204, &fk.hdmi_edid_len, 4);
		memcpy(b + 0x1208, fk.hdmi_edid, fk.hdmi_edid_len);
		return 0;
	}
	if (fd == 17 && (cmd & 0xff) == 2) {
		memcpy(b, fk.hdmi_svd, 32);
		return 0;
	}
	if (fd == 18 && cmd == 0xc0047404) {
		*(int *)arg = fk.vga_bus;
		return 0;
	}
	if (fd == 19 && cmd == 0x0706)
		return (uintptr_t)arg == 0x50 ? 0 : -1;
	return errno = ENOTTY, -1;
}

/* /dev/kflow_audioio (26) */
static int audio_ioctl(unsigned long cmd, void *arg)
{
	switch (cmd) {
	case KFLOW_AUDIOIO_IOC_HW_SPEC_INFO:
		((kflow_au_hw_spec_t *)arg)->in_align = 4;
		((kflow_au_hw_spec_t *)arg)->out_align = 4;
		return 0;
	case KFLOW_AUDIOIO_IOC_FD_OPEN:
		fk.nr_au_open++;
		fk.au_open_fd = *(uint32_t *)arg;
		return 0;
	case KFLOW_AUDIOIO_IOC_FD_CLOSE:
		fk.nr_au_close++;
		fk.au_close_fd = *(uint32_t *)arg;
		return 0;
	case KFLOW_AUDIOIO_IOC_GET_BASIC: {
		kflow_au_basic_t *b = arg;

		b->sample_rate = b->is_tx && b->dev == 4 ? 48000 : 8000;
		b->sample_size = 16;
		b->channel_type = 1;
		return 0;
	}
	case KFLOW_AUDIOIO_IOC_SET_BASIC:
		fk.nr_au_set_basic++;
		memcpy(&fk.au_basic, arg, sizeof(fk.au_basic));
		return 0;
	case KFLOW_AUDIOIO_IOC_SET_VOLUME:
		fk.nr_au_volume++;
		memcpy(&fk.au_volume, arg, sizeof(fk.au_volume));
		return 0;
	case KFLOW_AUDIOIO_IOC_LIVESOUND:
		fk.nr_au_live++;
		memcpy(&fk.au_live, arg, sizeof(fk.au_live));
		return 0;
	default:
		return errno = ENOTTY, -1;
	}
}

/* /dev/kflow_osg: keeps the sets and the palettes */
static int osg_ioctl(unsigned long cmd, void *arg)
{
	switch (cmd) {
	case IOCTL_OSG_SET_MULTI_WINDOW: {
		osg_multi_window_t *a = arg;

		fk.nr_osg_win++;
		fk.osg_win_fd = a->fd;
		fk.osg_win_num = a->num;
		memset(fk.osg_win, 0, sizeof(fk.osg_win));
		memcpy(fk.osg_win, (void *)(uintptr_t)a->p_win, (a->num < 16 ? a->num : 16) * sizeof(osg_window_info_t));
		return 0;
	}
	case IOCTL_OSG_SET_MULTI_MASK: {
		osg_multi_mask_t *a = arg;

		fk.nr_osg_mask++;
		fk.osg_mask_fd = a->fd;
		fk.osg_mask_num = a->num;
		memset(fk.osg_mask, 0, sizeof(fk.osg_mask));
		memcpy(fk.osg_mask, (void *)(uintptr_t)a->p_win, (a->num < 16 ? a->num : 16) * sizeof(osg_mask_win_t));
		return 0;
	}
	case IOCTL_OSG_SET_GRAPH_PALETTE:
	case IOCTL_OSG_SET_MASK_PALETTE:
		fk.nr_osg_pal_set++;
		memcpy(&fk.osg_pal[cmd == IOCTL_OSG_SET_MASK_PALETTE], arg, sizeof(osg_table_t));
		return 0;
	case IOCTL_OSG_GET_GRAPH_PALETTE:
	case IOCTL_OSG_GET_MASK_PALETTE:
		memcpy(arg, &fk.osg_pal[cmd == IOCTL_OSG_GET_MASK_PALETTE], sizeof(osg_table_t));
		return 0;
	}
	return errno = ENOTTY, -1;
}

/* /dev/kflow_gfx: keeps the arrays, does nothing to the pictures */
static int gfx_ioctl(unsigned long cmd, void *arg)
{
	unsigned int n;

	if (fk.nr_gfx < 32)
		fk.gfx_cmds[fk.nr_gfx] = cmd;
	fk.nr_gfx++;
	if (cmd == IOCTL_GFX_GET_SYSCAPS) {
		static const gfx_syscaps_t c = { 16, 4, 4, 4096, 4096, 2, 2 };

		memcpy(arg, &c, sizeof(c));
		return 0;
	}
	if (cmd == IOCTL_GFX_SCA) {
		gfx_ssca_ioc_t *a = arg;

		n = a->job_num < 16 ? a->job_num : 16;
		fk.gfx_jobs = a->job_num;
		memcpy(fk.gfx_in, (void *)(uintptr_t)a->p_in, n * sizeof(gfx_ssca_img_t));
		memcpy(fk.gfx_out, (void *)(uintptr_t)a->p_out, n * sizeof(gfx_ssca_img_t));
		return 0;
	}
	if (cmd == IOCTL_GFX_AGE_COPY || cmd == IOCTL_GFX_AGE_DRAW_RECT || cmd == IOCTL_GFX_AGE_DRAW_LINE ||
	    cmd == IOCTL_GFX_AGE_ROTATE) {
		gfx_age_ioc_t *a = arg;

		n = a->job_num < 16 ? a->job_num : 16;
		fk.gfx_jobs = a->job_num;
		if (!a->job_num || a->job_num > 256)
			return errno = EINVAL, -1;
		memcpy(fk.gfx_s1, (void *)(uintptr_t)a->p_src1, n * sizeof(gfx_age_src1_t));
		memcpy(fk.gfx_s2, (void *)(uintptr_t)a->p_src2, n * sizeof(gfx_age_src2_t));
		memcpy(fk.gfx_bl, (void *)(uintptr_t)a->p_blend, n * sizeof(gfx_age_blend_t));
		memcpy(fk.gfx_d, (void *)(uintptr_t)a->p_dst, n * sizeof(gfx_age_dst_t));
		return 0;
	}
	return errno = ENOTTY, -1;
}

/* value-argument ioctls (NA51068's /dev/gm2d): no fake device takes them */
int hd_sys_ioctl_val(int fd, unsigned long cmd, unsigned long val)
{
	(void)fd;
	(void)cmd;
	(void)val;
	errno = ENOTTY;
	return -1;
}

int hd_sys_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	fk.nr_ioctls++;
#if !KAPI_LP64
	if (fake_build() == VPD_ABI_V2132) {
		int r;

		if (ioctl_v2132(cmd, arg, &r))
			return r;
	} else if (v2132_number(cmd)) {
		printf("fake v2.133 kernel: a v2.132 ioctl %08lx\n", cmd);
		errno = ENOTTY;
		return -1;
	}
#endif
	if ((fd >= 20 && fd <= 25) || fd == 13 || fd == 16)
		return lcd_ioctl(fd, cmd, arg);
	if (fd == 17 || fd == 18 || fd == 19)
		return edid_ioctl(fd, cmd, arg);
	if (fd == 26)
		return audio_ioctl(cmd, arg);
	if (fd == 27)
		return gfx_ioctl(cmd, arg);
	if (fd == 28)
		return osg_ioctl(cmd, arg);
	switch (cmd) {
	case VPD_GET_CLEAR_STATE: {
		vpd_get_clr_win_t *g = arg;

		fk.nr_clear_state++;
		g->clrwin_stat = fk.clear_state ? fk.clear_state : 1;
		return 0;
	}
	case VPD_CLEAR_WINDOW:
		fk.nr_clear_win++;
		memcpy(&fk.clear_win, arg, sizeof(fk.clear_win));
		return 0;
	case VPD_GET_DRAW_LINE:
		((vpd_draw_lines_t *)arg)->line_nu = fk.draw_lines;
		return 0;
	case VPD_DRAW_LINE:
		fk.nr_draw_line++;
		fk.draw_lines = ((vpd_draw_lines_t *)arg)->line_nu;
		return 0;
	case VPD_GET_PLATFORM_VERSION:
		memset(arg, 0, sizeof(vpd_version_t));
		((vpd_version_t *)arg)->version = fk.version ? fk.version : VPD_GMLIB_VERSION;
		return 0;
	case VPD_GET_PLATFORM_INFO:
		platform_info(arg);
		return 0;
	case VPD_SET_GRAPH: {
		vpd_graph_t *g = arg;

		if (fk.fail_set_graph > 0) {
			fk.fail_set_graph--;
			errno = EINVAL;
			return -1;
		}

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
		a->info.addr_pa = fk.ms_alloc_pa ? fk.ms_alloc_pa : 0x20000000;
		fk.nr_ms_alloc++;
		return 0;
	}
	case USR_MS_FREE_BUFFER:
		fk.nr_ms_free++;
		return 0;
	case VPD_GET_MEM_INIT_STATE:
		*(int *)arg = fk.mem_state ? fk.mem_state : fk.mem_init;	/* what a test sets, else laid by VPD_SET_MEM_INIT */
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
		raw(cmd, arg, sizeof(fk.trig_dec));
		memcpy(&fk.trig_dec, arg, sizeof(fk.trig_dec));
		fk.nr_trig_dec++;
		return 0;
	case USR_PROC_TRIGGER_VPE:
		raw(cmd, arg, 16 * sizeof(fk.trig_vpe));
		memcpy(&fk.trig_vpe, arg, sizeof(fk.trig_vpe));
		fk.nr_trig_vpe++;
		return 0;
	case USR_PROC_TRIGGER_OSG:
		raw(cmd, arg, sizeof(fk.trig_osg));
		memcpy(&fk.trig_osg, arg, sizeof(fk.trig_osg));
		fk.nr_trig_osg++;
		return 0;
	case USR_PROC_RECV_DATA_OSG: {	/* the last pushed picture, done */
		usr_recv_osg_t *r = arg;

		r->fd = fk.trig_osg.fd;
		r->addr_pa = fk.trig_osg.in.addr_pa;
		r->status = 1;
		r->p_user_data = fk.trig_osg.p_user_data;
		fk.nr_recv++;
		return 0;
	}
	case VCAP_IOC_VG_FD_CONVERT: {	/* the entity fd's channel (platform: engine 4n = channel n): vi n, ch 0 */
		vcap_ioc_vg_fd_t *v = arg;

		v->chip = 0;
		v->vcap = 0;
		v->vi = (unsigned char)(((v->fd >> 12) & 0xff) / 4);
		v->ch = 0;
		v->path = (unsigned char)(v->fd & 0xfff);
		return 0;
	}
	case H26X_ENC_IOC_SET_OSG_WIN:
		memcpy(&fk.venc_osd, arg, sizeof(fk.venc_osd));
		fk.nr_venc_osd++;
		return 0;
	case H26X_ENC_IOC_SET_MASK_WIN:
		memcpy(&fk.venc_mask, arg, sizeof(fk.venc_mask));
		fk.nr_venc_mask++;
		return 0;
	case H26X_ENC_IOC_SET_MASK_MOSAIC:
		memcpy(&fk.venc_mosaic, arg, sizeof(fk.venc_mosaic));
		return 0;
	case H26X_ENC_IOC_SET_MASK_PAL:
		memcpy(&fk.venc_pal, arg, sizeof(fk.venc_pal));
		return 0;
	case H26X_ENC_IOC_GET_MASK_PAL:
		memcpy((char *)arg + 4, (char *)&fk.venc_pal + 4, sizeof(fk.venc_pal) - 4);
		return 0;
	case VPE_IOC_SET_MASK_WIN_INFO: {
		vpe_mask_win_t *w = arg;

		if (w->mask_idx < 0 || w->mask_idx > 7)
			return errno = EINVAL, -1;
		fk.vpe_win[w->mask_idx] = *w;
		fk.nr_vpe_mask++;
		return 0;
	}
	case VPE_IOC_SET_MASK_PARAM_INFO: {
		vpe_mask_param_t *q = arg;

		if (q->mask_idx < 0 || q->mask_idx > 7)
			return errno = EINVAL, -1;
		fk.vpe_param[q->mask_idx] = *q;
		return 0;
	}
	case VPE_IOC_SET_MASK_MOSAIC_SIZE:
		return 0;
	case VPE_IOC_SET_PATTERN_IMAGE:
	case VPE_IOC_GET_PATTERN_IMAGE: {
		vpe_pat_img_t *q = arg;

		if (q->index > 4)
			return errno = EINVAL, -1;
		if (cmd == VPE_IOC_SET_PATTERN_IMAGE)
			fk.pat_img[q->index] = *q;
		else
			*q = fk.pat_img[q->index];
		return 0;
	}
	case VPE_IOC_SET_PATTERN_SEL:
		fk.pat_sel = *(vpe_pat_sel_t *)arg;
		fk.nr_pat_sel++;
		return 0;
	case VPE_IOC_GET_PATTERN_SEL:
		*(vpe_pat_sel_t *)arg = fk.pat_sel;
		return 0;
	case VPE_IOC_SET_SCA_WK_BUF: {
		vpe_sca_buf_t *q = arg;

		fk.nr_sca_set++;
		if (fk.sca_refuse_minor && (q->fd & 0xfff) == fk.sca_refuse_minor)
			return errno = EINVAL, -1;
		fk.sca_buf = *q;
		return 0;
	}
	case VPE_IOC_GET_SCA_WK_BUF:
		((vpe_sca_buf_t *)arg)->ddr_id = fk.sca_buf.ddr_id;
		((vpe_sca_buf_t *)arg)->pbuf_addr = fk.sca_buf.pbuf_addr;
		((vpe_sca_buf_t *)arg)->pbuf_size = fk.sca_buf.pbuf_size;
		return 0;
	case VPE_IOC_SET_SCA_UV_SWAP:
		fk.uv_swap = *(vpe_uv_swap_t *)arg;
		fk.nr_uv_swap++;
		return 0;
	case VPE_IOC_GET_HW_SPEC_INFO: {
		vpe_hw_info_t *q = arg;

		fk.hw_spec = *q;
		fk.nr_hw_spec++;
		q->dst_min_w = q->dst_min_h = 64;
		q->src_valid = q->dst_valid = 1;
		return 0;
	}
	case VPE_IOC_GET_MASK_WIN_INFO: {
		vpe_mask_win_t *w = arg;

		if (w->mask_idx < 0 || w->mask_idx > 7)
			return errno = EINVAL, -1;
		*w = fk.vpe_win[w->mask_idx];
		return 0;
	}
	case VPE_IOC_GET_MASK_PARAM_INFO: {
		vpe_mask_param_t *q = arg;

		if (q->mask_idx < 0 || q->mask_idx > 7)
			return errno = EINVAL, -1;
		*q = fk.vpe_param[q->mask_idx];
		return 0;
	}
	case VCAP_IOC_MASK_CTRL:
		memcpy(&fk.vcap_mask_ctrl[fk.nr_vcap_mask_ctrl++ % 8], arg, sizeof(vcap_ioc_mask_ctrl_t));
		return 0;
	case VCAP_IOC_MASK_SET_WIN:
		memcpy(&fk.vcap_mask_win, arg, sizeof(fk.vcap_mask_win));
		fk.nr_vcap_mask_win++;
		return 0;
	case VCAP_IOC_PALETTE_SET_COLOR: {
		vcap_ioc_palette_t *q = arg;

		if (q->p_id >= 8)
			return errno = EINVAL, -1;
		fk.vcap_pal[q->p_id] = q->color;
		return 0;
	}
	case VCAP_IOC_PALETTE_GET_COLOR: {
		vcap_ioc_palette_t *q = arg;

		if (q->p_id >= 8)
			return errno = EINVAL, -1;
		q->color = fk.vcap_pal[q->p_id];
		return 0;
	}
	case USR_PROC_TRIGGER_LCD:
		raw(cmd, arg, sizeof(fk.trig_lcd));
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

		raw(cmd, arg, sizeof(fk.vg_get));
		memcpy(&fk.vg_get, arg, sizeof(fk.vg_get));
		fk.nr_vg_get++;
		if (fk.vg_errno) {
			errno = fk.vg_errno;
			return -1;
		}
		memcpy(&v->buf, &fk.vg_reply.buf, offsetof(vpd_vg_buffer_t, post_handling) - offsetof(vpd_vg_buffer_t, buf));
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
	case VPD_SET_HDAL_MODULE_INFO: {
		vpd_hdal_module_info_t *m = arg;

		fk.nr_module_info++;
		if (m->cmd == VPD_HDAL_CMD_PID)
			fk.pids += m->arg[0] ? 1 : (fk.pids > 0 ? -1 : 0);
		else if (m->cmd == VPD_HDAL_CMD_SHARE)
			fk.share_flag = !!m->arg[0];
		return 0;
	}
	case VPD_GET_HDAL_MODULE_INFO: {
		vpd_hdal_module_info_t *m = arg;

		memset(m, 0, sizeof(*m));
		m->arg[VPD_HDAL_INFO_PIDS] = fk.pids > 0;
		m->arg[VPD_HDAL_INFO_SHARE] = fk.share_flag;
		return 0;
	}
	case USR_MS_POOL_LAYOUT: {
		ms_fixed_pool_layout_t *l = arg;

		fk.layout = *l;
		if (l->layout_attr_nr > 0 && l->layout_attr_nr <= 4)
			memcpy(fk.layout_attr, (void *)(uintptr_t)l->layout_attr,
			       l->layout_attr_nr * sizeof(ms_layout_attr_t));
		fk.nr_layout++;
		return 0;
	}
	case USR_MS_GET_POOL_BUF_INFO: {
		ms_pool_buf_info_t *q = arg;
		struct { kulong pa; uint32_t size; } *e = (void *)(uintptr_t)q->buf_info;
		int i;

		snprintf(fk.usedbuf_pool, sizeof(fk.usedbuf_pool), "%s", q->pool_name);
		/* two blocks in use */
		for (i = 0; i < 2 && i < q->buf_info_nr; i++) {
			e[i].pa = 0x12000000 + i * 0x10000;
			e[i].size = 0x10000;
		}
		q->buf_info_nr = 2;
		return 0;
	}
	case VPD_SET_CHK_TRI_BUF_INFO:
	case VPD_GET_CHK_TRI_BUF_INFO: {
		vpd_chk_trigger_buf_t *c = arg;

		if (c->type >= 16)
			return errno = EINVAL, -1;
		if (cmd == VPD_SET_CHK_TRI_BUF_INFO)
			fk.chk_trig[c->type] = *c;
		else
			*c = fk.chk_trig[c->type];
		return 0;
	}
	case H26X_ENC_IOC_SET_INFO_BUFFER_INFO:
		if (fk.nr_info < 4)
			fk.info_bufs[fk.nr_info] = *(h26x_info_buffer_t *)arg;
		fk.nr_info++;
		return 0;
	case _IOW('h', 1, uint32_t[6]): {	/* /dev/dma_util: a copy in the fake HDAL memory */
		uint32_t *d = arg;

		memcpy(fk.dma, d, sizeof(fk.dma));
		fk.nr_dma++;
		if (d[4] % 32 || d[1] < FAKE_MEM_BASE || d[3] < FAKE_MEM_BASE ||
		    d[1] + d[4] > FAKE_MEM_BASE + FAKE_MEM_SIZE || d[3] + d[4] > FAKE_MEM_BASE + FAKE_MEM_SIZE)
			return errno = EINVAL, -1;
		memmove(fake_mem + d[1] - FAKE_MEM_BASE, fake_mem + d[3] - FAKE_MEM_BASE, d[4]);
		return 0;
	}
	case H26X_ENC_IOC_SET_BUFFER_INFO:
		if (fk.nr_ref < 8)
			memcpy(&fk.ref_bufs[fk.nr_ref], arg, sizeof(fk.ref_bufs[0]));
		fk.nr_ref++;
		return 0;
	case USR_PROC_TRIGGER_ADV_ENCODE:
		raw(cmd, arg, sizeof(fk.trig_enc));
		memcpy(&fk.trig_enc, arg, sizeof(fk.trig_enc));
		fk.nr_trig_enc++;
		return 0;
	case USR_PROC_RECV_DATA_ADV_ENC:
		memcpy(&((usr_recv_enc_t *)arg)->fd, &fk.recv_enc.fd, sizeof(fk.recv_enc) - offsetof(usr_recv_enc_t, fd));
		fk.nr_recv++;
		return 0;
	case VPD_PULL_OUT_BUFFER:	/* the number says a VG buffer; the pull structure is passed */
		raw(cmd, arg, sizeof(fk.pull_in));
		memcpy(&fk.pull_in, arg, sizeof(fk.pull_in));
		memcpy(((vpd_pull_t *)arg)->bs, fk.pull.bs, sizeof(fk.pull) - offsetof(vpd_pull_t, bs));
		fk.nr_pull++;
		return 0;
	case VPD_RELEASE_OUT_BUFFER:	/* its dout part */
		raw(cmd, arg, sizeof(fk.release));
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
		raw(cmd, (void *)(uintptr_t)h->multi_bs, h->nr_bs * sizeof(vpd_multi_dout_t));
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
	case USR_PROC_TRIGGER_AU_RENDER:
		raw(cmd, arg, sizeof(fk.trig_aur));
		memcpy(&fk.trig_aur, arg, sizeof(fk.trig_aur));
		fk.nr_trig_aur++;
		return 0;
	case USR_PROC_TRIGGER_AU_GRAB:
		raw(cmd, arg, sizeof(fk.trig_aug));
		memcpy(&fk.trig_aug, arg, sizeof(fk.trig_aug));
		fk.nr_trig_aug++;
		return 0;
	case USR_PROC_RECV_DATA_AU_GRAB: {
		usr_recv_au_grab_t *r = arg;

		fk.recv_aug.queue_handle = r->queue_handle;
		fk.recv_aug.wait_ms = r->wait_ms;
		memcpy(r, &fk.recv_aug, sizeof(*r));
		fk.nr_recv++;
		return 0;
	}
	case USR_PROC_TRIGGER_CAPTURE:
		raw(cmd, arg, sizeof(fk.trig_cap));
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

unsigned char fake_mem[FAKE_MEM_SIZE];

void *hd_sys_mmap(size_t len, int fd, uint64_t off)
{
	if (fk.mmap_fail)
		return NULL;
	if (fd == 12 && off >= FAKE_MEM_BASE && off + len <= FAKE_MEM_BASE + FAKE_MEM_SIZE)
		return fake_mem + (off - FAKE_MEM_BASE);
	return calloc(1, len);
}

int hd_sys_munmap(void *p, size_t len)
{
	if ((unsigned char *)p >= fake_mem && (unsigned char *)p < fake_mem + FAKE_MEM_SIZE)
		return 0;
	free(p);
	return 0;
}

ssize_t hd_sys_read(int fd, void *buf, size_t len)
{
	const char *s = fd == FD_SYS_VPD_VERSION || fd == FD_SYS_OPEN_BUILD ? sysfs(fd) : NULL;
	size_t n;

	if (fd == 19) {	/* a VGA monitor's EDID: 128 bytes */
		fk.nr_i2c_read++;
		for (n = 0; n < len && n < 128; n++)
			((unsigned char *)buf)[n] = (unsigned char)(n ^ 0x5a);
		return n;
	}

	if (!s)
		return 0;
	n = strlen(s) < len ? strlen(s) : len;
	memcpy(buf, s, n);
	return n;
}

int hd_sys_poll_in(int fd, int timeout_ms)
{
	return 0;
}

int hd_sys_access(const char *path)
{
	return -1;
}
