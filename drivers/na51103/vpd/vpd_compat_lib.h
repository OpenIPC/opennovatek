/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_vpd in AArch64: the AArch32 user ABI (the layouts the AArch32 build
 * serves, pinned in vpd_abi.c) for 32-bit callers. Each structure is
 * described as a list of segments in its order; the same list gives both
 * layouts:
 *
 *	R n	n bytes alike in both widths
 *	U n	n words: 32 bits for the caller, unsigned long here
 *		(pointers, handles, addresses; zero-extended in, cut out)
 *	P n	n bytes of padding only in the native (AArch64) layout
 *	Q n	n bytes only in the AArch32 layout (left as they are)
 *	SUB n	another list, n times
 *	BS	a dataout bitstream description (vpd_dout_bs_t; its head is
 *		ordered differently in v2.136)
 *
 * The conversions run into a zeroed native structure and back over the
 * caller's original bytes. No kernel services: tests/vpd_test.c builds
 * this on the host (LP64), where it checks every size against the
 * AArch32 and AArch64 numbers.
 */
#ifndef VPD_COMPAT_LIB_H
#define VPD_COMPAT_LIB_H

#include "vpd_lib.h"

#if NVT_ABI_64

enum { VS_END, VS_R, VS_U, VS_P, VS_Q, VS_SUB, VS_BS };

struct vpd_seg {
	unsigned char k;
	unsigned short n;
	const struct vpd_seg *sub;
};

/* bytes a list covers: AArch32 (w64 0) or native (w64 1) */
size_t vpd_seg_size(const struct vpd_seg *s, int w64);
/* the AArch32 image s32 into the zeroed native structure n64 */
void vpd_seg_in(const struct vpd_seg *s, const void *s32, void *n64);
/* the native structure n64 back over the AArch32 image s32 */
void vpd_seg_out(const struct vpd_seg *s, const void *n64, void *s32);

/* commands converted as one structure */
#define VPD_CC_OUT	1	/* copy back although the number says write only */
#define VPD_CC_VPE	2	/* a vpe trigger: its p_next chain is converted too */
struct vpd_compat_cmd {
	unsigned int cmd;		/* the native number */
	unsigned short size32;		/* the AArch32 size (also in its number) */
	unsigned char flags;
	const struct vpd_seg *seg;
};
extern const struct vpd_compat_cmd vpd_compat_cmds[];
extern const unsigned int vpd_compat_ncmds;
/* the AArch32 number of a command */
unsigned int vpd_compat_cmd32(const struct vpd_compat_cmd *c);
/* the entry for an AArch32 number, NULL if it is not converted this way */
const struct vpd_compat_cmd *vpd_compat_find(unsigned int cmd32);

/* lists used by the special cases (vpd_compat.c) */
extern const struct vpd_seg vpd_seg_graph[], vpd_seg_entity[], vpd_seg_chfd[],
	vpd_seg_h26x[], vpd_seg_dout[], vpd_seg_mdout[], vpd_seg_pollobj[],
	vpd_seg_sig[], vpd_seg_bs[], vpd_seg_vpe[];

/* AArch32 sizes */
#define VPD32_GRAPH		72
#define VPD32_ENTITY		532
#define VPD32_UPDATE		568
#define VPD32_CHFD		20
#define VPD32_POLL_OBJ		56
#define VPD32_MULTI_DOUT	480
#define VPD32_DOUT		256
#define VPD32_BS		192
#define VPD32_PULL		520
#define VPD32_SIG		64
#define VPD32_VPE		360
#define VPD32_MULTI_DIN_V2133	192
#define VPD32_MULTI_DIN_V2132	176

/* the entity data size of a type for an AArch32 caller (-1 unknown) */
int vpd_compat_entity_size(unsigned int type);
/* an entity's data, AArch32 -> native (vpe: one word more, h26x: the set) */
void vpd_compat_entity_in(unsigned int type, const void *d32, void *d64);

/*
 * A whole graph description (VPD_SET_GRAPH) of len32 bytes into g64 (cap
 * bytes): entities and lines in order, their offsets remapped. 0 and
 * *len64, or -1 when the description is malformed or does not fit.
 */
int vpd_compat_graph(const void *g32, unsigned int len32, void *g64, unsigned int cap,
		     unsigned int *len64);
/* the native size a description of len32 bytes needs at most */
unsigned int vpd_compat_graph_cap(unsigned int len32);

/*
 * VPD_PUT_COPY_MULTI_DIN entries of the AArch32 builds (v2.133: 192 bytes,
 * v2.132: 176) into the native (v2.136) entry; the two words vpd writes
 * back go to v2132 ? 104/112 : 120/128.
 */
void vpd_compat_din_in(const void *e32, int v2132, vpd_multi_din_v2132_t *n);
void vpd_compat_din_out(const vpd_multi_din_v2132_t *n, int v2132, void *e32);

/* VPD_PULL_OUT_BUFFER (520 bytes for the caller, number size 256) */
void vpd_compat_pull_in(const void *p32, vpd_pull_t *n);
void vpd_compat_pull_out(const vpd_pull_t *n, void *p32);

#endif /* NVT_ABI_64 */
#endif
