/*
 * test_procsysdev.c - Test program for the /proc and /sys interface driver
 *
 * Tests all three interfaces:
 *   1. Character device (/dev/procsysdev)
 *   2. Proc filesystem (/proc/procsysdev/*)
 *   3. Sysfs attributes (/sys/class/procsysdev_class/procsysdev/*)
 *
 * Build:  gcc -Wall -o test_procsysdev test_procsysdev.c
 * Run:    sudo ./test_procsysdev
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define DEV_PATH   "/dev/procsysdev"
#define PROC_DIR   "/proc/procsysdev"
#define SYSFS_DIR  "/sys/class/procsysdev_class/procsysdev"

/* Helper: read and print a file's contents */
static void cat_file(const char *path, const char *label)
{
	char buf[1024];
	int fd;
	ssize_t n;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		printf("  [ERROR] Cannot open %s: %s\n", path, strerror(errno));
		return;
	}

	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);

	if (n > 0)
		printf("  %s:\n%s", label, buf);
	else
		printf("  %s: (empty)\n", label);
}

/* Helper: write a string to a file */
static int write_file(const char *path, const char *data)
{
	int fd;
	ssize_t n;

	fd = open(path, O_WRONLY);
	if (fd < 0) {
		printf("  [ERROR] Cannot open %s for writing: %s\n",
		       path, strerror(errno));
		return -1;
	}

	n = write(fd, data, strlen(data));
	close(fd);

	if (n < 0) {
		printf("  [ERROR] Write failed: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

int main(void)
{
	int fd;
	ssize_t n;

	printf("=== /proc and /sys Interface Driver Test ===\n\n");

	/* --- Test 1: Write to the device --- */
	printf("--- Test 1: Write to /dev/procsysdev ---\n");
	fd = open(DEV_PATH, O_RDWR);
	if (fd < 0) {
		perror("open " DEV_PATH);
		return EXIT_FAILURE;
	}

	const char *msg = "Hello from user space! Testing proc and sysfs.";
	n = write(fd, msg, strlen(msg));
	printf("  Wrote %zd bytes to %s\n\n", n, DEV_PATH);
	close(fd);

	/* --- Test 2: Read /proc entries --- */
	printf("--- Test 2: Read /proc entries ---\n\n");

	cat_file(PROC_DIR "/stats", "/proc/procsysdev/stats");
	printf("\n");
	cat_file(PROC_DIR "/buffer", "/proc/procsysdev/buffer");
	printf("\n");
	cat_file(PROC_DIR "/config", "/proc/procsysdev/config");
	printf("\n");

	/* --- Test 3: Read sysfs attributes --- */
	printf("--- Test 3: Read sysfs attributes ---\n");
	cat_file(SYSFS_DIR "/buffer_size", "buffer_size");
	cat_file(SYSFS_DIR "/data_len", "data_len");
	cat_file(SYSFS_DIR "/mode", "mode");
	cat_file(SYSFS_DIR "/stats", "stats");
	printf("\n");

	/* --- Test 4: Change mode via sysfs --- */
	printf("--- Test 4: Set mode=readonly via sysfs ---\n");
	if (write_file(SYSFS_DIR "/mode", "readonly") == 0) {
		printf("  Mode set to readonly.\n");
		cat_file(SYSFS_DIR "/mode", "mode (verify)");

		/* Try to write — should fail */
		fd = open(DEV_PATH, O_RDWR);
		if (fd >= 0) {
			n = write(fd, "blocked?", 8);
			if (n < 0)
				printf("  Write rejected as expected (errno=%d)\n",
				       errno);
			else
				printf("  [UNEXPECTED] Write succeeded\n");
			close(fd);
		}

		/* Restore normal mode */
		write_file(SYSFS_DIR "/mode", "normal");
		printf("  Mode restored to normal.\n");
	}
	printf("\n");

	/* --- Test 5: Change mode via /proc --- */
	printf("--- Test 5: Set mode via /proc config ---\n");
	if (write_file(PROC_DIR "/config", "mode=readonly") == 0) {
		printf("  Mode set to readonly via /proc.\n");
		cat_file(PROC_DIR "/config", "config (verify)");

		/* Restore */
		write_file(PROC_DIR "/config", "mode=normal");
		printf("  Mode restored to normal.\n");
	}
	printf("\n");

	/* --- Test 6: Clear buffer via sysfs --- */
	printf("--- Test 6: Clear buffer via sysfs ---\n");
	cat_file(SYSFS_DIR "/data_len", "data_len (before clear)");
	write_file(SYSFS_DIR "/clear", "1");
	cat_file(SYSFS_DIR "/data_len", "data_len (after clear)");
	printf("\n");

	/* --- Test 7: Clear buffer via /proc --- */
	printf("--- Test 7: Write, then clear via /proc ---\n");
	fd = open(DEV_PATH, O_RDWR);
	if (fd >= 0) {
		write(fd, "Some data to clear", 18);
		close(fd);
	}
	cat_file(SYSFS_DIR "/data_len", "data_len (after write)");
	write_file(PROC_DIR "/config", "clear");
	cat_file(SYSFS_DIR "/data_len", "data_len (after /proc clear)");
	printf("\n");

	/* --- Test 8: Final stats --- */
	printf("--- Test 8: Final Statistics ---\n");
	cat_file(PROC_DIR "/stats", "Final stats");

	printf("\n[OK] All tests completed.\n");
	return EXIT_SUCCESS;
}
