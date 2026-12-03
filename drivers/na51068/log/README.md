# open_log (vendor `hdal/comm/util/log.ko`, NA51068)

`printm`/`damnit`, `/dev/log_vg`, `/proc/videograph`, `/proc/hdal`, the
fd/name registry and the vg_* helpers for the HDAL modules. The NA51068
vendor module (v2.7) has the same 61 exports and parameters (`log_ksize`,
`crash_notify`, `mode`, `feature`) as NA51103's, so this is NA51103's
open_log ([../../na51103/log/](../../na51103/log/)) compiled unchanged
through wrappers.

On NA51068 the DDR map and the DMA copies it uses come from modules, not the
kernel: `nvtmem_get_ddrinfo()` from `open_nvtmem`, `nvtmem_dma_memcpy/memset`
from `open_nvt_dmasys` (the vendor's dependencies too: `nvt_dmasys, kwrap,
nvtmem`). Load it after those, as `vg_boot.sh` does:

    insmod log.ko log_ksize=64 crash_notify=/mnt/mtd/crash.sh   # 256 in NVR mode, 2048 on NBD80N32RA-KL
    echo /var > /proc/videograph/dumplog
