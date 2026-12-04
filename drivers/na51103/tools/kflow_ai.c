// SPDX-License-Identifier: GPL-2.0
/*
 * kflow_ai: exercise /dev/nvt_ai_module0 and /dev/kflow_ai_net as
 * libvendor_ai does when it opens a network and runs it once: versions,
 * network init, memory map, core, a job list, push and pull. With
 * open_kflow_ai (no engines) the network must come back failed
 * (PULL_JOB rv -3, info -1). Exit status 0 when every answer is the
 * expected one.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_ai/kflow_ai_net_abi.h>

static int fails;

#define EXPECT(cond, what) do { \
	if (cond) { \
		printf("ok   %s\n", what); \
	} else { \
		printf("FAIL %s (errno %d)\n", what, errno); \
		fails++; \
	} \
} while (0)

int main(void)
{
	char ver[32];
	VENDOR_AIS_FLOW_VERS vers = { 0, 0, 0, -1 };
	VENDOR_AIS_FLOW_ID id = { 0, 0 };
	VENDOR_AIS_FLOW_MAP_MEM_INFO map;
	VENDOR_AIS_FLOW_CORE_INFO core = { 0x010201 };
	VENDOR_AIS_FLOW_JOBLIST_INFO list = { 0, 4, 4, 3, 0 };
	VENDOR_AIS_FLOW_JOB_INFO job;
	unsigned int i;
	int fd;

	fd = open("/dev/nvt_ai_module0", O_RDWR);
	EXPECT(fd >= 0, "open /dev/nvt_ai_module0");
	if (fd >= 0) {
		memset(ver, 0, sizeof(ver));
		EXPECT(ioctl(fd, AI_IOC_GET_VER, ver) == 0 && !strcmp(ver, KDRV_AI_IMPL_VERSION),
		       "kdrv_ai version " KDRV_AI_IMPL_VERSION);
		close(fd);
	}

	fd = open("/dev/kflow_ai_net", O_RDWR);
	EXPECT(fd >= 0, "open /dev/kflow_ai_net");
	if (fd < 0)
		return 1;
	memset(ver, 0, sizeof(ver));
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_GET_VER, ver) == 0 &&
	       !strcmp(ver, KFLOW_AI_IMPL_VERSION), "kflow_ai version " KFLOW_AI_IMPL_VERSION);
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_VERS, &vers) == 0 && vers.rv == 0, "VERS rv 0");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_INIT, &id) == 0 &&
	       id.ai_support_net_max == KFLOW_AI_NET_MAX, "NET_INIT: 16 networks");

	memset(&map, 0, sizeof(map));
	map.parm.user_parm.pa = 0x1000;
	map.parm.user_parm.va = 0x1000;
	map.parm.user_parm.size = 0x1000;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_REMAP_ADDR, &map) == 0 &&
	       map.parm.kerl_parm.size == 0x1000, "REMAP_ADDR");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PARS_MODEL, &map) == 0, "PARS_MODEL");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_CORE_INIT, &core) == 0 && core.info == 0x010201,
	       "CORE_INIT: cnn 2 nue 1 nue2 1");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NEW_JOBLIST, &list) == 0, "NEW_JOBLIST");
	memset(&job, 0, sizeof(job));
	for (i = 0; i < 4; i++) {
		job.job_id = i;
		EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_SET_JOB, &job) == 0, "SET_JOB");
	}
	job.job_id = KFLOW_AI_JOB_BEGIN;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PUSH_JOB, &job) == 0, "PUSH begin");
	job.job_id = 0;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PUSH_JOB, &job) == 0 && job.wait_ms == 0, "PUSH job 0");
	job.job_id = KFLOW_AI_JOB_END;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PUSH_JOB, &job) == 0, "PUSH end");
	job.job_id = KFLOW_AI_JOB_PULL;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PULL_JOB, &job) == 0 && job.rv == -3 &&
	       job.info == KFLOW_AI_PULL_FAIL && job.job_id == 0,
	       "PULL: the network failed (no engines), rv -3 info -1");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_DEL_JOBLIST, &list) == 0, "DEL_JOBLIST");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_CORE_UNINIT, &core) == 0, "CORE_UNINIT");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_UNMAP_ADDR, &map) == 0, "UNMAP_ADDR");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_UNINIT, &id) == 0, "NET_UNINIT");
	close(fd);
	printf("%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
