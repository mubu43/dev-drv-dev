/*
 * test_mmapdev.c - User-space test for the memory-mapped device driver
 *
 * Demonstrates:
 *   1. Mapping the device buffer into user-space with mmap()
 *   2. Direct pointer read/write (zero-copy)
 *   3. Comparing mmap vs read()/write() syscalls
 *   4. Shared memory visibility between mmap and read()
 *
 * Build:  gcc -Wall -o test_mmapdev test_mmapdev.c
 * Run:    sudo ./test_mmapdev
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <time.h>

/* Replicate the ioctl definitions from the driver */
#define MMAPDEV_MAGIC 'M'

struct mmapdev_info {
	unsigned long buffer_size;
	unsigned long page_size;
	unsigned int  num_pages;
	unsigned long phys_addr;
};

#define MMAPDEV_GET_INFO    _IOR(MMAPDEV_MAGIC, 0, struct mmapdev_info)
#define MMAPDEV_CLEAR       _IO(MMAPDEV_MAGIC, 1)

#define DEVICE_PATH "/dev/mmapdev"

/* Simple benchmark: write N bytes via syscall vs mmap */
static void benchmark(int fd, char *mapped, size_t size)
{
	struct timespec start, end;
	int iterations = 100000;
	double syscall_ns, mmap_ns;
	char *tmp;
	int i;

	tmp = malloc(size);
	if (!tmp)
		return;
	memset(tmp, 'X', size);

	/* Benchmark: write() syscall */
	clock_gettime(CLOCK_MONOTONIC, &start);
	for (i = 0; i < iterations; i++) {
		lseek(fd, 0, SEEK_SET);
		write(fd, tmp, size);
	}
	clock_gettime(CLOCK_MONOTONIC, &end);
	syscall_ns = (end.tv_sec - start.tv_sec) * 1e9 +
		     (end.tv_nsec - start.tv_nsec);

	/* Benchmark: mmap direct copy */
	clock_gettime(CLOCK_MONOTONIC, &start);
	for (i = 0; i < iterations; i++) {
		memcpy(mapped, tmp, size);
	}
	clock_gettime(CLOCK_MONOTONIC, &end);
	mmap_ns = (end.tv_sec - start.tv_sec) * 1e9 +
		  (end.tv_nsec - start.tv_nsec);

	printf("  write() syscall: %.1f ns/op (%d iterations, %zu bytes)\n",
	       syscall_ns / iterations, iterations, size);
	printf("  mmap memcpy:     %.1f ns/op (%d iterations, %zu bytes)\n",
	       mmap_ns / iterations, iterations, size);
	printf("  Speedup:         %.1fx\n",
	       syscall_ns / (mmap_ns > 0 ? mmap_ns : 1));

	free(tmp);
}

int main(void)
{
	int fd;
	char *mapped;
	struct mmapdev_info info;
	char buf[256];
	ssize_t n;

	printf("=== Memory-Mapped Device Test ===\n\n");

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open");
		return EXIT_FAILURE;
	}
	printf("[OK] Opened %s\n\n", DEVICE_PATH);

	/* --- Test 1: Get device info via ioctl --- */
	printf("--- Test 1: Device Info ---\n");
	if (ioctl(fd, MMAPDEV_GET_INFO, &info) == 0) {
		printf("  Buffer size:  %lu bytes\n", info.buffer_size);
		printf("  Page size:    %lu bytes\n", info.page_size);
		printf("  Num pages:    %u\n", info.num_pages);
		printf("  Phys address: 0x%lx\n", info.phys_addr);
	} else {
		perror("  ioctl GET_INFO");
	}
	printf("\n");

	/* --- Test 2: mmap the device buffer --- */
	printf("--- Test 2: mmap() the Device ---\n");

	mapped = mmap(NULL, info.buffer_size,
		      PROT_READ | PROT_WRITE,  /* Read + Write access */
		      MAP_SHARED,              /* Changes visible to kernel */
		      fd,                      /* File descriptor */
		      0);                      /* Offset = 0 */

	if (mapped == MAP_FAILED) {
		perror("mmap");
		close(fd);
		return EXIT_FAILURE;
	}
	printf("[OK] mmap'd %lu bytes at user address %p\n\n", info.buffer_size, mapped);

	/* --- Test 3: Write via mmap, read via syscall --- */
	printf("--- Test 3: Write via mmap, Read via read() ---\n");
	strcpy(mapped, "Written directly via mmap pointer!");
	printf("  mmap write: \"%s\"\n", mapped);

	/* Now read the same data via the read() syscall */
	lseek(fd, 0, SEEK_SET);
	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, sizeof(buf) - 1);
	printf("  read() got:  \"%s\" (%zd bytes)\n", buf, n);

	if (strcmp(mapped, buf) == 0)
		printf("  [PASS] mmap and read() see the same data.\n");
	else
		printf("  [FAIL] Data mismatch.\n");
	printf("\n");

	/* --- Test 4: Write via syscall, read via mmap --- */
	printf("--- Test 4: Write via write(), Read via mmap ---\n");
	ioctl(fd, MMAPDEV_CLEAR, NULL);  /* Clear buffer first */

	lseek(fd, 0, SEEK_SET);
	const char *msg = "Written via write() syscall!";
	write(fd, msg, strlen(msg) + 1);
	printf("  write():     \"%s\"\n", msg);
	printf("  mmap read:   \"%s\"\n", mapped);

	if (strcmp(msg, mapped) == 0)
		printf("  [PASS] write() and mmap see the same data.\n");
	else
		printf("  [FAIL] Data mismatch.\n");
	printf("\n");

	/* --- Test 5: Fill buffer with pattern via mmap --- */
	printf("--- Test 5: Pattern Fill via mmap ---\n");
	{
		size_t i;
		int errors = 0;

		/* Write a known pattern */
		for (i = 0; i < info.buffer_size; i++)
			mapped[i] = (char)(i & 0xFF);

		/* Verify the pattern */
		for (i = 0; i < info.buffer_size; i++) {
			if (mapped[i] != (char)(i & 0xFF))
				errors++;
		}

		printf("  Filled %lu bytes with pattern.\n", info.buffer_size);
		printf("  Verification: %d errors\n", errors);
		if (errors == 0)
			printf("  [PASS] Pattern verified.\n");
		else
			printf("  [FAIL] Pattern errors found.\n");
	}
	printf("\n");

	/* --- Test 6: Performance comparison --- */
	printf("--- Test 6: Performance (mmap vs syscall) ---\n");
	ioctl(fd, MMAPDEV_CLEAR, NULL);
	benchmark(fd, mapped, 4096);
	printf("\n");

	/* --- Cleanup --- */
	printf("--- Cleanup ---\n");
	if (munmap(mapped, info.buffer_size) < 0)
		perror("munmap");
	else
		printf("[OK] munmap'd successfully.\n");

	close(fd);
	printf("[OK] Device closed.\n");

	return EXIT_SUCCESS;
}
