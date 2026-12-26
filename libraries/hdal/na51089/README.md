# NA51089 (NT98560, NT98561, NT98562, NT98566): fixes to the vendor's modules

Both come from Novatek as compiled objects only.

## kdrv_videoprocess.ko: bent strips in a corrected picture

With the 65x65 correction table on, the lens correction driver (`kdrv_dce`)
copies the table into its own memory for every frame and starts the hardware
without writing the CPU's cache back, so the hardware sometimes reads 8 or 16
entries of what that memory held before. It shows as a strip about 30 lines tall, 250 to 500 columns wide, bent
aside for one frame, near the top of the picture.

`dce_lut_sync.c` writes the table back before its address is given to the
hardware. `relink.sh` links it into the module and redirects the one call where
that address is taken; every other instruction stays as it was, and the script
stops if it does not find exactly that call.

    CROSS_COMPILE=arm-openipc-linux-musleabihf- \
        ./relink.sh <kernel build tree> kdrv_videoprocess.ko out.ko

Measured on an NT98566 with two SC223A, both lenses corrected by a table of
their own at 30 fps, 25 seconds a run:

| Module | Frames with a bent strip |
|---|---|
| vendor's | 16, 28 and 17 of 751 |
| relinked | 0 of 2251 (three runs) |

## nvt_awb.ko: a second lens left with the wrong colours

Two sensors whose pictures are joined share one white balance: both are given
the pair's ids (`AWBT_ITEM_STITCH_ID`), and the driver leaves the higher one
out. It asked whether a sensor was that one before it read the setting again, so
with the lower sensor stopped the pair was never forgotten: the higher one, now
on its own, kept fixed and wrong gains until the module was loaded again.

`awb_pairing.py` has it read the setting first. The change is in place, nine
instructions and one relocation, and the script stops at any other module.

    python3 awb_pairing.py nvt_awb.ko out.ko

On the same camera, both lenses paired, the program then killed and only the
second lens started, in daylight:

| Module | Mean red, green, blue |
|---|---|
| vendor's | 61, 107, 148 |
| fixed | 113, 115, 114 |
