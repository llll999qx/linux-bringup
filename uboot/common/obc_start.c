// SPDX-License-Identifier: GPL-2.0+
#include <stdio.h>
#include <asm/global_data.h>
#include <linux/libfdt.h>
#include <linux/string.h>
#include <obc_start.h>
#include <env.h>

DECLARE_GLOBAL_DATA_PTR;

/* 读取字符串，同时检查字符串是否有效。 */
static const char *obc_get_string(const void *fdt, int node,
                                 const char *property)
{
	const char *value;
	int len;

	value = fdt_getprop(fdt, node, property, &len);

	if (!value || len < 2 || !value[0] ||
	    !memchr(value, '\0', len))
		return NULL;

	return value;
}

/*
 * Query an FDT region from the U-Boot control device tree.
 * This function does not access MMC storage.
 */
int obc_get_fdt_region(const char *label,
		      struct obc_fdt_region *region)
{
	const void *fdt = gd->fdt_blob;
	const fdt32_t *prop;
	const char *name;
	struct obc_fdt_region found = { 0 };
	unsigned long dev, hwpart;
	int node, parts, child, len;
	int matches = 0;

	if (!label || !region || !fdt)
		return -1;

	if (strcmp(label, "fdt0") && strcmp(label, "fdt1"))
		return -1;

	if (fdt_check_header(fdt))
		return -1;

	node = fdt_path_offset(fdt, "/obc_mmc_part");
	if (node < 0)
		return -1;

	name = obc_get_string(fdt, node, "obcpart");
	if (!name || strcmp(name, "obc-mmc"))
		return -1;

	prop = fdt_getprop(fdt, node, "mmc-dev", &len);
	if (!prop || len != sizeof(*prop))
		return -1;
	dev = fdt32_to_cpu(prop[0]);

	prop = fdt_getprop(fdt, node, "mmc-hwpart", &len);
	if (!prop || len != sizeof(*prop))
		return -1;
	hwpart = fdt32_to_cpu(prop[0]);

	/* This configuration currently describes eMMC user area only. */
	if (dev != 1 || hwpart != 0) {
		printf("[OBC] Expected MMC 1, hardware partition 0\n");
		return -1;
	}

	parts = fdt_subnode_offset(fdt, node, "partitions");
	if (parts < 0 ||
	    fdt_node_check_compatible(fdt, parts, "fixed-partitions") ||
	    fdt_address_cells(fdt, parts) != 1 ||
	    fdt_size_cells(fdt, parts) != 1)
		return -1;

	fdt_for_each_subnode(child, fdt, parts) {
		name = obc_get_string(fdt, child, "label");
		if (!name || strcmp(name, label))
			continue;

		if (++matches > 1) {
			printf("[OBC] Duplicate region: %s\n", label);
			return -1;
		}

		prop = fdt_getprop(fdt, child, "reg", &len);
		if (!prop || len != 2 * sizeof(*prop))
			return -1;

		found.offset = fdt32_to_cpu(prop[0]);
		found.capacity = fdt32_to_cpu(prop[1]);
	}

	if (matches != 1)
		return -1;

	if (!found.capacity ||
	    found.offset % 512 || found.capacity % 512) {
		printf("[OBC] Invalid region size or alignment\n");
		return -1;
	}

	/*
	 * This stage supports the existing two 1-MiB FDT slots.
	 * Reject accidental overlaps with kernel/rootfs/environment.
	 */
	if (found.capacity != 0x00100000UL ||
	    found.offset != (!strcmp(label, "fdt0") ?
			    0x00100000UL : 0x02a00000UL)) {
		printf("[OBC] Region conflicts with current firmware layout\n");
		return -1;
	}

	found.dev = dev;
	found.hwpart = hwpart;
	*region = found;

	return 0;
}

int obc_start(void)
{
	const char *slot;

	const void *fdt = gd->fdt_blob;
	const fdt32_t *reg;
	const char *name;
	const char *label;
	int node, parts, child;
	int len, ret;
	unsigned int count = 0;
	unsigned long offset, size;

	printf("\n[OBC] obc_start before main_loop\n");
	printf("[OBC] U-Boot control FDT: %p\n", fdt);

	/* 1. 确认 U-Boot 的设备树存在且头部有效。 */
	if (!fdt) {
		printf("[OBC] No control device tree\n");
		return 0;
	}

	ret = fdt_check_header(fdt);
	if (ret) {
		printf("[OBC] Invalid FDT: %s\n", fdt_strerror(ret));
		return 0;
	}

	/* 2. 找到我们添加的节点。 */
	node = fdt_path_offset(fdt, "/obc_mmc_part");
	if (node < 0) {
		printf("[OBC] /obc_mmc_part not found\n");
		return 0;
	}

	/* 3. 读取 obcpart 字符串。 */
	name = obc_get_string(fdt, node, "obcpart");
	if (!name) {
		printf("[OBC] Missing or invalid obcpart\n");
		return 0;
	}

	printf("[OBC] obcpart=%s\n", name);

	/* 4. 找到 partitions 子节点。 */
	parts = fdt_subnode_offset(fdt, node, "partitions");
	if (parts < 0) {
		printf("[OBC] partitions node not found\n");
		return 0;
	}

	if (fdt_node_check_compatible(fdt, parts, "fixed-partitions")) {
		printf("[OBC] Expected fixed-partitions\n");
		return 0;
	}

	if (fdt_address_cells(fdt, parts) != 1 ||
	    fdt_size_cells(fdt, parts) != 1) {
		printf("[OBC] Expected one address cell and one size cell\n");
		return 0;
	}

	/* 5. 逐个读取 partitions 下面的区域描述。 */
	fdt_for_each_subnode(child, fdt, parts) {
		label = obc_get_string(fdt, child, "label");
		reg = fdt_getprop(fdt, child, "reg", &len);

		if (!label || !reg || len != 2 * sizeof(*reg)) {
			printf("[OBC] Invalid partition label/reg\n");
			continue;
		}

		/* 设备树中的数值采用大端格式，需要转换。 */
		offset = fdt32_to_cpu(reg[0]);
		size = fdt32_to_cpu(reg[1]);

		printf("[OBC] label=%s offset=0x%08lx size=0x%08lx\n",
		       label, offset, size);

		count++;
	}


	printf("[OBC] Parsed %u partition(s); continuing boot\n", count);

	/*
	* Migration switch:
	* unset: preserve the existing raw-DTB startup path.
	* a/b: try loading the selected packaged DTB.
	*/
	slot = env_get("obc_fdt_slot");

	if (slot && slot[0]) {
		if (obc_load_fdt(slot))
			printf("[OBC] FDT package load failed; "
				"returning to normal boot flow\n");
	} else {
		printf("[OBC] Package preload disabled\n");
	}

	return 0;
}
