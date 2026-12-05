# XmE2prom -> open_XmE2prom.ko

Board EEPROM: AT24C08-type (1 KiB, 16-byte pages) at 8-bit address 0xa0 on
a GPIO-I2C bus of open_XmGpioI2c. Sofia's `libXMcrypto.so` keeps its
encrypted licence/HWID block there. Load line (both reference boards):

    insmod open_XmE2prom.ko g_aSCL=2,20 g_aSDA=2,21

Register-level details, the vendor's presence check and what libXMcrypto
does: [../docs/board-peripherals.md](../docs/board-peripherals.md#board-eeprom-xme2prom).

- Device: `/dev/at24c16` (misc, dynamic minor). Not created if no EEPROM
  answers (the module fails to load with -ENODEV, as the vendor's did).
  That is the normal case on the AHB80N04R-MH-V3 and NBD80N32RA-KL-V3:
  loadpublic loads the module, but the boards fit no EEPROM -- Sofia's
  hardware information is the crypto HWID in the SPI NOR flash.
- Depends on: open_XmGpioI2c, open_XmCommon (and open_XmGpio below them).
- `/proc`: none. Kernel threads: none.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `g_aSCL` | 0xff,0xff (none) | clock pin, group,num |
| `g_aSDA` | 0xff,0xff (none) | data pin, group,num |

The default bus uses fast timing, demux control 0x1a000, geometry 1024 /
16 / 20 ms.

## ioctls

Handle API (magic 'E'; the vendor called them XM_EEPROM_*); `struct xm_i2c_rw` / `xm_i2c_msg` as in
`include/xm/xm_i2c.h`, where `reg_addr` is the byte address in the EEPROM
and `dev_addr` the base bus address (0xa0):

| Number | Name | Argument | Action |
|---|---|---|---|
| 0x40584501 / 0x40784501 | `XM_E2PROM_REQUEST` | `struct xm_e2prom_request` (0x58 / 0x78), written back | bus + geometry -> handle; same pins return the existing handle |
| 0x40044502 | `XM_E2PROM_CANCEL_REQUEST` | `unsigned long` handle (the AArch64 vendor module keeps the size field 4 but copies 8 bytes) | release |
| 0xc00c4503 / 0xc0184503 | `XM_E2PROM_READ` | `struct xm_i2c_rw` | reads, cut at the device end |
| 0x400c4504 / 0x40184504 | `XM_E2PROM_WRITE` | `struct xm_i2c_rw` | page-split writes with ACK polling |

    struct xm_e2prom_request {        /* 0x58 / 0x78 */
        unsigned long handle;          0x00        out
        struct xm_gpioi2c_request i2c; 0x04 / 0x08 speed, SCL/SDA group/num/owner/demux
        u32 size;                      0x4c / 0x68 bytes, 1..2048
        u32 page_size;                 0x50 / 0x6c power of two, 1..256
        u32 timeout_ms;                0x54 / 0x70 write-cycle polling limit
    };

Two numbers / offsets: AArch32 / AArch64, the latter as the vendor's
AArch64 module copies them (REQUEST 0x78 bytes in and out, the SCL/SDA
group at +0x20/+0x48; CANCEL 8; old type 12/13 0x18 bytes with the data
pointer at +0x08 and the length at +0x10).

32-bit callers on the AArch64 kernel (compat_ioctl): REQUEST (0x40584501,
0x58 bytes) is translated, CANCEL (0x40044502 in both) takes a 32-bit
handle, READ / WRITE (0xc00c4503 / 0x400c4504) go through XmCommon's
compat-aware transfer copy, old types 7..11 pass through and 12/13 are
translated (0x14 bytes).

"Old type" commands: plain numbers, always the default bus (module
parameters), only the low byte of `dev_addr` used:

| Cmd | Struct (size) | Action | Used by |
|---|---|---|---|
| 7 | `{u8 dev; u32 reg @4; u8 data @8}` (0x0c) | write one byte | libXMcrypto_write (burn) |
| 8 | same, copied back | read one byte | libXMcrypto |
| 9 | `{u8 dev; u32 reg @4; u8 data[1024] @8; u32 len @0x408}` (0x410) | write len (1..1024) | |
| 10 | same, copied back with len cut at the end | read | libXMcrypto (fallback) |
| 11 | `{u32 dev; u32 reg; u32 len; u8 data[256]}` (0x10c) | write len (1..256) | |
| 12 | `{u8 dev; u32 reg @4; u8 *data @8; u32 len @0xc / @0x10}` (0x14 / 0x18) | write from user buffer (1..2048) | |
| 13 | same | read into user buffer | libXMcrypto (1 KiB dump) |

Others: -ENOTTY. Errors are negative errno (the vendor returned -1).

## Exported symbols (`include/xm/xm_e2prom.h`, GPL)

`XmE2promApi_request(req, fixed)`, `XmE2promApi_cancelRequest(handle)`,
`XmE2promApi_read(rw)`, `XmE2promApi_write(rw)`, `XmE2promApi_init()`,
`XmE2promApi_destroy()`, as the vendor exported them. Nothing else in the
firmware calls them.

## Differences from the vendor module

- Handles are small IDR integers (vendor: kernel addresses); one mutex
  serialises all EEPROM operations (vendor: per-node busy counter).
- The unaligned head of a write is one partial-page transaction (vendor:
  one transaction per byte); ACK-polling timeouts are returned as
  -ETIMEDOUT (vendor ignored them).
- Writes past the device end and reads starting past it are -EINVAL;
  lengths of the old-type commands are bounded by their buffers (the
  vendor copied whatever length it was given).
- Presence check reads bytes 0/1 first and writes the d2 d4 signature
  only when missing (vendor: wrote it on every load).
- Command 13 copies the requested length from a zeroed buffer (vendor:
  uninitialised kernel memory past a short read).

Tests: `tests/xm_e2prom_test.c` (block-select addressing, page splitting
against a simulated 24C08/16, device-end checks). Exerciser:
`tools/xm_e2prom.c` (`dump` reads 1 KiB exactly like libXMcrypto).
