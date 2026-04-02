# Project 9: QEMU edu PCI Device Driver

A complete Linux PCI driver for the QEMU **edu** educational device — a virtual PCI device
built into QEMU specifically for learning kernel driver development.

## What You'll Learn

- PCI device driver lifecycle (probe/remove)
- MMIO (Memory-Mapped I/O) register access
- Interrupt handling (IRQ) with shared interrupt lines
- DMA (Direct Memory Access) — coherent buffer allocation and transfer
- Integrating PCI devices with the character device subsystem
- sysfs attribute creation for PCI-backed devices

## Prerequisites

- Linux kernel headers installed
- QEMU with KVM support: `sudo apt install qemu-system-x86`
- A Linux VM image (or nested VM capability)

## Architecture

```
┌────────────────────────────────────────────────────────────────┐
│                        User Space                              │
│                                                                │
│   test_edu.c ─────── open/read/write/ioctl ──────▶ /dev/edu0  │
│                                                     │          │
│   cat /sys/class/edu_class/edu0/identification      │          │
│                                                     │          │
├─────────────────────────────────────────────────────┼──────────┤
│                        Kernel Space                  │          │
│                                                     ▼          │
│   ┌─────────────────────────────────────────────────────┐      │
│   │              edu_driver.ko                          │      │
│   │                                                     │      │
│   │  ┌──────────┐ ┌──────────┐ ┌──────────┐            │      │
│   │  │ Char Dev │ │  Sysfs   │ │   IRQ    │            │      │
│   │  │ (fops)   │ │ (attrs)  │ │ Handler  │            │      │
│   │  └────┬─────┘ └────┬─────┘ └────┬─────┘            │      │
│   │       │             │            │                  │      │
│   │       ▼             ▼            ▼                  │      │
│   │  ┌─────────────────────────────────────────┐        │      │
│   │  │         PCI Subsystem Interface         │        │      │
│   │  │  pci_driver: probe(), remove()          │        │      │
│   │  │  MMIO: pci_iomap → ioread/iowrite       │        │      │
│   │  │  DMA:  dma_alloc_coherent               │        │      │
│   │  └────────────────┬────────────────────────┘        │      │
│   └───────────────────┼─────────────────────────────────┘      │
│                       │                                        │
├───────────────────────┼────────────────────────────────────────┤
│                       ▼                                        │
│   ┌─────────────────────────────────────────────────────┐      │
│   │            QEMU edu Virtual PCI Device              │      │
│   │               PCI ID: 1234:11e8                     │      │
│   │                                                     │      │
│   │   BAR 0 (1MB MMIO)                                  │      │
│   │   ┌──────────────────────────────────────┐          │      │
│   │   │ 0x00: Identification   (RO)         │          │      │
│   │   │ 0x04: Liveness check   (RW)         │          │      │
│   │   │ 0x08: Factorial engine (RW)         │          │      │
│   │   │ 0x20: Status register  (RW)         │          │      │
│   │   │ 0x24: IRQ status       (RO)         │          │      │
│   │   │ 0x60: IRQ raise        (WO)         │          │      │
│   │   │ 0x64: IRQ acknowledge  (WO)         │          │      │
│   │   │ 0x80: DMA source addr  (RW, 64-bit) │          │      │
│   │   │ 0x88: DMA dest addr    (RW, 64-bit) │          │      │
│   │   │ 0x90: DMA count        (RW, 64-bit) │          │      │
│   │   │ 0x98: DMA command      (RW, 64-bit) │          │      │
│   │   │ 0x40000: DMA buffer    (4KB)         │          │      │
│   │   └──────────────────────────────────────┘          │      │
│   └─────────────────────────────────────────────────────┘      │
└────────────────────────────────────────────────────────────────┘
```

## Files

| File | Description |
|------|-------------|
| `edu_driver.c` | Main kernel module — PCI driver with MMIO, IRQ, DMA, char dev |
| `edu_ioctl.h` | Shared ioctl definitions (kernel + user space) |
| `test_edu.c` | User-space test program exercising all driver features |
| `Makefile` | Build system with load/unload/test targets |
| `run_qemu.sh` | Helper script to launch QEMU with the edu device |

## Why PCI Drivers Matter

Every high-performance device you use daily — network cards, SSDs, GPUs — is a
PCI device. The patterns in this project are the **exact same patterns** used in
production drivers throughout the Linux kernel:

| This Project (edu) | Real-World Driver | Same Pattern |
|---------------------|-------------------|--------------|
| `pci_enable_device()` | e1000e NIC driver | Every PCI driver calls this first |
| `pci_iomap(pdev, 0, 0)` | NVMe SSD driver | Map BAR 0 to access registers |
| `ioread32(mmio + REG)` | Intel i915 GPU | Read device registers via MMIO |
| `request_irq(pdev->irq, ...)` | virtio-net | Handle hardware interrupts |
| `dma_alloc_coherent()` | Intel e1000 | Allocate DMA-accessible buffers |
| goto-chain error handling | All PCI drivers | Standard probe cleanup pattern |

The edu device is intentionally simple — it strips away protocol complexity
(no TCP/IP, no NVMe command sets, no GPU shader pipelines) so you can focus
purely on the **PCI driver framework** itself.

## The PCI Bus: How Hardware Discovery Works

Before diving into code, understand what happens at boot:

```
 Power On
    │
    ▼
 BIOS/UEFI scans PCI bus
    │  Reads config space of every slot
    │  Assigns memory regions (BARs), IRQ lines
    │
    ▼
 Linux kernel PCI subsystem
    │  Walks the bus, creates struct pci_dev for each device
    │  Reads vendor/device IDs from config space
    │
    ▼
 For each pci_dev, kernel checks all registered pci_drivers
    │  Compares pci_dev IDs against each driver's id_table
    │
    ▼
 Match found! (vendor=0x1234, device=0x11e8)
    │  Kernel calls YOUR probe() function
    │  Passes you the pci_dev struct
    │
    ▼
 probe() sets up the device
    │  Enable device → request BAR → map MMIO → setup DMA → request IRQ
    │  Create /dev/edu0 for user space
    │
    ▼
 Device is ready!
```

This is fundamentally different from character devices in Levels 1-3, where
YOU created the device manually. Here, the **PCI bus discovers hardware** and
the kernel **automatically matches it to your driver**.

### PCI Address Spaces

A PCI device lives in three distinct address spaces. Understanding which
one you're in at any given moment is critical:

| Address Space | What It Contains | How You Access It | When to Use |
|---------------|-----------------|-------------------|-------------|
| **Configuration Space** | Vendor ID, Device ID, BAR addresses, IRQ line, capabilities | `pci_read_config_dword()`, `lspci` | Device identification, setup |
| **MMIO Space (BARs)** | Device-specific registers, buffers | `ioread32()` / `iowrite32()` on mapped region | All runtime device interaction |
| **System RAM** | DMA buffers | Normal pointers (kernel virtual addresses) | Data transfer via DMA |

```
 ┌─────────────────────────────────────────────────────────┐
 │                  PCI Configuration Space                 │
 │  (256 bytes, standardized by PCI spec)                  │
 │                                                         │
 │  Offset 0x00: Vendor ID = 0x1234                        │
 │  Offset 0x02: Device ID = 0x11e8                        │
 │  Offset 0x04: Command register (bus master enable, etc) │
 │  Offset 0x10: BAR 0 = 0xfeba0000 ◄── assigned by BIOS  │
 │  Offset 0x3C: Interrupt Line = 11                       │
 │                                                         │
 │  Access: pci_read_config_dword(pdev, 0x10, &bar0)      │
 │          lspci -d 1234:11e8 -x                          │
 └─────────────────────────────────────────────────────────┘
                         │
                   BAR 0 points to
                         │
                         ▼
 ┌─────────────────────────────────────────────────────────┐
 │              MMIO Region (1MB at 0xfeba0000)            │
 │  (device-specific, defined by edu hardware spec)        │
 │                                                         │
 │  0x00: ID register       0x80: DMA src addr            │
 │  0x04: Liveness           0x88: DMA dst addr            │
 │  0x08: Factorial          0x90: DMA count               │
 │  0x20: Status             0x98: DMA command             │
 │  0x24: IRQ status         0x40000: DMA buffer (4KB)     │
 │  0x60: IRQ raise                                        │
 │  0x64: IRQ ack                                          │
 │                                                         │
 │  Access: ioread32(edu->mmio + EDU_REG_ID)               │
 │          (after pci_iomap maps physical → virtual)      │
 └─────────────────────────────────────────────────────────┘
```

## Key Concepts

### PCI Device Discovery

Unlike platform or character devices, PCI devices are discovered automatically
by the PCI bus. The kernel matches devices to drivers using a **PCI ID table**:

```c
static const struct pci_device_id edu_pci_ids[] = {
    { PCI_DEVICE(0x1234, 0x11e8) },  /* QEMU edu device */
    { 0 }                             /* Sentinel */
};
MODULE_DEVICE_TABLE(pci, edu_pci_ids);
```

When the kernel finds a PCI device with vendor=0x1234, device=0x11e8,
it calls your **probe()** function. When the device is removed or the
module unloaded, it calls **remove()**.

### Base Address Registers (BARs)

PCI devices expose memory or I/O regions through 6 BARs (BAR 0-5).
The edu device uses BAR 0 for a 1MB MMIO region:

```c
/* Request ownership of BAR 0 */
pci_request_region(pdev, 0, "edu");

/* Map it into kernel virtual address space */
void __iomem *mmio = pci_iomap(pdev, 0, 0);

/* Now we can access registers */
u32 id = ioread32(mmio + 0x00);  /* Read identification */
iowrite32(42, mmio + 0x08);      /* Start factorial(42) */
```

**Important**: Always use `ioread32()`/`iowrite32()` — never dereference
MMIO pointers directly. The `__iomem` annotation helps sparse catch mistakes.

### Interrupt Handling

The edu device supports INTx (legacy) interrupts. The driver registers
an interrupt handler during probe:

```c
request_irq(pdev->irq, edu_irq_handler, IRQF_SHARED, "edu", edu);
```

- `IRQF_SHARED` — PCI interrupts are typically shared with other devices
- Must check `IRQ_STATUS` register to confirm the interrupt is ours
- Must acknowledge the interrupt (write to `IRQ_ACK`)
- Return `IRQ_HANDLED` if we handled it, `IRQ_NONE` if not

```
 User writes 12 to /dev/edu0
        │
        ▼
 Driver: iowrite32(12, factorial_reg)
 Driver: enable IRQ in status register
        │
        ▼
 edu device computes 12! = 479001600
 edu device: raises interrupt (IRQ line)
        │
        ▼
 Kernel: calls edu_irq_handler()
 Handler: reads IRQ_STATUS → bit 0 set
 Handler: writes IRQ_ACK to clear
 Handler: sets fact_done = true
 Handler: wake_up_interruptible()
        │
        ▼
 User reads from /dev/edu0
 Driver: ioread32(factorial_reg) → 479001600
```

### DMA (Direct Memory Access)

DMA lets the device read/write system RAM directly, without CPU involvement:

```c
/* 1. Enable bus mastering — allows device to initiate memory transfers */
pci_set_master(pdev);

/* 2. Set DMA address mask — edu device uses 28-bit addresses */
dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(28));

/* 3. Allocate a coherent DMA buffer (CPU and device see same data) */
void *buf = dma_alloc_coherent(&pdev->dev, 4096, &dma_handle, GFP_KERNEL);
/*  buf        = kernel virtual address (for CPU access)
 *  dma_handle = bus/physical address (for device programming) */
```

DMA transfer flow:
```
 CPU: copies user data into DMA buffer (memcpy)
 CPU: programs device DMA registers:
      SRC  = dma_handle (physical addr of our buffer)
      DST  = 0x40000    (device's internal buffer offset)
      COUNT = byte count
      CMD  = START | IRQ
        │
        ▼
 Device: reads from system RAM via bus mastering
 Device: writes to internal buffer at 0x40000
 Device: raises IRQ when done
        │
        ▼
 CPU: IRQ handler wakes up waiting thread
 CPU: data is now in the device's buffer
```

### Probe/Remove Error Handling Pattern

PCI probe functions use the **goto chain** pattern for cleanup on error:

```c
static int edu_probe(struct pci_dev *pdev, ...)
{
    ret = pci_enable_device(pdev);
    if (ret) return ret;

    ret = pci_request_region(pdev, 0, "edu");
    if (ret) goto err_disable;     /* undo enable */

    edu->mmio = pci_iomap(pdev, 0, 0);
    if (!edu->mmio) goto err_release; /* undo request_region */

    /* ... more init ... */
    return 0;

err_release:
    pci_release_region(pdev, 0);
err_disable:
    pci_disable_device(pdev);
    return ret;
}
```

The **remove** function undoes everything in reverse order.

### MMIO vs Port I/O

PCI devices can use two access methods. This table clarifies which and why:

| Feature | MMIO (Memory-Mapped I/O) | Port I/O (PIO) |
|---------|-------------------------|----------------|
| **Mechanism** | Device registers mapped into memory address space | Device uses separate I/O address space (x86 `in`/`out` instructions) |
| **Access functions** | `ioread32()` / `iowrite32()` | `inl()` / `outl()` |
| **Speed** | Fast — uses normal memory bus | Slow — serialized, single-byte capable |
| **BAR type** | Memory BAR (bit 0 = 0) | I/O BAR (bit 0 = 1) |
| **Mapping** | `pci_iomap()` or `ioremap()` | `pci_iomap()` (handles both) |
| **Modern usage** | **Preferred** — all modern devices | Legacy — mostly old ISA/x86 devices |
| **edu device** | ✅ Uses this (BAR 0 is memory) | ❌ Not used |

**Rule of thumb**: Always use `pci_iomap()` + `ioread32()` — they handle both MMIO
and Port I/O transparently. Never use `readl()`/`writel()` directly on new code
(they exist for legacy reasons and don't handle I/O BARs).

### INTx vs MSI Interrupts

| Feature | INTx (Legacy) | MSI | MSI-X |
|---------|--------------|-----|-------|
| **Mechanism** | Shared physical wire | PCI write to special address | Like MSI but more vectors |
| **Shared?** | Yes — must check if interrupt is ours | No — dedicated | No — dedicated |
| **Vectors** | 1 | 1-32 | 1-2048 |
| **Setup** | `request_irq(pdev->irq, ...)` | `pci_alloc_irq_vectors()` + `pci_irq_vector()` | Same as MSI |
| **Performance** | Slower (shared, level-triggered) | Faster (edge-triggered, no sharing overhead) | Best (multiple queues) |
| **edu device** | ✅ Used in this driver | ✅ Supported (exercise) | ❌ Not supported |

Our driver uses INTx because it's simpler to understand first. The MSI exercise
lets you see the improvement.

### Coherent vs Streaming DMA

| Feature | Coherent DMA (used here) | Streaming DMA |
|---------|-------------------------|---------------|
| **API** | `dma_alloc_coherent()` | `dma_map_single()` / `dma_unmap_single()` |
| **Lifetime** | Long-lived (allocated once in probe) | Per-transfer (map before, unmap after) |
| **Cache** | CPU and device always see same data | Must explicitly sync (`dma_sync_*`) |
| **Performance** | Slightly slower (uncacheable on some arches) | Faster for large streaming transfers |
| **Use case** | Control structures, descriptors, small buffers | Network packet buffers, disk I/O buffers |
| **edu device** | ✅ 4KB DMA buffer | — |

### Key API Functions — Parameter by Parameter

#### `pci_enable_device(pdev)`
```c
int pci_enable_device(struct pci_dev *pdev);
```
- Wakes up the device (power state D0)
- Enables I/O and memory access in PCI command register
- Must be called **first** in probe, before accessing any BARs
- Returns 0 on success, negative errno on failure
- Undo with: `pci_disable_device(pdev)`

#### `pci_request_region(pdev, bar, name)`
```c
int pci_request_region(struct pci_dev *pdev, int bar, const char *name);
```
| Parameter | Value in our driver | Meaning |
|-----------|-------------------|---------|
| `pdev` | from probe arg | The PCI device |
| `bar` | `0` | Which BAR to claim (0-5) |
| `name` | `"edu"` | Shows in `/proc/iomem` for debugging |
- Claims exclusive ownership — prevents other drivers from using the same region
- Undo with: `pci_release_region(pdev, 0)`

#### `pci_iomap(pdev, bar, maxlen)`
```c
void __iomem *pci_iomap(struct pci_dev *pdev, int bar, unsigned long maxlen);
```
| Parameter | Value in our driver | Meaning |
|-----------|-------------------|---------|
| `pdev` | from probe arg | The PCI device |
| `bar` | `0` | Which BAR to map |
| `maxlen` | `0` | 0 = map entire BAR (1MB for edu) |
- Returns a `__iomem` pointer — CPU virtual address pointing at device registers
- Works for both MMIO and Port I/O BARs (abstracts the difference)
- Undo with: `pci_iounmap(pdev, edu->mmio)`

#### `dma_alloc_coherent(dev, size, handle, flags)`
```c
void *dma_alloc_coherent(struct device *dev, size_t size,
                         dma_addr_t *dma_handle, gfp_t flags);
```
| Parameter | Value in our driver | Meaning |
|-----------|-------------------|---------|
| `dev` | `&pdev->dev` | Parent device (for IOMMU) |
| `size` | `4096` | Buffer size in bytes |
| `dma_handle` | `&edu->dma_handle` | OUTPUT: bus address for device to use |
| `flags` | `GFP_KERNEL` | Can sleep (we're in probe, process context) |
- Returns TWO things: kernel virtual address (return value) AND bus address (via pointer)
- CPU uses the virtual address; device uses the bus address
- Undo with: `dma_free_coherent(&pdev->dev, 4096, edu->dma_buf, edu->dma_handle)`

## QEMU Setup

### Starting QEMU with the edu Device

The edu device is built into QEMU. Add `-device edu` to your QEMU command:

```bash
# If you have a disk image:
qemu-system-x86_64 -m 1G -enable-kvm \
    -hda your_vm.qcow2 \
    -device edu \
    -nographic -serial mon:stdio

# Or use the included helper:
./run_qemu.sh /path/to/your_vm.qcow2
```

### Verifying the edu Device

Inside the VM:
```bash
# Should show: "Unclassified device [00ff]: Device 1234:11e8"
lspci -d 1234:11e8 -v

# Detailed BAR info:
lspci -d 1234:11e8 -vvv | grep -A5 "Region 0"
```

### Creating a Test VM (if you don't have one)

```bash
# Alpine Linux is tiny (~60MB ISO) and perfect for driver testing:
wget https://dl-cdn.alpinelinux.org/alpine/v3.19/releases/x86_64/alpine-virt-3.19.0-x86_64.iso
qemu-img create -f qcow2 alpine.qcow2 2G

# Install Alpine:
qemu-system-x86_64 -m 512 -enable-kvm \
    -hda alpine.qcow2 \
    -cdrom alpine-virt-3.19.0-x86_64.iso \
    -boot d -nographic -serial mon:stdio

# Inside Alpine, run: setup-alpine
# After install, boot with edu device:
qemu-system-x86_64 -m 512 -enable-kvm \
    -hda alpine.qcow2 \
    -device edu \
    -nographic -serial mon:stdio

# Install build dependencies:
apk add linux-virt-dev gcc make
```

## Building & Testing

```bash
# Build the kernel module
make

# Build the test program
make test_app

# Load the module (inside VM with edu device)
sudo insmod edu_driver.ko

# Verify
sudo dmesg | tail -20
ls -la /dev/edu0

# Run tests
sudo ./test_edu -v

# Check sysfs
cat /sys/class/edu_class/edu0/identification
cat /sys/class/edu_class/edu0/liveness
cat /sys/class/edu_class/edu0/status
cat /sys/class/edu_class/edu0/irq_count

# Unload
sudo rmmod edu_driver
```

## MMIO Register Map

| Offset | Size | Access | Description |
|--------|------|--------|-------------|
| `0x00` | 4 | RO | Identification: `0xRRrr00ed` (major.minor version) |
| `0x04` | 4 | RW | Liveness: write X, read back ~X (bitwise complement) |
| `0x08` | 4 | RW | Factorial: write N to start, read result when status clears |
| `0x20` | 4 | RW | Status: bit 0 = computing, bit 7 = IRQ enable |
| `0x24` | 4 | RO | IRQ status: bit 0 = factorial done, bit 8 = DMA done |
| `0x60` | 4 | WO | IRQ raise: set bits to trigger software interrupt |
| `0x64` | 4 | WO | IRQ acknowledge: set bits to clear pending interrupts |
| `0x80` | 8 | RW | DMA source address |
| `0x88` | 8 | RW | DMA destination address |
| `0x90` | 8 | RW | DMA transfer byte count |
| `0x98` | 8 | RW | DMA command: bit 0 = start, bit 1 = from-device, bit 2 = IRQ |
| `0x40000` | 4096 | RW | DMA device buffer |

## Device Interface Summary

| Interface | Path | Operations |
|-----------|------|------------|
| Char dev | `/dev/edu0` | `read` (factorial result), `write` (start factorial), `ioctl` |
| Sysfs | `/sys/class/edu_class/edu0/` | `identification`, `liveness`, `status`, `irq_count` |

### IOCTL Commands

| Command | Direction | Description |
|---------|-----------|-------------|
| `EDU_IOCTL_GET_ID` | Read | Get device identification word |
| `EDU_IOCTL_LIVENESS` | Read/Write | Write value, read complement |
| `EDU_IOCTL_GET_STATUS` | Read | Get status register |
| `EDU_IOCTL_DMA_TO_DEV` | Write | DMA data from RAM to device buffer |
| `EDU_IOCTL_DMA_FROM_DEV` | Read/Write | DMA data from device buffer to RAM |
| `EDU_IOCTL_RAISE_IRQ` | Write | Raise a software interrupt |

## Expected Test Output

When running `sudo ./test_edu -v` on a QEMU VM with `-device edu`:

```
==========================================
  QEMU edu PCI Device Driver Tests
==========================================

Checking for edu PCI device...
  Found: 00:04.0 Unclassified device [00ff]: Device 1234:11e8 (rev 10)

--- Test 1: Device Identification ---
  Raw ID = 0x010000ed
  Device: edu v1.0 (magic=0x00ed)
  [PASS] identification

--- Test 2: Liveness Check ---
  input=0x00000000  output=0xffffffff  expected=0xffffffff  OK
  input=0x00000001  output=0xfffffffe  expected=0xfffffffe  OK
  input=0xdeadbeef  output=0x21524110  expected=0x21524110  OK
  input=0x12345678  output=0xedcba987  expected=0xedcba987  OK
  input=0xffffffff  output=0x00000000  expected=0x00000000  OK
  [PASS] liveness

--- Test 3: Factorial Computation ---
  factorial(0) = 1 (expected 1) OK
  factorial(1) = 1 (expected 1) OK
  factorial(5) = 120 (expected 120) OK
  factorial(10) = 3628800 (expected 3628800) OK
  factorial(12) = 479001600 (expected 479001600) OK
  [PASS] factorial

--- Test 4: Status Register ---
  Status = 0x80 (computing=0, irq_enabled=1)
  [PASS] status

--- Test 5: DMA Round-Trip ---
  Sending 57 bytes to device via DMA...
  DMA to device: OK
  Reading 57 bytes from device via DMA...
  DMA from device: OK
  Data: "Hello from DMA! This is the QEMU edu device driver test."
  [PASS] dma_roundtrip
  Testing full 4KB DMA transfer...
  [PASS] dma_4k_roundtrip

--- Test 6: Software IRQ ---
  Raised IRQ with value 0x1
  Total IRQ count: 7
  [PASS] raise_irq

--- Test 7: Sysfs Interface ---
  identification = 0x010000ed (version 1.0)
  liveness = wrote=0xdeadbeef read=0x21524110 expected=0x21524110 PASS
  status = 0x80 (computing=0, irq_enable=1)
  irq_count = 7
  [PASS] sysfs

==========================================
  Results: 8 passed, 0 failed
==========================================
```

And in `dmesg` you'll see:
```
[  42.100] edu: driver initialized (major=240)
[  42.101] edu 0000:00:04.0: probing PCI device 0000:00:04.0
[  42.101] edu 0000:00:04.0: edu device found: ID=0x010000ed (v1.0)
[  42.101] edu 0000:00:04.0: DMA buffer: virt=... bus=0x0xxxxxxx
[  42.101] edu 0000:00:04.0: using IRQ 11
[  42.101] edu 0000:00:04.0: edu driver loaded successfully
[  42.200] edu: device opened
[  42.200] edu: factorial(0) computation started
[  42.250] edu: factorial(1) computation started
...
[  42.500] edu: DMA to device complete (57 bytes)
[  42.501] edu: DMA from device complete (57 bytes)
...
[  42.600] edu: device closed
```

## Common Pitfalls

1. **Forgetting `pci_enable_device()` before BAR access**
   The device is in a low-power state at boot. Trying to access MMIO before
   enabling it will silently read `0xffffffff` for every register — a classic
   "everything is all-ones" symptom.

2. **Wrong BAR index**
   The edu device uses BAR 0, but other devices may use different BARs.
   Always check `lspci -vvv` to see which BAR has your region. If you map
   the wrong BAR, you'll get garbage or a kernel oops.

3. **Dereferencing `__iomem` pointers directly**
   ```c
   // WRONG: Direct pointer dereference
   u32 val = *(edu->mmio + REG);           // May break on non-x86!

   // CORRECT: Use accessor functions
   u32 val = ioread32(edu->mmio + REG);     // Portable, handles barriers
   ```
   The `sparse` checker (`make C=1`) will catch `__iomem` misuse.

4. **DMA with kernel virtual addresses**
   ```c
   // WRONG: Device cannot use virtual addresses
   edu_write64(edu, DMA_SRC, (u64)edu->dma_buf);

   // CORRECT: Use the bus/physical address
   edu_write64(edu, DMA_SRC, edu->dma_handle);
   ```
   The device sits on the PCI bus and uses **bus addresses**, not CPU
   virtual addresses. `dma_alloc_coherent()` gives you both.

5. **Forgetting to acknowledge interrupts**
   If you don't write to the IRQ ACK register, the interrupt stays asserted.
   On INTx (level-triggered), this causes an **interrupt storm** — the handler
   fires continuously, freezing the system.

6. **Cleanup order in `remove()` doesn't mirror `probe()`**
   Resources must be released in **reverse order** of acquisition. If you
   free the MMIO mapping before freeing the IRQ, the IRQ handler might fire
   and access unmapped memory → kernel panic.
   ```
   probe() order:   enable → request_region → iomap → DMA → IRQ → cdev
   remove() order:  cdev → IRQ → DMA → iounmap → release_region → disable
   ```

7. **Assuming DMA mask is 64-bit**
   The edu device only supports 28-bit DMA addresses (256MB). If you skip
   `dma_set_mask_and_coherent()`, the kernel might allocate a buffer at a
   high physical address the device can't reach → DMA silently corrupts
   memory or transfers garbage.

8. **Not enabling bus mastering for DMA**
   `pci_set_master(pdev)` sets bit 2 in the PCI command register. Without
   it, the device physically cannot initiate memory reads/writes on the bus.
   DMA commands will simply do nothing.

## Debugging Tips

```bash
# Watch all kernel messages from edu driver:
sudo dmesg -wH | grep edu

# Check PCI configuration space:
sudo lspci -d 1234:11e8 -vvv

# View assigned resources (BARs, IRQ):
cat /proc/iomem | grep edu
cat /proc/interrupts | grep edu

# Monitor IRQ activity in real time:
watch -n1 'cat /proc/interrupts | grep edu'

# Check PCI command register (bus mastering, I/O and memory enabled):
sudo lspci -d 1234:11e8 -vvv | grep "Control:"
# Should show: I/O+ Mem+ BusMaster+

# Read raw config space (hex dump):
sudo lspci -d 1234:11e8 -xxx

# View sysfs PCI device info:
ls /sys/bus/pci/devices/0000:00:04.0/
cat /sys/bus/pci/devices/0000:00:04.0/resource  # BAR addresses

# QEMU monitor (press Ctrl+A then C):
# (qemu) info pci        — show PCI devices
# (qemu) info irq        — show interrupt stats
# (qemu) info qtree      — show device tree

# If DMA times out, check:
# 1. Bus mastering enabled: lspci shows BusMaster+
# 2. DMA mask correct (28-bit for edu)
# 3. IRQ handler registered: cat /proc/interrupts | grep edu
# 4. QEMU edu device present: lspci -d 1234:11e8
```

## Exercises

1. **MSI Interrupts**: Modify the driver to use MSI instead of INTx
   (`pci_alloc_irq_vectors`, `pci_irq_vector`). Compare interrupt latency.

2. **Multiple Devices**: Modify the driver to handle multiple edu devices
   simultaneously (use `ida_alloc` for minor numbers, `edu0`, `edu1`, etc).

3. **Blocking Factorial**: Make `write()` block until the factorial
   completes (like synchronous API), instead of fire-and-forget.

4. **DMA Stress Test**: Write a test that does rapid consecutive DMA
   transfers and verify data integrity (detect race conditions).

5. **procfs Interface**: Add a `/proc/edu/info` file that shows the complete
   device state in a human-readable format using seq_file.

6. **Streaming DMA**: Replace `dma_alloc_coherent` with `dma_map_single`/
   `dma_unmap_single` for per-transfer mapping. Add proper `dma_sync_*`
   calls and compare the two approaches.

## How This Maps to Real Drivers

To see these exact same patterns in production Linux kernel code:

| Concept | Real Driver to Study | File in kernel source |
|---------|---------------------|----------------------|
| PCI probe/remove | Intel e1000e NIC | `drivers/net/ethernet/intel/e1000e/netdev.c` |
| MMIO register access | virtio-pci | `drivers/virtio/virtio_pci_modern.c` |
| DMA ring buffers | Intel e1000 | `drivers/net/ethernet/intel/e1000/e1000_main.c` |
| MSI-X with multiple queues | Intel ixgbe 10GbE | `drivers/net/ethernet/intel/ixgbe/ixgbe_main.c` |
| NVMe command submission | NVMe block driver | `drivers/nvme/host/pci.c` |

Try reading `e1000_probe()` in the kernel source — you'll recognize every
single step from our `edu_probe()`, just with more hardware-specific details.

## Next Steps

Proceed to **Project 10: Build Your Own QEMU Device + Driver** where you'll
design the hardware side too — creating a custom virtual PCI device inside
QEMU with your own register layout, then writing a matching Linux driver.
This completes the full-stack hardware + software co-design experience.

## Reference

- [QEMU edu device specification](https://www.qemu.org/docs/master/specs/edu.html)
- `Documentation/PCI/` in the Linux kernel source tree
- `include/linux/pci.h` — PCI API definitions
- `include/linux/dma-mapping.h` — DMA API
- `drivers/net/ethernet/intel/e1000/` — real PCI driver using the same patterns
- LWN.net: [PCI drivers](https://lwn.net/Kernel/LDD3/), Chapter 12 of LDD3
