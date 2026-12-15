/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/dei_motion (open_dei_motion.ko): the DEI engine's temporal noise
 * reduction used as a motion detector on progressive pictures, for an
 * NVR's detection gate. The caller hands a luma plane's physical address;
 * the engine compares it with the slot's reference (the previous picture
 * of that stream, as the engine denoised it) and the call returns which
 * blocks moved. docs/dei.md, "Motion of progressive pictures".
 *
 * Each open file has its own slots (a stream each, the caller's numbering);
 * a slot's buffers are made on its first picture and freed by
 * DEI_MOTION_IOC_FORGET or when the file is closed. The two large ones,
 * the reference and the destination the engine writes, may be the
 * caller's instead (ref_pa, dst_pa: from its media memory, where the
 * kernel has no contiguous room for them). Plain C types: the header also
 * builds in user space.
 */
#ifndef _KDRV_VIDEOPROCESS_DEI_MOTION_ABI_H_
#define _KDRV_VIDEOPROCESS_DEI_MOTION_ABI_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
#endif

#define DEI_MOTION_SLOTS	64	/* streams an open file may have */
#define DEI_MOTION_ROWS		34	/* map rows at most (1088 lines) */

/* dei_motion_req.flags */
#define DEI_MOTION_RESET	(1u << 0)	/* the reference is not this stream's picture before: start again */

struct dei_motion_req {
	/* in */
	uint32_t slot;		/* 0..DEI_MOTION_SLOTS-1 */
	uint32_t flags;
	uint64_t luma_pa;	/* the luma plane, below 4 GiB, 8-byte aligned */
	uint64_t ref_pa;	/* 0, or the slot's reference: stride x h bytes, the caller's, read and
				 * written by the engine only (the same one each picture of the slot) */
	uint64_t dst_pa;	/* 0, or w x h bytes the engine writes and nobody reads (may be shared) */
	uint16_t w, h;		/* pixels: w a multiple of 32 (64..1920), h of 32 (64..1088) */
	uint16_t stride;	/* bytes a line, a multiple of 8, >= w, at most 16376 */
	uint8_t mult;		/* the blocks' motion threshold factor; 0: 1 */
	uint8_t y_var;		/* the luma variance a block may have unmoved; 0: 8 */
	/* out */
	uint32_t status;	/* 0 done, else the engine's (enum dei_drv_sts); also on EIO, ETIMEDOUT */
	uint32_t eng_us;	/* the job, put to done */
	uint16_t rows, cols;	/* the map's shape: 32-line rows; columns 200, then 256 pixels wide */
	uint16_t blocks;	/* blocks that moved */
	uint16_t first;		/* 1: no reference yet (a reset, a new slot): nothing compared */
	uint32_t map[DEI_MOTION_ROWS];	/* bit c of map[r]: block (r, c) moved */
};

#define DEI_MOTION_IOC_MAGIC	'D'
/* run one picture: 0, or -1 with errno (EINVAL, ENOMEM, ETIMEDOUT, EIO; EPERM without
 * CAP_SYS_RAWIO: the engine reads and writes the addresses given) */
#define DEI_MOTION_IOC_RUN	_IOWR(DEI_MOTION_IOC_MAGIC, 1, struct dei_motion_req)
/* free slot `arg`'s buffers (the stream went away) */
#define DEI_MOTION_IOC_FORGET	_IOW(DEI_MOTION_IOC_MAGIC, 2, uint32_t)

#endif /* _KDRV_VIDEOPROCESS_DEI_MOTION_ABI_H_ */
