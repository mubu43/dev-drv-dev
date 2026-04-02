/*
 * irq_monitor.c - Real-time event monitor for the IRQ simulation driver
 *
 * Sits in a poll() loop and displays events as they arrive.
 * This mimics how a user-space daemon would consume hardware events.
 *
 * Build:  gcc -Wall -o irq_monitor irq_monitor.c
 * Run:    sudo ./irq_monitor [seconds]
 *
 * Default: runs for 10 seconds. Pass 0 for infinite.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <signal.h>

#define DEVICE_PATH "/dev/irqsim"

static volatile int keep_running = 1;

static void sigint_handler(int sig)
{
	(void)sig;
	keep_running = 0;
}

int main(int argc, char *argv[])
{
	int fd;
	struct pollfd pfd;
	char buf[2048];
	ssize_t n;
	int total_events = 0;
	int duration = 10;
	time_t start, now;

	if (argc > 1)
		duration = atoi(argv[1]);

	signal(SIGINT, sigint_handler);

	fd = open(DEVICE_PATH, O_RDONLY);
	if (fd < 0) {
		perror("open " DEVICE_PATH);
		return EXIT_FAILURE;
	}

	printf("=== IRQ Simulation Monitor ===\n");
	printf("Duration: %s\n", duration > 0 ? "" : "infinite (Ctrl+C to stop)");
	if (duration > 0)
		printf("Running for %d seconds...\n", duration);
	printf("---\n\n");

	start = time(NULL);
	pfd.fd = fd;
	pfd.events = POLLIN;

	while (keep_running) {
		if (duration > 0) {
			now = time(NULL);
			if (difftime(now, start) >= duration)
				break;
		}

		pfd.revents = 0;
		int ret = poll(&pfd, 1, 1000);

		if (ret > 0 && (pfd.revents & POLLIN)) {
			memset(buf, 0, sizeof(buf));
			n = read(fd, buf, sizeof(buf) - 1);
			if (n > 0) {
				printf("%s", buf);
				fflush(stdout);

				/* Count events (lines) */
				char *p = buf;
				while ((p = strchr(p, '\n'))) {
					total_events++;
					p++;
				}
			}
		}
	}

	printf("\n---\n");
	printf("Total events received: %d\n", total_events);

	close(fd);
	return EXIT_SUCCESS;
}
