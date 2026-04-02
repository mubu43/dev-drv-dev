# Makefile for the circular buffer driver
#
# Usage:
#   make          - Build the kernel module
#   make test_app - Build the user-space test programs
#   make clean    - Remove build artifacts
#   make load     - Insert the module
#   make unload   - Remove the module

obj-m += circbuf.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_circbuf test_circbuf.c -lpthread
	gcc -Wall -o producer producer.c
	gcc -Wall -o consumer consumer.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_circbuf producer consumer

load:
	sudo insmod circbuf.ko
	@echo "Module loaded. Device at /dev/circbuf"

unload:
	sudo rmmod circbuf
	@echo "Module unloaded."

reload: unload load

.PHONY: all test_app clean load unload reload
