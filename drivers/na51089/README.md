# NA51089 (NT98560, NT98561, NT98562, NT98566): open kernel modules

Open replacements for the prebuilt HDAL kernel modules of the NT9856x
cameras, built for OpenIPC's Linux 4.19.91 (OpenIPC/linux
`novatek-nt9856x`). They keep the interfaces the HDAL library and the
remaining prebuilt modules use: exported symbols, structure layouts,
device names and ioctl numbers.

| Module | Replaces | |
|---|---|---|
| [kwrap](kwrap/) | `hdal/kwrap.ko` 1.00.003 | VOS kernel wrapper |

## Sharing code with NA51103

As on NA51068 ([../na51068/README.md](../na51068/README.md)): the sources
stay in `../na51103/<module>/` and are compiled here through one-line
wrappers. `chip.mk` puts `include/` before `../na51103/include/`,
force-includes [../common/kcompat](../common/kcompat/README.md) for the
4.19 kernel and defines `CHIP_NA51089`. The 4.19 kernel's own interfaces
under NA51103's header names are in `include/linux/soc/nvt/`.

## Building

    make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-

`KERNELDIR` is a built kernel tree, for example the firmware's
`output/build/linux-custom` after an `nt98562` or `nt98566` build.
