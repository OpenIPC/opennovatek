# NA51103 (NT98331, NT98332): open kernel modules

Open-source replacements for the closed kernel modules that Xiongmai ships on
its NA51103 DVR/NVR boards, written for Linux 5.10 (the NS02501 SDK kernel
that OpenIPC uses for NA51103 in AArch32). The vendor modules are built for
Xiongmai's 4.19.148 kernel and cannot load on 5.10; these take their place
and keep the interfaces that the vendor's user space (`Sofia`/`App`,
`libXmDvr.so`, the HDAL libraries) and the remaining modules use: device
names, ioctl numbers and structures, `/proc` files, module parameters and
exported symbols.

Reference boards:

| Board | SoC | Role |
|---|---|---|
| AHB80N04R-MH-V3 | NT98331 | 4/8-channel AHD DVR (video capture, PoE PSE) |
| YK_HZXM_NBD80N32RA-KL-V3 | NT98332 | 32-channel NVR (no capture) |

## How these were written

Clean-room: each module's behaviour was worked out from the vendor binary
(register offsets, bit meanings, sequences, the user-space ABI) and written
down; the code here is written from that description against the 5.10 kernel
APIs. No decompiled vendor code is copied. Structure layouts and ioctl
numbers come from the vendor's user space and from the GPL headers of the
Novatek HDAL SDK, since they are the ABI that has to be kept.

Register maps are in [docs/](docs/), one file per area.

## Building

    make KERNELDIR=/path/to/linux-5.10 CROSS_COMPILE=arm-openipc-linux-musleabihf-
    make test     # host unit tests
    make tools    # static exercisers for the character devices

`KERNELDIR` is a built 5.10 tree for NA51103 AArch32
(`na51103_evb_defconfig_release`). Every module is built in one pass (see
`Kbuild`), so the symbols they export to each other resolve.

## Conventions

- One directory per vendor module, building `open_<VendorName>.ko` from a
  `Kbuild`: the vendor's `XmGpio.ko` becomes `open_XmGpio.ko`, `kwrap.ko`
  becomes `open_kwrap.ko`, so a load script changes only the file name.
- `MODULE_LICENSE("GPL")`, SPDX `GPL-2.0` headers, `-Werror`.
- Interfaces exported to other modules are declared in `include/` (our own
  headers): `include/xm/` for the Xiongmai board drivers, `include/kwrap/`
  and friends for the HDAL core.
- Each module directory has a `README.md`: what the vendor module does, its
  device node(s), ioctls with numbers and structures, module parameters,
  `/proc` entries, and what is not implemented.
- Hardware-independent logic (parsers, conversions, protocol state) lives in
  files that also build on the host; `tests/<name>_test.c` includes them.
- `tools/<name>.c` exercises a device's ioctls on the board or in QEMU.

## Modules

| Vendor module | Open module | Status |
|---|---|---|
