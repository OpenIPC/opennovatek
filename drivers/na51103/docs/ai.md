# The AI engines (kdrv_ai, kflow_ai)

The vendor's `hdal/kdrv_ai/kdrv_ai.ko` (01.04.2212210) and
`hdal/kflow_ai/kflow_ai.ko` (02.10.2212121 on AHB80N04R-MH-V3, 02.05 on
NBD80N32RA-KL-V3) drive Novatek's neural-network accelerators.
`open_kdrv_ai` and `open_kflow_ai` replace them: the App's `libvendor_ai`
(statically linked) opens its networks through `/dev/kflow_ai_net`, the
open modules run them on the CNN, NUE and NUE2 engines and hand the
results back ([kdrv_ai/README.md](../kdrv_ai/README.md),
[kflow_ai/README.md](../kflow_ai/README.md)).

Which userspace uses them: only the AHB80N04R-MH-V3's App (person and
face detection on its analogue channels). The NBD80N32RA-KL-V3 loads both
modules but its App links no libvendor_ai (no `XM_IA_*`, no model files):
an NVR's human detection comes from the IP camera. The AArch64
NBD80N36RA-KL-V3 likewise loads its 64-bit kflow_ai (02.14) and never
opens it.

## The engines

From the boards' device tree (`ai@f0420000`, `"nvt,kdrv_ai"`), in
kdrv_ai's order:

| Engine | Window | Size | SPI | Clock (tree name) | SRAM id |
|---|---|---|---|---|---|
| NUE | `0xF0420000` | 0x240 | 72 | `f0420000.ai`, 600 MHz | 14 |
| NUE2 | `0xF0430000` | 0x174 | 73 | `f0430000.ai`, 600 MHz | 15 |
| CNN | `0xF0400000` | 0x280 | 75 | `f0400000.ai`, 600 MHz | 13 |

CNN is the convolution engine (convolution, BN / bias, activation,
pooling, element-wise, deconvolution and scale-up), NUE the "neural"
unit (fully connected / SVM, ROI pooling, softmax, reorg, permute), NUE2
the preprocessing unit (YUV to RGB, scaling, mean subtraction, padding).

### Which generation

Worked out from the vendor module's register accesses (its `cnn_*`,
`nue_*`, `nue2_*` setters, not stripped) against the GPL kdrv_ai sources
of the sibling SDKs:

- **CNN** is NA51089's (`cnn_reg.h` of the NT9856x SDK, the rtos tree's
  `vendor/ai/drivers/k_driver/source/kdrv_ai/cnn`): the same datapath
  registers 0x004..0x0D4, list address 0x040, list base 0x204, terminate
  0x1F8, control 0x000 (bit 0 reset, 1 start, 28 list fire), interrupt
  enable / status 0x008 / 0x00C. NA51103 adds address bits 35:32 for each
  DMA address (0x240 SAI0, 0x244 SAI4, 0x248 SAI5, 0x24C SAI6, 0x250 SAI7,
  0x254 SAILL, 0x258 SAO0, 0x25C SAO1, 0x260 list base), moves DMA disable
  / idle to 0x214 (bit 0 / bit 16), and has a 12-bit leaky slope and a few
  new mode bits (0x004: 7 batch, 15 relu value mode, 21..22 FCD
  quantisation, 23..24 bias mode).
- **NUE** is NA51089's (`nue_reg.h`, ending at 0x23C): enable / status
  0x038 / 0x03C, list 0x024, base 0x1CC, terminate 0x1C8, idle 0x1AC bit 15.
- **NUE2** is the NT98533 / NT98690 generation (`nue2_eng_int_reg.h` of
  the NS02501 SDK, ending at 0x170): 13-bit sizes, the mean scale-shift at
  0x07C and 0x168..0x170, enable / status 0x03C / 0x040, list 0x014, base
  0x09C, terminate 0x094, idle 0x0F0 bit 31.

All three run **link lists**: 64-bit commands in DRAM that the engine
fetches itself (`include/kdrv_ai/kdrv_ai_ll.h`):

    update   8 << 60 | byte enables << 44 | register << 32 | value
    next ll  2 << 60 | address << 8 | table index   (job set up: run it, go on there)
    next upd 4 << 60 | address << 8                 (go on reading there)
    null     table index                             (the last job: the list ends)

The list's end raises status bit 8 (list end), a command the engine does
not know bit 9 (list error).

## The networks

The App's models (`/usr/res/*_ntnpu.bin`: `pd_pbc_d1` the person detector,
`fd_pag_w8_640x360` the face detector, `face_blur_angela_w8`) are
Novatek's compiled format (`NN_GEN_MODEL_HEAD` / `NN_GEN_MODE_CTRL` of the
GPL `nn_net.h`, `CNN_FMT_V4`): a 44-byte head, a 92-byte mode-control
entry per layer (or stripe of one), the input / output tables (`NN_DATA`
records), the layer id lists, and for every layer a `KDRV_AI_LL_HEAD`
(mode, program offset, size, engine) and its link-list program; then the
weights. Every layer of these three is a link-list layer: NUE2
preprocessing first, then CNN convolution / deconvolution / depthwise /
element-wise / scale-up (and NUE SVM in the face blur). Addresses in the
programs are tagged: `0x2xxxxxxx` is an offset in the weights,
`0x4xxxxxxx` one in the I/O buffer; the first layer's input addresses are
0.

### What kflow does with one

As the vendor's kflow_ai 02.10 does it (learnt from its behaviour and from
the App's own calls, written fresh: `kflow_ai/kflow_ai_net.c`):

1. `REMAP_ADDR`: libvendor_ai hands in four contiguous HDAL buffers, the
   parameters (`user_parm`), the weights (`user_model`), the I/O buffer
   (`user_buff`) and a second parameter-sized one (`kerl_parm`). kflow
   copies the parameters into `kerl_parm`: the engines run the copy.
2. `PARS_MODEL`: in the copy, every tagged address becomes physical: the
   I/O tables (once per layer, the stripes share them), each program's
   address commands (the first 7 of a CNN program -- SAI0, SAI7, SAO0,
   SAO1, SAI4, SAI5, SAI6 -- 8 of a NUE one, 6 of a NUE2 one), and the
   programs' next-ll commands (offsets in the parameters). Depthwise and
   correlation layers are multi-list programs: a block of address
   commands after each next ll.
3. `INPUT_INIT` (each run): the input buffers' physical addresses are
   added to the first layer's input address commands (NUE2 SAI0..2: Y,
   UV); `INPUT_UNINIT` takes them back out.
4. The job graph: `SET_JOB` names a job's layer (its `info` is the user
   address of the layer's mode-control entry) and engine (0 CNN, 1 NUE,
   2 NUE2, 8 CPU, 9 DSP), `BIND_JOB` a job's next job.
5. A run: `PUSH_JOB` of the head jobs; each job whose parents have all
   ended is queued on its engine (open_kdrv_ai: a FIFO an engine, one list
   at a time, list end -> the next); `PULL_JOB` (0xf0000004) returns once
   every job without children has ended -- `info` 0, `job_id` the last
   job -- or, at the first failure (a broken list, a list past its
   timeout), `rv` -3 / `info` -1. CPU / DSP layers go to libvendor_ai's
   `WAI_CPU` / `SIG_CPU` threads (the App's models have none).

The I/O buffer's cache lines are cleaned and invalidated before a run and
invalidated after it; the copy is cleaned after every patch.

### The App's libvendor_ai (02.05)

The AHB80N04R-MH-V3 App's libvendor_ai does much of that itself, in
`user_parm`, before `REMAP_ADDR`: the mode-control entries' table
pointers and the LL heads' program addresses become its virtual
addresses, the tagged addresses of each program's first block and of the
I/O tables physical ones (later blocks of a multi-list program keep their
tags), and every run of same-engine layers is chained: the last command
of each program, a null in the file, becomes a next ll to the next
layer's program in `user_parm` (physical). So it sets only one job per
chain -- the person detector runs as two jobs, NUE2 preprocessing (layer
0) then one CNN list through layers 1..74; the face detector also two,
the face blur six -- bound one after the other.

Before each run it also refits the first layer to its picture in
`user_parm` (a 640x352 NV21 frame its VPE made: input size, line
offsets, no scaling, NUE2 YUV mode 1) and announces that with
`UPDATE_PARM` (21, layer 0) after `INPUT_INIT`; it does not call
`INPUT_UNINIT` between runs.

open_kflow_ai turns such a copy back into the file's form
(`kai_net_unmap`: its addresses in `user_parm` become offsets again, its
own values in the first layer's input commands 0) and then treats it as
above, so the chains end up inside `kerl_parm`; `UPDATE_PARM` makes the
copy afresh (not while a run goes on) and puts the run's input back in.
`/proc/kflow_ai_net/info` marks such a network "mapped by the user
library".

## Checks

- Host: `tests/kflow_ai_test.c` -- the ABI numbers and sizes, the list
  format, a synthetic model's patching (two-stripe layer, a multi-list
  layer, input in and out), the job graph's runs (fan-out / fan-in, two
  heads, failure, abort); with `KAI_MODELS=dir` every stock model checks
  and patches with all address commands inside the net's memory.
- qemu-bench (`nt98331` / `nt98332`, the NA51103 AI engines of branch
  `novatek-npu`; `-nic none`):
  - `tools/kflow_ai` runs a three-layer network (NUE2 preprocessing, a 3x3
    and a 1x1 convolution) through `/dev/kflow_ai_net` and checks every
    output byte against its own reference; a broken list fails the run
    and the next run works. Its NUE2 reference is now the silicon's
    ([NUE2 on silicon](#nue2-on-silicon)); qemu-bench's NUE2 model
    (scaling worked out from the sizes, corner-to-corner bilinear, an
    8-bit matrix, outputs B, G, R) differs, so under qemu-bench the NUE2
    check and the two convolutions after it fail until the model follows
    the measured rules;
  - `tools/ai_run` runs a model file on an NV12 picture: the stock person
    detector (75 layers, 200 CNN lists, 3.2 GMAC) takes about 1 s of host
    time a picture under TCG, the face detector about 0.55 s; their output
    tensors are byte-identical to a numpy implementation of the same
    engine rules (the bit-exact CNN rules measured on NA51089 silicon).
- The stock AHB80N04R-MH-V3 App on qemu-bench (all open modules; a
  1920x1080 scene on its cameras, `nvt-vcap316` `picture=`): its
  libvendor_ai opens the three networks, every run completes (one hour:
  about 200 runs of each, no failed PULL_JOB, no list error or timeout),
  and the App acts on what they find: with people in the scene it runs
  the face detector and the face blur on them and shows the faces it
  captured in its "smart capture" panel; with an empty scene it runs the
  person detector only; with the two scenes alternating, the face blur
  runs in the people periods only. The person detector's output in the
  App's I/O buffer marks the people where they stand. One run lasts
  about 7 s of host time under TCG with the App's other work (4.5 s the
  face detector, 0.6 s the face blur).

## nvtnpu-models networks on silicon

[OpenIPC/nvtnpu-models](https://github.com/OpenIPC/nvtnpu-models) compiles
ONNX networks into `.nvtm` files: a CNN link-list program, its weights and
the tensors' places in one memory area (the arena), with relocations
against the arena's address (its `FORMAT.md`). `tools/nvtm_run` runs one
through `/dev/nvt_ai_module0`'s user link-list commands
([kdrv_ai/README.md](../kdrv_ai/README.md)):

    nvtm_run MODEL PHYS [INPUT [RUNS [OUTDIR]]]

It builds the arena at physical address `PHYS` (memory nothing else uses,
4 KiB aligned) through `/dev/mem`, puts `INPUT` (the input tensor's raw
bytes) in, runs the program `RUNS` times with each run's time, and writes
every output tensor to `OUTDIR/<name>.bin` (int16, little endian, as
nvtnpu-models' simulator `nvtc/sim.py` writes them).

Checked on an NT98332 board (AArch64 kernel, open modules): the release
`yolov8n.nvtm` (640x384) on two COCO pictures gives all six output tensors
byte-identical to the simulator's, from the 64-bit and the 32-bit
`nvtm_run`, the same on every run, 15.26 ms an inference (the CNN on
PLL8, 600 MHz); single-convolution networks (3x3 stride 1 and 2, with and
without leaky ReLU) match too. The stock face detector through
`/dev/kflow_ai_net` (`tools/ai_run`) gives the same output on every run.
All of this needs the CNN's shared SRAM switched to the CNN
(`cnn_shared_sram` on `cnn_sram_cnn`, done by open_kdrv_ai at load):
on `cnn_sram_cpu`, where the kernel leaves it, every list still ends
normally but the outputs are wrong and change from run to run.

## NUE2 on silicon

Measured on an NT98332 with `tools/nue2_run` (one NUE2 list through the
user link-list commands; random NV12 pictures from 32x16 to 1920x1080,
scaled down, up and mixed): the rules below reproduce every output byte
(about five million).

- **Order.** YUV to RGB at the input's size, each chroma sample for its
  2x2 pixels (no chroma interpolation); then each of R, G, B scaled; then
  the mean off. Outputs 0, 1, 2 are R, G, B (the stock models' means
  agree: 123, 116, 103). `0x004` bit 21 (YUV mode 1) reads NV21.
- **Matrix**, with u = U - 128 and v = V - 128 (signed), each of R, G, B
  clamped to 0..255:
  R = Y + ((12u + 5733v + 2048) >> 12),
  G = Y + ((-1409u - 2938v + 2048) >> 12),
  B = Y + ((7259u - 26v + 2048) >> 12).
- **Scaling**, rows first (each row pass rounded to 8 bits), then
  columns. Per axis the step is ((in - 1) << 16) / (out - 1); output o
  takes p = o x step, i0 = p >> 16, i1 = min(i0 + 1, in - 1), w = (p &
  0xFFFF) >> 8, and is (A x (256 - w) + B x w + 128) >> 8 -- except at w =
  128, where it is s >> 1 with its low bit cleared when s = A + B is odd.
- **Registers.** The engine does not work the rate out from the sizes:
  `0x048` holds the down rate (the step's integer part less one; columns
  bits 6..0, rows 14..8) and `0x04C` the step's 16-bit fraction (columns
  15..0, rows 31..16), as the vendor's `vendor_ais_update_1st_layer_parm`
  computes them. An upscale (output larger than input on an axis) sets
  that axis's scale-mode bit in `0x004` (24 columns, 25 rows) with a down
  rate of 0; without it the list never ends (the driver's timeout resets
  the engine). `0x060` holds the means for outputs 0, 1, 2; with `0x004`
  bit 1 they are subtracted, bit 14 makes the output signed (clamped to
  -128..127, else 0..255).
- **Speed.** 1920x1080 to 640x384 takes 3.6 ms of the engine, 704x576 to
  640x384 0.75 ms; NUE2 runs beside the CNN, so a picture can be prepared
  while the previous one's network runs.

`tools/nue2_run PHYS IW IH OW OH IN OUT [-m R,G,B] [-s] [-21]` does this
for a picture (the rates worked out as above) and writes the three
planes; `tools/kflow_ai`'s reference implements the same rules.

## What is not covered

- Under emulation the engines' arithmetic is the NA51089 CNN as measured
  on that die. On NA51103 silicon the CNN was checked with
  nvtnpu-models networks (below), not with the stock models; NUE2 was
  measured there ([NUE2 on silicon](#nue2-on-silicon)); NUE was not (no
  test network or model run here uses it).
- The App raised no "HumanDetect" alarm (NetIP alarm subscription) under
  emulation. What raises one (from the App's code): its alarm thread
  (every 200 ms) sets a channel's HumanDetect when
  `Detect.HumanDetectionDVR` is enabled there (the default) and the
  channel has motion (the capture's motion detection, the same status
  as the MotionDetect alarm) while the person detector reports a person
  inside the channel's region grid. qemu-bench's capture model on the
  branch the App ran on reports motion only for its test square, and the
  App raised no motion alarm either; the newer capture model that sees
  the scene change did not get the App to its detectors in the time the
  runs had.
- The App hands NUE2 its pictures as NV21 (YUV mode 1), and NV21 is this
  platform's YUV420 (the NT9832x SDK's `vendor_common.h`:
  `HD_VIDEO_PXLFMT_YUV420` is NV21 there; the SDK's own NUE2 code sets
  mode 1 for it). qemu-bench's capture, VPE, display and codec models keep
  YUV420 as NV12, so under emulation the detector sees U and V swapped.
- AArch64: 32-bit libvendor_ai on the AArch64 kernel is served through
  `compat_ioctl` (the AArch32 layouts above). Checked with the 32-bit
  `tools/ai_run` (the stock face detector) on the AArch64 kernel and
  modules (qemu-bench `nt98332`, the 32-bit NBD80N32RA-KL-V3 user space
  on the AArch64 NBD80N36RA-KL-V3 boot): its 258240 output bytes are
  identical to the AArch32 run's. The 64-bit firmware's own
  kflow_ai is another version (02.14.2303150) whose ioctl structures are
  wider (`0xc030....` etc.); that native 64-bit ABI is not implemented, as
  no 64-bit userspace on these boards opens the device.

## NA51068 boards

The NA51068 boards here (AHB80N16T-LM-V2, NBD80N32RA-KL, AHB80N04R-MH)
have no NPU: they load no AI modules and their `Sofia` links neither
libvendor_ai nor anything that opens `/dev/kflow_ai_net`, so the modules
are not built there.
