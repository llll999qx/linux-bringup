#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>

#include "obc_demo.h"

static int call_ioctl(int fd, unsigned long cmd,
		      void *data, const char *name)
{
	int ret;

	do {
		ret = ioctl(fd, cmd, data);
	} while (ret < 0 && errno == EINTR);

	if (ret < 0) {
		perror(name);
		return -1;
	}

	return 0;
}

int main(void)
{
	__s32 tx_number = 5678;
	__s32 rx_number = 0;

	struct obc_text tx_text = {
		.text = "Hello through ioctl",
	};
	struct obc_text rx_text = {0};

	struct obc_sample tx_sample = {
		.id = 9,
		.value = 360,
	};
	struct obc_sample rx_sample = {0};

	struct obc_text bad_text;
	int fd;
	int result = 1;
	int ret;

	fd = open("/dev/obc_demo", O_RDWR);
	if (fd < 0) {
		perror("open");
		return 1;
	}

	/* 整数往返。 */
	if (call_ioctl(fd, OBC_SET_INT, &tx_number, "SET_INT") ||
	    call_ioctl(fd, OBC_GET_INT, &rx_number, "GET_INT"))
		goto out;

	if (rx_number != tx_number) {
		fprintf(stderr, "FAIL: integer mismatch\n");
		goto out;
	}
	printf("PASS: integer = %d\n", rx_number);

	/* 字符串往返。 */
	if (call_ioctl(fd, OBC_SET_TEXT, &tx_text, "SET_TEXT") ||
	    call_ioctl(fd, OBC_GET_TEXT, &rx_text, "GET_TEXT"))
		goto out;

	if (memcmp(&tx_text, &rx_text, sizeof(tx_text))) {
		fprintf(stderr, "FAIL: text mismatch\n");
		goto out;
	}
	printf("PASS: text = %.64s\n", rx_text.text);

	/* 结构体往返。 */
	if (call_ioctl(fd, OBC_SET_SAMPLE, &tx_sample, "SET_SAMPLE") ||
	    call_ioctl(fd, OBC_GET_SAMPLE, &rx_sample, "GET_SAMPLE"))
		goto out;

	if (rx_sample.id != tx_sample.id ||
	    rx_sample.value != tx_sample.value) {
		fprintf(stderr, "FAIL: structure mismatch\n");
		goto out;
	}
	printf("PASS: sample = { id=%d, value=%d }\n",
	       rx_sample.id, rx_sample.value);

	/* 未知命令应该被拒绝。 */
	errno = 0;
	ret = ioctl(fd, _IO(OBC_IOC_MAGIC, 99));
	if (ret != -1 || errno != ENOTTY) {
		fprintf(stderr, "FAIL: unknown command not rejected correctly\n");
		goto out;
	}
	puts("PASS: unknown command rejected");

	/* 没有 '\0' 的字符串应该被拒绝。 */
	memset(&bad_text, 'X', sizeof(bad_text));
	errno = 0;
	ret = ioctl(fd, OBC_SET_TEXT, &bad_text);
	if (ret != -1 || errno != EINVAL) {
		fprintf(stderr, "FAIL: invalid string not rejected correctly\n");
		goto out;
	}

	/* 被拒绝的写入不能破坏原来保存的数据。 */
	if (call_ioctl(fd, OBC_GET_TEXT, &rx_text, "GET_TEXT"))
		goto out;
	if (memcmp(&tx_text, &rx_text, sizeof(tx_text))) {
		fprintf(stderr, "FAIL: rejected write changed stored data\n");
		goto out;
	}
	puts("PASS: invalid string rejected; old data preserved");

	puts("PASS: all ioctl tests passed");
	result = 0;

out:
	close(fd);
	return result;
}
