uboot启动过程中，初始化列表里面main_loop在之前执行obc_start函数（（自定义 目录common） uboot下拿到以下设备树参数（uboot加载设备树到一个位置， 再找解析设备树内容））  
```shell
obc_mmc_part {  
obcpart = "obc-mmc";  
partitions {  
compatible = "fixed-partitions";  
#address-cells = <1>;  
#size-cells = <1>;  
  
/* uboot part */  
partition@4000 {label = "uboot"; reg = <0x00004000 0x00400000>; };  
};  
};
```

## **在设备树里写“名称、偏移、大小”，之后让 C 函数把它们读出来**

你编辑 -u-boot.dtsi，添加节点
                  ↓
在 Ubuntu 执行 make uboot
                  ↓
U-Boot 构建规则将补充 DTSI 纳入设备树输入
                  ↓
预处理展开引用
                  ↓
DTC 将节点、字符串、数字编译成 DTB
                  ↓
DTB 和 U-Boot 程序一起生成 u-boot.imx

### 1.**打开 U-Boot 的设备树补充文件**
```
cd ~/imx6ull/imx6ull/uboot-imx

nano arch/arm/dts/imx6ull-14x14-evk-emmc-u-boot.dtsi
```

### 2.**用已经做好的管理工程编译**
它会把刚添加的设备树内容编译进新的 U-Boot 镜像
```shell
cd ~/imx6ull/builduboot
make uboot
```

### 3.**检查编译后的设备树里是否有这个节点**
```bash
~/imx6ull/build-uboot-emmc-test/scripts/dtc/dtc \
  -I dtb -O dts \
  -o ~/imx6ull/builduboot/output/uboot-tree-check.dts \
  ~/imx6ull/build-uboot-emmc-test/dts/dt.dtb
```
```
grep -n -A 18 'obc_mmc_part' ~/imx6ull/builduboot/output/uboot-tree-check.dts
```


## **让 U-Boot 在进入倒计时、命令行之前，自动执行 `obc_start()`，读取并打印你刚才加入的配置**

U-Boot 启动
    ↓
执行我们编写的 obc_start()
    ↓
通过 gd->fdt_blob 找到 U-Boot 自己的设备树
    ↓
找到 /obc_mmc_part
    ↓
读取并打印 obcpart、label、reg
    ↓
继续进入 main_loop()，自动启动或等待命令

### 1.**在 Ubuntu 中创建函数声明文件**
```shell
cd ~/imx6ull/imx6ull/uboot-imx

nano include/obc_start.h
```
填入 (有一个名叫 `obc_start()` 的函数可以调用)
```shell
/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __OBC_START_H
#define __OBC_START_H

int obc_start(void);

#endif
```

### 2.**创建读取设备树的程序**
```shell
nano common/obc_start.c
```

gd->fdt_blob：取得设备树地址
       ↓
找到 /obc_mmc_part
       ↓
读取 obcpart
       ↓
找到 partitions
       ↓
逐个读取 label 和 reg
       ↓
打印出来

```shell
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
```

### 3.**让编译系统编译这个 C 文件**
```shell
nano common/Makefile
```

common/obc_start.c
        ↓ 编译
common/obc_start.o
        ↓ 链接
U-Boot

找到包含 `board_r.o` 的的编译规则的下面添加：
```
obj-y += obc_start.o
```

### 4.**把函数接入启动流程**
打开：
```
nano common/board_r.c
```
在文件顶部其他 `#include` 附近增加：
```
#include <obc_start.h>
```
把INITCALL(run_main_loop);改成
```
	INITCALL(obc_start);
	INITCALL(run_main_loop);
```

board_init_r()
    ↓
initcall_run_r()
    ↓
前面的各种初始化
    ↓
INITCALL(obc_start)
    ↓
INITCALL(run_main_loop)
    ↓
main_loop()

### 5.**重新编译**
在 Ubuntu 执行：
```shell
cd ~/imx6ull/builduboot
make uboot
```
第一次编译新增文件时，应能看到：
```
CC      common/obc_start.o
```
然后检查最终镜像：（从二进制文件里提取所有可打印的 ASCII 字符串，
从 u-boot.imx 镜像里搜打印用的标记串，用来验证代码有没有被打包进镜）
```shell
strings ~/imx6ull/builduboot/output/u-boot.imx |
grep -F '[OBC] obc_start before main_loop'
```
预期输出：
```
[OBC] obc_start before main_loop
```

### 6.**把新固件放到 TFTP 目录**
在 Ubuntu 执行：
```shell
sudo cp ~/imx6ull/builduboot/output/u-boot.imx /srv/tftp/u-boot.imx
```
确认复制内容一致：
```shell
sha256sum ~/imx6ull/builduboot/output/u-boot.imx /srv/tftp/u-boot.imx
```

### 7.**升级 eMMC 中的 U-Boot，再重启**
```
sudo ip link set ens37 up
sudo ip addr replace 192.168.50.10/24 dev ens37
ip -br addr show ens37
```

```
setenv ethaddr 02:12:34:56:78:90
setenv eth1addr 02:12:34:56:78:91
setenv ethact ethernet@2188000

setenv ipaddr 192.168.50.20
setenv serverip 192.168.50.10
setenv netmask 255.255.255.0

ping 192.168.50.10
```
网络通了以后：
```shell
update uboot emmc write
```
确认出现：
```
UPDATE SUCCESS: written and read-back verified.
```
如果开发板当前拨码已经选择 **eMMC 启动**，执行：
```
reset
```

得到
```
[OBC] obc_start before main_loop
[OBC] U-Boot control FDT: 9de6d1b0
[OBC] obcpart=obc-mmc
[OBC] label=uboot offset=0x00004000 size=0x00400000
[OBC] Parsed 1 partition(s); continuing boot
```

## 总流程
```
修改 common/obc_start.c
修改 common/Makefile
修改 common/board_r.c
修改 U-Boot 设备树
          ↓
make uboot
          ↓
这些改动一起编入新的 u-boot.imx
          ↓
复制到 Ubuntu 的 /srv/tftp/u-boot.imx
          ↓
update uboot emmc write
          ↓
TFTP 下载新镜像到 DDR
          ↓
写入 eMMC boot0 的指定位置，并读回校验
          ↓
重启，选择从 eMMC 启动
          ↓
运行新版 U-Boot
          ↓
initcall_run_r()
          ↓
INITCALL(obc_start);
          ↓
打印你现在看到的 [OBC] 信息
          ↓
INITCALL(run_main_loop);
          ↓
自动启动倒计时
```

## update内部调用 TFTP 下载过程是

```
Ubuntu 上的文件
/srv/tftp/u-boot.imx
        ↓ TFTP 服务器通过网线发送
开发板 DDR：0x86000000
        ↓ update 写入并读回校验
eMMC 的 boot0 区域
```


## 设备树

**U-Boot 设备树**：
```
/home/xq999/imx6ull/imx6ull/uboot-imx/arch/arm/dts/
├─ imx6ull-14x14-evk-emmc.dts
├─ imx6ull-14x14-evk.dts
├─ imx6ull-14x14-evk-emmc-u-boot.dtsi
└─ 其他被包含的 .dtsi 文件
```

**Linux 设备树主文件**：
```
/home/xq999/imx6ull/imx6ull_sdk_source/kernel/arch/arm/boot/dts/nxp/imx/imx6ull-14x14-evk-emmc.dts
```

|后缀|含义|
|---|---|
|`.dts`|设备树源码主文件|
|`.dtsi`|可被包含的设备树源码片段|
|`.dtb`|编译后的二进制设备树|
```
U-Boot 的 DTS + DTSI
        ↓ 编译
U-Boot 的 DTB
        ↓ 打包进本次 u-boot.imx
U-Boot 自己使用，obc_start() 从这里读配置


Linux 的 DTS + DTSI
        ↓ 编译
单独的 imx6ull-14x14-evk-emmc.dtb
        ↓ 被 U-Boot 读入 DDR
bootz 时交给 Linux 使用
```

## **U-Boot 启动的整体路线**
```
开发板上电
    ↓
芯片 Boot ROM 按启动配置加载启动镜像
    ↓
进入 U-Boot 的 ARM 启动代码
    ↓
reset                     arch/arm/cpu/armv7/start.S
    ↓
_main                     arch/arm/lib/crt0.S
    ↓
board_init_f()            common/board_f.c
    ↓
重定位等处理               arch/arm/lib/crt0.S
    ↓
board_init_r()            common/board_r.c
    ↓
initcall_run_r()
    ↓
各种设备和运行环境初始化
    ↓
obc_start()               common/obc_start.c
    ↓
run_main_loop()           common/board_r.c
    ↓
main_loop()               common/main.c
    ↓
自动启动，或者进入命令行
```