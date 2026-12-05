# open_XmGpioI2c (replaces XmGpioI2c.ko)

A bit-banged I2C master on two GPIOs requested through open_XmGpio. Kernel
users: XmE2prom (board EEPROM), XmPse (PoE controller), XmLT8612C (HDMI
receiver); user space can use `/dev/xm_gpioi2c`.

- Device: `/dev/xm_gpioi2c` (misc, dynamic minor).
- Module parameters: none. `/proc`: none.
- Depends on: open_XmGpio, open_XmCommon.

## Bus behaviour

- Open drain emulation: a line is released by switching the pin to input
  (external pull-up), driven low as output 0. No clock stretching, no
  arbitration.
- Timing (busy-waits, from the vendor): standard `speed == 0` 5 us before /
  4 us after each SCL rising edge (~100 kHz); any other speed 2 us / 1 us.
  Each byte (8 bits + ACK slot) runs with local interrupts off.
- Message sequences (`struct xm_i2c_msg`, `include/xm/xm_i2c.h`):
  - write: START, addr, [reg >> 8 if `reg_addr_bytes == 2`], reg & 0xff,
    data..., STOP
  - read: START, addr, [reg >> 8], reg & 0xff, repeated START, addr | 1,
    data (ACK, last NACK), STOP
  - then `delay_us` if 1..19999 (write) / 1..9999 (read).
- NACKs are logged (rate-limited). All messages are still sent, as in the
  vendor module; the kernel API then returns -EIO, while the read/write
  ioctls return 0 as the vendor's do.
- `XmGpioI2cApi_pollACK()`: START + addr until ACK or the timeout
  (whole milliseconds, `now > start + timeout`), then STOP.

## ioctls (magic 'I')

| Number | Name | Argument | Semantics |
|---|---|---|---|
| 0xc0484901 / 0xc0604901 | `XM_GPIOI2C_REQUEST` | `struct xm_gpioi2c_request` (in/out) | `XmGpioI2cApi_request(req, 0)`, struct written back with handles |
| 0x40044902 / 0x40084902 | `XM_GPIOI2C_CANCEL_REQUEST` | `unsigned long handle` | `XmGpioI2cApi_cancelRequest(handle)`; -ENOENT |
| 0xc00c4903 / 0xc0184903 | `XM_GPIOI2C_READ` | `struct xm_i2c_rw` (user pointers) | `XmComm_I2C_processReadWrite(arg, XmGpioI2cApi_read, 1)`, a NACK is not an error |
| 0x400c4904 / 0x40184904 | `XM_GPIOI2C_WRITE` | `struct xm_i2c_rw` | `XmComm_I2C_processReadWrite(arg, XmGpioI2cApi_write, 0)`, a NACK is not an error |

Other numbers: -ENOTTY. Two numbers / offsets: AArch32 / AArch64. Handles
are pointer-sized (the vendor's are kernel addresses); the AArch64 layout
is the vendor AArch64 module's (REQUEST copies 0x60 bytes in and out,
CANCEL 8; XmGpioI2cApi_read/write walk `xm_i2c_rw` with the count at +0x08,
the messages at +0x10 and a 0x20-byte stride, the data pointer at +0x10
and the delay at +0x18 of each; XmCommon copies the 0x18-byte `xm_i2c_rw`).

    struct xm_gpioi2c_request {      /* 0x48 / 0x60 */
        unsigned long handle;         0x00         out
        u32 speed;                    0x04 / 0x08  0 standard, else fast
        struct xm_gpio_request scl;   0x08 / 0x10  group/num/owner/demux_ctrl in, handle out
        struct xm_gpio_request sda;   0x28 / 0x38
    };
    struct xm_i2c_rw  { unsigned long handle; u32 count; struct xm_i2c_msg *msgs; };   /* 0x0c / 0x18 */
    struct xm_i2c_msg { see include/xm/xm_i2c.h };                                     /* 0x18 / 0x20 */

XmPse, for example, requests with owners `Ip808ar_GI2C_SCL/SDA`, demux mask
0x1a000, `fixed = 1`, and sends `{addr_bytes 1, dev_addr, reg_addr_bytes 1,
reg, len 1, data}` messages.

32-bit callers on the AArch64 kernel (compat_ioctl): REQUEST (0xc0484901)
and CANCEL (0x40044902, a 32-bit handle) are translated; READ / WRITE
(0xc00c4903 / 0x400c4904) go to `XmComm_I2C_processReadWrite()`, which
reads a compat task's 0x0c-byte `xm_i2c_rw` and 0x18-byte messages itself
(`in_compat_syscall()`).

## Exported API (`include/xm/xm_gpioi2c.h`)

| Symbol | Returns |
|---|---|
| `XmGpioI2cApi_request(struct xm_gpioi2c_request *req, int fixed)` | 0 (existing bus with the same pins: its handle, one more request on it) / XmGpioApi_request() error / -ENOMEM |
| `XmGpioI2cApi_cancelRequest(unsigned long handle)` | 0 / -ENOENT / first GPIO cancel error; drops one request, the last one releases the bus and its pins |
| `XmGpioI2cApi_write(struct xm_i2c_rw *rw)` | 0 / -EIO (a byte not acknowledged) / -ENOENT / -EINVAL (also a message with `len` and no `data`; kernel pointers, caller's buffers) |
| `XmGpioI2cApi_read(struct xm_i2c_rw *rw)` | 0 / -EIO / -ENOENT / -EINVAL |
| `XmGpioI2cApi_pollACK(u32 handle, u8 dev_addr, u32 timeout_ms)` | 0 / -ETIMEDOUT / -ENOENT |
| `XmGpioI2cApi_init(void)`, `XmGpioI2cApi_destroy(void)` | compatibility: init no-op, destroy releases all buses |

All of them sleep (mutexes); transfers on one bus are serialised, cancel
waits for a running transfer.

## Differences from the vendor module

- Handles are IDR integers (vendor: kernel addresses).
- Errors are negative errno (vendor: -1).
- `len == 0` messages send address + register and STOP (the vendor's loop
  ran off the buffer).
- If the SDA request fails the SCL request is released again (vendor
  leaked it).
- pollACK reports -ETIMEDOUT.
- A bus requested more than once (same SCL and SDA pins) is counted, and
  only the last cancel releases it and its pins. The vendor freed the
  shared bus on the first cancel, leaving the other user with a dangling
  handle: with XmPse and XmLT8612C on GPIO2_8/GPIO2_9, XmLT8612C's
  refused load (no LT8619C) took XmPse's bus away, and every PSE access
  after it failed (`xm_pse info` then reported hwRev 0xffff).

Tests: `tests/xm_gpioi2c_test.c` runs the sequencing against a simulated
open-drain bus with an EEPROM-like slave (8- and 16-bit register
addresses, standard and fast timing, NACK, delays, ACK polling).
Exerciser: `tools/xm_gpioi2c_test.c`.
