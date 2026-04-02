# Level 2: Kernel Mechanisms (More Realistic)

This level introduces the kernel mechanisms that make drivers truly useful:
event-driven I/O, zero-copy memory sharing, and exposing device state through
standard Linux interfaces.

## Projects

| #  | Project                              | Key Concepts                                     |
|----|--------------------------------------|--------------------------------------------------|
| 04 | [Poll/Select Driver](04_poll_select_driver/)      | `poll()`, `select()`, `epoll`, wait queues, timers |
| 05 | [Memory-Mapped Device](05_mmap_device/)            | `mmap()`, `remap_pfn_range`, zero-copy, PFN       |
| 06 | [/proc and /sys Interface](06_proc_sys_interface/) | `procfs`, `sysfs`, `seq_file`, device attributes   |

## Recommended Order

```
04_poll_select_driver       ← Event-driven I/O — how real servers work
        │
        ▼
05_mmap_device              ← Zero-copy data sharing — high-performance path
        │
        ▼
06_proc_sys_interface       ← Exposing state — the "admin interface" of drivers
```

## Prerequisites

Same as Level 1, plus you should be comfortable with:
- Character device registration (from Project 1)
- Ring buffers and blocking I/O (from Project 3)
- ioctl commands (from Project 2)

```bash
# Debian/Ubuntu
sudo apt install linux-headers-$(uname -r) build-essential

# Fedora
sudo dnf install kernel-devel kernel-headers gcc make
```

## What You'll Learn in This Level

### Project 4: Poll/Select
How user-space programs monitor multiple file descriptors for readiness without
blocking. This is the foundation of event-driven servers (nginx, Node.js, etc.).
Also introduces kernel timers for simulating periodic hardware events.

### Project 5: mmap
How to share memory between kernel and user space without any copying. When a
user-space pointer and a kernel pointer refer to the same physical page, data
transfer is instant. This is how GPU drivers, video capture, and high-speed
networking (DPDK) work.

### Project 6: /proc and /sys
The two filesystems that expose kernel information to user space:
- `/proc` — rich, multi-line diagnostic output (stats, buffer dumps, config)
- `/sys` — structured, one-value-per-file attributes (easy to script)

## Quick Reference

```bash
# Build any project
cd <project_dir> && make

# Build test programs
make test_app

# Load/unload
sudo insmod <module>.ko
sudo rmmod <module>

# Watch kernel log
sudo dmesg -w

# Poll/select project: load with simulated data
sudo insmod polldev.ko data_interval_ms=500

# mmap project: check physical address
sudo dmesg | grep mmapdev

# proc/sys project: view everything
make show
```

## What's Next?

After completing Level 2, move on to **Level 3: Interrupts + Hardware Simulation**:
- Software interrupt simulation with tasklets and workqueues
- Virtual network driver (dummy NIC with net_device and sk_buff)
