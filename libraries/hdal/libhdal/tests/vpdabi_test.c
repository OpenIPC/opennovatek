// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: which vpd user ABI hd_common_init picks (src/na51103/abi.c):
 * LIBHDAL_VPD_ABI first, then open_vpd's vendor_build parameter, then the
 * vendor vpd's module version, else v2.132. AArch64 is always v2.136.
 * (The other tests run against a fake kernel of each build.)
 */
#include <stdlib.h>
#include <string.h>

#include "fake_sys.h"
#include "hdal_int.h"
#include "na51103.h"

static int pick(const char *env, const char *open_build, const char *vendor_version)
{
	int abi;

	if (env)
		setenv("LIBHDAL_VPD_ABI", env, 1);
	else
		unsetenv("LIBHDAL_VPD_ABI");
	fk.sysfs_set = 1;
	fk.sys_open_build = open_build;
	fk.sys_vpd_version = vendor_version;
	CHECK_EQ(hd_common_init(0), HD_OK);
	abi = g_nvt.vpd_abi;
	CHECK_EQ(hd_common_uninit(), HD_OK);
	return abi;
}

int main(void)
{
	const int v132 = KAPI_LP64 ? VPD_ABI_V2136 : VPD_ABI_V2132;
	const int v133 = KAPI_LP64 ? VPD_ABI_V2136 : VPD_ABI_V2133;

	/* the vendor modules: their version */
	CHECK_EQ(pick(NULL, NULL, "v2.132\n"), v132);
	CHECK_EQ(pick(NULL, NULL, "v2.133\n"), v133);
	CHECK_EQ(pick(NULL, NULL, "v2.136\n"), v133);	/* later builds keep the v2.133 layout */
	CHECK_EQ(pick(NULL, NULL, "v2.169"), v133);
	/* open_vpd: its vendor_build, before anything else in sysfs */
	CHECK_EQ(pick(NULL, "v2.132\n", NULL), v132);
	CHECK_EQ(pick(NULL, "v2.133\n", NULL), v133);
	CHECK_EQ(pick(NULL, "v2.132\n", "v2.133\n"), v132);
	/* the override */
	CHECK_EQ(pick("v2.133", "v2.132\n", "v2.132\n"), v133);
	CHECK_EQ(pick("v2.132", NULL, "v2.133\n"), v132);
	CHECK_EQ(pick("2.133", NULL, NULL), v133);
	CHECK_EQ(pick("v3.0", NULL, "v2.133\n"), v133);	/* not a build: ignored */
	/* nothing known: v2.132 */
	CHECK_EQ(pick(NULL, NULL, NULL), v132);
	CHECK_EQ(pick(NULL, "junk", "v2.10"), v132);
	CHECK(!strcmp(nvt_vpd_abi_name(), KAPI_LP64 ? "v2.136" : "v2.132"));
	printf("vpdabi_test: %s (%d failures)\n", test_failures ? "FAILED" : "ok", test_failures);
	return test_failures != 0;
}
