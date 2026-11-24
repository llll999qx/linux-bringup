// SPDX-License-Identifier: GPL-2.0+
#include <stdio.h>
#include <asm/global_data.h>
#include <linux/libfdt.h>
#include <linux/string.h>
#include <obc_start.h>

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

int obc_start(void)
{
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

	return 0;
}
