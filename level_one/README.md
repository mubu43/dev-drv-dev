# Level 1: Kernel Basics + Character Drivers

This level covers the foundational concepts of Linux device driver development.
By the end, you'll be comfortable with character devices, kernel-user data transfer,
control-plane operations, ring buffers, and blocking I/O.

## Projects

| #  | Project                        | Key Concepts                                      |
|----|--------------------------------|---------------------------------------------------|
| 01 | [Simple Character Device](01_simple_char_device/)   | `cdev`, `file_operations`, `copy_to/from_user`    |
| 02 | [IOCTL Control Driver](02_ioctl_control_driver/)    | `ioctl()`, `_IOW`/`_IOR`, device modes, stats     |
| 03 | [Circular Buffer Driver](03_circular_buffer_driver/) | Ring buffer, wait queues, blocking I/O, `kzalloc`  |

## Recommended Order

Work through the projects **in order** — each one builds on concepts from the previous:

```
01_simple_char_device       ← Start here. The "hello world" of drivers.
        │
        ▼
02_ioctl_control_driver     ← Adds a control interface on top of read/write.
        │
        ▼
03_circular_buffer_driver   ← Introduces real concurrency and blocking I/O.
```

## Prerequisites

All projects require:

1. **Linux system** (native or VM — a VM is recommended for safety)
2. **Kernel headers** for your running kernel
3. **Build tools** (gcc, make)

```bash
# Debian/Ubuntu
sudo apt install linux-headers-$(uname -r) build-essential

# Fedora
sudo dnf install kernel-devel kernel-headers gcc make

# Arch
sudo pacman -S linux-headers base-devel
```

## Safety Note

Kernel modules run with **full kernel privileges**. A bug in a kernel module can
crash your entire system. It is strongly recommended to:

- Use a **virtual machine** (QEMU/KVM, VirtualBox, etc.) for development
- Take **VM snapshots** before loading modules
- Always check `dmesg` after loading a module
- Keep your work saved — a kernel panic means a hard reboot

## Quick Reference

### Common Commands

```bash
# Build a module
make

# Load a module
sudo insmod <module>.ko

# List loaded modules
lsmod | grep <name>

# View kernel log (live)
sudo dmesg -w

# Unload a module
sudo rmmod <name>

# See device major/minor numbers
cat /proc/devices

# Check device nodes
ls -la /dev/<name>
```

### Module Lifecycle

```
insmod mydev.ko
  → kernel calls module_init()
    → allocates device number
    → registers cdev
    → creates /dev/mydev

# ... device is usable ...

rmmod mydev
  → kernel calls module_exit()
    → destroys device
    → unregisters cdev
    → frees device number
```

## What's Next?

After completing Level 1, move on to **Level 2: Kernel Mechanisms** which covers:
- Poll/Select for event-driven I/O
- Memory-mapped devices (mmap)
- procfs and sysfs interfaces
