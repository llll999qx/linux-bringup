// SPDX-License-Identifier: GPL-2.0+
#include <stdio.h>
#include <command.h>
#include <blk.h>
#include <mmc.h>
#include <malloc.h>
#include <mapmem.h>
#include <asm/cache.h>
#include <linux/string.h>
#include <obc_start.h>
#include <obc_fdt_package.h>

#define OBC_FDT_ADDR       0x85000000UL
#define OBC_FDT_SLOT_SIZE  0x00100000UL
#define OBC_BLOCK_SIZE     512UL

static unsigned long obc_read_le32(const unsigned char *p)
{
	return (unsigned long)p[0] |
	       ((unsigned long)p[1] << 8) |
	       ((unsigned long)p[2] << 16) |
	       ((unsigned long)p[3] << 24);
}

/*
 * Read a complete FDT slot into an allocated temporary buffer.
 * Publish the DTB at OBC_FDT_ADDR only after verification and
 * successful restoration of the original MMC hardware partition.
 */
int obc_load_fdt(const char *slot)
{
	struct obc_fdt_region region;
	struct obc_fdt_package_info info;
	struct mmc *mmc;
	struct blk_desc *desc;
	unsigned char *buffer;
	void *destination;
	const char *label;
	unsigned long start, blocks, payload_size, package_size;
	int old_hwpart;
	int ret = -1;
	int restore_ret;

	/*
	 * Invalidate the previous DTB magic first.
	 * A failed load must not leave an old DTB looking usable.
	 */
	destination = map_sysmem(OBC_FDT_ADDR, sizeof(unsigned int));
	memset(destination, 0, sizeof(unsigned int));
	unmap_sysmem(destination);

	if (!slot || (strcmp(slot, "a") && strcmp(slot, "b"))) {
		printf("[OBC] Slot must be a or b\n");
		return -1;
	}

	label = !strcmp(slot, "b") ? "fdt1" : "fdt0";

	if (obc_get_fdt_region(label, &region)) {
		printf("[OBC] Cannot obtain region %s\n", label);
		return -1;
	}

	if (region.capacity != OBC_FDT_SLOT_SIZE ||
	    region.offset % OBC_BLOCK_SIZE) {
		printf("[OBC] Unsupported FDT region\n");
		return -1;
	}

	buffer = memalign(ARCH_DMA_MINALIGN, region.capacity);
	if (!buffer) {
		printf("[OBC] Cannot allocate FDT buffer\n");
		return -1;
	}

	mmc = find_mmc_device(region.dev);
	if (!mmc || mmc_init(mmc)) {
		printf("[OBC] MMC initialization failed\n");
		goto out;
	}

	desc = mmc_get_blk_desc(mmc);
	if (!desc) {
		printf("[OBC] Cannot get MMC block descriptor\n");
		goto out;
	}

	old_hwpart = desc->hwpart;

	if (blk_select_hwpart_devnum(UCLASS_MMC, region.dev,
				    region.hwpart)) {
		printf("[OBC] Cannot select MMC hardware partition\n");
		goto restore;
	}

	start = region.offset / OBC_BLOCK_SIZE;
	blocks = region.capacity / OBC_BLOCK_SIZE;

	if (desc->blksz != OBC_BLOCK_SIZE ||
	    start >= desc->lba || blocks > desc->lba - start) {
		printf("[OBC] Invalid MMC range\n");
		goto restore;
	}

	printf("[OBC] Read %s: MMC %d, hwpart %d, offset 0x%lx\n",
	       label, region.dev, region.hwpart, region.offset);

	if (blk_dread(desc, start, blocks, buffer) != blocks) {
		printf("[OBC] MMC read failed\n");
		goto restore;
	}

	/*
	 * The complete slot is already in RAM.
	 * This untrusted length is only used after a strict bounds check;
	 * it never controls the MMC read or memory allocation.
	 */
	payload_size = obc_read_le32(buffer + OBC_FDT_OFF_PAYLOAD_SIZE);

	if (payload_size > region.capacity - OBC_FDT_HEADER_SIZE) {
		printf("[OBC] Package length exceeds slot capacity\n");
		goto restore;
	}

	package_size = OBC_FDT_HEADER_SIZE + payload_size;

	if (obc_fdt_package_verify(buffer, package_size,
				   region.capacity, &info))
		goto restore;

	ret = 0;

restore:
	restore_ret = blk_select_hwpart_devnum(UCLASS_MMC, region.dev,
					      old_hwpart);
	if (restore_ret) {
		printf("[OBC] Cannot restore MMC hardware partition\n");
		ret = -1;
	}

	if (!ret) {
		destination = map_sysmem(OBC_FDT_ADDR, info.payload_size);
		memcpy(destination, info.payload, info.payload_size);
		unmap_sysmem(destination);

		printf("[OBC] FDT slot %s ready at 0x%lx, "
		       "size %u, version %u\n",
		       slot, OBC_FDT_ADDR,
		       info.payload_size, info.image_version);
	}

out:
	free(buffer);
	return ret;
}

static int do_obc_load_fdt(struct cmd_tbl *cmdtp, int flag,
			   int argc, char *const argv[])
{
	if (argc != 2)
		return CMD_RET_USAGE;

	return obc_load_fdt(argv[1]) ?
		CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

U_BOOT_CMD(
	obc_load_fdt, 2, 0, do_obc_load_fdt,
	"load and verify an eMMC FDT package",
	"<a|b>\n"
	"    - read package, verify it and prepare the Linux DTB"
);
