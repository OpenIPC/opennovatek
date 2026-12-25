# open_gm2d (vendor `hdal/kdrv_gfx2d/gm2d.ko`, 1.03.22)

NA51068's 2D graphics: the GM2D engine (`gm2d@faa00000`, `"nvt,gm2d"`,
SPI 22, clock `faa00000.gm2d`) and the SSCA scaler (`ssca@fd500000`,
`"nvt,ssca"`, SPI 28, clock `fd500000.ssca`), as `/dev/gm2d` serves them
to the SDK's `libgm2d` (statically linked in Sofia). Registers, the
command list and the ioctls: [docs/gm2d.md](../docs/gm2d.md).

Loaded by AHB80N04R-MH, AHB80N16T-LM-V2 and NBD80N32RA-KL (not
AHB88N04R-LM), after `open_mtprealloc7601Usta` and before `open_gs`:

    insmod open_gm2d.ko
    echo 0 > /proc/ssca/gating_en

No dependencies (the vendor's needs kwrap for its semaphores).

## Files

| File | |
|---|---|
| `gm2d_main.c` | both platform drivers, `/dev/gm2d` (mmap, ioctls, locks), interrupt, reset, clocks, `/proc/gm2d`, `/proc/ssca`, exports |
| `gm2d_logic.h` | host-buildable: hardware information, mmap checks, START_BLOCK's buffer switch, /proc parsing (`tests/gm2d_test.c`) |
| [`include/kdrv_gfx2d/gm2d68.h`](../include/kdrv_gfx2d/gm2d68.h) | the ABI: ioctl numbers, `struct gm2d_shared`, `struct gm2d_hw_info`, GM2D / SSCA registers, list encoding (from the SDK's GPL headers) |

## How it works

User space maps 0x6000 bytes: a 0x5000 coherent buffer (two 2048-word
command buffers and the counters) and the GM2D's first register page. It
writes (register, value) pairs -- the GM2D's registers and, at 0x1000 +
n, the SSCA's, which the GM2D's command processor writes for it -- and
calls `GM2D_START_BLOCK`: the module switches the user to the other
buffer, writes INTERRUPT = 2, the list's address and its word count (which
starts it) and sleeps until the interrupt (3 s; a timeout dumps the list
and resets both engines, as the vendor). The kernel does no pixel work
and does not look into the lists, like the vendor module.

## Device, /proc, parameters, exports

- `/dev/gm2d`: the vendor's 15 ioctl numbers (`_IOW('T', n, 4)`), return
  values and mmap rules (docs/gm2d.md).
- `/proc/gm2d/share_buf` (counters), `/proc/gm2d/dm_buf_flag` (debug
  level, 0..7; bit 0 dumps each list), `/proc/ssca/gating_en`.
- `nvt_gm2d_debug_level`, `nvt_ssca_debug_level` (uint).
- `kdrv_gfx2d_get_hw_info(struct gm2d_hw_info *)`,
  `kdrv_ssca_get_hw_info(struct gm2d_hw_info *)`: no board module imports
  them.
- `gm2d_submit(list, words, done, ctx)` (not the vendor's): a list from
  the kernel, run from a buffer of the module's own, for open_gs's
  keep-frame copies. It never waits: -EBUSY while a user list (or another
  kernel list) has the engine; `done(ctx, ok)` follows from the
  interrupt, or after 500 ms with the engine reset (ok 0); a reset that
  fails turns kernel lists off (-EIO) until the module is loaded again. A user's
  `GM2D_START_BLOCK` / `GM2D_RESET` waits for a kernel list to end.
  `/proc/gm2d/share_buf` counts them ("kernel lists"). The list builder
  for byte copies is `gm2d68_copy_list()` in `gm2d68.h`.

## Shared with NA51103

Nothing: NA51103's SSCA is the same IP, but its `open_kdrv_ssca` is a
kernel engine driver (job queue, stripes, link lists in the kernel),
while on NA51068 user space programs the SSCA through the GM2D's list and
the kernel only clocks and resets it. The register layout is documented
once in NA51103's docs/gfx2d.md and referred to from docs/gm2d.md.

## Deliberate differences

- The mapping (the list buffers and the engine's registers) and
  `GM2D_START_BLOCK` need `CAP_SYS_RAWIO`, as `/dev/mem` does (-EPERM
  otherwise): the lists carry physical addresses of the caller's choosing,
  which the vendor module did not look at either. libgm2d's users run as
  root. NA51103's kflow_gfx jobs need the same.
- The platform drivers cannot be unbound through sysfs (open files and
  mappings use the buffer and the registers); rmmod waits for the files.
- Chips 1..3 (PCIe companions) are refused by every chip-taking ioctl;
  the vendor refused them in mmap but dereferenced their empty entries in
  `CHECK_IDLE` / `START_BLOCK`.
- `GM2D_GET_HW_INFO` / `SSCA_GET_HW_INFO` return the other engine's
  fields zeroed (the vendor copied uninitialised stack bytes there).
- A buffer with more than 2048 words is refused (the vendor let the
  engine read past it).
- The /proc writes copy at most 15 bytes (the vendor copied the whole
  write into a 16-byte stack buffer).
- The library locks are released when the file that holds them is closed
  (a process that died holding one blocked every later user), and taking
  one can be interrupted.
- Removal does not oops: the SSCA's registers are read before they are
  unmapped (the vendor's `ssca_remove()` called `ssca_clk_disable()`
  after `iounmap()`); load / unload / load works.
- The list wait is 3 s (the vendor's 3000 jiffies are 30 s at HZ=100).
- `GM2D_PRINT_PHY` prints the value given (the vendor looked a user value
  up as a kernel address).
- `/proc/gm2d/share_buf` shows the buffers' physical addresses.

## Tests

- `tests/gm2d_test.c` (host): layouts, the hardware information bytes,
  mmap checks, START_BLOCK's buffer switch and refusals, the /proc
  parsers.
- `tests/gm2d_copy_test.c` (host): `gm2d68_copy_list()`'s lists, run by
  an interpreter of their copy blits, copy a 1080p NV12 frame's window
  blocks and whole frames byte for byte; what the engine cannot do is
  refused.
- `tests/gm2d_kselftest` (module, `qemu-smoke.sh` after loading
  open_gm2d): the same copies through `gm2d_submit`, the refusals, 50
  lists back to back; then `tools/gm2d all` (user lists) again.
- `tools/gm2d.c`: `gm2d abi` (mapping rules, ID register, HW info,
  locks, clock ioctls, refusals, an empty list, reset), `gm2d pixels`
  (fills, line, pixel in ARGB1555 / ARGB8888 / UYVY, clipping, copies
  with conversion, the five rotations, a 2x scale, SSCA Y8 and NV12 2:1,
  UYVY to NV12), 90 checks; it passes the same on the vendor module; then
  the refusals without `CAP_SYS_RAWIO` (3 checks, the open module only).
  Needs qemu-bench's `nvt-gm2d` and `nvt-engine work=ssca` models
  (`nt98321` / `nt98323`) or the board.
- The SDK's `libgm2d` itself (not in this tree) was run against the open
  module in qemu-bench: fills, rotation, copy and SSCA scaling (Y8, 1080p
  NV12 in two stripes) give the expected pixels.

## Not verified

- On silicon: everything; the pixel checks ran against qemu-bench's
  models, which follow the lists libgm2d writes (docs/gm2d.md) and
  assume BT.601 for UYVY, nearest-neighbour scaling, and 4:2:0 UV planes
  right after their Y planes.
- The clock gating's effect: the OpenIPC kernel has both clocks
  (`faa00000.gm2d`, `fd500000.ssca`), qemu-bench gates nothing.
