/*
 * procsysdev.c - /proc and /sys Interface Driver
 *
 * This driver demonstrates how to expose device state and configuration
 * through the procfs (/proc) and sysfs (/sys) filesystems. It creates
 * a character device backed by a buffer, then provides multiple ways
 * to inspect and control it:
 *
 *   /proc/procsysdev/stats     - Read-only device statistics
 *   /proc/procsysdev/buffer    - Read current buffer contents
 *   /proc/procsysdev/config    - Read/write device configuration
 *
 *   /sys/class/procsysdev_class/procsysdev/buffer_size   - Read buffer capacity
 *   /sys/class/procsysdev_class/procsysdev/data_len      - Read current data length
 *   /sys/class/procsysdev_class/procsysdev/mode           - Read/write device mode
 *   /sys/class/procsysdev_class/procsysdev/clear          - Write to clear buffer
 *
 * Device: /dev/procsysdev
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#define DEVICE_NAME  "procsysdev"
#define CLASS_NAME   "procsysdev_class"
#define PROC_DIR     "procsysdev"
#define BUFFER_SIZE  4096

/* Device registration */
static dev_t dev_number;
static struct cdev psd_cdev;
static struct class *psd_class;
static struct device *psd_device;

/* Buffer and state */
static char device_buffer[BUFFER_SIZE];
static size_t buffer_data_len;
static DEFINE_MUTEX(dev_mutex);

/* Statistics */
static unsigned long stat_reads;
static unsigned long stat_writes;
static unsigned long stat_bytes_read;
static unsigned long stat_bytes_written;
static unsigned long stat_opens;

/* Device mode */
enum psd_mode {
	PSD_MODE_NORMAL = 0,
	PSD_MODE_READONLY = 1,
};
static enum psd_mode current_mode = PSD_MODE_NORMAL;

/* Proc filesystem entries */
static struct proc_dir_entry *proc_dir;
static struct proc_dir_entry *proc_stats;
static struct proc_dir_entry *proc_buffer;
static struct proc_dir_entry *proc_config;

/* ===== Character Device Operations ===== */

static int psd_open(struct inode *inode, struct file *filp)
{
	mutex_lock(&dev_mutex);
	stat_opens++;
	mutex_unlock(&dev_mutex);
	pr_info("procsysdev: opened (total opens: %lu)\n", stat_opens);
	return 0;
}

static int psd_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static ssize_t psd_read(struct file *filp, char __user *user_buf,
			 size_t count, loff_t *offset)
{
	size_t bytes;

	mutex_lock(&dev_mutex);

	if (*offset >= buffer_data_len) {
		mutex_unlock(&dev_mutex);
		return 0;
	}

	bytes = min(count, buffer_data_len - (size_t)*offset);

	if (copy_to_user(user_buf, device_buffer + *offset, bytes)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	*offset += bytes;
	stat_reads++;
	stat_bytes_read += bytes;

	mutex_unlock(&dev_mutex);
	return bytes;
}

static ssize_t psd_write(struct file *filp, const char __user *user_buf,
			  size_t count, loff_t *offset)
{
	size_t bytes;

	mutex_lock(&dev_mutex);

	if (current_mode == PSD_MODE_READONLY) {
		mutex_unlock(&dev_mutex);
		return -EPERM;
	}

	if (*offset >= BUFFER_SIZE) {
		mutex_unlock(&dev_mutex);
		return -ENOSPC;
	}

	bytes = min(count, (size_t)(BUFFER_SIZE - *offset));

	if (copy_from_user(device_buffer + *offset, user_buf, bytes)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	*offset += bytes;
	if (*offset > buffer_data_len)
		buffer_data_len = *offset;

	stat_writes++;
	stat_bytes_written += bytes;

	mutex_unlock(&dev_mutex);
	return bytes;
}

static const struct file_operations psd_fops = {
	.owner   = THIS_MODULE,
	.open    = psd_open,
	.release = psd_release,
	.read    = psd_read,
	.write   = psd_write,
};

/* ===== /proc Interface ===== */

/*
 * /proc/procsysdev/stats - Show device statistics
 *
 * Uses seq_file, the standard way to generate /proc output.
 * seq_file handles buffering and partial reads automatically.
 */
static int proc_stats_show(struct seq_file *m, void *v)
{
	mutex_lock(&dev_mutex);

	seq_puts(m, "=== procsysdev statistics ===\n");
	seq_printf(m, "opens:         %lu\n", stat_opens);
	seq_printf(m, "reads:         %lu\n", stat_reads);
	seq_printf(m, "writes:        %lu\n", stat_writes);
	seq_printf(m, "bytes_read:    %lu\n", stat_bytes_read);
	seq_printf(m, "bytes_written: %lu\n", stat_bytes_written);
	seq_printf(m, "buffer_size:   %d\n", BUFFER_SIZE);
	seq_printf(m, "data_length:   %zu\n", buffer_data_len);
	seq_printf(m, "mode:          %s\n",
		   current_mode == PSD_MODE_NORMAL ? "normal" : "readonly");

	mutex_unlock(&dev_mutex);
	return 0;
}

static int proc_stats_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, proc_stats_show, NULL);
}

static const struct proc_ops proc_stats_ops = {
	.proc_open    = proc_stats_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

/*
 * /proc/procsysdev/buffer - Show current buffer contents
 *
 * Displays the buffer in a human-readable format with hex dump.
 */
static int proc_buffer_show(struct seq_file *m, void *v)
{
	size_t i;

	mutex_lock(&dev_mutex);

	seq_printf(m, "Buffer contents (%zu/%d bytes used):\n",
		   buffer_data_len, BUFFER_SIZE);
	seq_puts(m, "---\n");

	if (buffer_data_len == 0) {
		seq_puts(m, "(empty)\n");
	} else {
		/* Print as text (replacing non-printable chars) */
		seq_puts(m, "Text: \"");
		for (i = 0; i < buffer_data_len && i < 256; i++) {
			char c = device_buffer[i];
			if (c >= 32 && c < 127)
				seq_putc(m, c);
			else
				seq_putc(m, '.');
		}
		if (buffer_data_len > 256)
			seq_puts(m, "...(truncated)");
		seq_puts(m, "\"\n");

		/* Hex dump (first 128 bytes) */
		seq_puts(m, "\nHex dump:\n");
		for (i = 0; i < buffer_data_len && i < 128; i++) {
			if (i % 16 == 0)
				seq_printf(m, "  %04zx: ", i);
			seq_printf(m, "%02x ", (unsigned char)device_buffer[i]);
			if (i % 16 == 15)
				seq_putc(m, '\n');
		}
		if (buffer_data_len % 16 != 0)
			seq_putc(m, '\n');
	}

	seq_puts(m, "---\n");
	mutex_unlock(&dev_mutex);
	return 0;
}

static int proc_buffer_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, proc_buffer_show, NULL);
}

static const struct proc_ops proc_buffer_ops = {
	.proc_open    = proc_buffer_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

/*
 * /proc/procsysdev/config - Read/write configuration
 *
 * Read:  shows current config in "key=value" format
 * Write: accepts "mode=normal" or "mode=readonly" or "clear"
 */
static int proc_config_show(struct seq_file *m, void *v)
{
	mutex_lock(&dev_mutex);
	seq_printf(m, "mode=%s\n",
		   current_mode == PSD_MODE_NORMAL ? "normal" : "readonly");
	seq_printf(m, "buffer_size=%d\n", BUFFER_SIZE);
	mutex_unlock(&dev_mutex);
	return 0;
}

static int proc_config_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, proc_config_show, NULL);
}

static ssize_t proc_config_write(struct file *filp, const char __user *user_buf,
				  size_t count, loff_t *offset)
{
	char cmd[64];
	size_t len = min(count, sizeof(cmd) - 1);

	if (copy_from_user(cmd, user_buf, len))
		return -EFAULT;
	cmd[len] = '\0';

	/* Strip trailing newline */
	if (len > 0 && cmd[len - 1] == '\n')
		cmd[len - 1] = '\0';

	mutex_lock(&dev_mutex);

	if (strcmp(cmd, "mode=normal") == 0) {
		current_mode = PSD_MODE_NORMAL;
		pr_info("procsysdev: mode set to normal via /proc\n");
	} else if (strcmp(cmd, "mode=readonly") == 0) {
		current_mode = PSD_MODE_READONLY;
		pr_info("procsysdev: mode set to readonly via /proc\n");
	} else if (strcmp(cmd, "clear") == 0) {
		memset(device_buffer, 0, BUFFER_SIZE);
		buffer_data_len = 0;
		pr_info("procsysdev: buffer cleared via /proc\n");
	} else {
		mutex_unlock(&dev_mutex);
		pr_warn("procsysdev: unknown command: '%s'\n", cmd);
		return -EINVAL;
	}

	mutex_unlock(&dev_mutex);
	return count;
}

static const struct proc_ops proc_config_ops = {
	.proc_open    = proc_config_open,
	.proc_read    = seq_read,
	.proc_write   = proc_config_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

/* ===== /sys (sysfs) Interface ===== */

/*
 * Sysfs attributes are exposed as files under
 * /sys/class/procsysdev_class/procsysdev/
 *
 * Each attribute has a _show (read) and optional _store (write) function.
 */

/* /sys/.../buffer_size - Read only */
static ssize_t buffer_size_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", BUFFER_SIZE);
}
static DEVICE_ATTR_RO(buffer_size);

/* /sys/.../data_len - Read only */
static ssize_t data_len_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	ssize_t ret;

	mutex_lock(&dev_mutex);
	ret = sysfs_emit(buf, "%zu\n", buffer_data_len);
	mutex_unlock(&dev_mutex);
	return ret;
}
static DEVICE_ATTR_RO(data_len);

/* /sys/.../mode - Read/write */
static ssize_t mode_show(struct device *dev,
			  struct device_attribute *attr, char *buf)
{
	ssize_t ret;

	mutex_lock(&dev_mutex);
	ret = sysfs_emit(buf, "%s\n",
			 current_mode == PSD_MODE_NORMAL ? "normal" : "readonly");
	mutex_unlock(&dev_mutex);
	return ret;
}

static ssize_t mode_store(struct device *dev,
			   struct device_attribute *attr,
			   const char *buf, size_t count)
{
	mutex_lock(&dev_mutex);

	if (sysfs_streq(buf, "normal")) {
		current_mode = PSD_MODE_NORMAL;
		pr_info("procsysdev: mode set to normal via sysfs\n");
	} else if (sysfs_streq(buf, "readonly")) {
		current_mode = PSD_MODE_READONLY;
		pr_info("procsysdev: mode set to readonly via sysfs\n");
	} else {
		mutex_unlock(&dev_mutex);
		return -EINVAL;
	}

	mutex_unlock(&dev_mutex);
	return count;
}
static DEVICE_ATTR_RW(mode);

/* /sys/.../clear - Write only (write anything to clear the buffer) */
static ssize_t clear_store(struct device *dev,
			    struct device_attribute *attr,
			    const char *buf, size_t count)
{
	mutex_lock(&dev_mutex);
	memset(device_buffer, 0, BUFFER_SIZE);
	buffer_data_len = 0;
	mutex_unlock(&dev_mutex);
	pr_info("procsysdev: buffer cleared via sysfs\n");
	return count;
}
static DEVICE_ATTR_WO(clear);

/* /sys/.../stats - Read only, compact one-line stats */
static ssize_t stats_show(struct device *dev,
			   struct device_attribute *attr, char *buf)
{
	ssize_t ret;

	mutex_lock(&dev_mutex);
	ret = sysfs_emit(buf,
		"opens=%lu reads=%lu writes=%lu bytes_r=%lu bytes_w=%lu data_len=%zu\n",
		stat_opens, stat_reads, stat_writes,
		stat_bytes_read, stat_bytes_written, buffer_data_len);
	mutex_unlock(&dev_mutex);
	return ret;
}
static DEVICE_ATTR_RO(stats);

/* Group all sysfs attributes */
static struct attribute *psd_attrs[] = {
	&dev_attr_buffer_size.attr,
	&dev_attr_data_len.attr,
	&dev_attr_mode.attr,
	&dev_attr_clear.attr,
	&dev_attr_stats.attr,
	NULL,
};

static const struct attribute_group psd_attr_group = {
	.attrs = psd_attrs,
};

static const struct attribute_group *psd_attr_groups[] = {
	&psd_attr_group,
	NULL,
};

/* ===== Module Init / Exit ===== */

static int __init procsysdev_init(void)
{
	int ret;

	/* Initialize state */
	memset(device_buffer, 0, BUFFER_SIZE);
	buffer_data_len = 0;
	stat_reads = stat_writes = stat_bytes_read = stat_bytes_written = 0;
	stat_opens = 0;
	current_mode = PSD_MODE_NORMAL;

	/* Register character device */
	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0)
		return ret;

	cdev_init(&psd_cdev, &psd_fops);
	psd_cdev.owner = THIS_MODULE;

	ret = cdev_add(&psd_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	psd_class = class_create(CLASS_NAME);
	if (IS_ERR(psd_class)) {
		ret = PTR_ERR(psd_class);
		goto err_class;
	}

	/* Apply sysfs attribute groups to the device */
	psd_class->dev_groups = psd_attr_groups;

	psd_device = device_create(psd_class, NULL, dev_number,
				   NULL, DEVICE_NAME);
	if (IS_ERR(psd_device)) {
		ret = PTR_ERR(psd_device);
		goto err_device;
	}

	/* Create /proc entries */
	proc_dir = proc_mkdir(PROC_DIR, NULL);
	if (!proc_dir) {
		ret = -ENOMEM;
		goto err_proc_dir;
	}

	proc_stats = proc_create("stats", 0444, proc_dir, &proc_stats_ops);
	if (!proc_stats) {
		ret = -ENOMEM;
		goto err_proc_stats;
	}

	proc_buffer = proc_create("buffer", 0444, proc_dir, &proc_buffer_ops);
	if (!proc_buffer) {
		ret = -ENOMEM;
		goto err_proc_buffer;
	}

	proc_config = proc_create("config", 0644, proc_dir, &proc_config_ops);
	if (!proc_config) {
		ret = -ENOMEM;
		goto err_proc_config;
	}

	pr_info("procsysdev: loaded (major %d)\n", MAJOR(dev_number));
	pr_info("procsysdev: /proc/%s/ entries created\n", PROC_DIR);
	pr_info("procsysdev: sysfs attributes at /sys/class/%s/%s/\n",
		CLASS_NAME, DEVICE_NAME);
	return 0;

err_proc_config:
	proc_remove(proc_buffer);
err_proc_buffer:
	proc_remove(proc_stats);
err_proc_stats:
	proc_remove(proc_dir);
err_proc_dir:
	device_destroy(psd_class, dev_number);
err_device:
	class_destroy(psd_class);
err_class:
	cdev_del(&psd_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
	return ret;
}

static void __exit procsysdev_exit(void)
{
	proc_remove(proc_config);
	proc_remove(proc_buffer);
	proc_remove(proc_stats);
	proc_remove(proc_dir);

	device_destroy(psd_class, dev_number);
	class_destroy(psd_class);
	cdev_del(&psd_cdev);
	unregister_chrdev_region(dev_number, 1);

	pr_info("procsysdev: unloaded\n");
}

module_init(procsysdev_init);
module_exit(procsysdev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("/proc and /sys interface driver with stats, config, and buffer view");
MODULE_VERSION("1.0");
