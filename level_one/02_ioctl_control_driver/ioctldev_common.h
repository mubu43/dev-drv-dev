/*
 * ioctldev_common.h - Shared IOCTL definitions for kernel module and user space
 *
 * This header defines the ioctl command numbers and associated data structures
 * used by both the kernel driver (ioctldev.c) and user-space programs.
 *
 * IOCTL command encoding uses the kernel's type-safe macros:
 *   _IO(type, nr)        - No data transfer
 *   _IOW(type, nr, size) - Write data to driver (user → kernel)
 *   _IOR(type, nr, size) - Read data from driver (kernel → user)
 *   _IOWR(type, nr, size)- Bidirectional data transfer
 *
 * The 'type' (magic number) should be unique per driver to avoid conflicts.
 * See Documentation/userspace-api/ioctl/ioctl-number.rst in the kernel tree.
 */

#ifndef IOCTLDEV_COMMON_H
#define IOCTLDEV_COMMON_H

#include <linux/ioctl.h>

/* Magic number for our ioctl commands — pick something unlikely to conflict */
#define IOCTLDEV_MAGIC 'Z'

/*
 * Device statistics returned by IOCTLDEV_GET_STATS
 */
struct ioctldev_stats {
	unsigned long total_reads;    /* Number of read() calls */
	unsigned long total_writes;   /* Number of write() calls */
	unsigned long bytes_read;     /* Total bytes read */
	unsigned long bytes_written;  /* Total bytes written */
	size_t buffer_size;           /* Max buffer capacity */
	size_t data_len;              /* Current data length in buffer */
};

/*
 * Device mode values for IOCTLDEV_SET_MODE / IOCTLDEV_GET_MODE
 */
enum ioctldev_mode {
	MODE_NORMAL = 0,    /* Read/write work normally */
	MODE_READONLY = 1,  /* Writes are rejected */
	MODE_UPPERCASE = 2, /* Data is converted to uppercase on write */
};

/*
 * IOCTL command definitions
 *
 * Command          Direction    Data                 Purpose
 * ───────────────  ─────────    ──────────────────   ───────────────────────
 * CLEAR_BUFFER     None         -                    Reset buffer to empty
 * GET_STATS        Read         ioctldev_stats       Get device statistics
 * SET_MODE         Write        enum ioctldev_mode   Set the device mode
 * GET_MODE         Read         enum ioctldev_mode   Get the current mode
 * GET_BUFFER_SIZE  Read         size_t               Get buffer capacity
 */
#define IOCTLDEV_CLEAR_BUFFER   _IO(IOCTLDEV_MAGIC, 0)
#define IOCTLDEV_GET_STATS      _IOR(IOCTLDEV_MAGIC, 1, struct ioctldev_stats)
#define IOCTLDEV_SET_MODE       _IOW(IOCTLDEV_MAGIC, 2, enum ioctldev_mode)
#define IOCTLDEV_GET_MODE       _IOR(IOCTLDEV_MAGIC, 3, enum ioctldev_mode)
#define IOCTLDEV_GET_BUFFER_SIZE _IOR(IOCTLDEV_MAGIC, 4, size_t)

#endif /* IOCTLDEV_COMMON_H */
