// SPDX-License-Identifier: GPL-2.0
/*
 * vdodec68: /dev/vdodec_ioctl as the NA51068 App uses it.
 *
 *   vdodec68 spec    KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO (0xc0906466, 0x90
 *                    bytes, hd_videodec's init): print it, check the
 *                    vendor's values
 *   vdodec68 cabac   VDODEC_IOCTL_SET / RELEASE_H265D_CABAC_BUF (hd_common's
 *                    pool init) with a buffer at 0x0a000000 (the media area)
 *
 * Exit status 0 when the device answers as the vendor module does.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videodec/kflow_videodec.h>

static int spec(int fd)
{
	static const unsigned int want[0x90 / 4] = {
		64, 64, 4096, 4096, 16, 16, 16, 16, 16, 16, 16, 0x10, 0x10,
		64, 64, 4096, 4096, 64, 64, 16, 16, 32, 16, 16, 0x13, 0x10,
		4,
		64, 64, 4096, 4096, 16, 16, 4, 4, 0x14,
	};
	KFLOW_VIDEODEC_HW_SPEC_INFO s;
	const unsigned int *w = (const unsigned int *)&s;
	unsigned int i, bad = 0;

	memset(&s, 0xee, sizeof(s));
	if (ioctl(fd, KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO, &s) < 0) {
		perror("GET_HW_SPEC_INFO");
		return 1;
	}
	for (i = 0; i < 2; i++) {
		const VDODEC_H26X_SPEC *h = i ? &s.h265 : &s.h264;

		printf("%s: min %ux%u max %ux%u align %ux%u / %ux%u addr %u/%u/%u fmt %#x/%#x\n",
		       i ? "H.265" : "H.264", h->min_dim.w, h->min_dim.h, h->max_dim.w, h->max_dim.h,
		       h->first_align.w, h->first_align.h, h->extra_align.w, h->extra_align.h,
		       h->first_out_buf_addr_align, h->extra_out_buf_addr_align,
		       h->mbinfo_buf_addr_align, h->out_buf_fmt[0], h->out_buf_fmt[1]);
	}
	printf("bitstream align %u\n", s.h26x.in_bs_buf_addr_align);
	printf("JPEG: min %ux%u max %ux%u align %ux%u bs %u out %u fmt %#x\n", s.jpeg.min_dim.w,
	       s.jpeg.min_dim.h, s.jpeg.max_dim.w, s.jpeg.max_dim.h, s.jpeg.align.w, s.jpeg.align.h,
	       s.jpeg.in_bs_buf_addr_align, s.jpeg.out_buf_addr_align, s.jpeg.out_buf_fmt);
	for (i = 0; i < 0x90 / 4; i++)
		if (w[i] != want[i]) {
			printf("word %u (0x%x): %#x, the vendor's %#x\n", i, 4 * i, w[i], want[i]);
			bad++;
		}
	return bad ? 1 : 0;
}

static int cabac(int fd)
{
	VDODEC_BUFFER_INFO b = { 0, 0x0a000000, 0x100000, 0 };

	if (ioctl(fd, VDODEC_IOCTL_SET_H265D_CABAC_BUF, &b) < 0) {
		perror("SET_H265D_CABAC_BUF");
		return 1;
	}
	if (ioctl(fd, VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF, &b) < 0) {
		perror("RELEASE_H265D_CABAC_BUF");
		return 1;
	}
	printf("H.265 work buffer %#x+%#x set and released\n", b.addr_pa, b.size);
	return 0;
}

int main(int argc, char **argv)
{
	int fd, r;

	if (argc < 2 || (strcmp(argv[1], "spec") && strcmp(argv[1], "cabac"))) {
		fprintf(stderr, "usage: %s spec|cabac\n", argv[0]);
		return 2;
	}
	fd = open("/dev/vdodec_ioctl", O_RDWR);
	if (fd < 0) {
		perror("/dev/vdodec_ioctl");
		return 1;
	}
	r = strcmp(argv[1], "spec") ? cabac(fd) : spec(fd);
	close(fd);
	return r;
}
