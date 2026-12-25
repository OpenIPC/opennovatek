# open_XmGpio (replaces XmGpio.ko)

Handle-based GPIO access for the Xiongmai user space (`LibXmDvr_Gpio_*`
in libXmDvr.so, the `XmGpio` command, Sofia) and kernel drivers
(XmGpioI2c, XmPse, XmVideo, ...). A pin is named by XM group index and
number (`GPIO<group>_<num>`, see [../docs/pinmux-gpio.md](../docs/pinmux-gpio.md));
it is put in GPIO mode through open_XmDemux and claimed with gpiolib
(`gpio_request()` on Linux GPIO `base + num`, gpio-nvt).

- Device: `/dev/xm_gpio` (misc, dynamic minor).
- Module parameters: none. `/proc`: none.
- Depends on: open_XmDemux (and through it open_XmCommon).

## Numbering

| XM group | 0 | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|---|
| Letter | C | J | P | E | D | S |
| Pins | 8 | 5 | 32 | 16 | 10 | 36 |
| Linux GPIO of pin 0 | 0 | 32 | 64 | 96 | 128 | 160 |

Same as the vendor module on 4.19 and as `plat/nvt-gpio.h` on 5.10
(checked at build time). `XmGpio setlow 3 15` drives E_GPIO15 = Linux 111.

## ioctls (magic 'G')

Two numbers: AArch32 / AArch64. The handle is the vendor's request-node
address, so it is pointer-sized and every handle-carrying structure grows
in AArch64 (checked in the vendor AArch64 module: REQUEST copies 0x28
bytes and reads group/num at +0x08/+0x0c, owner at +0x10; CANCEL copies
8; the value ioctls copy 0x10 with the value at +0x08; lib64/libXmDvr.so
uses the same numbers).

| Number | Name | Argument | Semantics |
|---|---|---|---|
| 0x40204701 / 0x40284701 | `XM_GPIO_REQUEST` | `struct xm_gpio_request` (in/out) | `XmGpioApi_request(req, 0)`; the struct is written back with `handle` set |
| 0x40044702 / 0x40084702 | `XM_GPIO_CANCEL_REQUEST` | `unsigned long handle` | release; -ENOENT if unknown |
| 0xc0084703 / 0xc0104703 | `XM_GPIO_DIRECTION_GET` | `struct xm_gpio_value` (in/out) | value = 1 output, 0 input |
| 0x40084704 / 0x40104704 | `XM_GPIO_DIRECTION_SET` | `struct xm_gpio_value` | value bits 0..7 direction (0 in, 1 out), bits 8..15 initial level |
| 0xc0084705 / 0xc0104705 | `XM_GPIO_READ` | `struct xm_gpio_value` (in/out) | value = level 0/1 |
| 0x40084706 / 0x40104706 | `XM_GPIO_WRITE` | `struct xm_gpio_value` | drive value (0/nonzero); -EPERM if the pin is an input |
| 0xc0084707 / 0xc0104707 | `XM_GPIO_GROUP_READ` | `struct xm_gpio_value` | -EOPNOTSUPP (vendor: "gpiolib mode not support") |
| 0x40084708 / 0x40104708 | `XM_GPIO_GROUP_WRITE` | `struct xm_gpio_value` | -EOPNOTSUPP |
| 0x40044709 | `XM_GPIO_PRINT` | int (unused) | log all requests |
| 0x4004470a | `XM_GPIO_CLEAR` | int (unused) | release every request made from user space (`fixed == 0`) |

Other numbers: -ENOTTY. Bad pointers: -EFAULT. Unknown handle (or one
above U32_MAX): -ENOENT.

    struct xm_gpio_request {     /* 0x20 / 0x28 */
        unsigned long handle;  0x00         out, nonzero
        s32  group;            0x04 / 0x08  0..5
        s32  num;              0x08 / 0x0c
        char owner[16];        0x0c / 0x10  [15] forced to '\0'
        u32  demux_ctrl;       0x1c / 0x20  XM_DEMUX_CTRL_* (libXmDvr: the bits above the pin number)
    };
    struct xm_gpio_value {       /* 0x08 / 0x10 */
        unsigned long handle;  0x00
        u32 value;             0x04 / 0x08
    };

libXmDvr treats handle 0 as "not requested" and checks only `ioctl() < 0`.

32-bit callers on the AArch64 kernel (compat_ioctl): the AArch32 numbers
and layouts (0x40204701, 0x40044702, 0xc0084703 ... with 32-bit handles,
`struct xm_gpio_request32` / `xm_gpio_value32` in `include/xm/xm_compat.h`)
are translated onto the same code; PRINT and CLEAR pass through.

## Exported API (`include/xm/xm_gpio.h`)

| Symbol | Returns |
|---|---|
| `XmGpioApi_request(struct xm_gpio_request *req, int fixed)` | 0 / -EINVAL / -EBUSY / -ENOMEM / gpiolib or demux error |
| `XmGpioApi_cancelRequest(u32 handle)` | 0 / -ENOENT |
| `XmGpioApi_setDirection(u32 handle, int output, u32 value)` | 0 / -ENOENT / gpiolib error |
| `XmGpioApi_getDirection(u32 handle)` | 1 out, 0 in, -ENOENT |
| `XmGpioApi_write(u32 handle, u32 value)` | 0 / -EPERM (input) / -ENOENT |
| `XmGpioApi_read(u32 handle)` | 0 / 1 / -ENOENT |
| `XmGpioApi_readGroup(u32)`, `XmGpioApi_writeGroup(u32, u32)` | -EOPNOTSUPP |
| `XmGpioApi_setHigh/setLow(const char *owner, int group, int num, u32 demux_ctrl)` | request (fixed), output high/low, release; 0 or error |
| `XmGpioApi_init(void)`, `XmGpioApi_destroy(void)` | compatibility: init does nothing, destroy releases everything |

Request semantics: the pin is demuxed (function name `GPIO<g>_<n>`, owner
= request owner or `XmGpio_Demux`) and claimed, direction untouched. The
same owner (case-insensitive) asking again gets the same handle (no
refcount); another owner gets -EBUSY. Cancel frees the GPIO and the demux
record but leaves mode, direction and level as they are.

Context: request/cancel/clear/setHigh/setLow sleep (process context);
setDirection/getDirection/read/write don't sleep and may be called with
interrupts off (open_XmGpioI2c does).

## Differences from the vendor module

- Handles are small integers from an IDR (vendor: the kernel address of
  the request node), so user space no longer sees kernel pointers. They
  travel in pointer-sized fields as the vendor's did; the in-kernel API
  keeps u32 handles.
- Errors are negative errno codes. In-kernel `read`/`getDirection` return
  -ENOENT for an unknown handle (vendor: the value 2), and the READ and
  DIRECTION_GET ioctls fail instead of returning value 2.
- A request by a second owner fails cleanly with -EBUSY before touching the
  pins (vendor: demuxed the pin for the new owner, then `gpio_request()`
  failed).
- `XM_GPIO_CLEAR` and module unload also `gpio_free()` the pins and drop
  their demux records (the vendor only freed its bookkeeping, leaking the
  gpiolib claim).
- `setHigh/setLow` keep a request the same owner already held (vendor:
  released it).
- `gpio_request()` label is the owner name (vendor: "XmGpioApi_request").

## Not implemented

- Group read/write (not supported by the vendor's gpiolib build either).

Tests: `tests/xm_gpio_test.c` (numbering). Exerciser:
`tools/xm_gpio_test.c` (`selftest` runs every ioctl on a spare pin).
