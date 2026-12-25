/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/nvtmem.h> on NA51068. There the HDAL memory
 * library is not in the kernel but a module, nvtmem.ko (open_nvtmem here),
 * which exports these calls. The layouts are the NA51068 SDK's (GPL header
 * comm/nvtmem.h): on 32-bit ARM they match NA51103's.
 */
#ifndef _NA51068_SOC_NVT_NVTMEM_H
#define _NA51068_SOC_NVT_NVTMEM_H

#include <linux/types.h>
#include <linux/list.h>
#include <linux/platform_device.h>
#include <linux/soc/nvt/fmem.h>

#define NVT_HDAL_MEM_VERSION	"0.0.5"
#define MAX_DDR_NR		8

typedef enum {
	DDR_ID_SYSTEM = 0,
	DDR_ID0 = DDR_ID_SYSTEM,
	DDR_ID1, DDR_ID2, DDR_ID3, DDR_ID4, DDR_ID5, DDR_ID6, DDR_ID7,
	DDR_ID_MAX,
} ddr_id_t;

typedef enum {
	NVTMEM_PCIE_LOCAL = 0,
	NVTMEM_PCIE_RC = NVTMEM_PCIE_LOCAL,
	NVTMEM_PCIE_EP, NVTMEM_PCIE_EP0, NVTMEM_PCIE_EP1, NVTMEM_PCIE_EP2,
	NVTMEM_PCIE_EP3, NVTMEM_PCIE_EP4, NVTMEM_PCIE_EP5, NVTMEM_PCIE_EP6,
	NVTMEM_PCIE_EP7, NVTMEM_PCIE_EP8, NVTMEM_PCIE_EP9,
	NVTMEM_PCIE_MAX,
} nvtmem_pcie_num_t;

/* NA51103 names for the same values */
typedef ddr_id_t nvtpcie_ddrid_t;
typedef nvtmem_pcie_num_t nvtpcie_chipid_t;

struct nvtmem_ver_info_t {
	struct platform_device	*pdev;
	int			id;
	unsigned int		version;
	unsigned int		patch_level;
	unsigned int		sub_level;
	unsigned int		extra_ver;
	struct list_head	list;
};

typedef struct {
	int nr_banks;			/* banks (DDRs) in this chip */
	struct membank_s {
		phys_addr_t start;
		unsigned long size;	/* unsigned int in the SDK header: same on 32-bit */
		ddr_id_t ddrid;
		nvtmem_pcie_num_t chip;	/* which chip of the system */
	} bank[MAX_DDR_NR];
} nvtmem_ddrinfo_t;

int nvtmem_version_register(struct platform_device *pdev, char *version);
int nvtmem_version_unregister(struct platform_device *pdev);
void *nvtmem_alloc_buffer(struct nvt_fmem_mem_info_t *nvt_fmem_info);
int nvtmem_release_buffer(void *handle);
void *nvtmem_alloc_dsp_buffer(struct nvt_fmem_mem_info_t *nvt_fmem_info);
int nvtmem_release_dsp_buffer(void *handle);
phys_addr_t nvtmem_va_to_pa(unsigned int vaddr);
void nvtmem_get_ddrinfo(nvtmem_ddrinfo_t *info);

#endif
