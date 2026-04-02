# Makefile for the memory-mapped device driver
#
# Usage:
#   make          - Build the kernel module
#   make test_app - Build the user-space test program
#   make clean    - Remove build artifacts
#   make load     - Insert the module
#   make unload   - Remove the module

obj-m += mmapdev.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_mmapdev test_mmapdev.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_mmapdev

load:
	sudo insmod mmapdev.ko
	@echo "Module loaded. Device at /dev/mmapdev"

unload:
	sudo rmmod mmapdev
	@echo "Module unloaded."

reload: unload load

.PHONY: all test_app clean load unload reload
