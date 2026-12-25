# open_XmInfo (in place of Xiongmai's kernel `/proc/xm/xminfo`)

Xiongmai's 4.19 kernel for these boards has this built in (`init/main.c`):
early in boot it parses the `/chosen` `xm_bootargs` property its U-Boot
writes and creates `/proc/xm/xminfo`. The stock root file system depends on
it: `/etc/init.d/rcS` reads `xmboot_sys` and `romfs_index` there and mounts
`usr`, `custom`, `logo` and `mtd` at `mtdblock<romfs + 1>` and on (romfs 0
counts as 2). Without the file it mounts `usr` from `mtdblock1` (U-Boot),
nothing of `/usr` is there and the App never starts. `XmServices_Mgr`
reads the file as well. OpenIPC's 5.10 kernel has no such code, so this
module provides it. Load it before rcS mounts the partitions (the first
thing in rcS); it needs nothing else.

## `xm_bootargs`

U-Boot builds it from its environment and the flash, e.g.

    XmUart=0,XmAuto=1,Id=NULL,Mac0=00:0b:3f:00:00:01,Mac1=NULL,HwId=NULL,SysIndex=0,RomfsIndex=0,CorruptFlag=0x0,BackupCount=0

Each key is found with `strstr()` in the whole string (cut at 256 bytes), as
the vendor's parser does: `XmAuto`, `XmUart`, `SysIndex`, `RomfsIndex`,
`BackupCount` decimal and `CorruptFlag` hexadecimal, a byte each; `Mac0`,
`Mac1` (17 characters kept), `Id` and `HwId` (31) strings up to the next
comma. Without the property every field is zero or empty.

## `/proc/xm/xminfo`

    ######XMINFO######
    HWID:NULL
    ethaddr0:00:0b:3f:00:00:01
    ethaddr1:NULL
    xmauto:1
    xmuart:0
    ID:NULL
    xmboot_sys:0
    romfs_index:0
    corrupt_flag:0
    backup_count:0
    ##################

Writing `xmkenv=N` and / or `sdcd=N` (64 bytes at most; longer is refused
with `-EINVAL`) sets those two values. With `xmkenv` at 1 the file lists
`sdcd:N` before the closing line (the vendor prints the named entries after
`xmkenv` then).

## Exports

| Symbol | Purpose |
|---|---|
| `int xminfo(const char *name)` | the value of `xmkenv` or `sdcd`, -1 for another name (the vendor kernel's export of that name) |

No device node, no module parameters. Host test: `tests/xm_info_test.c`
(the stock board's text byte for byte, field widths and bases, the
`strstr()` quirk, writes).
