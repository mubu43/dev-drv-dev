# Makefile for the poll/select enabled driver
#
# Usage:
#   make              - Build the kernel module
#   make test_app     - Build all user-space test programs
#   make clean        - Remove build artifacts
#   make load         - Insert the module (no data simulation)
#   make load_sim     - Insert with simulated data every 500ms
#   make unload       - Remove the module

obj-m += polldev.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_poll test_poll.c
	gcc -Wall -o test_select test_select.c
	gcc -Wall -o test_epoll test_epoll.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_poll test_select test_epoll

load:
	sudo insmod polldev.ko
	@echo "Module loaded. Device at /dev/polldev"

load_sim:
	sudo insmod polldev.ko data_interval_ms=500
	@echo "Module loaded with simulated data every 500ms"

unload:
	sudo rmmod polldev
	@echo "Module unloaded."

reload: unload load

.PHONY: all test_app clean load load_sim unload reload
