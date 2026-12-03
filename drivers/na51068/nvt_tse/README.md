# open_nvt_tse (vendor `hdal/comm/tse/nvt_tse.ko`)

NA51068's TS demuxer engine ("TS MUXER/TS DEMUXER/HWCOPY Engine
Integration", only the demuxer on this chip). Binds `"nvt,nvt_tse"`
(`tse@fe6e0000`, SPI 13, clock `fe6e0000.tse`). No board script loads it
and nothing on the boards calls it; **qemu-bench does not model the engine,
so its data path is untested**.

## Exports (`include/comm/tse.h`)

`tse_open` (exclusive; clock at the configured rate), `tse_close`,
`tse_isOpened`, `tse_setConfig` / `tse_getConfig` (`TSE_CFG_ID_FREQ`
240/300/320 MHz, sync byte, adaptation flag, 32 PID filters with enable,
PID, continuity mode/value/last value, the input list and one output list
per filter, the output totals), `tse_start(wait, TSE_MODE_TSDEMUX)` and
`tse_waitDone`. Buffer lists are `TSDE_BUF_INFO` chains of kernel virtual
addresses: word-aligned blocks, the input a whole number of 188-byte
packets. Multi-block lists are fed from the interrupt (input end: next
input block with `INPUT_RELOAD`; output full: next output block with
`OUTRELOAD`).

## Registers

`tse_logic.h`, from the SDK's `tse_reg.h`.

## /dev/nvt_drv_tse0, /proc/nvt_tse/cmd

The device has no ioctls (as the vendor's). `cmd`: `w dbglevel <0..8>`,
`r dbglevel`, `w reset` (clock off and on), `w reg` (output size
registers read back), `w demux` (8 packets, 4 of them on PID 0x100, through
filter 0). Reading it prints the help and the state.

## Parameters

`tse_debug_level` (default 1).
