# open_kdrv_age (vendor `kdrv_gfx2d/age/kdrv_age.ko`)

Driver for the AGE 2D graphics engine (`age@f03a0000`, `"nvt,age"`, SPI
16): two sources (source 1 a picture, copied or flipped/rotated; source
2 a picture or a pattern), blending, one destination. Its only user is
`open_kflow_gfx` (`hd_gfx_copy`, `hd_gfx_draw_rect`, `hd_gfx_draw_line`,
`hd_gfx_rotate`). The stock App links these but its own code only calls
`hd_gfx_scale` (the SSCA). Registers, list format and job flow:
[docs/gfx2d.md](../docs/gfx2d.md#age). Job structures:
[`include/kdrv_gfx2d/kdrv_age.h`](../include/kdrv_gfx2d/kdrv_age.h).

Load after `open_kdrv_ssca.ko` (`Load_NT98331`: `insmod kdrv_age.ko`).

## Exported symbols

| Symbol | |
|---|---|
| `age_drv_eng_get_chip_num()` | 1 |
| `age_drv_eng_get_eng_num()` | 1 |
| `age_drv_ctl_put_job(head)` | queue a job; 7 or 6 (see open_kdrv_ssca) |

The head is the same `struct gfx2d_job_head`; configurations are
`struct age_job_cfg` (0xfc bytes: source 1 0x30, source 2 0x6c,
destination 0x28, blending 0x2c, status, list). Queueing, callback,
refusal and the 1 s timeout work as in [open_kdrv_ssca](../kdrv_ssca/).
Each configuration is one link list: register writes, a write of 1 to
`CTRL` (start), a wait for the engine to go idle, the end.

## Device node, /proc, parameters

As open_kdrv_ssca's: `/dev/kdrv_age` (ioctl does nothing),
`/proc/kdrv_age/{cmd,utilization,gating_en}`, `max_job_queue_num` (20),
`mod_init` (1).

## What is programmed

Everything the vendor's modules write for the twelve formats kflow_gfx
passes on (docs/gfx2d.md, AGE): unpack and pack words per format, the
input and output colour matrices (YUV <-> RGB by the destination's
type, permutations by channel order), sources, destination, sizes,
flow and rotation, the solid-colour pattern, the Porter-Duff table and
the blending options, the 1-bit-alpha values. The tables were recorded
from the vendor modules themselves (`tools/gfx_probe` on the stock
kernel in qemu-bench with the engine trace on) and are kept as data:
for all 658 jobs of that probe the vendor ran, `age_program()` writes
the same registers with the same values, and the open stack's lists are
the vendor's command for command; the 111 jobs it refused (R_G_B as
source 1, UYVY output, dithering, gradients) are refused here too.
`tests/kdrv_age_test.c` checks 19 of the recorded register images.

Not covered: values of the blending option bytes other than 0 and 1
(only those were recorded), colour keys (they changed nothing in the
recorded lists), source 2's colour conversion between classes other
than a YUV picture under an RGB source 1 (that one, a blended
`hd_gfx_copy` of ARGB onto a YUV frame, converts YUV -> RGB as the
vendor's: its list recorded with the nvt-engine trace; the other
cross-class jobs were not recorded and write the permutation).

## Differences from the vendor module

- Single-job (register) mode is not used; one list per configuration.
- As the vendor's interrupt handler, this driver takes 0x404 bit 0 as
  "list still busy" (nothing done) and, with it clear, completes the
  list's jobs, bit 1 ("op code error") only counted (`dump_info`).
- kflow_gfx's vendor debug print reads the destination and blending
  blocks swapped (`dump_age_param`); the layout here is the one
  `kdrv_age` itself uses (destination at 0x9C, blending at 0xC4).
- The PCIe endpoint instances (`nvt,age_ep0..2`) are not supported.
