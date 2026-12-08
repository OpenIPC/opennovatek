# open_kflow_gfx (vendor `kflow_gfx/kflow_gfx.ko`)

`/dev/kflow_gfx`: the HDAL's `hd_gfx_*` functions reach the SSCA scaler
(`open_kdrv_ssca`) and the AGE engine (`open_kdrv_age`) through it. Each
ioctl carries `job_num` (1..256) jobs; they are checked, turned into one
job for the engine (a head and `job_num` configurations from ms
caches), queued with `ssca_drv_ctl_put_job()` / `age_drv_ctl_put_job()`,
and the ioctl waits up to 3 s for the job's callback. One ioctl at a
time (a mutex, as the vendor module). ioctl numbers and structures:
[`include/kflow_gfx/gfx_ioctl.h`](../include/kflow_gfx/gfx_ioctl.h),
[docs/gfx2d.md](../docs/gfx2d.md#devkflow_gfx). In AArch64 they are the
vendor's AArch64 build's (v1.13): the argument's array pointers and the
pictures' physical addresses are pointer-wide, so the commands are
`0xC0184701` and `0xC028470{2..5}` and the elements 0x28 (SSCA picture),
0x48 (source 1), 0x80 (source 2), 0x2c (blending), 0x38 (destination)
bytes; an address past 4 GiB is refused (-2), the engines' are 32 bits.
32-bit callers of the AArch64 kernel (CONFIG_COMPAT) use the AArch32 numbers;
their arrays are copied in their layout (`struct gfx_*32`) and converted entry
by entry before the same job code runs; GET_SYSCAPS is passed on.

Load after `open_ms.ko`, `open_log.ko`, `open_kdrv_ssca.ko` and
`open_kdrv_age.ko` (`Load_NT98331`: `insmod kflow_gfx.ko`). No
parameters, no exports.

## ioctls

| Number | Name (HDAL) | Argument | Arrays |
|---|---|---|---|
| `0xC00C4701` | `IOCTL_GFX_SCA` | `{job_num, in, out}` | `struct ssca_img` (28 B) x2 |
| `0xC0144702` | `IOCTL_GFX_AGE_COPY` | `{job_num, src1, src2, blend, dst}` | src1 (52 B), src2 (108 B), blend (44 B), dst (40 B) |
| `0xC0144703` | `IOCTL_GFX_AGE_DRAW_RECT` | same | src2, dst |
| `0xC0144704` | `IOCTL_GFX_AGE_DRAW_LINE` | same | src2, dst |
| `0xC0144705` | `IOCTL_GFX_AGE_ROTATE` | same | src1, dst |
| `0xC01C4706` | `IOCTL_GFX_GET_SYSCAPS` | 7 words out | `{16, 4, 4, 4096, 4096, 2, 2}` |

Return values are the vendor's: 0; -4 for a bad `job_num`, an
allocation, a refused or failed job or a callback timeout; -2 for an
array that cannot be read or holds a format / type the engine does not
take; -5 out of memory; -14 for an unknown command or a failed copy of
the argument.

SSCA pictures are passed on as they are (formats 0..8, types 0..2
checked). The AGE ones are converted as the vendor does: formats mapped
from the HDAL's codes to the engine's (12 of them, see
`gfx_age_fmt()`), source 1's third plane dropped, the blending block
rearranged.

## /proc/videograph/kflow_gfx

| File | |
|---|---|
| `dbglevel` | 0 none, 1 flow, 2 detail (printm "GF"), 3 also to the console |
| `ver` | version |

ms caches (in `/proc/videograph/ms/cache`): `SSCA_flow_job_head`,
`SSCA_flow_job_cfg`, `AGE_flow_job_head`, `AGE_flow_job_cfg`.

## Differences from the vendor module

- The SSCA and AGE job ioctls take physical addresses of the caller's
  choosing (as the vendor's) and need `CAP_SYS_RAWIO`, as `/dev/mem` does
  (-EPERM otherwise); libhdal's users run as root.

- After a callback timeout the vendor freed the job while the driver
  could still hold it; here the job is marked abandoned and freed by its
  callback (the drivers always call back, at the latest after their own
  1 s per configuration). Unloading waits for such jobs.
- The vendor waited until a job's status became "done", so a failed job
  (callback status -1) only returned after the 3 s timeout; here it
  returns as soon as the callback comes.
- A pattern (`pat_en`) source 2 needs no format here; the vendor
  required a valid one.
- Debug output is shorter than the vendor's `dump_ssca_param` /
  `dump_age_param` (the latter printed the destination and blending
  blocks swapped).
