# Makefile for the IOCTL control driver
#
# Usage:
#   make          - Build the kernel module
#   make test_app - Build the user-space test program
#   make clean    - Remove build artifacts
#   make load     - Insert the module
#   make unload   - Remove the module

obj-m += ioctldev.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_ioctldev test_ioctldev.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_ioctldev

load:
	sudo insmod ioctldev.ko
	@echo "Module loaded. Device at /dev/ioctldev"

unload:
	sudo rmmod ioctldev
	@echo "Module unloaded."

reload: unload load

.PHONY: all test_app clean load unload reload
