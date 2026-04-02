/*
 * edu_ioctl.h - Shared IOCTL definitions for the edu PCI driver
 *
 * Shared between kernel module (edu_driver.c) and user-space programs.
 */

#ifndef EDU_IOCTL_H
#define EDU_IOCTL_H

#include <linux/ioctl.h>

#define EDU_MAGIC 'E'

/* DMA buffer size on the edu device */
#define EDU_DMA_BUF_SIZE 4096

/*
 * Liveness check: write a value, device returns its complement (~value)
 */
struct edu_liveness {
	__u32 input;
	__u32 output;
};

/*
 * DMA operation: transfer data to/from the device's internal buffer
 */
struct edu_dma_op {
	__u32 length;               /* Transfer size (max 4096) */
	__u8  data[EDU_DMA_BUF_SIZE]; /* Data buffer */
};

/* Get device identification (returns u32: 0xRRrr00edu) */
#define EDU_IOCTL_GET_ID       _IOR(EDU_MAGIC, 0, __u32)

/* Liveness check (write input, read back ~input) */
#define EDU_IOCTL_LIVENESS     _IOWR(EDU_MAGIC, 1, struct edu_liveness)

/* Get status register */
#define EDU_IOCTL_GET_STATUS   _IOR(EDU_MAGIC, 2, __u32)

/* DMA: transfer data from user space to device buffer */
#define EDU_IOCTL_DMA_TO_DEV   _IOW(EDU_MAGIC, 3, struct edu_dma_op)

/* DMA: transfer data from device buffer to user space */
#define EDU_IOCTL_DMA_FROM_DEV _IOWR(EDU_MAGIC, 4, struct edu_dma_op)

/* Raise a software interrupt (for testing IRQ handler) */
#define EDU_IOCTL_RAISE_IRQ    _IOW(EDU_MAGIC, 5, __u32)

#endif /* EDU_IOCTL_H */
