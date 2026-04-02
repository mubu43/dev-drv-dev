# Project 5: Memory-Mapped Device (mmap)

## Overview

This driver exposes a kernel buffer to user space via `mmap()`, enabling
**zero-copy** access. Instead of copying data back and forth with `read()`/`write()`
syscalls, user-space programs directly access the kernel buffer through pointer
operations. This is the pattern used by high-performance drivers: NICs (DPDK),
GPUs (DRM/KMS), framebuffers, and video capture devices.

### What You'll Learn

- Implementing the `mmap` file operation in a driver
- How `remap_pfn_range()` maps physical pages into user virtual address space
- Page-aligned memory allocation with `__get_free_pages()`
- Virtual-to-physical address translation (`virt_to_phys`)
- Zero-copy I/O and why it matters for performance
- VMA (Virtual Memory Area) management and flags

## Architecture

```
┌─────────────────────────────────────────┐
│            User Space                   │
│                                         │
│  char *mapped = mmap(..., fd, 0);       │
│                                         │
│  mapped[0] = 'H';   ← direct access    │
│  mapped[1] = 'i';   ← no syscall!      │
│       │                                 │
│       │ (page table maps to same        │
│       │  physical memory)               │
└───────┼─────────────────────────────────┘
        │
    ┌───┴───┐  Virtual → Physical page table mapping
    │       │
┌───┴───────┴───────────────────────────┐
│           mmapdev.ko                   │
│                                        │
│  ┌──────────────────────────────────┐  │
│  │  shared_buffer                    │  │
│  │  (4 pages = 16KB)                 │  │
│  │  Physically contiguous            │  │
│  │  Allocated with __get_free_pages  │  │
│  └──────────────────────────────────┘  │
│                                        │
│  mmapdev_mmap():                       │
│    pfn = virt_to_phys(buf) >> 12       │
│    remap_pfn_range(vma, ..., pfn, ...) │
└────────────────────────────────────────┘
```

The key insight: **both user space and kernel space point to the same physical pages**.
No data copying occurs.

## Files

| File              | Purpose                                          |
|-------------------|--------------------------------------------------|
| `mmapdev.c`       | Kernel module with mmap + read/write + ioctl     |
| `Makefile`        | Build system                                      |
| `test_mmapdev.c`  | Test: mmap, read/write comparison, benchmark     |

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
sudo insmod mmapdev.ko
sudo ./test_mmapdev
sudo rmmod mmapdev
```

### Expected Output

```
=== Memory-Mapped Device Test ===

[OK] Opened /dev/mmapdev

--- Test 1: Device Info ---
  Buffer size:  16384 bytes
  Page size:    4096 bytes
  Num pages:    4
  Phys address: 0x...

--- Test 2: mmap() the Device ---
[OK] mmap'd 16384 bytes at user address 0x7f...

--- Test 3: Write via mmap, Read via read() ---
  mmap write: "Written directly via mmap pointer!"
  read() got:  "Written directly via mmap pointer!" (35 bytes)
  [PASS] mmap and read() see the same data.

--- Test 4: Write via write(), Read via mmap ---
  write():     "Written via write() syscall!"
  mmap read:   "Written via write() syscall!"
  [PASS] write() and mmap see the same data.

--- Test 5: Pattern Fill via mmap ---
  Filled 16384 bytes with pattern.
  Verification: 0 errors
  [PASS] Pattern verified.

--- Test 6: Performance (mmap vs syscall) ---
  write() syscall: ~500 ns/op
  mmap memcpy:     ~50 ns/op
  Speedup:         ~10x
```

## Key Concepts Explained

### What is mmap?

`mmap()` creates a mapping between a user-space virtual address range and some
backing store (file, device, or anonymous memory). For device drivers, it maps
kernel memory directly into the process's address space:

```c
/* User space */
void *ptr = mmap(NULL,       /* Let kernel choose address */
                 size,       /* How many bytes to map */
                 PROT_READ | PROT_WRITE,  /* Permissions */
                 MAP_SHARED, /* Changes visible to others */
                 fd,         /* File descriptor of device */
                 0);         /* Offset into the device */

/* Now ptr points directly at the kernel buffer — no copies! */
ptr[0] = 'A';  /* This writes directly to the kernel buffer */
```

### Page Frame Numbers (PFN)

Memory is managed in **pages** (typically 4KB). A PFN is the index of a physical
page in memory:

```
Physical address 0x0000_0000 → PFN 0
Physical address 0x0000_1000 → PFN 1
Physical address 0x0010_0000 → PFN 256

PFN = physical_address >> PAGE_SHIFT   (PAGE_SHIFT = 12 for 4KB pages)
```

`remap_pfn_range()` tells the page table: "map user virtual address X to
physical PFN Y".

### remap_pfn_range Explained

```c
int remap_pfn_range(
    struct vm_area_struct *vma,  /* The user's virtual memory area */
    unsigned long addr,          /* User-space start address = vma->vm_start */
    unsigned long pfn,           /* Physical page frame number */
    unsigned long size,          /* Size in bytes (page-aligned) */
    pgprot_t prot                /* Page protection = vma->vm_page_prot */
);
```

After this call, accessing `addr` in user space goes directly to the physical
page identified by `pfn`. No page fault handler, no copy.

### Memory Allocation for mmap

The buffer MUST be:
- **Page-aligned**: Starts at a page boundary
- **Physically contiguous**: Required by `remap_pfn_range` (which maps a contiguous range of PFNs)

We use `__get_free_pages()` which guarantees both:

```c
shared_buffer = (char *)__get_free_pages(GFP_KERNEL | __GFP_ZERO,
                                          get_order(BUFFER_SIZE));
```

`get_order(16384)` returns 2 (meaning 2^2 = 4 pages).

Alternatives for larger or non-contiguous buffers:
- `vmalloc_user()` + `remap_vmalloc_range()` — non-contiguous, easier for large buffers
- `dma_alloc_coherent()` — for DMA-capable memory
- `alloc_pages()` — lower-level page allocation

### Zero-Copy: Why It Matters

Traditional I/O (read/write):
```
User buffer ←── copy_to_user ←── Kernel buffer ←── Hardware
         1 copy                     1 copy
```

mmap (zero-copy):
```
User pointer ──────────────────→ Kernel buffer ←── Hardware
              same physical pages    1 copy (or DMA)
```

For high-throughput scenarios (networking, video, audio), eliminating copies
can double or triple performance.

### MAP_SHARED vs MAP_PRIVATE

| Flag          | Behavior                                          |
|---------------|---------------------------------------------------|
| `MAP_SHARED`  | Changes visible to kernel and other mappings      |
| `MAP_PRIVATE` | Copy-on-write: changes are process-private         |

For device drivers, always use `MAP_SHARED` — you want user space and kernel
to see the same data.

### VMA Flags

```c
vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);
```

- `VM_DONTEXPAND`: Prevent `mremap()` from expanding the mapping beyond our buffer
- `VM_DONTDUMP`: Exclude from core dumps (security — don't leak device memory)

## Debugging Tips

```bash
# Check the mapping in a running process
cat /proc/<pid>/maps | grep mmapdev

# See allocated pages in kernel log
sudo dmesg | grep mmapdev

# Verify physical address
sudo cat /proc/iomem

# Page info
getconf PAGESIZE    # Usually 4096
```

## Common Pitfalls

1. **Non-page-aligned buffer**: `mmap` works in whole pages. If your buffer isn't
   page-aligned, `remap_pfn_range` will map incorrect memory. Use `__get_free_pages`
   or `vmalloc_user`.

2. **Using kmalloc for large mmap buffers**: `kmalloc` doesn't guarantee physical
   contiguity for large allocations. Use `__get_free_pages` instead.

3. **Forgetting to free pages**: Must use `free_pages()` with the same order as
   allocation. Regular `kfree()` won't work for `__get_free_pages()`.

4. **MAP_PRIVATE with device mmap**: User changes won't be visible to the kernel.
   Always use `MAP_SHARED` for device mappings.

5. **Buffer overflow via mmap**: Always validate the requested mapping size against
   your actual buffer size. An attacker could try to map beyond your buffer.

6. **Missing munmap**: While the kernel cleans up on process exit, explicitly
   `munmap()` when done to release the mapping.

## Exercises

1. **Add write notification** — Implement a mechanism (e.g., ioctl or poll) so the
   kernel knows when user space has written new data to the mapped buffer

2. **Implement partial mapping** — Allow mapping a subset of pages (non-zero offset
   to mmap) and verify correct data

3. **Add a second buffer** — Create two mappable regions (e.g., a "control" page
   and a "data" region) selected by the mmap offset

4. **Use vmalloc_user** — Rewrite the allocation using `vmalloc_user()` and
   `remap_vmalloc_range()` to support larger, non-contiguous buffers

5. **Shared memory between processes** — Open and mmap the device in two separate
   processes and demonstrate that writes from one are visible in the other

## Next Steps

Move on to **Project 6: /proc and /sys Interface Driver** to learn how to expose
device state and configuration through the `/proc` and `/sys` filesystems.
