
### 0.**为什么读取整个 1 MiB？**
因为我们给 B 区设备树预留了 **1 MiB 的存储空间**，但文件并没有这么大：
```
eMMC 的 B 区设备树槽位：1 MiB
┌──────────────────────────────┐
│ 自定义包头：512 字节           │
├──────────────────────────────┤
│ DTB 正文：45946 字节           │
├──────────────────────────────┤
│ 剩余空间：不属于本次设备树包    │
└──────────────────────────────┘
```
当前代码为了简单，**一次读完整个槽位到临时内存，然后只对包的实际长度进行校验。**
```
实际读取：1048576 字节
实际校验的包：46458 字节
最后复制到 0x85000000：45946 字节 DTB 正文
```

### 1.**输入 `obc_load_fdt b`，具体执行了什么**
```
输入 obc_load_fdt b
    ↓
U-Boot 命令系统找到 U_BOOT_CMD 注册的命令
    ↓
do_obc_load_fdt()
    检查参数，取出 "b"
    ↓
obc_load_fdt("b")
    选择 fdt1
    ↓
obc_get_fdt_region("fdt1", &region)
    查询 B 区偏移：0x2a00000
    ↓
初始化 MMC、选择用户区、检查读取范围
    ↓
blk_dread()
    从 B 区读取 1 MiB 到临时内存
    ↓
obc_fdt_package_verify()
    校验包头、正文和 DTB 头部
    ↓
恢复原来的 MMC 硬件访问区域
    ↓
memcpy()
    将 45946 字节 DTB 正文复制到 0x85000000
    ↓
free()
    释放临时缓冲区
    ↓
返回 U-Boot 命令行
```
这个命令不会写入 eMMC，也不会直接启动 Linux。**它负责把启动所需的设备树准备好。






两个设备树
```
U-Boot 自己的设备树
    保存 fdt0、fdt1 的存储位置
    obc_start() 通过 gd->fdt_blob 读取
              ↓
eMMC 中的 fdt0、fdt1
    保存两份供 Linux 使用的设备树包
```

```
fdt：整棵设备树的地址
    ↓ fdt_path_offset()
node：obc_mmc_part 节点
    ↓ fdt_subnode_offset()
parts：partitions 节点
    ↓ fdt_for_each_subnode()
child：某个 partition@... 节点
    ↓ fdt_getprop()
reg：这个节点中 reg 属性的数据
```

**设备树统一定义 FDT A/B 位置，`update` 按定义升级带 512 字节头的 DTB，`obc_start()` 加载并校验，最后替换旧的 `load_dtb`**

| 步骤  | 做什么                           | 完成标志                               |
| --- | ----------------------------- | ---------------------------------- |
| 1   | 在 U-Boot 控制设备树里定义 `fdt0/fdt1` | 编译后的 DTB 中能找到正确偏移                  |
| 2   | 将布局解析做成公共函数                   | `obc_start()` 打印设备、硬件区域、两份 FDT 的位置 |
| 3   | 实现 512 字节包头及 Ubuntu 打包工具      | 生成包，验证头部和正文 SHA-256                |
| 4   | 修改 `update` 的 FDT 分支          | 查询同一份布局，验证包、写入、读回校验                |
| 5   | 实现 FDT 加载函数                   | 从 eMMC 读头和正文，校验后把纯 DTB 放到 DDR      |
| 6   | 在 `obc_start()` 中接入，并提供手动加载命令 | 启动时能加载，命令行切换槽位后也能重新加载              |
| 7   | 先验证 B，再迁移 A                   | 两槽都能启动，损坏的包会被拒绝                    |
| 8   | 修改启动脚本，删除旧加载变量                | 不依赖 `load_dtb/load_b_dtb`，断电后启动正常  |
## **第一步：修改布局配置。现在只改源码和检查编译结果，还不写 eMMC。**

1.在 **Ubuntu** 执行：
```
cd ~/imx6ull/imx6ull/uboot-imx

nano arch/arm/dts/imx6ull-14x14-evk-emmc-u-boot.dtsi
```

```
/ {
	obc_mmc_part {
		obcpart = "obc-mmc";

		/* eMMC：设备 1，用户区 0 */
		mmc-dev = <1>;
		mmc-hwpart = <0>;

		partitions {
			compatible = "fixed-partitions";
			#address-cells = <1>;
			#size-cells = <1>;

			/* A：偏移 1 MiB，容量 1 MiB */
			partition@100000 {
				label = "fdt0";
				reg = <0x00100000 0x00100000>;
			};

			/* B：偏移 42 MiB，容量 1 MiB */
			partition@2a00000 {
				label = "fdt1";
				reg = <0x02a00000 0x00100000>;
			};
		};
	};
};
```

|名称|槽位|字节偏移|对应扇区|容量|
|---|---|--:|--:|--:|
|`fdt0`|A|`0x00100000`|`0x800`|1 MiB|
|`fdt1`|B|`0x02a00000`|`0x15000`|1 MiB|
2.保存后编译：
```
cd ~/imx6ull/builduboot
make uboot
```
编译成功后，把生成的控制 DTB 转回文字检查：
1. `dtc`：设备树编译工具，uboot 内核源码里自带这个工具
2. `-I dtb`：Input 输入文件格式是 `dtb`（二进制设备树 blob，板子上真正加载运行的文件）
3. `-O dts`：Output 输出格式是 `dts`（文本格式，人能看懂的设备树源码）
4. `-o xxx.dts`：输出文件路径，反编译后的文本保存到 `uboot-tree-check.dts`
5. 最后一个参数：输入二进制文件 `dt.dtb`
```
~/imx6ull/build-uboot-emmc-test/scripts/dtc/dtc \
  -I dtb -O dts \
  -o ~/imx6ull/builduboot/output/uboot-tree-check.dts \
  ~/imx6ull/build-uboot-emmc-test/dts/dt.dtb
```
（
```
$(obj)/dt.dtb: $(DTB) ...
```
它表示：**`dts/dt.dtb` 依赖选中的板级 DTB，按照下面的命令生成。** 具体可能涉及复制或条件处理；你这次的日志明确显示的是复制：
```
DTC     arch/arm/dts/imx6ull-14x14-evk-emmc.dtb
COPY    dts/dt.dtb
```
也就是：
```
板级设备树源码
    ↓ DTC 编译
arch/arm/dts/imx6ull-14x14-evk-emmc.dtb
    ↓ 复制成统一名称
dts/dt.dtb
```
）
3.查找新增节点：
```shell
grep -n -A 26 'obc_mmc_part' \
  ~/imx6ull/builduboot/output/uboot-tree-check.dts
```
应能看到：
```
mmc-dev = <0x01>;
mmc-hwpart = <0x00>;
```

4.**把这段检查结果贴过来，同时提供当前的三份源码：**
需要它们是为了在你已经完成的 A/B 升级代码上接入公共布局和包头校验
```shell
cd ~/imx6ull/imx6ull/uboot-imx

cat common/obc_start.c
cat include/obc_start.h
cat cmd/update.c
```

## 下一步做：**让 eMMC 的 FDT 升级位置从设备树读取**
**1．修改 `include/obc_start.h`**
在 Ubuntu 打开：
```
nano ~/imx6ull/imx6ull/uboot-imx/include/obc_start.h
```
替换为：
`region` 用来一次返回四项信息：
设备编号、硬件区域、字节偏移、区域容量
```
/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __OBC_START_H
#define __OBC_START_H

struct obc_fdt_region {
	int dev;
	int hwpart;
	unsigned long offset;
	unsigned long capacity;
};

int obc_start(void);

int obc_get_fdt_region(const char *label,
		      struct obc_fdt_region *region);

#endif
```
1.**`struct obc_fdt_region`：保存一个 FDT 区域的信息**
2.**`int obc_start(void);`：声明启动时执行的函数**
3.**`obc_get_fdt_region()`：按名称查询区域信息**
你告诉我想找哪个区域，我从设备树里查出来，把结果填进你提供的信息表

|参数|作用|
|---|---|
|`label`|输入：要查询的名称，例如 `"fdt0"` 或 `"fdt1"`|
|`region`|输出位置：指向调用者提供的结构体变量，函数把查询结果写进去|

2.**在 `common/obc_start.c` 添加公共查询函数**
保留已有代码。把下面函数放在 `obc_get_string()` 后面、`obc_start()` 前面：

`struct obc_fdt_region`的目的是为了**它负责“查询信息，填到结构体里，交给 `update` 使用”。**

```shell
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
```

3.**让 `cmd/update.c` 使用这个函数**
打开：
```
nano ~/imx6ull/imx6ull/uboot-imx/cmd/update.c
```
在顶部增加：
```shell
#include <obc_start.h>
```
在 `do_update()` 的变量声明区域增加：
```shell
struct obc_fdt_region fdt_region;
const char *fdt_label;
```
找到
```
hwpart = 0;
limit = image->limit;
```
在它后面加入：
```shell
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

	printf("FDT layout source: control device tree, region=%s\n",
	       fdt_label);
}
```

4.**编译**
```shell
cd ~/imx6ull/builduboot
make uboot
```
检查最终镜像中是否包含新增提示：
strings: 从二进制文件（u-boot.imx 是 U-Boot 的镜像二进制）里，提取出里面**可打印的 ASCII 字符串**
```shell
strings ~/imx6ull/builduboot/output/u-boot.imx |
grep -F 'FDT layout source'
```
预期：FDT layout source: control device tree, region=%s

5.**更新 U-Boot 后，用 `check` 验证配置读取**
1.先在 Ubuntu 放入新镜像：
```
sudo cp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx
```

确认内容一致：
```
sha256sum \
  ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx
```
2.在已经联网板子的**U-Boot `=>`** 下：
它会：
```
Ubuntu 的 /srv/tftp/u-boot.imx
        ↓ TFTP 下载
开发板 DDR
        ↓ 写入并读回校验
eMMC boot0
```

```
update uboot emmc write
```

**重新编译的u-boot.imx**
```
Ubuntu：修改 U-Boot 的设备树补充文件
imx6ull-14x14-evk-emmc-u-boot.dtsi
里面写：
    fdt0：偏移 1 MiB，容量 1 MiB
    fdt1：偏移 42 MiB，容量 1 MiB
                    │
                    ▼
                make uboot
                    │
                    ▼
生成新的 u-boot.imx
包含：
    U-Boot 程序（update、obc_start 等）
    U-Boot 自己的设备树（包含位置配置）
                    │
                    ▼
复制到 Ubuntu 的 /srv/tftp/u-boot.imx
                    │
                    ▼
开发板旧 U-Boot 执行：
update uboot emmc write
                    │
          TFTP 下载 → 写入并校验
                    ▼
              eMMC boot0
                    │
          重启，选择 eMMC 启动
                    ▼
运行新版 U-Boot，里面已经带着新的位置配置
```
**新版 U-Boot 根据配置更新 Linux 设备树**
```
新版 update
                     │
           根据参数 b，选择 fdt1
                     │
                     ▼
     obc_get_fdt_region("fdt1", ...)
                     │
          读取 U-Boot 自己的设备树
                     │
                     ▼
得到：MMC 1、用户区 0
      偏移 42 MiB、容量 1 MiB
                     │
                     ▼
从 Ubuntu TFTP 下载 Linux 的设备树：
/srv/tftp/imx6ull-14x14-evk-emmc.dtb
                     │
                     ▼
检查文件 → 写入 eMMC 用户区的 fdt1 → 读回校验
```
**区别**
之前：
```
update fdt emmc b write
        ↓
update.c 选择代码中写死的 B 偏移
        ↓
下载 Linux DTB
        ↓
写入 eMMC 用户区 42 MiB 处
```
现在：
```
update fdt emmc b write
        ↓
obc_get_fdt_region("fdt1", &region)
        ↓
从 U-Boot 控制设备树读取：
设备、硬件区域、偏移、容量
        ↓
下载 Linux DTB
        ↓
按查询到的位置写入、读回校验
```

6.日志里没有我们新增的这行：
```
FDT layout source: control device tree, region=fdt0
```
B 区应对应：
```
FDT layout source: control device tree, region=fdt1
```

1.**Ubuntu：检查最终镜像和 TFTP 文件**
```
strings ~/imx6ull/builduboot/output/u-boot.imx |
grep -F 'FDT layout source'

strings /srv/tftp/u-boot.imx |
grep -F 'FDT layout source'
```
在strings /srv/tftp/u-boot.imx |
grep -F 'FDT layout source'没有找到
以上 cp完检验哈系数

**已经验证：`update` 能从 U-Boot 控制设备树查询 eMMC 的 FDT A/B 升级位置。**
**但本次没有读取并验证 eMMC 中原有的 DTB，也没有写入。** `check` 检查的是刚通过 TFTP 下载的文件，以及准备写入的目标区域。

## 下一步先制作 Ubuntu 端的 DTB 打包工具，生成“512 字节头 + 原始 DTB”
现在先保留现有启动脚本，不需要再次烧写原始 DTB

1.**先固定包的格式**
沿用之前的设计：
```
生成的 .dtb.pkg 文件
┌─────────────────────────┐
│ 512 字节自定义信息头     │
├─────────────────────────┤
│ 原始 DTB，内容保持不变   │
└─────────────────────────┘
```

|偏移|字节数|内容|
|---|--:|---|
|`0x00`|8|魔数 `OBCFDT01`|
|`0x08`|4|头格式版本：1|
|`0x0C`|4|头大小：512|
|`0x10`|4|镜像类型：1，表示 DTB|
|`0x14`|4|DTB 实际字节数|
|`0x18`|4|镜像版本|
|`0x1C`|4|标志，当前为 0|
|`0x20`|32|板型字符串|
|`0x40`|32|DTB 的 SHA-256|
|`0x60`|32|包头的 SHA-256|
|`0x80`|384|保留，填零|
2.**创建打包脚本**
以下在 **Ubuntu** 执行：
```
sudo apt install build-essential libssl-dev

mkdir -p ~/imx6ull/builduboot/tools
nano ~/imx6ull/builduboot/tools/pack_fdt.c
```
填入下面完整代码
本版镜像版本先固定为 `1`，以后再扩展命令行参数。
```shell
/* SPDX-License-Identifier: GPL-2.0+ */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <openssl/evp.h>

#define HEADER_SIZE 512U
#define SLOT_SIZE   (1024U * 1024U)
#define IMAGE_VERSION 1U

/*
 * Header layout:
 * 0x00: magic[8]
 * 0x08: header format version, little-endian u32
 * 0x0c: header size
 * 0x10: image type (1 = DTB)
 * 0x14: payload size
 * 0x18: image version
 * 0x1c: flags (0)
 * 0x20: board ID[32]
 * 0x40: payload SHA-256[32]
 * 0x60: header SHA-256[32]
 * 0x80: reserved[384]
 */

static void put_le32(unsigned char *p, uint32_t value)
{
	p[0] = (unsigned char)value;
	p[1] = (unsigned char)(value >> 8);
	p[2] = (unsigned char)(value >> 16);
	p[3] = (unsigned char)(value >> 24);
}

static uint32_t get_be32(const unsigned char *p)
{
	return ((uint32_t)p[0] << 24) |
	       ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) |
	       (uint32_t)p[3];
}

static int sha256_data(const void *data, size_t size,
		       unsigned char digest[32])
{
	unsigned int length = 0;

	if (EVP_Digest(data, size, digest, &length,
		       EVP_sha256(), NULL) != 1)
		return -1;

	return length == 32 ? 0 : -1;
}

int main(int argc, char **argv)
{
	static const char board[] = "imx6ull-14x14-evk-emmc";
	unsigned char header[HEADER_SIZE] = { 0 };
	unsigned char digest[32];
	unsigned char *payload = NULL;
	unsigned char *readback = NULL;
	FILE *input = NULL;
	FILE *output = NULL;
	long input_length;
	size_t size, package_size, blocks;
	int result = EXIT_FAILURE;

	if (argc != 3) {
		fprintf(stderr, "Usage: %s input.dtb output.dtb.pkg\n",
			argv[0]);
		return EXIT_FAILURE;
	}

	input = fopen(argv[1], "rb");
	if (!input) {
		perror("Open input");
		goto out;
	}

	if (fseek(input, 0, SEEK_END) != 0) {
		perror("Seek input");
		goto out;
	}

	input_length = ftell(input);
	if (input_length < 40 ||
	    input_length > (long)(SLOT_SIZE - HEADER_SIZE)) {
		fprintf(stderr, "Invalid DTB size or slot capacity exceeded\n");
		goto out;
	}

	size = (size_t)input_length;

	if (fseek(input, 0, SEEK_SET) != 0) {
		perror("Rewind input");
		goto out;
	}

	payload = malloc(size);
	if (!payload) {
		fprintf(stderr, "Cannot allocate payload buffer\n");
		goto out;
	}

	if (fread(payload, 1, size, input) != size) {
		fprintf(stderr, "Cannot read complete input\n");
		goto out;
	}

	if (get_be32(payload) != 0xd00dfeedU ||
	    get_be32(payload + 4) != size) {
		fprintf(stderr, "Invalid DTB magic or totalsize\n");
		goto out;
	}

	/* Fill the header using explicit byte offsets. */
	memcpy(header, "OBCFDT01", 8);
	put_le32(header + 0x08, 1);
	put_le32(header + 0x0c, HEADER_SIZE);
	put_le32(header + 0x10, 1);
	put_le32(header + 0x14, (uint32_t)size);
	put_le32(header + 0x18, IMAGE_VERSION);
	put_le32(header + 0x1c, 0);
	memcpy(header + 0x20, board, sizeof(board));

	/* Hash the original DTB. */
	if (sha256_data(payload, size, digest)) {
		fprintf(stderr, "Cannot calculate payload SHA-256\n");
		goto out;
	}
	memcpy(header + 0x40, digest, 32);

	/*
	 * The header-hash field is still zero here.
	 * Hash all 512 bytes, then store the resulting digest.
	 */
	if (sha256_data(header, sizeof(header), digest)) {
		fprintf(stderr, "Cannot calculate header SHA-256\n");
		goto out;
	}
	memcpy(header + 0x60, digest, 32);

	/*
	 * Exclusive creation: refuse to overwrite an existing file.
	 * This also protects the input file from accidental overwrite.
	 */
	output = fopen(argv[2], "wbx");
	if (!output) {
		perror("Create output (use a new output filename)");
		goto out;
	}

	if (fwrite(header, 1, sizeof(header), output) != sizeof(header) ||
	    fwrite(payload, 1, size, output) != size) {
		fprintf(stderr, "Output write failed; discard partial output\n");
		goto out;
	}

	if (fclose(output) != 0) {
		output = NULL;
		fprintf(stderr, "Output close failed; discard output\n");
		goto out;
	}
	output = NULL;

	/* Read back the generated file and compare it with our input. */
	package_size = HEADER_SIZE + size;
	readback = malloc(package_size);
	if (!readback) {
		fprintf(stderr, "Cannot allocate verification buffer\n");
		goto out;
	}

	output = fopen(argv[2], "rb");
	if (!output) {
		perror("Open output for verification");
		goto out;
	}

	if (fread(readback, 1, package_size, output) != package_size ||
	    fgetc(output) != EOF || ferror(output)) {
		fprintf(stderr, "Output readback failed\n");
		goto out;
	}

	if (memcmp(readback, header, HEADER_SIZE) ||
	    memcmp(readback + HEADER_SIZE, payload, size)) {
		fprintf(stderr, "Output readback mismatch\n");
		goto out;
	}

	/* Recompute the stored payload and header digests. */
	if (sha256_data(readback + HEADER_SIZE, size, digest) ||
	    memcmp(digest, readback + 0x40, 32)) {
		fprintf(stderr, "Payload hash verification failed\n");
		goto out;
	}

	memcpy(digest, readback + 0x60, 32);
	memset(readback + 0x60, 0, 32);

	{
		unsigned char actual[32];

		if (sha256_data(readback, HEADER_SIZE, actual) ||
		    memcmp(actual, digest, 32)) {
			fprintf(stderr, "Header hash verification failed\n");
			goto out;
		}
	}

	blocks = (package_size + 511U) / 512U;

	printf("Created: %s\n", argv[2]);
	printf("Board: %s\n", board);
	printf("Image version: %u\n", IMAGE_VERSION);
	printf("Header: %u bytes\n", HEADER_SIZE);
	printf("Payload: %zu bytes (0x%zx)\n", size, size);
	printf("Package: %zu bytes (0x%zx)\n",
	       package_size, package_size);
	printf("Storage blocks: %zu (0x%zx)\n", blocks, blocks);
	printf("PACK OK: file read-back and SHA-256 checks passed\n");

	result = EXIT_SUCCESS;

out:
	if (input)
		fclose(input);
	if (output)
		fclose(output);
	free(payload);
	free(readback);
	return result;
}
```
这个程序**不会覆盖已有输出文件**。如果指定的 `.pkg` 已存在，换一个输出名称即可。

3.**用 Ubuntu 的 GCC 编译**
- `pack_fdt.c`：源代码。
- `-o pack_fdt`：生成 Ubuntu 上运行的程序。
- `-lcrypto`：链接 OpenSSL 的摘要计算库。
- **不用 $CROSS_COMPILE**，因为这个程序不是在开发板上运行。
```
cd ~/imx6ull/builduboot/tools

/usr/bin/gcc -std=c11 -Wall -Wextra -O2 \
  pack_fdt.c -o pack_fdt -lcrypto
```

```
输入：原始 .dtb
        ↓ pack_fdt
读取 DTB 大小、计算 SHA-256
        ↓
把长度、校验值等填入 512 字节头
        ↓
输出：.dtb.pkg
      ├─ 512 字节信息头
      └─ 原始 DTB，内容不变
```

4.**打包原始 DTB**
用一个新文件名，避免与之前 Python 生成的文件混淆：
```
~/imx6ull/builduboot/tools/pack_fdt \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb \
  ~/imx6ull/builduboot/output/imx6ull-14x14-evk-emmc-v1.dtb.pkg
```

5.**看一下包头与正文的位置**
1.查看文件开头：
```shell
od -Ax -tx1 -N 32 \
  ~/imx6ull/builduboot/output/imx6ull-14x14-evk-emmc-v1.dtb.pkg
```
前八字节应为：
就是 `OBCFDT01`  我们人为设置为memcpy(header, "OBCFDT01", 8);
```
4f 42 43 46 44 54 30 31
```

2.查看偏移 512 字节的位置：
应看到：
000200 d0 0d fe ed ...
0x200：原始 DTB
```shell
od -Ax -tx1 -j 512 -N 16 \
  ~/imx6ull/builduboot/output/imx6ull-14x14-evk-emmc-v1.dtb.pkg
```

```
0x000：OBCFDT01       ← 识别我们的升级包
0x014：45946          ← 我们记录的 DTB 长度
       ……其他包头字段……
0x200：d0 0d fe ed    ← 原始 DTB 开始，识别 DTB 格式
0x204：45946          ← DTB 自带的总长度
       ……其余 DTB 内容……
```


## 接下来做 **U-Boot 端的包头定义与校验代码**。
先建立统一的头文件，并确认你这份 U-Boot 的 SHA-256 接口。

1.**创建 U-Boot 包格式头文件**
在 **Ubuntu** 执行：
```
nano ~/imx6ull/imx6ull/uboot-imx/include/obc_fdt_package.h
```
填入：
```shell
/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __OBC_FDT_PACKAGE_H
#define __OBC_FDT_PACKAGE_H

#include <linux/types.h>

#define OBC_FDT_MAGIC              "OBCFDT01"
#define OBC_FDT_MAGIC_SIZE         8U

#define OBC_FDT_HEADER_SIZE        512U
#define OBC_FDT_FORMAT_VERSION     1U
#define OBC_FDT_IMAGE_TYPE         1U

#define OBC_FDT_BOARD_ID           "imx6ull-14x14-evk-emmc"
#define OBC_FDT_BOARD_SIZE         32U

/* Offsets within the 512-byte package header. */
#define OBC_FDT_OFF_MAGIC          0x00U
#define OBC_FDT_OFF_FORMAT         0x08U
#define OBC_FDT_OFF_HEADER_SIZE    0x0cU
#define OBC_FDT_OFF_IMAGE_TYPE     0x10U
#define OBC_FDT_OFF_PAYLOAD_SIZE   0x14U
#define OBC_FDT_OFF_IMAGE_VERSION  0x18U
#define OBC_FDT_OFF_FLAGS          0x1cU
#define OBC_FDT_OFF_BOARD          0x20U
#define OBC_FDT_OFF_PAYLOAD_HASH   0x40U
#define OBC_FDT_OFF_HEADER_HASH    0x60U
#define OBC_FDT_OFF_RESERVED       0x80U

#define OBC_FDT_HASH_SIZE          32U

/*
 * In-memory verification result.
 * This structure is NOT written directly into the package.
 */
struct obc_fdt_package_info {
	const void *payload;
	u32 payload_size;
	u32 image_version;
};

/*
 * Check a downloaded package.
 *
 * package_size: actual downloaded byte count
 * slot_capacity: available storage capacity, including the header
 *
 * Returns 0 on success, negative on failure.
 * info is valid only on success.
 */
int obc_fdt_package_verify(const void *package,
			  unsigned long package_size,
			  unsigned long slot_capacity,
			  struct obc_fdt_package_info *info);

#endif
```
这个头文件做两件事：
```
#define ...
    告诉解析程序：每个字段在包头的哪个位置

struct obc_fdt_package_info
    校验成功后，把正文地址、正文大小、版本交给调用者
```

2.**确认当前 U-Boot 的 SHA-256 接口**
1.执行：
```shell
cd ~/imx6ull/imx6ull/uboot-imx

grep -n -A 8 -B 5 \
  -E 'sha256_csum_wd|sha256_starts|sha256_update|sha256_finish' \
  include/u-boot/sha256.h
```
2.再检查配置和构建规则：
- 这个版本提供哪个函数、参数是什么。
- SHA-256 实现是否已经编进 U-Boot。
- 如果没有，需要开启哪个配置。
```shell
grep -n -E 'CONFIG_(SHA256|SHA256_ALGO|HASH|CMD_HASH)' \
  ~/imx6ull/build-uboot-emmc-test/.config

grep -n -E 'SHA256|sha256' lib/Makefile lib/Kconfig
```

3.**把包放进 TFTP 目录，保留原始 DTB**
```shell
sudo cp \
  ~/imx6ull/builduboot/output/imx6ull-14x14-evk-emmc-v1.dtb.pkg \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg
```
确认复制一致：
```shell
sha256sum \
  ~/imx6ull/builduboot/output/imx6ull-14x14-evk-emmc-v1.dtb.pkg \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg
```

4.**贴出的接口检查也有明确结果：SHA-256 函数接口存在，但功能尚未开启。**
 ~/imx6ull/build-uboot-emmc-test/.config里发现
```
# CONFIG_SHA256 is not set
```
因此下一步先开启它。因为 `make uboot` 会从保存的配置复制 `.config`，这次直接修改**保存版配置**，避免被覆盖。
1.在 **Ubuntu** 执行：
```shell
cd ~/imx6ull/imx6ull/uboot-imx

cp ~/imx6ull/builduboot/configs/uboot.config \
   ~/imx6ull/builduboot/configs/uboot.config.before-sha256

scripts/config \
  --file "$HOME/imx6ull/builduboot/configs/uboot.config" \
  --enable SHA256
```
2.然后通过管理工程编译：
```shell
cd ~/imx6ull/builduboot
make uboot
```
3.编译成功后检查：
```shell
grep -E '^CONFIG_SHA256[^=]*=' \
  ~/imx6ull/build-uboot-emmc-test/.config
```
应至少看到：
```
CONFIG_SHA256=y
```
4.再检查最终链接程序中是否包含我们准备调用的函数：
	1. 交叉工具链中的符号查看工具（用 `nm` 查看编译好的 U-Boot 中有哪些符号，再筛选出 SHA-256 相关函数名）
	2. "工具的路径" 要检查的文件 | grep -E '筛选条件'
```shell
"$HOME/toolchains/arm-gnu-toolchain-11.3.rel1-x86_64-arm-none-linux-gnueabihf/bin/arm-none-linux-gnueabihf-nm" \
  ~/imx6ull/build-uboot-emmc-test/u-boot |
grep -E 'sha256_csum_wd|sha256_starts|sha256_update|sha256_finish'
```
## **下一步实现包校验，并让 `update fdt emmc … check` 下载 `.dtb.pkg`、验证包头和正文。**
这一步先接通 `check`。**带头包的 `write` 暂时禁止**
1.**创建包校验程序**
此前创建的头文件：
```
include/obc_fdt_package.h
```
它应包含 `struct obc_fdt_package_info` 和 `obc_fdt_package_verify()` 声明。
打开新文件：
```
nano ~/imx6ull/imx6ull/uboot-imx/common/obc_fdt_package.c
```
写入：
```shell
#include <stdio.h>
#include <linux/string.h>
#include <linux/libfdt.h>
#include <u-boot/sha256.h>
#include <obc_fdt_package.h>

static u32 get_le32(const unsigned char *p)
{
	return (u32)p[0] |
	       ((u32)p[1] << 8) |
	       ((u32)p[2] << 16) |
	       ((u32)p[3] << 24);
}

static int package_error(const char *message)
{
	printf("[FDT package] ERROR: %s\n", message);
	return -1;
}

int obc_fdt_package_verify(const void *package,
			  unsigned long package_size,
			  unsigned long slot_capacity,
			  struct obc_fdt_package_info *info)
{
	const unsigned char *data = package;
	const unsigned char *payload;
	unsigned char header[OBC_FDT_HEADER_SIZE];
	unsigned char digest[OBC_FDT_HASH_SIZE];
	unsigned char board[OBC_FDT_BOARD_SIZE] = { 0 };
	u32 payload_size;
	u32 version;
	unsigned int i;
	int ret;

	if (!info)
		return package_error("Missing result buffer");

	/* Never leave stale verification results after failure. */
	memset(info, 0, sizeof(*info));

	if (!data || package_size < OBC_FDT_HEADER_SIZE ||
	    package_size > slot_capacity)
		return package_error("Invalid package size");

	if (memcmp(data, OBC_FDT_MAGIC, OBC_FDT_MAGIC_SIZE))
		return package_error("Wrong package magic");

	/*
	 * Check the fixed-size header before trusting its length fields.
	 * Its own hash field must be zero while calculating the hash.
	 */
	memcpy(header, data, sizeof(header));
	memset(header + OBC_FDT_OFF_HEADER_HASH, 0,
	       OBC_FDT_HASH_SIZE);

	sha256_csum_wd(header, sizeof(header), digest, 65536);

	if (memcmp(digest, data + OBC_FDT_OFF_HEADER_HASH,
		   OBC_FDT_HASH_SIZE))
		return package_error("Header SHA-256 mismatch");

	if (get_le32(data + OBC_FDT_OFF_FORMAT) !=
	    OBC_FDT_FORMAT_VERSION)
		return package_error("Unsupported header version");

	if (get_le32(data + OBC_FDT_OFF_HEADER_SIZE) !=
	    OBC_FDT_HEADER_SIZE)
		return package_error("Wrong header size");

	if (get_le32(data + OBC_FDT_OFF_IMAGE_TYPE) !=
	    OBC_FDT_IMAGE_TYPE)
		return package_error("Wrong image type");

	if (get_le32(data + OBC_FDT_OFF_FLAGS) != 0)
		return package_error("Unsupported flags");

	memcpy(board, OBC_FDT_BOARD_ID, sizeof(OBC_FDT_BOARD_ID));

	if (memcmp(data + OBC_FDT_OFF_BOARD, board, sizeof(board)))
		return package_error("Board ID mismatch");

	for (i = OBC_FDT_OFF_RESERVED; i < OBC_FDT_HEADER_SIZE; i++) {
		if (data[i] != 0)
			return package_error("Reserved fields are not zero");
	}

	payload_size = get_le32(data + OBC_FDT_OFF_PAYLOAD_SIZE);
	version = get_le32(data + OBC_FDT_OFF_IMAGE_VERSION);

	if (payload_size < sizeof(struct fdt_header) ||
	    payload_size != package_size - OBC_FDT_HEADER_SIZE)
		return package_error("Payload length mismatch");

	payload = data + OBC_FDT_HEADER_SIZE;

	sha256_csum_wd(payload, payload_size, digest, 65536);

	if (memcmp(digest, data + OBC_FDT_OFF_PAYLOAD_HASH,
		   OBC_FDT_HASH_SIZE))
		return package_error("Payload SHA-256 mismatch");

	/* Basic validation of the original DTB inside the package. */
	ret = fdt_check_header(payload);
	if (ret) {
		printf("[FDT package] Invalid DTB: %s\n",
		       fdt_strerror(ret));
		return -1;
	}

	if (fdt_totalsize(payload) != payload_size)
		return package_error("DTB totalsize mismatch");

	info->payload = payload;
	info->payload_size = payload_size;
	info->image_version = version;

	printf("[FDT package] Header SHA-256 OK\n");
	printf("[FDT package] Payload SHA-256 OK\n");
	printf("[FDT package] Version: %u, DTB size: %u bytes\n",
	       version, payload_size);

	return 0;
}
```

```
检查包的实际长度
    ↓
校验固定 512 字节头
    ↓
检查板型、类型、正文长度
    ↓
校验 DTB 正文 SHA-256
    ↓
检查 DTB 自带头部及 totalsize
    ↓
返回正文地址、大小、版本
```

2.**加入编译**
打开：
```
nano ~/imx6ull/imx6ull/uboot-imx/common/Makefile
```
下面增加：
```
obj-y += obc_fdt_package.o
```

```
common/obc_fdt_package.c
    实现 obc_fdt_package_verify()
    意思：准备好一个“检查包”的工具
                 ↓
cmd/update.c
    下载 .dtb.pkg 后调用这个函数
    意思：让 update 真正使用这个工具
                 ↓
板子执行 update fdt emmc b check
    意思：验证下载和校验这条流程实际能跑通
```

3.**增加头文件**（接 **`cmd/update.c`**）
在文件开头的其他 `#include` 附近加入：
```
#include <obc_fdt_package.h>
```

4.**增加接收校验结果的变量**
在 `do_update()` 函数开头、其他局部变量旁加入：
**它用于接收校验成功后的正文地址、大小和版本**
```
struct obc_fdt_package_info package_info;
```

5.**让 eMMC 的设备树升级下载 `.dtb.pkg`** （update.c）
找到之前查询设备树布局的分支：
```
if (image->kind == IMAGE_FDT && dev == 1) {
```
在这个分支里面、查询布局成功后，加入：
（其中暂时限制写入的原因是：**现在的启动命令还把区域开头当成原始 DTB，尚不能处理新增的 512 字节头。**）
```
selected.filename = "imx6ull-14x14-evk-emmc.dtb.pkg";

/* 先接通包校验；启动加载支持包格式之后，再开放写入。 */
if (write_image) {
	printf("FDT package write is not enabled yet; use check\n");
	return CMD_RET_FAILURE;
}
```

```
U-Boot 自己的设备树
    └─ 提供 fdt0/fdt1 在 eMMC 中的位置和容量

下载的 .dtb.pkg
    └─ 包含将来交给 Linux 的设备树正文
```

![[a46863c4ee72f1ecc2d7313ad88787cb.png]]


6.**替换原来的镜像头检查调用**
找到：
```
ret = check_image_header(image, data, size);
```
仅将这一行替换为：
```
if (image->kind == IMAGE_FDT && dev == 1)
	ret = obc_fdt_package_verify(data, size, limit,
				     &package_info);
else
	ret = check_image_header(image, data, size);
```
原有的失败处理、内存解除映射等代码保持原样。这意味着：
```
eMMC 设备树包 → 新的包校验函数
其他镜像     → 原来的镜像检查函数
```

7.**编译**
```shell
cd ~/imx6ull/builduboot
make uboot
```
编译成功后检查：
```shell
strings ~/imx6ull/builduboot/output/u-boot.imx |
grep -F '[FDT package] Header SHA-256 OK'
```
这条只能确认新镜像包含对应打印字符串；真正的运行验证还需要更新板上的 U-Boot、重启，再执行：
```
update fdt emmc a check
update fdt emmc b check
```

## 下一步是更新板上的 U-Boot
1.**Ubuntu：把新版 U-Boot 放入 TFTP 目录**
```shell
sudo cp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx

cmp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx && echo "U-Boot 镜像一致"
```
确认设备树包也在：
```shell
ls -lh /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg
```

2.**开发板 U-Boot `=>`：更新 U-Boot**
0.接网
1.网络通了再执行：
```
update uboot emmc write
```
看到：
```
UPDATE SUCCESS: written and read-back verified.
```
之后再执行：
```
reset
```

2.**新版 U-Boot：检查 A/B 的设备树包**
如果重启后网络参数没有保留，重新执行上面的网络设置，然后：
```
update fdt emmc a check
update fdt emmc b check
```
重点看以下内容：
```
Filename 'imx6ull-14x14-evk-emmc.dtb.pkg'.
```

## **包的存储加载功能**：
1. 把包加载功能编进 U-Boot，并接入启动流程。
2. 开放设备树包写入，先更新 **B 区**，保留 A 区现有启动方式。
3. 验证 B 区能够读取包、校验并启动 Linux。
4. 再迁移 A 区，替换旧的 `load_dtb` 命令。
```
根据选定的 A/B 槽位查询存储位置
                  ↓
从 eMMC 读取 512 字节包头
                  ↓
检查包头和长度是否在区域容量范围内
                  ↓
读取完整包到 DDR 临时缓冲区
                  ↓
复用 obc_fdt_package_verify() 校验完整包
                  ↓
把 DTB 正文复制到 0x85000000
                  ↓
供 bootz 启动 Linux 使用
```

```
开发板上电，运行 U-Boot
                ↓
common/board_r.c 中的初始化流程
                ↓
调用我们之前加入的 obc_start()
                ↓
调用新增的包加载函数
                ↓
从 eMMC 选定槽位读取包到 DDR
                ↓
调用同一个 obc_fdt_package_verify()
                ↓
把校验通过的 DTB 正文放到 0x85000000
                ↓
进入 main_loop()
                ↓
启动命令加载内核和 initramfs
                ↓
bootz 使用准备好的 DTB，启动 Linux
```
接入启动流程”主要不是修改 `cmd/update.c`。**各处修改的目的不同：

|修改位置|要做什么|
|---|---|
|`common/` 中的加载代码|实现“从 eMMC 读包、校验、取正文”|
|`common/obc_start.c`|启动时调用加载功能|
|`common/board_r.c`|之前已接入 `obc_start()`，不必重复添加|
|`cmd/update.c`|后续开放 `.dtb.pkg` 写入功能|
|U-Boot 启动环境变量|避免旧 `load_dtb` 覆盖已经准备好的 DTB|
启动选择 B 槽时，加载的是 B 的设备树、内核和根文件系统；不能只把设备树切到 B，其他仍然读 A。

1.增加 **“从 eMMC 读设备树包 → 校验 → 把正文放到 `0x85000000`”** 的函数，再让 `obc_start()` 调用它
	先看这几个文件，尤其是 **A/B 槽位现在由哪个变量决定**，
	否则可能出现设备树读 B、内核却读 A 的情况
1.**Ubuntu：把当前代码汇总到一个文本文件**
复制执行：
```shell
cd ~/imx6ull/imx6ull/uboot-imx

{
    printf '\n===== include/obc_fdt_package.h =====\n'
    cat include/obc_fdt_package.h

    printf '\n===== common/obc_fdt_package.c =====\n'
    cat common/obc_fdt_package.c

    printf '\n===== include/obc_start.h =====\n'
    cat include/obc_start.h

    printf '\n===== common/obc_start.c =====\n'
    cat common/obc_start.c
} > ~/imx6ull/builduboot/output/obc-current-code.txt
```

 2.**开发板 U-Boot `=>`：查看现有启动命令**
```
printenv
```

3.我们现在增加一个明确的命令：
```
obc_load_fdt b
```
它负责从 eMMC 的 B 区读取包、校验，并把 DTB 正文放到 `0x85000000`。`obc_start()` 也调用同一个加载函数。以下完整代码：

3.1**先完成代码和编译，不改 eMMC 中的设备树**
在 Ubuntu 执行：
```
cd ~/imx6ull/imx6ull/uboot-imx
nano common/obc_fdt_load.c
```
放入以下完整代码：
```shell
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
```
这里做了一个简化：**每次读取整个 1 MiB 的设备树槽位到临时缓冲区，然后只校验其中实际的包。**
```
读取固定 1 MiB 槽位到临时内存
              ↓
检查包长没有超出 1 MiB
              ↓
调用已有包校验函数
              ↓
恢复原来的 MMC 硬件区域
              ↓
仅把有效 DTB 正文复制到 0x85000000
```

3.2 声明加载函数
编辑：
```
nano include/obc_start.h
```
在最后的 `#endif` **前面**加入：
（这样 `obc_start.c` 就能调用它）
```
int obc_load_fdt(const char *slot);
```

3.3 加入编译
编辑：
```
nano common/Makefile
```
在之前的位置追加一行：
```
obj-y += obc_start.o
obj-y += obc_fdt_package.o
obj-y += obc_fdt_load.o
```

3.4 接入 `obc_start()`
编辑：
```shell
nano common/obc_start.c
```
文件开头增加：
```
#include <env.h>
```
在 `obc_start()` 的局部变量声明中增加：
```
const char *slot;
```
找到函数末尾：
```
printf("[OBC] Parsed %u partition(s); continuing boot\n", count);

return 0;
```
改成：
```shell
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
```
这里新增的 `obc_fdt_slot` 是**启动预加载的选择变量**，不会自动修改你的 `bootcmd`。

现在不设置它，原来的 A 启动方式继续工作。后面迁移 B 时，再让预加载选择与启动脚本保持一致。启动脚本也会检查加载命令的返回值，加载失败就不执行 `bootz`

3.5 编译并检查
Ubuntu 执行：
```shell
cd ~/imx6ull/builduboot
make uboot
```
编译成功后：
```shell
strings ~/imx6ull/builduboot/output/u-boot.imx |
grep -F 'load and verify an eMMC FDT package'
```
预期出现：
```
load and verify an eMMC FDT package
```
然后完成
```
更新板上的 U-Boot
        ↓
开放并执行 B 区设备树包写入
        ↓
obc_load_fdt b：从 eMMC 读回、校验、准备正文
        ↓
B 启动脚本改用新加载命令
        ↓
启动 Linux，验证成功后保存配置
```

4.**B 区包写入和启动验证**。
1.Ubuntu：开放 B 区包写入
编辑：
```shell
nano ~/imx6ull/imx6ull/uboot-imx/cmd/update.c
```
找到之前添加的限制：
```shell
if (write_image) {
	printf("FDT package write is not enabled yet; use check\n");
	return CMD_RET_FAILURE;
}
```
替换为：
```shell
/* During migration, permit packaged FDT writes to slot B only. */
if (write_image && strcmp(slot, "b")) {
	printf("FDT package write: only slot b is enabled during migration\n");
	return CMD_RET_FAILURE;
}
```
重新编译并复制到 TFTP：
```shell
cd ~/imx6ull/builduboot
make uboot
```
**编译成功后**执行：
```shell
sudo cp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx

cmp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx && echo "U-Boot 镜像一致"

ls -lh /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg
```

2.开发板 U-Boot：更新并重启
0.联网
1.uboot输入
（UPDATE SUCCESS: written and read-back verified.）
```
update uboot emmc write
```
再执行：
```
reset
```
确保从 **eMMC** 启动，中断倒计时，检查新命令：
（obc_load_fdt <a|b>）
```
help obc_load_fdt
```

2.把设备树包写入 B 区
重启 联网，然后：
```shell
update fdt emmc b write
```
这次会执行：
```
下载包 → 校验包 → 写入 B 区 → 读回比较
```
**看到 `UPDATE SUCCESS` 后，才继续：**
```shell
obc_load_fdt b
```
这次校验的数据就来自 **eMMC B 区**，不是 TFTP。
预期关键输出：
```
[FDT package] Header SHA-256 OK
[FDT package] Payload SHA-256 OK
[OBC] FDT slot b ready at 0x85000000, size 45946, version 1
```
还可以查看正文开头：
（d0 0d fe ed）
```
md.b 0x85000000 4
```
说明这个地址已经放好 **去掉自定义包头的 DTB 正文**

3.下一步只做一件事：用它启动 B 区 Linux
在板子的 **U-Boot `=>`** 设置：
```
run start_emmc_b
    ↓
mmc dev 1 0 成功？
&& obc_load_fdt b 校验成功？
&& load_b_kernel 成功？
&& load_b_rootfs 成功？
        ↓ 全部成功 → set bootargs → bootz 启动Linux
        ↓ 任意失败 → echo B image load failed
```

```
setenv start_emmc_b 'if mmc dev 1 0 && obc_load_fdt b && run load_b_kernel && run load_b_rootfs; then setenv bootargs console=ttymxc0,115200 earlycon=ec_imx6q,0x02020000 rdinit=/init firmware_slot=B; bootz 0x82000000 0x85100000:${emmc_b_rootfs_size} 0x85000000; else echo B image load failed; fi'
```

这里就是把旧的：
```shell
run load_b_dtb
```
换成：
```
obc_load_fdt b
```

然后执行：
```shell
run start_emmc_b
```
进入 Linux 后执行：
```shell
cat /proc/cmdline
```

4.**保存启动脚本，设置上电自动启动 B，并启用 `obc_start()` 的预加载**
重启板子，中断倒计时进入 **U-Boot `=>`**。由于上次的 `setenv` 可能没有保存，重新执行：
```shell
setenv start_emmc_b 'if mmc dev 1 0 && obc_load_fdt b && run load_b_kernel && run load_b_rootfs; then setenv bootargs console=ttymxc0,115200 earlycon=ec_imx6q,0x02020000 rdinit=/init firmware_slot=B; bootz 0x82000000 0x85100000:${emmc_b_rootfs_size} 0x85000000; else echo B image load failed; fi'
setenv obc_fdt_slot b
setenv bootcmd 'run start_emmc_b'
saveenv
```

看到保存成功后：
```
reset
```
这次观察两处：
1.**倒计时之前**，`obc_start()` 应打印 B 区包校验成功及：
在`common/obc_fdt_load.c`里`obc_load_fdt()`和`obc_fdt_package_verify()`
```
[OBC] FDT slot b ready at 0x85000000, size 45946, version 1
```
 2.不打断倒计时，进入 Linux 后执行：
（应仍包含 `firmware_slot=B`。）
```shell
cat /proc/cmdline
```

```
obc_load_fdt("b")
    ↓
从 eMMC 读取包
    ↓
obc_fdt_package_verify()
    打印包头、正文校验成功
    返回正文地址、大小和版本
    ↓
obc_load_fdt() 继续执行
    将正文复制到 0x85000000
    打印 FDT slot b ready
    ↓
后续启动脚本执行 bootz
    ↓
进入 Linux
```

## 迁移 A 区
1.**主要剩下 A 区迁移，以及最后的异常验证和启动脚本整理。**

|任务|当前进度|
|---|---|
|在 U-Boot 设备树中定义 `fdt0/fdt1` 偏移，由 `obc_start()` 获取并打印|已完成|
|`update` 使用设备树定义的位置进行设备树升级|已完成，A/B 查询已验证|
|给 Linux DTB 增加 512 字节包头|已完成|
|校验包头和正文 SHA-256|已完成|
|从 eMMC 读取 B 区包、取出正文并启动 Linux|**已完成**|
|在 `obc_start()` 中加载设备树包|已接入；倒计时前出现加载日志即可确认执行|
|A 区也改成带头包并验证启动|**尚未完成**|
|替换旧的设备树加载环境变量|B 脚本已替换；A 脚本还要改|
|损坏包被拒绝、加载失败不继续启动|代码已有处理，尚未实际验证|
1.**Ubuntu：开放 A 区包写入**
编辑：
```bash
nano ~/imx6ull/imx6ull/uboot-imx/cmd/update.c
```
删除之前用于迁移阶段的这段限制：(保留文件名选择、布局查询和包校验)
```
if (write_image && strcmp(slot, "b")) {
	printf("FDT package write: only slot b is enabled during migration\n");
	return CMD_RET_FAILURE;
}
```
编译：
```
cd ~/imx6ull/builduboot
make uboot
```
成功后复制：
```
sudo cp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx

cmp ~/imx6ull/builduboot/output/u-boot.imx \
  /srv/tftp/u-boot.imx && echo "U-Boot 镜像一致"
```

2.**开发板 U-Boot `=>`：更新 U-Boot**
联网后，执行：
```
update uboot emmc write
```
看到 `UPDATE SUCCESS` 后：
(从 eMMC 启动，中断倒计时，进入新版 U-Boot)
```
reset
```

3.**写入并加载 A 区设备树包**
```shell
update fdt emmc a write
```
看到写入、读回校验成功后在uboot写入：
```shell
obc_load_fdt a
```
预期出现：
```
[FDT package] Header SHA-256 OK
[FDT package] Payload SHA-256 OK
[OBC] FDT slot a ready at 0x85000000, size 45946, version 1
```

4.**修改 A 启动脚本**
因为 A 区现在也带包头，不能再用旧的 `run load_dtb` 直接加载。执行：
```shell
setenv start_emmc_a 'if mmc dev 1 0 && obc_load_fdt a && run load_kernel && run load_rootfs; then setenv bootargs console=ttymxc0,115200 earlycon=ec_imx6q,0x02020000 rdinit=/init firmware_slot=A; bootz 0x82000000 0x85100000:${emmc_rootfs_size} 0x85000000; else echo A image load failed; fi'
```
手动验证 A：
```shell
run start_emmc_a
```
进入 Linux 后：
（firmware_slot=A）
```
cat /proc/cmdline
```
然后重启输入刚刚的start_emmc_a
检查：
emmc_rootfs_size保存在obc_load_fdt a里面
```
printenv start_emmc_a emmc_rootfs_size
```
**保存新脚本，暂时保留现有默认启动选择**
```
saveenv
```


5.**重启板子，中断倒计时，进入 U-Boot `=>`**
1.先确认两套脚本：
（obc_load_fdt a 
   obc_load_fdt b）
```
printenv start_emmc_a start_emmc_b
```

2.**把默认启动统一设置为 A**
```
setenv obc_fdt_slot a
setenv bootcmd 'run start_emmc_a'
setenv start_emmc 'run start_emmc_a'
```

| 变量               | 作用                             |
| ---------------- | ------------------------------ |
| `obc_fdt_slot=a` | `obc_start()` 在倒计时前预加载 A 区设备树包 |
| `bootcmd`        | 倒计时结束后执行 A 启动脚本                |
| `start_emmc`     | 旧的启动入口也转到新的 A 启动脚本             |
3.**删除已经不再使用的原始 DTB 加载变量**
```
setenv load_dtb
setenv load_b_dtb
saveenv
```
删除的只是两条环境变量，**不会擦除 eMMC 中的设备树包**

4.**验证断电自动启动**
看到 `saveenv` 成功后，断电再上电，不打断倒计时。
观察倒计时之前是否出现：
```
[OBC] FDT slot a ready at 0x85000000, size 45946, version 1
```
进入 Linux 后：
（firmware_slot=A） 因为setenv obc_fdt_slot a
```
cat /proc/cmdline
```
完成后：
```
Ubuntu：给 DTB 添加 512 字节包头
    ↓
update：通过 TFTP 下载包
    ↓
校验包头和正文 SHA-256
    ↓
按 U-Boot 设备树定义的位置写入 eMMC A/B 区
    ↓
obc_load_fdt：从指定区域读取包并重新校验
    ↓
把 DTB 正文放到 0x85000000
    ↓
bootz 启动对应槽位的 Linux
```

## 测试两种情况：**包头损坏、DTB 正文损坏**，最后恢复正常包
`check`，不写 eMMC，现有 A/B 固件不会改变。
1.**Ubuntu：备份正常包，生成两个测试包**
复制执行：
`-i`：**交互式**，如果目标文件 `fdt-good.pkg` 已经存在，会先询问 `y/n`，防止直接覆盖
```shell
cd ~/imx6ull/builduboot/output

cp -i /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg fdt-good.pkg
```
如果提示覆盖已有备份，先选 `n`，避免覆盖之前的正常备份。
2.生成测试包：
```shell
cp fdt-good.pkg fdt-bad-header.pkg
cp fdt-good.pkg fdt-bad-payload.pkg

printf '\001' | dd of=fdt-bad-header.pkg bs=1 seek=128 count=1 conv=notrunc status=none

printf '\000' | dd of=fdt-bad-payload.pkg bs=1 seek=512 count=1 conv=notrunc status=none
```

| 写法              | 输出内容                     | 十六进制值              | 说明                            |
| --------------- | ------------------------ | ------------------ | ----------------------------- |
| `printf '1'`    | 字符 `'1'`（看得见的数字 1）       | `0x31`             | 普通 ASCII 字符，文本里的数字            |
| `printf '\001'` | 控制字符 SOH                 | `0x01`             | `\0` 开头 = **八进制转义**，001 是八进制数 |
| `printf '001'`  | 连续三个字符：`'0'`、`'0'`、`'1'` | `0x30, 0x30, 0x31` | 就是三个普通文本字符                    |

| 参数                      | 意思                             |
| ----------------------- | ------------------------------ |
| `of=fdt-bad-header.pkg` | 输出到当前目录下这个文件                   |
| `bs=1`                  | 每块大小为 1 字节                     |
| `seek=128`              | 输出文件从偏移 `128 × 1 = 128` 字节处开始写 |
| `count=1`               | 只复制 1 块，即 1 字节                 |
| `conv=notrunc`          | 不截断原文件，保留其他内容                  |
| `status=none`           | 不显示正常的复制统计信息                   |
1.为什么要改128 （改其他的也可以）

|字节偏移|内容|
|---|---|
|`0～7`|魔数 `OBCFDT01`|
|`8～31`|格式版本、头大小、类型、正文长度等|
|`32～63`|板型名称|
|`64～95`|正文 SHA-256|
|`96～127`|包头 SHA-256|
|**`128～511`**|**保留区域，正常全部为零**|
2.两个包分别改了 包头和 内容

|测试包|修改位置|预期结果|
|---|---|---|
|`fdt-bad-header.pkg`|包头保留字段第 128 字节，原本为零|包头 SHA-256 不匹配|
|`fdt-bad-payload.pkg`|正文首字节，原本为 `d0`|正文 SHA-256 不匹配|

3.**测试包头损坏**
Ubuntu：
```shell
sudo cp ~/imx6ull/builduboot/output/fdt-bad-header.pkg \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg
```
开发板 **U-Boot `=>`**，联网后执行：
（[FDT package] ERROR: Header SHA-256 mismatch）
（`echo $?` 应显示非零。**这是测试通过：程序正确拒绝了损坏包**）
```
update fdt emmc b check
echo $?
```

4.**Ubuntu：立即恢复正常包**
无论前面结果是否符合预期，都执行恢复：
```shell
sudo cp ~/imx6ull/builduboot/output/fdt-good.pkg \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg

cmp ~/imx6ull/builduboot/output/fdt-good.pkg \
  /srv/tftp/imx6ull-14x14-evk-emmc.dtb.pkg \
  && echo "正常包已恢复"
```
开发板再执行：
（[FDT package] Header SHA-256 OK
[FDT package] Payload SHA-256 OK
...
CHECK passed; no storage write.）
```
update fdt emmc b check
echo $?
```








```
入口：调用 obc_load_fdt(slot)
    │
    ├─ 上电自动调用：
    │    obc_start()
    │      └─ env_get("obc_fdt_slot")
    │         读取我们设置的预加载槽位
    │
    └─ 命令行调用：
         obc_load_fdt b
           └─ do_obc_load_fdt()
              解析命令参数，把 "b" 传给加载函数
    ↓
清除启动地址处旧 DTB 的魔数
    map_sysmem(0x85000000, sizeof(unsigned int))
        取得目标内存的可访问指针
    memset(..., 0, sizeof(unsigned int))
        清零前 4 字节，避免加载失败后误用旧 DTB
    unmap_sysmem(...)
        结束这次内存映射
    ↓
确定 A/B 槽位
    strcmp(slot, "a") / strcmp(slot, "b")
        检查参数是否合法
        A → "fdt0"
        B → "fdt1"
    ↓
查询配置中的偏移和容量
    obc_get_fdt_region(label, &region)
        从 U-Boot 自己的设备树读取：
        · MMC 设备号
        · 硬件区域号
        · 字节偏移
        · 区域容量
    ↓
分配 DDR 临时缓冲区
    memalign(ARCH_DMA_MINALIGN, region.capacity)
        分配满足 DMA 对齐要求的 1 MiB 内存
        用于暂存从 eMMC 读出的数据
    ↓
找到并初始化 eMMC
    find_mmc_device(region.dev)
        找到对应的 MMC 设备对象
    mmc_init(mmc)
        初始化设备，使其能够正常读写
    ↓
取得块设备信息，记住当前硬件区域
    mmc_get_blk_desc(mmc)
        取得块设备描述信息 desc

    old_hwpart = desc->hwpart
        保存原来访问的硬件区域编号
    ↓
切换到配置指定的硬件区域
    blk_select_hwpart_devnum(UCLASS_MMC,
                            region.dev,
                            region.hwpart)
        本次切到 eMMC 用户区，即硬件区域 0
    ↓
检查 eMMC 读取范围
    start  = region.offset / 512
        字节偏移转换为起始扇区号
    blocks = region.capacity / 512
        区域容量转换为读取扇区数

    检查 desc->blksz 和 desc->lba
        确认每扇区为 512 字节
        确认读取范围不超出当前硬件区域
    ↓
读取整个 1 MiB 槽位到 DDR 临时缓冲区
    blk_dread(desc, start, blocks, buffer)
        从 eMMC 读出指定扇区
        返回实际读取的扇区数
        返回值必须等于 blocks，才算读取完整
    ↓
检查包长是否在槽位容量范围内
    obc_read_le32(buffer + OBC_FDT_OFF_PAYLOAD_SIZE)
        按小端格式读取包头中的 DTB 正文长度

    检查：
        正文长度 ≤ 槽位容量 − 512

    计算：
        整包长度 = 512 + 正文长度

    注意：此时长度字段还未通过 SHA-256 校验；
          这里只检查边界，它不控制前面的读取和内存分配
    ↓
校验完整包
    obc_fdt_package_verify(buffer, package_size,
                           region.capacity, &info)
        检查包头和 DTB 正文
        成功后通过 info 返回：
        · 正文在临时缓冲区中的地址
        · 正文大小
        · 镜像版本
    ↓
恢复原来的 eMMC 硬件访问区域
    blk_select_hwpart_devnum(UCLASS_MMC,
                            region.dev,
                            old_hwpart)
        恢复进入加载函数之前的访问区域
        不移动、不删除已读取到 DDR 的数据
    ↓
仅在校验、区域恢复都成功后，复制 DTB 正文
    map_sysmem(0x85000000, info.payload_size)
        取得启动用 DDR 地址的可访问指针
    memcpy(destination, info.payload, info.payload_size)
        复制原始 DTB 正文
        不复制前面的 512 字节包头
    unmap_sysmem(destination)
        结束这次内存映射
    ↓
释放临时缓冲区
    free(buffer)
        释放 memalign() 分配的内存
        0x85000000 中的正文副本仍然保留
    ↓
obc_load_fdt() 返回 0
    表示设备树加载成功
    ↓
启动脚本加载同一槽位的内核和 initramfs
    mmc read ...
    ↓
启动脚本执行 bootz
    bootz 内核地址 initramfs地址:大小 0x85000000
        将准备好的 Linux DTB 用于内核启动
```

**包校验函数内部又是下面这条流程：**
```
obc_fdt_package_verify()
    ↓
memset(info, 0, ...)
    清除旧的返回结果
    ↓
检查实际包长是否合理
    ↓
memcmp()
    比较包魔数是否为 OBCFDT01
    ↓
memcpy() + memset()
    复制 512 字节包头
    将副本中的“包头摘要字段”清零
    ↓
sha256_csum_wd() + memcmp()
    计算包头 SHA-256
    与包中保存的包头摘要比较
    ↓
get_le32()、memcmp() 等
    检查格式版本、头长度、类型、板型、
    保留字段和正文长度
    ↓
sha256_csum_wd() + memcmp()
    计算 DTB 正文 SHA-256
    与包头保存的正文摘要比较
    ↓
fdt_check_header()
    检查原始 DTB 头部是否合法
    ↓
fdt_totalsize()
    取得 DTB 自带的总长度
    确认它与包头记录的正文长度一致
    ↓
填写 info->payload、payload_size、image_version
    ↓
返回 0，表示校验成功
```