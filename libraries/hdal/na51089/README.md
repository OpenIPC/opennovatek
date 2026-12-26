# NA51089 (NT98560, NT98561, NT98562, NT98566): a fix to the vendor's kdrv_videoprocess.ko

The lens correction driver (`kdrv_dce`) comes from Novatek as compiled objects
only. With the 65x65 correction table on, it copies the table into its own
memory for every frame and starts the hardware without writing the CPU's cache
back, so the hardware sometimes reads 8 or 16 entries of what that memory held
before. It shows as a strip about 30 lines tall, 250 to 500 columns wide, bent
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
