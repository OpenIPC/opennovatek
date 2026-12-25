# open_nvt_tse (vendor `hdal/comm/tse/nvt_tse.ko`)

NA51068's TS demuxer engine ("TS MUXER/TS DEMUXER/HWCOPY Engine
Integration", only the demuxer on this chip). Binds `"nvt,nvt_tse"`
(`tse@fe6e0000`, SPI 13, clock `fe6e0000.tse`). No board script loads it
and nothing on the boards calls it. Its data path is tested against
qemu-bench's model of the engine (`hw/misc/nvt-tse.c`, nt98321 / nt98323):
`w demux` below, in `tests/qemu-smoke.sh`.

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
`OUTRELOAD`). As the vendor's, `tse_start` enables the "full" and error
interrupts (continuity, TEI, sync byte, adaptation field control and
length: `INTSTS2..6`) of every filter in use; the ISR records the errors
of the run. A full last block is reported ("the list is full"): the
engine then waits for a block that does not come, and `tse_waitDone`
times out.

## Registers

`tse_logic.h`, from the SDK's `tse_reg.h`.

## /dev/nvt_drv_tse0, /proc/nvt_tse/cmd

The device has no ioctls (as the vendor's). `cmd`: `w dbglevel <0..8>`,
`r dbglevel`, `w reset` (clock off and on), `w reg` (output size
registers read back), `w demux` (three runs through two filters, the
outputs compared byte for byte with the payloads the packets carry, the
totals, last continuity counters and error bits checked: PIDs 0x100 /
0x101 and one no filter takes in one block; six packets in input blocks
of 400 / 500 / 228 bytes, split inside packets, into output blocks of
256 / 200 / the rest; adaptation fields, an adaptation-only packet, and
one packet each with a bad sync byte, TEI, adaptation control 0, an
adaptation field too long and a skipped counter). It prints `tse: demux
test pass` or each mismatch, and fails the write with `EIO`. Reading it
prints the help and the state.

## Parameters

`tse_debug_level` (default 1).
