# The AI engines (kdrv_ai, kflow_ai): not replaced

The vendor's `hdal/kdrv_ai/kdrv_ai.ko` and `hdal/kflow_ai/kflow_ai.ko`
drive Novatek's neural-network accelerators. There is no open replacement
here, and no stub either; this page records why, and what is known.

## The hardware

From the boards' device tree (`ai@f0420000`, `"nvt,kdrv_ai"`), in
kdrv_ai's order:

| Engine | Window | Size | SPI | Clock |
|---|---|---|---|---|
| NUE | `0xF0420000` | 0x240 | 72 | 600 MHz |
| NUE2 | `0xF0430000` | 0x174 | 73 | 600 MHz |
| CNN | `0xF0400000` | 0x280 | 75 | 600 MHz |

NUE is the "neural" unit (fully connected, pooling, ROI pooling, SVM,
softmax, reorg, permute), NUE2 the preprocessing unit (scaling, colour
conversion, mean subtraction), CNN the convolution engine. All three run
**link lists**: chains of register-update commands in DRAM that the engine
fetches and executes itself (kdrv_ai's `cnn_ll_*`, `nue_ll_*`,
`nue2_ll_*`: `upd`, `nextupd`, `nextll`, `null` command words). The kernel
writes a list's base address and starts the engine; the lists themselves
are part of the compiled network.

## Who builds what

- The networks are compiled offline by Novatek's closed model toolchain
  into a binary model whose bulk is those link lists plus weights.
- User space (`libvendor_ai` linked into `App`) loads the model, maps its
  memory, and hands nets, input buffers and jobs to `kflow_ai` through
  `/dev/kflow_ai_net` (`VENDOR_AIS_FLOW_IOC_*`: `MEM_INFO`, `GET_NUM`,
  `NET_INIT`, `NET_RESET`, `NET_LOCK`, `REMAP_ADDR`, ...).
- `kflow_ai` parses the net, patches the link lists' addresses for the
  memory it was given, schedules the layers over the engines and the CPU
  and DSP callbacks, and calls `kdrv_ai` (`kdrv_ai_open/set/trigger/
  waitdone`, 12 of its 154 exports).
- `kdrv_ai` owns the engines (`/dev/nvt_ai_module0` for its debug
  ioctls, and its own /proc entries), resets and clocks them, starts link
  lists and fields the interrupts.

## Why there is no replacement

1. **The part that matters is binary-only everywhere.** The Novatek SDKs
   here ship the AI drivers' Linux glue as source (NT9856x v1.01.007
   `vendor/ai/drivers/k_driver/source/kdrv_ai/{ai_main,ai_drv,ai_ioctl,
   ai_proc}.c`, `vendor/ai2/drivers/k_flow/source/kflow_ai_net/linux/
   {kflow_ai_net_ioctl,kflow_ai_net_proc,kflow_ai_net_platform}.c`; the
   same split in NS02501's `vendor/ai3`), but the engine libraries
   (`cnn_lib`, `cnn_ll_cmd`, `nue_lib`, `nue2_lib`, `kdrv_ai_api`,
   `kdrv_ai_int`, `ai_lib`) and the whole net flow (`kflow_ai_core`,
   `kflow_ai_core_tsk`, `kflow_ai_core_callback`, `kflow_ai_net_flow`,
   `kflow_ai_net_queue`) are prebuilt `.o` files. The glue is a thin
   ioctl switch into those objects.
2. **The command stream has no specification.** The register headers that
   are in the SDK (`cnn_reg.h`, `nue_reg.h`, `nue2_reg.h`, for the
   NT9852x/NT9856x generation; NUE's ends at 0x23C, matching this chip's
   0x240 window, CNN's and NUE2's do not match this chip's sizes) name
   registers, not what a network needs written into them. The link lists
   come out of the closed compiler, and `kflow_ai` rewrites them in ways
   only its object code documents.
3. **The ABI moves with every build.** `libvendor_ai` checks component
   versions (`vendor_ais_check_component_ver`) and the structures behind
   the ioctls change between versions. The two reference boards already
   differ: kdrv_ai 01.04.2212210 on both, but kflow_ai 02.10.2212121 on
   AHB80N04R-MH-V3 and 02.05.2203180 on NBD80N32RA-KL-V3 (with different
   exports: `kflow_ai_cpu_cb2/cb3`, `*_uninit_cb_path` only in 02.10).
   The SDK sources are 01.16 / 02.11, a third pair.

Re-deriving the flow layer and the link-list patching from the vendor
binaries would mean reconstructing several hundred KB of object code with
no spec to check it against and no engine model to run it on (qemu-bench
has no NA51103 AI engine), only to serve two incompatible user-space
versions. That is out of proportion to the feature (person/vehicle
detection in `App`).

## Why not a stub

A "loadable shell" (the device nodes and exports, every ioctl failing)
buys nothing:

- No other module imports from kdrv_ai or kflow_ai except kflow_ai from
  kdrv_ai, and the vendor kflow_ai is a 4.19 build that 5.10 refuses.
- `App` already has a path for a missing device: `libvendor_ai` opens
  `/dev/kflow_ai_net` first and on failure logs "open tmp %s for ioctl
  failed, please insert kflow_ai_net.ko first!" (the vendor's own message
  for this case, in `App`'s strings). A stub that opens would only move
  the failure deeper into its init, past that check. (Not verified on a
  board: whether `App` then carries on with AI off.)
- The vendor load scripts' `insmod` of the missing files fails without
  stopping the script.

So the boards run without AI: the AI features in `App` are expected to
report an error at start-up and stay off. The open drivers' load order simply leaves these
two out.

### What the AHB80N04R-MH-V3 `App` does without them (qemu)

Run in qemu-bench with the open modules, the App gets
to its intelligent-analysis set-up in `CAlarm::Start()` and fails as any
board without kdrv_ai would: `libvendor_ai` cannot open
`/dev/nvt_ai_module0`, then checks the component version it could not
read (`kdrv version(0x20015), check_ver(0x10002)`), `xmnn_reset()` fails
(`nt32x_reset` -10) and `XM_IA_Create()` fails for the target and face
detectors (`TdCreated` / `FdrCreated`, xmimp_comm.c). Their caller ignores
both results and starts the detectors' worker threads anyway. What follows
is not stable: in two runs of three the face detector's NN wrapper called
`nt32x_destroy` twice after its second `nt32x_init`, and the main thread
never left `CAlarm::Start()` (spinning in uClibc's malloc code, later
blocked on a futex, its resident size frozen); with less Linux memory one
run died of an uncaught `std::bad_alloc` (SIGABRT, `operator new(0xec30)`)
there, an older one of SIGSEGV. When the main thread stops there the GUI
never starts, and the App's own health check (`CMagicBox::onWatch`, a
40 s thread check before each keep-alive it asks XmServices_Mgr for)
stops the watchdog keep-alives (every 25 s or so while the App is
healthy), so the board resets once the watchdog's 80 s run out. In the run that
got past it the GUI came up with live view. None of this path touches the
open modules; it is the App's handling of a missing NPU driver, the same
on a board running OpenIPC without kdrv_ai.

## What a future replacement would need

- The NA51103 engines in a model (window layout above, link-list fetch,
  completion interrupts), or a board to trace on.
- The `VENDOR_AIS_FLOW_IOC_*` structures for the exact kflow_ai version
  the target `App` was linked with (the SDK's `kflow_ai_net_ioctl.c`
  shows the shape, not this build's layout).
- The link-list patching rules (address relocation of each command), to
  be worked out from `kflow_ai`'s `nvt_ai_map_ai_ll_addr`,
  `nvt_ai_set_nextll_addr_cmd`, `nvt_ai_ll_nextupd_cmd` and friends.
