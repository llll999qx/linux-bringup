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
