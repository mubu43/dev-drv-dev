# Makefile for the /proc and /sys interface driver
#
# Usage:
#   make          - Build the kernel module
#   make test_app - Build the user-space test program
#   make clean    - Remove build artifacts
#   make load     - Insert the module
#   make unload   - Remove the module
#   make show     - Display all /proc and /sys entries

obj-m += procsysdev.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_procsysdev test_procsysdev.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_procsysdev

load:
	sudo insmod procsysdev.ko
	@echo "Module loaded."
	@echo "  Device:  /dev/procsysdev"
	@echo "  Proc:    /proc/procsysdev/"
	@echo "  Sysfs:   /sys/class/procsysdev_class/procsysdev/"

unload:
	sudo rmmod procsysdev
	@echo "Module unloaded."

reload: unload load

show:
	@echo "=== /proc/procsysdev/stats ==="
	@cat /proc/procsysdev/stats 2>/dev/null || echo "(not available)"
	@echo ""
	@echo "=== /proc/procsysdev/buffer ==="
	@cat /proc/procsysdev/buffer 2>/dev/null || echo "(not available)"
	@echo ""
	@echo "=== /proc/procsysdev/config ==="
	@cat /proc/procsysdev/config 2>/dev/null || echo "(not available)"
	@echo ""
	@echo "=== sysfs attributes ==="
	@for f in /sys/class/procsysdev_class/procsysdev/{buffer_size,data_len,mode,stats}; do \
		echo "  $$(basename $$f) = $$(cat $$f 2>/dev/null)"; \
	done

.PHONY: all test_app clean load unload reload show
