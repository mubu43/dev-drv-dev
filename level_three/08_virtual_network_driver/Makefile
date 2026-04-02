# Makefile for the virtual network driver
#
# Usage:
#   make              - Build the kernel module
#   make test_app     - Build the test program
#   make clean        - Remove build artifacts
#   make load         - Insert with blackhole mode (default)
#   make load_echo    - Insert with echo mode (responds to pings)
#   make load_monitor - Insert with monitor mode (logs packets)
#   make unload       - Remove the module
#   make status       - Show interface info

obj-m += vnic.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_vnic test_vnic.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_vnic

load:
	sudo insmod vnic.ko
	@echo "Module loaded (blackhole mode). Interface: vnic0"

load_echo:
	sudo insmod vnic.ko default_mode=1
	@echo "Module loaded (echo mode). Interface: vnic0"

load_monitor:
	sudo insmod vnic.ko default_mode=2
	@echo "Module loaded (monitor mode). Interface: vnic0"

unload:
	-sudo ip link set vnic0 down 2>/dev/null
	sudo rmmod vnic
	@echo "Module unloaded."

reload: unload load

status:
	@echo "=== Interface Status ==="
	@ip link show vnic0 2>/dev/null || echo "vnic0 not found"
	@echo ""
	@echo "=== IP Address ==="
	@ip addr show vnic0 2>/dev/null || echo "vnic0 not found"
	@echo ""
	@echo "=== Statistics ==="
	@ip -s link show vnic0 2>/dev/null || echo "vnic0 not found"
	@echo ""
	@echo "=== Mode ==="
	@cat /sys/class/net/vnic0/vnic_mode 2>/dev/null || echo "not available"

setup:
	sudo ip addr add 10.0.99.1/24 dev vnic0
	sudo ip link set vnic0 up
	@echo "vnic0 is up with IP 10.0.99.1/24"

.PHONY: all test_app clean load load_echo load_monitor unload reload status setup
