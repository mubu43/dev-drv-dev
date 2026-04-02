# Project 2: IOCTL-based Control Driver

## Overview

This project extends the simple character device by adding **ioctl() control commands**.
While `read()` and `write()` handle data transfer, `ioctl()` handles the **control plane** —
administrative operations like clearing the buffer, changing device modes, and querying statistics.

### What You'll Learn

- How to define and implement custom ioctl commands
- The `_IO`, `_IOR`, `_IOW`, `_IOWR` macros for type-safe command encoding
- How to share header files between kernel modules and user-space programs
- How to implement device modes that change driver behavior
- How to track and expose device statistics

## Architecture

```
┌─────────────────────────────────┐
│       User Space App            │
│    (test_ioctldev.c)            │
│                                 │
│  write("data")     ioctl(cmd)   │
│       │                │        │
└───────┼────────────────┼────────┘
        │ syscall        │ syscall
        ▼                ▼
┌─────────────────────────────────┐
│         ioctldev.ko             │
│                                 │
│  .write handler   .ioctl handler│
│       │                │        │
│       ▼                ▼        │
│  ┌─────────┐    ┌────────────┐  │
│  │ buffer  │    │ mode       │  │
│  │ (4KB)   │    │ stats      │  │
│  └─────────┘    └────────────┘  │
└─────────────────────────────────┘
```

## Files

| File                | Purpose                                          |
|---------------------|--------------------------------------------------|
| `ioctldev.c`        | The kernel module driver                          |
| `ioctldev_common.h` | Shared header — ioctl commands and data structures |
| `Makefile`           | Build system                                      |
| `test_ioctldev.c`   | User-space test program                           |

## Supported IOCTL Commands

| Command                 | Direction | Data Type          | Description                    |
|-------------------------|-----------|--------------------|--------------------------------|
| `IOCTLDEV_CLEAR_BUFFER` | None      | —                  | Reset the device buffer        |
| `IOCTLDEV_GET_STATS`    | Read      | `ioctldev_stats`   | Get read/write statistics      |
| `IOCTLDEV_SET_MODE`     | Write     | `ioctldev_mode`    | Set device mode                |
| `IOCTLDEV_GET_MODE`     | Read      | `ioctldev_mode`    | Get current mode               |
| `IOCTLDEV_GET_BUFFER_SIZE` | Read   | `size_t`           | Get buffer capacity            |

## Device Modes

| Mode            | Behavior                                      |
|-----------------|-----------------------------------------------|
| `MODE_NORMAL`   | Read and write work normally                   |
| `MODE_READONLY` | Writes are rejected with `-EPERM`              |
| `MODE_UPPERCASE`| Written data is converted to uppercase         |

## Prerequisites

```bash
# Debian/Ubuntu
sudo apt install linux-headers-$(uname -r) build-essential

# Fedora
sudo dnf install kernel-devel kernel-headers
```

## Building

```bash
# Build the kernel module
make

# Build the test program
make test_app
# Or manually:
gcc -Wall -o test_ioctldev test_ioctldev.c
```

## Loading and Testing

```bash
# Load the module
sudo insmod ioctldev.ko

# Run the test program
sudo ./test_ioctldev

# Unload when done
sudo rmmod ioctldev
```

### Expected Test Output

```
=== IOCTL Control Driver Test ===

[OK] Opened /dev/ioctldev

--- Test 1: Basic Write/Read ---
Wrote 19 bytes: "Hello IOCTL driver!"
Read  19 bytes: "Hello IOCTL driver!"

--- Test 2: Get Buffer Size ---
Buffer size: 4096 bytes

--- Test 3: Get Statistics ---
  Reads:         1
  Writes:        1
  Bytes read:    19
  Bytes written: 19
  Buffer size:   4096
  Data length:   19

--- Test 4: Uppercase Mode ---
Mode is now: UPPERCASE
Wrote: "this should be uppercase"
Read:  "THIS SHOULD BE UPPERCASE"

--- Test 5: Read-Only Mode ---
Mode is now: READONLY
Write rejected as expected (errno=1: Operation not permitted)
Read still works: "THIS SHOULD BE UPPERCASE" (24 bytes)

--- Test 6: Clear Buffer ---
Buffer cleared.
Read after clear: 0 bytes (expected 0)

--- Final Statistics ---
  ...

[OK] All tests completed.
```

## Key Concepts Explained

### What is ioctl()?

`ioctl` (input/output control) is a system call for device-specific operations that
don't fit the read/write model. Think of it as a **command interface**:

```c
int ioctl(int fd, unsigned long request, ...);
```

Real-world examples:
- Setting the baud rate on a serial port
- Querying video resolution from a framebuffer
- Ejecting a CD-ROM tray

### IOCTL Command Encoding

Each ioctl command is a 32-bit number that encodes:

```
┌──────┬──────────┬────────┬────────────┐
│ dir  │ size     │ type   │ number     │
│ 2bit │ 14bit    │ 8bit   │ 8bit       │
└──────┴──────────┴────────┴────────────┘
```

- **Direction**: Is data flowing to/from the kernel? (`_IO`, `_IOW`, `_IOR`, `_IOWR`)
- **Size**: Size of the data structure being transferred
- **Type**: A "magic number" unique to your driver (we use `'Z'`)
- **Number**: Sequential command number within the driver

The macros handle this encoding for you:

```c
#define IOCTLDEV_CLEAR_BUFFER    _IO(IOCTLDEV_MAGIC, 0)       // No data
#define IOCTLDEV_GET_STATS       _IOR(IOCTLDEV_MAGIC, 1, struct ioctldev_stats)  // Kernel → User
#define IOCTLDEV_SET_MODE        _IOW(IOCTLDEV_MAGIC, 2, enum ioctldev_mode)     // User → Kernel
```

### Shared Header Pattern

The header `ioctldev_common.h` is shared between the kernel module and user-space code:

```
ioctldev_common.h  ←── defines ioctl commands and structs
       ↑                    ↑
       │                    │
   ioctldev.c         test_ioctldev.c
   (kernel)           (user space)
```

This ensures both sides agree on the exact command numbers and data layouts.
This is the standard pattern used by real Linux drivers.

### Magic Number

The `IOCTLDEV_MAGIC` value (`'Z'`) acts as a namespace for our ioctl commands.
The kernel uses `_IOC_TYPE(cmd)` to extract it, allowing drivers to reject
commands that don't belong to them:

```c
if (_IOC_TYPE(cmd) != IOCTLDEV_MAGIC)
    return -ENOTTY;  // "Not a typewriter" — the traditional ioctl error
```

### unlocked_ioctl vs ioctl

The `file_operations` struct uses `.unlocked_ioctl` instead of the older `.ioctl`.
The old version held the Big Kernel Lock (BKL) — `unlocked_ioctl` was introduced
when the BKL was removed. You're responsible for your own locking (we use a mutex).

## Debugging Tips

```bash
# Watch kernel messages live
sudo dmesg -w

# Check if the module is loaded
lsmod | grep ioctldev

# Verify the device node
ls -la /dev/ioctldev

# Trace system calls made by the test program
sudo strace ./test_ioctldev 2>&1 | grep ioctl
```

## Common Pitfalls

1. **Forgetting `-ENOTTY` for unknown commands**: Always return `-ENOTTY` in the `default` case of your ioctl switch. This tells user space "this command isn't supported."
2. **Mismatched magic numbers**: If kernel and user space disagree on the magic number or data sizes, ioctl calls will silently fail or return `-ENOTTY`.
3. **Passing wrong pointer type**: Each ioctl command expects a specific data structure. Passing the wrong type causes subtle memory corruption.
4. **Missing `copy_to_user`/`copy_from_user`**: The `arg` parameter in ioctl is a user-space pointer — you must use the copy functions, never dereference it directly.

## Exercises

1. **Add a `IOCTLDEV_RESET_STATS` command** — Clear all statistics counters to zero
2. **Add `_IOWR` command** — Implement a command that both sends and receives data (e.g., a "transform" command that sends a string and receives the transformed version)
3. **Add a `compat_ioctl`** — Handle 32-bit user-space programs calling ioctl on a 64-bit kernel
4. **Add error counting** — Track and expose the number of failed operations in stats

## Next Steps

Move on to **Project 3: Circular Buffer Driver** to learn about ring buffers,
blocking I/O with wait queues, and the producer-consumer pattern in kernel space.
