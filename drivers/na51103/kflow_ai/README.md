# open_kflow_ai (vendor `hdal/kflow_ai/kflow_ai.ko`, 02.10.2212121): the network flow

`/dev/kflow_ai_net`, through which libvendor_ai (linked into the NVR App)
opens and runs its neural networks, on the CNN / NUE / NUE2 engines of
`open_kdrv_ai`. What a network is and what kflow does to it:
[docs/ai.md](../docs/ai.md).

Load order (`Load_NT98331`): after `open_kdrv_ai`: `insmod open_kflow_ai.ko`
(`kflow_ai_debug=1` logs every ioctl, `=2` its arguments too;
`ll_timeout_ms=5000` a job's list timeout; a CNN chain under qemu-bench's
TCG takes seconds of host time, so the emulated boards load it with 30000).

## Devices

`/dev/kflow_ai_net` and `/dev/kflow_ai_net1` .. `kflow_ai_net17` (class
`kflow_ai_net`, the vendor's 16 networks + 2 minors; the App uses the
first). 16 networks: kdrv_ai's `ai_net_supported_num` default.

## Commands (`'f'`)

Structures and numbers: [include/kflow_ai/kflow_ai_net_abi.h](../include/kflow_ai/kflow_ai_net_abi.h)
(Novatek's GPL `kflow_ai_net.h`, NT9856x SDK kflow 02.11; this build's
memory descriptor has a fourth word, so a map descriptor is 68 bytes).
All fields are fixed-width 32-bit words.

| nr | command | answer |
|---|---|---|
| 1 | `VERS` | `rv` 0 |
| 2 | `GET_VER` | `"02.10.2212121"` into the caller's buffer (libvendor_ai wants major 2, minor 5 or more) |
| 3 | `GET_NUM` | `ai_support_net_max` 16 |
| 4 | `MEM_INFO` | kept (`value[0]`) |
| 10–14 | `NET_RESET/INIT/UNINIT/LOCK/UNLOCK` | init, uninit and reset are for all networks, as the vendor's (the id is not read). `NET_INIT` returns the 16 networks too: libvendor_ai fails its init when that is 0. `NET_UNINIT` and `NET_RESET` close every network (its run dropped, its waiters woken, its memory unmapped) |
| 15 | `REMAP_ADDR` | the network's four buffers mapped; the parameters copied into `kerl_parm` |
| 16 | `UNMAP_ADDR` | the network closed |
| 17 / 18 | `PARS_MODEL` / `UNPARS_MODEL` | the copy made afresh and its addresses made physical (`kflow_ai_net.c`), also when libvendor_ai has mapped them for its process already (docs/ai.md); a model it does not understand is logged and not run |
| 19 / 20 | `INPUT_INIT` / `INPUT_UNINIT` | the run's input buffers into the first layer's program / back out |
| 21 | `UPDATE_PARM` | libvendor_ai changed a layer in `user_parm` (each run: the first layer fitted to its picture): the kernel's copy made afresh, the run's input put back; refused while a run goes on |
| 22, 23, 26–29 | list base / memory offset / online updates | accepted (the App does not use them) |
| 30–32 | `CORE_RESET/INIT/UNINIT` | `CORE_INIT` grants CNN ≤ 2, NUE ≤ 1, NUE2 ≤ 1 (`nue2 << 16 \| cnn << 8 \| nue`); reset and uninit drop the runs (reset also resets the engines) |
| 33–35 | job lists | `NEW_JOBLIST` makes the network's job graph (up to 1024 jobs) |
| 41, 48, 49 | `SET_JOB` | the job's layer (`info`: the user address of its mode-control entry) and engine (`engine_id` 0 CNN, 1 NUE, 2 NUE2, 8 CPU, 9 DSP) |
| 42 | `BIND_JOB` | job -> next job (`info`) |
| 43 | `UNBIND_JOB` | the vendor's sum: `info` source jobs, `info2` dest jobs |
| 38, 40 | `CLR_JOB` | the job and its binds dropped |
| 46, 47 | `LOCK_JOB` / `UNLOCK_JOB` | `wait_ms` 0, -1 for a job outside the list |
| 44 | `PUSH_JOB` | a head job: starts a run (if none goes on) with the job ready; a job whose parents have not ended waits for them (the App's library pushes every job); a job that ended in the run just over, not pulled yet, starts nothing; `wait_ms` -1 for a job not set. Begin / end markers accepted |
| 45 | `PULL_JOB` | `0xf0000004` waits for the run: `info` 0 (HD_ERR_EOL), `job_id` the last job, `rv` 0; a failed run `rv` -3, `info` -1. Markers answer at once |
| 52 / 54 | `WAI_CPU` / `WAI_DSP` | a CPU / DSP layer to run (its job id; a queue for each kind, as the vendor's), or `0xffffffff` once the network closes. The I/O buffer is cleaned and invalidated as the layer is handed out |
| 53 / 55 | `SIG_CPU` / `SIG_DSP` | that layer ran (a job of that kind a worker took in the run going on; others are logged and ignored): the buffer cleaned, its children go on |
| 56, 39 | scheduler settings | accepted |
| 60–65 | debug output | `CMD_OUT_WAI` sleeps until `CMD_OUT_SIG` |
| 66 | `SET_VERSION` | libvendor_ai's own version, kept (shown in `/proc`) |
| 67, 68, 69 | debug info, performance | zeros |
| 80, 90, 91 | DMA abort, FC link list | accepted; no FC command buffer (size 0) |

Commands it does not know are accepted and logged once.

`/proc/kflow_ai_net/info`: the engines, the core, and per network its
memory, parse state, layers, jobs, binds, dest jobs, runs (done / failed),
lists submitted, the last run's time, the engines' busy time.

## Code

- `kflow_ai_state.c`: the set-up answers (host-tested).
- `kflow_ai_net.c`: the model's checks, address patching and the run's
  input (host-tested, also on the stock models).
- `kflow_ai_graph.c`: the job graph and its runs (host-tested).
- `kflow_ai_run.c`: the memory mappings, cache maintenance, the engines'
  jobs (open_kdrv_ai), PULL_JOB and the CPU / DSP waiters.

Tests: `tests/kflow_ai_test.c`; on target `tools/kflow_ai` (a three-layer
network checked against a reference) and `tools/ai_run` (a model file on
an NV12 picture, its time and output tensors).
