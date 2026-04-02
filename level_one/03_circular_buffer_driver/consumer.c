/*
 * consumer.c - Standalone consumer for the circular buffer driver
 *
 * Reads messages from /dev/circbuf and prints them.
 * Run in one terminal while producer runs in another.
 * Will block when the buffer is empty (default blocking mode).
 *
 * Build:  gcc -Wall -o consumer consumer.c
 * Run:    sudo ./consumer [count]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#define DEVICE_PATH "/dev/circbuf"

int main(int argc, char *argv[])
{
	int fd;
	int count = 10;
	char buf[256];
	int i;
	ssize_t n;

	if (argc > 1)
		count = atoi(argv[1]);

	fd = open(DEVICE_PATH, O_RDONLY);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	printf("Consumer: reading %d messages from %s\n", count, DEVICE_PATH);

	for (i = 0; i < count; i++) {
		memset(buf, 0, sizeof(buf));
		n = read(fd, buf, sizeof(buf) - 1);
		if (n < 0) {
			perror("read");
			break;
		}
		if (n == 0) {
			printf("Consumer: got EOF\n");
			break;
		}
		printf("Recv (%zd bytes): %s", n, buf);
	}

	close(fd);
	printf("Consumer: done.\n");
	return EXIT_SUCCESS;
}
