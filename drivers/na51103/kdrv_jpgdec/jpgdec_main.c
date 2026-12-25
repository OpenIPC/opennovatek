// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_jpgdec: module glue for the JPEG software decoder.
 *
 * kdrv_jpg.ko (the JPEG engine driver) hands the pictures its engine
 * cannot decode (progressive JPEG and the like) to a decoder registered
 * with jpeg_register_func(). This module is that decoder: Novatek's port
 * of the IJG library (NS02501 HDAL SDK, decoder_lib v1.5.5, GPL), whose
 * jpeg_sw_decode() is in djpeg.c.
 *
 * The vendor module links against kdrv_jpg; here the two hook functions
 * are taken with symbol_get() so the module also loads (and its decoder
 * can be called through the exported jpeg_sw_decode) without kdrv_jpg.
 * Load kdrv_jpg first, as the vendor scripts do.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <kwrap/verinfo.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>

#define JPEG_DEC_MAJOR_VER	1
#define JPEG_DEC_MINOR_VER	5
#define JPEG_DEC_MINOR2_VER	5
#define JPEG_DEC_BRANCH_VER	0

int nvt_sw_dec_proc_init(void);
int nvt_sw_dec_proc_clear(void);
int jpeg_sw_decode(JpgSWDec *dec_param);

/*
 * kdrv_jpg passes its jpeg_dec_uv_swap (default 1) in JpgSWDec.uv_swap.
 * The vendor's decoder (1.1.4) ignored the field and always wrote CbCr;
 * 1.5.5 would write CrCb for 1. Keep the vendor's output unless asked.
 */
int jpgdec_honor_uv_swap;
module_param_named(honor_uv_swap, jpgdec_honor_uv_swap, int, 0644);
MODULE_PARM_DESC(honor_uv_swap, "1: act on JpgSWDec.uv_swap (CrCb when set); 0: always CbCr, as the vendor decoder");

static JPEG_SW_DEC_FUNC jd_func = {
	.jpg_sw_dec = jpeg_sw_decode,
};

static void (*jd_deregister)(void);

static int __init jpgdec_init(void)
{
	int (*reg)(JPEG_SW_DEC_FUNC *func);

	nvt_sw_dec_proc_init();
	reg = symbol_get(jpeg_register_func);
	if (reg) {
		reg(&jd_func);
		symbol_put(jpeg_register_func);
		jd_deregister = symbol_get(jpeg_deregister_func);
	} else {
		pr_warn("open_kdrv_jpgdec: kdrv_jpg is not loaded, the software decoder is not registered\n");
	}
	pr_info("JPEG decode v%d.%d.%d.%d\n", JPEG_DEC_MAJOR_VER, JPEG_DEC_MINOR_VER,
		JPEG_DEC_MINOR2_VER, JPEG_DEC_BRANCH_VER);
	return 0;
}

static void __exit jpgdec_exit(void)
{
	if (jd_deregister) {
		jd_deregister();
		symbol_put(jpeg_deregister_func);
		jd_deregister = NULL;
	}
	nvt_sw_dec_proc_clear();
}

module_init(jpgdec_init);
module_exit(jpgdec_exit);

EXPORT_SYMBOL(jpeg_sw_decode);

MODULE_DESCRIPTION("JPEG software decoder for kdrv_jpg (IJG libjpeg, Novatek port)");
MODULE_AUTHOR("Novatek Corp.");
MODULE_LICENSE("GPL");
VOS_MODULE_VERSION(kdrv_jpg_dec, JPEG_DEC_MAJOR_VER, JPEG_DEC_MINOR_VER, JPEG_DEC_MINOR2_VER, JPEG_DEC_BRANCH_VER);
