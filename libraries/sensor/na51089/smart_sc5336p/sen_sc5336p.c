// SPDX-License-Identifier: GPL-2.0
/*
 * SmartSens SC5336P sensor driver for Novatek NA51089 (NT9856x) HDAL.
 *
 * The SDK has no SC5336P driver. This one is put together from:
 *   - the SDK's sen_sc500ai.c (smart_sc500ai, vendor version 1.44.000):
 *     the HDAL framework, power, I2C, cfg/dtsi loading, fps and flip
 *     handling, unchanged apart from the name;
 *   - Ingenic's GPL-2.0 SC5336P driver (sensor-src/t41/sc5336p.c, as
 *     published in thingino/ingenic-sdk): the 2880x1620 30 fps MIPI 2-lane
 *     init sequence, the window it produces (BGGR), the chip-revision fix-up
 *     keyed on 0x3040, exposure in whole rows up to VTS - 8, HTS read back
 *     doubled, and 0x3221 for mirror and flip;
 *   - OpenIPC/openhisilicon's SC5336 driver (gk7206v100/smartsens_sc5336),
 *     for the 27 MHz PLL settings: Ingenic clocks the sensor at 24 MHz,
 *     NT9856x boards at 27 MHz, and 0x36e9/0x37f9 = 0x44 with 0x36ea/0x37fa
 *     = 0x0c is the same 172.8 MHz pixel clock from 27 MHz.
 *
 * Gain mapping is written here from the register semantics both open
 * drivers use: 0x3e09 is the analog coarse gain (1x, 2x, 4x, 8x, 16x, 32x
 * as 0x00, 0x08, 0x09, 0x0b, 0x0f, 0x1f) and 0x3e07 the digital fine gain,
 * 0x80 = 1x in 1/128 steps up to 0xfc.
 *
 * SC5336, SC5336P and SC5338 all read back 0xce50 from 0x3107/0x3108, so the
 * chip ID cannot tell them apart; ipctool reports all three as SC5336.
 */
#if defined(__KERNEL__)
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/slab.h>
#include <kdrv_builtin/kdrv_builtin.h>
#include "isp_builtin.h"
#else
#include "plat/gpio.h"
#endif
#include "kwrap/error_no.h"
#include "kwrap/type.h"
#include "kwrap/util.h"
#include <kwrap/verinfo.h>
#include "kflow_videocapture/ctl_sen.h"
#include "isp_api.h"

#include "sen_cfg.h"
#include "sen_common.h"
#include "sen_inc.h"

//=============================================================================
//Module parameter : Set module parameters when insert the module
//=============================================================================
#if defined(__KERNEL__)
char *sen_cfg_path = "null";
module_param_named(sen_cfg_path, sen_cfg_path, charp, S_IRUGO | S_IWUSR);
MODULE_PARM_DESC(sen_cfg_path, "Path of cfg file");

#ifdef DEBUG
unsigned int sen_debug_level = THIS_DBGLVL;
module_param_named(sen_debug_level, sen_debug_level, int, S_IRUGO | S_IWUSR);
MODULE_PARM_DESC(sen_debug_level, "Debug message level");
#endif
#endif

//=============================================================================
// version
//=============================================================================
VOS_MODULE_VERSION(nvt_sen_sc5336p, 1, 0, 000, 00);

//=============================================================================
// information
//=============================================================================
#define SEN_SC5336P_MODULE_NAME     "sen_sc5336p"
#define SEN_MAX_MODE                    1
#define MAX_VD_PERIOD              0x7FFF
#define MAX_EXPOSURE_LINE          0xFFFF
#define MIN_EXPOSURE_LINE               2
#define NON_EXPOSURE_LINE               8
#define MAX_GAIN_RATIO              63000 // 32x analog * 0xfc/0x80 digital
#define SEN_I2C_ADDR 0x60>>1
#define SEN_I2C_COMPATIBLE "nvt,sen_sc5336p"

#include "sen_i2c.c"

//=============================================================================
// function declaration
//=============================================================================
static CTL_SEN_DRV_TAB *sen_get_drv_tab_sc5336p(void);
static void sen_pwr_ctrl_sc5336p(CTL_SEN_ID id, CTL_SEN_PWR_CTRL_FLAG flag, CTL_SEN_CLK_CB clk_cb);
static ER sen_open_sc5336p(CTL_SEN_ID id);
static ER sen_close_sc5336p(CTL_SEN_ID id);
static ER sen_sleep_sc5336p(CTL_SEN_ID id);
static ER sen_wakeup_sc5336p(CTL_SEN_ID id);
static ER sen_write_reg_sc5336p(CTL_SEN_ID id, CTL_SEN_CMD *cmd);
static ER sen_read_reg_sc5336p(CTL_SEN_ID id, CTL_SEN_CMD *cmd);
static ER sen_chg_mode_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CHGMODE_OBJ chgmode_obj);
static ER sen_chg_fps_sc5336p(CTL_SEN_ID id, UINT32 fps);
static ER sen_set_info_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CFGID drv_cfg_id, void *data);
static ER sen_get_info_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CFGID drv_cfg_id, void *data);
static UINT32 sen_calc_chgmode_vd_sc5336p(CTL_SEN_ID id, UINT32 fps);
static UINT32 sen_calc_exp_vd_sc5336p(CTL_SEN_ID id, UINT32 fps);
static void sen_set_gain_sc5336p(CTL_SEN_ID id, void *param);
static void sen_set_expt_sc5336p(CTL_SEN_ID id, void *param);
static void sen_set_preset_sc5336p(CTL_SEN_ID id, ISP_SENSOR_PRESET_CTRL *ctrl);
static void sen_set_flip_sc5336p(CTL_SEN_ID id, CTL_SEN_FLIP *flip);
static ER sen_get_flip_sc5336p(CTL_SEN_ID id, CTL_SEN_FLIP *flip);
#if defined(__FREERTOS)
void sen_get_gain_sc5336p(CTL_SEN_ID id, void *param);
void sen_get_expt_sc5336p(CTL_SEN_ID id, void *param);
#else
static void sen_get_gain_sc5336p(CTL_SEN_ID id, void *param);
static void sen_get_expt_sc5336p(CTL_SEN_ID id, void *param);
#endif
static void sen_get_min_expt_sc5336p(CTL_SEN_ID id, void *param);
static void sen_get_mode_basic_sc5336p(CTL_SENDRV_GET_MODE_BASIC_PARAM *mode_basic);
static void sen_get_attr_basic_sc5336p(CTL_SENDRV_GET_ATTR_BASIC_PARAM *data);
static void sen_get_attr_signal_sc5336p(CTL_SENDRV_GET_ATTR_SIGNAL_PARAM *data);
static ER sen_get_attr_cmdif_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_ATTR_CMDIF_PARAM *data);
static ER sen_get_attr_if_sc5336p(CTL_SENDRV_GET_ATTR_IF_PARAM *data);
static void sen_get_fps_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_FPS_PARAM *data);
static void sen_get_speed_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_SPEED_PARAM *data);
static void sen_get_mode_mipi_sc5336p(CTL_SENDRV_GET_MODE_MIPI_PARAM *data);
static void sen_get_modesel_sc5336p(CTL_SENDRV_GET_MODESEL_PARAM *data);
static UINT32 sen_calc_rowtime_sc5336p(CTL_SEN_ID id, CTL_SEN_MODE mode);
static UINT32 sen_calc_rowtime_step_sc5336p(CTL_SEN_ID id, CTL_SEN_MODE mode);
static void sen_get_rowtime_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_MODE_ROWTIME_PARAM *data);
static void sen_set_cur_fps_sc5336p(CTL_SEN_ID id, UINT32 fps);
static UINT32 sen_get_cur_fps_sc5336p(CTL_SEN_ID id);
static void sen_set_chgmode_fps_sc5336p(CTL_SEN_ID id, UINT32 fps);
static UINT32 sen_get_chgmode_fps_sc5336p(CTL_SEN_ID id);
//=============================================================================
// global variable
//=============================================================================
static UINT32 sen_map = SEN_PATH_1;

static SEN_PRESET sen_preset[CTL_SEN_ID_MAX] = {
	{10000, 1000},
	{10000, 1000},
	{10000, 1000},
	{10000, 1000},
	{10000, 1000},
	{10000, 1000},
	{10000, 1000},
	{10000, 1000}
};

static SEN_DIRECTION sen_direction[CTL_SEN_ID_MAX] = {
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE},
	{FALSE, FALSE}
};

static SEN_POWER sen_power[CTL_SEN_ID_MAX] = {
	//C_GPIO:+0x0; P_GPIO:+0x20; S_GPIO:+0x40; L_GPIO:0x60
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1},
	{CTL_SEN_CLK_SEL_SIEMCLK, CTL_SEN_IGNORE, 0x44, 1, 1}
};

static SEN_I2C sen_i2c[CTL_SEN_ID_MAX] = {
	{SEN_I2C_ID_2, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR},
	{SEN_I2C_ID_1, SEN_I2C_ADDR}
};

static CTL_SENDRV_GET_ATTR_BASIC_PARAM basic_param = {
	SEN_SC5336P_MODULE_NAME,
	CTL_SEN_VENDOR_OTHERS,
	SEN_MAX_MODE,
	CTL_SEN_SUPPORT_PROPERTY_MIRROR|CTL_SEN_SUPPORT_PROPERTY_FLIP|CTL_SEN_SUPPORT_PROPERTY_CHGFPS,
	0
};

static CTL_SENDRV_GET_ATTR_SIGNAL_PARAM signal_param = {
	CTL_SEN_SIGNAL_MASTER,
	{CTL_SEN_ACTIVE_HIGH, CTL_SEN_ACTIVE_HIGH, CTL_SEN_PHASE_RISING, CTL_SEN_PHASE_RISING, CTL_SEN_PHASE_RISING}
};

static CTL_SENDRV_I2C i2c = {
	{
		{CTL_SEN_I2C_W_ADDR_DFT,     0x60},
		{CTL_SEN_I2C_W_ADDR_OPTION1, 0xFF},
		{CTL_SEN_I2C_W_ADDR_OPTION2, 0xFF},
		{CTL_SEN_I2C_W_ADDR_OPTION3, 0xFF},
		{CTL_SEN_I2C_W_ADDR_OPTION4, 0xFF},
		{CTL_SEN_I2C_W_ADDR_OPTION5, 0xFF}
	}
};

static CTL_SENDRV_GET_SPEED_PARAM speed_param[SEN_MAX_MODE] = {
	{
		CTL_SEN_MODE_1,
		CTL_SEN_SIEMCLK_SRC_DFT,
		27000000,
		172800000,
		86400000
	}
};

static CTL_SENDRV_GET_MODE_MIPI_PARAM mipi_param[SEN_MAX_MODE] = {
	{
		CTL_SEN_MODE_1,
		CTL_SEN_CLKLANE_1,
		CTL_SEN_DATALANE_2,
		{ {CTL_SEN_MIPI_MANUAL_NONE, 0}, {CTL_SEN_MIPI_MANUAL_NONE, 0}, {CTL_SEN_MIPI_MANUAL_NONE, 0} },
		0,
		{0, 0, 0, 0},
		SEN_BIT_OFS_NONE
	}
};

/*
 * HTS 3200 is 0x320c/0x320d (1600) doubled, as Ingenic's driver reads it
 * back; at 172.8 MHz that is 18.5 us a row, and VTS 1800 rows is 30 fps.
 */
static CTL_SENDRV_GET_MODE_BASIC_PARAM mode_basic_param[SEN_MAX_MODE] = {
	{
		CTL_SEN_MODE_1,
		CTL_SEN_IF_TYPE_MIPI,
		CTL_SEN_DATA_FMT_RGB,
		CTL_SEN_MODE_LINEAR,
		3000,
		1,
		CTL_SEN_STPIX_B,
		CTL_SEN_PIXDEPTH_10BIT,
		CTL_SEN_FMT_POGRESSIVE,
		{2880, 1620},
		{{0, 0, 2880, 1620}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
		{2880, 1620},
		{0, 3200, 0, 1800},
		CTL_SEN_RATIO(16, 9),
		{1000, MAX_GAIN_RATIO},
		100
	}
};

/*
 * Ingenic's sequence, minus its 24 MHz PLL dividers (0x36eb-0x36ed,
 * 0x37fb-0x37fd) and with the final 0x36e9/0x37f9 at their 27 MHz value.
 */
static CTL_SEN_CMD sc5336p_mode_1[] = {
	{0x0103, 1, {0x01, 0x0}},
	{0x36e9, 1, {0x80, 0x0}},
	{0x37f9, 1, {0x80, 0x0}},
	{0x301f, 1, {0x08, 0x0}},
	{0x320e, 1, {0x07, 0x0}},
	{0x320f, 1, {0x08, 0x0}},
	{0x3213, 1, {0x04, 0x0}},
	{0x3241, 1, {0x00, 0x0}},
	{0x3243, 1, {0x01, 0x0}},
	{0x3248, 1, {0x02, 0x0}},
	{0x3249, 1, {0x07, 0x0}},
	{0x3253, 1, {0x10, 0x0}},
	{0x3258, 1, {0x08, 0x0}},
	{0x3301, 1, {0x06, 0x0}},
	{0x3305, 1, {0x00, 0x0}},
	{0x3306, 1, {0x58, 0x0}},
	{0x3308, 1, {0x08, 0x0}},
	{0x3309, 1, {0xf0, 0x0}},
	{0x330a, 1, {0x00, 0x0}},
	{0x330b, 1, {0xc8, 0x0}},
	{0x3314, 1, {0x14, 0x0}},
	{0x331f, 1, {0xe1, 0x0}},
	{0x3321, 1, {0x10, 0x0}},
	{0x3327, 1, {0x14, 0x0}},
	{0x3328, 1, {0x0b, 0x0}},
	{0x3329, 1, {0x0e, 0x0}},
	{0x3333, 1, {0x10, 0x0}},
	{0x3334, 1, {0x40, 0x0}},
	{0x3356, 1, {0x10, 0x0}},
	{0x3364, 1, {0x5e, 0x0}},
	{0x338f, 1, {0x80, 0x0}},
	{0x3390, 1, {0x09, 0x0}},
	{0x3391, 1, {0x0b, 0x0}},
	{0x3392, 1, {0x0f, 0x0}},
	{0x3393, 1, {0x10, 0x0}},
	{0x3394, 1, {0x16, 0x0}},
	{0x3395, 1, {0x98, 0x0}},
	{0x3396, 1, {0x08, 0x0}},
	{0x3397, 1, {0x09, 0x0}},
	{0x3398, 1, {0x0f, 0x0}},
	{0x3399, 1, {0x0a, 0x0}},
	{0x339a, 1, {0x18, 0x0}},
	{0x339b, 1, {0x60, 0x0}},
	{0x339c, 1, {0xff, 0x0}},
	{0x33ad, 1, {0x0c, 0x0}},
	{0x33ae, 1, {0xa0, 0x0}},
	{0x33af, 1, {0xd0, 0x0}},
	{0x33b1, 1, {0xa0, 0x0}},
	{0x33b2, 1, {0x38, 0x0}},
	{0x33b3, 1, {0x18, 0x0}},
	{0x33f8, 1, {0x00, 0x0}},
	{0x33f9, 1, {0x68, 0x0}},
	{0x33fa, 1, {0x00, 0x0}},
	{0x33fb, 1, {0x78, 0x0}},
	{0x33fc, 1, {0x0b, 0x0}},
	{0x33fd, 1, {0x1f, 0x0}},
	{0x349f, 1, {0x03, 0x0}},
	{0x34a6, 1, {0x0b, 0x0}},
	{0x34a7, 1, {0x1f, 0x0}},
	{0x34a8, 1, {0x08, 0x0}},
	{0x34a9, 1, {0x08, 0x0}},
	{0x34aa, 1, {0x00, 0x0}},
	{0x34ab, 1, {0xd8, 0x0}},
	{0x34ac, 1, {0x00, 0x0}},
	{0x34ad, 1, {0xe8, 0x0}},
	{0x34f8, 1, {0x3f, 0x0}},
	{0x34f9, 1, {0x08, 0x0}},
	{0x3630, 1, {0xc0, 0x0}},
	{0x3631, 1, {0x83, 0x0}},
	{0x3632, 1, {0x54, 0x0}},
	{0x3633, 1, {0x33, 0x0}},
	{0x3638, 1, {0xcf, 0x0}},
	{0x363f, 1, {0xc0, 0x0}},
	{0x3641, 1, {0x08, 0x0}},
	{0x3670, 1, {0x56, 0x0}},
	{0x3674, 1, {0xd0, 0x0}},
	{0x3675, 1, {0xa0, 0x0}},
	{0x3676, 1, {0xa0, 0x0}},
	{0x3677, 1, {0x83, 0x0}},
	{0x3678, 1, {0x86, 0x0}},
	{0x3679, 1, {0x8a, 0x0}},
	{0x367c, 1, {0x08, 0x0}},
	{0x367d, 1, {0x0f, 0x0}},
	{0x367e, 1, {0x08, 0x0}},
	{0x367f, 1, {0x0f, 0x0}},
	{0x3696, 1, {0x22, 0x0}},
	{0x3697, 1, {0x33, 0x0}},
	{0x3698, 1, {0x24, 0x0}},
	{0x36a0, 1, {0x09, 0x0}},
	{0x36a1, 1, {0x0f, 0x0}},
	{0x36b0, 1, {0x85, 0x0}},
	{0x36b1, 1, {0x8a, 0x0}},
	{0x36b2, 1, {0x95, 0x0}},
	{0x36b3, 1, {0xa6, 0x0}},
	{0x36b4, 1, {0x09, 0x0}},
	{0x36b5, 1, {0x0b, 0x0}},
	{0x36b6, 1, {0x0f, 0x0}},
	{0x36ea, 1, {0x0c, 0x0}},
	{0x370f, 1, {0x01, 0x0}},
	{0x3721, 1, {0x6c, 0x0}},
	{0x3722, 1, {0x89, 0x0}},
	{0x3724, 1, {0x21, 0x0}},
	{0x3725, 1, {0xb4, 0x0}},
	{0x3727, 1, {0x14, 0x0}},
	{0x3771, 1, {0x89, 0x0}},
	{0x3772, 1, {0x89, 0x0}},
	{0x3773, 1, {0xc9, 0x0}},
	{0x377a, 1, {0x0b, 0x0}},
	{0x377b, 1, {0x1f, 0x0}},
	{0x37fa, 1, {0x0c, 0x0}},
	{0x3900, 1, {0x0d, 0x0}},
	{0x3901, 1, {0x00, 0x0}},
	{0x3904, 1, {0x04, 0x0}},
	{0x3905, 1, {0x8c, 0x0}},
	{0x391d, 1, {0x04, 0x0}},
	{0x391e, 1, {0x01, 0x0}},
	{0x391f, 1, {0x49, 0x0}},
	{0x3926, 1, {0x21, 0x0}},
	{0x3933, 1, {0x80, 0x0}},
	{0x3934, 1, {0x05, 0x0}},
	{0x3935, 1, {0x00, 0x0}},
	{0x3936, 1, {0x73, 0x0}},
	{0x3937, 1, {0x79, 0x0}},
	{0x3938, 1, {0x78, 0x0}},
	{0x3939, 1, {0x00, 0x0}},
	{0x393a, 1, {0x00, 0x0}},
	{0x393b, 1, {0x00, 0x0}},
	{0x393c, 1, {0x10, 0x0}},
	{0x39dc, 1, {0x02, 0x0}},
	{0x3e00, 1, {0x00, 0x0}},
	{0x3e01, 1, {0x70, 0x0}},
	{0x3e02, 1, {0x00, 0x0}},
	{0x3e09, 1, {0x00, 0x0}},
	{0x440d, 1, {0x10, 0x0}},
	{0x440e, 1, {0x02, 0x0}},
	{0x450d, 1, {0x18, 0x0}},
	{0x4819, 1, {0x0b, 0x0}},
	{0x481b, 1, {0x06, 0x0}},
	{0x481d, 1, {0x17, 0x0}},
	{0x481f, 1, {0x05, 0x0}},
	{0x4821, 1, {0x0b, 0x0}},
	{0x4823, 1, {0x06, 0x0}},
	{0x4825, 1, {0x05, 0x0}},
	{0x4827, 1, {0x05, 0x0}},
	{0x4829, 1, {0x09, 0x0}},
	{0x5780, 1, {0x76, 0x0}},
	{0x5784, 1, {0x08, 0x0}},
	{0x5785, 1, {0x04, 0x0}},
	{0x5787, 1, {0x0a, 0x0}},
	{0x5788, 1, {0x0a, 0x0}},
	{0x5789, 1, {0x08, 0x0}},
	{0x578a, 1, {0x0a, 0x0}},
	{0x578b, 1, {0x0a, 0x0}},
	{0x578c, 1, {0x08, 0x0}},
	{0x578d, 1, {0x40, 0x0}},
	{0x5790, 1, {0x08, 0x0}},
	{0x5791, 1, {0x04, 0x0}},
	{0x5792, 1, {0x04, 0x0}},
	{0x5793, 1, {0x08, 0x0}},
	{0x5794, 1, {0x04, 0x0}},
	{0x5795, 1, {0x04, 0x0}},
	{0x5799, 1, {0x46, 0x0}},
	{0x579a, 1, {0x77, 0x0}},
	{0x57a1, 1, {0x04, 0x0}},
	{0x57a8, 1, {0xd2, 0x0}},
	{0x57aa, 1, {0x2a, 0x0}},
	{0x57ab, 1, {0x7f, 0x0}},
	{0x57ac, 1, {0x00, 0x0}},
	{0x57ad, 1, {0x00, 0x0}},
	{0x5ae0, 1, {0xfe, 0x0}},
	{0x5ae1, 1, {0x40, 0x0}},
	{0x5ae2, 1, {0x38, 0x0}},
	{0x5ae3, 1, {0x30, 0x0}},
	{0x5ae4, 1, {0x0c, 0x0}},
	{0x5ae5, 1, {0x38, 0x0}},
	{0x5ae6, 1, {0x30, 0x0}},
	{0x5ae7, 1, {0x28, 0x0}},
	{0x5ae8, 1, {0x3f, 0x0}},
	{0x5ae9, 1, {0x34, 0x0}},
	{0x5aea, 1, {0x2c, 0x0}},
	{0x5aeb, 1, {0x3f, 0x0}},
	{0x5aec, 1, {0x34, 0x0}},
	{0x5aed, 1, {0x2c, 0x0}},
	{0x36e9, 1, {0x44, 0x0}},
	{0x37f9, 1, {0x44, 0x0}},
	{SEN_CMD_SETVD, 1, {0x00, 0x0}},
	{SEN_CMD_PRESET, 1, {0x00, 0x0}},
	{SEN_CMD_DIRECTION, 1, {0x00, 0x0}},
	{0x0100, 1, {0x01, 0x0}}
};


static UINT32 cur_sen_mode[CTL_SEN_ID_MAX] = {CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1, CTL_SEN_MODE_1};
static UINT32 cur_fps[CTL_SEN_ID_MAX] = {0};
static UINT32 chgmode_fps[CTL_SEN_ID_MAX] = {0};
static UINT32 power_ctrl_mclk[CTL_SEN_CLK_SEL_MAX] = {0};
static UINT32 reset_ctrl_count[CTL_SEN_ID_MAX] = {0};
static UINT32 pwdn_ctrl_count[CTL_SEN_ID_MAX] = {0};
static ISP_SENSOR_CTRL sensor_ctrl_last[CTL_SEN_ID_MAX] = {0};
static ISP_SENSOR_PRESET_CTRL preset_ctrl[CTL_SEN_ID_MAX] = {0};
static UINT32 compensation_ratio[CTL_SEN_ID_MAX][ISP_SEN_MFRAME_MAX_NUM] = {0};
static INT32 is_fastboot[CTL_SEN_ID_MAX];
static UINT32 fastboot_i2c_id[CTL_SEN_ID_MAX];
static UINT32 fastboot_i2c_addr[CTL_SEN_ID_MAX];
static BOOL i2c_valid[CTL_SEN_ID_MAX];

static CTL_SEN_DRV_TAB sc5336p_sen_drv_tab = {
	sen_open_sc5336p,
	sen_close_sc5336p,
	sen_sleep_sc5336p,
	sen_wakeup_sc5336p,
	sen_write_reg_sc5336p,
	sen_read_reg_sc5336p,
	sen_chg_mode_sc5336p,
	sen_chg_fps_sc5336p,
	sen_set_info_sc5336p,
	sen_get_info_sc5336p,
};

static CTL_SEN_DRV_TAB *sen_get_drv_tab_sc5336p(void)
{
	return &sc5336p_sen_drv_tab;
}

static void sen_pwr_ctrl_sc5336p(CTL_SEN_ID id, CTL_SEN_PWR_CTRL_FLAG flag, CTL_SEN_CLK_CB clk_cb)
{
	UINT32 i = 0;
	UINT32 reset_count = 0, pwdn_count = 0;
	DBG_IND("enter flag %d \r\n", flag);

	if ((flag == CTL_SEN_PWR_CTRL_TURN_ON) && ((!is_fastboot[id]) || (fastboot_i2c_id[id] != sen_i2c[id].id) || (fastboot_i2c_addr[id] != sen_i2c[id].addr))) {

		if (sen_power[id].pwdn_pin != CTL_SEN_IGNORE) {
			for ( i = 0; i < CTL_SEN_ID_MAX ; i++ ) {
				if ( pwdn_ctrl_count[i] == (sen_power[id].pwdn_pin)) {
					pwdn_count++;
				}
			}
			pwdn_ctrl_count[id] = (sen_power[id].pwdn_pin);

			if (!pwdn_count) {
				gpio_direction_output((sen_power[id].pwdn_pin), 0);
				gpio_set_value((sen_power[id].pwdn_pin), 0);
				gpio_set_value((sen_power[id].pwdn_pin), 1);
			}
		}

		if (clk_cb != NULL) {
			if (sen_power[id].mclk != CTL_SEN_IGNORE) {
				if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK ) {
					power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK] += 1;
				} else if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK2) {
					power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK2] += 1;
				} else { //CTL_SEN_CLK_SEL_SIEMCLK3
					power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK3] += 1;
				}
				if (1 == (power_ctrl_mclk[sen_power[id].mclk])) {
					clk_cb(sen_power[id].mclk, TRUE);
				}
			}
		}

		if (sen_power[id].rst_pin != CTL_SEN_IGNORE) {
			vos_util_delay_ms(sen_power[id].stable_time);
			for ( i = 0; i < CTL_SEN_ID_MAX ; i++ ) {
				if ( reset_ctrl_count[i] == (sen_power[id].rst_pin)) {
					reset_count++;
				}
			}
			reset_ctrl_count[id] = (sen_power[id].rst_pin);

			if (!reset_count) {
				gpio_direction_output((sen_power[id].rst_pin), 0);
				gpio_set_value((sen_power[id].rst_pin), 0);
				vos_util_delay_ms(sen_power[id].rst_time);
				gpio_set_value((sen_power[id].rst_pin), 1);
				vos_util_delay_ms(sen_power[id].stable_time);
			}
		}
	}

	if (flag == CTL_SEN_PWR_CTRL_TURN_OFF) {
		
		if (sen_power[id].pwdn_pin != CTL_SEN_IGNORE) {
			pwdn_ctrl_count[id] = 0;

			for ( i = 0; i < CTL_SEN_ID_MAX ; i++ ) {
				if ( pwdn_ctrl_count[i] == (sen_power[id].pwdn_pin)) {
					pwdn_count++;
				}
			}

			if (!pwdn_count) {
				gpio_direction_output((sen_power[id].pwdn_pin), 0);
				gpio_set_value((sen_power[id].pwdn_pin), 0);
			}
		}

		if (sen_power[id].rst_pin != CTL_SEN_IGNORE) {
			reset_ctrl_count[id] = 0;

			for ( i = 0; i < CTL_SEN_ID_MAX ; i++ ) {
				if ( reset_ctrl_count[i] == (sen_power[id].rst_pin)) {
					reset_count++;
				}
			}

			if (!reset_count) {
				gpio_direction_output((sen_power[id].rst_pin), 0);
				gpio_set_value((sen_power[id].rst_pin), 0);
				vos_util_delay_ms(sen_power[id].stable_time);
			}
		}
		
		if (clk_cb != NULL) {
			if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK ) {
				power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK] -= 1;
			} else if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK2) {
				power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK2] -= 1;
			} else { //CTL_SEN_CLK_SEL_SIEMCLK3
				power_ctrl_mclk[CTL_SEN_CLK_SEL_SIEMCLK3] -= 1;
			}
			if (!power_ctrl_mclk[sen_power[id].mclk]) {	
				clk_cb(sen_power[id].mclk, FALSE);
			}
		}
	}
}

static CTL_SEN_CMD sen_set_cmd_info_sc5336p(UINT32 addr, UINT32 data_length, UINT32 data0, UINT32 data1)
{
	CTL_SEN_CMD cmd;

	cmd.addr = addr;
	cmd.data_len = data_length;
	cmd.data[0] = data0;
	cmd.data[1] = data1;
	return cmd;
}

#if defined(__KERNEL__)
static void sen_load_cfg_from_compatible_sc5336p(struct device_node *of_node)
{
	DBG_DUMP("compatible valid, using peri-dev.dtsi \r\n");
	sen_common_load_cfg_preset_compatible(of_node, &sen_preset);
	sen_common_load_cfg_direction_compatible(of_node, &sen_direction);
	sen_common_load_cfg_power_compatible(of_node, &sen_power);
	sen_common_load_cfg_i2c_compatible(of_node, &sen_i2c);
}
#endif

static ER sen_open_sc5336p(CTL_SEN_ID id)
{
	ER rt = E_OK;

	#if defined(__KERNEL__)
	sen_i2c_reg_cb(sen_load_cfg_from_compatible_sc5336p);
	#endif

	preset_ctrl[id].mode = ISP_SENSOR_PRESET_DEFAULT;
	i2c_valid[id] = TRUE;
	if ((!is_fastboot[id]) || (fastboot_i2c_id[id] != sen_i2c[id].id) || (fastboot_i2c_addr[id] != sen_i2c[id].addr)) {
		rt = sen_i2c_init_driver(id, &sen_i2c[id]);

		if (rt != E_OK) {
			i2c_valid[id] = FALSE;

			DBG_ERR("init. i2c driver fail (%d) \r\n", id);
		}
	}

	return rt;
}

static ER sen_close_sc5336p(CTL_SEN_ID id)
{
	if ((!is_fastboot[id]) || (fastboot_i2c_id[id] != sen_i2c[id].id) || (fastboot_i2c_addr[id] != sen_i2c[id].addr)) {
		if (i2c_valid[id]) {
			sen_i2c_remove_driver(id);
		}
	} else {
		is_fastboot[id] = 0;
		#if defined(__KERNEL__)
		isp_builtin_uninit_i2c(id);
		#endif
	}

	i2c_valid[id] = FALSE;

	return E_OK;
}

static ER sen_sleep_sc5336p(CTL_SEN_ID id)
{
	DBG_IND("enter \r\n");
	return E_OK;
}

static ER sen_wakeup_sc5336p(CTL_SEN_ID id)
{
	DBG_IND("enter \r\n");
	return E_OK;
}

static ER sen_write_reg_sc5336p(CTL_SEN_ID id, CTL_SEN_CMD *cmd)
{
	struct i2c_msg msgs;
	unsigned char buf[3];
	int i;

	if (!i2c_valid[id]) {
		return E_NOSPT;
	}

	buf[0]     = (cmd->addr >> 8) & 0xFF;
	buf[1]     = cmd->addr & 0xFF;
	buf[2]     = cmd->data[0] & 0xFF;
	msgs.addr  = sen_i2c[id].addr;
	msgs.flags = 0;
	msgs.len   = 3;
	msgs.buf   = buf;

	if ((!is_fastboot[id]) || (fastboot_i2c_id[id] != sen_i2c[id].id) || (fastboot_i2c_addr[id] != sen_i2c[id].addr)) {
		i = 0;
		while(1){
			if (sen_i2c_transfer(id, &msgs, 1) == 0)
				break;
			i++;
			if (i == 5)
				return E_SYS;
		}
	} else {
		#if defined(__KERNEL__)
		isp_builtin_set_transfer_i2c(id, &msgs, 1);
		#endif
	}

	return E_OK;
}

static ER sen_read_reg_sc5336p(CTL_SEN_ID id, CTL_SEN_CMD *cmd)
{
	struct i2c_msg  msgs[2];
	unsigned char   tmp[2], tmp2[2];
	int i;

	if (!i2c_valid[id]) {
		return E_NOSPT;
	}

	tmp[0]        = (cmd->addr >> 8) & 0xFF;
	tmp[1]        = cmd->addr & 0xFF;
	msgs[0].addr  = sen_i2c[id].addr;
	msgs[0].flags = 0;
	msgs[0].len   = 2;
	msgs[0].buf   = tmp;

	tmp2[0]       = 0;
	msgs[1].addr  = sen_i2c[id].addr;
	msgs[1].flags = 1;
	msgs[1].len   = 1;
	msgs[1].buf   = tmp2;

	if ((!is_fastboot[id]) || (fastboot_i2c_id[id] != sen_i2c[id].id) || (fastboot_i2c_addr[id] != sen_i2c[id].addr)) {
		i = 0;
		while(1){
			if (sen_i2c_transfer(id, msgs, 2) == 0)
				break;
			i++;
			if (i == 5)
				return E_SYS;
		}
	} else {
		#if defined(__KERNEL__)
		isp_builtin_set_transfer_i2c(id, msgs, 2);
		#endif
	}

	cmd->data[0] = tmp2[0];

	return E_OK;
}

static UINT32 sen_get_cmd_tab_sc5336p(CTL_SEN_MODE mode, CTL_SEN_CMD **cmd_tab)
{
	switch (mode) {
	case CTL_SEN_MODE_1:
		*cmd_tab = sc5336p_mode_1;
		return sizeof(sc5336p_mode_1) / sizeof(CTL_SEN_CMD);

	default:
		DBG_ERR("sensor mode %d no cmd table\r\n", mode);
		*cmd_tab = NULL;
		return 0;
	}
}

static const UINT32 sc5336p_rev0[][2] = {
	{0x3258, 0x0c}, {0x3249, 0x0b}, {0x3934, 0x0a}, {0x3935, 0x00}, {0x3937, 0x75}, {0, 0}
};

static const UINT32 sc5336p_rev3[][2] = {
	{0x3258, 0x08}, {0x3249, 0x07}, {0x3934, 0x05}, {0x3935, 0x07}, {0x3937, 0x74}, {0, 0}
};

static ER sen_write_list_sc5336p(CTL_SEN_ID id, const UINT32 (*list)[2])
{
	CTL_SEN_CMD cmd;
	ER rt = E_OK;

	for (; list[0][0]; list++) {
		cmd = sen_set_cmd_info_sc5336p(list[0][0], 1, list[0][1], 0x0);
		rt |= sen_write_reg_sc5336p(id, &cmd);
	}
	return rt;
}

static ER sen_chg_mode_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CHGMODE_OBJ chgmode_obj)
{
	ISP_SENSOR_CTRL sensor_ctrl = {0};
	CTL_SEN_CMD *p_cmd_list = NULL, cmd;
	CTL_SEN_FLIP flip = CTL_SEN_FLIP_NONE;
	UINT32 sensor_vd;
	UINT32 idx, cmd_num = 0;
	UINT32 temp_reg = 0;
	ER rt = E_OK;

	cur_sen_mode[id] = chgmode_obj.mode;
	
	if (is_fastboot[id]) {
		#if defined(__KERNEL__)
		ISP_BUILTIN_SENSOR_CTRL *p_sensor_ctrl_temp;

		p_sensor_ctrl_temp = isp_builtin_get_sensor_gain(id);
		sensor_ctrl.gain_ratio[0] = p_sensor_ctrl_temp->gain_ratio[0];
		sensor_ctrl.gain_ratio[1] = p_sensor_ctrl_temp->gain_ratio[1];
		p_sensor_ctrl_temp = isp_builtin_get_sensor_expt(id);
		sensor_ctrl.exp_time[0] = p_sensor_ctrl_temp->exp_time[0];
		sensor_ctrl.exp_time[1] = p_sensor_ctrl_temp->exp_time[1];
		sen_set_chgmode_fps_sc5336p(id, isp_builtin_get_chgmode_fps(id));
		sen_set_cur_fps_sc5336p(id, isp_builtin_get_chgmode_fps(id));
		sen_set_gain_sc5336p(id, &sensor_ctrl);
		sen_set_expt_sc5336p(id, &sensor_ctrl);
		#endif
		preset_ctrl[id].mode = ISP_SENSOR_PRESET_CHGMODE;

		return E_OK;
	}

	// get & set sensor cmd table
	cmd_num = sen_get_cmd_tab_sc5336p(chgmode_obj.mode, &p_cmd_list);
	if (p_cmd_list == NULL) {
		DBG_ERR("%s: SenMode(%d) out of range!!! \r\n", __func__, chgmode_obj.mode);
		return E_SYS;
	}

	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_CHGFPS) {
		sensor_vd = sen_calc_chgmode_vd_sc5336p(id, chgmode_obj.frame_rate);
	} else {
		DBG_WRN(" not support fps adjust \r\n");
		sen_set_cur_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
		sen_set_chgmode_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
		sensor_vd = mode_basic_param[cur_sen_mode[id]].signal_info.vd_period;
	}

	for (idx = 0; idx < cmd_num; idx++) {
		if (p_cmd_list[idx].addr == SEN_CMD_DELAY) {
			vos_util_delay_ms((p_cmd_list[idx].data[0] & 0xFF) | ((p_cmd_list[idx].data[1] & 0xFF) << 8));
		} else if (p_cmd_list[idx].addr == SEN_CMD_SETVD) {
			cmd = sen_set_cmd_info_sc5336p(0x320E, 1, (sensor_vd >> 8) & 0x7F, 0x00);
			rt |= sen_write_reg_sc5336p(id, &cmd);
			cmd = sen_set_cmd_info_sc5336p(0x320F, 1, sensor_vd & 0xFF, 0x00);
			rt |= sen_write_reg_sc5336p(id, &cmd);
			//
			/*
			 * Two silicon revisions, told apart by 0x3040, want
			 * different analog settings (Ingenic's driver).
			 */
			cmd = sen_set_cmd_info_sc5336p(0x3040, 1, 0x0, 0x0);
			rt |= sen_read_reg_sc5336p(id, &cmd);
			temp_reg = cmd.data[0];
			if (0x00 == temp_reg) {
				rt |= sen_write_list_sc5336p(id, sc5336p_rev0);
			} else if (0x03 == temp_reg) {
				rt |= sen_write_list_sc5336p(id, sc5336p_rev3);
			}
		} else if (p_cmd_list[idx].addr == SEN_CMD_PRESET) {
			switch (preset_ctrl[id].mode) {
				default:
				case ISP_SENSOR_PRESET_DEFAULT:
					sensor_ctrl.gain_ratio[0] = sen_preset[id].gain_ratio;
					sensor_ctrl.exp_time[0] = sen_preset[id].expt_time;
					if (mode_basic_param[cur_sen_mode[id]].frame_num == 2) {
						sensor_ctrl.exp_time[1] = sen_preset[id].expt_time >> 3;
					}
					break;

				case ISP_SENSOR_PRESET_CHGMODE:
					memcpy(&sensor_ctrl, &sensor_ctrl_last[id], sizeof(ISP_SENSOR_CTRL));
					break;

				case ISP_SENSOR_PRESET_AE:
					sensor_ctrl.exp_time[0] = preset_ctrl[id].exp_time[0];
					sensor_ctrl.exp_time[1] = preset_ctrl[id].exp_time[1];
					sensor_ctrl.gain_ratio[0] = preset_ctrl[id].gain_ratio[0];
					sensor_ctrl.gain_ratio[1] = preset_ctrl[id].gain_ratio[1];
				break;
			}

			sen_set_gain_sc5336p(id, &sensor_ctrl);
			sen_set_expt_sc5336p(id, &sensor_ctrl);
		} else if (p_cmd_list[idx].addr == SEN_CMD_DIRECTION) {
			if (sen_direction[id].mirror) {
				flip |= CTL_SEN_FLIP_H;
			}
			if (sen_direction[id].flip) {
				flip |= CTL_SEN_FLIP_V;
			}
			sen_set_flip_sc5336p(id, &flip);
		} else {
			cmd = sen_set_cmd_info_sc5336p(p_cmd_list[idx].addr, p_cmd_list[idx].data_len, p_cmd_list[idx].data[0], p_cmd_list[idx].data[1]);
			rt |= sen_write_reg_sc5336p(id, &cmd);
		}
	}

	preset_ctrl[id].mode = ISP_SENSOR_PRESET_CHGMODE;

	if (rt != E_OK) {
		DBG_ERR("write register error %d \r\n", (INT)rt);
		return rt;
	}

	return E_OK;
}

static ER sen_chg_fps_sc5336p(CTL_SEN_ID id, UINT32 fps)
{
	CTL_SEN_CMD cmd;
	UINT32 sensor_vd;
	ER rt = E_OK;

	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_CHGFPS) {
		sensor_vd = sen_calc_chgmode_vd_sc5336p(id, fps);
	} else {
		DBG_WRN(" not support fps adjust \r\n");
		sen_set_cur_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
		sen_set_chgmode_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
		sensor_vd = mode_basic_param[cur_sen_mode[id]].signal_info.vd_period;
	}

	cmd = sen_set_cmd_info_sc5336p(0x320E, 1, (sensor_vd >> 8) & 0x7F, 0x00);
	rt |= sen_write_reg_sc5336p(id, &cmd);
	cmd = sen_set_cmd_info_sc5336p(0x320F, 1, sensor_vd & 0xFF, 0x00);
	rt |= sen_write_reg_sc5336p(id, &cmd);

	return rt;
}

static ER sen_set_info_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CFGID drv_cfg_id, void *data)
{
	switch (drv_cfg_id) {
	case CTL_SENDRV_CFGID_SET_EXPT:
		sen_set_expt_sc5336p(id, data);
		break;
	case CTL_SENDRV_CFGID_SET_GAIN:
		sen_set_gain_sc5336p(id, data);
		break;
	case CTL_SENDRV_CFGID_FLIP_TYPE:
		sen_set_flip_sc5336p(id, (CTL_SEN_FLIP *)(data));
		break;
	case CTL_SENDRV_CFGID_USER_DEFINE1:
		sen_set_preset_sc5336p(id, (ISP_SENSOR_PRESET_CTRL *)(data));
		break;
	default:
		return E_NOSPT;
	}
	return E_OK;
}

static ER sen_get_info_sc5336p(CTL_SEN_ID id, CTL_SENDRV_CFGID drv_cfg_id, void *data)
{
	ER rt = E_OK;

	switch (drv_cfg_id) {
	case CTL_SENDRV_CFGID_GET_EXPT:
		sen_get_expt_sc5336p(id, data);
		break;
	case CTL_SENDRV_CFGID_GET_GAIN:
		sen_get_gain_sc5336p(id, data);
		break;
	case CTL_SENDRV_CFGID_GET_ATTR_BASIC:
		sen_get_attr_basic_sc5336p((CTL_SENDRV_GET_ATTR_BASIC_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_ATTR_SIGNAL:
		sen_get_attr_signal_sc5336p((CTL_SENDRV_GET_ATTR_SIGNAL_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_ATTR_CMDIF:
		rt = sen_get_attr_cmdif_sc5336p(id, (CTL_SENDRV_GET_ATTR_CMDIF_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_ATTR_IF:
		rt = sen_get_attr_if_sc5336p((CTL_SENDRV_GET_ATTR_IF_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_FPS:
		sen_get_fps_sc5336p(id, (CTL_SENDRV_GET_FPS_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_SPEED:
		sen_get_speed_sc5336p(id, (CTL_SENDRV_GET_SPEED_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_MODE_BASIC:
		sen_get_mode_basic_sc5336p((CTL_SENDRV_GET_MODE_BASIC_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_MODE_MIPI:
		sen_get_mode_mipi_sc5336p((CTL_SENDRV_GET_MODE_MIPI_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_MODESEL:
		sen_get_modesel_sc5336p((CTL_SENDRV_GET_MODESEL_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_GET_MODE_ROWTIME:
		sen_get_rowtime_sc5336p(id, (CTL_SENDRV_GET_MODE_ROWTIME_PARAM *)(data));
		break;
	case CTL_SENDRV_CFGID_FLIP_TYPE:
		rt = sen_get_flip_sc5336p(id, (CTL_SEN_FLIP *)(data));
		break;
	case CTL_SENDRV_CFGID_USER_DEFINE2:
		sen_get_min_expt_sc5336p(id, data);
		break;
	default:
		rt = E_NOSPT;
	}
	return rt;
}

static UINT32 sen_calc_chgmode_vd_sc5336p(CTL_SEN_ID id, UINT32 fps)
{
	UINT32 sensor_vd;

	if (1 > fps) {
		DBG_ERR("sensor fps can not small than (%d),change to dft sensor fps (%d) \r\n", fps, mode_basic_param[cur_sen_mode[id]].dft_fps);	
		fps = mode_basic_param[cur_sen_mode[id]].dft_fps;
	}
	sensor_vd = (mode_basic_param[cur_sen_mode[id]].signal_info.vd_period) * (mode_basic_param[cur_sen_mode[id]].dft_fps) / fps;

	sen_set_chgmode_fps_sc5336p(id, fps);
	sen_set_cur_fps_sc5336p(id, fps);

	if (sensor_vd > MAX_VD_PERIOD) {
		DBG_ERR("sensor vd out of sensor driver range (%d) \r\n", sensor_vd);
		sensor_vd = MAX_VD_PERIOD;
		fps = (mode_basic_param[cur_sen_mode[id]].signal_info.vd_period) * (mode_basic_param[cur_sen_mode[id]].dft_fps) / sensor_vd;
		sen_set_chgmode_fps_sc5336p(id, fps);
		sen_set_cur_fps_sc5336p(id, fps);
	}

	if(sensor_vd < (mode_basic_param[cur_sen_mode[id]].signal_info.vd_period)) {
		DBG_ERR("sensor vd out of sensor driver range (%d) \r\n", sensor_vd);
		sensor_vd = mode_basic_param[cur_sen_mode[id]].signal_info.vd_period;
		sen_set_chgmode_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
		sen_set_cur_fps_sc5336p(id, mode_basic_param[cur_sen_mode[id]].dft_fps);
	}

	return sensor_vd;
}

static UINT32 sen_calc_exp_vd_sc5336p(CTL_SEN_ID id, UINT32 fps)
{
	UINT32 sensor_vd;

	if (1 > fps) {
		DBG_ERR("sensor fps can not small than (%d),change to dft sensor fps (%d) \r\n", fps, mode_basic_param[cur_sen_mode[id]].dft_fps);	
		fps = mode_basic_param[cur_sen_mode[id]].dft_fps;
	}
	sensor_vd = (mode_basic_param[cur_sen_mode[id]].signal_info.vd_period) * (mode_basic_param[cur_sen_mode[id]].dft_fps) / fps;

	if (sensor_vd > MAX_VD_PERIOD) {
		DBG_ERR("sensor vd out of sensor driver range (%d) \r\n", sensor_vd);
		sensor_vd = MAX_VD_PERIOD;
	
	}

	if(sensor_vd < (mode_basic_param[cur_sen_mode[id]].signal_info.vd_period)) {
		DBG_ERR("sensor vd out of sensor driver range (%d) \r\n", sensor_vd);
		sensor_vd = mode_basic_param[cur_sen_mode[id]].signal_info.vd_period;
	}

	return sensor_vd;
}

static void sen_set_gain_sc5336p(CTL_SEN_ID id, void *param)
{
	static const UINT32 coarse_reg[] = {0x00, 0x08, 0x09, 0x0b, 0x0f, 0x1f};
	ISP_SENSOR_CTRL *sensor_ctrl = (ISP_SENSOR_CTRL *)param;
	CTL_SEN_CMD cmd;
	UINT32 gain, step, fine;
	ER rt = E_OK;

	sensor_ctrl_last[id].gain_ratio[0] = sensor_ctrl->gain_ratio[0];
	sensor_ctrl_last[id].gain_ratio[1] = sensor_ctrl->gain_ratio[1];

	gain = sensor_ctrl->gain_ratio[0];
	if (100 <= compensation_ratio[id][0]) {
		gain = gain * compensation_ratio[id][0] / 100;
	}
	if (gain < mode_basic_param[cur_sen_mode[id]].gain.min) {
		gain = mode_basic_param[cur_sen_mode[id]].gain.min;
	} else if (gain > mode_basic_param[cur_sen_mode[id]].gain.max) {
		gain = mode_basic_param[cur_sen_mode[id]].gain.max;
	}

	// Largest analog step at or below the gain, then the rest in digital fine
	for (step = 0; step < 5 && gain >= (2000U << step); step++)
		;
	fine = gain * 128 / (1000U << step);
	if (fine < 0x80) {
		fine = 0x80;
	} else if (fine > 0xfc) {
		fine = 0xfc;
	}

	cmd = sen_set_cmd_info_sc5336p(0x3E09, 1, coarse_reg[step], 0x0);
	rt |= sen_write_reg_sc5336p(id, &cmd);
	cmd = sen_set_cmd_info_sc5336p(0x3E07, 1, fine, 0x0);
	rt |= sen_write_reg_sc5336p(id, &cmd);

	if (rt != E_OK) {
		DBG_ERR("write register error %d \r\n", (INT)rt);
	}
}

static void sen_set_expt_sc5336p(CTL_SEN_ID id, void *param)
{
	ISP_SENSOR_CTRL *sensor_ctrl = (ISP_SENSOR_CTRL *)param;
	CTL_SEN_CMD cmd;
	UINT32 line, req_line, expt_time, sensor_vd, chgmode_fps, cur_fps, clac_fps, t_row;
	ER rt = E_OK;

	sensor_ctrl_last[id].exp_time[0] = sensor_ctrl->exp_time[0];
	sensor_ctrl_last[id].exp_time[1] = sensor_ctrl->exp_time[1];

	t_row = sen_calc_rowtime_sc5336p(id, cur_sen_mode[id]);
	if (0 == t_row) {
		DBG_WRN("t_row  = 0, must >= 1 \r\n");
		t_row = 1;
	}
	line = sensor_ctrl->exp_time[0] * 10 / t_row;
	if (line < MIN_EXPOSURE_LINE) {
		line = MIN_EXPOSURE_LINE;
	}
	req_line = line;

	// A long exposure stretches the frame: fps follows it down
	chgmode_fps = sen_get_chgmode_fps_sc5336p(id);
	expt_time = line * t_row / 10;
	if (0 == expt_time) {
		expt_time = 1;
	}
	clac_fps = 100000000 / expt_time;
	cur_fps = (clac_fps < chgmode_fps) ? clac_fps : chgmode_fps;

	sensor_vd = sen_calc_exp_vd_sc5336p(id, cur_fps);
	if (sensor_vd >= MAX_VD_PERIOD) {
		// The frame stopped stretching at the VTS limit: report the rate it runs at
		sensor_vd = MAX_VD_PERIOD;
		cur_fps = mode_basic_param[cur_sen_mode[id]].signal_info.vd_period * mode_basic_param[cur_sen_mode[id]].dft_fps / sensor_vd;
	}
	sen_set_cur_fps_sc5336p(id, cur_fps);

	cmd = sen_set_cmd_info_sc5336p(0x320E, 1, (sensor_vd >> 8) & 0x7F, 0);
	rt |= sen_write_reg_sc5336p(id, &cmd);
	cmd = sen_set_cmd_info_sc5336p(0x320F, 1, sensor_vd & 0xFF, 0);
	rt |= sen_write_reg_sc5336p(id, &cmd);

	if (line > MAX_EXPOSURE_LINE) {
		line = MAX_EXPOSURE_LINE;
	}
	if (line > sensor_vd - NON_EXPOSURE_LINE) {
		line = sensor_vd - NON_EXPOSURE_LINE;
	}
	compensation_ratio[id][0] = 100 * req_line / line;

	cmd = sen_set_cmd_info_sc5336p(0x3E00, 1, (line >> 12) & 0x0F, 0);
	rt |= sen_write_reg_sc5336p(id, &cmd);
	cmd = sen_set_cmd_info_sc5336p(0x3E01, 1, (line >> 4) & 0xFF, 0);
	rt |= sen_write_reg_sc5336p(id, &cmd);
	cmd = sen_set_cmd_info_sc5336p(0x3E02, 1, (line & 0x0F) << 4, 0);
	rt |= sen_write_reg_sc5336p(id, &cmd);

	if (rt != E_OK) {
		DBG_ERR("write register error %d \r\n", (INT)rt);
	}
}

static void sen_set_preset_sc5336p(CTL_SEN_ID id, ISP_SENSOR_PRESET_CTRL *ctrl)
{
	memcpy(&preset_ctrl[id], ctrl, sizeof(ISP_SENSOR_PRESET_CTRL));
}

static void sen_set_flip_sc5336p(CTL_SEN_ID id, CTL_SEN_FLIP *flip)
{
	CTL_SEN_CMD cmd;
	ER rt = E_OK;

	cmd = sen_set_cmd_info_sc5336p(0x3221, 1, 0x0, 0x0);
	rt |= sen_read_reg_sc5336p(id, &cmd);

	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_MIRROR) {
		if (*flip & CTL_SEN_FLIP_H) {
				cmd.data[0] |= 0x6;
		} else {
				cmd.data[0] &= (~0x06);
		}
	} else {
		DBG_WRN("no support mirror \r\n");
	}
	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_FLIP) {
		if (*flip & CTL_SEN_FLIP_V) {
			cmd.data[0] |= 0x60;
		} else {
			cmd.data[0] &= (~0x60);
		}
	} else {
		DBG_WRN("no support flip \r\n");
	}
	
	rt |= sen_write_reg_sc5336p(id, &cmd);

	if (rt != E_OK) {
		DBG_ERR("write register error %d \r\n", (INT)rt);
	}
}

static ER sen_get_flip_sc5336p(CTL_SEN_ID id, CTL_SEN_FLIP *flip)
{
	CTL_SEN_CMD cmd;
	ER rt = E_OK;

	cmd = sen_set_cmd_info_sc5336p(0x3221, 1, 0x0, 0x0);
	rt |= sen_read_reg_sc5336p(id, &cmd);

	*flip = CTL_SEN_FLIP_NONE;
	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_MIRROR) {
		if (cmd.data[0] & 0x6) {
			*flip |= CTL_SEN_FLIP_H;
		}
	} else {
		DBG_WRN("no support mirror \r\n");
	}

	if (basic_param.property & CTL_SEN_SUPPORT_PROPERTY_FLIP) {
		if (cmd.data[0] & 0x60) {
			*flip |= CTL_SEN_FLIP_V;
		}
	} else {
		DBG_WRN("no support flip \r\n");
	}

	return rt;
}

#if defined(__FREERTOS)
void sen_get_gain_sc5336p(CTL_SEN_ID id, void *param)
#else
static void sen_get_gain_sc5336p(CTL_SEN_ID id, void *param)
#endif
{
	ISP_SENSOR_CTRL *sensor_ctrl = (ISP_SENSOR_CTRL *)param;

	sensor_ctrl->gain_ratio[0] = sensor_ctrl_last[id].gain_ratio[0];
	sensor_ctrl->gain_ratio[1] = sensor_ctrl_last[id].gain_ratio[1];
}

#if defined(__FREERTOS)
void sen_get_expt_sc5336p(CTL_SEN_ID id, void *param)
#else
static void sen_get_expt_sc5336p(CTL_SEN_ID id, void *param)
#endif
{
	ISP_SENSOR_CTRL *sensor_ctrl = (ISP_SENSOR_CTRL *)param;

	sensor_ctrl->exp_time[0] = sensor_ctrl_last[id].exp_time[0];
	sensor_ctrl->exp_time[1] = sensor_ctrl_last[id].exp_time[1];
}

static void sen_get_min_expt_sc5336p(CTL_SEN_ID id, void *param)
{
	UINT32 *min_exp_time = (UINT32 *)param;
	UINT32 t_row;

	t_row = sen_calc_rowtime_sc5336p(id, cur_sen_mode[id]);
	*min_exp_time = t_row * MIN_EXPOSURE_LINE / 10 + 1; // if linear and shdr mode is different,the value need to separate.
}

static void sen_get_mode_basic_sc5336p(CTL_SENDRV_GET_MODE_BASIC_PARAM *mode_basic)
{
	UINT32 mode = mode_basic->mode;
	
	if (mode >= SEN_MAX_MODE) {
		mode = 0;
	}
	memcpy(mode_basic, &mode_basic_param[mode], sizeof(CTL_SENDRV_GET_MODE_BASIC_PARAM));
}

static void sen_get_attr_basic_sc5336p(CTL_SENDRV_GET_ATTR_BASIC_PARAM *data)
{
	memcpy(data, &basic_param, sizeof(CTL_SENDRV_GET_ATTR_BASIC_PARAM));
}

static void sen_get_attr_signal_sc5336p(CTL_SENDRV_GET_ATTR_SIGNAL_PARAM *data)
{
	memcpy(data, &signal_param, sizeof(CTL_SENDRV_GET_ATTR_SIGNAL_PARAM));
}

static ER sen_get_attr_cmdif_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_ATTR_CMDIF_PARAM *data)
{
	data->type = CTL_SEN_CMDIF_TYPE_I2C;
	memcpy(&data->info, &i2c, sizeof(CTL_SENDRV_I2C));
	data->info.i2c.ch = sen_i2c[id].id;
	data->info.i2c.w_addr_info[0].w_addr = sen_i2c[id].addr;
	data->info.i2c.cur_w_addr_info.w_addr_sel = data->info.i2c.w_addr_info[0].w_addr_sel;
	data->info.i2c.cur_w_addr_info.w_addr = data->info.i2c.w_addr_info[0].w_addr;
	return E_OK;
}

static ER sen_get_attr_if_sc5336p(CTL_SENDRV_GET_ATTR_IF_PARAM *data)
{
	#if 1
	if (data->type == CTL_SEN_IF_TYPE_MIPI) {
		return E_OK;
	}
	return E_NOSPT;
	#else
	if (data->type == CTL_SEN_IF_TYPE_MIPI) {
		memcpy(&data->info.mipi, &mipi, sizeof(CTL_SENDRV_MIPI));
		return E_OK;
	}
	return E_NOSPT;
	#endif
}

static void sen_get_fps_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_FPS_PARAM *data)
{
	data->cur_fps = sen_get_cur_fps_sc5336p(id);
	data->chg_fps = sen_get_chgmode_fps_sc5336p(id);
}

static void sen_get_speed_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_SPEED_PARAM *data)
{
	UINT32 mode = data->mode;
	
	if (mode >= SEN_MAX_MODE) {
		mode = 0;
	}
	memcpy(data, &speed_param[mode], sizeof(CTL_SENDRV_GET_SPEED_PARAM));

	if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK ) {
		data->mclk_src = CTL_SEN_SIEMCLK_SRC_MCLK;
	} else if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK2) {
		data->mclk_src = CTL_SEN_SIEMCLK_SRC_MCLK2;
	} else if (sen_power[id].mclk == CTL_SEN_CLK_SEL_SIEMCLK3) {
		data->mclk_src = CTL_SEN_SIEMCLK_SRC_MCLK3;
	} else if (sen_power[id].mclk == CTL_SEN_IGNORE) {
		data->mclk_src = CTL_SEN_SIEMCLK_SRC_IGNORE;
	} else {
		DBG_ERR("mclk source is fail \r\n");
	}
}

static void sen_get_mode_mipi_sc5336p(CTL_SENDRV_GET_MODE_MIPI_PARAM *data)
{
	UINT32 mode = data->mode;
	
	if (mode >= SEN_MAX_MODE) {
		mode = 0;
	}
	memcpy(data, &mipi_param[mode], sizeof(CTL_SENDRV_GET_MODE_MIPI_PARAM));
}

static void sen_get_modesel_sc5336p(CTL_SENDRV_GET_MODESEL_PARAM *data)
{
	if (data->if_type != CTL_SEN_IF_TYPE_MIPI) {
		DBG_ERR("if_type %d N.S. \r\n", data->if_type);
		return;
	}

	if (data->data_fmt != CTL_SEN_DATA_FMT_RGB) {
		DBG_ERR("data_fmt %d N.S. \r\n", data->data_fmt);
		return;
	}

	// Only a 2-lane mode exists; 0 and CTL_SEN_IGNORE mean the caller leaves it to us
	if ((data->data_lane != 0) && (data->data_lane != CTL_SEN_IGNORE) && (data->data_lane != CTL_SEN_DATALANE_2)) {
		DBG_ERR("data_lane %d N.S. \r\n", data->data_lane);
		return;
	}

	if ((data->frame_num == 1) && (data->size.w <= 2880) && (data->size.h <= 1620) && (data->frame_rate <= 3000)) {
		data->mode = CTL_SEN_MODE_1;
		return;
	}

	DBG_ERR("fail (frame_rate%d,size%d*%d,if_type%d,data_fmt%d,frame_num%d) \r\n"
			, data->frame_rate, data->size.w, data->size.h, data->if_type, data->data_fmt, data->frame_num);
	data->mode = CTL_SEN_MODE_1;
}

static UINT32 sen_calc_rowtime_step_sc5336p(CTL_SEN_ID id, CTL_SEN_MODE mode)
{
	// Exposure is in whole rows (SC500AI counts half rows)
	return 1;
}

static UINT32 sen_calc_rowtime_sc5336p(CTL_SEN_ID id, CTL_SEN_MODE mode)
{
	UINT32 row_time = 0;

	if (mode >= SEN_MAX_MODE) {
		mode = cur_sen_mode[id];
	}

	//Precision * 10
	row_time = 100 * (mode_basic_param[mode].signal_info.hd_period) / ((speed_param[mode].pclk) / 100000);


	return row_time;
}

static void sen_get_rowtime_sc5336p(CTL_SEN_ID id, CTL_SENDRV_GET_MODE_ROWTIME_PARAM *data)
{
	data->row_time_step = sen_calc_rowtime_step_sc5336p(id, data->mode);
	data->row_time = sen_calc_rowtime_sc5336p(id, data->mode) * (data->row_time_step);
}

static void sen_set_cur_fps_sc5336p(CTL_SEN_ID id, UINT32 fps)
{
	cur_fps[id] = fps;
}

static UINT32 sen_get_cur_fps_sc5336p(CTL_SEN_ID id)
{
	return cur_fps[id];
}

static void sen_set_chgmode_fps_sc5336p(CTL_SEN_ID id, UINT32 fps)
{
	chgmode_fps[id] = fps;
}

static UINT32 sen_get_chgmode_fps_sc5336p(CTL_SEN_ID id)
{
	return chgmode_fps[id];
}

#if defined(__FREERTOS)
void sen_get_i2c_id_sc5336p(CTL_SEN_ID id, UINT32 *i2c_id)
{
	*i2c_id = sen_i2c[id].id;
}

void sen_get_i2c_addr_sc5336p(CTL_SEN_ID id, UINT32 *i2c_addr)
{
	*i2c_addr = sen_i2c[id].addr;
}

int sen_init_sc5336p(SENSOR_DTSI_INFO *info)
{
	CTL_SEN_REG_OBJ reg_obj;
	CHAR node_path[64];
	CHAR compatible[64];
	UINT32 id;
	ER rt = E_OK;

	for (id = 0; id < CTL_SEN_ID_MAX ; id++ ) {
		is_fastboot[id] = 0;
		fastboot_i2c_id[id] = 0xFFFFFFFF;
		fastboot_i2c_addr[id] = 0x0;
	}

	sprintf(compatible, "nvt,sen_sc5336p");
	if (sen_common_check_compatible(compatible)) {
		DBG_DUMP("compatible valid, using peri-dev.dtsi \r\n");
		sen_common_load_cfg_preset_compatible(compatible, &sen_preset);
		sen_common_load_cfg_direction_compatible(compatible, &sen_direction);
		sen_common_load_cfg_power_compatible(compatible, &sen_power);
		sen_common_load_cfg_i2c_compatible(compatible, &sen_i2c);
	} else if (info->addr != NULL) {
		DBG_DUMP("compatible not valid, using sensor.dtsi \r\n");
		sprintf(node_path, "/sensor/sen_cfg/sen_sc5336p");
		sen_common_load_cfg_map(info->addr, node_path, &sen_map);
		sen_common_load_cfg_preset(info->addr, node_path, &sen_preset);
		sen_common_load_cfg_direction(info->addr, node_path, &sen_direction);
		sen_common_load_cfg_power(info->addr, node_path, &sen_power);
		sen_common_load_cfg_i2c(info->addr, node_path, &sen_i2c);
	} else {
		DBG_WRN("DTSI addr is NULL \r\n");
	}

	memset((void *)(&reg_obj), 0, sizeof(CTL_SEN_REG_OBJ));
	reg_obj.pwr_ctrl = sen_pwr_ctrl_sc5336p;
	reg_obj.det_plug_in = NULL;
	reg_obj.drv_tab = sen_get_drv_tab_sc5336p();
	rt = ctl_sen_reg_sendrv("nvt_sen_sc5336p", &reg_obj);
	if (rt != E_OK) {
		DBG_WRN("register sensor driver fail \r\n");
	}

	return rt;
}

void sen_exit_sc5336p(void)
{
	ctl_sen_unreg_sendrv("nvt_sen_sc5336p");
}

#else
static int __init sen_init_sc5336p(void)
{
	INT8 cfg_path[MAX_PATH_NAME_LENGTH+1] = { '\0' };
	CFG_FILE_FMT *pcfg_file;
	CTL_SEN_REG_OBJ reg_obj;
	UINT32 id;
	ER rt = E_OK;

	for (id = 0; id < ISP_BUILTIN_ID_MAX_NUM; id++ ) {
		is_fastboot[id] = kdrv_builtin_is_fastboot();
		fastboot_i2c_id[id] = isp_builtin_get_i2c_id(id);
		fastboot_i2c_addr[id] = isp_builtin_get_i2c_addr(id);
	}

	// Parsing cfc file if exist
	if ((strstr(sen_cfg_path, "null")) || (strstr(sen_cfg_path, "NULL"))) {
		DBG_WRN("cfg file no exist \r\n");
		cfg_path[0] = '\0';
	} else {
		if ((sen_cfg_path != NULL) && (strlen(sen_cfg_path) <= MAX_PATH_NAME_LENGTH)) {
			strncpy((char *)cfg_path, sen_cfg_path, MAX_PATH_NAME_LENGTH);
		}

		if ((pcfg_file = sen_common_open_cfg(cfg_path)) != NULL) {
			DBG_MSG("load %s success \r\n", sen_cfg_path);
			sen_common_load_cfg_map(pcfg_file, &sen_map);
			sen_common_load_cfg_preset(pcfg_file, &sen_preset);
			sen_common_load_cfg_direction(pcfg_file, &sen_direction);
			sen_common_load_cfg_power(pcfg_file, &sen_power);
			sen_common_load_cfg_i2c(pcfg_file, &sen_i2c);
			sen_common_close_cfg(pcfg_file);
		} else {
			DBG_WRN("load cfg fail \r\n");
		}
	}

	memset((void *)(&reg_obj), 0, sizeof(CTL_SEN_REG_OBJ));
	reg_obj.pwr_ctrl = sen_pwr_ctrl_sc5336p;
	reg_obj.det_plug_in = NULL;
	reg_obj.drv_tab = sen_get_drv_tab_sc5336p();
	rt = ctl_sen_reg_sendrv("nvt_sen_sc5336p", &reg_obj);
	if (rt != E_OK) {
		DBG_WRN("register sensor driver fail \r\n");
	}

	return rt;
}

static void __exit sen_exit_sc5336p(void)
{
	ctl_sen_unreg_sendrv("nvt_sen_sc5336p");
}

module_init(sen_init_sc5336p);
module_exit(sen_exit_sc5336p);

MODULE_AUTHOR("Novatek Corp.");
MODULE_DESCRIPTION(SEN_SC5336P_MODULE_NAME);
MODULE_LICENSE("GPL");
#endif

