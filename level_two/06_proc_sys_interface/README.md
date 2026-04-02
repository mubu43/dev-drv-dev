# Project 6: /proc and /sys Interface Driver

## Overview

This driver demonstrates how to expose device state and configuration through
the **procfs** (`/proc`) and **sysfs** (`/sys`) filesystems — the two standard
mechanisms Linux uses for kernel-to-user information exchange beyond `/dev`.

You'll see the same device controllable from three places:
- `/dev/procsysdev` — traditional read/write character device
- `/proc/procsysdev/*` — human-readable stats, buffer dump, config
- `/sys/class/procsysdev_class/procsysdev/*` — structured one-value-per-file attributes

### What You'll Learn

- Creating `/proc` entries with `proc_create()` and `proc_mkdir()`
- Using `seq_file` for generating `/proc` output safely
- Creating sysfs attributes with `DEVICE_ATTR_RO`, `DEVICE_ATTR_RW`, `DEVICE_ATTR_WO`
- The `show`/`store` pattern for sysfs files
- Using `sysfs_emit()` for safe sysfs output
- Attribute groups and how they attach to device classes
- When to use `/proc` vs `/sys` vs ioctl

## Architecture

```
┌─────────────────────────────────────────────────────┐
│                    User Space                       │
│                                                     │
│  cat /dev/procsysdev        ← data read/write       │
│  cat /proc/procsysdev/stats ← detailed statistics   │
│  cat /proc/procsysdev/buffer← hex dump of buffer    │
│  echo "mode=readonly" > /proc/procsysdev/config     │
│  cat /sys/.../mode          ← single-value query    │
│  echo "normal" > /sys/.../mode  ← single-value set  │
│  echo 1 > /sys/.../clear    ← trigger action        │
└──────────┬─────────┬──────────┬─────────────────────┘
           │         │          │
           ▼         ▼          ▼
┌──────────────────────────────────────────────────────┐
│                   procsysdev.ko                      │
│                                                      │
│  ┌──────────────┐  ┌───────────┐  ┌──────────────┐  │
│  │ char device  │  │ procfs    │  │ sysfs attrs  │  │
│  │ /dev/...     │  │ /proc/... │  │ /sys/...     │  │
│  │ read/write   │  │ seq_file  │  │ show/store   │  │
│  └──────┬───────┘  └─────┬─────┘  └──────┬───────┘  │
│         │                │               │           │
│         └────────────────┴───────────────┘           │
│                          │                           │
│                 ┌────────┴────────┐                  │
│                 │  device_buffer  │                  │
│                 │  statistics     │                  │
│                 │  mode config    │                  │
│                 └─────────────────┘                  │
└──────────────────────────────────────────────────────┘
```

## Files

| File                  | Purpose                                       |
|-----------------------|-----------------------------------------------|
| `procsysdev.c`        | Kernel module with /proc, /sys, and /dev       |
| `Makefile`            | Build system with `show` target                |
| `test_procsysdev.c`   | Test program exercising all interfaces         |

## Interface Map

### /proc entries

| Path                          | Mode | Description                               |
|-------------------------------|------|-------------------------------------------|
| `/proc/procsysdev/stats`      | r--  | Opens, reads, writes, bytes, data length  |
| `/proc/procsysdev/buffer`     | r--  | Text and hex dump of buffer contents      |
| `/proc/procsysdev/config`     | rw-  | Read: key=value config. Write: commands   |

Config write commands:
- `mode=normal` — set normal read/write mode
- `mode=readonly` — set read-only mode
- `clear` — empty the buffer

### /sys attributes

| Path                                          | Mode | Description            |
|-----------------------------------------------|------|------------------------|
| `/sys/class/procsysdev_class/procsysdev/buffer_size` | r-- | Buffer capacity (bytes) |
| `/sys/class/procsysdev_class/procsysdev/data_len`    | r-- | Current data length     |
| `/sys/class/procsysdev_class/procsysdev/mode`        | rw- | "normal" or "readonly"  |
| `/sys/class/procsysdev_class/procsysdev/clear`       | -w- | Write anything to clear |
| `/sys/class/procsysdev_class/procsysdev/stats`       | r-- | One-line stats summary  |

## Prerequisites

```bash
sudo apt install linux-headers-$(uname -r) build-essential  # Debian/Ubuntu
```

## Building

```bash
make             # Build kernel module
make test_app    # Build test program
```

## Loading and Testing

```bash
# Load
sudo insmod procsysdev.ko

# Quick check of all interfaces
make show

# Full test
sudo ./test_procsysdev

# Unload
sudo rmmod procsysdev
```

### Manual Shell Testing

```bash
# Write data to the device
echo "Hello world!" | sudo tee /dev/procsysdev

# View statistics via /proc
cat /proc/procsysdev/stats

# View buffer contents (with hex dump)
cat /proc/procsysdev/buffer

# Change mode via /proc
echo "mode=readonly" | sudo tee /proc/procsysdev/config
cat /proc/procsysdev/config

# Read/write via sysfs
cat /sys/class/procsysdev_class/procsysdev/mode
echo "normal" | sudo tee /sys/class/procsysdev_class/procsysdev/mode

# Clear buffer via sysfs
echo 1 | sudo tee /sys/class/procsysdev_class/procsysdev/clear

# Check data length
cat /sys/class/procsysdev_class/procsysdev/data_len
```

## Key Concepts Explained

### /proc vs /sys — When to Use Which

| Feature     | `/proc`                              | `/sys`                              |
|-------------|--------------------------------------|-------------------------------------|
| Purpose     | Process info + legacy kernel info    | Device/driver model attributes      |
| File format | Free-form text                       | One value per file                  |
| Read        | Can output multi-line, formatted     | Single value + newline              |
| Write       | Arbitrary commands                   | Single value                        |
| History     | Older, sometimes messy               | Modern, structured                  |
| Convention  | `/proc/<module_name>/`               | `/sys/class/<class>/<device>/`      |
| Use for     | Debug info, complex stats            | Configuration knobs, simple queries |

**Rule of thumb**: Use sysfs for structured configuration (one value per file).
Use procfs for complex diagnostic output.

### seq_file — The Right Way to Generate /proc Content

Never implement `/proc` reads with raw `copy_to_user`. Use `seq_file`:

```c
static int my_proc_show(struct seq_file *m, void *v)
{
    seq_printf(m, "counter: %d\n", counter);
    seq_printf(m, "status: %s\n", status_str);
    return 0;
}
```

`seq_file` handles:
- Buffer management (auto-grows if output is large)
- Partial reads (if user reads in small chunks)
- Seeking (supports `lseek`)
- EOF detection

The `single_open` helper is for simple single-page output. For iterating over
lists, use the full `seq_operations` (start/stop/next/show).

### proc_ops vs file_operations

Since Linux 5.6, `/proc` entries use `struct proc_ops` instead of `struct file_operations`.
The fields are named `proc_read`, `proc_write`, etc. instead of the generic names:

```c
static const struct proc_ops my_ops = {
    .proc_open    = my_open,
    .proc_read    = seq_read,       /* from seq_file */
    .proc_write   = my_write,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
};
```

### Sysfs Attribute Macros

The `DEVICE_ATTR_*` macros reduce boilerplate:

```c
/* Read-only: defines dev_attr_buffer_size with buffer_size_show() */
static DEVICE_ATTR_RO(buffer_size);

/* Read-write: defines dev_attr_mode with mode_show() + mode_store() */
static DEVICE_ATTR_RW(mode);

/* Write-only: defines dev_attr_clear with clear_store() */
static DEVICE_ATTR_WO(clear);
```

The naming convention is strict:
- `DEVICE_ATTR_RO(foo)` expects `foo_show(dev, attr, buf)`
- `DEVICE_ATTR_RW(foo)` expects `foo_show(...)` + `foo_store(dev, attr, buf, count)`
- `DEVICE_ATTR_WO(foo)` expects `foo_store(...)`

### sysfs_emit vs sprintf

Always use `sysfs_emit()` instead of `sprintf()` or `snprintf()` in sysfs show
functions:

```c
/* CORRECT */
return sysfs_emit(buf, "%d\n", value);

/* WRONG — possible buffer overflow */
return sprintf(buf, "%d\n", value);
```

`sysfs_emit` ensures you don't overflow the PAGE_SIZE buffer.

### Attribute Groups

Instead of creating sysfs files one by one, use attribute groups:

```c
static struct attribute *my_attrs[] = {
    &dev_attr_buffer_size.attr,
    &dev_attr_mode.attr,
    NULL,  /* sentinel */
};

static const struct attribute_group my_group = {
    .attrs = my_attrs,
};

/* Assign to class — created automatically with device_create() */
my_class->dev_groups = psd_attr_groups;
```

This is cleaner and ensures proper cleanup on module unload.

### sysfs_streq — String Comparison for sysfs

`sysfs_streq()` compares strings but ignores a trailing newline — essential because
`echo "value"` appends `\n`:

```c
/* "normal\n" matches "normal" */
if (sysfs_streq(buf, "normal"))
    ...
```

## Debugging Tips

```bash
# List all /proc entries for our driver
ls -la /proc/procsysdev/

# List all sysfs attributes
ls -la /sys/class/procsysdev_class/procsysdev/

# Watch kernel log while interacting
sudo dmesg -w

# Quick view of everything
make show

# Find our driver's device class
ls /sys/class/ | grep procsysdev
```

## Common Pitfalls

1. **Using sprintf in sysfs**: Can overflow the page-sized buffer. Always use
   `sysfs_emit()`.

2. **Multi-value sysfs files**: Sysfs convention is ONE value per file.
   If you need to output multiple values, use `/proc` or separate sysfs files.

3. **Missing proc_remove**: If you don't remove `/proc` entries on unload,
   accessing them will cause a kernel oops. Always clean up in `module_exit`.

4. **Forgetting the NULL sentinel**: Attribute arrays must end with NULL.
   Missing it causes the kernel to read garbage memory.

5. **Permission confusion**: `/proc` permissions are set in `proc_create()`.
   `/sys` permissions are set in `DEVICE_ATTR_*` macros (via the function name
   convention: `_RO` = 0444, `_WO` = 0200, `_RW` = 0644).

6. **File permissions for sysfs write**: Even with correct kernel permissions,
   you need `sudo` or appropriate user/group to write to sysfs.

## Exercises

1. **Add a `/proc` entry for module info** — Show module version, build date,
   kernel version, and uptime since load

2. **Implement seq_operations for iteration** — Create a `/proc` entry that
   iterates over a linked list of "events", displaying each as a table row

3. **Add a sysfs attribute group with a subdirectory** — Use `.name` in the
   attribute group to create a nested directory under the device

4. **Create a binary sysfs attribute** — Use `BIN_ATTR` for raw binary access
   to the buffer through sysfs (instead of text)

5. **Add kobject-based sysfs** — Create a standalone kobject under `/sys/kernel/`
   instead of attaching to a device class

## Next Steps

Congratulations on completing Level 2! You now understand:
- Event-driven I/O with poll/select/epoll
- Zero-copy memory mapping with mmap
- Exposing device state via /proc and /sys

Proceed to **Level 3** where you'll tackle:
- **Software interrupt simulation** — tasklets, workqueues, kernel timers
- **Virtual network driver** — net_device, sk_buff, packet TX/RX
