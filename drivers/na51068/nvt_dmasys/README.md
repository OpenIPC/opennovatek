# open_nvt_dmasys (vendor `hdal/comm/nvt_dmasys/nvt_dmasys.ko`, NA51068)

`memcpy` and `memset` on physical memory by DMA, for kernel modules
(`nvtmem_dma_memcpy`, `nvtmem_dma_memset`) and, through `/dev/dma_util`,
for user space. The interface is the same as NA51103's
([../../na51103/nvt_dmasys/README.md](../../na51103/nvt_dmasys/README.md),
[include/comm/nvt_dmasys.h](../../na51103/include/comm/nvt_dmasys.h)); the
splitting into pieces of at most 32 MiB is NA51103's `dmasys_logic.h`.

What NA51068 does differently:

- **Engine.** NA51068 has no HWCOPY block. The vendor module, and this
  one, take a channel of the FTDMAC030 (`dma030@fca00000`) from the
  kernel's dmaengine driver (`ftdmac030_chan_filter`, any channel the
  tree's `nvt,dma-channel-mask` leaves free) and issue memcpy/memset
  descriptors on it, waiting for each piece (5 s timeout). The driver
  only takes descriptors acked when prepared (`DMA_CTRL_ACK`).
- **DDR map.** `vg_boot.sh` loads this module before `nvtmem`, so the DDR
  table comes from the device tree, as the vendor does: node
  `ddr_chip_mapping`, property `mapping` = `<ddr_id chip_id start size>`
  per DDR (`<0 0 0 0x10000000>` on AHB80N04R-MH, `<0 0 0 0x20000000>` on
  the NT98323 boards). Without it, one DDR (id 0) of unknown size, as the
  vendor's default table. `/dev/dma_util` ranges are checked against it.
  Logic: [dmasys_map.h](dmasys_map.h), tested by
  [tests/nvt_dmasys_map_test.c](../tests/nvt_dmasys_map_test.c).

Load first after `open_kwrap` (vendor order). No parameters, no `/proc`.

In QEMU, `tools/dma_util test 0x0a000000 0x10000` and `set` (memset and
memcpy in the hdal "media" area, checked through `/dev/mem`) pass on
qemu-bench's FTDMAC030 model.
