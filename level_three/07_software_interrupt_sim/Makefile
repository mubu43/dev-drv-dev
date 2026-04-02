# Makefile for the software interrupt simulation driver
#
# Usage:
#   make              - Build the kernel module
#   make test_app     - Build user-space test programs
#   make clean        - Remove build artifacts
#   make load         - Insert with default 1s interval
#   make load_fast    - Insert with 200ms interval
#   make unload       - Remove the module
#   make monitor      - Live-watch events from the device

obj-m += irqsim.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

test_app:
	gcc -Wall -o test_irqsim test_irqsim.c
	gcc -Wall -o irq_monitor irq_monitor.c

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f test_irqsim irq_monitor

load:
	sudo insmod irqsim.ko
	@echo "Module loaded (1000ms interval). Device at /dev/irqsim"

load_fast:
	sudo insmod irqsim.ko irq_interval_ms=200
	@echo "Module loaded (200ms interval). Device at /dev/irqsim"

unload:
	sudo rmmod irqsim
	@echo "Module unloaded."

reload: unload load

monitor:
	@echo "Monitoring /dev/irqsim (Ctrl+C to stop)..."
	sudo cat /dev/irqsim

stats:
	@echo "=== IRQ Simulation Stats ==="
	@echo "  irq_count:     $$(cat /sys/class/irqsim_class/irqsim/irq_count)"
	@echo "  tasklet_count: $$(cat /sys/class/irqsim_class/irqsim/tasklet_count)"
	@echo "  work_count:    $$(cat /sys/class/irqsim_class/irqsim/work_count)"
	@echo "  interval_ms:   $$(cat /sys/class/irqsim_class/irqsim/interval)"
	@echo "  running:       $$(cat /sys/class/irqsim_class/irqsim/running)"

.PHONY: all test_app clean load load_fast unload reload monitor stats
