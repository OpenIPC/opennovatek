# open_flcd200-common (vendor `hdal/kdrv_videoout/lcd210/flcd200-common.ko`, NA51068)

The shared part of the LCD210 stack: framebuffer devices over the pip's
memory, the `lcd200_drv_*` calls, `/proc/flcd200`. NA51068's module
(1.0.14, 55 exports) is the same code base as NA51103's (similarity
0.92): NA51103's [open_flcd200-common](../../na51103/flcd200-common/)
compiled unchanged (its `fb_ops` is no longer `const`: 4.9's
`fb_info.fbops` is a plain pointer).

    insmod flcd200-common.ko
