/* SPDX-License-Identifier: GPL-2.0 */
/*
 * kdrv_audioio (vendor kdrv_audioio/nvt_audio.ko; open_nvt_audio.ko here):
 * the five NA51103 audio interfaces (DAI: I2S/TDM with their own DMA) as
 * engines that open_kflow_audio drives. Only open_kflow_audio calls this
 * interface, so it is this driver's own; the engine ids, parameter ids and
 * return codes keep the vendor's numbers (they show in both modules' /proc
 * output and logs).
 *
 * Plain C: the header also builds on the host.
 */
#ifndef _AUDIOIO_KDRV_AUDIOIO_H_
#define _AUDIOIO_KDRV_AUDIOIO_H_

#define KDRV_AUDIO_MAX_DAI	5	/* 0..3 the I2S ports, 4 the HDMI audio port */

/*
 * engine ids, kdrv_audioio_open(chip, engine). RX, TXLB and TX are the
 * vendor's; TX2 (the second playback channel, which the vendor never
 * uses) is this driver's own id.
 */
#define KDRV_AUDIO_ENG_RX(dai)		(0x6000 + (dai))	/* record */
#define KDRV_AUDIO_ENG_TXLB(dai)	(0x6010 + (dai))	/* record of the TX loopback, DAI 0..3 */
#define KDRV_AUDIO_ENG_TX(dai)		(0x7000 + (dai))	/* playback (TX1) */
#define KDRV_AUDIO_ENG_TX2(dai)		(0x7010 + (dai))	/* playback on TX2, through the TX mixer */
#define KDRV_AUDIO_TXLB_DAIS	4	/* no loopback on the HDMI port */

/* a handle: dai << 2 | path */
#define KDRV_AUDIO_PATH_RX	0
#define KDRV_AUDIO_PATH_TX	1
#define KDRV_AUDIO_PATH_TXLB	2
#define KDRV_AUDIO_PATH_TX2	3
#define KDRV_AUDIO_PATHS	4
#define KDRV_AUDIO_HANDLE(dai, path)	(((dai) << 2) | (path))
#define KDRV_AUDIO_HANDLE_DAI(h)	((h) >> 2)
#define KDRV_AUDIO_HANDLE_PATH(h)	((h) & 3)

/* return codes of set/get/trigger (0 is success) */
#define KDRV_AUDIO_E_NOT_OPEN	0x1000	/* bad handle, engine not open, bad id or value */
#define KDRV_AUDIO_E_FULL	0x2000	/* trigger: queue full, try again later */

/*
 * Parameter ids. GLOBAL apply to the whole DAI (shared by its record and
 * playback paths), CAP to record, OUT to playback.
 */
#define KDRV_AUDIO_GLOBAL_SAMPLE_RATE	0x01000001	/* 8000/16000/24000/32000/48000 (HDMI: 48000) */
#define KDRV_AUDIO_GLOBAL_IS_BUSY	0x01000002	/* get: a path is running */
#define KDRV_AUDIO_GLOBAL_BIT_WIDTH	0x01000003	/* 16 or 32: the I2S slot (and sample) width */
#define KDRV_AUDIO_GLOBAL_BITCLK_RATIO	0x01000004	/* bit clock / sample rate: 32/64/128/256/320 */
#define KDRV_AUDIO_GLOBAL_OPMODE	0x01000005	/* 1 master, 0 slave */
#define KDRV_AUDIO_GLOBAL_DATA_ORDER	0x01000006	/* TDM slot order type 0..2 */
#define KDRV_AUDIO_GLOBAL_READY		0x01000009	/* get: 1 when the engine can run */

#define KDRV_AUDIO_CAP_CHANNEL_NUMBER	0x02000003	/* TDM channels: 1, 2, 4, 6, 8, 10, 16, 20 (TXLB: 1) */
#define KDRV_AUDIO_CAP_STEREO		0x02000004	/* 1 stereo (two samples per channel slot pair), 0 mono */
#define KDRV_AUDIO_CAP_OVERRUN		0x02000012	/* get: blocks the hardware had nowhere to put */
#define KDRV_AUDIO_CAP_QUEUE_DEPTH	0x02000013	/* get: buffers the engine takes at once */
#define KDRV_AUDIO_CAP_QUEUED		0x02000014	/* get: buffers queued or in the hardware */
#define KDRV_AUDIO_CAP_STOP		0x02000016	/* set: stop, queued buffers complete as aborted */
#define KDRV_AUDIO_CAP_STOP_CLOSE	0x02000017	/* set: the same, before a close */

#define KDRV_AUDIO_OUT_CHANNEL_NUMBER	0x04000003
#define KDRV_AUDIO_OUT_STEREO		0x04000004
#define KDRV_AUDIO_OUT_UNDERRUN		0x0400000d	/* get */
#define KDRV_AUDIO_OUT_QUEUED		0x0400000f	/* get */
#define KDRV_AUDIO_OUT_QUEUE_DEPTH	0x04000010	/* get */
#define KDRV_AUDIO_OUT_STOP		0x04000011	/* set */
#define KDRV_AUDIO_OUT_STOP_CLOSE	0x04000012	/* set */

/*
 * A path's ids: CAP for RX and TXLB, OUT for TX and TX2. A TXLB handle
 * reports 1 channel and the DAI's audio_is_stereo; its buffers are plain
 * (no plane per TDM slot) and it starts recording once two are queued.
 */

/*
 * One buffer (physical; the caller keeps the CPU cache coherent). The
 * DAI DMA takes 32-bit addresses (DRAM is below 4 GiB in both execution
 * states). addr_va is pointer-sized: callers keep a kernel pointer there.
 * Shared by open_nvt_audio and open_kflow_audio only (not a vendor ABI).
 */
struct kdrv_audio_buf {
	unsigned int ddr_id;
	unsigned int addr_pa;
	unsigned long addr_va;	/* for the caller's bookkeeping only */
	unsigned int size;	/* bytes, multiple of 4 (of 4 * channels for TDM record) */
};

/*
 * Completion: status 0 when the buffer was filled / played, -1 when it was
 * dropped by a stop; timestamp in jiffies (ms resolution is enough). Called
 * from the driver's interrupt thread, never from hard IRQ context.
 */
struct kdrv_audio_done {
	int status;
	unsigned int timestamp;
	struct kdrv_audio_buf buf;
};
typedef void (*kdrv_audio_cb)(const struct kdrv_audio_done *done, void *user);

struct kdrv_audio_trigger {
	struct kdrv_audio_buf buf;
	void *user;
	kdrv_audio_cb cb;
};

#ifdef __KERNEL__
/* the handle (>= 0), or -1: unknown engine, chip other than 0, DAI not there or disabled */
int kdrv_audioio_open(unsigned int chip, unsigned int engine);
int kdrv_audioio_close(unsigned int handle);
int kdrv_audioio_set(unsigned int handle, unsigned int id, void *param);
int kdrv_audioio_get(unsigned int handle, unsigned int id, void *param);
/* queue one buffer; the path starts with the first */
int kdrv_audioio_trigger(unsigned int handle, struct kdrv_audio_trigger *t);
#endif

#endif /* _AUDIOIO_KDRV_AUDIOIO_H_ */
