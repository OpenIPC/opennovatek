// SPDX-License-Identifier: GPL-2.0
/* Host tests for XmInfo's /proc/xm/xminfo text (XmInfo/xm_info_text.c). */
#include "host.h"
#include "../XmInfo/xm_info_text.c"

/* U-Boot's xm_bootargs on the NBD80N32RA-KL-V3 in qemu, and the file the
 * stock rcS reads (its sed patterns: "xmboot_sys:", "romfs_index:", ...). */
static void test_stock(void)
{
	struct xm_info xi;
	char buf[1024];

	xm_info_init(&xi);
	xm_info_parse(&xi, "XmUart=0,XmAuto=1,Id=NULL,Mac0=00:0b:3f:00:00:01,Mac1=NULL,"
		      "HwId=NULL,SysIndex=0,RomfsIndex=0,CorruptFlag=0x0,BackupCount=0");
	CHECK_EQ(xm_info_format(&xi, buf, sizeof(buf)), strlen(buf));
	CHECK(!strcmp(buf,
		"######XMINFO######\nHWID:NULL\nethaddr0:00:0b:3f:00:00:01\nethaddr1:NULL\n"
		"xmauto:1\nxmuart:0\nID:NULL\nxmboot_sys:0\nromfs_index:0\n"
		"corrupt_flag:0\nbackup_count:0\n##################\n"));
}

static void test_fields(void)
{
	struct xm_info xi;

	xm_info_init(&xi);
	xm_info_parse(&xi, "XmUart=1,XmAuto=0,Id=ABCDEF0123456789ABCDEF0123456789XYZ,"
		      "Mac0=00:12:34:56:78:9a:bc,HwId=h1,SysIndex=1,RomfsIndex=7,"
		      "CorruptFlag=0x1f,BackupCount=300");
	CHECK_EQ(xi.xmuart, 1);
	CHECK_EQ(xi.xmauto, 0);
	CHECK(!strcmp(xi.id, "ABCDEF0123456789ABCDEF012345678"));	/* 31 kept */
	CHECK(!strcmp(xi.mac0, "00:12:34:56:78:9a"));		/* 17 kept */
	CHECK(!strcmp(xi.mac1, ""));
	CHECK(!strcmp(xi.hwid, "h1"));
	CHECK_EQ(xi.sys_index, 1);
	CHECK_EQ(xi.romfs_index, 7);
	CHECK_EQ(xi.corrupt_flag, 0x1f);			/* hexadecimal */
	CHECK_EQ(xi.backup_count, 300 & 0xff);			/* a byte */

	/* strstr() over the whole string: without Id, "Id=" is found in HwId= */
	xm_info_init(&xi);
	xm_info_parse(&xi, "HwId=XYZ");
	CHECK(!strcmp(xi.id, "XYZ"));
	CHECK(!strcmp(xi.hwid, "XYZ"));
	xm_info_init(&xi);
	xm_info_parse(&xi, "");
	CHECK_EQ(xi.xmauto, 0);
	CHECK(!strcmp(xi.mac0, ""));
}

static void test_write(void)
{
	struct xm_info xi;
	char buf[1024], big[XM_INFO_WRITE_MAX + 1];

	xm_info_init(&xi);
	CHECK_EQ(xm_info_key(&xi, "xmkenv"), 0);
	CHECK_EQ(xm_info_key(&xi, "sdcd"), 0);
	CHECK_EQ(xm_info_key(&xi, "nope"), -1);
	CHECK_EQ(xm_info_key(&xi, NULL), -1);
	CHECK_EQ(xm_info_write(&xi, "sdcd=5\n", 7), 0);
	CHECK_EQ(xm_info_key(&xi, "sdcd"), 5);
	CHECK_EQ(xm_info_write(&xi, "sdcd 6", 6), 0);		/* no '=': kept */
	CHECK_EQ(xm_info_key(&xi, "sdcd"), 5);
	xm_info_format(&xi, buf, sizeof(buf));
	CHECK(!strstr(buf, "sdcd"));				/* xmkenv is not 1 */
	CHECK_EQ(xm_info_write(&xi, "xmkenv=1 sdcd=9", 15), 0);
	CHECK_EQ(xm_info_key(&xi, "xmkenv"), 1);
	xm_info_format(&xi, buf, sizeof(buf));
	CHECK(strstr(buf, "backup_count:0\nsdcd:9\n##################\n") != NULL);
	CHECK(!strstr(buf, "xmkenv:"));
	memset(big, 'a', sizeof(big));
	CHECK_EQ(xm_info_write(&xi, big, sizeof(big)), -1);	/* over 64 */
	CHECK_EQ(xm_info_write(&xi, big, XM_INFO_WRITE_MAX), 0);
}

static void test_cut(void)
{
	struct xm_info xi;
	char buf[24];

	xm_info_init(&xi);
	CHECK_EQ(xm_info_format(&xi, buf, sizeof(buf)), sizeof(buf) - 1);
	CHECK_EQ(strlen(buf), sizeof(buf) - 1);
}

int main(void)
{
	test_stock();
	test_fields();
	test_write();
	test_cut();
	return test_failures ? 1 : 0;
}
