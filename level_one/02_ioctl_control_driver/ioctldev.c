/*
 * ioctldev.c - IOCTL-based Control Driver
 *
 * Extends the simple character device concept by adding ioctl() control commands.
 * Supports setting device mode, clearing the buffer, and querying statistics.
 *
 * Device: /dev/ioctldev
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/ctype.h>

#include "ioctldev_common.h"

#define DEVICE_NAME "ioctldev"
#define CLASS_NAME  "ioctldev_class"
#define BUFFER_SIZE 4096

/* Device state */
static dev_t dev_number;
static struct cdev ioctldev_cdev;
static struct class *ioctldev_class;
static struct device *ioctldev_device;

/* Buffer and metadata */
static char device_buffer[BUFFER_SIZE];
static size_t buffer_data_len;
static enum ioctldev_mode current_mode;
static DEFINE_MUTEX(dev_mutex);

/* Statistics */
static unsigned long stat_reads;
static unsigned long stat_writes;
static unsigned long stat_bytes_read;
static unsigned long stat_bytes_written;

static int ioctldev_open(struct inode *inode, struct file *filp)
{
	pr_info("ioctldev: device opened\n");
	return 0;
}

static int ioctldev_release(struct inode *inode, struct file *filp)
{
	pr_info("ioctldev: device closed\n");
	return 0;
}

static ssize_t ioctldev_read(struct file *filp, char __user *user_buf,
			      size_t count, loff_t *offset)
{
	size_t bytes_to_read;

	mutex_lock(&dev_mutex);

	if (*offset >= buffer_data_len) {
		mutex_unlock(&dev_mutex);
		return 0;
	}

	bytes_to_read = min(count, buffer_data_len - (size_t)*offset);

	if (copy_to_user(user_buf, device_buffer + *offset, bytes_to_read)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	*offset += bytes_to_read;

	/* Update stats */
	stat_reads++;
	stat_bytes_read += bytes_to_read;

	mutex_unlock(&dev_mutex);
	return bytes_to_read;
}

static ssize_t ioctldev_write(struct file *filp, const char __user *user_buf,
			       size_t count, loff_t *offset)
{
	size_t bytes_to_write;
	size_t i;

	mutex_lock(&dev_mutex);

	/* Check if device is in read-only mode */
	if (current_mode == MODE_READONLY) {
		mutex_unlock(&dev_mutex);
		pr_info("ioctldev: write rejected (read-only mode)\n");
		return -EPERM;
	}

	if (*offset >= BUFFER_SIZE) {
		mutex_unlock(&dev_mutex);
		return -ENOSPC;
	}

	bytes_to_write = min(count, (size_t)(BUFFER_SIZE - *offset));

	if (copy_from_user(device_buffer + *offset, user_buf, bytes_to_write)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	/* If in uppercase mode, convert the written data */
	if (current_mode == MODE_UPPERCASE) {
		for (i = 0; i < bytes_to_write; i++)
			device_buffer[*offset + i] = toupper(device_buffer[*offset + i]);
	}

	*offset += bytes_to_write;

	if (*offset > buffer_data_len)
		buffer_data_len = *offset;

	/* Update stats */
	stat_writes++;
	stat_bytes_written += bytes_to_write;

	mutex_unlock(&dev_mutex);
	return bytes_to_write;
}

/*
 * ioctldev_ioctl - Handle ioctl commands
 *
 * This is where the control-plane logic lives. Each command performs
 * a different administrative operation on the device.
 */
static long ioctldev_ioctl(struct file *filp, unsigned int cmd,
			    unsigned long arg)
{
	struct ioctldev_stats stats;
	enum ioctldev_mode mode;
	size_t buf_size;

	/* Validate that the command uses our magic number */
	if (_IOC_TYPE(cmd) != IOCTLDEV_MAGIC)
		return -ENOTTY;

	mutex_lock(&dev_mutex);

	switch (cmd) {
	case IOCTLDEV_CLEAR_BUFFER:
		/* Reset the buffer to empty */
		memset(device_buffer, 0, BUFFER_SIZE);
		buffer_data_len = 0;
		pr_info("ioctldev: buffer cleared\n");
		break;

	case IOCTLDEV_GET_STATS:
		/* Fill in the stats structure and copy to user */
		stats.total_reads = stat_reads;
		stats.total_writes = stat_writes;
		stats.bytes_read = stat_bytes_read;
		stats.bytes_written = stat_bytes_written;
		stats.buffer_size = BUFFER_SIZE;
		stats.data_len = buffer_data_len;

		mutex_unlock(&dev_mutex);
		if (copy_to_user((void __user *)arg, &stats, sizeof(stats)))
			return -EFAULT;
		return 0;

	case IOCTLDEV_SET_MODE:
		/* Read the mode value from user space */
		mutex_unlock(&dev_mutex);
		if (copy_from_user(&mode, (void __user *)arg, sizeof(mode)))
			return -EFAULT;

		if (mode > MODE_UPPERCASE)
			return -EINVAL;

		mutex_lock(&dev_mutex);
		current_mode = mode;
		pr_info("ioctldev: mode set to %d\n", mode);
		break;

	case IOCTLDEV_GET_MODE:
		mode = current_mode;
		mutex_unlock(&dev_mutex);
		if (copy_to_user((void __user *)arg, &mode, sizeof(mode)))
			return -EFAULT;
		return 0;

	case IOCTLDEV_GET_BUFFER_SIZE:
		buf_size = BUFFER_SIZE;
		mutex_unlock(&dev_mutex);
		if (copy_to_user((void __user *)arg, &buf_size, sizeof(buf_size)))
			return -EFAULT;
		return 0;

	default:
		mutex_unlock(&dev_mutex);
		return -ENOTTY;
	}

	mutex_unlock(&dev_mutex);
	return 0;
}

static const struct file_operations ioctldev_fops = {
	.owner          = THIS_MODULE,
	.open           = ioctldev_open,
	.release        = ioctldev_release,
	.read           = ioctldev_read,
	.write          = ioctldev_write,
	.unlocked_ioctl = ioctldev_ioctl,
};

static int __init ioctldev_init(void)
{
	int ret;

	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0) {
		pr_err("ioctldev: failed to allocate device number\n");
		return ret;
	}

	cdev_init(&ioctldev_cdev, &ioctldev_fops);
	ioctldev_cdev.owner = THIS_MODULE;

	ret = cdev_add(&ioctldev_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	ioctldev_class = class_create(CLASS_NAME);
	if (IS_ERR(ioctldev_class)) {
		ret = PTR_ERR(ioctldev_class);
		goto err_class;
	}

	ioctldev_device = device_create(ioctldev_class, NULL, dev_number,
					NULL, DEVICE_NAME);
	if (IS_ERR(ioctldev_device)) {
		ret = PTR_ERR(ioctldev_device);
		goto err_device;
	}

	/* Initialize state */
	buffer_data_len = 0;
	current_mode = MODE_NORMAL;
	stat_reads = stat_writes = 0;
	stat_bytes_read = stat_bytes_written = 0;
	memset(device_buffer, 0, BUFFER_SIZE);

	pr_info("ioctldev: loaded (major %d, minor %d)\n",
		MAJOR(dev_number), MINOR(dev_number));
	return 0;

err_device:
	class_destroy(ioctldev_class);
err_class:
	cdev_del(&ioctldev_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
	return ret;
}

static void __exit ioctldev_exit(void)
{
	device_destroy(ioctldev_class, dev_number);
	class_destroy(ioctldev_class);
	cdev_del(&ioctldev_cdev);
	unregister_chrdev_region(dev_number, 1);
	pr_info("ioctldev: unloaded\n");
}

module_init(ioctldev_init);
module_exit(ioctldev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("IOCTL-based control driver with modes and statistics");
MODULE_VERSION("1.0");
