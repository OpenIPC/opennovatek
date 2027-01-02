/* SPDX-License-Identifier: GPL-2.0 */
/*
 * OpenIPC frame-timestamp chrdev ABI, the same as openhisilicon's
 * include/openipc_frame_ts.h.
 *
 * The struct openipc_frame_ts_event layout is a stable userspace ABI.
 * Never modify without an ABI bump.
 */
#ifndef _OPENIPC_FRAME_TS_H
#define _OPENIPC_FRAME_TS_H

#include <linux/types.h>
#include <linux/ioctl.h>

/*
 * Event types. The names are openhisilicon's, whose consumers use this ABI;
 * on Novatek both come from the SIE, the sensor interface engine.
 *
 * MIPI_FS:  the SIE's VD interrupt, the start of a frame.
 * ISP_FEND: the SIE's active-end interrupt, the last row received. Later
 *           than MIPI_FS of the same frame by about the sensor's readout.
 */
#define OPENIPC_FT_EVT_MIPI_FS  0u
#define OPENIPC_FT_EVT_ISP_FEND 1u

struct openipc_frame_ts_event {
	__u64 pts_us;       /* same clock as HD_VIDEOENC_BS.timestamp */
	__u64 wall_ns;      /* CLOCK_REALTIME at IRQ entry */
	__u32 vi_chn;       /* SIE id: 0 for the first sensor */
	__u32 seq;          /* per-(chn, event_type) monotonic, wraps */
	__u32 event_type;   /* OPENIPC_FT_EVT_* — see above */
	__u32 reserved;     /* must be zero; reserved for future event sources */
};

#define OPENIPC_FT_IOC_MAGIC            'o'
#define OPENIPC_FT_IOC_SET_CHANNEL_MASK _IOW(OPENIPC_FT_IOC_MAGIC, 1, __u32)
/* Events lost because no reader drained the ring in time. */
#define OPENIPC_FT_IOC_GET_DROPPED      _IOR(OPENIPC_FT_IOC_MAGIC, 2, __u64)
/*
 * Filter which event_types this fd receives. Bit n set ↔ events with
 * event_type == n pass through. Default is all bits set (every type).
 */
#define OPENIPC_FT_IOC_SET_EVENT_MASK   _IOW(OPENIPC_FT_IOC_MAGIC, 3, __u32)
/* Repeats of an event within 1 ms of it, left out on purpose: not a loss. */
#define OPENIPC_FT_IOC_GET_COALESCED    _IOR(OPENIPC_FT_IOC_MAGIC, 4, __u64)

#endif /* _OPENIPC_FRAME_TS_H */
