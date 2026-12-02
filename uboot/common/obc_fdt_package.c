// SPDX-License-Identifier: GPL-2.0+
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
