// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_host0 on NA51068: open replacement for the vendor
 * vcap316_host0.ko 0.2.4 (NT98321/NT98323). The platform driver of
 * "nvt,vcap316" (vcap316@f9d00000, SPI 5, host-id 0): it holds the
 * board's capture parameters and hands them to open_vcap316_common
 * (vcap_drv_lli_init). NA51103's host0 does the same with two more
 * parameters (power_mode, ts_sync_time) and other clock sources; the
 * parameter names, ranges and defaults here are 0.2.4's.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <kflow_videocapture/vcap316.h>

static int sys_mode = 1;
module_param(sys_mode, int, 0444);
MODULE_PARM_DESC(sys_mode, "System running mode => 0:Normal, 1:KDRV");

static int run_mode = 1;
module_param(run_mode, int, 0444);
MODULE_PARM_DESC(run_mode, "Run Mode=> 0:SSF, 1:LLI (only LLI is supported)");

static int mclk[2] = { 1, 465000000 };
static int n_mclk;
module_param_array(mclk, int, &n_mclk, 0444);
MODULE_PARM_DESC(mclk, "Master Clock Source and Frequency => [0]=>0:PLL0, 1:PLL8 [1]=>Frequency, Hz");

static int tclk_freq = 12000000;
module_param(tclk_freq, int, 0444);
MODULE_PARM_DESC(tclk_freq, "Sync Timer Clock Frequency (Hz)");

static int sync_time_div = 60;
module_param(sync_time_div, int, 0444);
MODULE_PARM_DESC(sync_time_div, "Sync Timer Divide Value (a tick, the capture interrupt, every 1/n s)");

static int vi_mode[4];
static int n_vi_mode;
module_param_array(vi_mode, int, &n_vi_mode, 0444);
MODULE_PARM_DESC(vi_mode, "VI Mode => 0:Disable, 1:1CH, 2:2CH, 3:4CH, 4:2CH_2P, 5:4CH_2P, 6:3CH_2P_0, 7:3CH_2P_1");

static int chid_chk[2] = { 1, 10 };
static int n_chid_chk;
module_param_array(chid_chk, int, &n_chid_chk, 0444);
MODULE_PARM_DESC(chid_chk, "VI chid check and auto swap, [0]=>0:Disable 1:Enable, [1]=>Check Threshold (accepted, not implemented)");

static int cap_md[4] = { 1, 128, 128, 0 };
static int n_cap_md;
module_param_array(cap_md, int, &n_cap_md, 0444);
MODULE_PARM_DESC(cap_md, "Capture Motion Detection => [0]=>0:MD_Off 1:MD_On, [1]=>MB_Y_NUM_MAX, [2]=>MB_X_NUM_MAX, [3]=>Buffer_Src");

static int cap_patgen[3] = { 1, 0, 3 };
static int n_cap_patgen;
module_param_array(cap_patgen, int, &n_cap_patgen, 0444);
MODULE_PARM_DESC(cap_patgen, "Capture PatGen => [0]=>0:Off 1:On, [1]=>Clock Source 0:PLL9 1:PLL6 2:PLL8 3:PLL13, [2]=>Norm 0:VGA@25 1:VGA@30 2:720P@25 3:720P@30 4:1080P@25 5:1080P@30");

static struct vcap_host_pdata pdata;

static int vcap_host_probe(struct platform_device *pdev)
{
	u32 id;

	if (pdev->id == -1) {
		if (of_property_read_u32(pdev->dev.of_node, "host-id", &id)) {
			dev_err(&pdev->dev, "missing required parameter 'host-id'\n");
			return -ENODEV;
		}
		pdev->id = id;
	}
	if (run_mode != 1) {
		dev_err(&pdev->dev, "vcap#%d run_mode=%d not support!\n", pdev->id, run_mode);
		return -EINVAL;
	}
	pdev->dev.platform_data = &pdata;
	return vcap_drv_lli_init(pdev);
}

static int vcap_host_remove(struct platform_device *pdev)
{
	int r = vcap_drv_lli_remove(pdev);

	pdev->dev.platform_data = NULL;
	return r;
}

static const struct of_device_id vcap_host_of_match[] = {
	{ .compatible = "nvt,vcap316" },
	{ }
};
MODULE_DEVICE_TABLE(of, vcap_host_of_match);

static struct platform_driver vcap_host_driver = {
	.probe = vcap_host_probe,
	.remove = vcap_host_remove,
	.driver = {
		.name = "vcap316_host0",
		.of_match_table = vcap_host_of_match,
	},
};

static int __init vcap_host0_init(void)
{
	int i;

	sys_mode = sys_mode > 1 ? 1 : sys_mode < 0 ? 0 : sys_mode;
	run_mode = run_mode > 1 ? 1 : run_mode;
	for (i = 0; i < 4; i++)
		if (vi_mode[i] < 0 || vi_mode[i] > 7) {
			pr_err("vcap316_host0: vi_mode[%d]=%d invalid\n", i, vi_mode[i]);
			return -EINVAL;
		}
	pdata.sys_mode = sys_mode;
	for (i = 0; i < 4; i++)
		pdata.vi_mode[i] = vi_mode[i];
	pdata.mclk_src = mclk[0] == 1;
	pdata.mclk_freq = mclk[1] < 1 ? 465000000 : mclk[1];
	pdata.tclk_freq = tclk_freq < 1 ? 12000000 : tclk_freq;
	pdata.sync_time_div = sync_time_div < 1 ? 60 : sync_time_div;
	pdata.md_enable = cap_md[0] > 0;
	pdata.md_buf_src = cap_md[3] ? 1 : 0;
	pdata.md_x_max = cap_md[2] >= 1 && cap_md[2] <= 256 ? cap_md[2] : 256;
	pdata.md_y_max = cap_md[1] >= 1 && cap_md[1] <= 256 ? cap_md[1] : 256;
	pdata.chid_chk_en = chid_chk[0] > 0;
	pdata.chid_chk_thres = chid_chk[1] < 0 ? 0 : chid_chk[1];
	pdata.patgen_en = cap_patgen[0] > 0;
	pdata.patgen_clk = cap_patgen[1] > 3 || cap_patgen[1] < 0 ? 0 : cap_patgen[1];
	pdata.patgen_norm = cap_patgen[2] > 5 || cap_patgen[2] < 0 ? 3 : cap_patgen[2];
	return platform_driver_register(&vcap_host_driver);
}

static void __exit vcap_host0_exit(void)
{
	platform_driver_unregister(&vcap_host_driver);
}

module_init(vcap_host0_init);
module_exit(vcap_host0_exit);
MODULE_LICENSE("GPL");
MODULE_VERSION("0.2.4");
MODULE_DESCRIPTION("NA51068 VCAP316 host 0 platform driver (open vcap316_host0)");
