/*
 * mydev_common.h - Shared definitions between QEMU device + Linux driver + user space
 *
 * This header defines the register map, doorbell commands, and ioctl
 * interface for the mydev custom PCI device. It's shared across:
 *   - QEMU device implementation (pci_mydev.c)
 *   - Linux kernel driver (mydev_driver.c)
 *   - User-space test program (test_mydev.c)
 */

#ifndef MYDEV_COMMON_H
#define MYDEV_COMMON_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#else
#include <sys/ioctl.h>
#include <stdint.h>
typedef uint8_t  __u8;
typedef uint32_t __u32;
typedef uint64_t __u64;
#endif

/*
 * PCI Identity
 */
#define MYDEV_VENDOR_ID    0x1234
#define MYDEV_DEVICE_ID    0xBEEF

/*
 * MMIO Register Offsets (BAR 0)
 *
 *   Offset  Size  Access  Name
 *   ------  ----  ------  ----
 *   0x00    4     RO      DEVICE_ID        "MYDV" magic (0x4D594456)
 *   0x04    4     RO      VERSION          v1.0 (0x00010000)
 *   0x08    4     RW      STATUS           Busy/error/DMA flags
 *   0x0C    4     RW      IRQ_STATUS       Write-to-clear interrupt status
 *   0x10    4     RW      IRQ_MASK         Interrupt enable mask
 *   0x14    4     WO      DOORBELL         Write command to start operation
 *   0x18    4     RW      CRYPTO_KEY       XOR cipher key
 *   0x1C    4     RW      DATA_LEN         Data length for operations
 *   0x20    4     RW      DATA_SRC_LO      DMA source (low 32 bits)
 *   0x24    4     RW      DATA_SRC_HI      DMA source (high 32 bits)
 *   0x28    4     RW      DATA_DST_LO      DMA destination (low 32 bits)
 *   0x2C    4     RW      DATA_DST_HI      DMA destination (high 32 bits)
 *   0x30    4     RO      BYTES_PROCESSED  Statistics counter
 *   0x34    4     RO      OP_COUNT         Operations counter
 *   0x100   256   RW      DATA_BUFFER      On-device data SRAM
 */
#define MYDEV_REG_DEVICE_ID       0x00
#define MYDEV_REG_VERSION         0x04
#define MYDEV_REG_STATUS          0x08
#define MYDEV_REG_IRQ_STATUS      0x0C
#define MYDEV_REG_IRQ_MASK        0x10
#define MYDEV_REG_DOORBELL        0x14
#define MYDEV_REG_CRYPTO_KEY      0x18
#define MYDEV_REG_DATA_LEN        0x1C
#define MYDEV_REG_DATA_SRC_LO     0x20
#define MYDEV_REG_DATA_SRC_HI     0x24
#define MYDEV_REG_DATA_DST_LO     0x28
#define MYDEV_REG_DATA_DST_HI     0x2C
#define MYDEV_REG_BYTES_PROCESSED 0x30
#define MYDEV_REG_OP_COUNT        0x34

#define MYDEV_DATA_BUF_OFFSET     0x100
#define MYDEV_DATA_BUF_SIZE       256

/*
 * Device identifiers
 */
#define MYDEV_ID_MAGIC     0x4D594456   /* "MYDV" in little-endian ASCII */
#define MYDEV_VERSION_VAL  0x00010000   /* Version 1.0 */

/*
 * Status register bits
 */
#define MYDEV_STATUS_BUSY       (1 << 0)  /* Operation in progress */
#define MYDEV_STATUS_ERROR      (1 << 1)  /* Error occurred */
#define MYDEV_STATUS_DMA_ACTIVE (1 << 2)  /* DMA transfer in progress */

/*
 * IRQ status/mask bits
 */
#define MYDEV_IRQ_OP_DONE   (1 << 0)  /* Crypto operation completed */
#define MYDEV_IRQ_DMA_DONE  (1 << 1)  /* DMA transfer completed */
#define MYDEV_IRQ_ERROR     (1 << 2)  /* Error interrupt */

/*
 * Doorbell commands (write to DOORBELL register)
 */
#define MYDEV_CMD_ENCRYPT      0x01  /* XOR-encrypt buffer with key */
#define MYDEV_CMD_DECRYPT      0x02  /* XOR-decrypt buffer with key (same as encrypt) */
#define MYDEV_CMD_DMA_READ     0x03  /* DMA: system RAM → device buffer */
#define MYDEV_CMD_DMA_WRITE    0x04  /* DMA: device buffer → system RAM */
#define MYDEV_CMD_RESET_STATS  0x05  /* Reset statistics counters */

/*
 * IOCTL interface for user-space programs
 */
#define MYDEV_IOCTL_MAGIC 'M'

/* Get device identification (returns __u32 magic) */
#define MYDEV_IOCTL_GET_ID       _IOR(MYDEV_IOCTL_MAGIC, 0, __u32)

/* Get device version */
#define MYDEV_IOCTL_GET_VERSION  _IOR(MYDEV_IOCTL_MAGIC, 1, __u32)

/* Get device status register */
#define MYDEV_IOCTL_GET_STATUS   _IOR(MYDEV_IOCTL_MAGIC, 2, __u32)

/* Set/get the crypto key */
#define MYDEV_IOCTL_SET_KEY      _IOW(MYDEV_IOCTL_MAGIC, 3, __u32)
#define MYDEV_IOCTL_GET_KEY      _IOR(MYDEV_IOCTL_MAGIC, 4, __u32)

/* Encrypt data: writes data to device buffer, encrypts, reads back */
struct mydev_crypto_op {
	__u32 length;                       /* Data length (max 256) */
	__u8  data[MYDEV_DATA_BUF_SIZE];    /* Input/output data */
};
#define MYDEV_IOCTL_ENCRYPT  _IOWR(MYDEV_IOCTL_MAGIC, 5, struct mydev_crypto_op)
#define MYDEV_IOCTL_DECRYPT  _IOWR(MYDEV_IOCTL_MAGIC, 6, struct mydev_crypto_op)

/* DMA crypto: encrypt data using DMA transfers (faster for bulk data) */
#define MYDEV_IOCTL_DMA_ENCRYPT  _IOWR(MYDEV_IOCTL_MAGIC, 7, struct mydev_crypto_op)

/* Get statistics */
struct mydev_stats {
	__u32 bytes_processed;
	__u32 op_count;
	__u32 irq_count;
};
#define MYDEV_IOCTL_GET_STATS    _IOR(MYDEV_IOCTL_MAGIC, 8, struct mydev_stats)

/* Reset statistics counters */
#define MYDEV_IOCTL_RESET_STATS  _IO(MYDEV_IOCTL_MAGIC, 9)

#endif /* MYDEV_COMMON_H */
