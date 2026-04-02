/*
 * producer.c - Standalone producer for the circular buffer driver
 *
 * Writes numbered messages to /dev/circbuf.
 * Run in one terminal while consumer runs in another to see
 * the blocking behavior in action.
 *
 * Build:  gcc -Wall -o producer producer.c
 * Run:    sudo ./producer [count]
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
	char msg[128];
	int i;
	ssize_t n;

	if (argc > 1)
		count = atoi(argv[1]);

	fd = open(DEVICE_PATH, O_WRONLY);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	printf("Producer: sending %d messages to %s\n", count, DEVICE_PATH);

	for (i = 0; i < count; i++) {
		snprintf(msg, sizeof(msg), "[%03d] Data from producer (pid=%d)\n",
			 i, getpid());
		n = write(fd, msg, strlen(msg));
		if (n < 0) {
			perror("write");
			break;
		}
		printf("Sent (%zd bytes): %s", n, msg);
		usleep(200000); /* 200ms delay to make blocking visible */
	}

	close(fd);
	printf("Producer: done.\n");
	return EXIT_SUCCESS;
}
