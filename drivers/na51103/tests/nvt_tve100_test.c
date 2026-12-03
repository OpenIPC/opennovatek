// SPDX-License-Identifier: GPL-2.0
/* Host test of open_nvt_tve100's register fields, trim decoding and modes. */
#include "host.h"
#include "../nvt_tve100/tve100_logic.h"

int main(void)
{
	const struct tve_field *f;
	struct tve_tv_regs r;

	/* the fields the vendor's platform_video_dac_config() writes */
	f = &tve_dac_fields[TVE_DAC_CVBS_PDA];
	CHECK_EQ(f->ofs, 0x44);
	CHECK_EQ(tve_field_set(0xffffffff, f, 0), 0xfffffffe);
	f = &tve_dac_fields[TVE_DAC_CVBS_B14];
	CHECK_EQ(tve_field_set(0, f, 1), 0x4000);
	f = &tve_dac_fields[TVE_DAC_VGA_TRIM_G];
	CHECK_EQ(f->ofs, 0x60);
	CHECK_EQ(tve_field_set(0x1, f, 0xb4), 0xb41);
	CHECK_EQ(tve_field_set(0xfff, f, 0x1b4), 0xb4f);	/* truncated to 8 bits */
	CHECK_EQ(tve_field_get(0xb41, f), 0xb4);
	f = &tve_dac_fields[TVE_DAC_VGA_SRC];
	CHECK_EQ(f->ofs, 0x68);
	CHECK_EQ(tve_field_set(0x13, f, 2), 0x12);
	f = &tve_dac_fields[TVE_DAC_CVBS_DET];
	CHECK_EQ(tve_field_set(0x37, f, 5), 0x35);
	CHECK_EQ(tve_dac_fields[TVE_DAC_VGA_PDA].ofs, 0x58);
	CHECK_EQ(tve_dac_fields[TVE_DAC_VGA_PDD_B].ofs, 0x64);

	/* e-fuse trims */
	CHECK_EQ(tve_efuse_cvbs_trim(30, 1), 30);
	CHECK_EQ(tve_efuse_cvbs_trim(25, 1), -1);
	CHECK_EQ(tve_efuse_cvbs_trim(60, 1), -1);
	CHECK_EQ(tve_efuse_cvbs_trim(30, 0), -1);
	CHECK_EQ(tve_efuse_vga_trim(0x34 << 7, 1), 0xb4);
	CHECK_EQ(tve_efuse_vga_trim(0x27 << 7, 1), -1);	/* 0xa7 */
	CHECK_EQ(tve_efuse_vga_trim(0x63 << 7, 1), 0xe3);
	CHECK_EQ(tve_efuse_vga_trim(0x64 << 7, 1), -1);

	/* TV encoder */
	CHECK_EQ(tve_tv_config(2, 2, &r), 0);
	CHECK_EQ(r.format, 0);
	CHECK_EQ(r.input, 2);
	CHECK_EQ(tve_tv_config(3, 6, &r), 0);
	CHECK_EQ(r.format, 2);
	CHECK_EQ(r.input, 6);
	CHECK_EQ(tve_tv_config(3, 3, &r), -1);
	CHECK_EQ(tve_tv_config(7, 2, &r), -1);

	/* codecs: the vendor's nine, TV first */
	CHECK_EQ(TVE_N_CODECS, 9);
	CHECK_EQ(tve_codecs[0].id, 0);
	CHECK(!tve_codecs[1].vga);
	CHECK_EQ(tve_codecs[3].id, 11);
	CHECK(tve_codecs[3].vga);

	CHECK_EQ(tve_vga_src_of(0), 0);
	CHECK_EQ(tve_vga_src_of(2), 1);
	CHECK_EQ(tve_vga_src_of(3), 2);
	CHECK_EQ(tve_vga_src_of(1), -1);

	/* plug detection */
	CHECK_EQ(tve_plug_state(0, 9, 0, 10, 10), 0);
	CHECK_EQ(tve_plug_state(0, 10, 0, 10, 10), 1);
	CHECK_EQ(tve_plug_state(1, 0, 3, 10, 10), 1);
	CHECK_EQ(tve_plug_state(1, 0, 10, 10, 10), 0);

	TEST_DONE();
}
