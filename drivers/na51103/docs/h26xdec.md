# NA51103 H.264 / H.265 decoder: register interface

What `open_h26xdec` is written from. Sources: the register field
descriptions of the NA51068 HDAL SDK's GPL headers
(`kdrv_videodec/vpu/h264/H264Dec_Reg.h`, `H264Dec_LLD.h`, `imvq.h`,
`vpu/h265/hevc_hw.h`), and, for the offsets, the values and the order in
which they are written on NA51103, the Xiongmai NT98332 build of the
vendor `h26xdec.ko` (version 0x00100302, 4.19.148), read as a binary.
"Vendor" below means that module. Points not checked on hardware are
marked **unverified**.

## Device

| | |
|---|---|
| DT node | `h26xd@f0600000`, `compatible = "nvt,h26xdec"` |
| Window | `0xf0600000`, 0xa000 bytes |
| Interrupt | SPI 9, level |
| Clocks | `h264d_mclk`, `h264d_aclk`, `h265d_mclk`, `h265d_aclk`, `h264d_pclk` |

One engine for both codecs. The window holds:

| Offset | Block |
|---|---|
| `0x0000` | common: `0x0000` mode word, `0x0034` interrupt status, `0x003c` interrupt mask (`& 0x707`), `0x0058` busy (bits 1:0) |
| `0x1000` | H.264 core (`H264DEC_BIN_REG` of the SDK) |
| `0x1800` | auxiliary block: codec select, H.264 BIN stage, job interrupt, H.264 reduced copy |
| `0x2000` | H.265 AD (parser/arithmetic decoder) stage |
| `0x2800` | H.265 BIN (reconstruction) stage |
| `0x3000` | link-list wrapper |

## Link lists

The vendor never programs a picture with CPU writes: it builds a list of
register commands in memory and starts the wrapper on it.

| Register | |
|---|---|
| `0x3000` | control: `1` reset (then poll `0x3008` bit 31, write `0`), `2` fire |
| `0x3004` | bus address of the list |
| `0x3008` | bit 31: reset done |
| `0x3018` | last command run (job id in [27:20]) |
| `0x301c` | last value run: `0xfffffff0` once a job's end has run |
| `0x302c` | bits [15:8] set (`|= 0xff00`) before each list |

A command is two words:

| Word 0 | Word 1 | |
|---|---|---|
| `0x0 << 28 \| job << 20 \| reg` | value | write `value` to `reg` (window offset, 19 bits) |
| `0x8 << 28 \| hi << 29 \| p << 28 \| job << 20 \| reg` | `mask << 16 \| want` | wait until `(reg >> (hi ? 16 : 0)) & mask == want`; `hi` when the mask is above bit 15. The vendor uses it to wait for reset bits to clear (`want` 0). |
| `0xc << 28 \| job << 20` | address | job header: continue at `address`; `0xfffffff0` ends the job |

`job` is an 8-bit job id (`0xff` unused, `0xfe` "previous job"); the
wrapper reports the id of the command it stopped at in `0x3018`. A job
starts with a header that links to the next command and ends with the end
header. When the end runs and the picture is done, the job interrupt
(below) is raised.

## Interrupts

- **H.264 job**: `0x184c` bit 0; acknowledged by writing `1` to `0x1848`.
  The H.264 core's own flags are in `0x103c` (write 1 to clear): bit 0
  picture finished, 1 bitstream DMA end, 2 error (concealment used),
  3 warning (a non-slice NAL unit was skipped: SPS/PPS/SEI/other, detail in
  `0x109c`), 4 hardware timeout.
- **H.265 job**: AD (`0x2000`) and BIN (`0x2800`) bit 16 "done", taken by
  writing bit 16 back; enabled by `0x20dc` (and `0x28dc`). `0x211c` is an
  error register that must read 0. The vendor turns `0x20dc` off in the
  handler rather than acknowledging `0x1848`.
- `0x0034` / `0x003c` (mask `0x707`): the core's status, not used for jobs.

## H.264 core (0x1000)

Field layout from the SDK header (`H264DEC_BIN_REG`); the NA51103 core
has the same layout at `0x1000`.

| Reg | Name | Fields |
|---|---|---|
| `0x1000` | CTRL | 0 SWRST (self-clearing), 1 START, 16 done (read) |
| `0x1004` | PIC_SIZE | [10:4] pic_width_in_mbs_minus1, [26:20] pic_height_in_map_units_minus1 |
| `0x1008` | REC_LINE_OFFSET | [12:2] Y line offset, [28:18] UV line offset (bytes; the vendor writes `stride \| stride << 16`) |
| `0x100c` | SEQ_CFG | [1:0] chroma_format_idc, [3:2] pic_order_cnt_type, [7:4] log2_max_frame_num_minus4, [11:8] log2_max_pic_order_cnt_lsb_minus4, 12 delta_pic_order_always_zero, 13 frame_mbs_only, 14 mb_adaptive_frame_field, 15 direct_8x8_inference, 16 MVC |
| `0x1010` | PIC_CFG_I | 0 entropy_coding_mode, 1 weighted_pred, [3:2] weighted_bipred_idc, 4 bottom_field_pic_order_in_frame_present, 5 deblocking_filter_control_present, 6 constrained_intra_pred, 7 redundant_pic_cnt_present, [12:8] num_ref_idx_l0_default_minus1, [17:13] l1, 18 transform_8x8_mode |
| `0x1014` | PIC_CFG_II | [5:0] pic_init_qp_minus26, [12:8] chroma_qp_index_offset, [20:16] second_chroma_qp_index_offset (the vendor writes each signed value as a byte) |
| `0x1018` | SCALING_MATRIX | bus address of the 224-byte matrix |
| `0x101c` | PIC_TOP_POC | |
| `0x1020` | PIC_BOTTOM_POC | |
| `0x1024` | RPIC_DPB | bus address of the reference frame table |
| `0x1028` | RPIC_LIST | bus address of the reference list block |
| `0x102c` | BSDMA_CMD | bus address of the bitstream descriptor |
| `0x1030` | DEC_MAX_LEN | bytes the descriptor covers |
| `0x1034` | DEC_BS_LEN | bitstream consumed (read) |
| `0x1038` | INT_EN | as `0x103c`; the vendor writes `0x07`, or `0x17` with a hardware timeout |
| `0x103c` | INT_FLG | see Interrupts |
| `0x1040` | REC_Y | picture Y |
| `0x1044` | REC_UV | picture UV, interleaved |
| `0x1048` | REC_COL | co-located (macroblock info) buffer, `w * h * 5 / 16`; the vendor writes 0 (its `disable_mv_wo`, 1 by default), open_h26xdec too unless the channel has B pictures |
| `0x104c` | MISC_URI | internal SRAM: vendor `0x14000` |
| `0x1050` | DB_URI | vendor `0` |
| `0x1054` | 2ND_SRAM | vendor `3` (both URIs in SRAM) |
| `0x1068` | BSDMA_VALID | `1` |
| `0x1080` | CHECK_SUM | output checksum (read) |
| `0x1084` | VERSION | [15:0] |
| `0x108c`..`0x1094` | SLICE_CFG I..III | the first slice header as the hardware parsed it (read): IDR, field, bottom, pps_id, frame_num, POC lsb / deltas |
| `0x1098` | ERR_STATUS | 0 pps_id changed, 1 frame_num changed, 2 first_mb invalid, 3 VLD error, 4 over max length, 5 final MB, 6 reordering, 7 APU, 8/9 CABAC |
| `0x10a0`..`0x10bc` | cycle counters | |
| `0x10c4` | NUM_CONCEALED_MB | [15:0]; read after every picture: the error flag of `0x103c` does not come up for all of them |
| `0x10c8` | ERR_CONCEAL_MVY_RANGE | vendor `0x800` |
| `0x10d0` | ERR_CONCEALMENT_OPT | vendor `0xffff0005` (all checks, intra concealment) |
| `0x10d8` | EOS_ERR_MODE | vendor `0xb`: bit 3, no co-located write-out (`disable_mv_wo`, 1 by default); `3` with it off |
| `0x1100` | WD_LOAD | hardware timeout, 0 none |
| `0x1104` | SRAM_PW_CFG | vendor: two job words in [3:0] / [7:4] and `h264d_auto_sw_reset` in bit 8 (open_h26xdec writes 0, **unverified**) |

The hardware parses the slice headers and the slice data itself, from
the whole access unit; it skips SPS, PPS, SEI and other NAL units
(warning flag). Software supplies the sequence/picture words, the picture
order counts, the reference frames and the reference list.

### The auxiliary block (0x1800)

| Reg | |
|---|---|
| `0x1800` | codec of the job: `2` H.264, `0` H.265 |
| `0x1808` | H.264 BIN configuration: vendor `0x15f` |
| `0x180c` | `(L[0] & 0xf) \| (L[8] & 0xf) << 4 \| (L[16] & 0xf) << 8 \| (L[16] & 0xf00) << 4`, `L` the reference list block as words |
| `0x1814` | H.264 BIN stage control: bit 0 reset, bit 1 start |
| `0x1848` / `0x184c` | job interrupt acknowledge / status |
| `0x1894` | reduced copy: bit 0 on, bit 4 compressed (when a mode word is 0), [11:8] scale (0 = 1/4, 1 = 1/2, 2 = 5/8, 3 = 3/4 per side), bit 12 compressed |
| `0x1898` / `0x189c` | reduced copy Y / UV |
| `0x18a0` | reduced copy line offsets: [15:0] Y, [31:16] UV (the vendor writes both: `0x01e001e0` for 480) |

Reduced-copy width per scale: `mbs * 4`, `* 8`, `* 10`, `* 12` pixels;
line offset that width rounded up to 16 (or, compressed, rounded to 32,
times 3/4, rounded to 16). It is written only when the picture is wider
than kflow's `yuv_width_thrd`.

Compressed (SCE, bit 12; H.265's `0x1d0` the same) when kflow asks for the
copy packed, `sub_out_pack` (property 0x516; on unless its byte 1 is above
1), as the vendor's `H264Dec_SetExWrite` / `H265Dec_SetRecBufferAddr`
decide; the UV follows the Y at line offset x lines, and the result says
`sub_bg_dim` = the 32-aligned width x lines and the sub buffer type
YUV420 SCE ([15:8] of `dst_fmt`, the vendor's `0x507` / `0x504`), so
kflow_vpe reads it as its source format 3. The NBD80N36RA-KL-V3's stock
App on 1280x720 cameras: `0x1894` = `0x1101`, line offsets `0x01e001e0`,
UV at Y + 480 x 360, VPE `0x008` = `0xc00`. Plain otherwise (NA51068 has
no compressed copy).

### In-memory tables

- **Bitstream descriptor** (`0x102c`): `{count, {address, length}[count]}`,
  at most 64 chunks of at most `0x40000` bytes covering the access unit;
  `0x1030` is the sum of the lengths.
- **Reference frame table** (`0x1024`): 16 entries of 5 words:
  `{number, top POC | bottom POC << 16, Y >> 3, UV >> 3, COL >> 3}`, in
  any order, since the lists index it (open_h26xdec: its picture slots');
  unused entries repeat the last one. As the vendor fills it (`H264DecModifyDPBFrmBuf` packs
  words 0 and 1, `setup_rpic_register` adds the addresses): word 0 is
  frame_num (LongTermFrameIdx for a long-term reference) with bit 16 set
  when the top field's POC is below the bottom's, word 1 the POCs, 16 bits
  each. Bit 31 of the addresses marks a field picture. The current picture
  is not in the table; open_h26xdec puts it there only when there is no
  reference at all.
- **Reference list block** (`0x1028`, `0x6c` bytes): three lists of 32
  byte entries, then three words with a bit per entry. The lists are the
  picture's *initial* ones (8.2.4.2), every reference in them: list 0 and
  list 1 of its B slices, and list 0 of its P slices. The hardware parses
  each slice header, takes the list of the slice's type and applies
  `ref_pic_list_modification` itself. An entry is the table index, bit 5
  the top-before-bottom bit of its picture, bit 6 long-term. The words are
  the vendor's bit 7 of each entry, "this picture exists"
  (`__drv_h264dec_TransformRpicForMVC` moves it out of the bytes); the
  entries past the last reference are 0 with the bit set. With the bits
  clear the hardware takes every reference as missing: ERR_STATUS bit 7,
  and the whole picture concealed as a copy (seen on an NT98332: H.264
  moved only at keyframes). All 0 for a picture without references.
- **Scaling matrix** (`0x1018`, 224 bytes): six 4x4 lists, then two 8x8
  ones, each in raster order with the bytes of every 32-bit word
  reversed, not in coded order (the vendor's scan tables and its default
  lists; seen on an NT98332 with a stream that has scaling lists).
- **Co-located MB info** (`0x1048`, and COL of the table): 80 bytes a
  macroblock, written with each picture and read for the B pictures'
  direct modes. Without it a temporal direct picture is concealed whole and
  a spatial direct one has small errors (NT98332). The vendor's default
  writes none; open_h26xdec allocates it for channels with B pictures.

### One H.264 picture

The vendor's list for a picture (`LLD_H264DEC_TriggerBin`), as
open_h26xdec builds it:

1. header (link to the next command)
2. `0x0000 = 0`, `0x1800 = 2`
3. `0x1814 = 1`, wait `0x1814` bit 0 clear; `0x1000 = 1`, wait `0x1000`
   bit 0 clear (skipped by the vendor with `h264d_auto_sw_reset`)
4. `0x1814 = 2`, `0x1808 = 0x15f`, `0x104c = 0x14000`, `0x1050 = 0`,
   `0x1054 = 3`, `0x1104`, `0x1038`, `0x1100`, `0x103c = 0xff`
5. `0x1024`, `0x180c`, `0x1004`, `0x100c`, `0x1010`, `0x1014`, `0x101c`,
   `0x1020`, `0x1008`, `0x1018`, `0x1028`, `0x102c`, `0x1030`, `0x1040`,
   `0x1044`, `0x1048`, `0x1068 = 1`, `0x10c8 = 0x800`,
   `0x10d0 = 0xffff0005`, `0x10d8 = 0xb` (`3` with the co-located write-out)
6. the reduced copy, `0x1894`..`0x18a0`
7. reset BIN and core again as in 3, then `0x1814 = 2`, `0x1000 = 2`
8. end header

Before firing: `0x302c |= 0xff00`, `0x3004 = list`, `0x3000 = 2`.

## H.265

The per-picture register image, its tables, the list and the completion
are in [h26xdec-h265.md](h26xdec-h265.md). In short: the hardware parses
every slice header itself; software gives the sequence/picture fields,
a few bit lengths (`0x0d0`, `0x0d4`), the reference picture table and the
initial reference lists, the bitstream table and the buffers, in one
image used by both stages (AD at `0x2000`, BIN at `0x2800`); the list runs
AD, then BIN, with the bin length read back between them.

## What qemu-bench models

qemu-bench's `nvt-h26xdec` (machines `nt98331` / `nt98332`) runs the link
lists, resets, the done bits and both interrupts, and, built with
libavcodec, decodes the access unit the descriptor at `0x102c` points at
into `0x1040` / `0x1044` at the strides of `0x1008`, plus the reduced
copy. H.265 goes out as 16x2 tiles (`hevc-16x2`, on by default), which
its VPE reads back as source format 7.

Before decoding it checks the job's register image against the access
unit (`check`, on by default; its `nvt-h26xdec-check.c`): it parses the
parameter sets and the first slice header itself, keeps each stream's
decoded pictures and their marking, and compares the sequence/picture
words, the POCs, the reference frame table and lists (H.264: after
initialisation and modification; H.265: the RPS and the initial lists
over 16 slots with their flags), the scaling matrices (coded order),
the H.265 tile boundaries and slice-related lengths (`0x0d0`, `0x0d4`)
and that no picture is written over one of its references. A mismatch
fails the job: H.264 with `0x103c` bit 2 instead of done and `0x1098 =
0x80000000 | offset`, H.265 with `0x211c` the same; it is logged with
`-d guest_errors`. So a decode that is right in qemu now also proves the
words derived from the bitstream, as this document describes them; the
points marked **unverified** remain so on hardware (the model checks
the reading given here, e.g. the coded order of the scaling lists).
