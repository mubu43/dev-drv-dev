/*
 * pci_mydev.c - Custom QEMU PCI Device: "mydev" Crypto Accelerator
 *
 * A virtual PCI device designed for learning hardware-software co-design.
 * This file goes INTO the QEMU source tree and implements the "hardware"
 * side of the device.
 *
 * Device features:
 *   - MMIO register bank (BAR 0, 4KB)
 *   - XOR cipher engine (encrypt/decrypt data with a configurable key)
 *   - 256-byte on-device data buffer
 *   - Interrupt support (INTx) for operation completion
 *   - DMA engine for bulk data transfer
 *
 * PCI Identity:
 *   Vendor ID: 0x1234   (QEMU educational)
 *   Device ID: 0xBEEF   (our custom device)
 *   Revision:  0x01
 *
 * Register Map (BAR 0, 4KB):
 *
 *   Offset  Size  Access  Name             Description
 *   ------  ----  ------  ----             -----------
 *   0x00    4     RO      DEVICE_ID        0x4D594456 ("MYDV" in ASCII)
 *   0x04    4     RO      VERSION          0x00010000 (v1.0)
 *   0x08    4     RW      STATUS           Device status / control
 *   0x0C    4     RW      IRQ_STATUS       Interrupt status (read to check, write to ack)
 *   0x10    4     RW      IRQ_MASK         Interrupt enable mask
 *   0x14    4     WO      DOORBELL         Write to trigger an operation
 *   0x18    4     RW      CRYPTO_KEY       XOR key for cipher engine (32-bit)
 *   0x1C    4     RW      DATA_LEN         Length of data to process
 *   0x20    4     RW      DATA_SRC_LO      DMA source address (low 32 bits)
 *   0x24    4     RW      DATA_SRC_HI      DMA source address (high 32 bits)
 *   0x28    4     RW      DATA_DST_LO      DMA destination address (low 32 bits)
 *   0x2C    4     RW      DATA_DST_HI      DMA destination address (high 32 bits)
 *   0x30    4     RO      BYTES_PROCESSED  Total bytes processed since reset
 *   0x34    4     RO      OP_COUNT         Total operations since reset
 *   0x100   256   RW      DATA_BUFFER      On-device data buffer
 *
 * Doorbell commands (written to DOORBELL register):
 *   0x01  ENCRYPT    - XOR buffer data with crypto key
 *   0x02  DECRYPT    - Same as encrypt (XOR is symmetric)
 *   0x03  DMA_READ   - DMA from system RAM into device buffer
 *   0x04  DMA_WRITE  - DMA from device buffer to system RAM
 *   0x05  RESET_STATS - Reset bytes_processed and op_count
 *
 * Status register bits:
 *   Bit 0: BUSY       - Device is processing an operation
 *   Bit 1: ERROR      - Last operation had an error
 *   Bit 2: DMA_ACTIVE - DMA transfer in progress
 *
 * IRQ status bits:
 *   Bit 0: OP_DONE    - Operation completed
 *   Bit 1: DMA_DONE   - DMA transfer completed
 *   Bit 2: ERROR      - An error occurred
 *
 * How to use in QEMU:
 *   1. Copy this file to qemu/hw/misc/pci_mydev.c
 *   2. Add to qemu/hw/misc/meson.build:
 *        system_ss.add(when: 'CONFIG_PCI_MYDEV', if_true: files('pci_mydev.c'))
 *   3. Add to qemu/hw/misc/Kconfig:
 *        config PCI_MYDEV
 *            bool
 *            default y
 *            depends on PCI
 *   4. Rebuild QEMU:  mkdir build && cd build && ../configure && make
 *   5. Run:  qemu-system-x86_64 ... -device mydev
 */

#include "qemu/osdep.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/qdev-properties.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qom/object.h"

/* PCI Identity */
#define MYDEV_VENDOR_ID   0x1234
#define MYDEV_DEVICE_ID   0xBEEF
#define MYDEV_REVISION    0x01

/* Register offsets */
#define REG_DEVICE_ID       0x00
#define REG_VERSION         0x04
#define REG_STATUS          0x08
#define REG_IRQ_STATUS      0x0C
#define REG_IRQ_MASK        0x10
#define REG_DOORBELL        0x14
#define REG_CRYPTO_KEY      0x18
#define REG_DATA_LEN        0x1C
#define REG_DATA_SRC_LO     0x20
#define REG_DATA_SRC_HI     0x24
#define REG_DATA_DST_LO     0x28
#define REG_DATA_DST_HI     0x2C
#define REG_BYTES_PROCESSED 0x30
#define REG_OP_COUNT        0x34

/* Data buffer in MMIO space */
#define DATA_BUF_OFFSET     0x100
#define DATA_BUF_SIZE       256

/* Total MMIO region size */
#define MYDEV_MMIO_SIZE     4096

/* Identification constants */
#define MYDEV_ID_MAGIC      0x4D594456   /* "MYDV" */
#define MYDEV_VERSION_VAL   0x00010000   /* v1.0 */

/* Status register bits */
#define STATUS_BUSY         (1 << 0)
#define STATUS_ERROR        (1 << 1)
#define STATUS_DMA_ACTIVE   (1 << 2)

/* IRQ status bits */
#define IRQ_OP_DONE         (1 << 0)
#define IRQ_DMA_DONE        (1 << 1)
#define IRQ_ERROR           (1 << 2)

/* Doorbell commands */
#define CMD_ENCRYPT         0x01
#define CMD_DECRYPT         0x02
#define CMD_DMA_READ        0x03
#define CMD_DMA_WRITE       0x04
#define CMD_RESET_STATS     0x05

/* Device type name */
#define TYPE_PCI_MYDEV      "mydev"

/*
 * Device state structure
 *
 * In QEMU, each virtual device has a state struct that holds all the
 * "hardware" state — registers, buffers, counters. This is the
 * equivalent of the silicon flip-flops and SRAM in a real chip.
 */
typedef struct MyDevState {
    /* Parent PCI device — MUST be first field */
    PCIDevice parent_obj;

    /* MMIO region that the guest OS will map via BAR 0 */
    MemoryRegion mmio;

    /* Timer to simulate operation latency */
    QEMUTimer *op_timer;

    /* ===== "Hardware" Registers ===== */
    uint32_t status;
    uint32_t irq_status;
    uint32_t irq_mask;
    uint32_t crypto_key;
    uint32_t data_len;
    uint32_t data_src_lo;
    uint32_t data_src_hi;
    uint32_t data_dst_lo;
    uint32_t data_dst_hi;

    /* Statistics */
    uint32_t bytes_processed;
    uint32_t op_count;

    /* On-device data buffer (like SRAM on a real chip) */
    uint8_t data_buf[DATA_BUF_SIZE];

    /* Pending operation (set by doorbell, executed by timer) */
    uint32_t pending_cmd;
} MyDevState;

DECLARE_INSTANCE_CHECKER(MyDevState, MYDEV, TYPE_PCI_MYDEV)

/*
 * mydev_update_irq - Raise or lower the PCI interrupt line
 *
 * This is how "hardware" signals the CPU. When irq_status has bits
 * set that are also enabled in irq_mask, we assert the interrupt.
 * Otherwise, we de-assert it.
 *
 * In real hardware, this would be a physical wire or MSI write.
 */
static void mydev_update_irq(MyDevState *s)
{
    int level = (s->irq_status & s->irq_mask) ? 1 : 0;
    pci_set_irq(&s->parent_obj, level);
}

/*
 * mydev_do_crypto - Simulate the XOR cipher engine
 *
 * XORs each byte in the data buffer with the crypto_key.
 * This simulates what a real crypto accelerator would do
 * in dedicated hardware (but much faster and in parallel).
 */
static void mydev_do_crypto(MyDevState *s)
{
    uint32_t len = s->data_len;
    uint8_t key_bytes[4];
    uint32_t i;

    if (len > DATA_BUF_SIZE) {
        len = DATA_BUF_SIZE;
    }

    /* Break the 32-bit key into bytes for XOR */
    key_bytes[0] = (s->crypto_key >>  0) & 0xFF;
    key_bytes[1] = (s->crypto_key >>  8) & 0xFF;
    key_bytes[2] = (s->crypto_key >> 16) & 0xFF;
    key_bytes[3] = (s->crypto_key >> 24) & 0xFF;

    for (i = 0; i < len; i++) {
        s->data_buf[i] ^= key_bytes[i % 4];
    }

    s->bytes_processed += len;
    s->op_count++;
}

/*
 * mydev_do_dma_read - DMA from guest RAM into device buffer
 *
 * The device reads from the guest's physical memory (specified by
 * DATA_SRC registers) into its internal buffer. This is what real
 * DMA controllers do — they become bus masters and read RAM directly.
 */
static void mydev_do_dma_read(MyDevState *s)
{
    uint64_t addr = ((uint64_t)s->data_src_hi << 32) | s->data_src_lo;
    uint32_t len = s->data_len;

    if (len > DATA_BUF_SIZE) {
        len = DATA_BUF_SIZE;
    }

    /* pci_dma_read: device reads from guest physical memory */
    if (pci_dma_read(&s->parent_obj, addr, s->data_buf, len) != 0) {
        s->status |= STATUS_ERROR;
        s->irq_status |= IRQ_ERROR;
        return;
    }

    s->bytes_processed += len;
    s->op_count++;
}

/*
 * mydev_do_dma_write - DMA from device buffer to guest RAM
 *
 * The device writes its internal buffer contents to guest physical
 * memory at the address specified by the DATA_DST registers.
 */
static void mydev_do_dma_write(MyDevState *s)
{
    uint64_t addr = ((uint64_t)s->data_dst_hi << 32) | s->data_dst_lo;
    uint32_t len = s->data_len;

    if (len > DATA_BUF_SIZE) {
        len = DATA_BUF_SIZE;
    }

    /* pci_dma_write: device writes to guest physical memory */
    if (pci_dma_write(&s->parent_obj, addr, s->data_buf, len) != 0) {
        s->status |= STATUS_ERROR;
        s->irq_status |= IRQ_ERROR;
        return;
    }

    s->bytes_processed += len;
    s->op_count++;
}

/*
 * mydev_op_timer_cb - Timer callback simulating operation completion
 *
 * Real hardware takes time to complete operations. We simulate this
 * with a QEMU timer. When the timer fires (after a short delay),
 * the operation is "complete" and we raise an interrupt.
 *
 * This is a key insight: hardware is inherently asynchronous.
 * The CPU programs registers and walks away. Later, an interrupt
 * fires to say "I'm done."
 */
static void mydev_op_timer_cb(void *opaque)
{
    MyDevState *s = opaque;

    /* Execute the pending operation */
    switch (s->pending_cmd) {
    case CMD_ENCRYPT:
    case CMD_DECRYPT:
        mydev_do_crypto(s);
        s->irq_status |= IRQ_OP_DONE;
        break;

    case CMD_DMA_READ:
        mydev_do_dma_read(s);
        s->irq_status |= IRQ_DMA_DONE;
        s->status &= ~STATUS_DMA_ACTIVE;
        break;

    case CMD_DMA_WRITE:
        mydev_do_dma_write(s);
        s->irq_status |= IRQ_DMA_DONE;
        s->status &= ~STATUS_DMA_ACTIVE;
        break;

    default:
        s->status |= STATUS_ERROR;
        s->irq_status |= IRQ_ERROR;
        break;
    }

    /* Clear busy flag */
    s->status &= ~STATUS_BUSY;
    s->pending_cmd = 0;

    /* Signal interrupt to the guest */
    mydev_update_irq(s);
}

/*
 * mydev_start_operation - Kick off an async operation
 *
 * Called when the guest writes to the DOORBELL register.
 * Sets the device to "busy" and schedules a timer to complete
 * the operation after a short delay (simulating hardware latency).
 */
static void mydev_start_operation(MyDevState *s, uint32_t cmd)
{
    if (cmd == CMD_RESET_STATS) {
        s->bytes_processed = 0;
        s->op_count = 0;
        return;
    }

    if (s->status & STATUS_BUSY) {
        /* Device is busy — real hardware would queue or reject */
        s->status |= STATUS_ERROR;
        s->irq_status |= IRQ_ERROR;
        mydev_update_irq(s);
        return;
    }

    s->status |= STATUS_BUSY;
    s->status &= ~STATUS_ERROR;
    s->pending_cmd = cmd;

    if (cmd == CMD_DMA_READ || cmd == CMD_DMA_WRITE) {
        s->status |= STATUS_DMA_ACTIVE;
    }

    /*
     * Schedule completion after 1ms.
     * In real hardware, this would be determined by clock speed,
     * bus bandwidth, and operation complexity.
     */
    timer_mod(s->op_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);  /* 1ms */
}

/* ===== MMIO Read Handler ===== */

/*
 * mydev_mmio_read - Guest CPU reads from our device registers
 *
 * This function is called whenever the guest executes a load instruction
 * that targets our MMIO region. The 'addr' parameter is the offset
 * within our BAR.
 *
 * This IS the hardware. Each 'case' is a register that exists in
 * the device. Compare this to a Verilog register file.
 */
static uint64_t mydev_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    MyDevState *s = opaque;

    /* Data buffer reads (offset 0x100 - 0x1FF) */
    if (addr >= DATA_BUF_OFFSET &&
        addr < DATA_BUF_OFFSET + DATA_BUF_SIZE) {
        uint32_t buf_off = addr - DATA_BUF_OFFSET;
        uint32_t val = 0;
        /* Handle sub-word reads correctly */
        memcpy(&val, &s->data_buf[buf_off], size);
        return val;
    }

    /* Register reads */
    switch (addr) {
    case REG_DEVICE_ID:
        return MYDEV_ID_MAGIC;

    case REG_VERSION:
        return MYDEV_VERSION_VAL;

    case REG_STATUS:
        return s->status;

    case REG_IRQ_STATUS:
        return s->irq_status;

    case REG_IRQ_MASK:
        return s->irq_mask;

    case REG_CRYPTO_KEY:
        return s->crypto_key;

    case REG_DATA_LEN:
        return s->data_len;

    case REG_DATA_SRC_LO:
        return s->data_src_lo;

    case REG_DATA_SRC_HI:
        return s->data_src_hi;

    case REG_DATA_DST_LO:
        return s->data_dst_lo;

    case REG_DATA_DST_HI:
        return s->data_dst_hi;

    case REG_BYTES_PROCESSED:
        return s->bytes_processed;

    case REG_OP_COUNT:
        return s->op_count;

    default:
        return 0xFFFFFFFF;  /* Unmapped register reads as all-ones */
    }
}

/* ===== MMIO Write Handler ===== */

/*
 * mydev_mmio_write - Guest CPU writes to our device registers
 *
 * Called when the guest executes a store instruction targeting our
 * MMIO region. This is where "hardware behavior" is implemented —
 * writing to DOORBELL starts an operation, writing to IRQ_STATUS
 * acknowledges interrupts, etc.
 */
static void mydev_mmio_write(void *opaque, hwaddr addr,
                             uint64_t val, unsigned size)
{
    MyDevState *s = opaque;

    /* Data buffer writes (offset 0x100 - 0x1FF) */
    if (addr >= DATA_BUF_OFFSET &&
        addr < DATA_BUF_OFFSET + DATA_BUF_SIZE) {
        uint32_t buf_off = addr - DATA_BUF_OFFSET;
        memcpy(&s->data_buf[buf_off], &val, size);
        return;
    }

    /* Register writes */
    switch (addr) {
    case REG_DEVICE_ID:
    case REG_VERSION:
    case REG_BYTES_PROCESSED:
    case REG_OP_COUNT:
        /* Read-only registers — writes are silently ignored.
         * Real hardware typically does the same. */
        break;

    case REG_STATUS:
        /* Only allow clearing error bit from software side */
        if (!(val & STATUS_ERROR)) {
            s->status &= ~STATUS_ERROR;
        }
        break;

    case REG_IRQ_STATUS:
        /*
         * Write-to-clear semantics: guest writes 1 bits to
         * acknowledge (clear) those interrupt sources.
         * This is the most common IRQ ack pattern in hardware.
         */
        s->irq_status &= ~(uint32_t)val;
        mydev_update_irq(s);
        break;

    case REG_IRQ_MASK:
        s->irq_mask = (uint32_t)val;
        mydev_update_irq(s);
        break;

    case REG_DOORBELL:
        /*
         * The guest writes a command here to trigger an operation.
         * Think of it like pressing a "go" button on the hardware.
         */
        mydev_start_operation(s, (uint32_t)val);
        break;

    case REG_CRYPTO_KEY:
        s->crypto_key = (uint32_t)val;
        break;

    case REG_DATA_LEN:
        s->data_len = (uint32_t)val;
        break;

    case REG_DATA_SRC_LO:
        s->data_src_lo = (uint32_t)val;
        break;

    case REG_DATA_SRC_HI:
        s->data_src_hi = (uint32_t)val;
        break;

    case REG_DATA_DST_LO:
        s->data_dst_lo = (uint32_t)val;
        break;

    case REG_DATA_DST_HI:
        s->data_dst_hi = (uint32_t)val;
        break;

    default:
        /* Unknown register — ignore */
        break;
    }
}

/*
 * MMIO operation description for QEMU's memory model
 *
 * This tells QEMU:
 *  - Our registers are little-endian
 *  - Min/max access size is 4 bytes (32-bit registers)
 *  - Which functions to call on read/write
 */
static const MemoryRegionOps mydev_mmio_ops = {
    .read = mydev_mmio_read,
    .write = mydev_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

/* ===== PCI Device Lifecycle ===== */

/*
 * mydev_realize - Called when QEMU instantiates our device
 *
 * This is the "manufacturing" step — setting up the chip's resources.
 * Equivalent to soldering the chip onto a PCB and connecting everything.
 */
static void mydev_realize(PCIDevice *pdev, Error **errp)
{
    MyDevState *s = MYDEV(pdev);

    /* Set up the MMIO region and register it as BAR 0 */
    memory_region_init_io(&s->mmio, OBJECT(s), &mydev_mmio_ops, s,
                          "mydev-mmio", MYDEV_MMIO_SIZE);
    pci_register_bar(pdev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);

    /* Enable PCI bus mastering (needed for DMA) */
    pdev->config[PCI_COMMAND] |= PCI_COMMAND_MASTER;

    /* Create the operation completion timer */
    s->op_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mydev_op_timer_cb, s);

    /* Initialize default state */
    s->status = 0;
    s->irq_status = 0;
    s->irq_mask = 0;
    s->crypto_key = 0;
    s->data_len = 0;
    s->bytes_processed = 0;
    s->op_count = 0;
    memset(s->data_buf, 0, DATA_BUF_SIZE);
}

/*
 * mydev_exit - Called when QEMU removes our device
 *
 * Clean up resources. Like unplugging the chip.
 */
static void mydev_exit(PCIDevice *pdev)
{
    MyDevState *s = MYDEV(pdev);

    timer_del(s->op_timer);
    timer_free(s->op_timer);
}

/*
 * mydev_class_init - Define the PCI device's identity
 *
 * This sets up the PCI configuration space values that the guest
 * OS will read during enumeration. It's like programming the
 * PCI ID ROM on a real chip.
 */
static void mydev_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *pc = PCI_DEVICE_CLASS(klass);

    pc->realize = mydev_realize;
    pc->exit = mydev_exit;
    pc->vendor_id = MYDEV_VENDOR_ID;
    pc->device_id = MYDEV_DEVICE_ID;
    pc->revision = MYDEV_REVISION;
    pc->class_id = PCI_CLASS_OTHERS;  /* Unclassified device */

    dc->desc = "MyDev Crypto Accelerator (Educational)";
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

/*
 * QEMU object registration
 *
 * This boilerplate tells QEMU's object system about our device type.
 * After this, "-device mydev" on the command line will work.
 */
static const TypeInfo mydev_type_info = {
    .name          = TYPE_PCI_MYDEV,
    .parent        = TYPE_PCI_DEVICE,
    .instance_size = sizeof(MyDevState),
    .class_init    = mydev_class_init,
    .interfaces = (InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void mydev_register_types(void)
{
    type_register_static(&mydev_type_info);
}

type_init(mydev_register_types)
