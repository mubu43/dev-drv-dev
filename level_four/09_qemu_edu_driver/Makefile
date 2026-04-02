# Makefile for the QEMU edu PCI device driver
#
# Usage:
#   make              - Build the kernel module
#   make test_app     - Build user-space test program
#   make clean        - Remove build artifacts
#   make load         - Insert the module
#   make unload       - Remove the module
#   make status       - Show device info via sysfs

obj-m += edu_driver.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_edu test_edu.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_edu

load:
	sudo insmod edu_driver.ko
	@echo "Module loaded. If edu device is present, /dev/edu0 should appear."
	@echo "Check: ls -la /dev/edu0"
	@echo "Check: sudo dmesg | tail -10"

unload:
	sudo rmmod edu_driver
	@echo "Module unloaded."

reload: unload load

status:
	@echo "=== PCI Device ==="
	@lspci -d 1234:11e8 -v 2>/dev/null || echo "edu PCI device not found (need QEMU with -device edu)"
	@echo ""
	@echo "=== Sysfs ==="
	@for f in /sys/class/edu_class/edu0/{identification,liveness,status,irq_count} 2>/dev/null; do \
		echo "  $$(basename $$f) = $$(cat $$f 2>/dev/null)"; \
	done || echo "  /dev/edu0 not available"

.PHONY: all test_app clean load unload reload status
