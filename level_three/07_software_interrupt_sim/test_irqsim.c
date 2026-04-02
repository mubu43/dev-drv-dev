/*
 * test_irqsim.c - Test program for the software interrupt simulation driver
 *
 * Exercises:
 *   1. Reading automatic interrupt events
 *   2. Manually triggering interrupts via write()
 *   3. Non-blocking read
 *   4. Using poll() to wait for events
 *
 * Build:  gcc -Wall -o test_irqsim test_irqsim.c
 * Run:    sudo ./test_irqsim
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>

#define DEVICE_PATH "/dev/irqsim"

int main(void)
{
	int fd;
	char buf[1024];
	ssize_t n;
	struct pollfd pfd;
	int ret, i;

	printf("=== Software Interrupt Simulation Test ===\n\n");

	/* --- Test 1: Read automatic timer events --- */
	printf("--- Test 1: Read Timer-Generated Events (3 seconds) ---\n");
	printf("(The timer fires every 1s by default)\n\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	for (i = 0; i < 3; i++) {
		pfd.fd = fd;
		pfd.events = POLLIN;
		pfd.revents = 0;

		ret = poll(&pfd, 1, 2000);
		if (ret > 0) {
			memset(buf, 0, sizeof(buf));
			n = read(fd, buf, sizeof(buf) - 1);
			if (n > 0)
				printf("  Event(s):\n%s", buf);
		} else if (ret == 0) {
			printf("  (timeout — no event)\n");
		}
	}
	printf("\n");

	/* --- Test 2: Manual interrupt trigger --- */
	printf("--- Test 2: Manual Interrupt Trigger ---\n");

	/* Drain any pending events first */
	{
		int fl = fcntl(fd, F_GETFL) | O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
		while (read(fd, buf, sizeof(buf)) > 0)
			;
		fl &= ~O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
	}

	/* Trigger 3 manual interrupts */
	for (i = 0; i < 3; i++) {
		write(fd, "trigger", 7);
		printf("  Triggered manual interrupt #%d\n", i + 1);
		usleep(50000);  /* Small delay for processing */
	}

	/* Read the manual events */
	usleep(100000);
	memset(buf, 0, sizeof(buf));
	{
		int fl = fcntl(fd, F_GETFL) | O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
		n = read(fd, buf, sizeof(buf) - 1);
		fl &= ~O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
	}
	if (n > 0)
		printf("  Events from manual triggers:\n%s", buf);
	printf("\n");

	/* --- Test 3: Non-blocking read on empty --- */
	printf("--- Test 3: Non-blocking Read (Empty) ---\n");

	/* Drain first */
	{
		int fl = fcntl(fd, F_GETFL) | O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
		while (read(fd, buf, sizeof(buf)) > 0)
			;

		n = read(fd, buf, sizeof(buf));
		if (n < 0 && errno == EAGAIN)
			printf("  [PASS] Got EAGAIN (no events pending)\n");
		else
			printf("  [INFO] Got n=%zd (events may have arrived)\n", n);

		fl &= ~O_NONBLOCK;
		fcntl(fd, F_SETFL, fl);
	}
	printf("\n");

	/* --- Test 4: Poll-based event loop --- */
	printf("--- Test 4: Poll-Based Event Loop (5 iterations) ---\n");
	for (i = 0; i < 5; i++) {
		pfd.fd = fd;
		pfd.events = POLLIN;
		ret = poll(&pfd, 1, 1500);

		if (ret > 0 && (pfd.revents & POLLIN)) {
			memset(buf, 0, sizeof(buf));
			n = read(fd, buf, sizeof(buf) - 1);
			if (n > 0) {
				/* Count lines */
				int lines = 0;
				char *p = buf;
				while ((p = strchr(p, '\n'))) {
					lines++;
					p++;
				}
				printf("  [Iter %d] Got %d event(s)\n",
				       i + 1, lines);
			}
		} else {
			printf("  [Iter %d] Timeout\n", i + 1);
		}
	}

	close(fd);
	printf("\n[OK] All tests completed.\n");
	printf("\nTip: Run 'make stats' to see interrupt counters via sysfs.\n");
	printf("Tip: Run 'make monitor' to watch events in real time.\n");
	return EXIT_SUCCESS;
}
