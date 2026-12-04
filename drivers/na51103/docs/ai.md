# The AI engines (kdrv_ai, kflow_ai): the ABI layer, no engines yet

The vendor's `hdal/kdrv_ai/kdrv_ai.ko` and `hdal/kflow_ai/kflow_ai.ko`
drive Novatek's neural-network accelerators. `open_kdrv_ai` and
`open_kflow_ai` replace them **as far as user space sees them**: the
device nodes, the version checks and every call libvendor_ai makes to
open, set up and run a network ([kdrv_ai/README.md](../kdrv_ai/README.md),
[kflow_ai/README.md](../kflow_ai/README.md)). **The NPU engines are not
implemented yet**: no network is executed, and every network the App
runs is reported failed in the vendor's own way (PULL_JOB info -1,
HD_ERR_FAIL; libvendor_ai logs "vendor_ais_pull_net() ... wait job
fail=-19" and the App carries on). This page records the hardware, the
ABI, what the App does with it, and what the engine side still needs.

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

## Why the engines are not implemented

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

What can be done without any of that is the layer the App talks to, and
that is what the open modules are.

## The ABI layer

Without any AI driver the App's set-up failed ("Open kdrv_ai fail!",
`XM_IA_Create` failing for the target and face detectors) and then went
wrong in the App itself (below). So the user-space side is replaced:

- `/dev/nvt_ai_module0` answers the version ioctl (`'M'` 35) with the
  vendor's `01.04.2212210`. libvendor_ai parses `major.minor` as hex and
  wants kdrv_ai 1.≥2 and kflow_ai 2.≥5.
- `/dev/kflow_ai_net` answers the `'f'` commands of kflow_ai 02.10 with
  the structures of Novatek's GPL `kflow_ai_net.h` (NT9856x SDK, 02.11;
  the sizes the App encodes match, with a 4-word memory descriptor). The
  set-up is answered as the vendor's module does (`NET_INIT` reports the
  16 networks of kdrv_ai's `ai_net_supported_num`, which libvendor_ai
  checks; `CORE_INIT` grants CNN 2, NUE 1, NUE2 1; jobs and job lists are
  recorded), so `XM_IA_Init` and both detectors' `XM_IA_Create` succeed
  ("XM_IA_Init() done", "CNNMemory: 4572704 bulk 0 mmz 4572704").
- Running: a network pushed (`PUSH_JOB` begin, jobs, end) is pulled back
  failed (`PULL_JOB` `rv` -3, `info` -1, its first job), the vendor's
  answer when its engines fail a network. libvendor_ai turns that into
  -19 for `nt32x_run`, the App's detector logs it and takes the next
  picture.
- The library's CPU and DSP layer threads (`WAI_CPU` / `WAI_DSP`) sleep:
  no layer is ever handed out to them. They are released, with the
  vendor's "stopped" job id, when the network or the core closes.
  (Answering those immediately, as an early version did, set them
  spinning: 17000 calls in ten minutes.)

### What the AHB80N04R-MH-V3 `App` did without them (qemu)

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

### With the ABI layer (qemu)

The App's AI set-up succeeds ("XM_IA_Init() done", the person, face and
face-blur models loaded, "CNNMemory" allotted) and it takes its normal
path: `nt32x_destroy` is no longer reached at start-up, `CGUI::Start()`
follows and channel 0 comes up live. The person detector then runs one
network per picture; each is pulled back failed, libvendor_ai logs
"vendor_ais_pull_net() proc_id(0) wait job fail=-19" / "net pull
fail=-19", and the detector takes the next picture (625 networks in an
18-minute run, all failed, none pending; the App never exited).

In qemu the App's start-up is close to the watchdog's limit: the
keep-alives come from XmServices_Mgr only while the App's own check
passes, the timeout is 60 s (the App's request for 600 s is beyond the
driver's 178 s maximum and refused, by the stock 4.19 kernel too: its
nvt_ivot_wdt sets max_timeout 178 and no max_hw_heartbeat_ms, so the
watchdog core turns 600 down there as well; NA51068's driver stops at
89 s). The longest gap between
keep-alives was 26 s in one run and 50 s in another whose host briefly
ran at four times its core count; a guest starved longer than that
misses the 60 s and is reset. That is the emulator's timing (TCG
threads competing for the host), not the AI path.

## NA51068 boards

The NA51068 boards here (AHB80N16T-LM-V2, NBD80N32RA-KL, AHB80N04R-MH)
load no AI modules and their `Sofia` links neither libvendor_ai nor
anything that opens `/dev/kflow_ai_net`, so this ABI does not apply to
them and the modules are not built there.

## What the engines still need

- The NA51103 engines in a model (window layout above, link-list fetch,
  completion interrupts), or a board to trace on.
- A check of the ABI against the other App builds. The layer answers as
  kflow_ai 02.10 (AHB80N04R-MH-V3's); NBD80N32RA-KL-V3's App was linked
  against 02.05.2203180, which the version check also accepts, but its
  structures have not been compared.
- The work behind `PULL_JOB`: patching the network's link lists for the
  memory it was mapped at, scheduling the layers over the engines and
  the library's CPU / DSP threads (`WAI_CPU` / `SIG_CPU`), and reporting
  a network done instead of failed.
- The link-list patching rules (address relocation of each command), to
  be worked out from `kflow_ai`'s `nvt_ai_map_ai_ll_addr`,
  `nvt_ai_set_nextll_addr_cmd`, `nvt_ai_ll_nextupd_cmd` and friends.
