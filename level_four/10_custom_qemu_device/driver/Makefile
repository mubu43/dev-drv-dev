# Makefile for the mydev custom PCI device driver
#
# Usage:
#   make              - Build the kernel module
#   make test_app     - Build user-space test program
#   make clean        - Remove build artifacts
#   make load         - Insert the module
#   make unload       - Remove the module
#   make status       - Show device info via sysfs

obj-m += mydev_driver.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_mydev test_mydev.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_mydev

load:
	sudo insmod mydev_driver.ko
	@echo "Module loaded. Check: ls -la /dev/mydev0"
	@echo "Check: sudo dmesg | tail -10"

unload:
	sudo rmmod mydev_driver
	@echo "Module unloaded."

reload: unload load

status:
	@echo "=== PCI Device ==="
	@lspci -d 1234:beef -v 2>/dev/null || echo "mydev PCI device not found (need custom QEMU with -device mydev)"
	@echo ""
	@echo "=== Sysfs ==="
	@for f in /sys/class/mydev_class/mydev0/{identity,status,stats,crypto_key} 2>/dev/null; do \
		echo "  $$(basename $$f) = $$(cat $$f 2>/dev/null)"; \
	done || echo "  /dev/mydev0 not available"

.PHONY: all test_app clean load unload reload status
