/*
 * circbuf.c - Circular Buffer Driver (Producer-Consumer)
 *
 * This driver implements a ring buffer that simulates a streaming hardware device.
 * Writers (producers) fill the buffer, readers (consumers) drain it.
 * If the buffer is empty, readers block. If it's full, writers block.
 *
 * Key concepts demonstrated:
 *   - Ring buffer (circular buffer) data structure
 *   - Blocking I/O with wait queues
 *   - Mutex + spinlock synchronization
 *   - Multiple concurrent readers/writers
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/slab.h>

#define DEVICE_NAME "circbuf"
#define CLASS_NAME  "circbuf_class"
#define BUFFER_SIZE 4096

/* Device registration */
static dev_t dev_number;
static struct cdev circbuf_cdev;
static struct class *circbuf_class;
static struct device *circbuf_device;

/*
 * Circular buffer structure
 *
 * Layout in memory (example with size=8):
 *
 *   [ ][ ][D][D][D][ ][ ][ ]
 *          ^        ^
 *         tail     head
 *
 *   head: next position to write into
 *   tail: next position to read from
 *   count: number of bytes currently stored
 *
 * When head == tail and count == 0: buffer is empty
 * When count == BUFFER_SIZE: buffer is full
 */
static char *ring_buffer;
static size_t head;    /* Write position */
static size_t tail;    /* Read position  */
static size_t count;   /* Current number of bytes in buffer */

/* Synchronization */
static DEFINE_MUTEX(buf_mutex);
static DECLARE_WAIT_QUEUE_HEAD(read_queue);   /* Readers wait here when empty */
static DECLARE_WAIT_QUEUE_HEAD(write_queue);  /* Writers wait here when full  */

static int circbuf_open(struct inode *inode, struct file *filp)
{
	pr_info("circbuf: device opened (pid %d)\n", current->pid);
	return 0;
}

static int circbuf_release(struct inode *inode, struct file *filp)
{
	pr_info("circbuf: device closed (pid %d)\n", current->pid);
	return 0;
}

/*
 * circbuf_read - Read data from the circular buffer (consumer)
 *
 * Behavior:
 *   - If the buffer is empty and O_NONBLOCK is NOT set: block until data arrives
 *   - If the buffer is empty and O_NONBLOCK IS set: return -EAGAIN
 *   - Otherwise: read up to 'count' bytes and advance the tail pointer
 */
static ssize_t circbuf_read(struct file *filp, char __user *user_buf,
			     size_t len, loff_t *offset)
{
	size_t bytes_to_read;
	size_t first_chunk, second_chunk;
	int ret;

	mutex_lock(&buf_mutex);

	/* Wait until there is data to read */
	while (count == 0) {
		mutex_unlock(&buf_mutex);

		/* Non-blocking mode: return immediately */
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		/* Blocking mode: sleep until data is available */
		pr_info("circbuf: reader (pid %d) sleeping — buffer empty\n",
			current->pid);

		ret = wait_event_interruptible(read_queue, count > 0);
		if (ret)
			return -ERESTARTSYS;  /* Interrupted by signal */

		mutex_lock(&buf_mutex);
	}

	/* Read at most what's available */
	bytes_to_read = min(len, count);

	/*
	 * Copy data from ring buffer to user space.
	 * We may need two copies if the data wraps around.
	 *
	 *   Case 1 — no wrap:    [  ][T][D][D][D][H][  ][  ]
	 *   Case 2 — wraps:      [D][D][H][  ][  ][  ][T][D]
	 *                         ^^^^^^^^^^              ^^^^
	 *                         second_chunk       first_chunk
	 */
	first_chunk = min(bytes_to_read, BUFFER_SIZE - tail);
	second_chunk = bytes_to_read - first_chunk;

	if (copy_to_user(user_buf, ring_buffer + tail, first_chunk)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}

	if (second_chunk > 0) {
		if (copy_to_user(user_buf + first_chunk, ring_buffer, second_chunk)) {
			mutex_unlock(&buf_mutex);
			return -EFAULT;
		}
	}

	/* Advance tail pointer (wraps around) */
	tail = (tail + bytes_to_read) % BUFFER_SIZE;
	count -= bytes_to_read;

	mutex_unlock(&buf_mutex);

	/* Wake up any writers that were blocked on a full buffer */
	wake_up_interruptible(&write_queue);

	pr_info("circbuf: read %zu bytes (count now %zu)\n", bytes_to_read, count);
	return bytes_to_read;
}

/*
 * circbuf_write - Write data to the circular buffer (producer)
 *
 * Behavior:
 *   - If the buffer is full and O_NONBLOCK is NOT set: block until space is freed
 *   - If the buffer is full and O_NONBLOCK IS set: return -EAGAIN
 *   - Otherwise: write up to 'count' bytes and advance the head pointer
 */
static ssize_t circbuf_write(struct file *filp, const char __user *user_buf,
			      size_t len, loff_t *offset)
{
	size_t bytes_to_write;
	size_t first_chunk, second_chunk;
	size_t space_available;
	int ret;

	mutex_lock(&buf_mutex);

	/* Wait until there is space to write */
	while (count == BUFFER_SIZE) {
		mutex_unlock(&buf_mutex);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		pr_info("circbuf: writer (pid %d) sleeping — buffer full\n",
			current->pid);

		ret = wait_event_interruptible(write_queue,
					       count < BUFFER_SIZE);
		if (ret)
			return -ERESTARTSYS;

		mutex_lock(&buf_mutex);
	}

	/* Write at most what fits */
	space_available = BUFFER_SIZE - count;
	bytes_to_write = min(len, space_available);

	/*
	 * Copy data from user space to ring buffer.
	 * Handle wrap-around similarly to read.
	 */
	first_chunk = min(bytes_to_write, BUFFER_SIZE - head);
	second_chunk = bytes_to_write - first_chunk;

	if (copy_from_user(ring_buffer + head, user_buf, first_chunk)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}

	if (second_chunk > 0) {
		if (copy_from_user(ring_buffer, user_buf + first_chunk, second_chunk)) {
			mutex_unlock(&buf_mutex);
			return -EFAULT;
		}
	}

	/* Advance head pointer (wraps around) */
	head = (head + bytes_to_write) % BUFFER_SIZE;
	count += bytes_to_write;

	mutex_unlock(&buf_mutex);

	/* Wake up any readers that were blocked on an empty buffer */
	wake_up_interruptible(&read_queue);

	pr_info("circbuf: wrote %zu bytes (count now %zu)\n",
		bytes_to_write, count);
	return bytes_to_write;
}

static const struct file_operations circbuf_fops = {
	.owner   = THIS_MODULE,
	.open    = circbuf_open,
	.release = circbuf_release,
	.read    = circbuf_read,
	.write   = circbuf_write,
};

static int __init circbuf_init(void)
{
	int ret;

	/* Allocate ring buffer */
	ring_buffer = kzalloc(BUFFER_SIZE, GFP_KERNEL);
	if (!ring_buffer)
		return -ENOMEM;

	head = 0;
	tail = 0;
	count = 0;

	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0)
		goto err_alloc;

	cdev_init(&circbuf_cdev, &circbuf_fops);
	circbuf_cdev.owner = THIS_MODULE;

	ret = cdev_add(&circbuf_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	circbuf_class = class_create(CLASS_NAME);
	if (IS_ERR(circbuf_class)) {
		ret = PTR_ERR(circbuf_class);
		goto err_class;
	}

	circbuf_device = device_create(circbuf_class, NULL, dev_number,
				       NULL, DEVICE_NAME);
	if (IS_ERR(circbuf_device)) {
		ret = PTR_ERR(circbuf_device);
		goto err_device;
	}

	pr_info("circbuf: loaded (major %d, buffer %d bytes)\n",
		MAJOR(dev_number), BUFFER_SIZE);
	return 0;

err_device:
	class_destroy(circbuf_class);
err_class:
	cdev_del(&circbuf_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
err_alloc:
	kfree(ring_buffer);
	return ret;
}

static void __exit circbuf_exit(void)
{
	device_destroy(circbuf_class, dev_number);
	class_destroy(circbuf_class);
	cdev_del(&circbuf_cdev);
	unregister_chrdev_region(dev_number, 1);
	kfree(ring_buffer);
	pr_info("circbuf: unloaded\n");
}

module_init(circbuf_init);
module_exit(circbuf_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Circular buffer driver with blocking I/O (producer-consumer)");
MODULE_VERSION("1.0");
