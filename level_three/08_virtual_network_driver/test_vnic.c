/*
 * test_vnic.c - Test program for the virtual network driver
 *
 * Tests:
 *   1. Verify interface exists and is manageable
 *   2. Assign IP address and bring up
 *   3. Test echo mode with ping
 *   4. Test mode switching via sysfs
 *   5. Check statistics
 *
 * Build:  gcc -Wall -o test_vnic test_vnic.c
 * Run:    sudo ./test_vnic
 *
 * Note: Uses system() calls for network commands.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define IFACE     "vnic0"
#define SYSFS_DIR "/sys/class/net/" IFACE

static int run_cmd(const char *cmd)
{
	printf("  $ %s\n", cmd);
	return system(cmd);
}

static void cat_sysfs(const char *attr)
{
	char path[256];
	char buf[256];
	int fd;
	ssize_t n;

	snprintf(path, sizeof(path), "%s/%s", SYSFS_DIR, attr);
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		printf("  %s: (not available)\n", attr);
		return;
	}
	memset(buf, 0, sizeof(buf));
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n > 0)
		printf("  %s = %s", attr, buf);
}

static int write_sysfs(const char *attr, const char *val)
{
	char path[256];
	int fd;
	ssize_t n;

	snprintf(path, sizeof(path), "%s/%s", SYSFS_DIR, attr);
	fd = open(path, O_WRONLY);
	if (fd < 0) {
		printf("  [ERROR] Can't write %s: %s\n", attr, strerror(errno));
		return -1;
	}
	n = write(fd, val, strlen(val));
	close(fd);
	return n > 0 ? 0 : -1;
}

int main(void)
{
	printf("=== Virtual Network Driver Test ===\n\n");

	/* --- Test 1: Check interface exists --- */
	printf("--- Test 1: Verify Interface Exists ---\n");
	if (run_cmd("ip link show " IFACE " > /dev/null 2>&1") != 0) {
		printf("  [FAIL] Interface %s not found.\n", IFACE);
		printf("  Load the module first: sudo insmod vnic.ko\n");
		return EXIT_FAILURE;
	}
	printf("  [OK] Interface %s exists.\n\n", IFACE);

	/* --- Test 2: Show initial state --- */
	printf("--- Test 2: Initial State ---\n");
	cat_sysfs("vnic_mode");
	cat_sysfs("address");
	cat_sysfs("mtu");
	printf("\n");

	/* --- Test 3: Assign IP and bring up --- */
	printf("--- Test 3: Configure Interface ---\n");
	run_cmd("ip addr flush dev " IFACE " 2>/dev/null");
	run_cmd("ip addr add 10.0.99.1/24 dev " IFACE);
	run_cmd("ip link set " IFACE " up");
	printf("\n");

	run_cmd("ip addr show " IFACE);
	printf("\n");

	/* --- Test 4: Test blackhole mode (default) --- */
	printf("--- Test 4: Blackhole Mode (packets silently dropped) ---\n");
	write_sysfs("vnic_mode", "blackhole");
	cat_sysfs("vnic_mode");
	printf("  Sending 2 pings (should fail — packets are dropped)...\n");
	run_cmd("ping -c 2 -W 1 10.0.99.2 2>&1 | tail -3");
	printf("\n");

	/* --- Test 5: Test monitor mode (logs packets) --- */
	printf("--- Test 5: Monitor Mode (logs packet info) ---\n");
	write_sysfs("vnic_mode", "monitor");
	cat_sysfs("vnic_mode");
	printf("  Sending 2 pings (check dmesg for packet logs)...\n");
	run_cmd("ping -c 2 -W 1 10.0.99.2 2>&1 | tail -3");
	printf("  Kernel log:\n");
	run_cmd("dmesg | grep 'vnic:' | tail -4");
	printf("\n");

	/* --- Test 6: Test echo mode (responds to pings!) --- */
	printf("--- Test 6: Echo Mode (responds to pings) ---\n");
	write_sysfs("vnic_mode", "echo");
	cat_sysfs("vnic_mode");
	printf("  Sending 3 pings to self (should succeed in echo mode)...\n");
	run_cmd("ping -c 3 -W 1 10.0.99.1 2>&1 | tail -5");
	printf("\n");

	/* --- Test 7: Statistics --- */
	printf("--- Test 7: Interface Statistics ---\n");
	run_cmd("ip -s link show " IFACE " 2>&1 | head -8");
	printf("\n  Custom stats:\n");
	cat_sysfs("vnic_stats");
	printf("\n");

	/* --- Test 8: MTU change --- */
	printf("--- Test 8: Change MTU ---\n");
	run_cmd("ip link set " IFACE " mtu 9000");
	cat_sysfs("mtu");
	run_cmd("ip link set " IFACE " mtu 1500");
	cat_sysfs("mtu");
	printf("\n");

	/* --- Test 9: MAC address change --- */
	printf("--- Test 9: Change MAC Address ---\n");
	run_cmd("ip link set " IFACE " down");
	run_cmd("ip link set " IFACE " address 02:de:ad:be:ef:01");
	run_cmd("ip link set " IFACE " up");
	cat_sysfs("address");
	printf("\n");

	/* --- Cleanup --- */
	printf("--- Cleanup ---\n");
	run_cmd("ip link set " IFACE " down");
	printf("[OK] Interface brought down.\n\n");

	printf("[OK] All tests completed.\n");
	printf("\nUseful commands:\n");
	printf("  make status      - Show interface info\n");
	printf("  make load_echo   - Load in echo mode\n");
	printf("  sudo dmesg -w    - Watch kernel log\n");
	return EXIT_SUCCESS;
}
