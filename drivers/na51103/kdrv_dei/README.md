# open_kdrv_dei (vendor `kdrv_videoprocess/dei/kdrv_dei.ko` 1.00.01)

Driver for the DEI engine (`dei@f0610000`, `"nvt,dei"`, GIC SPI 6):
deinterlacing of capture fields with temporal noise reduction. Its only
user is [`open_kflow_dei`](../kflow_dei/). Registers, list format and job
flow: [docs/dei.md](../docs/dei.md). API:
[`include/kdrv_videoprocess/kdrv_dei.h`](../include/kdrv_videoprocess/kdrv_dei.h).
On the AHB80N04R-MH-V3 (DVR) for kflow_dei; on the NVR for
[`open_dei_motion`](../dei_motion/) only.

    insmod open_kdrv_dei.ko sw_bal_mode=1

## Exported symbols

All three of the vendor module (kflow_dei is their only importer, so the
job structures are this driver's own, laid out after the vendor's job
configuration groups):

| Symbol | |
|---|---|
| `int dei_drv_eng_get_chip_num(void)` | 1 |
| `int dei_drv_eng_get_eng_num(void)` | probed engines (1 on these boards: no `nvt,dei2` node) |
| `int dei_drv_ctl_put_job(struct dei_drv_job_head *)` | queue a head of 1..8 job configurations; `DEI_DRV_STS_OK` (7) or `DEI_DRV_STS_ERROR` (6, after every job's status was set to 6 and the callback ran) |

Each job configuration becomes one link-list block; the blocks of the
queued heads that fit (8 per list) are chained and fired; on "list done"
(STATUS bit 2) every job gets `DEI_DRV_STS_DONE` (4) and each head's
`callback(head)` runs from the IRQ thread, with `head->status` DONE or
ERROR. Source and reference heights are the frame's (both fields), as the
vendor's kflow passes them; the engine reads half of them from each field
(docs/dei.md). A job whose parameters fail the vendor's checks (formats,
alignments, window inside the buffer, addresses) is not programmed and
gets ERROR; the rest of its list runs. `sw_bal_mode=1` sends a head to the
probed engine with the least queued load (sum of w*h >> 10), as the
vendor; with one engine it changes nothing.

## Device node

`/dev/kdrv_dei` (misc): the vendor registers it with an ioctl that does
nothing and returns 0; so does this one.

## /proc/kdrv_dei

| File | |
|---|---|
| `info` | per engine: irq, busy, queued heads, load, put/fire/done/error/timeout/irq counters, last status |
| `cmd` | `r <eng> <offset>` (value to the kernel log), `w <eng> <offset> <value>` |
| `help`, `version` | |

The vendor's `/proc/kdrv_dei/{cmd,gating_en,utilization}` and
`dei_drv/{ver,mm_info,dump_info,job,ll_list,swb}` debug files are not
provided; no script reads them.

## Module parameters

| Name | Default | |
|---|---|---|
| `sw_bal_mode` | 0 | 1: balance heads over the engines |
| `max_job_queue_num` | 20 | heads waiting per engine; more are refused |
| `mod_init` | 1 | 0: refuse every job (the vendor then never initialises: no ioctl does it) |
| `dei_debug` | 0 | 1: log every fired list (open driver only) |

## Differences from the vendor driver

- One link list in flight per engine, up to 8 job blocks (the vendor: 6
  blocks, lists appended while one runs). The list lives in coherent DMA
  memory from `dma_alloc_coherent()`.
- A list the engine has not finished after 1 s fails its jobs (ERROR) and
  the next list is fired; the vendor waits forever. A late "done"
  interrupt of the failed list would be taken for the next one (the
  status register carries no list id).
- The boundary register (`0x190`) is programmed from the job; the vendor
  has the setter but never calls it (its value from kflow is 0 by default,
  the reset value).
- Heights must be multiples of 16 (the vendor's table): a 1080-line
  frame is refused, not padded; the DVR's interlaced norms (576I/480I, 720 or
  960 wide) all fit. See docs/dei.md.
- Single mode (CTRL bit 30), used by the vendor only before its
  initialisation, is not used.
- No PCIe endpoint engines (`nvt,dei_ep*`) and no `nvt,dei2` users on
  these boards; `nvt,dei2` is matched as engine 1.
- Without a clock in the tree the engine is assumed clocked.

Tested: host (`tests/kdrv_dei_test.c`: checks, register values, list
encoding decoded as qemu-bench does) and in qemu-bench's `nt98331`
(`tests/dei_selftest`: single, chained, refused, burst heads; 15 lists
fired and completed by the `nvt-dei` model, no warnings, unload and
reload clean). On the NT98332 (the same engine, the NVR's tree has the
node): jobs through open_kflow_dei deinterlace a whole 720x576 frame.
