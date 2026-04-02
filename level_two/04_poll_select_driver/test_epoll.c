/*
 * test_epoll.c - Test epoll with the polldev driver
 *
 * epoll is Linux's most scalable I/O multiplexing API.
 * Unlike select/poll which re-scan all fds each call, epoll maintains
 * kernel state and only returns events that actually fired.
 *
 * Build:  gcc -Wall -o test_epoll test_epoll.c
 * Run:    sudo ./test_epoll
 *
 * Best with: sudo insmod polldev.ko data_interval_ms=500
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <errno.h>

#define DEVICE_PATH "/dev/polldev"
#define MAX_EVENTS  4

int main(void)
{
	int fd, epfd, ret, i, rounds;
	struct epoll_event ev, events[MAX_EVENTS];
	char buf[256];
	ssize_t n;

	printf("=== epoll Test ===\n\n");

	fd = open(DEVICE_PATH, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}

	/* Step 1: Create an epoll instance */
	epfd = epoll_create1(0);
	if (epfd < 0) {
		perror("epoll_create1");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("[OK] Created epoll instance (epfd=%d)\n", epfd);

	/* Step 2: Register our device fd for read + write events */
	ev.events = EPOLLIN | EPOLLOUT;
	ev.data.fd = fd;
	ret = epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
	if (ret < 0) {
		perror("epoll_ctl ADD");
		close(epfd);
		close(fd);
		return EXIT_FAILURE;
	}
	printf("[OK] Registered /dev/polldev with epoll\n\n");

	/* --- Test 1: Immediate check (buffer should be empty, writable) --- */
	printf("--- Test 1: Immediate epoll_wait ---\n");
	ret = epoll_wait(epfd, events, MAX_EVENTS, 0);  /* timeout=0: non-blocking */
	printf("epoll_wait returned %d event(s):\n", ret);
	for (i = 0; i < ret; i++) {
		if (events[i].events & EPOLLIN)
			printf("  EPOLLIN (readable)\n");
		if (events[i].events & EPOLLOUT)
			printf("  EPOLLOUT (writable)\n");
	}
	printf("\n");

	/* --- Test 2: Write data and check epoll readiness --- */
	printf("--- Test 2: Write then epoll ---\n");
	n = write(fd, "epoll test data", 15);
	printf("Wrote %zd bytes.\n", n);

	ret = epoll_wait(epfd, events, MAX_EVENTS, 0);
	printf("epoll_wait returned %d event(s):\n", ret);
	for (i = 0; i < ret; i++) {
		if (events[i].events & EPOLLIN)
			printf("  EPOLLIN (readable) — data in buffer\n");
		if (events[i].events & EPOLLOUT)
			printf("  EPOLLOUT (writable) — space in buffer\n");
	}
	printf("\n");

	/* Read the data back */
	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, sizeof(buf) - 1);
	printf("Read back %zd bytes: \"%s\"\n\n", n, buf);

	/* --- Test 3: Event loop pattern --- */
	printf("--- Test 3: Event loop (5 iterations, 1s timeout) ---\n");
	printf("(Load with data_interval_ms=500 to see events arrive)\n\n");

	for (rounds = 0; rounds < 5; rounds++) {
		ret = epoll_wait(epfd, events, MAX_EVENTS, 1000);

		if (ret == 0) {
			printf("  [Iter %d] No events (timeout)\n", rounds + 1);
			continue;
		}

		for (i = 0; i < ret; i++) {
			if (events[i].events & EPOLLIN) {
				memset(buf, 0, sizeof(buf));
				n = read(fd, buf, sizeof(buf) - 1);
				if (n > 0)
					printf("  [Iter %d] EPOLLIN: %.*s",
					       rounds + 1, (int)n, buf);
			}
			if (events[i].events & EPOLLOUT) {
				/* We could write here, but we'll skip */
			}
		}
	}

	/* --- Test 4: Edge-triggered mode --- */
	printf("\n--- Test 4: Edge-triggered epoll (EPOLLET) ---\n");

	/* Modify to edge-triggered */
	ev.events = EPOLLIN | EPOLLET;
	ev.data.fd = fd;
	ret = epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
	if (ret < 0) {
		perror("epoll_ctl MOD");
	} else {
		printf("[OK] Switched to edge-triggered mode.\n");

		/* Write some data */
		write(fd, "edge-trigger test", 17);
		printf("Wrote data.\n");

		/* First epoll_wait should fire (edge: transition to ready) */
		ret = epoll_wait(epfd, events, MAX_EVENTS, 500);
		printf("First epoll_wait: %d event(s)", ret);
		if (ret > 0) {
			printf(" — EPOLLIN fired (edge detected)\n");

			/*
			 * In edge-triggered mode, we MUST read ALL available data.
			 * If we don't, epoll won't fire again until NEW data arrives.
			 */
			memset(buf, 0, sizeof(buf));
			n = read(fd, buf, sizeof(buf) - 1);
			printf("Read all data: \"%s\"\n", buf);
		} else {
			printf("\n");
		}

		/* Second epoll_wait — no new data, should timeout */
		ret = epoll_wait(epfd, events, MAX_EVENTS, 500);
		printf("Second epoll_wait: %d event(s)", ret);
		if (ret == 0)
			printf(" — no event (correct for edge-triggered)\n");
		else
			printf("\n");
	}

	printf("\n[OK] epoll test complete.\n");
	close(epfd);
	close(fd);
	return EXIT_SUCCESS;
}
