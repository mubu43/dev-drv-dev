# Project 10: Build Your Own QEMU Device + Driver

Full-stack hardware-software co-design: you create a virtual PCI device inside
QEMU **and** write the Linux driver that talks to it. This is the capstone
project of the entire study guide.

## Why This Matters

In the real world, hardware and driver teams work together. The hardware team
designs registers, interrupts, and DMA engines. The driver team writes the OS
code to program them. Often the same engineers do both sides.

By building both halves yourself, you'll:
- Understand **why** registers are designed the way they are
- See every MMIO read/write from **both** sides simultaneously
- Debug issues by looking at the hardware implementation, not just the driver
- Gain the skills to work on FPGA/ASIC driver teams or embedded systems

```
 ┌─────────────────────────────────────────────────────────────┐
 │                  This Project                                │
 │                                                              │
 │   You build THIS          You build THIS                     │
 │   ┌──────────────┐        ┌──────────────┐                   │
 │   │ pci_mydev.c  │◄──────►│ mydev_driver │                   │
 │   │ (QEMU side)  │  MMIO  │ (Linux side) │                   │
 │   │              │  IRQ   │              │                   │
 │   │ "The chip"   │  DMA   │ "The driver" │                   │
 │   └──────────────┘        └──────────────┘                   │
 │                                                              │
 │   In real life, left = Verilog/VHDL    right = C driver      │
 │   Here, both are C — so you can trace the full path          │
 └─────────────────────────────────────────────────────────────┘
```

## What You'll Learn

- How to add a new PCI device to QEMU's source tree
- Hardware register design (choosing offsets, access types, bit fields)
- Implementing MMIO read/write handlers (the "hardware" side)
- Doorbell registers and asynchronous operation patterns
- DMA from the device's perspective (`pci_dma_read/write`)
- IRQ signaling from the device side (`pci_set_irq`)
- Timer-based operation completion (simulating hardware latency)
- QEMU's object model (TypeInfo, realize, class_init)
- Writing the matching Linux driver to exercise every feature
- Cross-referencing device code ↔ driver code for each register

## The Device: "mydev" Crypto Accelerator

We build a virtual crypto accelerator that XOR-encrypts data. It's simple
enough to understand completely, but exercises all the important patterns:

| Feature | Implementation |
|---------|---------------|
| Identification | Read-only magic number register |
| Configuration | Read-write crypto key register |
| Data path (MMIO) | Copy data to device buffer → encrypt → read back |
| Data path (DMA) | DMA data in → encrypt → DMA data out |
| Control flow | Doorbell register triggers async operations |
| Completion | Timer fires → IRQ signals driver → wake up thread |
| Statistics | Read-only counters (bytes processed, operation count) |

### PCI Identity

| Field | Value |
|-------|-------|
| Vendor ID | `0x1234` (QEMU educational) |
| Device ID | `0xBEEF` (our custom device) |
| Revision | `0x01` |
| Class | Unclassified (`0x00FF`) |

## Architecture

### System Overview

```
┌─────────────────────────────────────────────────────────────────┐
│                         User Space                               │
│                                                                  │
│   test_mydev ──── ioctl(ENCRYPT) ─────────▶ /dev/mydev0         │
│                                              │                   │
│   cat /sys/class/mydev_class/mydev0/stats    │                   │
│                                              │                   │
├──────────────────────────────────────────────┼───────────────────┤
│                         Kernel               │                   │
│                                              ▼                   │
│   ┌──────────────────────────────────────────────────┐           │
│   │               mydev_driver.ko                    │           │
│   │                                                  │           │
│   │   ioctl(ENCRYPT):                                │           │
│   │     1. mydev_buf_write() → iowrite32 to 0x100+   │           │
│   │     2. iowrite32(len, REG_DATA_LEN)              │           │
│   │     3. iowrite32(IRQ_OP_DONE, REG_IRQ_MASK)      │           │
│   │     4. iowrite32(CMD_ENCRYPT, REG_DOORBELL) ──┐  │           │
│   │     5. wait_event_interruptible() ◄── IRQ ──┐ │  │           │
│   │     6. mydev_buf_read() ← ioread32 from 0x100+  │           │
│   │                                             │ │  │           │
│   └─────────────────────────────────────────────┼─┼──┘           │
│                                                 │ │              │
├─────────────────────────────────────────────────┼─┼──────────────┤
│                        QEMU                     │ │              │
│                                                 │ │              │
│   ┌─────────────────────────────────────────────┼─┼──┐           │
│   │            pci_mydev.c ("hardware")         │ │  │           │
│   │                                             │ │  │           │
│   │   mydev_mmio_write(DOORBELL, ENCRYPT):      │ │  │           │
│   │     → mydev_start_operation()               │ │  │           │
│   │     → status |= BUSY                     ◄──┘  │           │
│   │     → timer_mod(1ms)                            │           │
│   │                                                 │           │
│   │   [1ms later] mydev_op_timer_cb():              │           │
│   │     → mydev_do_crypto() — XOR buffer with key   │           │
│   │     → irq_status |= IRQ_OP_DONE                │           │
│   │     → status &= ~BUSY                          │           │
│   │     → pci_set_irq() ────────────────────────────┘           │
│   │                                                  │           │
│   └──────────────────────────────────────────────────┘           │
└─────────────────────────────────────────────────────────────────┘
```

### Register Map

```
 BAR 0 (4 KB MMIO region)
 ┌────────────────────────────────────────────────────┐
 │ 0x00 │ DEVICE_ID    │ RO  │ 0x4D594456 ("MYDV")   │
 │ 0x04 │ VERSION      │ RO  │ 0x00010000 (v1.0)     │
 │ 0x08 │ STATUS       │ RW  │ busy/error/dma flags   │
 │ 0x0C │ IRQ_STATUS   │ W1C │ write-1-to-clear ints  │
 │ 0x10 │ IRQ_MASK     │ RW  │ interrupt enable mask   │
 │ 0x14 │ DOORBELL     │ WO  │ command trigger         │
 │ 0x18 │ CRYPTO_KEY   │ RW  │ 32-bit XOR key          │
 │ 0x1C │ DATA_LEN     │ RW  │ operation byte count    │
 │ 0x20 │ DATA_SRC_LO  │ RW  │ DMA source (low)        │
 │ 0x24 │ DATA_SRC_HI  │ RW  │ DMA source (high)       │
 │ 0x28 │ DATA_DST_LO  │ RW  │ DMA dest (low)          │
 │ 0x2C │ DATA_DST_HI  │ RW  │ DMA dest (high)         │
 │ 0x30 │ BYTES_PROC   │ RO  │ total bytes processed   │
 │ 0x34 │ OP_COUNT     │ RO  │ total operations        │
 │      │              │     │                         │
 │ 0x100│ DATA_BUFFER  │ RW  │ 256-byte device SRAM    │
 └────────────────────────────────────────────────────┘
```

## Files

```
10_custom_qemu_device/
├── qemu_device/
│   └── pci_mydev.c          # QEMU device (the "hardware")
├── driver/
│   ├── mydev_driver.c        # Linux kernel module
│   ├── mydev_common.h        # Shared register/ioctl definitions
│   ├── test_mydev.c          # User-space test program
│   └── Makefile              # Build system
├── build_qemu.sh             # Script to build QEMU with mydev
└── README.md                 # This file
```

## The Hardware-Software Contract

The key to co-design is the **register contract** — both sides must agree on
what each register does. Here's how to trace a single operation through both files:

### Example: Encrypt via MMIO

**Driver side** ([mydev_driver.c](driver/mydev_driver.c)):
```c
/* Step 1: Write data to device buffer at MMIO offset 0x100 */
mydev_buf_write(mdev, cop.data, cop.length);
    → iowrite32(data[i], mmio + 0x100 + i)

/* Step 2: Tell device how much data to process */
mydev_write(mdev, MYDEV_REG_DATA_LEN, cop.length);
    → iowrite32(length, mmio + 0x1C)

/* Step 3: Enable completion interrupt */
mydev_write(mdev, MYDEV_REG_IRQ_MASK, MYDEV_IRQ_OP_DONE);
    → iowrite32(0x01, mmio + 0x10)

/* Step 4: Ring the doorbell — starts the operation */
mydev_write(mdev, MYDEV_REG_DOORBELL, MYDEV_CMD_ENCRYPT);
    → iowrite32(0x01, mmio + 0x14)

/* Step 5: Sleep until interrupt fires */
wait_event_interruptible(mdev->irq_wq, mdev->op_done);
```

**Device side** ([pci_mydev.c](qemu_device/pci_mydev.c)):
```c
/* Step 1: mydev_mmio_write called for offsets 0x100+ */
memcpy(&s->data_buf[buf_off], &val, size);   /* data stored in "SRAM" */

/* Step 2: mydev_mmio_write called for offset 0x1C */
s->data_len = val;                            /* length stored */

/* Step 3: mydev_mmio_write called for offset 0x10 */
s->irq_mask = val;
mydev_update_irq(s);                          /* IRQ mask updated */

/* Step 4: mydev_mmio_write called for offset 0x14 (DOORBELL) */
mydev_start_operation(s, CMD_ENCRYPT);
    s->status |= STATUS_BUSY;
    timer_mod(s->op_timer, now + 1ms);        /* schedule completion */

/* [1ms later] mydev_op_timer_cb fires: */
mydev_do_crypto(s);
    for (i = 0; i < len; i++)
        s->data_buf[i] ^= key_bytes[i % 4];  /* THE ACTUAL "HARDWARE" */

s->irq_status |= IRQ_OP_DONE;
s->status &= ~STATUS_BUSY;
pci_set_irq(&s->parent_obj, 1);              /* interrupt! → wakes driver */
```

**This cross-reference is the most important learning tool.** Open both files
side by side and trace each register access.

## Key Concepts

### Designing MMIO Registers

When you design hardware registers, every decision affects both sides:

| Design Decision | Hardware Impact | Driver Impact |
|-----------------|----------------|---------------|
| Read-only vs Read-write | Must ignore writes to RO regs | Must not write to RO regs |
| Write-to-clear (W1C) for IRQ status | Clear bits when guest writes 1 | Ack by writing back status bits |
| Doorbell register (write-only) | Reading returns 0/undefined | Never read — only write commands |
| Status register bit layout | Each bit = a flip-flop | Uses `& MASK` to check individual bits |
| Separate SRC/DST address regs | Route to DMA engine inputs | Must program both before DMA cmd |

**Register access types explained:**

```
 RO (Read-Only):  Hardware sets the value, driver can only read.
                  Example: DEVICE_ID — hardwired to 0x4D594456
                  Driver: val = ioread32(mmio + 0x00)
                  Device: return MYDEV_ID_MAGIC;

 RW (Read-Write): Both sides can read and write.
                  Example: CRYPTO_KEY — driver sets, device uses
                  Driver: iowrite32(key, mmio + 0x18)
                  Device: s->crypto_key = val;

 WO (Write-Only): Driver writes, hardware acts on it, reading is undefined.
                  Example: DOORBELL — triggers operations
                  Driver: iowrite32(CMD_ENCRYPT, mmio + 0x14)
                  Device: mydev_start_operation(s, val);

 W1C (Write-1-to-Clear): Write a 1 bit to clear that bit.
                  Example: IRQ_STATUS — acknowledge interrupts
                  Driver: iowrite32(status, mmio + 0x0C)  // clear set bits
                  Device: s->irq_status &= ~val;
```

### The Doorbell Pattern

Many real devices use a "doorbell" register — a single write that triggers
a complex multi-step operation:

```
 Without doorbell (bad):              With doorbell (good):
 ─────────────────────                ─────────────────────
 write REG_A = data                   write DATA_LEN = 100
 write REG_B = data                   write CRYPTO_KEY = 0x42
 write REG_C = data                   write DATA at buffer
 write REG_START = 1                  write DOORBELL = ENCRYPT ← Go!
 ... device starts ...                ... device starts ...

 Problem: what if driver             Single atomic "start"
 crashes between writes?             All params set first
```

Real-world doorbells: NVMe uses doorbell registers for submission/completion
queues. Network cards use them to notify the device of new TX packets.

### Asynchronous Operations via Timer

Real hardware is inherently asynchronous — the CPU programs registers and
the device operates independently. We simulate this with QEMU timers:

```
 Guest CPU                    QEMU Device                  Time
 ─────────                    ───────────                  ────
 iowrite32(DOORBELL)  ───►    mydev_start_operation()      t=0
                              status = BUSY
                              timer_mod(1ms)
 wait_event()                                              t=0+
 [sleeping]                                                ...
                              mydev_op_timer_cb()          t=1ms
                              → do_crypto()
                              → irq_status = OP_DONE
                              → pci_set_irq(1)     ───►
 [woken by IRQ]                                            t=1ms+
 ioread32(DATA_BUF)   ───►    return s->data_buf[off]
```

Without the timer, the operation would complete instantly inside
`mydev_mmio_write`, and the interrupt/wait pattern wouldn't be exercised.

### DMA from the Device Perspective

In Project 9, you used DMA from the **driver** side. Now see the **device** side:

```
 Driver (bus address):                Device (QEMU API):
 ─────────────────────                ────────────────────

 dma_alloc_coherent()                 /* device doesn't know about this */
   → dma_handle = 0x12340000

 iowrite32(0x12340000, SRC_LO)  ───►  s->data_src_lo = 0x12340000
 iowrite32(len, DATA_LEN)      ───►  s->data_len = len
 iowrite32(DMA_READ, DOORBELL) ───►  

                                      pci_dma_read(&pdev, 0x12340000,
                                                   s->data_buf, len)
                                      /* device reads guest RAM directly */

                                      pci_set_irq(1) ───► IRQ to driver
```

QEMU's `pci_dma_read()` is the exact equivalent of a PCIe bus master read
transaction. The device provides a guest physical address and reads directly
from the guest's RAM — no CPU involvement.

## QEMU Object Model (QOM) Quick Reference

QEMU devices use its QObject Model. Here's the minimum you need to know:

```c
/* 1. Define your device type name */
#define TYPE_PCI_MYDEV "mydev"          /* -device mydev */

/* 2. Define your state struct */
typedef struct MyDevState {
    PCIDevice parent_obj;               /* MUST be first */
    MemoryRegion mmio;
    /* your registers, buffers, etc. */
} MyDevState;

/* 3. Create a type-safe cast macro */
DECLARE_INSTANCE_CHECKER(MyDevState, MYDEV, TYPE_PCI_MYDEV)

/* 4. class_init — set PCI IDs (like programming the chip's ID ROM) */
static void mydev_class_init(ObjectClass *klass, void *data) {
    PCIDeviceClass *pc = PCI_DEVICE_CLASS(klass);
    pc->vendor_id = 0x1234;
    pc->device_id = 0xBEEF;
    pc->realize = mydev_realize;        /* Called on instantiation */
    pc->exit = mydev_exit;              /* Called on removal */
}

/* 5. realize — create MMIO region, register BAR */
static void mydev_realize(PCIDevice *pdev, Error **errp) {
    MyDevState *s = MYDEV(pdev);
    memory_region_init_io(&s->mmio, OBJECT(s), &mydev_mmio_ops,
                          s, "mydev-mmio", 4096);
    pci_register_bar(pdev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
}

/* 6. Register with QEMU at startup */
static const TypeInfo mydev_type_info = {
    .name = TYPE_PCI_MYDEV,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(MyDevState),
    .class_init = mydev_class_init,
    .interfaces = (InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { }
    },
};
type_init(mydev_register_types)
```

## Setup: Building QEMU with mydev

### Prerequisites

```bash
# Debian/Ubuntu
sudo apt install git build-essential ninja-build pkg-config \
    libglib2.0-dev libpixman-1-dev libslirp-dev python3-venv

# Fedora
sudo dnf install git gcc ninja-build pkgconfig glib2-devel \
    pixman-devel libslirp-devel python3
```

### Quick Build

```bash
# From this project directory:
./build_qemu.sh

# Or step by step:
./build_qemu.sh --patch-only    # Just patch, inspect before building
cd qemu/build && make -j$(nproc)
```

### Manual Build (if you prefer)

```bash
# 1. Clone QEMU
git clone --depth 1 --branch v9.1.0 \
    https://gitlab.com/qemu-project/qemu.git
cd qemu

# 2. Copy device source
cp /path/to/pci_mydev.c hw/misc/

# 3. Add to hw/misc/meson.build:
echo "system_ss.add(when: 'CONFIG_PCI_MYDEV', if_true: files('pci_mydev.c'))" \
    >> hw/misc/meson.build

# 4. Add to hw/misc/Kconfig:
cat >> hw/misc/Kconfig << 'EOF'

config PCI_MYDEV
    bool
    default y
    depends on PCI
EOF

# 5. Build
mkdir build && cd build
../configure --target-list=x86_64-softmmu --enable-kvm
make -j$(nproc)
```

### Verify the Device

```bash
# Check it's recognized
./build/qemu-system-x86_64 -device help 2>&1 | grep mydev
# Should show: mydev    MyDev Crypto Accelerator (Educational)
```

### Run with a VM

```bash
# Boot your test VM with mydev attached
./build/qemu-system-x86_64 -m 1G -enable-kvm \
    -hda /path/to/your_vm.qcow2 \
    -device mydev \
    -nographic -serial mon:stdio

# Inside the VM:
lspci -d 1234:beef -v
# Should show: Unclassified device [00ff]: Device 1234:beef (rev 01)
```

## Building & Testing the Driver

Inside your VM (with the mydev device present):

```bash
# Build the kernel module
cd driver/
make

# Build the test program
make test_app

# Load the module
sudo insmod mydev_driver.ko

# Verify
sudo dmesg | tail -10
ls -la /dev/mydev0

# Run tests
sudo ./test_mydev -v

# Check sysfs
cat /sys/class/mydev_class/mydev0/identity
cat /sys/class/mydev_class/mydev0/status
cat /sys/class/mydev_class/mydev0/stats

# Set/read the crypto key via sysfs
echo 0xDEADBEEF | sudo tee /sys/class/mydev_class/mydev0/crypto_key
cat /sys/class/mydev_class/mydev0/crypto_key

# Unload
sudo rmmod mydev_driver
```

## Expected Test Output

```
==========================================
  Custom mydev PCI Device Driver Tests
==========================================

Checking for mydev PCI device...
  Found: 00:05.0 Unclassified device [00ff]: Device 1234:beef (rev 01)

--- Test 1: Device Identification ---
  Device ID = 0x4d594456 ("MYDV")
  Version   = 1.0
  [PASS] identification

--- Test 2: Crypto Key Set/Get ---
  Set key = 0xdeadbeef, got key = 0xdeadbeef
  [PASS] crypto_key_roundtrip

--- Test 3: MMIO Encrypt/Decrypt ---
  Plaintext:  "Hello, mydev crypto accelerator!" (33 bytes)
  Encrypted:  2a 27 2e 2e 2d 6a 64 2d ...
  Decrypted:  "Hello, mydev crypto accelerator!"
  Encryption: data changed from plaintext
  Decryption: matches original plaintext
  [PASS] mmio_crypto_roundtrip

--- Test 4: DMA Encrypt ---
  MMIO encrypt == DMA encrypt (same ciphertext)
  [PASS] dma_crypto

--- Test 5: Status Register ---
  Status = 0x00 (busy=0, error=0, dma=0)
  [PASS] status_idle

--- Test 6: Statistics ---
  Bytes processed: 165
  Operations:      7
  IRQ count:       7
  [PASS] statistics
  After reset: bytes=0 ops=0 irqs=0
  [PASS] stats_reset

--- Test 7: Sysfs Interface ---
  identity = ID=0x4d594456 version=1.0
  status = 0x00 (busy=0 error=0 dma=0)
  stats = bytes_processed=0 ops=0 irqs=0
  crypto_key = 0xcafebabe
  [PASS] sysfs

--- Test 8: Full-Buffer Encrypt/Decrypt ---
  256-byte encrypt/decrypt round-trip: OK
  [PASS] multiblock_roundtrip

==========================================
  Results: 9 passed, 0 failed
==========================================
```

## Common Pitfalls

1. **QEMU build fails with "pci_mydev.c not found"**
   The meson.build or Kconfig patch didn't apply correctly. Check:
   ```bash
   grep PCI_MYDEV hw/misc/meson.build
   grep PCI_MYDEV hw/misc/Kconfig
   ```
   Both must exist. Re-run `build_qemu.sh --patch-only` and verify.

2. **`-device mydev` gives "No PCI bus found"**
   You're using a machine type without PCI. Use the default `pc` or `q35`:
   ```bash
   qemu-system-x86_64 -M q35 -device mydev ...
   ```

3. **Driver probe says "unexpected device ID 0xffffffff"**
   The device isn't present. Verify with `lspci -d 1234:beef`.
   Make sure you're running your **custom** QEMU, not the system one.

4. **IRQ handler never fires**
   Check IRQ_MASK is set before the doorbell write. The QEMU device only
   calls `pci_set_irq()` when `irq_status & irq_mask` is non-zero. Also
   verify the QEMU timer is working (add a `printf` in `mydev_op_timer_cb`).

5. **DMA reads zeros**
   The DMA source address must be the **bus address** (`dma_handle`), not
   the kernel virtual address. Also ensure `pci_set_master()` was called
   in the driver probe.

6. **"Device is busy" error on second operation**
   The device only supports one operation at a time. Make sure the driver
   waits for the previous operation to complete before starting a new one.
   Check that `op_done`/`dma_done` flags are cleared before each doorbell write.

7. **MMIO buffer read returns wrong data**
   When reading from the data buffer, make sure to read in 4-byte aligned
   chunks. Sub-word reads at unaligned addresses may not work correctly
   depending on how the MMIO handler processes the `size` parameter.

8. **QEMU crashes in timer callback**
   Make sure `MyDevState` pointer is valid. The timer callback receives
   `opaque` which must be your state struct. If you free the state before
   deleting the timer in `mydev_exit`, you'll get a use-after-free.

## Debugging Tips

```bash
# --- Inside the VM (driver debugging) ---

# Watch kernel log in real time:
sudo dmesg -wH | grep mydev

# Check PCI device details:
sudo lspci -d 1234:beef -vvv

# View BAR memory mapping:
cat /proc/iomem | grep mydev

# Monitor interrupts:
watch -n1 'cat /proc/interrupts | grep mydev'

# --- Outside the VM (QEMU device debugging) ---

# Add debug output to pci_mydev.c:
# In mydev_mmio_write, add at the top:
#   printf("mydev: write reg=0x%lx val=0x%lx size=%u\n",
#          (unsigned long)addr, (unsigned long)val, size);
# Rebuild and re-run QEMU — prints appear on the QEMU console.

# QEMU monitor (press Ctrl+A then C):
# (qemu) info pci         — show all PCI devices
# (qemu) info qtree       — show full device tree
# (qemu) info irq         — interrupt statistics

# Use QEMU tracing for detailed MMIO visualization:
# qemu-system-x86_64 ... -trace "memory_region_ops_*"
```

## How Real Hardware Teams Work

This project mirrors the actual hardware development workflow:

```
 Real World                              This Project
 ──────────                              ────────────

 1. Architect writes register spec       mydev_common.h
    (PDF document)                       (shared header with offsets)

 2. HW team implements in Verilog        pci_mydev.c
    (RTL, synthesis, FPGA)               (C code, simulated in QEMU)

 3. HW provides simulation model         QEMU device IS the sim model
    (SystemC, Verilator, FPGA)

 4. SW team writes driver against        mydev_driver.c
    the register spec                    (reads/writes registers)

 5. Integration testing on               test_mydev.c on QEMU VM
    actual hardware or FPGA

 6. Bug found → which side?              Add printf to QEMU device
                                         + dmesg from driver
```

## Exercises

1. **Add MSI support**: Modify `pci_mydev.c` to use `msi_init()` and
   `msi_notify()` instead of `pci_set_irq()`. Update the driver to
   use `pci_alloc_irq_vectors()`. Compare with INTx.

2. **Add a hardware FIFO**: Add a message FIFO register pair (DATA_IN/DATA_OUT)
   to the device. The device enqueues messages, the driver dequeues them.
   Support poll/select on the char device when the FIFO has data.

3. **AES-like cipher**: Replace XOR with a slightly more complex cipher
   (e.g., byte substitution table). Add a MODE register to select between
   XOR and the new cipher.

4. **Multi-device support**: Modify the QEMU device to support properties
   (e.g., `qemu -device mydev,id=crypto0 -device mydev,id=crypto1`).
   Update the driver to handle multiple instances with `ida_alloc()`.

5. **Performance counters**: Add cycle-count registers that measure how
   many QEMU virtual clock ticks each operation takes. Expose them via
   sysfs.

6. **Device-initiated interrupts**: Add a periodic "heartbeat" timer that
   fires every N seconds and raises a new IRQ type. The driver should
   log these heartbeats.

## Reference

- [QEMU Developer Documentation](https://www.qemu.org/docs/master/devel/)
- [QEMU edu device](https://www.qemu.org/docs/master/specs/edu.html) — reference implementation
- `hw/misc/edu.c` in QEMU source — the edu device we studied in Project 9
- `include/hw/pci/pci_device.h` — QEMU PCI device API
- `include/hw/pci/pci.h` — PCI constants and helpers
- `Documentation/PCI/` in the Linux kernel source
