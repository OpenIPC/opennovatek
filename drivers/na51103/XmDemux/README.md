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
| GPIO mode of `GPIO<g>_<n>` | set bit in TOP 0xa0..0xc4 (own mapping of the `nvt,nvt_top` region, spinlocked RMW) |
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
| 0x40444403 | `XM_DEMUX_REGISTER_FIXED` | `struct xm_demux_fixed` (in) | accepted, does nothing (as in the vendor module) |
| 0x40044404 | `XM_DEMUX_PRINT` | int (unused) | log all records |
| 0xc09c4405 | `XM_DEMUX_GET_INFO` | `struct xm_demux_info_mgr` (in/out) | see below |
| 0x40044406 | `XM_DEMUX_CLEAR` | int (unused) | drop the records made from user space (`fixed == 0`); pins unchanged |
| 0x400444c8 | `XM_DEMUX_IS_SUPPORTED` | int (unused) | returns **1** |

Other numbers: -ENOTTY. Bad user pointers: -EFAULT.

    struct xm_demux_request {        /* 0x54 */
        char func_name[64];   0x00   "GPIO3_15" or "UART:0x1|0x2"
        char owner[16];       0x40
        u32  ctrl_mask;       0x50   XM_DEMUX_CTRL_* (GPIO names)
    };
    struct xm_demux_fixed {          /* 0x44 */
        char func_name[64];   0x00
        u32  ctrl_mask;       0x40
    };
    struct xm_demux_info_mgr {       /* 0x48 */
        char pattern[64];     0x00   name, may contain * and ?
        s32  entries;         0x40   in: capacity of infos; out: filled
        struct xm_demux_info *infos; 0x44   user array
    };
    struct xm_demux_info {           /* 0x9c */
        char func_name[64];   0x00
        char owner[16];       0x40   owner of a record for this name, or ""
        struct xm_demux_func_info {  /* 0x50 */
            s32  id;          0x50   always -1
            u32  state;       0x54
            char desc[64];    0x58
            u32  reserved;    0x98   0
        } info;
    };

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

The size field of `XM_DEMUX_GET_INFO` is that of one entry (0x9c) although
the argument is the 0x48-byte manager: that is the vendor's number.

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
