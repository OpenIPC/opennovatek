# open_dei_motion on NA51068 (no vendor counterpart)

The DEI321 engine (`dei321@fd800000`, through
[`open_dei321_drv`](../dei321_drv/)'s `kdrv_dei321_trigger`) as a motion
detector on progressive pictures, for a recorder's detection gate: vigil
runs its neural network on a camera's picture only when something in it
moved. The same device, ABI and use of the engine as NA51103's
[`open_dei_motion`](../../na51103/dei_motion/); here the job is a
`struct dei321_config_s` (`dei_motion68_logic.h`, host-tested by
`tests/dei_motion68_test.c`). How the engine is used:
[docs/dei321.md](../docs/dei321.md#motion-of-progressive-pictures). ABI:
[`include/kdrv_videoprocess/dei_motion_abi.h`](../../na51103/include/kdrv_videoprocess/dei_motion_abi.h).

    insmod open_dei321_drv.ko
    insmod open_dei_motion.ko

## Sharing the engine

Each picture is a list of one job queued through `kdrv_dei321_trigger`,
like `open_kflow_di`'s lists for a DVR's interlaced capture: the driver
runs the lists one after another in the order they came, so a capture
list waits for the motion jobs queued before it, one at most for each open
`/dev/dei_motion` (a file's calls run one at a time; vigil keeps one file),
about 0.9 ms each at 640x384; neither touches the other's buffers.

## Memory

A stream's reference (stride x height bytes, 240 KiB at 640x384) and the
destination the engine writes (width x height, one for all) are best
given by the caller from its media memory (`ref_pa`, `dst_pa`): on an
NT98321 that had run for a day the kernel had no 256 KiB in one piece
(no CMA; one free order-6 block), and the module's own allocation failed.
The module then keeps only 4 KiB of variance and 512 bytes of map a
stream. With `ref_pa` / `dst_pa` 0 it allocates them itself, as on
NA51103.

## Measured (an NT98321 DVR, vigil looking at two cameras)

- 0.89-0.91 ms a 640x384 picture from the job's queueing to its
  callback, on average (`eng_us`; 2.5-6 ms the worst in a minute); the
  driver's `/proc/kdrv_dei321/util` 1 % at eight pictures a second.
- The maps are NA51103's: 12 rows of 3 blocks at 640x384. A still scene:
  no block in 234-239 of 240 pictures a minute. A busier one: 4 or more
  blocks in 9-24 pictures a minute, one to three in 74-89; of those, one
  block, always the same, moved in about a quarter of the pictures (as a
  clock in the picture or a blinking light would; vigil learns such a
  block as habitual and does not count it).
