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
