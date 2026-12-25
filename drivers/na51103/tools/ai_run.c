// SPDX-License-Identifier: GPL-2.0
/*
 * ai_run: run a compiled network (an NA51103 "*_ntnpu.bin" / nvt_model.bin,
 * CNN_FMT_V4) through /dev/kflow_ai_net, the way libvendor_ai does, on an
 * NV12 picture, and report the time each run takes and its outputs:
 *
 *   ai_run MODEL NV12 W H [RUNS [PHYS [DUMP]]]
 *
 * The parameters, weights, I/O buffer, the kernel's copy and the picture
 * go to the free HDAL memory at PHYS (default 0x09600000, through
 * /dev/mem): the model's first model_size bytes from its end are the
 * weights, the rest the parameters. One job per mode-control entry, bound
 * as the model's next-layer lists say; the first layer's input is the
 * picture's Y and UV planes. Each run prints its wall time; DUMP=1 prints
 * the output layers' (those without next layers) out0 tensors as hex
 * ("AIOUT layer addr bytes" then 32 bytes a line), for a host-side
 * reference to compare. Only CNN output layers are decoded (their
 * output registers); another engine's output layer is named
 * ("AIOUT layer: engine N, not decoded"). Models with CPU / DSP layers
 * are refused: ai_run has no worker thread for them (WAI_CPU / SIG_CPU).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <kflow_ai/kflow_ai_net_abi.h>

static uint32_t r32(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

static uint64_t r64(const uint8_t *p)
{
	uint64_t v;

	memcpy(&v, p, 8);
	return v;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static uint8_t *load(const char *path, size_t *len)
{
	struct stat st;
	uint8_t *buf;
	int fd = open(path, O_RDONLY);

	if (fd < 0 || fstat(fd, &st))
		return NULL;
	buf = malloc(st.st_size);
	if (!buf || read(fd, buf, st.st_size) != st.st_size) {
		close(fd);
		return NULL;
	}
	close(fd);
	*len = st.st_size;
	return buf;
}

#define ALIGN(x)	(((x) + 0xFFF) & ~0xFFFu)

int main(int argc, char **argv)
{
	VENDOR_AIS_FLOW_ID id = { 0, 0 };
	VENDOR_AIS_FLOW_CORE_INFO core = { 0x010201 };
	VENDOR_AIS_FLOW_MAP_MEM_INFO map;
	VENDOR_AIS_FLOW_JOBLIST_INFO list;
	VENDOR_AIS_FLOW_JOB_INFO job;
	uint8_t in[VENDOR_AIS_FLOW_PROC_INPUT_SIZE];
	uint8_t *model, *pic, *mem;
	size_t mlen, plen, total;
	uint64_t pic_size, end;
	uint32_t phys, w, h, runs, n, i, k, parm_size, model_size, buf_size, idl;
	uint32_t o_parm, o_kerl, o_model, o_buf, o_pic, v;
	int fd, mfd, dump, fails = 0;

	if (argc < 5) {
		fprintf(stderr, "usage: %s MODEL NV12 W H [RUNS [PHYS [DUMP]]]\n", argv[0]);
		return 2;
	}
	w = strtoul(argv[3], NULL, 0);
	h = strtoul(argv[4], NULL, 0);
	runs = argc > 5 ? strtoul(argv[5], NULL, 0) : 1;
	phys = argc > 6 ? strtoul(argv[6], NULL, 0) : 0x09600000;
	dump = argc > 7 ? atoi(argv[7]) : 0;
	if (w < 2 || h < 2 || w > 8192 || h > 8192 || (w & 1) || (h & 1)) {
		fprintf(stderr, "picture size %ux%u: 2..8192, even\n", w, h);
		return 2;
	}
	pic_size = (uint64_t)w * h * 3 / 2;
	model = load(argv[1], &mlen);
	pic = load(argv[2], &plen);
	if (!model || !pic || plen < pic_size) {
		fprintf(stderr, "cannot read the model or the picture\n");
		return 1;
	}
	/* the file: head, mode-control entries, ..., then model_size bytes of weights */
	if (mlen < 44 || mlen > 0x10000000) {
		fprintf(stderr, "%s: not a model (%zu bytes)\n", argv[1], mlen);
		return 1;
	}
	n = r32(model + 8);
	model_size = r32(model + 16);
	buf_size = r32(model + 24);
	if (!n || n > 4096 || model_size > mlen - 44 || buf_size > 0x10000000 ||
	    44 + 92 * (uint64_t)n > mlen - model_size) {
		fprintf(stderr, "%s: head not understood (%u layers, weights %u, buffer %u, file %zu)\n",
			argv[1], n, model_size, buf_size, mlen);
		return 1;
	}
	parm_size = mlen - model_size;
	idl = 44 + 92 * n;
	o_parm = 0;
	o_kerl = ALIGN(o_parm + parm_size);
	o_model = ALIGN(o_kerl + parm_size);
	o_buf = ALIGN(o_model + model_size);
	o_pic = ALIGN(o_buf + buf_size);
	end = ALIGN(o_pic + pic_size);
	if (end > 0x40000000 || phys + end > 0x100000000ull) {
		fprintf(stderr, "%llu bytes at 0x%x: past 4 GiB\n", (unsigned long long)end, phys);
		return 1;
	}
	total = end;
	for (i = 0; i < n; i++) {
		uint32_t eng = r32(model + 44 + 92 * i + 4);

		if (eng == 3 || eng == 4) {
			fprintf(stderr, "layer %u runs on the %s: ai_run has no worker for it\n", i,
				eng == 3 ? "CPU" : "DSP");
			return 1;
		}
	}
	printf("model: %u layers, parameters %u, weights %u, I/O buffer %u; %zu bytes at 0x%x\n",
	       n, parm_size, model_size, buf_size, total, phys);
	mfd = open("/dev/mem", O_RDWR | O_SYNC);
	mem = mfd < 0 ? MAP_FAILED : mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, phys);
	if (mem == MAP_FAILED) {
		perror("/dev/mem");
		return 1;
	}
	memcpy(mem + o_parm, model, parm_size);
	memcpy(mem + o_model, model + parm_size, model_size);
	memset(mem + o_buf, 0, buf_size);
	memcpy(mem + o_pic, pic, pic_size);

	fd = open("/dev/kflow_ai_net", O_RDWR);
	if (fd < 0) {
		perror("/dev/kflow_ai_net");
		return 1;
	}
	ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_INIT, &id);
	ioctl(fd, VENDOR_AIS_FLOW_IOC_CORE_INIT, &core);
	memset(&map, 0, sizeof(map));
	map.parm.user_parm.pa = phys + o_parm;
	map.parm.user_parm.va = (uint32_t)(uintptr_t)(mem + o_parm);
	map.parm.user_parm.size = parm_size;
	map.parm.user_model.pa = phys + o_model;
	map.parm.user_model.va = (uint32_t)(uintptr_t)(mem + o_model);
	map.parm.user_model.size = model_size;
	map.parm.user_buff.pa = phys + o_buf;
	map.parm.user_buff.va = (uint32_t)(uintptr_t)(mem + o_buf);
	map.parm.user_buff.size = buf_size;
	map.parm.kerl_parm.pa = phys + o_kerl;
	map.parm.kerl_parm.va = (uint32_t)(uintptr_t)(mem + o_kerl);
	map.parm.kerl_parm.size = parm_size;
	if (ioctl(fd, VENDOR_AIS_FLOW_IOC_REMAP_ADDR, &map) ||
	    ioctl(fd, VENDOR_AIS_FLOW_IOC_PARS_MODEL, &map)) {
		perror("REMAP_ADDR / PARS_MODEL");
		return 1;
	}
	memset(&list, 0, sizeof(list));
	list.max_job_cnt = n;
	list.job_cnt = n;
	if (ioctl(fd, VENDOR_AIS_FLOW_IOC_NEW_JOBLIST, &list)) {
		perror("NEW_JOBLIST");
		return 1;
	}
	for (i = 0; i < n; i++) {
		const uint8_t *m = mem + o_parm + 44 + 92 * i;
		uint32_t eng = r32(m + 4), nnext = r32(m + 72), next = r32(m + 76);

		/* the next-layer list: 32-bit layer numbers at idl + next */
		if (nnext > n || (uint64_t)idl + next + 4ull * nnext > parm_size) {
			fprintf(stderr, "layer %u: next-layer list past the parameters\n", i);
			return 1;
		}
		memset(&job, 0, sizeof(job));
		job.job_id = i;
		job.info = (uint32_t)(uintptr_t)m;
		job.engine_id = eng == 6 ? 2 : eng == 2 ? 1 : eng == 3 ? 8 : 0;
		ioctl(fd, VENDOR_AIS_FLOW_IOC_SET_JOB, &job);
		for (k = 0; k < nnext; k++) {
			memset(&job, 0, sizeof(job));
			job.job_id = i;
			job.info = r32(mem + o_parm + idl + next + 4 * k);
			ioctl(fd, VENDOR_AIS_FLOW_IOC_BIND_JOB, &job);
		}
	}
	memset(in, 0, sizeof(in));
	v = phys + o_pic;
	memcpy(in + 4, &v, 4);
	v = w * h;
	memcpy(in + 12, &v, 4);
	v = phys + o_pic + w * h;
	memcpy(in + 20, &v, 4);
	v = w * h / 2;
	memcpy(in + 28, &v, 4);
	for (k = 0; k < runs; k++) {
		double t0;

		ioctl(fd, VENDOR_AIS_FLOW_IOC_INPUT_INIT, in);
		t0 = now();
		memset(&job, 0, sizeof(job));
		for (i = 0; i < n; i++)
			if (!r32(mem + o_parm + 44 + 92 * i + 64)) {	/* no previous layers */
				job.job_id = i;
				ioctl(fd, VENDOR_AIS_FLOW_IOC_PUSH_JOB, &job);
			}
		job.job_id = KFLOW_AI_JOB_PULL;
		if (ioctl(fd, VENDOR_AIS_FLOW_IOC_PULL_JOB, &job) || job.info != KFLOW_AI_PULL_EOL) {
			printf("run %u: FAILED (rv %d info %d)\n", k, job.rv, job.info);
			fails++;
		} else {
			printf("run %u: %.3f s, the last job %u\n", k, now() - t0, job.job_id);
		}
		ioctl(fd, VENDOR_AIS_FLOW_IOC_INPUT_UNINIT, in);
	}
	/* the output layers' out0: the address in their (patched) program's third command */
	for (i = 0; dump && i < n; i++) {
		const uint8_t *m = mem + o_kerl + 44 + 92 * i;
		uint32_t head, prog, psize, a, c, hgt, lofs, cofs, wdt, bytes, x;
		uint64_t cmd;

		if (r32(m + 72) || r32(m + 0) != 1)
			continue;
		/* the output registers decoded below are the CNN's (gen engine CNN / CNN2) */
		if (r32(m + 4) != 1 && r32(m + 4) != 5) {
			printf("AIOUT %u: engine %u, not decoded\n", i, r32(m + 4));
			continue;
		}
		head = r32(m + 20);
		if ((uint64_t)head + 16 > parm_size)
			continue;
		prog = r32(mem + o_kerl + head + 4);
		psize = r32(mem + o_kerl + head + 8);
		if ((uint64_t)prog + psize > parm_size)
			continue;
		a = 0;
		lofs = cofs = wdt = hgt = c = 0;
		for (x = 0; x < psize / 8; x++) {
			cmd = r64(mem + o_kerl + prog + 8 * x);
			if (cmd >> 60 != 8)
				continue;
			switch ((cmd >> 32) & 0xFFF) {
			case 0x044: a = (uint32_t)cmd; break;
			case 0x04C: lofs = (uint32_t)cmd; break;
			case 0x050: cofs = (uint32_t)cmd; break;
			case 0x05C: wdt = cmd & 0x3FF; hgt = (cmd >> 12) & 0x3FF; break;
			case 0x068: c = (cmd >> 8) & 0xFFF; break;
			}
		}
		if (!a || a < phys + o_buf || a >= phys + o_buf + buf_size)
			continue;
		if (!c || !hgt)
			continue;
		end = (uint64_t)(c - 1) * cofs + (uint64_t)(hgt - 1) * lofs + lofs;
		if (!end || a - phys + end > total)
			continue;
		bytes = end;
		printf("AIOUT %u 0x%x %u w %u h %u c %u lofs %u cofs %u\n", i, a - (phys + o_buf),
		       bytes, wdt, hgt, c, lofs, cofs);
		for (x = 0; x < bytes; x++)
			printf("%02x%s", mem[a - phys + x], (x % 32) == 31 || x == bytes - 1 ? "\n" : "");
	}
	ioctl(fd, VENDOR_AIS_FLOW_IOC_DEL_JOBLIST, &list);
	ioctl(fd, VENDOR_AIS_FLOW_IOC_UNMAP_ADDR, &map);
	ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_UNINIT, &id);
	close(fd);
	printf("%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
