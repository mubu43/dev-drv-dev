# Project 7: Software Interrupt Simulation Driver

## Overview

This driver simulates the complete **hardware interrupt handling pipeline** entirely
in software. It demonstrates the three-layer pattern used by every real device driver
that handles interrupts:

```
Hard IRQ (top half)  →  Tasklet (bottom half)  →  Workqueue (deferred work)
   fast, can't sleep      fast, can't sleep         slow, can sleep
```

A high-resolution kernel timer (`hrtimer`) fires periodically, simulating a hardware
device that generates interrupts. Each "interrupt" propagates through all three
layers, producing event messages that user space can read from `/dev/irqsim`.

**This works on any Linux system, including QEMU VMs** — no physical hardware needed.

### What You'll Learn

- The top-half / bottom-half interrupt pattern
- High-resolution timers (`hrtimer`) for precise periodic events
- Tasklets — fast, softirq-context bottom-half processing
- Workqueues — process-context deferred work
- `kfifo` — the kernel's lock-free FIFO implementation
- Atomic operations (`atomic_t`) for lock-free counters
- `spinlock_irqsave` — safe locking in interrupt context
- Combining poll() with interrupt-driven events

## Architecture

```
┌──────────────────────────────────────────────────────────────┐
│                     INTERRUPT PIPELINE                       │
│                                                              │
│  ┌─────────────┐     ┌──────────────┐     ┌──────────────┐  │
│  │  hrtimer     │ ──→ │  Tasklet     │ ──→ │  Workqueue   │  │
│  │  (top half)  │     │  (bottom     │     │  (deferred   │  │
│  │              │     │   half)      │     │   work)      │  │
│  │  IRQ context │     │  softirq ctx │     │  process ctx │  │
│  │  CAN'T sleep │     │  CAN'T sleep │     │  CAN sleep   │  │
│  └──────┬───────┘     └──────┬───────┘     └──────┬───────┘  │
│         │                    │                    │           │
│         └────────────────────┴────────────────────┘           │
│                              │                               │
│                     ┌────────▼────────┐                      │
│                     │  kfifo (events) │                      │
│                     └────────┬────────┘                      │
│                              │ wake_up_interruptible         │
│                     ┌────────▼────────┐                      │
│                     │  read_wq        │                      │
│                     └────────┬────────┘                      │
└──────────────────────────────┼───────────────────────────────┘
                               │
                    ┌──────────▼────────────┐
                    │  User Space           │
                    │  read() / poll()      │
                    │  /dev/irqsim          │
                    └───────────────────────┘
```

## Files

| File              | Purpose                                       |
|-------------------|-----------------------------------------------|
| `irqsim.c`        | Kernel module — full interrupt pipeline        |
| `Makefile`         | Build + load/monitor/stats targets             |
| `test_irqsim.c`   | Automated test program                         |
| `irq_monitor.c`   | Real-time event watcher (like `tail -f`)       |

## Prerequisites

```bash
sudo apt install linux-headers-$(uname -r) build-essential  # Debian/Ubuntu
```

## Building

```bash
make             # Build kernel module
make test_app    # Build test programs
```

## Loading

```bash
# Default: 1 interrupt per second
sudo insmod irqsim.ko

# Fast: 5 interrupts per second
sudo insmod irqsim.ko irq_interval_ms=200

# Without tasklet (only workqueue)
sudo insmod irqsim.ko enable_tasklet=0

# Without workqueue (only tasklet)
sudo insmod irqsim.ko enable_workqueue=0
```

## Testing

### Quick Monitor

```bash
# Watch events arrive in real time
sudo cat /dev/irqsim

# Or use the dedicated monitor (runs 10 seconds)
sudo ./irq_monitor
sudo ./irq_monitor 30    # Run for 30 seconds
sudo ./irq_monitor 0     # Run forever (Ctrl+C to stop)
```

### Full Test Suite

```bash
sudo ./test_irqsim
```

### Manual Interrupt Trigger

```bash
# Writing to the device triggers a manual "interrupt"
echo "trigger" | sudo tee /dev/irqsim

# Then read the resulting event
sudo cat /dev/irqsim
```

### Sysfs Statistics

```bash
make stats

# Or individually:
cat /sys/class/irqsim_class/irqsim/irq_count
cat /sys/class/irqsim_class/irqsim/tasklet_count
cat /sys/class/irqsim_class/irqsim/work_count
cat /sys/class/irqsim_class/irqsim/interval
cat /sys/class/irqsim_class/irqsim/running
```

### Runtime Control via Sysfs

```bash
# Change interval to 500ms
echo 500 | sudo tee /sys/class/irqsim_class/irqsim/interval

# Stop the timer
echo 0 | sudo tee /sys/class/irqsim_class/irqsim/running

# Restart the timer
echo 1 | sudo tee /sys/class/irqsim_class/irqsim/running
```

### Event Format

Each event line looks like:

```
[TASKLET] seq=5 irqs=5 tasklets=5 works=4 data=-123 ts=1234567890
```

| Field     | Meaning                                      |
|-----------|----------------------------------------------|
| `source`  | TASKLET, WORK, or MANUAL                     |
| `seq`     | Sequence number of the interrupt              |
| `irqs`    | Total interrupt count so far                  |
| `tasklets`| Total tasklet executions so far               |
| `works`   | Total workqueue executions so far             |
| `data`    | Simulated sensor reading (-500 to +499)       |
| `ts`      | Timestamp in nanoseconds (ktime)              |

## Key Concepts Explained

### The Three-Layer Interrupt Pattern

Real hardware interrupt handling has three layers, each with different constraints:

#### Layer 1: Top Half (Hard IRQ Handler)

```
Context: Interrupt context (IRQ disabled on this CPU)
Can:     Read hardware registers, acknowledge IRQ, schedule bottom half
Cannot:  Sleep, allocate memory, take mutexes, do I/O
Time:    Must finish in microseconds
```

In our driver, the `hrtimer` callback simulates this. In a real driver:
```c
static irqreturn_t my_irq_handler(int irq, void *dev_id)
{
    /* Read status register to acknowledge */
    status = ioread32(dev->regs + STATUS_REG);
    
    /* Grab urgent data */
    dev->last_data = ioread32(dev->regs + DATA_REG);
    
    /* Schedule bottom half */
    tasklet_schedule(&dev->tasklet);
    
    return IRQ_HANDLED;
}
```

#### Layer 2: Bottom Half (Tasklet / Softirq)

```
Context: Softirq context (interrupts re-enabled, but no process context)
Can:     Do more processing, use spinlocks, schedule work
Cannot:  Sleep, allocate with GFP_KERNEL, take mutexes
Time:    Should finish in milliseconds
```

#### Layer 3: Deferred Work (Workqueue)

```
Context: Process context (a kernel thread)
Can:     Sleep, allocate memory, use mutexes, do file I/O, anything
Cannot:  Nothing — full kernel API available
Time:    Can take as long as needed
```

### Why Three Layers?

Performance and system responsiveness:

1. **Top half** runs with interrupts disabled — if it takes too long, other
   interrupts are missed and the system becomes laggy
2. **Bottom half** runs with interrupts enabled but without a process context —
   other interrupts can fire, but we still can't do anything that might sleep
3. **Workqueue** runs in its own kernel thread — can do heavy work without
   affecting interrupt latency

### hrtimer (High-Resolution Timer)

Regular kernel timers (`timer_list`) have jiffies resolution (1-10ms typically).
`hrtimer` provides nanosecond resolution and is ideal for precise timing:

```c
/* Initialize */
hrtimer_init(&timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
timer.function = my_callback;

/* Start: fire after 1ms */
hrtimer_start(&timer, ms_to_ktime(1), HRTIMER_MODE_REL);

/* In callback: re-arm for next period */
hrtimer_forward_now(timer, ms_to_ktime(interval));
return HRTIMER_RESTART;

/* Cancel */
hrtimer_cancel(&timer);
```

### Tasklets vs Workqueues

| Feature      | Tasklet                      | Workqueue                    |
|--------------|------------------------------|------------------------------|
| Context      | Softirq (atomic)             | Process (can sleep)          |
| Sleeping     | NO                           | YES                          |
| Mutexes      | NO (use spinlocks)           | YES                          |
| Memory alloc | GFP_ATOMIC only              | GFP_KERNEL                   |
| Concurrency  | Same tasklet never parallel  | Can run on multiple CPUs     |
| Priority     | Higher (runs sooner)         | Lower (scheduled by kernel)  |
| Use case     | Fast, small post-processing  | Heavy, complex processing    |

### kfifo — Kernel FIFO

`kfifo` is the kernel's circular buffer implementation with special properties:
- Lock-free for single producer / single consumer
- Power-of-2 size (for efficient modulo via bitwise AND)
- Safe for IRQ-to-process data passing

```c
/* Static declaration */
static DEFINE_KFIFO(my_fifo, char, 8192);

/* Add data */
kfifo_in(&my_fifo, data, len);

/* Copy to user space */
kfifo_to_user(&my_fifo, user_buf, count, &copied);

/* Check empty */
kfifo_is_empty(&my_fifo);
```

### Atomic Operations

For simple counters accessed from interrupt context, atomics avoid the need
for locks entirely:

```c
static atomic_t counter = ATOMIC_INIT(0);

atomic_inc(&counter);              /* counter++ */
int val = atomic_read(&counter);   /* read current value */
int new = atomic_inc_return(&counter); /* increment and return new value */
```

## Debugging Tips

```bash
# Watch kernel log (use pr_debug for verbose output)
sudo dmesg -w

# Enable debug messages (if compiled with CONFIG_DYNAMIC_DEBUG)
echo 'module irqsim +p' | sudo tee /sys/kernel/debug/dynamic_debug/control

# Check interrupt counts
cat /proc/interrupts

# Monitor softirq activity
cat /proc/softirqs

# See workqueue status
cat /proc/workqueues 2>/dev/null || ls /sys/kernel/debug/workqueue/
```

## Common Pitfalls

1. **Sleeping in tasklet context**: Calling `mutex_lock`, `kmalloc(GFP_KERNEL)`,
   or `msleep` in a tasklet causes "BUG: scheduling while atomic". Use spinlocks
   and `GFP_ATOMIC`.

2. **Forgetting tasklet_kill on unload**: The tasklet may still be scheduled when
   you unload. `tasklet_kill()` waits for it to finish.

3. **Timer still running on unload**: Always `hrtimer_cancel()` before cleanup.
   Otherwise the timer fires into freed memory → kernel oops.

4. **FIFO overflow**: `kfifo_in` silently drops data when full. For production,
   track drops or make the FIFO larger.

5. **Work re-queuing**: `queue_work()` on an already-queued work is a no-op.
   If interrupts fire faster than the workqueue processes, events are coalesced.

## Exercises

1. **Add a threaded IRQ handler** — Use `request_threaded_irq()` pattern:
   split into a fast top-half and a threaded bottom-half (instead of separate
   tasklet + workqueue)

2. **Add interrupt coalescing** — Only fire the tasklet/workqueue after N
   interrupts accumulate, to reduce overhead (like NAPI in networking)

3. **Add latency measurement** — Record the time between hrtimer fire and
   workqueue execution to measure scheduling latency

4. **Implement a /proc interface** — Show detailed interrupt statistics,
   average latency, and event history

5. **Simulate interrupt storms** — Set a very fast interval (10ms) and
   observe how the system handles rapid interrupts

## Next Steps

Move on to **Project 8: Virtual Network Driver** to build a fake NIC that
handles real network packets using `net_device` and `sk_buff`.
