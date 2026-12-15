# open_dei_motion (no vendor counterpart)

The DEI engine (`dei@f0610000`, through [`open_kdrv_dei`](../kdrv_dei/)'s
`dei_drv_ctl_put_job`) as a motion detector on progressive pictures, for an
NVR's detection gate: the recorder (vigil) runs its neural network on a
camera's picture only when something in it moved. The deinterlacer is idle
on an NVR. How the engine is used:
[docs/dei.md](../docs/dei.md#motion-of-progressive-pictures). ABI:
[`include/kdrv_videoprocess/dei_motion_abi.h`](../include/kdrv_videoprocess/dei_motion_abi.h).

    insmod open_kdrv_dei.ko
    insmod open_dei_motion.ko

## /dev/dei_motion

Root only. Each open file has 64 slots, one stream each (the caller's
numbering); a slot's buffers are made on its first picture and freed by
`DEI_MOTION_IOC_FORGET` or when the file is closed (a crashed recorder
leaves nothing behind).

| ioctl | |
|---|---|
| `DEI_MOTION_IOC_RUN` (`struct dei_motion_req`) | one picture: the luma plane's physical address (below 4 GiB), width (a multiple of 32, 64..1920), height (a multiple of 32, 64..1088), stride; optionally the stream's reference (`ref_pa`, stride x height bytes) and a destination (`dst_pa`, width x height, may be shared) from the caller's own memory, else the module's; the threshold factor `mult` and `y_var` (0: 1 and 8). Returns the map (`rows` x `cols`, bit c of `map[r]`: block (r, c) moved), `blocks` moved, `first` (no reference yet: nothing compared), `eng_us`. Waits for the engine (about 0.7 ms at 640x384). |
| `DEI_MOTION_IOC_FORGET` (`u32` slot) | the stream went away: its buffers freed |

What a slot costs: its reference (stride x height bytes: 240 KiB at
640x384), 4 KiB of variance and 512 bytes of map, coherent DMA memory;
and one destination the engine writes and nobody reads, per file, width x
height bytes. A caller that gives its own reference and destination
(vigil: from the HDAL user pool) leaves the module the variance and the
map alone; where the kernel has no 256 KiB in one piece (NA51068's
[dei_motion](../../na51068/dei_motion/)) that is what works. The engine
reads the caller's luma and writes only the slot's reference, variance
and map and the destination, wherever each of them is.

## Measured (NBD80N36RA-KL-V3, NT98332)

- 0.65-0.75 ms of engine time a 640x384 picture (0.8 ms the whole call),
  the same with the reference read in place, a pair in turn or the
  previous raw picture: the maps of 40-picture sequences of seven cameras
  were the same.
- Still scenes, sensor noise and exposure drift: no block. A camera's
  cables moving in the wind: 5 to 18 of 36. A person-sized object of
  modest contrast: 1 to 3 of 36, every picture.
- With vigil on three cameras at 4 looks a second, the NPU's load went
  from 22 % to 9-11 %.
