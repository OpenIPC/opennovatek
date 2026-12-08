# open_XmIr (in place of Xiongmai's kernel `/dev/Hi_IR`)

Xiongmai's 4.19 kernel for these boards has an IR remote driver built in
(Novatek's `nvt_ir` with Xiongmai's `xm_ir` front end) that gives the
remote's keys on `/dev/Hi_IR`: one opener ("Error: device already open."),
`poll`, and `read` of 12-byte key records. OpenIPC's 5.10 kernel has no IR
driver, so the device is missing.

The App (libXmDvr's `KeyPad_task`) opens it with `O_RDONLY | O_NONBLOCK`
and loops: `select()` on it for up to 100 ms (a 12-byte `read()` if a key
came), scan of the front-panel key matrix through `/dev/xm_gpio` (two
writes, three reads a row), `usleep(10000)`. When the open fails it
leaves the `select()` out and the loop runs about every 20 ms instead of
every 130 ms. Measured on the 32-bit NBD80N32RA-KL-V3 App in QEMU (an
ioctl-timing preload, the App's first 60 s): without the device about
26 700 `/dev/xm_gpio` ioctls and 3.0 s of kernel time in them, stock
firmware 4 150 and 0.49 s, with this module 4 300 and 0.52 s. On the
boards' single non-preemptible CPU that work competes with the App's own
start-up.

This module provides the device and that interface **without the
decoder**: the remote controller (`remote@f0130000`) is not driven and no
key is ever queued, so `poll` never reports one and a non-blocking `read`
returns `-EAGAIN` (a blocking one waits). The App's loop then keeps the
vendor's pace. Decoding the remote (NEC etc., Novatek's `nvt_ir`) and the
key record layout (the App uses bytes 6 and 8) are not done.

Load it any time before the App starts; it needs nothing else.
