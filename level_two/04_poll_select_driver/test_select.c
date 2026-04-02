/*
 * test_select.c - Test select() with the polldev driver
 *
 * select() is the oldest I/O multiplexing API. It uses fd_set bitmaps
 * to watch file descriptors for readability, writability, or exceptions.
 *
 * Build:  gcc -Wall -o test_select test_select.c
 * Run:    sudo ./test_select
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/select.h>
#include <errno.h>

#define DEVICE_PATH "/dev/polldev"

int main(void)
{
	int fd, ret;
	fd_set read_fds, write_fds;
	struct timeval tv;
	char buf[256];
	ssize_t n;

	printf("=== select() Test ===\n\n");

	fd = open(DEVICE_PATH, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	/* --- Test 1: Check writability --- */
	printf("--- Test 1: select() for writability ---\n");
	FD_ZERO(&write_fds);
	FD_SET(fd, &write_fds);
	tv.tv_sec = 2;
	tv.tv_usec = 0;

	ret = select(fd + 1, NULL, &write_fds, NULL, &tv);
	if (ret > 0 && FD_ISSET(fd, &write_fds)) {
		printf("[OK] Device is writable.\n");
		n = write(fd, "Data via select!", 16);
		printf("[OK] Wrote %zd bytes.\n\n", n);
	} else {
		printf("[FAIL] Not writable. ret=%d\n\n", ret);
	}

	/* --- Test 2: Check readability --- */
	printf("--- Test 2: select() for readability ---\n");
	FD_ZERO(&read_fds);
	FD_SET(fd, &read_fds);
	tv.tv_sec = 2;
	tv.tv_usec = 0;

	ret = select(fd + 1, &read_fds, NULL, NULL, &tv);
	if (ret > 0 && FD_ISSET(fd, &read_fds)) {
		memset(buf, 0, sizeof(buf));
		n = read(fd, buf, sizeof(buf) - 1);
		printf("[OK] Read %zd bytes: \"%s\"\n\n", n, buf);
	} else {
		printf("[FAIL] Not readable. ret=%d\n\n", ret);
	}

	/* --- Test 3: Both read and write at once --- */
	printf("--- Test 3: select() for read + write ---\n");
	FD_ZERO(&read_fds);
	FD_ZERO(&write_fds);
	FD_SET(fd, &read_fds);
	FD_SET(fd, &write_fds);
	tv.tv_sec = 2;
	tv.tv_usec = 0;

	ret = select(fd + 1, &read_fds, &write_fds, NULL, &tv);
	printf("select() returned %d\n", ret);
	if (FD_ISSET(fd, &read_fds))
		printf("  [readable]\n");
	else
		printf("  [not readable] (buffer empty — expected)\n");
	if (FD_ISSET(fd, &write_fds))
		printf("  [writable]\n");
	else
		printf("  [not writable]\n");

	/* --- Test 4: Timeout on empty buffer --- */
	printf("\n--- Test 4: select() with timeout ---\n");
	FD_ZERO(&read_fds);
	FD_SET(fd, &read_fds);
	tv.tv_sec = 1;
	tv.tv_usec = 0;

	printf("Waiting up to 1 second for read data...\n");
	ret = select(fd + 1, &read_fds, NULL, NULL, &tv);
	if (ret == 0)
		printf("[OK] Timed out (no data).\n");
	else if (ret > 0)
		printf("[OK] Data available (simulated source active).\n");
	else
		perror("select");

	printf("\n[OK] select() test complete.\n");
	close(fd);
	return EXIT_SUCCESS;
}
