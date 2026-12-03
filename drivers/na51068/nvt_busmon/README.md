# open_nvt_busmon (vendor `hdal/comm/busmon/nvt_busmon.ko`)

A bus-monitor debug driver. Binds `"nvt,nvt_busmon"` (`busmon@fe000000`,
0x100 bytes of the clock generator), creates `/dev/nvt_busmon0` (no
ioctls) and `/proc/busmon/{cmd,help}`. No board loads it.

| `cmd` | |
|---|---|
| `w apbstart` | start APB/AHB access recording: CG `0x10` bit 9 |
| `w axidebug` | start AXI debug counting: CG `0x10` bit 8 |
| `r apbparse` | log the recorded APB0/APB1 (`0x40` low/high half) and AHB0/AHB1 (`0x44`) addresses |
| `r axiparse` | log the AXI controllers' counters (window `0xFE700400`) |

Differences: the vendor names the recorded addresses and the AXI ports
from tables of its own and formats per-controller counter tables; this one
logs the raw addresses and a hex dump of the counter window. The window is
the clock driver's, so it is mapped, not requested. Parameter
`busmon_debug_level`.
