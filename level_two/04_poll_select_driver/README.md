# Project 4: Poll/Select Enabled Driver

## Overview

This driver adds **I/O multiplexing** support to a character device. User-space programs
can use `poll()`, `select()`, or `epoll()` to monitor the device for readability and
writability without blocking — the foundation of all event-driven I/O in Linux.

The driver also includes an optional **simulated data generator** (kernel timer) that
periodically injects data into the buffer, so you can observe poll/epoll waking up
even without a writer process.

### What You'll Learn

- Implementing the `poll` file operation (`__poll_t (*poll)(...)`)
- How `poll_wait()` registers wait queues with the kernel's poll infrastructure
- The difference between `poll()`, `select()`, and `epoll` from user space
- Level-triggered vs edge-triggered epoll (`EPOLLET`)
- Kernel timers (`timer_list`) for simulating periodic hardware events
- Module parameters (`module_param`) for runtime configuration

## Architecture

```
┌────────────────────────────────────────────────────┐
│                User Space                          │
│                                                    │
│  poll()/select()/epoll_wait()                      │
│       │                                            │
│       │  "Is /dev/polldev readable? writable?"     │
└───────┼────────────────────────────────────────────┘
        │ syscall
        ▼
┌────────────────────────────────────────────────────┐
│               polldev.ko                           │
│                                                    │
│  polldev_poll():                                   │
│    1. poll_wait(filp, &read_wq, wait)              │
│    2. poll_wait(filp, &write_wq, wait)             │
│    3. return mask (POLLIN if data, POLLOUT if room) │
│                                                    │
│  ┌────────────────┐    ┌──────────────────┐        │
│  │  Ring Buffer    │    │ data_timer       │        │
│  │  (4096 bytes)   │ ←──│ (optional sim)   │        │
│  └────────────────┘    └──────────────────┘        │
│                                                    │
│  read_wq ← readers register here                  │
│  write_wq ← writers register here                 │
└────────────────────────────────────────────────────┘
```

## Files

| File             | Purpose                                         |
|------------------|--------------------------------------------------|
| `polldev.c`      | Kernel module with poll() support + timer sim    |
| `Makefile`       | Build system with `load_sim` target               |
| `test_poll.c`    | Test using `poll()` API                           |
| `test_select.c`  | Test using `select()` API                         |
| `test_epoll.c`   | Test using `epoll` API (including edge-triggered) |

## Prerequisites

```bash
sudo apt install linux-headers-$(uname -r) build-essential  # Debian/Ubuntu
```

## Building

```bash
make              # Build kernel module
make test_app     # Build all three test programs
```

## Loading

```bash
# Without simulated data (manual write/read only)
sudo insmod polldev.ko

# With simulated data every 500ms (great for testing poll loops)
sudo insmod polldev.ko data_interval_ms=500

# You can change the interval at runtime via sysfs:
echo 1000 | sudo tee /sys/module/polldev/parameters/data_interval_ms
```

## Testing

### Test with poll()

```bash
sudo ./test_poll
```

Tests writability check, readability check, timeout on empty buffer, and a
monitoring loop that shows data arriving from the timer.

### Test with select()

```bash
sudo ./test_select
```

Tests the older `select()` API with the same device.

### Test with epoll

```bash
sudo ./test_epoll
```

Tests the modern `epoll` API including **edge-triggered mode** (`EPOLLET`).

### Interactive Shell Test

```bash
# Terminal 1: Watch for readable data using poll timeout
sudo timeout 10 cat /dev/polldev

# Terminal 2: Write data (Terminal 1 will receive it)
echo "Hello from terminal 2!" | sudo tee /dev/polldev
```

## Key Concepts Explained

### How poll() Works (Kernel Side)

The `polldev_poll()` function does **two things**:

1. **Registers wait queues** via `poll_wait()` — tells the kernel "wake me when
   data arrives on these queues"
2. **Returns current readiness** as a bitmask — tells the kernel "right now,
   these operations are ready"

```c
static __poll_t polldev_poll(struct file *filp, poll_table *wait)
{
    __poll_t mask = 0;

    /* Step 1: Register (does NOT sleep) */
    poll_wait(filp, &read_wq, wait);
    poll_wait(filp, &write_wq, wait);

    /* Step 2: Check current state */
    if (count > 0)
        mask |= POLLIN | POLLRDNORM;   /* Data available to read */
    if (count < BUFFER_SIZE)
        mask |= POLLOUT | POLLWRNORM;  /* Space available to write */

    return mask;
}
```

**Critical**: `poll_wait()` does NOT block. It only registers the wait queue.
The actual sleeping happens in the VFS poll/select/epoll infrastructure.

### poll() vs select() vs epoll

| Feature        | select()           | poll()             | epoll              |
|----------------|--------------------|--------------------|---------------------|
| Max fds        | FD_SETSIZE (1024)  | No limit           | No limit            |
| Performance    | O(n) per call      | O(n) per call      | O(1) per event      |
| API            | fd_set bitmaps     | pollfd array       | epoll_ctl/wait      |
| Kernel state   | None (re-scan)     | None (re-scan)     | Persistent          |
| Edge-triggered | No                 | No                 | Yes (EPOLLET)       |
| Best for       | Small fd counts    | Medium fd counts   | Large scale servers |

From the **driver's perspective**, all three call the same `.poll` function.
The difference is entirely in how user space and the VFS manage the file descriptors.

### Level-Triggered vs Edge-Triggered

**Level-triggered** (default): epoll_wait fires every time you call it as long
as the condition is true (there's data to read).

**Edge-triggered** (`EPOLLET`): epoll_wait fires only on **transitions** — when
new data arrives. You must read ALL available data, or you won't be notified again.

```
Level-triggered:                    Edge-triggered:
  Data arrives → EPOLLIN fires       Data arrives → EPOLLIN fires
  Don't read   → EPOLLIN fires       Don't read   → nothing (missed!)
  Don't read   → EPOLLIN fires       More data    → EPOLLIN fires
```

Edge-triggered is faster but requires more careful programming (drain the buffer
completely each time).

### Poll Return Flags

| Flag           | Meaning                          |
|----------------|----------------------------------|
| `POLLIN`       | Data available for reading       |
| `POLLRDNORM`   | Normal data readable             |
| `POLLOUT`      | Device ready for writing         |
| `POLLWRNORM`   | Normal data writable             |
| `POLLERR`      | Error condition                  |
| `POLLHUP`      | Hang up (device disconnected)    |

Convention: return `POLLIN | POLLRDNORM` together for readable,
`POLLOUT | POLLWRNORM` together for writable.

### Module Parameters

The `module_param()` macro exposes variables to insmod and sysfs:

```c
static int data_interval_ms = 0;
module_param(data_interval_ms, int, 0644);
```

- `0644` permissions: readable by all, writable by root
- Accessible at `/sys/module/polldev/parameters/data_interval_ms`
- Can be set at load time: `insmod polldev.ko data_interval_ms=500`
- Can be changed at runtime: `echo 1000 > /sys/module/polldev/parameters/data_interval_ms`

### Kernel Timers

```c
static struct timer_list data_timer;

/* Setup */
timer_setup(&data_timer, simulate_data, 0);

/* Start: fire after 500ms */
mod_timer(&data_timer, jiffies + msecs_to_jiffies(500));

/* Cancel safely (waits for running callback to finish) */
del_timer_sync(&data_timer);
```

In a real driver, hardware interrupts would replace the timer. The timer
simulates the concept: "something happened, wake up the readers."

## Debugging Tips

```bash
# Watch kernel messages
sudo dmesg -w

# See module parameters
cat /sys/module/polldev/parameters/data_interval_ms

# Trace poll syscalls
sudo strace -e poll,read,write ./test_poll

# Check what processes have the device open
sudo fuser /dev/polldev
```

## Common Pitfalls

1. **Forgetting `poll_wait()`**: Without registering wait queues, `poll()`/`select()`
   will never block — they'll busy-loop, eating 100% CPU.

2. **Sleeping in poll()**: The poll function must NEVER sleep. It should be fast:
   register wait queues and check conditions. All sleeping happens in the VFS layer.

3. **Not waking up waiters after write/read**: After `write()` adds data, you must
   `wake_up_interruptible(&read_wq)`. Otherwise poll() won't detect the change.

4. **EPOLLET data loss**: In edge-triggered mode, you must read until `EAGAIN`.
   If you leave data in the buffer, epoll won't fire again until MORE data arrives.

## Exercises

1. **Add POLLERR support** — Return `POLLERR` when an error condition is detected
   (e.g., buffer corruption)

2. **Implement a "high watermark"** — Only report POLLIN when the buffer has at
   least N bytes (configurable via module parameter)

3. **Multiple device instances** — Create `/dev/polldev0` and `/dev/polldev1` and
   write a test that uses epoll to monitor both simultaneously

4. **Add write simulation** — In addition to the read timer, add a timer that
   slowly drains the buffer (simulates hardware consuming data)

## Next Steps

Move on to **Project 5: Memory-Mapped Device (mmap)** to learn zero-copy
data sharing between user space and the kernel.
