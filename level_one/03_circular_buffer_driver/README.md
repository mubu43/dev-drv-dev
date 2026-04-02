# Project 3: Circular Buffer Driver (Producer-Consumer)

## Overview

This driver implements a **ring buffer** (circular buffer) that simulates streaming
hardware. It demonstrates the **producer-consumer pattern** in kernel space — writers
produce data into the buffer and readers consume it, with blocking I/O when the
buffer is empty or full.

This is fundamentally how real hardware works: a sensor produces data, the driver
buffers it, and user-space applications consume it at their own pace.

### What You'll Learn

- Ring buffer (circular buffer) implementation in kernel space
- Blocking I/O using **wait queues** (`wait_event_interruptible`)
- Non-blocking I/O with `O_NONBLOCK` and `-EAGAIN`
- Signal handling during blocking operations (`-ERESTARTSYS`)
- Dynamic memory allocation in the kernel (`kzalloc` / `kfree`)
- Concurrent access patterns with multiple readers and writers

## Architecture

```
┌──────────┐                      ┌──────────┐
│ Producer │                      │ Consumer │
│ (writer) │                      │ (reader) │
└────┬─────┘                      └────┬─────┘
     │ write()                         │ read()
     │                                 │
     │  blocks if full                 │  blocks if empty
     ▼                                 ▼
┌──────────────────────────────────────────────┐
│              circbuf.ko                       │
│                                              │
│   ┌──────────────────────────────┐           │
│   │    Ring Buffer (4096 bytes)  │           │
│   │                              │           │
│   │  [D][D][D][ ][ ][ ][D][D]   │           │
│   │           ^        ^         │           │
│   │          head     tail       │           │
│   └──────────────────────────────┘           │
│                                              │
│   read_queue:  readers sleep here when empty │
│   write_queue: writers sleep here when full  │
└──────────────────────────────────────────────┘
```

## Files

| File             | Purpose                                          |
|------------------|--------------------------------------------------|
| `circbuf.c`      | The kernel module — ring buffer with blocking I/O |
| `Makefile`       | Build system                                      |
| `test_circbuf.c` | Comprehensive test — basic, non-block, threaded   |
| `producer.c`     | Standalone producer — run in one terminal          |
| `consumer.c`     | Standalone consumer — run in another terminal      |

## How the Ring Buffer Works

A ring buffer is a fixed-size buffer where the write position (`head`) and read
position (`tail`) wrap around:

```
Initial state (empty):
  head=0, tail=0, count=0
  [ ][ ][ ][ ][ ][ ][ ][ ]
   ^
   head & tail

After writing "ABCD":
  head=4, tail=0, count=4
  [A][B][C][D][ ][ ][ ][ ]
               ^
              head
   ^
  tail

After reading "AB":
  head=4, tail=2, count=2
  [ ][ ][C][D][ ][ ][ ][ ]
         ^     ^
        tail  head

After writing wraps around:
  head=2, tail=4, count=6
  [G][H][ ][ ][E][F][ ][ ]
         ^     ^
        head  tail
```

The wrap-around is handled with: `position = (position + bytes) % BUFFER_SIZE`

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

# Build all test programs
make test_app
```

## Testing

### Load the Module

```bash
sudo insmod circbuf.ko
ls -la /dev/circbuf
```

### Test 1: Comprehensive Test Suite

```bash
sudo ./test_circbuf
```

This runs four tests:
1. **Basic write/read** — write a message, read it back
2. **Non-blocking on empty** — read with `O_NONBLOCK`, expect `EAGAIN`
3. **FIFO ordering** — write ABC, read ABC (not CBA)
4. **Threaded producer-consumer** — concurrent read/write with threads

### Test 2: Interactive Producer-Consumer (Two Terminals)

This is the most educational test — you can **see** the blocking behavior.

**Terminal 1** — Start the consumer first (it will block, waiting for data):
```bash
sudo ./consumer 5
```

**Terminal 2** — Start the producer (consumer will wake up and print data):
```bash
sudo ./producer 5
```

Watch Terminal 1: the consumer will print messages as the producer sends them.

### Test 3: Fill the Buffer (See Write Blocking)

```bash
# Write a lot of data — eventually the buffer fills and the writer blocks
sudo dd if=/dev/urandom of=/dev/circbuf bs=4096 count=2 &

# Now read to free up space — the blocked writer will continue
sudo dd if=/dev/circbuf of=/dev/null bs=1024 count=4
```

### Watch Kernel Logs

```bash
sudo dmesg -w
```

You'll see messages like:
```
circbuf: writer (pid 1234) sleeping — buffer full
circbuf: reader (pid 1235) sleeping — buffer empty
circbuf: wrote 1024 bytes (count now 3072)
circbuf: read 512 bytes (count now 2560)
```

## Key Concepts Explained

### Wait Queues

Wait queues are the kernel's mechanism for blocking I/O. When a process needs to
wait for a condition (e.g., "buffer has data"), it goes to sleep on a wait queue
and is woken up when the condition becomes true.

```c
/* Declare a wait queue */
static DECLARE_WAIT_QUEUE_HEAD(read_queue);

/* Sleep until condition is true (returns -ERESTARTSYS if interrupted by signal) */
ret = wait_event_interruptible(read_queue, count > 0);

/* Wake up sleeping processes */
wake_up_interruptible(&read_queue);
```

The flow:
```
Reader calls read()
  → buffer empty?
    → YES: sleep on read_queue
              ↓
           Writer writes data
              ↓
           wake_up_interruptible(&read_queue)
              ↓
           Reader wakes up, reads data
    → NO: read data immediately
```

### Blocking vs Non-Blocking I/O

When opening a file with `O_NONBLOCK`, the driver must **never** sleep:

```c
if (filp->f_flags & O_NONBLOCK)
    return -EAGAIN;   /* Try again later */
```

Without `O_NONBLOCK`, the process sleeps until data is available. This is how
most file I/O works by default.

### Signal Safety (-ERESTARTSYS)

If a process is sleeping on a wait queue and receives a signal (e.g., Ctrl+C),
`wait_event_interruptible` returns `-EINTR`. You should return `-ERESTARTSYS`
to tell the kernel to either restart the syscall or return `-EINTR` to user space.

### Ring Buffer vs Linear Buffer

| Feature          | Linear Buffer          | Ring Buffer             |
|------------------|------------------------|-------------------------|
| Data movement    | Must shift data left   | No data movement needed |
| Write after read | Wastes space           | Reuses freed space      |
| Performance      | O(n) on shift          | O(1) always             |
| Complexity       | Simple                 | Slightly more complex   |
| Use case         | One-shot storage       | Streaming / FIFO        |

Ring buffers are used everywhere in the kernel: network packet buffers, DMA
descriptors, logging systems, and audio/video streaming.

### The Two-Chunk Copy Pattern

When data wraps around the end of the buffer, we need two copy operations:

```
Buffer:  [D][D][ ][ ][ ][ ][D][D]
          ^^^^              ^^^^
          chunk2            chunk1

first_chunk  = min(bytes, BUFFER_SIZE - tail)  // from tail to end
second_chunk = bytes - first_chunk             // from start (wrap around)
```

This is a standard pattern you'll see in any ring buffer implementation.

## Debugging Tips

```bash
# Check buffer state via kernel log
sudo dmesg | grep circbuf

# Count pending data (visible in dmesg output)
# Look for "count now X" messages

# Kill a blocked process
kill -SIGINT <pid>    # or Ctrl+C

# If module won't unload (processes blocked inside it)
sudo fuser -k /dev/circbuf    # kill all processes using the device
sudo rmmod circbuf
```

## Common Pitfalls

1. **Deadlock from mutex + wait queue**: Always `mutex_unlock()` BEFORE calling
   `wait_event_interruptible()`. The blocking goes inside a loop that re-acquires
   the lock after waking up.

2. **Forgetting to wake up waiters**: After writing data, you MUST call
   `wake_up_interruptible(&read_queue)` or readers will sleep forever.

3. **Not handling signals**: Using `wait_event()` (non-interruptible) means
   Ctrl+C won't work on blocked processes. Always prefer
   `wait_event_interruptible()`.

4. **Buffer size must be a power of 2**: This is a performance optimization
   (use `& (size-1)` instead of `% size`). Our implementation uses modulo for
   clarity, but production code often enforces power-of-2 sizes.

5. **Memory leak**: If `kzalloc()` succeeds but a later init step fails, you
   must `kfree()` in the error path. Follow the goto cleanup pattern.

## Exercises

1. **Add `poll()` support** — Implement the `poll` file operation so that
   `select()` / `epoll()` can monitor the device without blocking. (This is
   actually Level 2 Project 4!)

2. **Make buffer size configurable** — Use a module parameter
   (`module_param`) to set the buffer size at load time.

3. **Add an ioctl to query buffer status** — Return current `count`, `head`,
   `tail`, and whether the buffer is full/empty.

4. **Implement multiple device instances** — Create `/dev/circbuf0`,
   `/dev/circbuf1`, etc., each with its own independent ring buffer.

5. **Add a "high water mark" notification** — Wake up readers only when the
   buffer reaches a configurable threshold (useful for batch processing).

## Next Steps

Congratulations on completing Level 1! You now understand:
- Character device registration and file operations
- User/kernel data transfer
- Control-plane operations with ioctl
- Ring buffers and blocking I/O
- Synchronization in kernel space

Proceed to **Level 2** where you'll tackle:
- **Poll/Select** — integrate with event loops
- **Memory-mapped I/O (mmap)** — zero-copy data sharing
- **procfs/sysfs interfaces** — the `/proc` and `/sys` filesystems
