/*
 * mydev.c - Simple Character Device Driver
 *
 * This module creates a character device at /dev/mydev that supports
 * basic read/write operations using an internal kernel buffer.
 *
 * Data flow:
 *   User writes → kernel buffer → user reads
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>

#define DEVICE_NAME "mydev"
#define CLASS_NAME  "mydev_class"
#define BUFFER_SIZE 4096

/* Device state */
static dev_t dev_number;           /* Major/minor number pair */
static struct cdev mydev_cdev;     /* Character device structure */
static struct class *mydev_class;  /* Device class for /sys/class */
static struct device *mydev_device;

/* Internal kernel buffer */
static char device_buffer[BUFFER_SIZE];
static size_t buffer_data_len;     /* How many bytes are stored */
static DEFINE_MUTEX(mydev_mutex);  /* Protects the buffer */

/*
 * mydev_open - Called when user opens /dev/mydev
 *
 * Logs the open event. No special initialization needed.
 */
static int mydev_open(struct inode *inode, struct file *filp)
{
	pr_info("mydev: device opened\n");
	return 0;
}

/*
 * mydev_release - Called when user closes /dev/mydev
 *
 * Logs the close event. No cleanup needed.
 */
static int mydev_release(struct inode *inode, struct file *filp)
{
	pr_info("mydev: device closed\n");
	return 0;
}

/*
 * mydev_read - Read data from the device buffer
 *
 * @filp: File pointer (contains file position via f_pos)
 * @user_buf: User-space destination buffer
 * @count: Number of bytes the user wants to read
 * @offset: Pointer to the current file position
 *
 * Returns the number of bytes actually read, or negative error code.
 * Respects the file position so sequential reads work correctly.
 */
static ssize_t mydev_read(struct file *filp, char __user *user_buf,
			   size_t count, loff_t *offset)
{
	size_t bytes_to_read;

	mutex_lock(&mydev_mutex);

	/* If the offset is past the data, nothing to read */
	if (*offset >= buffer_data_len) {
		mutex_unlock(&mydev_mutex);
		return 0;
	}

	/* Don't read beyond what's stored */
	bytes_to_read = min(count, buffer_data_len - (size_t)*offset);

	/* Copy data from kernel buffer to user space */
	if (copy_to_user(user_buf, device_buffer + *offset, bytes_to_read)) {
		mutex_unlock(&mydev_mutex);
		return -EFAULT;
	}

	*offset += bytes_to_read;

	mutex_unlock(&mydev_mutex);

	pr_info("mydev: read %zu bytes (offset now %lld)\n",
		bytes_to_read, *offset);
	return bytes_to_read;
}

/*
 * mydev_write - Write data to the device buffer
 *
 * @filp: File pointer
 * @user_buf: User-space source buffer
 * @count: Number of bytes the user wants to write
 * @offset: Pointer to the current file position
 *
 * Returns the number of bytes written, or negative error code.
 * Overwrites the buffer starting at the current offset.
 */
static ssize_t mydev_write(struct file *filp, const char __user *user_buf,
			    size_t count, loff_t *offset)
{
	size_t bytes_to_write;

	mutex_lock(&mydev_mutex);

	/* Don't write beyond our buffer capacity */
	if (*offset >= BUFFER_SIZE) {
		mutex_unlock(&mydev_mutex);
		return -ENOSPC;
	}

	bytes_to_write = min(count, (size_t)(BUFFER_SIZE - *offset));

	/* Copy data from user space to kernel buffer */
	if (copy_from_user(device_buffer + *offset, user_buf, bytes_to_write)) {
		mutex_unlock(&mydev_mutex);
		return -EFAULT;
	}

	*offset += bytes_to_write;

	/* Update tracked data length if we extended it */
	if (*offset > buffer_data_len)
		buffer_data_len = *offset;

	mutex_unlock(&mydev_mutex);

	pr_info("mydev: wrote %zu bytes (offset now %lld)\n",
		bytes_to_write, *offset);
	return bytes_to_write;
}

/* File operations that our driver supports */
static const struct file_operations mydev_fops = {
	.owner   = THIS_MODULE,
	.open    = mydev_open,
	.release = mydev_release,
	.read    = mydev_read,
	.write   = mydev_write,
};

/*
 * mydev_init - Module initialization
 *
 * Steps:
 *   1. Allocate a major/minor number dynamically
 *   2. Initialize and register the cdev structure
 *   3. Create a device class (shows up in /sys/class/)
 *   4. Create the device node (/dev/mydev) automatically via udev
 */
static int __init mydev_init(void)
{
	int ret;

	/* Step 1: Allocate device number */
	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0) {
		pr_err("mydev: failed to allocate device number\n");
		return ret;
	}
	pr_info("mydev: registered with major %d, minor %d\n",
		MAJOR(dev_number), MINOR(dev_number));

	/* Step 2: Initialize and add the character device */
	cdev_init(&mydev_cdev, &mydev_fops);
	mydev_cdev.owner = THIS_MODULE;

	ret = cdev_add(&mydev_cdev, dev_number, 1);
	if (ret < 0) {
		pr_err("mydev: failed to add cdev\n");
		goto err_cdev;
	}

	/* Step 3: Create device class */
	mydev_class = class_create(CLASS_NAME);
	if (IS_ERR(mydev_class)) {
		pr_err("mydev: failed to create class\n");
		ret = PTR_ERR(mydev_class);
		goto err_class;
	}

	/* Step 4: Create device node — udev will create /dev/mydev */
	mydev_device = device_create(mydev_class, NULL, dev_number,
				     NULL, DEVICE_NAME);
	if (IS_ERR(mydev_device)) {
		pr_err("mydev: failed to create device\n");
		ret = PTR_ERR(mydev_device);
		goto err_device;
	}

	/* Initialize buffer state */
	buffer_data_len = 0;
	memset(device_buffer, 0, BUFFER_SIZE);

	pr_info("mydev: module loaded successfully\n");
	return 0;

err_device:
	class_destroy(mydev_class);
err_class:
	cdev_del(&mydev_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
	return ret;
}

/*
 * mydev_exit - Module cleanup
 *
 * Undo everything in reverse order of init.
 */
static void __exit mydev_exit(void)
{
	device_destroy(mydev_class, dev_number);
	class_destroy(mydev_class);
	cdev_del(&mydev_cdev);
	unregister_chrdev_region(dev_number, 1);
	pr_info("mydev: module unloaded\n");
}

module_init(mydev_init);
module_exit(mydev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Simple character device driver with read/write support");
MODULE_VERSION("1.0");
