# open_kflow_ai (vendor `hdal/kflow_ai/kflow_ai.ko`, 02.10.2212121): the network flow ABI, no engines

`/dev/kflow_ai_net`, through which libvendor_ai (linked into the NVR App)
opens and runs its neural networks. Everything a network's set-up needs
is answered as the vendor's module does, so the App's AI set-up
(`XM_IA_Create`) succeeds and the App takes its normal path. **Running a
network needs the CNN / NUE / NUE2 engines, which are not implemented
yet** ([docs/ai.md](../docs/ai.md)): every network pushed is pulled back
failed.

Load order (`Load_NT98331`): after `open_kdrv_ai`: `insmod open_kflow_ai.ko`
(`kflow_ai_debug=1` logs every ioctl).

## Devices

`/dev/kflow_ai_net` and `/dev/kflow_ai_net1` .. `kflow_ai_net17` (class
`kflow_ai_net`, the vendor's 16 networks + 2 minors; the App uses the
first). 16 networks: kdrv_ai's `ai_net_supported_num` default.

## Commands (`'f'`)

Structures and numbers: [include/kflow_ai/kflow_ai_net_abi.h](../include/kflow_ai/kflow_ai_net_abi.h)
(Novatek's GPL `kflow_ai_net.h`, NT9856x SDK kflow 02.11; this build's
memory descriptor has a fourth word, so a map descriptor is 68 bytes).

| nr | command | answer |
|---|---|---|
| 1 | `VERS` | `rv` 0: the model's chip and gentool versions are not checked (no engine runs it) |
| 2 | `GET_VER` | `"02.10.2212121"` into the caller's buffer (libvendor_ai wants major 2, minor 5 or more) |
| 3 | `GET_NUM` | `ai_support_net_max` 16 |
| 4 | `MEM_INFO` | kept (`value[0]`) |
| 10–14 | `NET_RESET/INIT/UNINIT/LOCK/UNLOCK` | init, uninit and reset are for all networks, as the vendor's (the id is not read). `NET_INIT` returns the 16 networks too: libvendor_ai fails its init when that is 0. `NET_UNINIT` and `NET_RESET` clear every network (memory, job list, pushed runs) and stop its CPU / DSP waiters; jobs are refused until `NET_INIT` and a new job list |
| 15–18 | `REMAP_ADDR`, `UNMAP_ADDR`, `PARS_MODEL`, `UNPARS_MODEL` | the network's memory recorded; `kerl_parm` is the caller's parameter block (nothing reads it in the kernel); no link-list patching |
| 19–23, 26–29 | input, parameter, link-list base, memory offset, update | accepted |
| 30–32 | `CORE_RESET/INIT/UNINIT` | `CORE_INIT` grants CNN ≤ 2, NUE ≤ 1, NUE2 ≤ 1 (`nue2 << 16 \| cnn << 8 \| nue`) |
| 33–35 | job lists | recorded |
| 38, 40–43, 46–49 | jobs: clear, set, bind, sum (`UNBIND`), lock | recorded; a job outside the list: `wait_ms` -1, as the vendor |
| 44 | `PUSH_JOB` | starts a run: the jobs pushed until the next pull are one run (libvendor_ai pushes the network's head jobs one by one; begin `0xf0000001` / end `0xf0000002` bracket a batch, each answered by a pull of the same marker) |
| 45 | `PULL_JOB` | `0xf0000004` waits for a pushed network and returns it **failed**: `rv` -3, `info` -1 (`HD_ERR_FAIL`), `job_id` its first job: the vendor's answer when its engines fail a network ("PULL_JOB fail!") |
| 52 / 54 | `WAI_CPU` / `WAI_DSP` | the library's CPU / DSP threads sleep until the network or core closes, then get `job_id` `0xffffffff` (stopped) and leave: no layer is ever handed out |
| 53 / 55 | `SIG_CPU` / `SIG_DSP` | nothing to finish |
| 56, 39 | scheduler settings | accepted |
| 60–65 | debug output | `CMD_OUT_WAI` sleeps until `CMD_OUT_SIG` |
| 66 | `SET_VERSION` | libvendor_ai's own version, kept (shown in `/proc`) |
| 67, 68, 69 | debug info, performance | zeros |
| 80, 90, 91 | DMA abort, FC link list | accepted; no FC command buffer (size 0) |

Commands it does not know are accepted and logged once.

`/proc/kflow_ai_net/info`: the core's engines, whether the networks are
initialised, each network's state (mapped, parsed, job list, jobs set, binds, networks run and failed), the
model's address, and the calls per command.

The bookkeeping (`kflow_ai_state.c`) is host-tested in
`tests/kflow_ai_test.c`, with the ioctl numbers and sizes the App encodes.
