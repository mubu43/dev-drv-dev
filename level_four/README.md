# Level 4: QEMU-Based Real Device Emulation

This level brings you face-to-face with real hardware interfaces — PCI bus,
MMIO registers, interrupts, and DMA — all safely emulated inside QEMU.

## Overview

After building software-only drivers (Levels 1-3), Level 4 teaches the patterns
used in every production hardware driver: how the kernel discovers PCI devices,
maps their registers into memory, handles hardware interrupts, and sets up
DMA for high-performance data transfers.

The QEMU emulator provides perfect virtual hardware for this. The `edu` device
is a purpose-built educational PCI device that QEMU includes by default — no
patches or custom builds needed.

## Projects

| # | Project | Key Concepts | Status |
|---|---------|-------------|--------|
| 9 | [QEMU edu PCI Driver](09_qemu_edu_driver/) | PCI probe, BAR/MMIO, IRQ, DMA | ✅ Complete |
| 10 | [Custom QEMU Device + Driver](10_custom_qemu_device/) | Register design, QEMU internals, co-design | ✅ Complete |

## Concepts Covered

### PCI Device Model
```
 ┌──────────────────────────────────────────────────┐
 │                  PCI Bus                          │
 │                                                   │
 │  ┌──────────┐  ┌──────────┐  ┌──────────┐        │
 │  │ Device A │  │ Device B │  │ edu dev  │        │
 │  │ (NIC)    │  │ (GPU)    │  │ 1234:11e8│        │
 │  └──────────┘  └──────────┘  └──────────┘        │
 │       │              │             │              │
 └───────┼──────────────┼─────────────┼──────────────┘
         │              │             │
    ┌────▼────┐   ┌─────▼───┐  ┌─────▼───────┐
    │ net drv │   │ gpu drv │  │ edu_driver  │
    │         │   │         │  │   (ours!)   │
    └─────────┘   └─────────┘  └─────────────┘
```

- **Enumeration**: The PCI bus discovers devices automatically at boot
- **ID Table**: Each driver declares which vendor:device IDs it handles
- **Probe/Remove**: Kernel calls `probe()` when it matches a device to a driver
- **BARs**: Devices expose memory regions (registers, buffers) via Base Address Registers
- **MMIO**: The kernel maps device registers into virtual address space for `ioread`/`iowrite`

### DMA (Direct Memory Access)
- Device reads/writes system RAM directly — no CPU copying
- Requires **bus mastering** enabled on the device
- Uses **physical addresses** (bus addresses) — not kernel virtual addresses
- `dma_alloc_coherent()` gives you both a kernel pointer and a bus address

### Interrupts
- PCI uses shared interrupt lines (INTx) or Message Signaled Interrupts (MSI)
- Handler must check if the interrupt is really from our device
- Acknowledge quickly, defer heavy work to bottom halves

## QEMU Requirements

Project 9 uses the built-in `edu` device — just add `-device edu`:

```bash
qemu-system-x86_64 -m 1G -enable-kvm \
    -hda your_vm.qcow2 \
    -device edu \
    -nographic -serial mon:stdio
```

Project 10 requires a **custom QEMU build** with the `mydev` device.
See [10_custom_qemu_device/](10_custom_qemu_device/) for build instructions.

## What's Next

With both projects complete, you've experienced the full hardware-software
stack: from designing registers in a virtual chip (Project 10) to writing
the Linux kernel driver that programs them (both projects). These are the
exact same skills used by engineers working on network cards, GPUs, storage
controllers, and embedded systems.
