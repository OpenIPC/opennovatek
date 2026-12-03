# at24c -> open_at24c.ko

The EEPROM driver Xiongmai's NA51068 firmware loads: AT24C08 type (1 KiB,
16-byte pages, the address bits 8..9 in the bus address) at 7-bit 0x50 on the
SoC's FTIIC010 bus 2 (all four boards). The boards fit no EEPROM: the module
finds none and does not load (-ENODEV), and Sofia takes its hardware
information from the crypto HWID in the SPI NOR. Where a part answers, Sofia
reads an encrypted licence/HWID block through `/dev/at24c16` (with one present,
Sofia misreads the board). Loaded without parameters:

    insmod open_at24c.ko

Same argument structures and command numbers as NA51103's `XmE2prom`
"old type" commands (`include/xm/xm_e2prom.h`); the addressing arithmetic is
shared (`../../na51103/XmE2prom/e2prom_layout.c`). The NA51068 module has no
handle API ('E' ioctls) and exports nothing. The NBD80N32RA-KL build differs
from the AHB one only inside (sequential reads, page writes with delays);
same bus, address and commands.

## Load

The vendor wrote 0xd2, 0xd4 to bytes 0 and 1 on every load and failed (no
`/dev/at24c16`) unless byte 1 read back 0xd4. This driver reads them first and
writes only the missing ones, then checks the same way: no EEPROM, no device
(-ENODEV).

## ioctls (plain numbers)

| Cmd | Struct (size) | Action |
|---|---|---|
| 7 | `xm_e2prom_byte` (0x0c) | write one byte |
| 8 | same, copied back | read one byte |
| 9 | `xm_e2prom_page` (0x410) | write `len` (1..1024) bytes — the vendor accepted and ignored it |
| 10 | same, copied back | read `len` bytes, `len` cut at the device end |
| 11 | `xm_e2prom_page256` (0x10c) | write `len` (1..256) |
| 12 | `xm_e2prom_buf` (0x14) | write from a user buffer (1..2048) |
| 13 | same | read into a user buffer; bytes past the device end read 0 |

The structures' `dev_addr` is ignored, as by the vendor module: the EEPROM
at `g_Addr` is always used. Others: -ENOTTY. Errors are negative errno (the
vendor returned -1, or 0 for an unknown command).

## Parameters

| Name | Default | |
|---|---|---|
| `g_I2C` | 2 | bus |
| `g_Addr` | 0x50 | 7-bit address of the first 256-byte block |
| `g_Size` | 1024 | bytes (up to 2048) |
| `g_PageSize` | 16 | write page |

## Differences from the vendor module

- Writes are split at page ends and each page waits for the write cycle by
  polling the part's ACK (up to 20 ms); the vendor wrote byte by byte with
  10 ms sleeps (commands 7, 11) or page by page without waiting (12).
- Reads are split at 256-byte block ends (the vendor read byte by byte).
- The signature bytes are written only when missing.
- `device_init()` of the vendor module (EXTCLK pinmux and `ext1_clk`, copied
  from fvideo) is never called there and is not reproduced.

Tests: `tests/at24c_test.c`. Exerciser: NA51103's `tools/xm_e2prom`
(`rb`, `wb`, `dump`). The qemu smoke test expects the load to fail with
-ENODEV, as on the boards; qemu-bench's `eeprom-buses=0x5` adds an AT24C08 for
experiments.
