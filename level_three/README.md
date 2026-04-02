# Level 3: Interrupts + Hardware Simulation

This level bridges the gap between pure software drivers and real hardware interaction.
You'll learn the interrupt handling pipeline that every real driver uses, and build a
virtual network interface that integrates with the full Linux networking stack.

**Everything here runs in QEMU** (or any Linux VM) — no physical hardware needed.

## Projects

| #  | Project                              | Key Concepts                                        |
|----|--------------------------------------|-----------------------------------------------------|
| 07 | [Software Interrupt Sim](07_software_interrupt_sim/) | `hrtimer`, tasklets, workqueues, `kfifo`, atomics   |
| 08 | [Virtual Network Driver](08_virtual_network_driver/) | `net_device`, `sk_buff`, TX/RX, packet echo/monitor |

## Recommended Order

```
07_software_interrupt_sim    ← Learn the IRQ pipeline pattern first
        │
        ▼
08_virtual_network_driver    ← Apply it to real networking
```

## Why This Works Without Hardware

Both projects operate entirely within the Linux kernel's software layers:

- **Project 7** uses kernel timers (`hrtimer`) to simulate hardware interrupts.
  The timer fires in the same context as a real IRQ handler, so you learn the
  exact same patterns: top-half → tasklet → workqueue.

- **Project 8** creates a software network interface. The kernel's networking
  stack doesn't care whether the `net_device` is backed by real hardware or
  not — it calls the same driver callbacks either way.

These are not simplified substitutes — they're the real kernel APIs used by
actual device drivers.

## Prerequisites

Same as previous levels:

```bash
# Debian/Ubuntu
sudo apt install linux-headers-$(uname -r) build-essential

# Also useful for network testing:
sudo apt install iproute2 iputils-ping tcpdump
```

## QEMU Setup (If Using a VM)

If you're developing inside a QEMU VM, just make sure the guest has kernel
headers installed:

```bash
# Inside the QEMU guest:
sudo apt install linux-headers-$(uname -r) build-essential

# Transfer your source code in, or use a shared directory:
# (QEMU host side):  -virtfs local,path=./Dev-Drv,mount_tag=devdrv,security_model=mapped
# (Guest side):      mount -t 9p -o trans=virtio devdrv /mnt/devdrv
```

The kernel modules built inside the guest run natively on the guest kernel.
No special QEMU configuration is needed.

## Quick Reference

```bash
# Project 7: IRQ Simulation
sudo insmod irqsim.ko irq_interval_ms=500   # Fast interrupts
sudo cat /dev/irqsim                          # Watch events
echo "fire" | sudo tee /dev/irqsim           # Manual trigger
make stats                                    # View counters
echo 0 | sudo tee /sys/class/irqsim_class/irqsim/running  # Stop timer

# Project 8: Virtual NIC
sudo insmod vnic.ko default_mode=1            # Echo mode
sudo ip addr add 10.0.99.1/24 dev vnic0       # Assign IP
sudo ip link set vnic0 up                      # Bring up
ping -c 3 10.0.99.1                            # Ping yourself!
echo monitor | sudo tee /sys/class/net/vnic0/vnic_mode  # Switch mode
sudo tcpdump -i vnic0 -n                       # Watch packets
```

## What's Next?

After completing Level 3, move on to **Level 4: QEMU-Based Real Device Emulation**:
- Writing a driver for QEMU's `edu` educational PCI device
- PCI probing, BAR mapping, MMIO register access
- Building your own QEMU virtual device from scratch
