# kdrv_jpgdec -> open_kdrv_jpgdec.ko

Vendor module: `hdal/kdrv_videojpeg/decoder_lib/kdrv_jpgdec.ko` ("Novatek
JPEG library version number: 1.1.4", both boards). A **software** JPEG
decoder: kdrv_jpg.ko, the JPEG engine's driver, hands it the pictures the
engine cannot decode (progressive JPEG and the like). It is the Independent
JPEG Group's library with Novatek's glue, which writes the picture straight
into an HDAL YUV420 semi-planar buffer.

    insmod open_kdrv_jpgdec.ko      # after kdrv_jpg.ko (Load_NT98332)

## Where the code comes from

Not re-derived: this is the GPL source of the same module for a sibling
chip, `code/hdal/drivers/k_driver/source/kdrv_videojpeg/decoder_lib/` of
Novatek's NS02501 (NT98533) Linux SDK, decoder version **1.5.5** (the
vendor binary here is 1.1.4 of the same code; see "Differences").

- The IJG files (`j*.c`, `j*.h`, `cderror.h`, `cdjpeg.h`, `wrbmp.c`, and
  the IJG `README`, release 8c with Novatek's changes) keep their copyright
  headers and are under the IJG licence in `README` ("LEGAL ISSUES"), which
  allows use and redistribution in a GPL module. Novatek's changes in them
  are marked `chlin` / `Tuba` in the code.
- `djpeg.c` (the decoder entry points `jpgdecInit`, `jpgdec`,
  `jpgdecFree`, `jpeg_sw_decode`) and `sw_dec_proc.c` are Novatek's,
  published as `MODULE_LICENSE("GPL")` source in that SDK.
- `jpgdec_main.c` (module init/exit and the hook into kdrv_jpg, moved out
  of `djpeg.c`) is ours, GPL-2.0. `JpgSWDec`, `JPEG_SW_DEC_FUNC` and the
  hook prototypes come from `include/kdrv_videojpeg/kdrv_videodec_jpeg.h`,
  shared with open_kdrv_jpg (the encoder group's header, copied verbatim).

Changes made in the ported files, all small: `djpeg.c` loses the module
glue and includes our header instead of the SDK's `jpeg_api.h`;
`jpeg_dbg.h` includes `<linux/printk.h>` instead of the SDK's `log.h`;
`jmemmgr.c` aligns pool allocations to `long` instead of `int` (the same
4 bytes on ARM32; pointer-sized on a 64-bit host, where the test runs);
`sw_dec_proc.c` checks the `sscanf` result and creates its file 0644
(was 0555 with a write handler); `transupp.h` (unused) is dropped. The
library is built without `DEBUG`, as the vendor's is (it does not import
kdrv_jpg's `jpeg_debug_level`).

## Interface

`include/kdrv_videojpeg/kdrv_videodec_jpeg.h`:

    typedef struct JpgSWDec_s {      /* 0x28 bytes */
        unsigned int img_width, img_height;   /* 0x00 [out] */
        unsigned int bg_width, bg_height;     /* 0x08 [out] 64 / 16 aligned */
        unsigned int uv_swap;                 /* 0x10 [in] 1: CrCb */
        unsigned char *jpeg_hdr_addr;         /* 0x14 [in] the JPEG (kernel va) */
        unsigned int bs_size;                 /* 0x18 [in] */
        unsigned char *yuv_addr_va;           /* 0x1c [in] output buffer */
        unsigned int raw_size;                /* 0x20 [in] its size */
        int error_type;                       /* 0x24 [out] 0 or -1 */
    } JpgSWDec;
    typedef struct { int (*jpg_sw_dec)(JpgSWDec *); } JPEG_SW_DEC_FUNC;

The offsets were checked against the vendor binary's `jpeg_sw_decode`
(`jpeg_hdr_addr` 0x14, `bs_size` 0x18, `error_type` 0x24).

- At load the module calls kdrv_jpg's `jpeg_register_func(&{jpeg_sw_decode})`,
  at unload `jpeg_deregister_func()`. The vendor module links against
  kdrv_jpg; this one takes both with `symbol_get()`, so it also loads
  without kdrv_jpg (it then says so and registers nothing). Load kdrv_jpg
  first, as the vendor scripts do.
- `jpeg_sw_decode(JpgSWDec *)` is also exported (the NS02501 version does;
  the NA51103 vendor module exports nothing).
- Output: Y at `bg_width` stride (`bg_width` = width rounded up to 64,
  `bg_height` = height rounded up to 16), then Cb/Cr interleaved at the
  same stride (`uv_swap`: Cr first). The padding is black (Y 0, UV 128).
  A buffer smaller than `bg_width * bg_height * 3 / 2` is refused
  (`error_type` -1, nothing written). Progressive pictures take a
  temporary buffer from `vmalloc` for the duration of the decode.
  Greyscale pictures get UV 128; RGB, YCCK and CMYK JPEGs are converted
  to YCbCr.
- The decode runs in the caller's context (kdrv_jpg's software-decode
  thread) and allocates with `GFP_KERNEL`.

## /proc

| Path | |
|---|---|
| `/proc/kdrv_sw_dec/stuff_zeros` | read: `JPEG sw decoder stuff_zeros enable = N`; write `0`/`1`. With 1, entropy-coded data that ends early is padded with zero bits without the IJG warning (the picture is finished as far as the data goes); with 0 (default) the IJG behaviour: warn and stop. |

No module parameters, no device nodes.

## Differences from the vendor module

- Decoder 1.5.5 instead of 1.1.4: the NS02501 changelog in `djpeg.c` lists
  the fixes in between (YUV_SP output, progressive greyscale colour,
  RGB/YCCK/CMYK conversion, padding black, `stuff_zeros`, a
  `jpeg_mem_available` and a `jdhuff` fix). The vendor's 1.1.4 does not read
  `uv_swap` (its private decoder state has no such field) and always
  writes CbCr; 1.5.5 would write CrCb for `uv_swap` 1. kdrv_jpg passes its
  `jpeg_dec_uv_swap` parameter there, 1 by default, so by default
  (`honor_uv_swap=0`) the field is ignored as the vendor decoder did;
  `honor_uv_swap=1` acts on it.
- `/proc/kdrv_sw_dec/stuff_zeros` is new (1.5.x).
- Loads without kdrv_jpg (see above).

## Known limitations (inherited)

IJG's `error_exit` here returns instead of jumping out of the library
(the kernel has no `longjmp`), so after a fatal error the library carries
on until a caller checks a return value; Novatek's code checks most of
them, and the host test runs truncated and non-JPEG data under
AddressSanitizer without finding an out-of-bounds access, but that is not
a proof for every corrupt stream. Messages such as "Improper call to JPEG
library in state 202" after a failed decode come from the clean-up path
and are harmless.

## Tests

`tests/kdrv_jpgdec_test.c` (`make test`) builds the library on the host
with stand-ins for the kernel headers (`tests/kdrv_jpgdec_host/`) under
ASan/UBSan and decodes a 56x40 4:2:0 baseline and progressive JPEG
(`tests/kdrv_jpgdec_data.h`, made by `tests/gen_kdrv_jpgdec_data.py` with
PIL, with PIL's own decode as the reference): buffer size 64x48, Y within
2 and Cb/Cr within 3 of PIL (observed: 2), black padding, `uv_swap`, a
one-byte-short buffer and non-JPEG / truncated data.
