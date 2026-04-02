# Makefile for the simple character device driver
#
# Usage:
#   make          - Build the kernel module
#   make clean    - Remove build artifacts
#   make load     - Insert the module into the kernel
#   make unload   - Remove the module from the kernel
#   make test     - Quick read/write test via shell commands
#   make reload   - Unload then reload the module

obj-m += mydev.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

load:
	sudo insmod mydev.ko
	@echo "Module loaded. Device should be at /dev/mydev"

unload:
	sudo rmmod mydev
	@echo "Module unloaded."

reload: unload load

test:
	@echo "=== Writing to /dev/mydev ==="
	echo "Hello from user space!" | sudo tee /dev/mydev
	@echo ""
	@echo "=== Reading from /dev/mydev ==="
	sudo cat /dev/mydev
	@echo ""
	@echo "=== Check kernel log ==="
	sudo dmesg | tail -10

.PHONY: all clean load unload reload test
