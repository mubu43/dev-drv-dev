/*
 * test_mydev.c - User-space test program for the mydev character device
 *
 * Demonstrates open, write, read, and close operations.
 * Run after loading the mydev.ko module.
 *
 * Build:  gcc -Wall -o test_mydev test_mydev.c
 * Run:    sudo ./test_mydev
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define DEVICE_PATH "/dev/mydev"
#define TEST_MSG    "Hello, kernel! This is a test message from user space."

int main(void)
{
	int fd;
	char read_buf[256];
	ssize_t bytes;

	printf("--- Simple Character Device Test ---\n\n");

	/* Open the device */
	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("Failed to open " DEVICE_PATH);
		return EXIT_FAILURE;
	}
	printf("[OK] Opened %s (fd=%d)\n", DEVICE_PATH, fd);

	/* Write to the device */
	bytes = write(fd, TEST_MSG, strlen(TEST_MSG));
	if (bytes < 0) {
		perror("Write failed");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("[OK] Wrote %zd bytes: \"%s\"\n", bytes, TEST_MSG);

	/* Seek back to the beginning before reading */
	if (lseek(fd, 0, SEEK_SET) < 0) {
		perror("Seek failed");
		close(fd);
		return EXIT_FAILURE;
	}

	/* Read from the device */
	memset(read_buf, 0, sizeof(read_buf));
	bytes = read(fd, read_buf, sizeof(read_buf) - 1);
	if (bytes < 0) {
		perror("Read failed");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("[OK] Read  %zd bytes: \"%s\"\n", bytes, read_buf);

	/* Verify the data matches */
	if (strcmp(TEST_MSG, read_buf) == 0) {
		printf("\n[PASS] Data integrity verified!\n");
	} else {
		printf("\n[FAIL] Data mismatch!\n");
		printf("  Expected: \"%s\"\n", TEST_MSG);
		printf("  Got:      \"%s\"\n", read_buf);
	}

	close(fd);
	printf("[OK] Device closed.\n");

	return EXIT_SUCCESS;
}
