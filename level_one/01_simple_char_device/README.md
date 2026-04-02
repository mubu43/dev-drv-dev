# Project 1: Simple Character Device Driver (`/dev/mydev`)

## Overview

This is the "hello world" of device driver development. It creates a character device
at `/dev/mydev` that acts like a simple memory buffer — you can write data into it
and read it back out.

### What You'll Learn

- How the Linux kernel represents character devices (`struct cdev`)
- How to register and unregister device numbers (`alloc_chrdev_region`)
- How to implement file operations (`open`, `read`, `write`, `release`)
- How to safely copy data between user space and kernel space (`copy_to_user` / `copy_from_user`)
- How to use mutexes for thread safety in kernel code
- How udev automatically creates `/dev/` nodes

## Architecture

```
┌──────────────────────┐
│   User Space App     │
│  (test_mydev.c)      │
└──────┬───────────────┘
       │  open/read/write/close  (system calls)
       ▼
┌──────────────────────┐
│  VFS (Virtual File   │
│  System Layer)       │
└──────┬───────────────┘
       │  dispatches to our file_operations
       ▼
┌──────────────────────┐
│  mydev.ko            │
│  (our kernel module) │
│                      │
│  ┌────────────────┐  │
│  │ device_buffer   │  │
│  │ (4096 bytes)    │  │
│  └────────────────┘  │
└──────────────────────┘
```

## Files

| File           | Purpose                                        |
|----------------|------------------------------------------------|
| `mydev.c`      | The kernel module — the actual driver code      |
| `Makefile`     | Build system using Kbuild                       |
| `test_mydev.c` | User-space C program to test the driver         |

## Prerequisites

You need Linux kernel headers installed for your running kernel:

```bash
# Debian/Ubuntu
sudo apt install linux-headers-$(uname -r) build-essential

# Fedora
sudo dnf install kernel-devel kernel-headers

# Arch
sudo pacman -S linux-headers
```

## Building

```bash
# Build the kernel module
make

# Build the test program
gcc -Wall -o test_mydev test_mydev.c
```

After `make`, you should see `mydev.ko` — this is your compiled kernel module.

## Loading and Testing

```bash
# Load the module into the kernel
sudo insmod mydev.ko

# Verify it loaded
lsmod | grep mydev

# Check that the device node was created
ls -la /dev/mydev

# Check kernel log for our messages
sudo dmesg | tail -5
```

### Quick Test (Shell)

```bash
# Write data to the device
echo "Hello kernel!" | sudo tee /dev/mydev

# Read data back
sudo cat /dev/mydev
```

### Full Test (C Program)

```bash
sudo ./test_mydev
```

Expected output:
```
--- Simple Character Device Test ---

[OK] Opened /dev/mydev (fd=3)
[OK] Wrote 53 bytes: "Hello, kernel! This is a test message from user space."
[OK] Read  53 bytes: "Hello, kernel! This is a test message from user space."

[PASS] Data integrity verified!
[OK] Device closed.
```

### Using Make Targets

```bash
make load      # insmod the module
make test      # quick write/read/dmesg test
make unload    # rmmod the module
make reload    # unload + load
```

## Unloading

```bash
sudo rmmod mydev

# Verify it's gone
lsmod | grep mydev        # should show nothing
ls /dev/mydev              # should fail — node is removed
sudo dmesg | tail -3       # should show "mydev: module unloaded"
```

## Key Concepts Explained

### Character Device vs Block Device

| Character Device      | Block Device            |
|-----------------------|-------------------------|
| Byte-stream access    | Block-based access      |
| Sequential or random  | Random access via cache |
| Examples: serial, tty | Examples: disk, SSD     |

Our driver is a **character device** — data flows as a stream of bytes.

### Device Numbers (Major & Minor)

Every device in `/dev/` has a **major** and **minor** number:
- **Major**: Identifies the driver (all devices handled by the same driver share a major number)
- **Minor**: Identifies a specific device instance

We use `alloc_chrdev_region()` to let the kernel pick an available major number
dynamically, rather than hardcoding one that might conflict.

### copy_to_user / copy_from_user

You **cannot** directly dereference user-space pointers from kernel code. These
functions safely copy data across the user/kernel boundary and handle:
- Memory access validation
- Page fault handling
- Architecture-specific quirks

They return the number of bytes that **could not** be copied (0 = success).

### The file_operations Structure

This is the heart of every character driver. It maps system calls to your handler functions:

```c
static const struct file_operations mydev_fops = {
    .owner   = THIS_MODULE,   // Prevents module unload while in use
    .open    = mydev_open,    // Called on open()
    .release = mydev_release, // Called on close()
    .read    = mydev_read,    // Called on read()
    .write   = mydev_write,   // Called on write()
};
```

### Mutex Protection

The kernel is inherently concurrent — multiple processes can call your driver
simultaneously. We use `DEFINE_MUTEX` and `mutex_lock/unlock` to ensure only one
thread modifies the buffer at a time.

## Debugging Tips

```bash
# Watch kernel log in real time
sudo dmesg -w

# See all loaded modules
lsmod

# See device major/minor numbers
cat /proc/devices | grep mydev

# Check the device class
ls /sys/class/mydev_class/
```

## Common Pitfalls

1. **Forgetting to build kernel headers**: `make` will fail with "no rule to make target" if headers aren't installed.
2. **Not using sudo**: `/dev/mydev` is owned by root by default. You need `sudo` or a udev rule to access it.
3. **Module already loaded**: `insmod` will fail if the module is already loaded. Use `rmmod` first, or use `make reload`.
4. **Kernel version mismatch**: The module must be built against the same kernel version you're running. Rebuild after kernel updates.

## Exercises

Once you have this working, try these modifications to deepen your understanding:

1. **Add a `llseek` operation** — Allow users to seek within the buffer (hint: implement `mydev_llseek` and add to `file_operations`)
2. **Track open count** — Add an atomic counter that tracks how many times the device has been opened
3. **Limit write size** — Return `-ENOSPC` if the user tries to write more than the buffer can hold in a single write
4. **Add a module parameter** — Use `module_param()` to make the buffer size configurable at load time (e.g., `insmod mydev.ko buffer_size=8192`)

## Next Steps

Move on to **Project 2: IOCTL Control Driver** to learn how to add control commands
beyond simple read/write — things like clearing the buffer, querying stats, and
setting device modes.
