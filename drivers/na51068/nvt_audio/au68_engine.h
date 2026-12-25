/* SPDX-License-Identifier: GPL-2.0 */
/* open_nvt_audio (NA51068): the PCM engine (au68_engine.c) */
#ifndef _AU68_ENGINE_H_
#define _AU68_ENGINE_H_

#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/types.h>
#include <linux/wait.h>
#include "au68_logic.h"

struct au68_rx {			/* one record channel */
	int slot, tdm;			/* configuration slot, TDM channel on its SSP */
	int dmac, dch, req;		/* FTDMAC020 0/1, its channel, request line */
	unsigned int period, ring;
	void *va;
	dma_addr_t pa;
	u32 *lld;
	dma_addr_t lld_pa;
	unsigned int cnt;		/* the descriptor counter last seen */
	u64 period_ns, seen_ns;		/* a period's time; when cnt was read */
	u64 wr, rd;			/* bytes recorded / read, absolute */
	u32 wr_per;			/* the period being recorded, absolute */
	unsigned int overrun;
};

struct au68_tx {			/* one playback device */
	int slot, ratio;
	int och;			/* samples a frame on the wire (2: the HDMI SSP, L = R) */
	int dch, req;			/* FTDMAC030 channel, request line */
	unsigned int period, ring;	/* at the output rate */
	void *va;
	dma_addr_t pa;
	u32 *lld;
	dma_addr_t lld_pa;
	short *rs;			/* one period of staging */
	short prev;			/* the writers' last input sample (up-sampling) */
	unsigned int cnt;
	u64 period_ns, seen_ns;
	struct au68_pb pb;		/* the ring's state: played, written, owner, live sound */
};

struct au68_engine {
	spinlock_t lock;
	wait_queue_head_t wq;
	struct timer_list timer;
	struct device *dev;
	int running;
	void __iomem *ssp[AU68_SSP_MAX], *d20[2], *d30;
	int slot_ssp[AU68_SSP_PORTS];
	struct au68_rx rx[AU68_CHAN_MAX];
	struct au68_tx tx[AU68_SSP_PORTS];
	int nrx, ntx;
	/* per playback device, open_nvt_audio's: dsp_playmode (0 live sound), the live source */
	const int *pb_mode, *lv_src;
};

extern struct au68_engine au68e;

void au68_engine_init(void);
void au68_engine_exit(void);
int au68_engine_start(struct device *dev, const struct au68_conf *c, const struct au68_layout *l);
void au68_engine_halt(void);
void au68_engine_stop(void);
bool au68e_rx_any(const struct au68_xfer *x);
int au68_engine_read(struct au68_xfer *x, int timeout_ms, int nonblock);
void au68_engine_own(int dev, int own);
int au68_engine_owner(int dev);
int au68_engine_write(int dev, const void *src_k, unsigned long src_u, int user, size_t len,
		      int timeout_ms, int nonblock, int vol);

#endif
