/*
 * test_mydev.c - Test program for the custom mydev PCI crypto device
 *
 * Exercises all driver features:
 *   1. Device identification
 *   2. Crypto key set/get
 *   3. MMIO-path encrypt/decrypt round-trip
 *   4. DMA-path encrypt
 *   5. Statistics tracking
 *   6. Sysfs interface
 *
 * Usage:
 *   sudo ./test_mydev          # Run all tests
 *   sudo ./test_mydev -v       # Verbose output
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <stdint.h>

#include "mydev_common.h"

#define DEVICE_PATH "/dev/mydev0"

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
	uint32_t id, version;

	printf("\n--- Test 1: Device Identification ---\n");

	if (ioctl(fd, MYDEV_IOCTL_GET_ID, &id) < 0) {
		TEST_FAIL("get_id", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (ioctl(fd, MYDEV_IOCTL_GET_VERSION, &version) < 0) {
		TEST_FAIL("get_version", "ioctl failed: %s", strerror(errno));
		return;
	}

	printf("  Device ID = 0x%08x (\"%c%c%c%c\")\n",
	       id,
	       (id >> 0) & 0xFF, (id >> 8) & 0xFF,
	       (id >> 16) & 0xFF, (id >> 24) & 0xFF);
	printf("  Version   = %d.%d\n",
	       (version >> 16) & 0xFFFF, version & 0xFFFF);

	if (id == MYDEV_ID_MAGIC)
		TEST_PASS("identification");
	else
		TEST_FAIL("identification", "expected 0x%08x", MYDEV_ID_MAGIC);
}

/* ===== Test 2: Crypto Key ===== */
static void test_crypto_key(int fd)
{
	uint32_t key_set = 0xDEADBEEF;
	uint32_t key_get = 0;

	printf("\n--- Test 2: Crypto Key Set/Get ---\n");

	if (ioctl(fd, MYDEV_IOCTL_SET_KEY, &key_set) < 0) {
		TEST_FAIL("set_key", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (ioctl(fd, MYDEV_IOCTL_GET_KEY, &key_get) < 0) {
		TEST_FAIL("get_key", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (verbose)
		printf("  Set key = 0x%08x, got key = 0x%08x\n",
		       key_set, key_get);

	if (key_set == key_get)
		TEST_PASS("crypto_key_roundtrip");
	else
		TEST_FAIL("crypto_key_roundtrip",
			  "set 0x%08x but got 0x%08x", key_set, key_get);
}

/* ===== Test 3: MMIO Encrypt/Decrypt Round-Trip ===== */
static void test_mmio_crypto(int fd)
{
	struct mydev_crypto_op enc_op, dec_op;
	const char *plaintext = "Hello, mydev crypto accelerator!";
	uint32_t key = 0x42424242;
	uint32_t len;

	printf("\n--- Test 3: MMIO Encrypt/Decrypt ---\n");

	len = strlen(plaintext) + 1;

	/* Set the key */
	if (ioctl(fd, MYDEV_IOCTL_SET_KEY, &key) < 0) {
		TEST_FAIL("encrypt_setup", "set_key failed: %s",
			  strerror(errno));
		return;
	}

	/* Encrypt */
	memset(&enc_op, 0, sizeof(enc_op));
	enc_op.length = len;
	memcpy(enc_op.data, plaintext, len);

	if (verbose)
		printf("  Plaintext:  \"%s\" (%u bytes)\n", plaintext, len);

	if (ioctl(fd, MYDEV_IOCTL_ENCRYPT, &enc_op) < 0) {
		TEST_FAIL("encrypt", "ioctl failed: %s", strerror(errno));
		return;
	}

	/* Verify ciphertext differs from plaintext */
	if (memcmp(enc_op.data, plaintext, len) == 0) {
		TEST_FAIL("encrypt", "ciphertext matches plaintext (no encryption?)");
		return;
	}

	if (verbose) {
		printf("  Encrypted:  ");
		for (uint32_t i = 0; i < len && i < 32; i++)
			printf("%02x ", enc_op.data[i]);
		printf("...\n");
	}

	printf("  Encryption: data changed from plaintext\n");

	/* Decrypt (same key, same operation — XOR is symmetric) */
	memset(&dec_op, 0, sizeof(dec_op));
	dec_op.length = len;
	memcpy(dec_op.data, enc_op.data, len);

	if (ioctl(fd, MYDEV_IOCTL_DECRYPT, &dec_op) < 0) {
		TEST_FAIL("decrypt", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (verbose)
		printf("  Decrypted:  \"%s\"\n", (char *)dec_op.data);

	if (memcmp(dec_op.data, plaintext, len) == 0) {
		printf("  Decryption: matches original plaintext\n");
		TEST_PASS("mmio_crypto_roundtrip");
	} else {
		TEST_FAIL("mmio_crypto_roundtrip",
			  "decrypted data doesn't match original");
	}
}

/* ===== Test 4: DMA Encrypt ===== */
static void test_dma_crypto(int fd)
{
	struct mydev_crypto_op mmio_op, dma_op;
	const char *plaintext = "DMA crypto test data for comparison!";
	uint32_t key = 0xCAFEBABE;
	uint32_t len;

	printf("\n--- Test 4: DMA Encrypt ---\n");

	len = strlen(plaintext) + 1;

	/* Set key */
	if (ioctl(fd, MYDEV_IOCTL_SET_KEY, &key) < 0) {
		TEST_FAIL("dma_setup", "set_key failed: %s", strerror(errno));
		return;
	}

	/* Encrypt via MMIO path (reference) */
	memset(&mmio_op, 0, sizeof(mmio_op));
	mmio_op.length = len;
	memcpy(mmio_op.data, plaintext, len);

	if (ioctl(fd, MYDEV_IOCTL_ENCRYPT, &mmio_op) < 0) {
		TEST_FAIL("dma_reference", "MMIO encrypt failed: %s",
			  strerror(errno));
		return;
	}

	/* Encrypt via DMA path */
	memset(&dma_op, 0, sizeof(dma_op));
	dma_op.length = len;
	memcpy(dma_op.data, plaintext, len);

	if (ioctl(fd, MYDEV_IOCTL_DMA_ENCRYPT, &dma_op) < 0) {
		TEST_FAIL("dma_encrypt", "DMA encrypt failed: %s",
			  strerror(errno));
		return;
	}

	/* Compare: MMIO result and DMA result should match */
	if (memcmp(mmio_op.data, dma_op.data, len) == 0) {
		printf("  MMIO encrypt == DMA encrypt (same ciphertext)\n");
		TEST_PASS("dma_crypto");
	} else {
		printf("  MMIO and DMA produced different results!\n");
		if (verbose) {
			printf("  MMIO: ");
			for (uint32_t i = 0; i < len && i < 16; i++)
				printf("%02x ", mmio_op.data[i]);
			printf("...\n");
			printf("  DMA:  ");
			for (uint32_t i = 0; i < len && i < 16; i++)
				printf("%02x ", dma_op.data[i]);
			printf("...\n");
		}
		TEST_FAIL("dma_crypto", "MMIO and DMA results differ");
	}
}

/* ===== Test 5: Status Register ===== */
static void test_status(int fd)
{
	uint32_t status;

	printf("\n--- Test 5: Status Register ---\n");

	if (ioctl(fd, MYDEV_IOCTL_GET_STATUS, &status) < 0) {
		TEST_FAIL("status", "ioctl failed: %s", strerror(errno));
		return;
	}

	printf("  Status = 0x%02x (busy=%d, error=%d, dma=%d)\n",
	       status,
	       !!(status & MYDEV_STATUS_BUSY),
	       !!(status & MYDEV_STATUS_ERROR),
	       !!(status & MYDEV_STATUS_DMA_ACTIVE));

	/* Device should be idle after operations complete */
	if (!(status & MYDEV_STATUS_BUSY))
		TEST_PASS("status_idle");
	else
		TEST_FAIL("status_idle", "device is still busy");
}

/* ===== Test 6: Statistics ===== */
static void test_statistics(int fd)
{
	struct mydev_stats stats;

	printf("\n--- Test 6: Statistics ---\n");

	if (ioctl(fd, MYDEV_IOCTL_GET_STATS, &stats) < 0) {
		TEST_FAIL("stats", "ioctl failed: %s", strerror(errno));
		return;
	}

	printf("  Bytes processed: %u\n", stats.bytes_processed);
	printf("  Operations:      %u\n", stats.op_count);
	printf("  IRQ count:       %u\n", stats.irq_count);

	if (stats.op_count > 0 && stats.irq_count > 0)
		TEST_PASS("statistics");
	else
		TEST_FAIL("statistics", "expected non-zero counters");

	/* Test reset */
	if (ioctl(fd, MYDEV_IOCTL_RESET_STATS) < 0) {
		TEST_FAIL("stats_reset", "ioctl failed: %s", strerror(errno));
		return;
	}

	if (ioctl(fd, MYDEV_IOCTL_GET_STATS, &stats) < 0) {
		TEST_FAIL("stats_after_reset", "ioctl failed: %s",
			  strerror(errno));
		return;
	}

	printf("  After reset: bytes=%u ops=%u irqs=%u\n",
	       stats.bytes_processed, stats.op_count, stats.irq_count);

	if (stats.bytes_processed == 0 && stats.op_count == 0)
		TEST_PASS("stats_reset");
	else
		TEST_FAIL("stats_reset", "counters not zeroed");
}

/* ===== Test 7: Sysfs Interface ===== */
static void test_sysfs(void)
{
	char buf[256];
	FILE *f;

	printf("\n--- Test 7: Sysfs Interface ---\n");

	const char *attrs[] = {
		"/sys/class/mydev_class/mydev0/identity",
		"/sys/class/mydev_class/mydev0/status",
		"/sys/class/mydev_class/mydev0/stats",
		"/sys/class/mydev_class/mydev0/crypto_key",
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

/* ===== Test 8: Multi-Block Encrypt ===== */
static void test_multiblock(int fd)
{
	struct mydev_crypto_op op;
	uint32_t key = 0x11223344;
	int pass = 1;

	printf("\n--- Test 8: Full-Buffer Encrypt/Decrypt ---\n");

	if (ioctl(fd, MYDEV_IOCTL_SET_KEY, &key) < 0) {
		TEST_FAIL("multiblock", "set_key failed: %s", strerror(errno));
		return;
	}

	/* Fill with a known pattern */
	memset(&op, 0, sizeof(op));
	op.length = MYDEV_DATA_BUF_SIZE;  /* Full 256 bytes */
	for (int i = 0; i < MYDEV_DATA_BUF_SIZE; i++)
		op.data[i] = (uint8_t)(i & 0xFF);

	uint8_t original[MYDEV_DATA_BUF_SIZE];
	memcpy(original, op.data, MYDEV_DATA_BUF_SIZE);

	/* Encrypt */
	if (ioctl(fd, MYDEV_IOCTL_ENCRYPT, &op) < 0) {
		TEST_FAIL("multiblock_encrypt", "ioctl failed: %s",
			  strerror(errno));
		return;
	}

	/* Verify it changed */
	if (memcmp(op.data, original, MYDEV_DATA_BUF_SIZE) == 0) {
		TEST_FAIL("multiblock_encrypt", "data unchanged after encrypt");
		return;
	}

	/* Decrypt */
	if (ioctl(fd, MYDEV_IOCTL_DECRYPT, &op) < 0) {
		TEST_FAIL("multiblock_decrypt", "ioctl failed: %s",
			  strerror(errno));
		return;
	}

	/* Verify it matches original */
	for (int i = 0; i < MYDEV_DATA_BUF_SIZE; i++) {
		if (op.data[i] != original[i]) {
			if (verbose)
				printf("  Mismatch at byte %d: got 0x%02x, "
				       "expected 0x%02x\n",
				       i, op.data[i], original[i]);
			pass = 0;
		}
	}

	if (pass) {
		printf("  256-byte encrypt/decrypt round-trip: OK\n");
		TEST_PASS("multiblock_roundtrip");
	} else {
		TEST_FAIL("multiblock_roundtrip",
			  "data mismatch after decrypt");
	}
}

/* ===== Main ===== */
int main(int argc, char *argv[])
{
	int fd;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-v") == 0 ||
		    strcmp(argv[i], "--verbose") == 0)
			verbose = 1;
		else if (strcmp(argv[i], "-h") == 0 ||
			 strcmp(argv[i], "--help") == 0) {
			printf("Usage: %s [-v|--verbose]\n", argv[0]);
			printf("  Tests the custom QEMU mydev PCI driver.\n");
			printf("  Requires: custom QEMU with -device mydev, "
			       "mydev_driver.ko loaded\n");
			return 0;
		}
	}

	printf("==========================================\n");
	printf("  Custom mydev PCI Device Driver Tests\n");
	printf("==========================================\n");

	/* Check PCI device */
	printf("\nChecking for mydev PCI device...\n");
	FILE *proc = popen("lspci -d 1234:beef 2>/dev/null", "r");
	if (proc) {
		char line[256];
		if (fgets(line, sizeof(line), proc)) {
			line[strcspn(line, "\n")] = '\0';
			printf("  Found: %s\n", line);
		} else {
			printf("  WARNING: mydev (1234:beef) not found!\n");
			printf("  Use custom QEMU build with: -device mydev\n");
		}
		pclose(proc);
	}

	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "\nERROR: Cannot open %s: %s\n",
			DEVICE_PATH, strerror(errno));
		if (errno == ENOENT)
			fprintf(stderr,
				"  Load the module: sudo insmod mydev_driver.ko\n");
		else if (errno == EACCES)
			fprintf(stderr, "  Run as root: sudo ./test_mydev\n");
		return 1;
	}

	test_identification(fd);
	test_crypto_key(fd);
	test_mmio_crypto(fd);
	test_dma_crypto(fd);
	test_status(fd);
	test_statistics(fd);
	test_sysfs();
	test_multiblock(fd);

	close(fd);

	printf("\n==========================================\n");
	printf("  Results: %d passed, %d failed\n",
	       tests_passed, tests_failed);
	printf("==========================================\n");

	return tests_failed > 0 ? 1 : 0;
}
