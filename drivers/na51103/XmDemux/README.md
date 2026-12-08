# open_XmDemux (replaces XmDemux.ko)

Pin multiplexing for the Xiongmai drivers: puts XM-named GPIOs in GPIO mode
with pull/drive settings, sets Novatek pinmux function groups, keeps a list
of who requested what, and reports pin state to user space (libXmDvr's
`LibXmDvr_Demux_*`).

- Device: `/dev/xm_demux` (misc, dynamic minor).
- Module parameters: none. `/proc`: none.
- Depends on: open_XmCommon; the 5.10 kernel's `nvt_pinmux_capture/update`,
  `pad_{get,set}_{pull_updown,drivingsink}`.
- Used by: open_XmGpio (`XmDemuxApi_request/cancelRequest`).

Function names, the control mask and the hardware mapping are described in
[../docs/pinmux-gpio.md](../docs/pinmux-gpio.md); the ABI is in
`include/xm/xm_demux.h`.

## Hardware

| What | How |
|---|---|
| GPIO mode of `GPIO<g>_<n>` | set bit in TOP 0xa0..0xc4 (own mapping of the `nvt,nvt_top` region, spinlocked RMW; without that node TOP at 0xf0010000, in AArch64 0x2_f001_0000) |
| `<FUNC>:<cfg>` | `nvt_pinmux_update({PIN_FUNC_<FUNC>, cfg}, 1)` |
| pull / drive | `pad_set_pull_updown()`, `pad_set_drivingsink()` |

The vendor's 4.19 kernel had wrappers for these (`xm_demux_gpio_set/get`,
`xm_demux_others_set/get`, `xm_pad_*`); they are not needed on 5.10 and
not exported.

## ioctls (magic 'D')

| Number | Name | Argument | Semantics |
|---|---|---|---|
| 0x40544401 | `XM_DEMUX_REQUEST` | `struct xm_demux_request` (in) | `XmDemuxApi_request(req, 0)` |
| 0x40544402 | `XM_DEMUX_CANCEL_REQUEST` | `struct xm_demux_request` (in) | `XmDemuxApi_cancelRequest(req)`; -ENOENT if not recorded |
| 0x40444403 / 0x40484403 | `XM_DEMUX_REGISTER_FIXED` | `struct xm_demux_fixed` (in) | accepted, does nothing (as in the vendor module) |
| 0x40044404 | `XM_DEMUX_PRINT` | int (unused) | log all records |
| 0xc09c4405 / 0xc0a84405 | `XM_DEMUX_GET_INFO` | `struct xm_demux_info_mgr` (in/out) | see below |
| 0x40044406 | `XM_DEMUX_CLEAR` | int (unused) | drop the records made from user space (`fixed == 0`); pins unchanged |
| 0x400444c8 | `XM_DEMUX_IS_SUPPORTED` | int (unused) | returns **1** |

Other numbers: -ENOTTY. Bad user pointers: -EFAULT. Two numbers: AArch32 /
AArch64 (the vendor's AArch64 module and libXmDvr.so of NBD80N36RA-KL-V3);
offsets below likewise.

    struct xm_demux_request {        /* 0x54 (both) */
        char func_name[64];   0x00   "GPIO3_15" or "UART:0x1|0x2"
        char owner[16];       0x40
        u32  ctrl_mask;       0x50   XM_DEMUX_CTRL_* (GPIO names)
    };
    struct xm_demux_fixed {          /* 0x44 / 0x48 */
        char func_name[64];   0x00
        unsigned long ctrl_mask; 0x40
    };
    struct xm_demux_info_mgr {       /* 0x48 / 0x50 */
        char pattern[64];     0x00   name, may contain * and ?
        s32  entries;         0x40   in: capacity of infos; out: filled
        struct xm_demux_info *infos; 0x44 / 0x48   user array
    };
    struct xm_demux_info {           /* 0x9c / 0xa8 */
        char func_name[64];   0x00
        char owner[16];       0x40   owner of a record for this name, or ""
        struct xm_demux_func_info {  /* 0x50; 0x4c / 0x58 */
            long id;          +0x00         always -1
            u32  state;       +0x04 / +0x08
            char desc[64];    +0x08 / +0x0c
            unsigned long reserved; +0x48 / +0x50   0
        } info;
    };

The AArch64 layout is the vendor AArch64 module's: its GET_INFO copies a
0x50-byte manager in and out, takes the user pointer from +0x48 and writes
entries of 0xa8 bytes with the state block at +0x50, storing `id` (-1) and
`reserved` as 64-bit values at +0x00 and +0x50 of it; REGISTER_FIXED copies
0x48 bytes and loads the mask from +0x40 as 64 bits. `libXmDvr.so` (lib64)
uses the same numbers.

`XM_DEMUX_GET_INFO`: if the pattern has no `*`/`?`, exactly one entry is
returned for it. Otherwise the 13 function group names and then
`GPIO0_0` ... `GPIO5_35` (120 names) are matched in that order and up to
`entries` results returned (-ENOENT if none match). `entries` must be > 0
(-EINVAL). For a GPIO name `state` is bit 0 GPIO mode, bits 4..7 drive
level, bit 8 pull-up, bit 9 pull-down, and `desc` is the name or
`NOT_GPIO`; for a function group `state` is its current pinmux config and
`desc` is `'Refer to top.h'`; unknown names give state 0 and desc = name.
The ioctl writes back the manager (with `entries` updated) and then the
entries.

The size field of `XM_DEMUX_GET_INFO` is that of one entry (0x9c / 0xa8)
although the argument is the manager (0x48 / 0x50): that is the vendor's
number.

32-bit callers on the AArch64 kernel (compat_ioctl): GET_INFO (0xc09c4405,
0x48-byte manager, 0x9c-byte entries) and REGISTER_FIXED (0x40444403) are
translated (the entries are built once and written in the caller's
layout); REQUEST, CANCEL, PRINT, CLEAR and IS_SUPPORTED pass through.

## Exported API (`include/xm/xm_demux.h`)

- `int XmDemuxApi_request(const struct xm_demux_request *req, int fixed)`
  programs the pins every time, then records (name, owner) unless already
  recorded. Another owner for the same name only gives a warning.
  Returns 0 or -EINVAL / -ENOMEM / -EIO. Sleeps.
- `int XmDemuxApi_cancelRequest(const struct xm_demux_request *req)`
  removes the record, leaves the pins. 0 or -ENOENT. Sleeps.

## Differences from the vendor module

- Errors are negative errno values (vendor: -1).
- `XM_DEMUX_GET_INFO` bounds the result by `entries` and by 120 for both
  forms (the vendor wrote one entry even for `entries == 0`, and sized a
  kernel stack array by the user's `entries`). The owner column is looked
  up by the matched name; the vendor compared against the pattern, so it
  was empty for wildcard queries.
- Locking is a mutex instead of a spinlock with interrupts off, so the API
  must be called from process context (all known callers are).
- Records are not bound to a file descriptor, as in the vendor module.
- `XmDrv_Demux_*`, `XmDemuxApi_print/clear/...` were internal and are not
  exported (the vendor exported only `XmDemuxApi_request` and
  `XmDemuxApi_cancelRequest`).

## Not implemented / caveats

- `XM_DEMUX_REGISTER_FIXED` and the "fixed demux" list were empty stubs in
  the vendor module too.
- The `fast`/`slow` slew bits have no NA51103 equivalent and are ignored.
- `nvt_pinmux_update()` panics on a conflicting function configuration
  (5.10 SDK behaviour, also the vendor's). The ioctl passes user values
  through unchanged, so a wrong `<FUNC>:<cfg>` from user space can still
  bring the kernel down.

Tests: `tests/xm_demux_test.c` (names, masks, simulated TOP/PAD, queries,
enumeration, records). Exerciser: `tools/xm_demux_test.c`.
