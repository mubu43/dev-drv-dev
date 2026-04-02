/*
 * polldev.c - Poll/Select Enabled Character Device Driver
 *
 * A character device with a ring buffer that supports poll(), select(),
 * and epoll() in addition to blocking read/write. This is how real
 * drivers integrate with event loops.
 *
 * The driver also simulates periodic "hardware" data generation via a
 * kernel timer, so you can observe poll() waking up even without a
 * user-space writer.
 *
 * Device: /dev/polldev
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/jiffies.h>

#define DEVICE_NAME  "polldev"
#define CLASS_NAME   "polldev_class"
#define BUFFER_SIZE  4096

/* Simulated data generation interval (milliseconds) */
static int data_interval_ms = 0;  /* 0 = disabled by default */
module_param(data_interval_ms, int, 0644);
MODULE_PARM_DESC(data_interval_ms,
	"Interval in ms for simulated data generation (0 = disabled)");

/* Device registration */
static dev_t dev_number;
static struct cdev polldev_cdev;
static struct class *polldev_class;
static struct device *polldev_device;

/* Ring buffer */
static char *ring_buffer;
static size_t head, tail, count;

/* Synchronization */
static DEFINE_MUTEX(buf_mutex);
static DECLARE_WAIT_QUEUE_HEAD(read_wq);
static DECLARE_WAIT_QUEUE_HEAD(write_wq);

/* Timer for simulated data generation */
static struct timer_list data_timer;
static unsigned int sim_counter;

/*
 * simulate_data - Timer callback that injects data into the buffer
 *
 * This simulates hardware that periodically produces data (like a sensor
 * or network interface). In a real driver, this would be triggered by
 * a hardware interrupt instead of a software timer.
 */
static void simulate_data(struct timer_list *t)
{
	char msg[64];
	int len, i;
	size_t space;

	mutex_lock(&buf_mutex);

	space = BUFFER_SIZE - count;
	len = snprintf(msg, sizeof(msg), "[SIM %u] sensor=%d\n",
		       sim_counter++, (int)(jiffies % 100));

	if ((size_t)len > space)
		len = space;  /* Truncate if buffer is nearly full */

	if (len > 0) {
		for (i = 0; i < len; i++) {
			ring_buffer[head] = msg[i];
			head = (head + 1) % BUFFER_SIZE;
		}
		count += len;

		/* Wake up readers — new data is available */
		wake_up_interruptible(&read_wq);
	}

	mutex_unlock(&buf_mutex);

	/* Re-arm the timer */
	if (data_interval_ms > 0)
		mod_timer(&data_timer,
			  jiffies + msecs_to_jiffies(data_interval_ms));
}

static int polldev_open(struct inode *inode, struct file *filp)
{
	pr_info("polldev: opened by pid %d\n", current->pid);
	return 0;
}

static int polldev_release(struct inode *inode, struct file *filp)
{
	pr_info("polldev: closed by pid %d\n", current->pid);
	return 0;
}

/*
 * polldev_read - Read from ring buffer with blocking support
 */
static ssize_t polldev_read(struct file *filp, char __user *user_buf,
			     size_t len, loff_t *offset)
{
	size_t bytes_to_read, first, second;
	int ret;

	mutex_lock(&buf_mutex);

	while (count == 0) {
		mutex_unlock(&buf_mutex);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(read_wq, count > 0);
		if (ret)
			return -ERESTARTSYS;

		mutex_lock(&buf_mutex);
	}

	bytes_to_read = min(len, count);
	first = min(bytes_to_read, BUFFER_SIZE - tail);
	second = bytes_to_read - first;

	if (copy_to_user(user_buf, ring_buffer + tail, first)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}
	if (second > 0 &&
	    copy_to_user(user_buf + first, ring_buffer, second)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}

	tail = (tail + bytes_to_read) % BUFFER_SIZE;
	count -= bytes_to_read;

	mutex_unlock(&buf_mutex);

	wake_up_interruptible(&write_wq);
	return bytes_to_read;
}

/*
 * polldev_write - Write to ring buffer with blocking support
 */
static ssize_t polldev_write(struct file *filp, const char __user *user_buf,
			      size_t len, loff_t *offset)
{
	size_t bytes_to_write, space, first, second;
	int ret;

	mutex_lock(&buf_mutex);

	while (count == BUFFER_SIZE) {
		mutex_unlock(&buf_mutex);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(write_wq,
					       count < BUFFER_SIZE);
		if (ret)
			return -ERESTARTSYS;

		mutex_lock(&buf_mutex);
	}

	space = BUFFER_SIZE - count;
	bytes_to_write = min(len, space);
	first = min(bytes_to_write, BUFFER_SIZE - head);
	second = bytes_to_write - first;

	if (copy_from_user(ring_buffer + head, user_buf, first)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}
	if (second > 0 &&
	    copy_from_user(ring_buffer, user_buf + first, second)) {
		mutex_unlock(&buf_mutex);
		return -EFAULT;
	}

	head = (head + bytes_to_write) % BUFFER_SIZE;
	count += bytes_to_write;

	mutex_unlock(&buf_mutex);

	wake_up_interruptible(&read_wq);
	return bytes_to_write;
}

/*
 * polldev_poll - The heart of this driver
 *
 * Called by the kernel when user space calls poll(), select(), or epoll_wait().
 * Our job:
 *   1. Register our wait queues with the poll table
 *   2. Return a bitmask of currently ready conditions
 *
 * The kernel uses the wait queues to know when to re-check our readiness.
 * We return the CURRENT state — we do NOT block here.
 *
 * Return bitmask values:
 *   POLLIN  | POLLRDNORM  → readable (there is data to read)
 *   POLLOUT | POLLWRNORM  → writable (there is space to write)
 */
static __poll_t polldev_poll(struct file *filp, poll_table *wait)
{
	__poll_t mask = 0;

	mutex_lock(&buf_mutex);

	/*
	 * Register our wait queues. This does NOT cause us to sleep.
	 * It tells the poll infrastructure: "wake me when these queues
	 * fire, then call poll() again to get the updated mask."
	 */
	poll_wait(filp, &read_wq, wait);
	poll_wait(filp, &write_wq, wait);

	/* Check current conditions */
	if (count > 0)
		mask |= POLLIN | POLLRDNORM;     /* Readable */

	if (count < BUFFER_SIZE)
		mask |= POLLOUT | POLLWRNORM;    /* Writable */

	mutex_unlock(&buf_mutex);

	return mask;
}

static const struct file_operations polldev_fops = {
	.owner   = THIS_MODULE,
	.open    = polldev_open,
	.release = polldev_release,
	.read    = polldev_read,
	.write   = polldev_write,
	.poll    = polldev_poll,
};

static int __init polldev_init(void)
{
	int ret;

	ring_buffer = kzalloc(BUFFER_SIZE, GFP_KERNEL);
	if (!ring_buffer)
		return -ENOMEM;

	head = tail = count = 0;
	sim_counter = 0;

	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0)
		goto err_alloc;

	cdev_init(&polldev_cdev, &polldev_fops);
	polldev_cdev.owner = THIS_MODULE;

	ret = cdev_add(&polldev_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	polldev_class = class_create(CLASS_NAME);
	if (IS_ERR(polldev_class)) {
		ret = PTR_ERR(polldev_class);
		goto err_class;
	}

	polldev_device = device_create(polldev_class, NULL, dev_number,
				       NULL, DEVICE_NAME);
	if (IS_ERR(polldev_device)) {
		ret = PTR_ERR(polldev_device);
		goto err_device;
	}

	/* Set up the optional data generation timer */
	timer_setup(&data_timer, simulate_data, 0);
	if (data_interval_ms > 0) {
		mod_timer(&data_timer,
			  jiffies + msecs_to_jiffies(data_interval_ms));
		pr_info("polldev: data simulation enabled (%d ms interval)\n",
			data_interval_ms);
	}

	pr_info("polldev: loaded (major %d)\n", MAJOR(dev_number));
	return 0;

err_device:
	class_destroy(polldev_class);
err_class:
	cdev_del(&polldev_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
err_alloc:
	kfree(ring_buffer);
	return ret;
}

static void __exit polldev_exit(void)
{
	del_timer_sync(&data_timer);
	device_destroy(polldev_class, dev_number);
	class_destroy(polldev_class);
	cdev_del(&polldev_cdev);
	unregister_chrdev_region(dev_number, 1);
	kfree(ring_buffer);
	pr_info("polldev: unloaded\n");
}

module_init(polldev_init);
module_exit(polldev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Poll/select/epoll enabled character device driver");
MODULE_VERSION("1.0");
