# open_XmCommon (replaces XmCommon.ko)

Library module: no device, no `/proc` entries, no module parameters, no
init work. It exports (GPL) the helpers the other Xiongmai board drivers
link against. Prototypes and the exact contract: `include/xm/xm_common.h`.

Load first: open_XmDemux and open_XmGpioI2c depend on it (XmE2prom too).

## Exported symbols

| Symbol | Purpose |
|---|---|
| `int XmComm_Gpio_getGroupAndNum(const char *name, int *group, int *num)` | `"GPIO3_15"` -> 3, 15 (`GPIO` case-insensitive); 0 / -1 |
| `int XmComm_String_separate2U32(const char *s, const char *sep, u32 *a, u32 *b)` | `"3_15"`, `"_"` -> 3, 15 (decimal); 0 / -1 |
| `int XmComm_String_separate2Str(char *s, const char *sep, char **a, char **b)` | split in place at the first sep; 0 / -1 |
| `int XmComm_String_isMatched(const char *str, const char *pattern)` | wildcard match, 1 / 0 |
| `u32 XmComm_String_orU32(char *s, const char *sep)` | `"0x1\|0x10\|4"` -> 0x15 (pieces hex with 0x, else decimal) |
| `void XmComm_Time_delayUs(u32 us)` | busy wait |
| `u64 XmComm_Time_getNowMs(void)` | CLOCK_REALTIME in ms |
| `void XmComm_Print_asHex(const char *tag, const void *buf, int size)` | hex dump to the kernel log |
| `int XmComm_I2C_processReadWrite(void __user *arg, xm_i2c_xfer_fn xfer, int is_read)` | user `struct xm_i2c_rw` -> kernel copy -> `xfer()` -> copy back |

`struct xm_i2c_msg` / `struct xm_i2c_rw` (the I2C transaction ABI shared
with XmGpioI2c and XmE2prom) are in `include/xm/xm_i2c.h`:

    struct xm_i2c_msg {            /* 0x18 / 0x20 */
        u8  addr_bytes;     0x00   always 1, unused
        u8  reserved0;      0x01
        u16 dev_addr;       0x02   8-bit bus address, low byte used
        u8  reg_addr_bytes; 0x04   2 = 16-bit register address
        u8  reserved1[3];   0x05
        u32 reg_addr;       0x08
        u32 len;            0x0c
        u8 *data;           0x10
        u32 delay_us;       0x14 / 0x18
    };
    struct xm_i2c_rw {             /* 0x0c / 0x18 */
        unsigned long handle;  0x00
        u32 count;             0x04 / 0x08
        struct xm_i2c_msg *msgs; 0x08 / 0x10
    };

AArch32 / AArch64: the vendor's AArch64 XmCommon copies a 0x18-byte
`xm_i2c_rw`; its XmGpioI2c walks the 0x20-byte messages (see
[../XmGpioI2c/README.md](../XmGpioI2c/README.md)).

`XmComm_I2C_processReadWrite()` reads the AArch32 layouts (`struct
xm_i2c_rw32` / `xm_i2c_msg32`, `include/xm/xm_compat.h`) when the caller is
a 32-bit task on the AArch64 kernel (`in_compat_syscall()`), so the
GPIO-I2C and EEPROM compat handlers pass READ / WRITE straight to it.

## Behaviour notes and differences from the vendor module

- `XmComm_String_isMatched()`: standard glob semantics (`*` = any run,
  `?` = one character, case-sensitive, NULL -> 0). The vendor matcher did
  not backtrack after a literal match following `*` (`"GPIO1_1"` vs `"*1"`
  gave 0) and, once the string was used up, skipped any pattern pair
  ending in `?` (`"GPIO"` vs `"GPIO1?"` gave 1); it also crashed if only
  one argument was NULL. The patterns in use (`GPIO*`, `GPIO3_*`, `*`,
  exact names) give the same result either way.
- `XmComm_I2C_processReadWrite()`: returns negative errno codes (vendor:
  -1). It validates what the vendor did not: at most 256 messages, at most
  1 MiB of data in total, data pointer present when `len > 0`; read
  buffers start zeroed. A positive `xfer()` result is reported as 0.
- `XmComm_Time_delayUs()` uses `udelay()`/`mdelay()` instead of a loop of
  `udelay(1)`, so long waits are a little shorter (no per-call overhead).
- `XmComm_Print_asHex()` prints with `pr_info` in the vendor's layout
  (`at <tag>: size: <n>`, then `#<offset>: 0x.. ...` lines).
- `XmComm_String_toU32` was internal (not exported) in the vendor module and
  stays internal.

Tests: `tests/xm_common_test.c` (string helpers).
