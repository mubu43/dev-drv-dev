/*
 * irqsim.c - Software Interrupt Simulation Driver
 *
 * Simulates hardware interrupts entirely in software using kernel timers,
 * tasklets, workqueues, and threaded work. This lets you learn the full
 * interrupt handling pattern without any physical hardware.
 *
 * The driver simulates a "sensor device" that generates periodic interrupts.
 * Each interrupt:
 *   1. Fires a "hard IRQ" handler (simulated by hrtimer callback)
 *   2. Schedules a tasklet for fast bottom-half processing
 *   3. Schedules a workqueue for deferred processing
 *   4. Stores the event data, waking up any readers
 *
 * This is exactly how real hardware interrupt drivers are structured:
 *   Hard IRQ (top half) → Tasklet/Softirq (bottom half) → Workqueue (deferred)
 *
 * Device: /dev/irqsim
 *
 * Works on any Linux system, including QEMU virtual machines.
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
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/workqueue.h>
#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/jiffies.h>
#include <linux/kfifo.h>

#define DEVICE_NAME   "irqsim"
#define CLASS_NAME    "irqsim_class"
#define EVENT_BUF_SIZE 64    /* Max events in the FIFO */
#define EVENT_MSG_SIZE 128   /* Max size of one event message */

/* Module parameters */
static int irq_interval_ms = 1000;  /* Default: 1 interrupt per second */
module_param(irq_interval_ms, int, 0644);
MODULE_PARM_DESC(irq_interval_ms, "Simulated interrupt interval in ms (default: 1000)");

static bool enable_tasklet = true;
module_param(enable_tasklet, bool, 0644);
MODULE_PARM_DESC(enable_tasklet, "Enable tasklet bottom-half (default: true)");

static bool enable_workqueue = true;
module_param(enable_workqueue, bool, 0644);
MODULE_PARM_DESC(enable_workqueue, "Enable workqueue deferred work (default: true)");

/* Device registration */
static dev_t dev_number;
static struct cdev irqsim_cdev;
static struct class *irqsim_class;
static struct device *irqsim_device;

/*
 * Event structure — represents one "interrupt event"
 * In a real driver, this would carry data from hardware registers.
 */
struct irq_event {
	unsigned long seq;         /* Sequence number */
	ktime_t timestamp;         /* When the interrupt fired */
	unsigned int irq_count;    /* Running interrupt count */
	unsigned int tasklet_count;/* Running tasklet count */
	unsigned int work_count;   /* Running work count */
	int simulated_data;        /* Fake sensor reading */
};

/* FIFO for storing event messages (readable by user space) */
static DEFINE_KFIFO(event_fifo, char, 8192);

/* Synchronization */
static DEFINE_SPINLOCK(fifo_lock);         /* Protects the FIFO in IRQ context */
static DEFINE_MUTEX(read_mutex);           /* Serializes reads */
static DECLARE_WAIT_QUEUE_HEAD(read_wq);   /* Readers block here */

/* Statistics */
static atomic_t irq_count = ATOMIC_INIT(0);
static atomic_t tasklet_count = ATOMIC_INIT(0);
static atomic_t work_count = ATOMIC_INIT(0);

/* Timer (simulates hardware interrupt source) */
static struct hrtimer irq_timer;

/* Tasklet (fast bottom-half) */
static struct tasklet_struct irq_tasklet;
static struct irq_event pending_event;  /* Shared between top/bottom half */

/* Workqueue (deferred processing) */
static struct workqueue_struct *irq_wq;
static struct work_struct irq_work;

/* Running state */
static bool timer_running;

/*
 * format_event - Format an event into a human-readable string
 * and push it into the FIFO for user-space consumption.
 */
static void push_event_message(const char *source, struct irq_event *evt)
{
	char msg[EVENT_MSG_SIZE];
	int len;
	unsigned long flags;

	len = snprintf(msg, sizeof(msg),
		       "[%s] seq=%lu irqs=%u tasklets=%u works=%u data=%d ts=%lld\n",
		       source, evt->seq, evt->irq_count,
		       evt->tasklet_count, evt->work_count,
		       evt->simulated_data, ktime_to_ns(evt->timestamp));

	spin_lock_irqsave(&fifo_lock, flags);
	kfifo_in(&event_fifo, msg, len);
	spin_unlock_irqrestore(&fifo_lock, flags);

	/* Wake up any readers waiting for data */
	wake_up_interruptible(&read_wq);
}

/*
 * ===== TOP HALF: Simulated Hard IRQ =====
 *
 * In a real driver, this would be registered with request_irq().
 * It runs in interrupt context — you CANNOT sleep, allocate memory,
 * or do anything that might block.
 *
 * Our hrtimer callback simulates this: it runs in hard IRQ context
 * on most systems (or at least in softirq context).
 *
 * The job of the top half:
 *   1. Acknowledge the interrupt (read hardware status)
 *   2. Grab the urgent data from hardware registers
 *   3. Schedule bottom-half processing
 *   4. Return as fast as possible
 */
static enum hrtimer_restart irq_timer_callback(struct hrtimer *timer)
{
	int count;

	/* Step 1: "Acknowledge" the interrupt (in real HW: write to status register) */
	count = atomic_inc_return(&irq_count);

	/* Step 2: Grab data (in real HW: read data registers) */
	pending_event.seq = count;
	pending_event.timestamp = ktime_get();
	pending_event.irq_count = count;
	pending_event.simulated_data = (int)(jiffies % 1000) - 500;  /* Fake sensor */

	pr_debug("irqsim: [IRQ] #%d fired (data=%d)\n",
		 count, pending_event.simulated_data);

	/* Step 3: Schedule bottom-half processing */
	if (enable_tasklet)
		tasklet_schedule(&irq_tasklet);

	if (enable_workqueue)
		queue_work(irq_wq, &irq_work);

	/* If neither bottom half is enabled, push event directly */
	if (!enable_tasklet && !enable_workqueue)
		push_event_message("IRQ", &pending_event);

	/* Step 4: Re-arm the timer (simulate recurring interrupts) */
	if (timer_running)
		hrtimer_forward_now(timer,
				    ms_to_ktime(irq_interval_ms));

	return timer_running ? HRTIMER_RESTART : HRTIMER_NORESTART;
}

/*
 * ===== BOTTOM HALF: Tasklet =====
 *
 * Tasklets run in softirq context — still can't sleep, but you have
 * more time than in the hard IRQ handler. They run on the same CPU
 * that scheduled them.
 *
 * Use for: fast post-processing, acknowledgments, small data copies.
 * Cannot: sleep, use mutexes, call schedule(), allocate with GFP_KERNEL.
 * Can: use spinlocks, access per-CPU data, schedule work.
 */
static void irq_tasklet_handler(unsigned long data)
{
	struct irq_event evt;
	int count;

	count = atomic_inc_return(&tasklet_count);

	/* Copy the pending data and augment it */
	evt = pending_event;
	evt.tasklet_count = count;

	pr_debug("irqsim: [TASKLET] processing IRQ #%lu (tasklet #%d)\n",
		 evt.seq, count);

	/* Push event to FIFO (using spinlock, safe in softirq) */
	push_event_message("TASKLET", &evt);
}

/*
 * ===== DEFERRED WORK: Workqueue =====
 *
 * WorkQueues run in process context — you CAN sleep, allocate memory,
 * use mutexes, and do I/O. This is where you do the heavy lifting.
 *
 * Use for: file I/O, memory allocation, complex processing, user notification.
 * Can: sleep, use mutexes, allocate with GFP_KERNEL, call any kernel API.
 */
static void irq_work_handler(struct work_struct *work)
{
	struct irq_event evt;
	int count;

	count = atomic_inc_return(&work_count);

	evt = pending_event;
	evt.work_count = count;

	pr_debug("irqsim: [WORK] deferred processing for IRQ #%lu (work #%d)\n",
		 evt.seq, count);

	/*
	 * In a real driver, you might do here:
	 *   - DMA buffer processing
	 *   - File writes
	 *   - Complex data transformations
	 *   - Notifying user-space daemons
	 */

	push_event_message("WORK", &evt);
}

/* ===== Character Device Operations ===== */

static int irqsim_open(struct inode *inode, struct file *filp)
{
	pr_info("irqsim: opened by pid %d\n", current->pid);
	return 0;
}

static int irqsim_release(struct inode *inode, struct file *filp)
{
	pr_info("irqsim: closed by pid %d\n", current->pid);
	return 0;
}

/*
 * irqsim_read - Read event messages from the FIFO
 *
 * Blocks if no events are available (unless O_NONBLOCK).
 */
static ssize_t irqsim_read(struct file *filp, char __user *user_buf,
			     size_t count, loff_t *offset)
{
	int ret;
	unsigned int copied;
	unsigned long flags;

	if (mutex_lock_interruptible(&read_mutex))
		return -ERESTARTSYS;

	/* Wait for data */
	while (kfifo_is_empty(&event_fifo)) {
		mutex_unlock(&read_mutex);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(read_wq,
					       !kfifo_is_empty(&event_fifo));
		if (ret)
			return -ERESTARTSYS;

		if (mutex_lock_interruptible(&read_mutex))
			return -ERESTARTSYS;
	}

	/* Copy from FIFO to user space */
	spin_lock_irqsave(&fifo_lock, flags);
	ret = kfifo_to_user(&event_fifo, user_buf, count, &copied);
	spin_unlock_irqrestore(&fifo_lock, flags);

	mutex_unlock(&read_mutex);

	return ret ? ret : copied;
}

/*
 * irqsim_write - Write triggers a manual "interrupt"
 *
 * Writing anything to the device manually fires an interrupt event.
 * Useful for testing without waiting for the timer.
 */
static ssize_t irqsim_write(struct file *filp, const char __user *user_buf,
			      size_t count, loff_t *offset)
{
	struct irq_event evt;
	int irq_num;

	irq_num = atomic_inc_return(&irq_count);

	evt.seq = irq_num;
	evt.timestamp = ktime_get();
	evt.irq_count = irq_num;
	evt.tasklet_count = atomic_read(&tasklet_count);
	evt.work_count = atomic_read(&work_count);
	evt.simulated_data = 42;  /* Manual trigger marker */

	push_event_message("MANUAL", &evt);

	pr_info("irqsim: manual interrupt #%d triggered\n", irq_num);
	return count;
}

static __poll_t irqsim_poll(struct file *filp, poll_table *wait)
{
	__poll_t mask = 0;

	poll_wait(filp, &read_wq, wait);

	if (!kfifo_is_empty(&event_fifo))
		mask |= POLLIN | POLLRDNORM;

	return mask;
}

static const struct file_operations irqsim_fops = {
	.owner   = THIS_MODULE,
	.open    = irqsim_open,
	.release = irqsim_release,
	.read    = irqsim_read,
	.write   = irqsim_write,
	.poll    = irqsim_poll,
};

/* ===== Sysfs Attributes ===== */

static ssize_t irq_count_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", atomic_read(&irq_count));
}
static DEVICE_ATTR_RO(irq_count);

static ssize_t tasklet_count_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", atomic_read(&tasklet_count));
}
static DEVICE_ATTR_RO(tasklet_count);

static ssize_t work_count_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", atomic_read(&work_count));
}
static DEVICE_ATTR_RO(work_count);

static ssize_t interval_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", irq_interval_ms);
}

static ssize_t interval_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 10, &val) || val < 10)
		return -EINVAL;

	irq_interval_ms = val;
	pr_info("irqsim: interval changed to %d ms\n", val);
	return count;
}
static DEVICE_ATTR_RW(interval);

static ssize_t running_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", timer_running ? 1 : 0);
}

static ssize_t running_store(struct device *dev,
			      struct device_attribute *attr,
			      const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 10, &val))
		return -EINVAL;

	if (val && !timer_running) {
		timer_running = true;
		hrtimer_start(&irq_timer, ms_to_ktime(irq_interval_ms),
			      HRTIMER_MODE_REL);
		pr_info("irqsim: timer started\n");
	} else if (!val && timer_running) {
		timer_running = false;
		hrtimer_cancel(&irq_timer);
		pr_info("irqsim: timer stopped\n");
	}

	return count;
}
static DEVICE_ATTR_RW(running);

static struct attribute *irqsim_attrs[] = {
	&dev_attr_irq_count.attr,
	&dev_attr_tasklet_count.attr,
	&dev_attr_work_count.attr,
	&dev_attr_interval.attr,
	&dev_attr_running.attr,
	NULL,
};

static const struct attribute_group irqsim_attr_group = {
	.attrs = irqsim_attrs,
};

static const struct attribute_group *irqsim_attr_groups[] = {
	&irqsim_attr_group,
	NULL,
};

/* ===== Module Init / Exit ===== */

static int __init irqsim_init(void)
{
	int ret;

	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0)
		return ret;

	cdev_init(&irqsim_cdev, &irqsim_fops);
	irqsim_cdev.owner = THIS_MODULE;

	ret = cdev_add(&irqsim_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	irqsim_class = class_create(CLASS_NAME);
	if (IS_ERR(irqsim_class)) {
		ret = PTR_ERR(irqsim_class);
		goto err_class;
	}

	irqsim_class->dev_groups = irqsim_attr_groups;

	irqsim_device = device_create(irqsim_class, NULL, dev_number,
				      NULL, DEVICE_NAME);
	if (IS_ERR(irqsim_device)) {
		ret = PTR_ERR(irqsim_device);
		goto err_device;
	}

	/* Initialize tasklet */
	tasklet_init(&irq_tasklet, irq_tasklet_handler, 0);

	/* Create dedicated workqueue */
	irq_wq = create_singlethread_workqueue("irqsim_wq");
	if (!irq_wq) {
		ret = -ENOMEM;
		goto err_wq;
	}
	INIT_WORK(&irq_work, irq_work_handler);

	/* Initialize and start the hrtimer */
	hrtimer_init(&irq_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	irq_timer.function = irq_timer_callback;
	timer_running = true;
	hrtimer_start(&irq_timer, ms_to_ktime(irq_interval_ms),
		      HRTIMER_MODE_REL);

	pr_info("irqsim: loaded (interval=%dms, major=%d)\n",
		irq_interval_ms, MAJOR(dev_number));
	pr_info("irqsim: tasklet=%s, workqueue=%s\n",
		enable_tasklet ? "on" : "off",
		enable_workqueue ? "on" : "off");
	return 0;

err_wq:
	device_destroy(irqsim_class, dev_number);
err_device:
	class_destroy(irqsim_class);
err_class:
	cdev_del(&irqsim_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
	return ret;
}

static void __exit irqsim_exit(void)
{
	/* Stop the timer first */
	timer_running = false;
	hrtimer_cancel(&irq_timer);

	/* Kill the tasklet (wait for any running instance to finish) */
	tasklet_kill(&irq_tasklet);

	/* Flush and destroy the workqueue */
	flush_workqueue(irq_wq);
	destroy_workqueue(irq_wq);

	device_destroy(irqsim_class, dev_number);
	class_destroy(irqsim_class);
	cdev_del(&irqsim_cdev);
	unregister_chrdev_region(dev_number, 1);

	pr_info("irqsim: unloaded (total: %d irqs, %d tasklets, %d works)\n",
		atomic_read(&irq_count),
		atomic_read(&tasklet_count),
		atomic_read(&work_count));
}

module_init(irqsim_init);
module_exit(irqsim_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Software interrupt simulation using hrtimer, tasklet, and workqueue");
MODULE_VERSION("1.0");
