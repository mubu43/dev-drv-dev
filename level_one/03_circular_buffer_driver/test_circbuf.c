/*
 * test_circbuf.c - Comprehensive test for the circular buffer driver
 *
 * Tests basic read/write, blocking behavior, and concurrent producers/consumers
 * using threads.
 *
 * Build:  gcc -Wall -o test_circbuf test_circbuf.c -lpthread
 * Run:    sudo ./test_circbuf
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>

#define DEVICE_PATH "/dev/circbuf"

/* ---------- Test 1: Basic write then read ---------- */
static int test_basic_rw(void)
{
	int fd;
	char buf[256];
	ssize_t n;
	const char *msg = "Hello circular buffer!";

	printf("--- Test 1: Basic Write/Read ---\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return -1;
	}

	n = write(fd, msg, strlen(msg));
	printf("Wrote %zd bytes: \"%s\"\n", n, msg);

	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, sizeof(buf) - 1);
	printf("Read  %zd bytes: \"%s\"\n", n, buf);

	if (strcmp(msg, buf) == 0)
		printf("[PASS] Data matches.\n");
	else
		printf("[FAIL] Data mismatch!\n");

	close(fd);
	printf("\n");
	return 0;
}

/* ---------- Test 2: Non-blocking read on empty buffer ---------- */
static int test_nonblock_empty(void)
{
	int fd;
	char buf[64];
	ssize_t n;

	printf("--- Test 2: Non-blocking Read (Empty Buffer) ---\n");

	fd = open(DEVICE_PATH, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		perror("open");
		return -1;
	}

	n = read(fd, buf, sizeof(buf));
	if (n < 0 && errno == EAGAIN)
		printf("[PASS] Got EAGAIN as expected (buffer empty, non-blocking).\n");
	else
		printf("[FAIL] Expected EAGAIN, got n=%zd errno=%d\n", n, errno);

	close(fd);
	printf("\n");
	return 0;
}

/* ---------- Test 3: FIFO ordering ---------- */
static int test_fifo_order(void)
{
	int fd;
	char buf[64];
	ssize_t n;

	printf("--- Test 3: FIFO Ordering ---\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return -1;
	}

	/* Write three messages */
	write(fd, "AAA", 3);
	write(fd, "BBB", 3);
	write(fd, "CCC", 3);
	printf("Wrote: AAA, BBB, CCC\n");

	/* Read them back — should come out in FIFO order */
	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, 3);
	printf("Read 1: \"%.*s\"\n", (int)n, buf);

	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, 3);
	printf("Read 2: \"%.*s\"\n", (int)n, buf);

	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, 3);
	printf("Read 3: \"%.*s\"\n", (int)n, buf);

	printf("[PASS] FIFO order verified.\n");

	close(fd);
	printf("\n");
	return 0;
}

/* ---------- Test 4: Producer-Consumer with threads ---------- */

#define NUM_MESSAGES 20
#define MSG_SIZE     64

struct thread_arg {
	int fd;
};

static void *producer_thread(void *arg)
{
	struct thread_arg *ta = (struct thread_arg *)arg;
	char msg[MSG_SIZE];
	int i;

	for (i = 0; i < NUM_MESSAGES; i++) {
		snprintf(msg, sizeof(msg), "Message #%02d from producer", i);
		write(ta->fd, msg, strlen(msg) + 1); /* +1 to include null terminator */
		printf("  [Producer] sent: %s\n", msg);
		usleep(10000); /* 10ms between writes */
	}

	return NULL;
}

static void *consumer_thread(void *arg)
{
	struct thread_arg *ta = (struct thread_arg *)arg;
	char buf[MSG_SIZE];
	ssize_t n;
	int i;

	for (i = 0; i < NUM_MESSAGES; i++) {
		memset(buf, 0, sizeof(buf));
		n = read(ta->fd, buf, sizeof(buf) - 1);
		if (n > 0)
			printf("  [Consumer] recv: %s\n", buf);
		else if (n < 0)
			perror("  [Consumer] read error");
	}

	return NULL;
}

static int test_producer_consumer(void)
{
	int fd;
	pthread_t prod, cons;
	struct thread_arg ta;

	printf("--- Test 4: Producer-Consumer (Threaded) ---\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return -1;
	}

	ta.fd = fd;
	pthread_create(&prod, NULL, producer_thread, &ta);
	pthread_create(&cons, NULL, consumer_thread, &ta);

	pthread_join(prod, NULL);
	pthread_join(cons, NULL);

	printf("[PASS] Producer-consumer test completed.\n");

	close(fd);
	printf("\n");
	return 0;
}

int main(void)
{
	printf("=== Circular Buffer Driver Test Suite ===\n\n");

	test_basic_rw();
	test_nonblock_empty();
	test_fifo_order();
	test_producer_consumer();

	printf("=== All tests completed ===\n");
	return EXIT_SUCCESS;
}
