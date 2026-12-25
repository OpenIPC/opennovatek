// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of open_kflow_ai / open_kdrv_ai's hardware-independent
 * parts: the AI ABI (the ioctl numbers and structure sizes the
 * AHB80N04R-MH-V3 App's libvendor_ai encodes, the version strings it
 * parses, the set-up answers), the link-list command format, a compiled
 * model's checks and address patching (a synthetic model here; with
 * KAI_MODELS=dir also every *_ntnpu.bin the stock App ships -- not in
 * the tree), the run input, and the job graph's runs.
 */
#include "host.h"
#include "../kflow_ai/kflow_ai_state.c"
#include "../kflow_ai/kflow_ai_net.c"
#include "../kflow_ai/kflow_ai_graph.c"
#include "../kdrv_ai/kdrv_ai_regs.h"
#include <dirent.h>

static void test_abi(void)
{
	/* the numbers in the App's code (movw/movt pairs around ioctl()) */
	CHECK_EQ(AI_IOC_GET_VER, 0xc0044d23);
	/* the vendor's user link-list commands (GPL NT9856x ai_ioctl.h) */
	CHECK_EQ(AI_IOC_OPEN, 0xc0044d07);
	CHECK_EQ(AI_IOC_CLOSE, 0xc0044d08);
	CHECK_EQ(AI_IOC_SET_MODE, 0xc0044d0a);
	CHECK_EQ(AI_IOC_SET_LL, 0xc0044d0c);
	CHECK_EQ(AI_IOC_TRIGGER, 0xc0044d10);
	CHECK_EQ(AI_IOC_SET_MAP_ADDR, 0xc0044d13);
	CHECK_EQ(AI_IOC_ENG_INIT, 0xc0044d15);
	CHECK_EQ(AI_IOC_ENG_UNINIT, 0xc0044d16);
	CHECK_EQ(sizeof(AI_DRV_MAP_MEMINFO), 20);
	CHECK_EQ(sizeof(AI_DRV_MODEINFO), 12);
	CHECK_EQ(sizeof(AI_DRV_LL_HEAD), 16);
	CHECK_EQ(sizeof(AI_DRV_LLINFO), 16);
	CHECK_EQ(sizeof(AI_DRV_LLINFO64), 24);
	CHECK_EQ(sizeof(AI_DRV_TRIGINFO), 20);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_VERS, 0xc0106601);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_GET_VER, 0xc0046602);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_GET_NUM, 0xc0086603);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_MEM_INFO, 0xc0206604);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_NET_INIT, 0xc008660b);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_REMAP_ADDR, 0xc044660f);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PARS_MODEL, 0xc0446611);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_INPUT_INIT, 0xc08c6613);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PROC_UPDATE_INFO, 0xc018661a);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PROC_UPDATE_BATCH_INFO, 0xc050661c);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_CORE_INIT, 0xc004661f);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_NEW_JOBLIST, 0xc0146621);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_JOB, 0xc0246629);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_BIND_JOB, 0xc024662a);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PUSH_JOB, 0xc024662c);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PULL_JOB, 0xc024662d);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_JOB3, 0xc0246631);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_WAI_CPU, 0xc0086634);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_WAI_DSP, 0xc0086636);
	CHECK_EQ(KFLOW_AI_IOC_CMD_OUT_WAI, 0xc0d06640);
	CHECK_EQ(KFLOW_AI_IOC_SET_VERSION, 0xc0186642);
	CHECK_EQ(KFLOW_AI_IOC_GET_DEBUG_INFO, 0xc0146643);
	CHECK_EQ(KFLOW_AI_IOC_CMD_PERF_UT_END, 0xc1046645);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_FC_LL_CMD, 0xc004665b);
	/* fixed-width fields: the same on AArch32 and AArch64 builds */
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_MAP_MEM_INFO), 68);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_JOB_INFO), 36);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_UPDATE_NET_INFO), 80);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_CPU_WAI), 8);
	CHECK_EQ(sizeof(struct kai_ll_head), 16);
	/* NN_DATA imem[8] and the net id at 132 of the 140-byte input info */
	CHECK_EQ(4 + KAI_IMEM_MAX * KAI_NN_DATA_SIZE + 4 + 4, VENDOR_AIS_FLOW_PROC_INPUT_SIZE);
}

/* libvendor_ai's check: "MM.mm" as hex, kdrv major 1 minor > 1, kflow major 2 minor > 4 */
static void test_versions(void)
{
	unsigned long maj, min;
	char *e;

	maj = strtoul(KDRV_AI_IMPL_VERSION, &e, 16);
	min = strtoul(e + 1, NULL, 16);
	CHECK(maj == 1 && min > 1);
	maj = strtoul(KFLOW_AI_IMPL_VERSION, &e, 16);
	min = strtoul(e + 1, NULL, 16);
	CHECK(maj == 2 && min > 4);
	CHECK(sizeof(KDRV_AI_IMPL_VERSION) <= 32 && sizeof(KFLOW_AI_IMPL_VERSION) <= 32);
}

static void test_state(void)
{
	static struct kai_state s;
	VENDOR_AIS_FLOW_VERS v = { 0, 0x12345678, 0x00010203, 99 };
	VENDOR_AIS_FLOW_ID id = { 0, 0 };
	VENDOR_AIS_FLOW_CORE_INFO c = { 0x010301 };
	VENDOR_AIS_FLOW_JOBLIST_INFO l = { 2, 40, 30, 29, 0 };
	VENDOR_AIS_FLOW_JOB_INFO j;

	kai_reset(&s);
	kai_vers(&s, &v);
	CHECK_EQ(v.rv, 0);
	kai_get_num(&s, &id);
	CHECK_EQ(id.ai_support_net_max, 16);
	CHECK(!kai_net(&s, 16));
	/* CNN at most 2, NUE and NUE2 one each */
	kai_core_init(&s, &c);
	CHECK_EQ(c.info, 0x010201);
	CHECK_EQ(kai_new_joblist(&s, &l), 0);
	memset(&j, 0, sizeof(j));
	j.proc_id = 2;
	j.job_id = 39;
	CHECK(!kai_job_ok(&s, 2, 39));		/* NET_INIT not done */
	kai_net_init(&s);
	CHECK(kai_job_ok(&s, 2, 39));
	CHECK(!kai_job_ok(&s, 2, 40));
	CHECK(!kai_job_ok(&s, 3, 0));
	CHECK(!kai_job_ok(&s, 16, 0));
	kai_lock_job(&s, &j);
	CHECK_EQ(j.wait_ms, 0);
	j.job_id = 41;
	kai_lock_job(&s, &j);
	CHECK_EQ(j.wait_ms, -1);
	l.max_job_cnt = KAI_MAX_JOBS + 1;
	CHECK_EQ(kai_new_joblist(&s, &l), -1);
	kai_net_uninit(&s);
	CHECK(!kai_job_ok(&s, 2, 0));
}

static void test_ll(void)
{
	/* cnn_ll_upd_cmd(0xf, 0x10, 0x40000000) in the App's model */
	CHECK_EQ(kai_ll_upd(0xF, 0x10, 0x40000000), 0x8000f01040000000ull);
	CHECK_EQ(kai_ll_nextll(0x9db4, 0), 0x20000000009db400ull);
	CHECK_EQ(kai_ll_nextupd(0x1000), 0x4000000000100000ull);
	CHECK_EQ(kai_ll_type(0x8000f20000000000ull), KAI_LL_UPD);
	CHECK_EQ(kai_ll_type(0x9000f20000000000ull), KAI_LL_SUPD);
	CHECK_EQ(kai_ll_type(0x8800f20000000000ull), KAI_LL_UPD);	/* oupd */
	CHECK_EQ(kai_ll_type(0x20000000009db40cull), KAI_LL_NEXTLL);
	CHECK_EQ(kai_ll_type(0), KAI_LL_NULL);
	CHECK_EQ(kai_ll_reg(0x8000f04440055f00ull), 0x044);
	CHECK_EQ(kai_ll_val(0x8000f04440055f00ull), 0x40055f00);
	CHECK_EQ(kai_ll_addr(0x20000000009db40cull), 0x9db4);
	CHECK_EQ(kai_ll_set_addr(0x20000000009db40cull, 0x12345678), 0x200000123456780cull);
	/* the engines' control registers: list address, idle bit */
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_CNN].ll_addr, 0x040);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_CNN].dma, 0x214);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_CNN].idle, 0x214);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_CNN].idle_bit, 16);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_CNN].fire_clr, 0);
	CHECK_EQ(kai_eng_addr_limit(&kai_eng_desc[KDRV_AI_ENG_CNN]), 1ull << 36);
	CHECK_EQ(kai_eng_addr_limit(&kai_eng_desc[KDRV_AI_ENG_NUE2]), 1ull << 32);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_NUE2].idle_bit, 31);
	CHECK_EQ(kai_eng_desc[KDRV_AI_ENG_NUE].res, KAI_RES_NUE);
}

/* ---- a synthetic model ---- */

#define M_PARM		0x1000
static u8 parm[M_PARM];

static void put_mctrl(unsigned int i, u32 trig, u32 eng, u32 mode, u32 layer, u32 addr,
		      u32 imem, u32 icnt, u32 omem, u32 ocnt)
{
	u8 *p = parm + KAI_HEAD_SIZE + i * KAI_MCTRL_SIZE;

	memset(p, 0, KAI_MCTRL_SIZE);
	kai_wr32(p + 4 * KAI_M_TRIG, trig);
	kai_wr32(p + 4 * KAI_M_ENG, eng);
	kai_wr32(p + 4 * KAI_M_MODE, mode);
	kai_wr32(p + 4 * KAI_M_LAYER, layer);
	kai_wr32(p + 4 * KAI_M_ADDR, addr);
	kai_wr32(p + 4 * KAI_M_IMEM, imem);
	kai_wr32(p + 4 * KAI_M_IMEM_CNT, icnt);
	kai_wr32(p + 4 * KAI_M_OMEM, omem);
	kai_wr32(p + 4 * KAI_M_OMEM_CNT, ocnt);
}

static void put_head(u32 at, u32 mode, u32 prog, u32 size, u32 eng)
{
	kai_wr32(parm + at, mode);
	kai_wr32(parm + at + 4, prog);
	kai_wr32(parm + at + 8, size);
	kai_wr32(parm + at + 12, eng);
}

static void put_cmds(u32 at, const u64 *c, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		kai_wr64(parm + at + 8 * i, c[i]);
}

static u64 cmd(u32 at, unsigned int i)
{
	return kai_rd64(parm + at + 8 * i);
}

static const struct kai_net_mem mem = {
	.parm_pa = 0x20000000, .model_pa = 0x21000000, .buf_pa = 0x22000000,
	.model_va = 0x71000000, .buf_va = 0x72000000,
};

/*
 * Layer 0: NUE2 preprocessing (inputs 0, outputs into the buffer);
 * layer 1: a CNN conv in two stripes sharing the I/O tables; layer 2: a
 * depthwise CNN layer of two lists joined by a next ll.
 */
static void build_model(void)
{
	static const u64 nue2[] = {
		0x8000f00800000000ull, 0x8000f00c00000000ull, 0x8000f01000000000ull,
		0x8000f0184006e000ull, 0x8000f01c40037000ull, 0x8000f02040000000ull,
		0x8000f00400004003ull, 0x8000f20000000000ull, 0,
	};
	static const u64 conv[] = {
		0x8000f01040000000ull, 0x8000f03c00000000ull, 0x8000f04400000000ull,
		0x8000f048400a5000ull, 0x8000f03020001ea0ull, 0x8000f03420002128ull,
		0x8000f03820002128ull, 0x8000f00400001600ull, 0x8000f20000000000ull, 0,
	};
	u64 dw[24];
	unsigned int i;

	memset(parm, 0, sizeof(parm));
	kai_wr32(parm + 4 * KAI_H_CHIP_ID, 0x01010007);
	kai_wr32(parm + 4 * KAI_H_MCTRL_NUM, 4);
	/* the I/O tables at 0x200 (layer 0), 0x300 (layer 1), 0x380 (layer 2) */
	kai_wr32(parm + 0x200 + 16, 0x40000000);	/* imem[1]: buffer + 0 */
	kai_wr32(parm + 0x200 + 20, 0x40000000);
	kai_wr32(parm + 0x280, 0x4006e000);		/* omem[0] */
	kai_wr32(parm + 0x284, 0x4006e000);
	kai_wr32(parm + 0x300, 0x40000000);
	kai_wr32(parm + 0x304, 0x40000000);
	kai_wr32(parm + 0x310, 0x20000010);		/* a weight table entry */
	kai_wr32(parm + 0x314, 0x20000010);
	put_mctrl(0, KAI_TRIG_LL, KAI_GEN_ENG_NUE2, 11, 0, 0x400, 0x200, 8, 0x280, 3);
	put_mctrl(1, KAI_TRIG_LL, KAI_GEN_ENG_CNN, 0, 1, 0x410, 0x300, 2, 0x380, 1);
	put_mctrl(2, KAI_TRIG_LL, KAI_GEN_ENG_CNN, 0, 1, 0x420, 0x300, 2, 0x380, 1);
	put_mctrl(3, KAI_TRIG_LL, KAI_GEN_ENG_CNN, KAI_NN_DEPTHWISE, 2, 0x430, 0x380, 1, 0x380, 1);
	put_head(0x400, 9, 0x500, sizeof(nue2), KDRV_AI_ENG_NUE2);
	put_head(0x410, 1, 0x600, sizeof(conv), KDRV_AI_ENG_CNN);
	put_head(0x420, 1, 0x700, sizeof(conv), KDRV_AI_ENG_CNN);
	put_cmds(0x500, nue2, 9);
	put_cmds(0x600, conv, 10);
	put_cmds(0x700, conv, 10);
	/* depthwise: block 0 (9 cmds), next ll to 0x850, block 1 (9 cmds), null */
	for (i = 0; i < 9; i++)
		dw[i] = conv[i];
	dw[9] = kai_ll_nextll(0x850, 0);
	for (i = 0; i < 9; i++)
		dw[10 + i] = conv[i] + 0x100;		/* other buffer offsets */
	dw[19] = 0;
	put_head(0x430, 1, 0x800, 20 * 8, KDRV_AI_ENG_CNN);
	put_cmds(0x800, dw, 10);
	put_cmds(0x850, dw + 10, 10);
	/* that put block 1 at 0x850, and the program's size covers 0x800..0x8a0 */
	put_head(0x430, 1, 0x800, 0x8a0 - 0x800, KDRV_AI_ENG_CNN);
}

static void test_net(void)
{
	const char *why;
	struct kai_layer l;
	u8 imem[KAI_IMEM_MAX * KAI_NN_DATA_SIZE];

	build_model();
	CHECK_EQ(kai_net_check(parm, M_PARM, &why), 0);
	CHECK_EQ(kai_net_check(parm, 0x500, &why), -EINVAL);	/* programs cut off */
	CHECK_EQ(kai_net_layer(parm, M_PARM, 0, &l), 0);
	CHECK_EQ(l.eng, KDRV_AI_ENG_NUE2);
	CHECK_EQ(l.ll_off, 0x500);
	CHECK_EQ(kai_net_layer(parm, M_PARM, 4, &l), -EINVAL);

	CHECK_EQ(kai_net_patch(parm, M_PARM, &mem), 0);
	/* NUE2: inputs stay 0, outputs into the buffer */
	CHECK_EQ(cmd(0x500, 0), 0x8000f00800000000ull);
	CHECK_EQ(cmd(0x500, 3), 0x8000f0182206e000ull);
	CHECK_EQ(cmd(0x500, 5), 0x8000f02022000000ull);
	CHECK_EQ(cmd(0x500, 6), 0x8000f00400004003ull);		/* not an address */
	/* CNN: the 7 address registers, weights from the model's base */
	CHECK_EQ(cmd(0x600, 0), 0x8000f01022000000ull);
	CHECK_EQ(cmd(0x600, 3), 0x8000f048220a5000ull);
	CHECK_EQ(cmd(0x600, 4), 0x8000f03021001ea0ull);
	CHECK_EQ(cmd(0x600, 6), 0x8000f03821002128ull);
	CHECK_EQ(cmd(0x600, 7), 0x8000f00400001600ull);
	/* the I/O tables: pa physical, va the user's; once for the two stripes */
	CHECK_EQ(kai_rd32(parm + 0x300), 0x22000000);
	CHECK_EQ(kai_rd32(parm + 0x304), 0x72000000);
	CHECK_EQ(kai_rd32(parm + 0x310), 0x21000010);
	CHECK_EQ(kai_rd32(parm + 0x314), 0x71000010);
	CHECK_EQ(kai_rd32(parm + 0x280), 0x2206e000);
	/* depthwise: both blocks mapped, the next ll physical */
	CHECK_EQ(cmd(0x800, 0), 0x8000f01022000000ull);
	CHECK_EQ(kai_ll_addr(cmd(0x800, 9)), 0x20000850);
	CHECK_EQ(cmd(0x850, 0), 0x8000f01022000100ull);
	CHECK_EQ(cmd(0x850, 4), 0x8000f03021001fa0ull);
	CHECK_EQ(cmd(0x850, 9), 0);

	/* the run's input: NUE2 SAI0 / SAI1 (Y, UV), then taken back */
	memset(imem, 0, sizeof(imem));
	kai_wr32(imem + 0, 0x30000000);
	kai_wr32(imem + 8, 1920 * 1080);
	kai_wr32(imem + 16, 0x301fa400);
	kai_wr32(imem + 24, 1920 * 540);
	CHECK_EQ(kai_net_input(parm, M_PARM, imem, KAI_IMEM_MAX, 1), 0);
	CHECK_EQ(cmd(0x500, 0), 0x8000f00830000000ull);
	CHECK_EQ(cmd(0x500, 1), 0x8000f00c301fa400ull);
	CHECK_EQ(cmd(0x500, 2), 0x8000f01000000000ull);		/* no third plane */
	CHECK_EQ(kai_rd32(parm + 0x200), 0x30000000);		/* the input table */
	CHECK_EQ(kai_net_input(parm, M_PARM, imem, KAI_IMEM_MAX, -1), 0);
	CHECK_EQ(cmd(0x500, 0), 0x8000f00800000000ull);
	CHECK_EQ(cmd(0x500, 1), 0x8000f00c00000000ull);
	CHECK_EQ(kai_rd32(parm + 0x200), 0);
	CHECK_EQ(kai_net_input(parm, M_PARM, imem, KAI_IMEM_MAX + 1, 1), -EINVAL);
}

/* models that would make the patching or the input write where they should not */
static void test_net_hostile(void)
{
	u8 imem[KAI_IMEM_MAX * KAI_NN_DATA_SIZE];
	const char *why;
	u64 c0;

	/*
	 * Layer 1's program is one null command lying on layer 2's input
	 * table words (IMEM, IMEM_CNT): no table before the patch, 32
	 * entries far outside the parameters once its address is physical.
	 */
	build_model();
	kai_wr32(parm + KAI_HEAD_SIZE + 2 * KAI_MCTRL_SIZE + 4 * KAI_M_LAYER, 5);
	put_head(0x410, 1, KAI_HEAD_SIZE + 2 * KAI_MCTRL_SIZE + 4 * KAI_M_IMEM, 8,
		 KDRV_AI_ENG_CNN);
	kai_wr64(parm + KAI_HEAD_SIZE + 2 * KAI_MCTRL_SIZE + 4 * KAI_M_IMEM, (u64)0x00100000 << 8);
	CHECK_EQ(kai_net_check(parm, M_PARM, &why), 0);
	CHECK_EQ(kai_net_patch(parm, M_PARM, &mem), -EINVAL);
	CHECK_EQ(kai_net_check(parm, 0x80000000u, &why), -EINVAL);

	/* two inputs, the second command not an update: refused, nothing changed */
	build_model();
	CHECK_EQ(kai_net_patch(parm, M_PARM, &mem), 0);
	memset(imem, 0, sizeof(imem));
	kai_wr32(imem + 0, 0x30000000);
	kai_wr32(imem + 8, 64);
	kai_wr32(imem + 16, 0x30001000);
	kai_wr32(imem + 24, 32);
	c0 = cmd(0x500, 0);
	kai_wr64(parm + 0x508, 0);
	CHECK_EQ(kai_net_input(parm, M_PARM, imem, KAI_IMEM_MAX, 1), -EINVAL);
	CHECK_EQ(cmd(0x500, 0), c0);
	CHECK_EQ(kai_rd32(parm + 0x200), 0);

	/* a NUE2 program of one command at the parameters' end: the second input is past it */
	build_model();
	put_head(0x400, 9, 0x500, 8, KDRV_AI_ENG_NUE2);
	CHECK_EQ(kai_net_input(parm, 0x508, imem, KAI_IMEM_MAX, 1), -EINVAL);
	CHECK_EQ(cmd(0x500, 0), 0x8000f00800000000ull);
	/* with one input it fits */
	memset(imem + 16, 0, 16);
	CHECK_EQ(kai_net_input(parm, 0x508, imem, KAI_IMEM_MAX, 1), 0);
	CHECK_EQ(cmd(0x500, 0), 0x8000f00830000000ull);
}

/*
 * Parameters as libvendor_ai 02.05 hands them in: table pointers and
 * program addresses its virtual addresses, tagged addresses physical,
 * layer 1 chained to layer 2 by a next ll into user_parm, its own value
 * in the first layer's input. Back to the file's form, then patched:
 * the same programs as from the file, chained inside the kernel's copy.
 */
static void test_user_mapped(void)
{
	static u8 file[M_PARM];
	const struct kai_net_user u = {
		.parm_va = 0x6f55e500, .parm_pa = 0x0f488500,
		.model_pa = 0x01000000, .model_size = 0x1000000,
		.buf_pa = 0x02000000, .buf_size = 0x1000000,
	};
	struct kai_net_mem um = mem;
	static const unsigned int ptr[] = { KAI_M_ADDR, KAI_M_IMEM, KAI_M_OMEM };
	unsigned int i, k;

	build_model();
	memcpy(file, parm, sizeof(file));
	CHECK_EQ(kai_net_unmap(parm, M_PARM, &u), 0);		/* the file's form: kept */
	CHECK(!memcmp(file, parm, sizeof(file)));

	/* what the library does to it */
	um.parm_pa = u.parm_pa;
	um.model_pa = u.model_pa;
	um.buf_pa = u.buf_pa;
	CHECK_EQ(kai_net_patch(parm, M_PARM, &um), 0);
	for (i = 0; i < 4; i++) {
		u8 *m = parm + KAI_HEAD_SIZE + i * KAI_MCTRL_SIZE;

		for (k = 0; k < 3; k++)
			kai_wr32(m + 4 * ptr[k], kai_rd32(m + 4 * ptr[k]) + u.parm_va);
	}
	for (i = 0x400; i <= 0x430; i += 0x10)
		kai_wr32(parm + i + 4, kai_rd32(parm + i + 4) + u.parm_va);
	kai_wr64(parm + 0x600 + 9 * 8, kai_ll_nextll((u32)u.parm_pa + 0x700, 0));
	kai_wr64(parm + 0x500, 0x8000f0086733b900ull);
	kai_wr64(parm + 0x508, 0x8000f00c674bc900ull);
	CHECK_EQ(kai_net_check(parm, M_PARM, &(const char *){ NULL }), -EINVAL);

	CHECK_EQ(kai_net_unmap(parm, M_PARM, &u), 1);
	CHECK_EQ(kai_mctrl(parm, 1, KAI_M_ADDR), 0x410);
	CHECK_EQ(kai_mctrl(parm, 1, KAI_M_IMEM), 0x300);
	CHECK_EQ(kai_rd32(parm + 0x410 + 4), 0x600);
	CHECK_EQ(cmd(0x500, 0), 0x8000f00800000000ull);	/* the library's input out */
	CHECK_EQ(cmd(0x500, 1), 0x8000f00c00000000ull);
	CHECK_EQ(cmd(0x500, 3), 0x8000f0180206e000ull);	/* physical: kept */
	CHECK_EQ(kai_ll_addr(cmd(0x600, 9)), 0x700);
	CHECK_EQ(kai_ll_addr(cmd(0x800, 9)), 0x850);
	/* the library maps a multi-list program's first block only */
	kai_wr64(parm + 0x850, 0x8000f01040000100ull);
	CHECK_EQ(kai_net_patch(parm, M_PARM, &mem), 0);
	CHECK_EQ(cmd(0x500, 3), 0x8000f0180206e000ull);	/* not mapped twice */
	CHECK_EQ(cmd(0x600, 4), 0x8000f03001001ea0ull);
	CHECK_EQ(kai_rd32(parm + 0x300), 0x02000000);
	CHECK_EQ(cmd(0x850, 0), 0x8000f01022000100ull);	/* that block's tag mapped */
	CHECK_EQ(kai_ll_type(cmd(0x600, 9)), KAI_LL_NEXTLL);	/* the chain, in the kernel's copy */
	CHECK_EQ(kai_ll_addr(cmd(0x600, 9)), 0x20000700);
	CHECK_EQ(kai_ll_addr(cmd(0x800, 9)), 0x20000850);
	CHECK_EQ(cmd(0x700, 9), 0);
}

/*
 * The stock App's models, when KAI_MODELS names a directory holding them:
 * each checks, patches with every LL address command made physical and
 * inside the parameters / weights / buffer, and takes an input.
 */
static void test_models(void)
{
	const char *dir = getenv("KAI_MODELS");
	struct dirent *de;
	DIR *d;
	int seen = 0;

	if (!dir || !(d = opendir(dir)))
		return;
	while ((de = readdir(d))) {
		char path[512];
		u8 *buf, imem[KAI_IMEM_MAX * KAI_NN_DATA_SIZE];
		const char *why;
		FILE *f;
		long len;
		u32 n, i, model, ioff;
		struct kai_net_mem mm = mem;

		if (!strstr(de->d_name, "_ntnpu.bin"))
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		f = fopen(path, "rb");
		if (!f)
			continue;
		fseek(f, 0, SEEK_END);
		len = ftell(f);
		rewind(f);
		buf = malloc(len);
		if (fread(buf, 1, len, f) != (size_t)len)
			len = 0;
		fclose(f);
		model = kai_head(buf, KAI_H_MODEL_SIZE);
		ioff = len - model;		/* the parameters, then the weights */
		if (kai_net_check(buf, ioff, &why))
			printf("    %s: %s\n", de->d_name, why);
		CHECK_EQ(kai_net_check(buf, ioff, &why), 0);
		CHECK(kai_net_patch(buf, ioff, &mm) == 0);
		n = kai_head(buf, KAI_H_MCTRL_NUM);
		for (i = 0; i < n; i++) {
			struct kai_layer l;
			u32 k;

			if (kai_net_layer(buf, ioff, i, &l))
				continue;
			/* the address commands at the program's start */
			for (k = 0; k < kai_ll_addr_cmds(l.eng) && k < l.ll_size / 8; k++) {
				u64 c = kai_rd64(buf + l.ll_off + 8 * k);
				u32 v = kai_ll_val(c);

				CHECK(!v || (v >= mem.parm_pa && v < mem.buf_pa + 0x1000000));
			}
			/* and every next ll */
			for (k = 0; k < l.ll_size / 8; k++) {
				u64 c = kai_rd64(buf + l.ll_off + 8 * k);

				if (kai_ll_type(c) == KAI_LL_NEXTLL)
					CHECK(kai_ll_addr(c) >= mem.parm_pa &&
					      kai_ll_addr(c) < mem.parm_pa + ioff);
			}
		}
		memset(imem, 0, sizeof(imem));
		kai_wr32(imem, 0x30000000);
		kai_wr32(imem + 8, 1);
		CHECK_EQ(kai_net_input(buf, ioff, imem, KAI_IMEM_MAX, 1), 0);
		printf("    %s: %u layers checked and patched\n", de->d_name, n);
		free(buf);
		seen++;
	}
	closedir(d);
	CHECK(seen > 0);
}

/* ---- the job graph ---- */

#define G_JOBS		16
static struct kai_job gjob[G_JOBS];
static u32 gfrom[64], gto[64], gcsr[64];

static int run_all(struct kai_graph *g, const u32 *heads, int nheads, int fail_job,
		   u32 *order, int *norder)
{
	u32 q[G_JOBS], r[G_JOBS];
	int nq = 0, i, over = 0, n;

	*norder = 0;
	for (i = 0; i < nheads; i++) {
		n = kai_run_push(g, heads[i], q + nq, G_JOBS - nq);
		if (n < 0)
			return -1;
		nq += n;
	}
	while (nq && !over) {
		u32 id = q[0];

		memmove(q, q + 1, --nq * sizeof(q[0]));
		g->job[id].state = KAI_JS_RUN;
		order[(*norder)++] = id;
		n = kai_run_done(g, id, (int)id == fail_job ? -5 : 0, r, G_JOBS, &over);
		memcpy(q + nq, r, n * sizeof(r[0]));
		nq += n;
	}
	return over;
}

static void test_graph(void)
{
	struct kai_graph g;
	u32 order[G_JOBS], heads[2];
	int n, i;

	/* 0 -> {1, 2}; {1, 2} -> 3; 3 -> {4, 5}; 6 alone (a second head) */
	kai_graph_init(&g, G_JOBS, 64, gjob, gfrom, gto, gcsr);
	for (i = 0; i < 7; i++)
		CHECK_EQ(kai_graph_set(&g, i, 10 + i, 0, 0), 0);
	CHECK_EQ(kai_graph_bind(&g, 0, 1), 0);
	CHECK_EQ(kai_graph_bind(&g, 0, 2), 0);
	CHECK_EQ(kai_graph_bind(&g, 1, 3), 0);
	CHECK_EQ(kai_graph_bind(&g, 2, 3), 0);
	CHECK_EQ(kai_graph_bind(&g, 3, 4), 0);
	CHECK_EQ(kai_graph_bind(&g, 3, 5), 0);
	CHECK_EQ(kai_graph_bind(&g, 3, 3), -1);
	CHECK_EQ(kai_graph_bind(&g, 3, G_JOBS), -1);
	heads[0] = 0;
	heads[1] = 6;
	CHECK_EQ(run_all(&g, heads, 2, -1, order, &n), 1);
	CHECK_EQ(n, 7);
	CHECK_EQ(order[0], 0);
	/* 3 only after both 1 and 2 */
	for (i = 0; i < n && order[i] != 3; i++)
		;
	CHECK(i >= 3);
	CHECK_EQ(g.ndest, 3);
	CHECK_EQ(g.rv, 0);
	CHECK(!g.running);
	CHECK_EQ(g.done_runs, 1);
	/* the same graph again: a second run, every job once more */
	CHECK_EQ(run_all(&g, heads, 2, -1, order, &n), 1);
	CHECK_EQ(n, 7);
	CHECK_EQ(g.runs, 2);
	/* a job that is not set cannot be pushed */
	CHECK_EQ(kai_run_push(&g, 9, order, G_JOBS), -1);
	/* a failure ends the run there: none of its descendants run */
	CHECK_EQ(run_all(&g, heads, 2, 1, order, &n), 1);
	CHECK_EQ(g.rv, -5);
	for (i = 0; i < n; i++)
		CHECK(order[i] != 3 && order[i] != 4);
	CHECK_EQ(g.failed_runs, 1);
	/* the graph cannot change during a run; abort drops it */
	n = kai_run_push(&g, 0, order, G_JOBS);
	CHECK_EQ(n, 1);
	CHECK_EQ(kai_graph_set(&g, 7, 0, 0, 0), -1);
	CHECK_EQ(kai_graph_bind(&g, 5, 7), -1);
	kai_run_abort(&g);
	CHECK(!g.running);
	/* clearing a job drops its binds */
	CHECK_EQ(kai_graph_clr(&g, 3), 0);
	CHECK_EQ(g.nbind, 2);
	CHECK_EQ(g.nset, 6);

	/* a job with parents pushed while no run goes on starts none */
	n = kai_run_push(&g, 1, order, G_JOBS);
	CHECK_EQ(n, 0);
	CHECK(!g.running);

	/* binds to and from a job never set: its neighbours do not wait for it */
	kai_graph_init(&g, G_JOBS, 64, gjob, gfrom, gto, gcsr);
	for (i = 0; i < 3; i++)
		CHECK_EQ(kai_graph_set(&g, i, 10 + i, 0, 0), 0);
	CHECK_EQ(kai_graph_bind(&g, 0, 1), 0);
	CHECK_EQ(kai_graph_bind(&g, 9, 2), 0);		/* 9 is never set */
	CHECK_EQ(kai_graph_bind(&g, 1, 9), 0);
	heads[0] = 0;
	heads[1] = 2;
	CHECK_EQ(run_all(&g, heads, 2, -1, order, &n), 1);
	CHECK_EQ(n, 3);
	CHECK_EQ(g.ndest, 2);
	CHECK_EQ(g.rv, 0);

	/* a cycle (1 -> 2 -> 1 behind head 0): refused, no run */
	kai_graph_init(&g, G_JOBS, 64, gjob, gfrom, gto, gcsr);
	for (i = 0; i < 3; i++)
		CHECK_EQ(kai_graph_set(&g, i, 10 + i, 0, 0), 0);
	CHECK_EQ(kai_graph_bind(&g, 0, 1), 0);
	CHECK_EQ(kai_graph_bind(&g, 1, 2), 0);
	CHECK_EQ(kai_graph_bind(&g, 2, 1), 0);
	CHECK_EQ(kai_run_push(&g, 0, order, G_JOBS), -1);
	CHECK(!g.running);
	/* the cycle cleared: runs again */
	CHECK_EQ(kai_graph_clr(&g, 2), 0);
	heads[0] = 0;
	CHECK_EQ(run_all(&g, heads, 1, -1, order, &n), 1);
	CHECK_EQ(n, 2);
}

int main(void)
{
	test_abi();
	test_versions();
	test_state();
	test_ll();
	test_net();
	test_net_hostile();
	test_user_mapped();
	test_models();
	test_graph();
	TEST_DONE();
}
