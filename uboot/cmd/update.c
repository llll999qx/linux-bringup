// SPDX-License-Identifier: GPL-2.0+

#include <command.h>
#include <env.h>
#include <malloc.h>
#include <mapmem.h>
#include <blk.h>
#include <mmc.h>
#include <dm/uclass-id.h>
#include <asm/cache.h>
#include <linux/string.h>
#include <obc_start.h>
#include <obc_fdt_package.h>

#define UPDATE_ADDR         0x86000000UL
#define BLOCK_BYTES         512UL
#define CHUNK_BYTES         (64UL * 1024)
#define CHUNK_BLOCKS        (CHUNK_BYTES / BLOCK_BYTES)

/*
 * These offsets are relative to the selected hardware partition.
 * The end of each slot is exclusive.
 */
#define SD_UBOOT_END        0x000e0000UL
#define EMMC_UBOOT_END      0x00100000UL

enum image_kind {
	IMAGE_UBOOT,
	IMAGE_FDT,
	IMAGE_KERNEL,
	IMAGE_ROOTFS,
};

struct update_image {
	const char *name;
	const char *filename;
	enum image_kind kind;
	unsigned long offset;
	unsigned long limit;
};

static const struct update_image images[] = {
	{
		"uboot", "u-boot.imx", IMAGE_UBOOT,
		0x400UL, 0
	},
	{
		"fdt", "imx6ull-14x14-evk-emmc.dtb", IMAGE_FDT,
		0x100000UL, 0x100000UL
	},
	{
		"kernel", "zImage", IMAGE_KERNEL,
		0x200000UL, 0x2000000UL
	},
	{
		"rootfs", "rootfs.cpio.gz", IMAGE_ROOTFS,
		0x2200000UL, 0x800000UL
	},
};

static const struct update_image *find_image(const char *name)
{
	unsigned int i;

	for (i = 0; i < sizeof(images) / sizeof(images[0]); i++) {
		if (!strcmp(name, images[i].name))
			return &images[i];
	}

	return NULL;
}

/*
 * Save a copy because changing environment variables may invalidate
 * pointers returned by env_get().
 */
static int save_env_value(const char *name, char **saved)
{
	const char *value = env_get(name);

	*saved = NULL;

	if (!value)
		return 0;

	*saved = strdup(value);
	return *saved ? 0 : -1;
}

/*
 * Download without autostart.
 *
 * board_update_maxsize is consumed by the additional check in
 * net/tftp.c. It is restored after the download.
 */
static int download_image(const struct update_image *image,
			  unsigned long limit)
{
	char command[192];
	char *saved_autostart = NULL;
	char *saved_limit = NULL;
	int ret;
	int restore_autostart;
	int restore_limit;
	int len;

	if (save_env_value("autostart", &saved_autostart)) {
		printf("Cannot save autostart\n");
		return CMD_RET_FAILURE;
	}

	if (save_env_value("board_update_maxsize", &saved_limit)) {
		free(saved_autostart);
		printf("Cannot save download limit\n");
		return CMD_RET_FAILURE;
	}

	ret = env_set("autostart", "no");
	if (ret)
		goto restore;

	ret = env_set_hex("board_update_maxsize", limit);
	if (ret)
		goto restore;

	/* Reject stale results if the next download fails. */
	ret = env_set("filesize", NULL);
	if (ret)
		goto restore;

	len = snprintf(command, sizeof(command),
		       "tftpboot 0x%lx %s", UPDATE_ADDR, image->filename);
	if (len < 0 || len >= sizeof(command)) {
		ret = CMD_RET_FAILURE;
		goto restore;
	}

	ret = run_command(command, 0);

restore:
	restore_autostart = env_set("autostart", saved_autostart);
	restore_limit = env_set("board_update_maxsize", saved_limit);
	free(saved_autostart);
	free(saved_limit);

	if (restore_autostart || restore_limit) {
		printf("Cannot restore download environment\n");
		return CMD_RET_FAILURE;
	}

	if (ret) {
		printf("Download/setup failed; no storage write\n");
		return CMD_RET_FAILURE;
	}

	return CMD_RET_SUCCESS;
}

static unsigned long read_be32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) |
	       ((unsigned long)p[1] << 16) |
	       ((unsigned long)p[2] << 8) |
	       (unsigned long)p[3];
}

static unsigned long read_le32(const unsigned char *p)
{
	return (unsigned long)p[0] |
	       ((unsigned long)p[1] << 8) |
	       ((unsigned long)p[2] << 16) |
	       ((unsigned long)p[3] << 24);
}

/*
 * Basic format checks only.
 * These do not authenticate an image or prove board compatibility.
 */
static int check_image_header(const struct update_image *image,
			      const unsigned char *data,
			      unsigned long size)
{
	unsigned long total;
	unsigned long start;
	unsigned long end;

	switch (image->kind) {
	case IMAGE_UBOOT:
		if (size < 32 ||
		    data[0] != 0xd1 || data[1] != 0x00 ||
		    data[2] != 0x20 || data[3] != 0x40) {
			printf("Unexpected i.MX IVT header\n");
			return CMD_RET_FAILURE;
		}
		break;

	case IMAGE_FDT:
		if (size < 40 || read_be32(data) != 0xd00dfeedUL) {
			printf("Unexpected DTB header\n");
			return CMD_RET_FAILURE;
		}

		total = read_be32(data + 4);
		if (total < 40 || total > size) {
			printf("Invalid DTB total size\n");
			return CMD_RET_FAILURE;
		}
		break;

	case IMAGE_KERNEL:
		if (size < 0x30 ||
		    read_le32(data + 0x24) != 0x016f2818UL) {
			printf("Expected an ARM zImage\n");
			return CMD_RET_FAILURE;
		}

		start = read_le32(data + 0x28);
		end = read_le32(data + 0x2c);
		if (end <= start || end - start > size) {
			printf("Invalid zImage start/end information\n");
			return CMD_RET_FAILURE;
		}
		break;

	case IMAGE_ROOTFS:
		/*
		 * gzip header: magic, DEFLATE method, reserved flags.
		 * The archive contents are not decompressed here.
		 */
		if (size < 18 ||
		    data[0] != 0x1f || data[1] != 0x8b ||
		    data[2] != 8 || (data[3] & 0xe0)) {
			printf("Expected a gzip-compressed initramfs\n");
			return CMD_RET_FAILURE;
		}
		break;
	}

	return CMD_RET_SUCCESS;
}

/*
 * Select the target and optionally write it in small chunks.
 * Both buffers are allocated before any storage write.
 *
 * The final sector is zero-padded without modifying the downloaded
 * image or reading beyond its actual size.
 */
static int update_mmc_target(int dev, int hwpart,
			    unsigned long start,
			    unsigned long blocks,
			    const unsigned char *image,
			    unsigned long size,
			    int write_image)
{
	struct mmc *mmc;
	struct blk_desc *desc;
	unsigned char *write_buffer = NULL;
	unsigned char *verify_buffer = NULL;
	unsigned long done;
	unsigned long chunk;
	unsigned long bytes;
	unsigned long offset;
	unsigned long copy_bytes;
	unsigned long count;
	int old_hwpart;
	int ret = CMD_RET_FAILURE;

	mmc = find_mmc_device(dev);
	if (!mmc) {
		printf("MMC device %d not found\n", dev);
		return CMD_RET_FAILURE;
	}

	if (mmc_init(mmc)) {
		printf("MMC device %d initialization failed\n", dev);
		return CMD_RET_FAILURE;
	}

	desc = mmc_get_blk_desc(mmc);
	if (!desc) {
		printf("Cannot get block device information\n");
		return CMD_RET_FAILURE;
	}

	old_hwpart = desc->hwpart;

	if (blk_select_hwpart_devnum(UCLASS_MMC, dev, hwpart)) {
		printf("Cannot select hardware partition %d\n", hwpart);
		goto out;
	}

	if (desc->blksz != BLOCK_BYTES) {
		printf("Expected 512-byte sectors\n");
		goto out;
	}

	if (!blocks || start >= desc->lba ||
	    blocks > desc->lba - start) {
		printf("Image range exceeds target capacity\n");
		goto out;
	}

	printf("MMC target ready: device %d, hardware partition %d\n",
	       dev, hwpart);
	printf("Target capacity: %llu sectors\n",
	       (unsigned long long)desc->lba);

	if (!write_image) {
		ret = CMD_RET_SUCCESS;
		goto out;
	}

	if (mmc_getwp(mmc) > 0) {
		printf("Target is write protected\n");
		goto out;
	}

	write_buffer = memalign(ARCH_DMA_MINALIGN, CHUNK_BYTES);
	verify_buffer = memalign(ARCH_DMA_MINALIGN, CHUNK_BYTES);

	if (!write_buffer || !verify_buffer) {
		printf("Cannot allocate write/verification buffers\n");
		goto out;
	}

	printf("Writing and verifying %lu blocks at sector 0x%lx...\n",
	       blocks, start);

	for (done = 0; done < blocks; done += chunk) {
		chunk = blocks - done;
		if (chunk > CHUNK_BLOCKS)
			chunk = CHUNK_BLOCKS;

		bytes = chunk * BLOCK_BYTES;
		offset = done * BLOCK_BYTES;

		copy_bytes = size - offset;
		if (copy_bytes > bytes)
			copy_bytes = bytes;

		memset(write_buffer, 0, bytes);
		memcpy(write_buffer, image + offset, copy_bytes);

		count = blk_dwrite(desc, start + done, chunk, write_buffer);
		if (count != chunk) {
			printf("WRITE FAILED near sector 0x%lx\n",
			       start + done);
			printf("Target may contain a partial image\n");
			goto out;
		}

		count = blk_dread(desc, start + done, chunk, verify_buffer);
		if (count != chunk) {
			printf("READBACK FAILED near sector 0x%lx\n",
			       start + done);
			goto out;
		}

		if (memcmp(write_buffer, verify_buffer, bytes)) {
			printf("VERIFY FAILED near sector 0x%lx\n",
			       start + done);
			goto out;
		}
	}

	ret = CMD_RET_SUCCESS;

out:
	free(write_buffer);
	free(verify_buffer);

	if (blk_select_hwpart_devnum(UCLASS_MMC, dev, old_hwpart)) {
		printf("Cannot restore hardware partition %d\n", old_hwpart);
		return CMD_RET_FAILURE;
	}

	return ret;
}

/*
 * Publish actual lengths only after successful write/readback.
 * Names distinguish SD from eMMC.
 *
 * These values are in RAM until the user runs saveenv.
 */
static int record_image_size(const char *target,
			     const struct update_image *image,
			     unsigned long size,
			     unsigned long blocks)
{
	char name[64];

	snprintf(name, sizeof(name), "%s_%s_size", target, image->name);
	if (env_set_hex(name, size))
		return CMD_RET_FAILURE;

	snprintf(name, sizeof(name), "%s_%s_blocks", target, image->name);
	if (env_set_hex(name, blocks))
		return CMD_RET_FAILURE;

	return CMD_RET_SUCCESS;
}

static int do_update(struct cmd_tbl *cmdtp, int flag,
		     int argc, char *const argv[])
{
	struct obc_fdt_package_info package_info;

	struct obc_fdt_region fdt_region;
	const char *fdt_label;

	const struct update_image *image;
	struct update_image selected;
	const char *action;
	const char *slot = "a";
	char size_prefix[16];
	unsigned char *data;
	unsigned long limit;
	unsigned long size;
	unsigned long blocks;
	unsigned long start;
	int dev;
	int hwpart;
	int write_image;
	int ret;

	if (argc != 4 && argc != 5)
		return CMD_RET_USAGE;

	image = find_image(argv[1]);
	if (!image)
		return CMD_RET_USAGE;

	if (!strcmp(argv[2], "sd"))
		dev = 0;
	else if (!strcmp(argv[2], "emmc"))
		dev = 1;
	else
		return CMD_RET_USAGE;

	/*
	 * U-Boot remains a single image:
	 * update uboot <sd|emmc> <check|write>
	 *
	 * Other images accept an optional slot:
	 * update kernel emmc b write
	 * Old four-argument commands still select A.
	 */
	if (image->kind == IMAGE_UBOOT) {
		if (argc != 4)
			return CMD_RET_USAGE;
		action = argv[3];
	} else if (argc == 5) {
		slot = argv[3];
		if (strcmp(slot, "a") && strcmp(slot, "b"))
			return CMD_RET_USAGE;
		action = argv[4];
	} else {
		action = argv[3];
	}

	if (!strcmp(action, "check"))
		write_image = 0;
	else if (!strcmp(action, "write"))
		write_image = 1;
	else
		return CMD_RET_USAGE;

	/* Copy the configuration before selecting the B offset. */
	selected = *image;

	if (!strcmp(slot, "b")) {
		switch (selected.kind) {
		case IMAGE_FDT:
			selected.offset = 0x02a00000UL;
			break;
		case IMAGE_KERNEL:
			selected.offset = 0x02b00000UL;
			break;
		case IMAGE_ROOTFS:
			selected.offset = 0x04b00000UL;
			break;
		default:
			return CMD_RET_USAGE;
		}
	}

	image = &selected;

	/*
	 * Keep existing A variable names for compatibility.
	 * A: emmc_kernel_size
	 * B: emmc_b_kernel_size
	 */
	if (!strcmp(slot, "b"))
		snprintf(size_prefix, sizeof(size_prefix),
			 "%s_b", argv[2]);
	else
		snprintf(size_prefix, sizeof(size_prefix),
			 "%s", argv[2]);
	hwpart = 0;
	limit = image->limit;
	/*
	* eMMC FDT positions come from the control device tree.
	* Keep existing SD behavior for now.
	*/
	if (image->kind == IMAGE_FDT && dev == 1) {
		fdt_label = !strcmp(slot, "b") ? "fdt1" : "fdt0";

		if (obc_get_fdt_region(fdt_label, &fdt_region)) {
			printf("Cannot obtain a valid %s region from device tree\n",
				fdt_label);
			return CMD_RET_FAILURE;
		}

		dev = fdt_region.dev;
		hwpart = fdt_region.hwpart;

		selected.offset = fdt_region.offset;
		selected.limit = fdt_region.capacity;
		limit = selected.limit;

		/* 新增：本次下载带有 512 字节头的设备树包。 */
		selected.filename = "imx6ull-14x14-evk-emmc.dtb.pkg";

		printf("FDT layout source: control device tree, region=%s\n",
			fdt_label);
		
		/* During migration, permit packaged FDT writes to slot B only. */

	}

	if (image->kind == IMAGE_UBOOT) {
		if (dev == 0) {
			limit = SD_UBOOT_END - image->offset;
		} else {
			hwpart = 1;
			limit = EMMC_UBOOT_END - image->offset;
		}
	}

	if (image->kind != IMAGE_UBOOT)
		printf("Firmware slot: %s\n", slot);
	
	printf("File: %s\n", image->filename);
	printf("Target: %s, MMC device %d, hardware partition %d\n",
	       argv[2], dev, hwpart);
	printf("Storage byte offset: 0x%lx\n", image->offset);
	printf("Maximum image size: 0x%lx\n", limit);
	printf("Download address: 0x%lx\n", UPDATE_ADDR);

	ret = download_image(image, limit);
	if (ret)
		return ret;

	size = env_get_hex("filesize", 0);
	if (!size || size > limit) {
		printf("Invalid downloaded size: 0x%lx\n", size);
		return CMD_RET_FAILURE;
	}

	blocks = (size + BLOCK_BYTES - 1) / BLOCK_BYTES;
	if (blocks > limit / BLOCK_BYTES) {
		printf("Rounded image exceeds slot size\n");
		return CMD_RET_FAILURE;
	}

	start = image->offset / BLOCK_BYTES;
	data = map_sysmem(UPDATE_ADDR, size);

	if (image->kind == IMAGE_FDT && dev == 1)
		ret = obc_fdt_package_verify(data, size, limit,
						&package_info);
	else
		ret = check_image_header(image, data, size);

	if (ret) {
		unmap_sysmem(data);
		return ret;
	}

	printf("Image size: 0x%lx (%lu bytes)\n", size, size);
	printf("Start sector: 0x%lx\n", start);
	printf("Block count: 0x%lx (%lu blocks)\n", blocks, blocks);

	ret = update_mmc_target(dev, hwpart, start, blocks,
				data, size, write_image);

	unmap_sysmem(data);

	if (ret)
		return ret;

	if (!write_image) {
		printf("CHECK passed; no storage write.\n");
		return CMD_RET_SUCCESS;
	}

	ret = record_image_size(size_prefix, image, size, blocks);
	if (ret) {
		printf("Storage write/readback passed, but recording sizes failed.\n");
		printf("Boot length variables may be incomplete; do not save them yet.\n");
		return ret;
	}

	printf("UPDATE SUCCESS: written and read-back verified.\n");
	printf("Updated %s_%s_size and %s_%s_blocks in RAM.\n",
	       size_prefix, image->name,
	       size_prefix, image->name);
	printf("Boot scripts and persistent environment were not changed.\n");

	return CMD_RET_SUCCESS;
}

U_BOOT_CMD(
	update, 5, 0, do_update,
	"download and update board firmware with A/B slots",
	"uboot <sd|emmc> <check|write>\n"
	"update <fdt|kernel|rootfs> <sd|emmc> <a|b> <check|write>\n"
	"    Omitting a|b selects A for compatibility.\n"
	"    check: download, check format and target; no storage write\n"
	"    write: download, write and read-back verify\n"
	"    rootfs means rootfs.cpio.gz, not an ext4 image\n"
	"    Does not switch bootcmd or save the environment"
);
