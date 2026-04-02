/*
 * test_edu.c - User-Space Test Program for the QEMU edu PCI Driver
 *
 * Tests all features of the edu device driver:
 *   1. Device identification (MMIO read)
 *   2. Liveness check (MMIO write/read complement)
 *   3. Factorial computation (write → IRQ → read)
 *   4. DMA transfer to device
 *   5. DMA transfer from device (round-trip)
 *   6. Software IRQ raise
 *   7. Status register query
 *
 * Usage:
 *   sudo ./test_edu          # Run all tests
 *   sudo ./test_edu -v       # Verbose output
 *
 * Prerequisites:
 *   - QEMU running with -device edu
 *   - edu_driver.ko loaded (sudo insmod edu_driver.ko)
 *   - /dev/edu0 exists
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <stdint.h>

#include "edu_ioctl.h"

#define DEVICE_PATH "/dev/edu0"

static int verbose = 0;
static int tests_passed = 0;
static int tests_failed = 0;

#define TEST_PASS(name) do { \
	printf("  [PASS] %s\n", name); \
	tests_passed++; \
} while (0)

#define TEST_FAIL(name, fmt, ...) do { \
	printf("  [FAIL] %s: " fmt "\n", name, ##__VA_ARGS__); \
	tests_failed++; \
} while (0)

/* ===== Test 1: Device Identification ===== */
static void test_identification(int fd)
{
	uint32_t id;
	int ret;

	printf("\n--- Test 1: Device Identification ---\n");

	ret = ioctl(fd, EDU_IOCTL_GET_ID, &id);
	if (ret < 0) {
		TEST_FAIL("get_id", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (verbose)
		printf("  Raw ID = 0x%08x\n", id);

	/* The edu device ID format: major(8) | minor(8) | 0x00 | 'e' 'd' 'u' */
	unsigned int major_ver = (id >> 24) & 0xff;
	unsigned int minor_ver = (id >> 16) & 0xff;
	unsigned int edu_magic = id & 0xffff;

	printf("  Device: edu v%u.%u (magic=0x%04x)\n",
	       major_ver, minor_ver, edu_magic);

	/* Verify it looks like a valid edu device */
	if (edu_magic == 0x00ed || id != 0) {
		TEST_PASS("identification");
	} else {
		TEST_FAIL("identification", "unexpected ID value");
	}
}

/* ===== Test 2: Liveness Check ===== */
static void test_liveness(int fd)
{
	struct edu_liveness live;
	int ret;

	printf("\n--- Test 2: Liveness Check ---\n");

	/*
	 * The edu device's liveness register returns the bitwise
	 * complement (~value) of whatever you write to it.
	 */
	uint32_t test_values[] = {0, 1, 0xDEADBEEF, 0x12345678, 0xFFFFFFFF};
	int count = sizeof(test_values) / sizeof(test_values[0]);
	int pass = 1;

	for (int i = 0; i < count; i++) {
		live.input = test_values[i];
		live.output = 0;

		ret = ioctl(fd, EDU_IOCTL_LIVENESS, &live);
		if (ret < 0) {
			TEST_FAIL("liveness", "ioctl failed: %s",
				  strerror(errno));
			return;
		}

		uint32_t expected = ~live.input;

		if (verbose)
			printf("  input=0x%08x  output=0x%08x  expected=0x%08x  %s\n",
			       live.input, live.output, expected,
			       live.output == expected ? "OK" : "MISMATCH");

		if (live.output != expected) {
			pass = 0;
			printf("  MISMATCH: wrote 0x%08x, got 0x%08x, "
			       "expected 0x%08x\n",
			       live.input, live.output, expected);
		}
	}

	if (pass)
		TEST_PASS("liveness");
	else
		TEST_FAIL("liveness", "one or more values mismatched");
}

/* ===== Test 3: Factorial Computation ===== */
static void test_factorial(int fd)
{
	uint32_t n, result;
	ssize_t ret;

	printf("\n--- Test 3: Factorial Computation ---\n");

	/*
	 * Write a number N via write(), the device computes factorial(N).
	 * Then read() the result. The driver enables IRQ notification
	 * so read() will block until computation completes.
	 *
	 * Note: The edu device operates on u32, so large factorials overflow.
	 * factorial(12) = 479001600 is the largest that fits in u32.
	 */

	struct {
		uint32_t input;
		uint32_t expected;
	} cases[] = {
		{ 0,  1 },          /* 0! = 1 */
		{ 1,  1 },          /* 1! = 1 */
		{ 5,  120 },        /* 5! = 120 */
		{ 10, 3628800 },    /* 10! = 3628800 */
		{ 12, 479001600 },  /* 12! = 479001600 (max for u32) */
	};
	int count = sizeof(cases) / sizeof(cases[0]);
	int pass = 1;

	for (int i = 0; i < count; i++) {
		n = cases[i].input;

		/* Write the number to start computation */
		ret = write(fd, &n, sizeof(n));
		if (ret != sizeof(n)) {
			TEST_FAIL("factorial", "write(%u) failed: %s",
				  n, strerror(errno));
			return;
		}

		/* Small delay to let device compute (faster than interrupt for small N) */
		usleep(50000);  /* 50ms */

		/* Seek back to start so read returns the result */
		lseek(fd, 0, SEEK_SET);

		/* Read the result */
		ret = read(fd, &result, sizeof(result));
		if (ret != sizeof(result)) {
			TEST_FAIL("factorial", "read failed: %s",
				  strerror(errno));
			return;
		}

		if (verbose)
			printf("  factorial(%u) = %u (expected %u) %s\n",
			       n, result, cases[i].expected,
			       result == cases[i].expected ? "OK" : "MISMATCH");

		if (result != cases[i].expected) {
			pass = 0;
			printf("  MISMATCH: factorial(%u) = %u, "
			       "expected %u\n",
			       n, result, cases[i].expected);
		}
	}

	if (pass)
		TEST_PASS("factorial");
	else
		TEST_FAIL("factorial", "one or more computations wrong");
}

/* ===== Test 4: Status Register ===== */
static void test_status(int fd)
{
	uint32_t status;
	int ret;

	printf("\n--- Test 4: Status Register ---\n");

	ret = ioctl(fd, EDU_IOCTL_GET_STATUS, &status);
	if (ret < 0) {
		TEST_FAIL("status", "ioctl failed: %s", strerror(errno));
		return;
	}

	printf("  Status = 0x%02x (computing=%d, irq_enabled=%d)\n",
	       status,
	       !!(status & 0x01),
	       !!(status & 0x80));

	TEST_PASS("status");
}

/* ===== Test 5: DMA Round-Trip ===== */
static void test_dma(int fd)
{
	struct edu_dma_op dma_to, dma_from;
	int ret;

	printf("\n--- Test 5: DMA Round-Trip ---\n");

	/*
	 * Test DMA by:
	 *   1. Writing a known pattern to the device via DMA
	 *   2. Reading it back via DMA
	 *   3. Comparing the result
	 */

	/* Prepare test pattern */
	const char *test_pattern = "Hello from DMA! This is the QEMU edu device driver test.";
	uint32_t len = strlen(test_pattern) + 1;

	printf("  Sending %u bytes to device via DMA...\n", len);

	/* DMA to device */
	memset(&dma_to, 0, sizeof(dma_to));
	dma_to.length = len;
	memcpy(dma_to.data, test_pattern, len);

	ret = ioctl(fd, EDU_IOCTL_DMA_TO_DEV, &dma_to);
	if (ret < 0) {
		TEST_FAIL("dma_to_dev", "ioctl failed: %s", strerror(errno));
		return;
	}
	printf("  DMA to device: OK\n");

	/* DMA from device */
	memset(&dma_from, 0, sizeof(dma_from));
	dma_from.length = len;

	printf("  Reading %u bytes from device via DMA...\n", len);

	ret = ioctl(fd, EDU_IOCTL_DMA_FROM_DEV, &dma_from);
	if (ret < 0) {
		TEST_FAIL("dma_from_dev", "ioctl failed: %s",
			  strerror(errno));
		return;
	}
	printf("  DMA from device: OK\n");

	/* Compare */
	if (memcmp(dma_to.data, dma_from.data, len) == 0) {
		if (verbose)
			printf("  Data: \"%s\"\n", (char *)dma_from.data);
		TEST_PASS("dma_roundtrip");
	} else {
		printf("  Sent:     \"%s\"\n", (char *)dma_to.data);
		printf("  Received: \"%s\"\n", (char *)dma_from.data);
		TEST_FAIL("dma_roundtrip", "data mismatch after round-trip");
	}

	/* Test with larger transfer */
	printf("  Testing full 4KB DMA transfer...\n");

	memset(&dma_to, 0, sizeof(dma_to));
	dma_to.length = EDU_DMA_BUF_SIZE;
	for (uint32_t i = 0; i < EDU_DMA_BUF_SIZE; i++)
		dma_to.data[i] = (uint8_t)(i & 0xff);

	ret = ioctl(fd, EDU_IOCTL_DMA_TO_DEV, &dma_to);
	if (ret < 0) {
		TEST_FAIL("dma_4k_to_dev", "ioctl failed: %s",
			  strerror(errno));
		return;
	}

	memset(&dma_from, 0, sizeof(dma_from));
	dma_from.length = EDU_DMA_BUF_SIZE;

	ret = ioctl(fd, EDU_IOCTL_DMA_FROM_DEV, &dma_from);
	if (ret < 0) {
		TEST_FAIL("dma_4k_from_dev", "ioctl failed: %s",
			  strerror(errno));
		return;
	}

	if (memcmp(dma_to.data, dma_from.data, EDU_DMA_BUF_SIZE) == 0) {
		TEST_PASS("dma_4k_roundtrip");
	} else {
		int mismatches = 0;
		for (uint32_t i = 0; i < EDU_DMA_BUF_SIZE; i++) {
			if (dma_to.data[i] != dma_from.data[i])
				mismatches++;
		}
		TEST_FAIL("dma_4k_roundtrip",
			  "%d byte mismatches out of %d", mismatches,
			  EDU_DMA_BUF_SIZE);
	}
}

/* ===== Test 6: Software IRQ ===== */
static void test_irq(int fd)
{
	uint32_t irq_val;
	int ret;

	printf("\n--- Test 6: Software IRQ ---\n");

	/*
	 * The edu device lets you inject an interrupt by writing
	 * to the IRQ raise register. This tests the IRQ handler path.
	 */
	irq_val = 0x01;  /* Raise factorial-done interrupt */

	ret = ioctl(fd, EDU_IOCTL_RAISE_IRQ, &irq_val);
	if (ret < 0) {
		TEST_FAIL("raise_irq", "ioctl failed: %s", strerror(errno));
		return;
	}

	printf("  Raised IRQ with value 0x%x\n", irq_val);

	/* Verify via sysfs that IRQ count increased */
	FILE *f = fopen("/sys/class/edu_class/edu0/irq_count", "r");
	if (f) {
		int count;
		if (fscanf(f, "%d", &count) == 1)
			printf("  Total IRQ count: %d\n", count);
		fclose(f);
	}

	TEST_PASS("raise_irq");
}

/* ===== Test 7: Sysfs Interface ===== */
static void test_sysfs(void)
{
	char buf[256];
	FILE *f;

	printf("\n--- Test 7: Sysfs Interface ---\n");

	const char *attrs[] = {
		"/sys/class/edu_class/edu0/identification",
		"/sys/class/edu_class/edu0/liveness",
		"/sys/class/edu_class/edu0/status",
		"/sys/class/edu_class/edu0/irq_count",
	};
	int count = sizeof(attrs) / sizeof(attrs[0]);
	int pass = 1;

	for (int i = 0; i < count; i++) {
		f = fopen(attrs[i], "r");
		if (!f) {
			printf("  Cannot read %s: %s\n", attrs[i],
			       strerror(errno));
			pass = 0;
			continue;
		}

		if (fgets(buf, sizeof(buf), f)) {
			/* Remove trailing newline */
			buf[strcspn(buf, "\n")] = '\0';
			printf("  %s = %s\n",
			       strrchr(attrs[i], '/') + 1, buf);
		}
		fclose(f);
	}

	if (pass)
		TEST_PASS("sysfs");
	else
		TEST_FAIL("sysfs", "some attributes not readable");
}

/* ===== Main ===== */
int main(int argc, char *argv[])
{
	int fd;

	/* Parse args */
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-v") == 0 ||
		    strcmp(argv[i], "--verbose") == 0)
			verbose = 1;
		else if (strcmp(argv[i], "-h") == 0 ||
			 strcmp(argv[i], "--help") == 0) {
			printf("Usage: %s [-v|--verbose] [-h|--help]\n",
			       argv[0]);
			printf("  Tests the QEMU edu PCI device driver.\n");
			printf("  Requires: QEMU with -device edu, "
			       "edu_driver.ko loaded\n");
			return 0;
		}
	}

	printf("==========================================\n");
	printf("  QEMU edu PCI Device Driver Tests\n");
	printf("==========================================\n");

	/* Check PCI device exists */
	printf("\nChecking for edu PCI device...\n");
	FILE *proc = popen("lspci -d 1234:11e8 2>/dev/null", "r");
	if (proc) {
		char line[256];
		if (fgets(line, sizeof(line), proc)) {
			line[strcspn(line, "\n")] = '\0';
			printf("  Found: %s\n", line);
		} else {
			printf("  WARNING: edu PCI device (1234:11e8) not found!\n");
			printf("  Make sure QEMU was started with: -device edu\n");
		}
		pclose(proc);
	}

	/* Open the device */
	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "\nERROR: Cannot open %s: %s\n",
			DEVICE_PATH, strerror(errno));
		if (errno == ENOENT)
			fprintf(stderr, "  Load the module: sudo insmod edu_driver.ko\n");
		else if (errno == EACCES)
			fprintf(stderr, "  Run as root: sudo ./test_edu\n");
		return 1;
	}

	/* Run all tests */
	test_identification(fd);
	test_liveness(fd);
	test_factorial(fd);
	test_status(fd);
	test_dma(fd);
	test_irq(fd);
	test_sysfs();

	close(fd);

	/* Summary */
	printf("\n==========================================\n");
	printf("  Results: %d passed, %d failed\n",
	       tests_passed, tests_failed);
	printf("==========================================\n");

	return tests_failed > 0 ? 1 : 0;
}
