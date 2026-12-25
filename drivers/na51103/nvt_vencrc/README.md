# open_nvt_vencrc (vendor `hdal/nvt_vencrc/nvt_vencrc.ko`, v0.1.56)

H.264/H.265 **rate control** for the encoder driver. The vendor module is
`license=Proprietary`; its algorithm (an HM-style R-lambda model: alpha,
beta, lambda per frame level) is a closed object in every Novatek SDK,
including the NS02501 one whose GPL module wrapper only adds `/proc`. This
module therefore has its own rate control, written for it and tested on
the host; only the interface is the vendor's.

Load order (`Load_NT98331`): after `open_kdrv_venc`, before
`open_kflow_videoenc`: `insmod open_nvt_vencrc.ko`.

## Interface with the encoder

[`include/nvt_vencrc/h26xenc_rc.h`](../include/nvt_vencrc/h26xenc_rc.h).
As the vendor: `kdrv_venc` exports `rc_cb_init()`, which returns its
table of four callbacks (`h26xEnc_RcInit`, `h26xEnc_RcPreparePicture`,
`h26xEnc_RcUpdatePicture`, `h26xEnc_RcGetLog`); this module fills it at
load (init callback last) and clears it at unload. The parameter, prepare
and update structures are the NS02501 SDK's (`H26XEncRCParam`,
`H26XEncRCPreparePic`, `H26XEncRCUpdatePic`); the per-channel state
`H26XEncRC` is this module's, kept by the encoder.

- `RcInit(state, param)`: 0, or -1 for an unknown mode. Fixes what the
  vendor fixes (logged there, silently here): frame rate 0 → 30 fps, GOP 0
  → the frame rate, bit rate 0 → 2 Mbit/s, max QP < min QP → 15..51;
  also max QP 0 → 51 and the initial QPs into their ranges.
- `RcPreparePicture(state, pic)`: returns the picture's QP; sets
  `uiPredSize` (target bits), `uiFrameLevel` (0 I, 1 key P, 2 P),
  `uiMotionAQStr` (EVBR in still state: the motion AQ strength). Input:
  `ucPicType`, `uiLTRFrame` (a key P picture), `uiMaxFrameByte` (room in
  the bitstream buffer).
- `RcUpdatePicture(state, upic)`: `uiFrameSize` (bytes), `uiAvgQP` (0:
  the QP prepared), `uiMotionRatio` (EVBR); sets `bEVBRStillFlag`.
- `RcGetLog(state, &addr)`: the last picture's `H26XEncRCLog`.

Two exports more than the vendor's kdrv_venc, used here: `rc_cb_release()`
clears the table under the lock the encoder calls the callbacks with (the
vendor cleared it unlocked, racing a running encode), and
`rc_cb_get_state(chn)` gives `/proc/vencrc/info` the channel states (the
vendor's module kept its own copies).

## The algorithm

Integer only (it runs in the encoder's completion path, under a spinlock).

- **Model.** Each level (I, key P, P) has a complexity C = bits × Qstep(QP)
  (Qstep in Q8, the H.264 table: 0.625 at QP 0, doubling every 6), learnt
  from the pictures coded: replaced on a jump of more than 2× either way,
  else averaged 3:1. A level with no picture yet codes at its initial QP.
- **Target.** The average picture budget is bit rate × incr / base. Levels
  share a GOP by weight: P 16, I `i_ratio` (64) and key P `kp_ratio` (32)
  scaled by `(100 + ip_weight) / 100` and `(100 + kp_weight) / 100`. A
  virtual buffer (bits spent minus budget) is paid back over the
  smoothing window: `static_time` seconds (at least one), at least a GOP;
  the target never drops under `min_target`/16 of the average.
- **QP.** The QP whose predicted size C / Qstep is nearest the target
  (geometric middle between neighbours), moved at most `qp_step_p` (3) /
  `qp_step_i` (6) from the level's last QP, inside the level's [min, max];
  then raised while the prediction exceeds the largest frame size
  (`uiMaxFrameSize` bytes) or 7/8 of the bitstream buffer.
- **CBR** follows the target both ways; its buffer may go a window into
  credit. **VBR** (and VBR2, CVBR) never codes below its initial QP, so
  an easy scene costs less than the rate, and banks at most 1/8 window of
  saved bits; `change_pos` (1..99) makes it keep to that share of the
  rate. **Fixed QP** returns the fixed I / P QPs. **EVBR** behaves as VBR
  until `still_frm_cnd` (default 100) pictures in a row have a motion ratio
  below `motion_ratio_thd` (default 30 %); then it codes at the still
  QPs (`i_psnr_cnd`, `kp_psnr_cnd`, `p_psnr_cnd`) and hands the motion AQ
  strength out, until a picture moves again. `uiEVBRState` 1 starts it
  still.

`tests/nvt_vencrc_test.c` runs streams through a simulated encoder
(pictures take C / Qstep bits, ±10 % noise): CBR within 5 % of the rate
after warm-up at 128 kbit/s..8 Mbit/s, each 2 s within 15 %; scene
changes (4×, then 1/8) re-converge; QP limits, QP steps, VBR below the rate
on easy scenes and at it on hard ones, no burst after a calm stretch,
`change_pos`, fixed QP, EVBR state changes and still QPs, the largest
frame and buffer limits, I/P weights, the parameter fixes, the log and
`/proc` info, the tunables. It also runs under ASan/UBSan.

## /proc/vencrc

| File | |
|---|---|
| `info` | one line a channel: mode, GOP / key P period (smoothing window), frame rate, GOP bit budget, I and P QP min/init/max, I/P and KP weights, VBR change position or EVBR still QPs and state (`m`/`s`), motion AQ, the current QP, the largest frame, the rate measured over the last second |
| `loglevel` | 1 err, 2 wrn (default), 3 dbg (logs each channel's setup), 4 info |
| `cmd` | reading lists the tunables; `echo <name> <value>` sets one: `qp_step_p`, `qp_step_i`, `i_ratio`, `kp_ratio`, `min_target`, `dbg_chn` (log each picture of that channel: level, QP, target, actual, buffer; rate limited) |

The column layout follows the vendor's; the vendor's tunables (its model
constants) are not those of this algorithm.

## Module parameters, exports

None (as the vendor).

## Deliberate differences

- The algorithm (above). Bit rates come out as configured; picture-level
  behaviour (QP per frame, I/P size ratio) differs from the vendor's.
- `rc_cb_release()` under the encoder's lock at unload (see above).
- Parameter fixes are not logged at warning level (the vendor printed
  each one); `loglevel` 3 shows the resulting setup.
