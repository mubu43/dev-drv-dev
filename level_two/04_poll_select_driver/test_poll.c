/*
 * test_poll.c - Test poll() with the polldev driver
 *
 * Demonstrates how poll() allows a single thread to monitor a device
 * for readability and writability without blocking on read/write.
 *
 * Build:  gcc -Wall -o test_poll test_poll.c
 * Run:    sudo ./test_poll
 *
 * For best results, load the module with simulated data:
 *   sudo insmod polldev.ko data_interval_ms=500
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>

#define DEVICE_PATH "/dev/polldev"
#define TIMEOUT_MS  3000

int main(void)
{
	int fd;
	struct pollfd pfd;
	char buf[256];
	ssize_t n;
	int ret, rounds;

	printf("=== poll() Test ===\n\n");

	fd = open(DEVICE_PATH, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	/* --- Test 1: poll for writability (buffer should be empty = writable) --- */
	printf("--- Test 1: Poll for writability ---\n");
	pfd.fd = fd;
	pfd.events = POLLOUT;
	pfd.revents = 0;

	ret = poll(&pfd, 1, TIMEOUT_MS);
	if (ret > 0 && (pfd.revents & POLLOUT)) {
		printf("[OK] Device is writable.\n");
		n = write(fd, "Hello via poll!", 15);
		printf("[OK] Wrote %zd bytes.\n\n", n);
	} else {
		printf("[FAIL] Expected writable. ret=%d revents=0x%x\n\n",
		       ret, pfd.revents);
	}

	/* --- Test 2: poll for readability (we just wrote data) --- */
	printf("--- Test 2: Poll for readability ---\n");
	pfd.events = POLLIN;
	pfd.revents = 0;

	ret = poll(&pfd, 1, TIMEOUT_MS);
	if (ret > 0 && (pfd.revents & POLLIN)) {
		printf("[OK] Device is readable.\n");
		memset(buf, 0, sizeof(buf));
		n = read(fd, buf, sizeof(buf) - 1);
		printf("[OK] Read %zd bytes: \"%s\"\n\n", n, buf);
	} else {
		printf("[FAIL] Expected readable. ret=%d revents=0x%x\n\n",
		       ret, pfd.revents);
	}

	/* --- Test 3: poll for readability with timeout (buffer empty now) --- */
	printf("--- Test 3: Poll with timeout (buffer empty) ---\n");
	pfd.events = POLLIN;
	pfd.revents = 0;

	printf("Waiting up to %d ms for data...\n", TIMEOUT_MS);
	ret = poll(&pfd, 1, TIMEOUT_MS);
	if (ret == 0) {
		printf("[OK] Timed out as expected (no data arrived).\n\n");
	} else if (ret > 0) {
		memset(buf, 0, sizeof(buf));
		n = read(fd, buf, sizeof(buf) - 1);
		printf("[OK] Got data: \"%s\" (%zd bytes)\n", buf, n);
		printf("     (Data from simulated source if module loaded with data_interval_ms)\n\n");
	} else {
		perror("poll");
		printf("\n");
	}

	/* --- Test 4: Monitor in a loop (simulated data) --- */
	printf("--- Test 4: Poll loop (5 rounds, up to %d ms each) ---\n", TIMEOUT_MS);
	printf("(Load with data_interval_ms=500 to see data arrive)\n");

	for (rounds = 0; rounds < 5; rounds++) {
		pfd.events = POLLIN;
		pfd.revents = 0;

		ret = poll(&pfd, 1, 1000);
		if (ret > 0 && (pfd.revents & POLLIN)) {
			memset(buf, 0, sizeof(buf));
			n = read(fd, buf, sizeof(buf) - 1);
			printf("  [Round %d] Data: %.*s", rounds + 1, (int)n, buf);
		} else if (ret == 0) {
			printf("  [Round %d] Timeout (no data)\n", rounds + 1);
		} else {
			perror("  poll");
		}
	}

	printf("\n[OK] poll() test complete.\n");
	close(fd);
	return EXIT_SUCCESS;
}
