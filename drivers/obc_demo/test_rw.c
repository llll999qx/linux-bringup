#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#include "obc_demo.h"

int main(void)
{
	struct obc_data tx = {
		.number = 1234,
		.text = "Hello from userspace",
		.sample = {
			.id = 7,
			.value = 250,
		},
	};
	struct obc_data rx = {0};
	size_t done = 0;
	ssize_t n;
	int fd;
	int result = 1;

	fd = open("/dev/obc_demo", O_RDWR);
	if (fd < 0) {
		perror("open");
		return 1;
	}

	do {
		n = write(fd, &tx, sizeof(tx));
	} while (n < 0 && errno == EINTR);

	if (n < 0) {
		perror("write");
		goto out;
	}
	if (n != sizeof(tx)) {
		fprintf(stderr, "Unexpected short write: %zd\n", n);
		goto out;
	}

	/* Handle partial reads until one complete record is received. */
	while (done < sizeof(rx)) {
		n = read(fd, (char *)&rx + done, sizeof(rx) - done);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			perror("read");
			goto out;
		}
		if (n == 0) {
			fprintf(stderr, "Unexpected end of record\n");
			goto out;
		}
		done += n;
	}

	printf("number = %d\n", rx.number);
	printf("text   = %.64s\n", rx.text);
	printf("sample = { id=%d, value=%d }\n",
	       rx.sample.id, rx.sample.value);

	if (rx.number != tx.number ||
	    memcmp(rx.text, tx.text, sizeof(tx.text)) ||
	    rx.sample.id != tx.sample.id ||
	    rx.sample.value != tx.sample.value) {
		fprintf(stderr, "FAIL: read-back mismatch\n");
		goto out;
	}

	puts("PASS: read/write data matches");
	result = 0;

out:
	close(fd);
	return result;
}
