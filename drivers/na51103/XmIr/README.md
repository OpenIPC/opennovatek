# open_XmIr (in place of Xiongmai's kernel `/dev/Hi_IR`)

Xiongmai's 4.19 kernel for these boards has the IR remote receiver built in:
Novatek's `nvt_ir` ("nvt_ir_fr" 3.0.3) driving `remote@f0130000`
(`nvt,nvt_remote`, SPI 25, `remote_clk`), with Xiongmai's `xm_ir` front
end that gives the keys on `/dev/Hi_IR`. There is no IR module in the
NA51103 firmware (`XmIr.ko` / `xm_ir.ko` / `hi_ir.ko` exist only for other
boards' kernels). OpenIPC's 5.10 kernel has no IR driver; this module is
both parts.

## Receiver

The block decodes the pulses itself and interrupts with the frame. Set up
as the vendor's kernel does for NEC (its rcS writes `nec` to
`/sys/class/rc/rc0/protocols`; this module has no rc-core and does NEC
only): clock from the 32 kHz oscillator (`fix32k`), bits by space length,
header forced, repeat codes detected, thresholds header 6000 us, repeat
3000 us, logic 1100 us, glitch 62 us, error 20000 us, 32 bits, input
inverted, LSB first; interrupts on data ready, error and repeat.

On a frame the interrupt reads it (`DATA_LO`), turns the receiver off and
queues the decode; the decode queues the key record, keeps the receiver
off another `ir_first_delay` ms on a new key, and turns it on again. A
repeat code (a held key) gives the last frame again after
`ir_repeat_delay` ms. A frame that comes while the receiver is off is
lost, as on the vendor's. The vendor build's parameter values are the
defaults: `ir_repeat_is_data=1`, `ir_first_delay=110`,
`ir_repeat_delay=110`, `ir_data_order=0` (LSB first). `ir_debug=1` logs
each interrupt and frame.

The register map and the set-up steps follow Novatek's GPL-2.0
`drivers/media/rc/novatek_ir/nvt_ir_fr.{c,h}` (NS02501 SDK kernel); the
key device is written from the vendor kernel's behaviour.

## /dev/Hi_IR

- open: needs `CAP_SYS_RAWIO` and `CAP_SYS_ADMIN`; one opener at a time
  (a second gets `-EBUSY` and "Error: device already open."); empties the
  queue.
- poll / select: readable while a record is queued.
- read: as many whole 12-byte records as fit, at once; never waits (0
  with none queued).
- record: three 32-bit words `{ 0, frame, 0 }`, the frame as received
  LSB first: address, ~address, command, ~command. The App (libXmDvr's
  `KeyPad_task`) takes byte 6, the command, as the key.
- queue: 30 slots (29 records); a record that does not fit is dropped.

The device is there with or without the receiver (a tree without the
remote node, or no IR sensor fitted). The App opens it `O_RDONLY |
O_NONBLOCK` and `select()`s on it for up to 100 ms per loop of its key
thread; without the device its loop runs every ~20 ms instead of
~130 ms (measured on the 32-bit NBD80N32RA-KL-V3 App in QEMU, its first
60 s: about 26 700 `/dev/xm_gpio` ioctls and 3.0 s of kernel time without
it, 4 150 and 0.49 s on stock firmware, 4 300 and 0.52 s with this
module).

## Tests

- `tests/xm_ir_test.c` (host): the register values, the queue, and NEC
  pulse trains (with timing jitter, a glitch, a repeat code) through a
  model of the receiver as configured. The trains are generated, not
  recorded from a remote, and the model is a reading of the thresholds'
  descriptions, not the silicon.
- `tools/xm_ir` on qemu-bench (its `nvt-ir` model takes frames by
  `qom-set /machine/ir frame=<word>` / `repeat=true`): single open, an
  empty queue neither selects nor reads, then the records of the frames
  sent.

Not tested on hardware: the pulse decoding is the block's, which no
model here runs.
