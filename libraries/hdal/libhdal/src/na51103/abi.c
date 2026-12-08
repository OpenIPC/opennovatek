// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: which vpd user ABI the kernel speaks, and the v2.132 one.
 *
 * Two builds of the vendor vpd run on the 32-bit NA51103 boards, each with
 * the libhdal it was built with: v2.132 (Feb 2023: NBD80N32RA-KL-V3,
 * Herospeed's NT98632 firmware) and v2.133 (Aug 2023: AHB80N04R-MH-V3). They
 * differ in the user triggers, the VG buffers and the bitstream structures:
 * v2.133 has a word more in a buffer description (usr_buffer_info_t 64
 * bytes, 60 in v2.132), a force_keyframe word in the encoder trigger, a
 * second fragment in the datain buffer and a longer dataout bitstream head
 * (DDR id, physical address, a second part); the audio triggers are 96
 * bytes there, 104 in v2.133. Their ioctl numbers carry the
 * sizes, except the display trigger (192 bytes in both, its fields after
 * the buffer 4 bytes apart) and the two list ioctls (whose numbers carry
 * only their header). Within v2.132 the encoder trigger differs once more:
 * Xiongmai's NBD vpd takes it with force_keyframe (752 bytes), Herospeed's
 * without (744); see enc132 below. A vendor library is built for one of them; this one
 * finds out at hd_common_init which one the kernel has, and speaks it.
 *
 * kapi.h declares the v2.133 layouts (AArch64: their v2.136 widening). Each
 * v2.132 structure is the v2.133 one with some 32-bit words left out (and
 * padded to its size): the tables below name those words, and
 * nvt_vpd_ioctl() packs an argument into the v2.132 layout before the
 * ioctl and unpacks the kernel's answer after it.
 *
 * Choosing: the vendor modules say their build in their module version
 * (MODULE_VERSION "v2.132" / "v2.133": /sys/module/vpd/version); open_vpd
 * serves either, as its parameter vendor_build says
 * (/sys/module/open_vpd/parameters/vendor_build; its module version is
 * fixed). VPD_GET_PLATFORM_VERSION does not tell them apart: both report
 * gmlib 1.14 and their build date and time (which differ between vendors
 * shipping the same build, e.g. v2.132 of Feb 7 and of Feb 10 2023), and
 * there is no ioctl one build refuses harmlessly that the other serves.
 * The environment variable LIBHDAL_VPD_ABI=v2.132|v2.133 overrides; without
 * any of these the library speaks v2.132, as it did before it could choose.
 */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

#define ABI_ENV			"LIBHDAL_VPD_ABI"
#define OPEN_VPD_BUILD		"/sys/module/open_vpd/parameters/vendor_build"
#define VENDOR_VPD_VERSION	"/sys/module/vpd/version"

/* "v2.132" (or "2.132") -> 132 or 133; 0 if it is no vpd build name */
static int abi_of_name(const char *s)
{
	unsigned int major, minor;
	char end;

	if (*s == 'v')
		s++;
	if (sscanf(s, "%u.%u%c", &major, &minor, &end) < 2 || major != 2 || minor < 100)
		return 0;
	return minor >= VPD_ABI_V2133 ? VPD_ABI_V2133 : VPD_ABI_V2132;
}

/* the first line of a small (sysfs) file; -1 if there is none */
static int read_line(const char *path, char *buf, size_t len)
{
	int fd = hd_sys_open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = hd_sys_read(fd, buf, len - 1);
	hd_sys_close(fd);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	buf[strcspn(buf, "\r\n")] = 0;
	return 0;
}

int nvt_vpd_abi_detect(void)
{
	const char *env = getenv(ABI_ENV);
	char line[32];
	int abi;

	if (KAPI_LP64) {
		g_nvt.vpd_abi = VPD_ABI_V2136;
		return g_nvt.vpd_abi;
	}
	if (env && *env) {
		abi = abi_of_name(env);
		if (abi) {
			g_nvt.vpd_abi = abi;
			return abi;
		}
		HDAL_LOG("%s=%s: not v2.132 or v2.133, ignored", ABI_ENV, env);
	}
	/* open_vpd: the vendor build whose ABI it serves */
	if (read_line(OPEN_VPD_BUILD, line, sizeof(line)) == 0 && (abi = abi_of_name(line)) != 0) {
		g_nvt.vpd_abi = abi;
		return abi;
	}
	/* the vendor vpd: its build */
	if (read_line(VENDOR_VPD_VERSION, line, sizeof(line)) == 0 && (abi = abi_of_name(line)) != 0) {
		g_nvt.vpd_abi = abi;
		return abi;
	}
	HDAL_LOG("the vpd build is not known (no %s or %s): speaking v2.132 (%s=v2.133 to change)",
		 VENDOR_VPD_VERSION, OPEN_VPD_BUILD, ABI_ENV);
	g_nvt.vpd_abi = VPD_ABI_V2132;
	return g_nvt.vpd_abi;
}

const char *nvt_vpd_abi_name(void)
{
	switch (g_nvt.vpd_abi) {
	case VPD_ABI_V2132: return "v2.132";
	case VPD_ABI_V2133: return "v2.133";
	case VPD_ABI_V2136: return "v2.136";
	default: return "?";
	}
}

/* NA51103: only the vpd's ABI differs between kernels */
int hd_chip_ioctl(int fd, unsigned long cmd, void *arg, size_t dump_len)
{
	if (fd >= 0 && fd == g_nvt.vpd_fd)
		return nvt_vpd_ioctl(cmd, arg, dump_len);
	return hd_sys_ioctl(fd, cmd, arg, dump_len);
}

#if KAPI_LP64

int nvt_vpd_ioctl(unsigned long cmd, void *arg, size_t dump_len)
{
	return hd_sys_ioctl(g_nvt.vpd_fd, cmd, arg, dump_len);
}

#else

/*
 * A structure's v2.132 layout: the v2.133 one without the 32-bit words at
 * hole[] (ascending offsets), zero-padded (or cut) to narrow bytes. cmd132
 * is the v2.132 ioctl number; size the bytes the kernel reads and writes.
 */
struct v2132 {
	unsigned long cmd, cmd132;
	unsigned short wide, narrow;
	unsigned short hole[16];
	unsigned short nhole;
};

/* an ioctl number with another size */
#define IOC_SIZE(cmd, size)	(((cmd) & ~(0x3fffUL << 16)) | (unsigned long)(size) << 16)
/* the word after a buffer description's size */
#define BUF(t, f)		(offsetof(t, f) + offsetof(usr_buf_t, reserved))
/* the words of a dataout bitstream description v2.132 has not */
#define DOUT_BS(o)		(o) + offsetof(vpd_dout_bs_t, ddr_id), (o) + offsetof(vpd_dout_bs_t, bs_pa), \
				(o) + offsetof(vpd_dout_bs_t, bs2_va), (o) + offsetof(vpd_dout_bs_t, bs2_pa), \
				(o) + offsetof(vpd_dout_bs_t, bs2_len), (o) + offsetof(vpd_dout_bs_t, reserved15)
#define N(...)			{ __VA_ARGS__ }, sizeof((unsigned short[]){ __VA_ARGS__ }) / sizeof(unsigned short)

static const struct v2132 tables[] = {
	{ USR_PROC_TRIGGER_DECODE, IOC_SIZE(USR_PROC_TRIGGER_DECODE, 440), sizeof(usr_trigger_decode_t), 440,
	  N(BUF(usr_trigger_decode_t, in_bs), BUF(usr_trigger_decode_t, out), BUF(usr_trigger_decode_t, vps),
	    BUF(usr_trigger_decode_t, sps), BUF(usr_trigger_decode_t, pps), BUF(usr_trigger_decode_t, ref)) },
	{ USR_PROC_TRIGGER_VPE, IOC_SIZE(USR_PROC_TRIGGER_VPE, 352), sizeof(usr_trigger_vpe_t), 352,
	  N(BUF(usr_trigger_vpe_t, in), BUF(usr_trigger_vpe_t, out)) },
	{ USR_PROC_PUSH_LIST_VPE, IOC_SIZE(USR_PROC_PUSH_LIST_VPE, 352), sizeof(usr_trigger_vpe_t), 352,
	  N(BUF(usr_trigger_vpe_t, in), BUF(usr_trigger_vpe_t, out)) },
	/* the same number: 188 bytes padded to 192 */
	{ USR_PROC_TRIGGER_LCD, USR_PROC_TRIGGER_LCD, sizeof(usr_trigger_lcd_t), 192,
	  N(BUF(usr_trigger_lcd_t, in)) },
	{ USR_PROC_TRIGGER_OSG, USR_PROC_TRIGGER_OSG, sizeof(usr_trigger_osg_t), 144,
	  N(BUF(usr_trigger_osg_t, in)) },
	/* v2.133's padding after p_user_data left out too */
	{ USR_PROC_TRIGGER_CAPTURE, IOC_SIZE(USR_PROC_TRIGGER_CAPTURE, 216), sizeof(usr_trigger_cap_t), 216,
	  N(BUF(usr_trigger_cap_t, out), offsetof(usr_trigger_cap_t, p_user_data) + 4) },
	{ USR_PROC_TRIGGER_ADV_ENCODE, IOC_SIZE(USR_PROC_TRIGGER_ADV_ENCODE, 744), sizeof(usr_trigger_enc_t), 744,
	  N(BUF(usr_trigger_enc_t, in), BUF(usr_trigger_enc_t, out), BUF(usr_trigger_enc_t, ref),
	    offsetof(usr_trigger_enc_t, force_keyframe)) },
	{ VPD_GET_VG_BUFFER, IOC_SIZE(VPD_GET_VG_BUFFER, 248), sizeof(vpd_vg_buffer_t), 248,
	  N(BUF(vpd_vg_buffer_t, buf), offsetof(vpd_vg_buffer_t, reserved)) },
	{ VPD_RELEASE_VG_BUFFER, IOC_SIZE(VPD_RELEASE_VG_BUFFER, 248), sizeof(vpd_vg_buffer_t), 248,
	  N(BUF(vpd_vg_buffer_t, buf), offsetof(vpd_vg_buffer_t, reserved)) },
	/* the number says a VG buffer (248); 456 bytes are passed */
	{ VPD_PULL_OUT_BUFFER, IOC_SIZE(VPD_PULL_OUT_BUFFER, 248), sizeof(vpd_pull_t), 456,
	  N(DOUT_BS(offsetof(vpd_pull_t, bs)), offsetof(vpd_pull_t, bs2_pa), offsetof(vpd_pull_t, bs2_len),
	    offsetof(vpd_pull_t, reserved2), offsetof(vpd_pull_t, reserved2) + 4,
	    DOUT_BS(offsetof(vpd_pull_t, dout.bs))) },
	/* the dout (232 bytes) under a 248-byte number: padded to that */
	{ VPD_RELEASE_OUT_BUFFER, IOC_SIZE(VPD_RELEASE_OUT_BUFFER, 248), sizeof(vpd_dout_t), 248,
	  N(DOUT_BS(offsetof(vpd_dout_t, bs))) },
	/* the audio triggers: the buffer description and v2.133's padding */
	{ USR_PROC_TRIGGER_AU_RENDER, IOC_SIZE(USR_PROC_TRIGGER_AU_RENDER, 96), sizeof(usr_trigger_au_render_t), 96,
	  N(BUF(usr_trigger_au_render_t, in), offsetof(usr_trigger_au_render_t, pad)) },
	{ USR_PROC_TRIGGER_AU_GRAB, IOC_SIZE(USR_PROC_TRIGGER_AU_GRAB, 96), sizeof(usr_trigger_au_grab_t), 96,
	  N(BUF(usr_trigger_au_grab_t, out), offsetof(usr_trigger_au_grab_t, pad)) },
	/* the list ioctls: their entries (the numbers stay) */
	{ VPD_PUT_COPY_MULTI_DIN, VPD_PUT_COPY_MULTI_DIN, sizeof(vpd_multi_din_t), 176,
	  N(offsetof(vpd_multi_din_t, din.din_buf.va2), offsetof(vpd_multi_din_t, din.din_buf.pa2),
	    offsetof(vpd_multi_din_t, din.din_buf.size2), offsetof(vpd_multi_din_t, din.din_buf.total)) },
	{ VPD_GET_COPY_MULTI_DOUT, VPD_GET_COPY_MULTI_DOUT, sizeof(vpd_multi_dout_t), 456,
	  N(DOUT_BS(offsetof(vpd_multi_dout_t, dout.bs))) },
};

/* v2.133 -> v2.132 */
static void pack(const struct v2132 *t, const unsigned char *w, unsigned char *n)
{
	size_t from = 0, to = 0, i, len;

	memset(n, 0, t->narrow);
	for (i = 0; i <= t->nhole && to < t->narrow; i++) {
		size_t end = i < t->nhole ? t->hole[i] : t->wide;

		len = end - from;
		if (len > (size_t)(t->narrow - to))
			len = t->narrow - to;
		memcpy(n + to, w + from, len);
		to += len;
		from = end + 4;
	}
}

/* v2.132 -> v2.133: the words v2.132 has not are left as they were */
static void unpack(const struct v2132 *t, const unsigned char *n, unsigned char *w)
{
	size_t from = 0, to = 0, i, len;

	for (i = 0; i <= t->nhole && from < t->narrow; i++) {
		size_t end = i < t->nhole ? t->hole[i] : t->wide;

		len = end - to;
		if (len > (size_t)(t->narrow - from))
			len = t->narrow - from;
		memcpy(w + to, n + from, len);
		from += len;
		to = end + 4;
	}
}

/* the VPE trigger's job group: always this many entries (vpd reads them all) */
#define VPE_GROUP	16

static int ioctl_v2132(const struct v2132 *t, unsigned long cmd, void *arg)
{
	unsigned char one[VPE_GROUP * 352], *n = one, *w = arg;
	vpd_put_copy_multi_bs_t din;
	vpd_get_copy_multi_bs_t dout;
	unsigned int count = 1, i;
	void *karg = n;
	int ret, err;

	/* the list ioctls: the header names the entries (a copy names the packed ones) */
	if (cmd == VPD_PUT_COPY_MULTI_DIN) {
		memcpy(&din, arg, sizeof(din));
		count = din.nr_bs;
		w = (unsigned char *)(uintptr_t)din.multi_bs;
		karg = &din;
	} else if (cmd == VPD_GET_COPY_MULTI_DOUT) {
		memcpy(&dout, arg, sizeof(dout));
		count = dout.nr_bs;
		w = (unsigned char *)(uintptr_t)dout.multi_bs;
		karg = &dout;
	} else if (cmd == USR_PROC_TRIGGER_VPE || cmd == USR_PROC_PUSH_LIST_VPE) {
		count = VPE_GROUP;
	}
	if ((size_t)count * t->narrow > sizeof(one)) {
		n = malloc((size_t)count * t->narrow);
		if (!n) {
			errno = ENOMEM;
			return -1;
		}
	}
	for (i = 0; i < count; i++)
		pack(t, w + (size_t)i * t->wide, n + (size_t)i * t->narrow);
	if (karg == &din)
		din.multi_bs = (kulong)(uintptr_t)n;
	else if (karg == &dout)
		dout.multi_bs = (kulong)(uintptr_t)n;
	else
		karg = n;
	ret = hd_sys_ioctl(g_nvt.vpd_fd, t->cmd132, karg, karg == n ? (size_t)count * t->narrow : 0);
	err = errno;
	for (i = 0; i < count; i++)
		unpack(t, n + (size_t)i * t->narrow, w + (size_t)i * t->wide);
	if (n != one)
		free(n);
	errno = err;
	return ret;
}

/*
 * The encoder trigger of the v2.132 builds comes in two layouts (enc132):
 * 744 bytes without force_keyframe (Herospeed's vpd and library, open_vpd
 * with vendor_build=v2.132) and 752 with it (Xiongmai's NBD80N32RA-KL-V3
 * vpd: the v2.133 trigger with v2.132 buffer descriptions). Their numbers
 * differ, and a vpd refuses the one it does not know without doing
 * anything: the first push tries 744, then 752, and keeps the one that
 * was taken.
 */
static const struct v2132 enc752 = {
	USR_PROC_TRIGGER_ADV_ENCODE, IOC_SIZE(USR_PROC_TRIGGER_ADV_ENCODE, 752), sizeof(usr_trigger_enc_t), 752,
	N(BUF(usr_trigger_enc_t, in), BUF(usr_trigger_enc_t, out), BUF(usr_trigger_enc_t, ref)) };
static const struct v2132 *enc132;

static int ioctl_enc_v2132(const struct v2132 *t744, void *arg)
{
	const struct v2132 *known = __atomic_load_n(&enc132, __ATOMIC_ACQUIRE);
	int r, err;

	if (known)
		return ioctl_v2132(known, USR_PROC_TRIGGER_ADV_ENCODE, arg);
	r = ioctl_v2132(t744, USR_PROC_TRIGGER_ADV_ENCODE, arg);
	if (r >= 0) {
		__atomic_store_n(&enc132, t744, __ATOMIC_RELEASE);
		return r;
	}
	err = errno;
	r = ioctl_v2132(&enc752, USR_PROC_TRIGGER_ADV_ENCODE, arg);
	if (r >= 0) {
		__atomic_store_n(&enc132, &enc752, __ATOMIC_RELEASE);
		return r;
	}
	errno = err;
	return -1;
}

int nvt_vpd_ioctl(unsigned long cmd, void *arg, size_t dump_len)
{
	size_t i;

	if (g_nvt.vpd_abi == VPD_ABI_V2132)
		for (i = 0; i < ARRAY_SIZE(tables); i++)
			if (tables[i].cmd == cmd)
				return cmd == USR_PROC_TRIGGER_ADV_ENCODE ? ioctl_enc_v2132(&tables[i], arg) :
					ioctl_v2132(&tables[i], cmd, arg);
	return hd_sys_ioctl(g_nvt.vpd_fd, cmd, arg, dump_len);
}

#endif
