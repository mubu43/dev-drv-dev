/*
 * test_ioctldev.c - User-space test program for the IOCTL control driver
 *
 * Exercises all ioctl commands: clear buffer, get/set mode, get stats.
 *
 * Build:  gcc -Wall -o test_ioctldev test_ioctldev.c
 * Run:    sudo ./test_ioctldev
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>

/* Include the shared ioctl definitions */
#include "ioctldev_common.h"

#define DEVICE_PATH "/dev/ioctldev"

static const char *mode_name(enum ioctldev_mode mode)
{
	switch (mode) {
	case MODE_NORMAL:    return "NORMAL";
	case MODE_READONLY:  return "READONLY";
	case MODE_UPPERCASE: return "UPPERCASE";
	default:             return "UNKNOWN";
	}
}

static void print_stats(const struct ioctldev_stats *s)
{
	printf("  Reads:         %lu\n", s->total_reads);
	printf("  Writes:        %lu\n", s->total_writes);
	printf("  Bytes read:    %lu\n", s->bytes_read);
	printf("  Bytes written: %lu\n", s->bytes_written);
	printf("  Buffer size:   %zu\n", s->buffer_size);
	printf("  Data length:   %zu\n", s->data_len);
}

int main(void)
{
	int fd;
	char buf[256];
	ssize_t bytes;
	struct ioctldev_stats stats;
	enum ioctldev_mode mode;
	size_t buf_size;
	int ret;

	printf("=== IOCTL Control Driver Test ===\n\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}
	printf("[OK] Opened %s\n\n", DEVICE_PATH);

	/* --- Test 1: Basic write and read --- */
	printf("--- Test 1: Basic Write/Read ---\n");
	const char *msg = "Hello IOCTL driver!";
	bytes = write(fd, msg, strlen(msg));
	printf("Wrote %zd bytes: \"%s\"\n", bytes, msg);

	lseek(fd, 0, SEEK_SET);
	memset(buf, 0, sizeof(buf));
	bytes = read(fd, buf, sizeof(buf) - 1);
	printf("Read  %zd bytes: \"%s\"\n\n", bytes, buf);

	/* --- Test 2: Get buffer size --- */
	printf("--- Test 2: Get Buffer Size ---\n");
	ret = ioctl(fd, IOCTLDEV_GET_BUFFER_SIZE, &buf_size);
	if (ret < 0)
		perror("GET_BUFFER_SIZE");
	else
		printf("Buffer size: %zu bytes\n\n", buf_size);

	/* --- Test 3: Get statistics --- */
	printf("--- Test 3: Get Statistics ---\n");
	ret = ioctl(fd, IOCTLDEV_GET_STATS, &stats);
	if (ret < 0)
		perror("GET_STATS");
	else
		print_stats(&stats);
	printf("\n");

	/* --- Test 4: Set mode to UPPERCASE --- */
	printf("--- Test 4: Uppercase Mode ---\n");
	mode = MODE_UPPERCASE;
	ret = ioctl(fd, IOCTLDEV_SET_MODE, &mode);
	if (ret < 0) {
		perror("SET_MODE");
	} else {
		/* Verify mode was set */
		ioctl(fd, IOCTLDEV_GET_MODE, &mode);
		printf("Mode is now: %s\n", mode_name(mode));

		/* Clear buffer and write in uppercase mode */
		ioctl(fd, IOCTLDEV_CLEAR_BUFFER, NULL);
		const char *lower = "this should be uppercase";
		lseek(fd, 0, SEEK_SET);
		write(fd, lower, strlen(lower));

		lseek(fd, 0, SEEK_SET);
		memset(buf, 0, sizeof(buf));
		read(fd, buf, sizeof(buf) - 1);
		printf("Wrote: \"%s\"\n", lower);
		printf("Read:  \"%s\"\n\n", buf);
	}

	/* --- Test 5: Set mode to READONLY --- */
	printf("--- Test 5: Read-Only Mode ---\n");
	mode = MODE_READONLY;
	ret = ioctl(fd, IOCTLDEV_SET_MODE, &mode);
	if (ret < 0) {
		perror("SET_MODE");
	} else {
		printf("Mode is now: READONLY\n");

		/* Try to write — should fail */
		lseek(fd, 0, SEEK_SET);
		bytes = write(fd, "blocked", 7);
		if (bytes < 0)
			printf("Write rejected as expected (errno=%d: %s)\n",
			       errno, strerror(errno));
		else
			printf("[UNEXPECTED] Write succeeded with %zd bytes\n", bytes);

		/* Reading should still work */
		lseek(fd, 0, SEEK_SET);
		memset(buf, 0, sizeof(buf));
		bytes = read(fd, buf, sizeof(buf) - 1);
		printf("Read still works: \"%s\" (%zd bytes)\n\n", buf, bytes);
	}

	/* --- Test 6: Clear buffer --- */
	printf("--- Test 6: Clear Buffer ---\n");
	/* Switch back to normal mode first */
	mode = MODE_NORMAL;
	ioctl(fd, IOCTLDEV_SET_MODE, &mode);

	ret = ioctl(fd, IOCTLDEV_CLEAR_BUFFER, NULL);
	if (ret < 0) {
		perror("CLEAR_BUFFER");
	} else {
		printf("Buffer cleared.\n");

		/* Verify by reading — should get 0 bytes */
		lseek(fd, 0, SEEK_SET);
		memset(buf, 0, sizeof(buf));
		bytes = read(fd, buf, sizeof(buf) - 1);
		printf("Read after clear: %zd bytes (expected 0)\n\n", bytes);
	}

	/* --- Final stats --- */
	printf("--- Final Statistics ---\n");
	ioctl(fd, IOCTLDEV_GET_STATS, &stats);
	print_stats(&stats);

	close(fd);
	printf("\n[OK] All tests completed.\n");
	return EXIT_SUCCESS;
}
