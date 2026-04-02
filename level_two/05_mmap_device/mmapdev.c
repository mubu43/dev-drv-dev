/*
 * mmapdev.c - Memory-Mapped Device Driver
 *
 * This driver exposes a kernel-allocated buffer to user space via mmap().
 * User-space programs can read/write the buffer directly through pointer
 * access — no system calls needed after the initial mapping. This is
 * the "zero-copy" pattern used by high-performance drivers (NICs, GPUs, etc.).
 *
 * The driver also supports regular read/write for comparison, and
 * provides an ioctl to get buffer information.
 *
 * Device: /dev/mmapdev
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/ioctl.h>

#define DEVICE_NAME  "mmapdev"
#define CLASS_NAME   "mmapdev_class"

/*
 * Buffer size must be page-aligned for mmap.
 * PAGE_SIZE is typically 4096 bytes on x86/ARM.
 * We'll use 4 pages = 16KB.
 */
#define NUM_PAGES    4
#define BUFFER_SIZE  (NUM_PAGES * PAGE_SIZE)

/* IOCTL definitions */
#define MMAPDEV_MAGIC 'M'

struct mmapdev_info {
	unsigned long buffer_size;    /* Total buffer size in bytes */
	unsigned long page_size;      /* System page size */
	unsigned int  num_pages;      /* Number of pages */
	unsigned long phys_addr;      /* Physical address (for educational use) */
};

#define MMAPDEV_GET_INFO    _IOR(MMAPDEV_MAGIC, 0, struct mmapdev_info)
#define MMAPDEV_CLEAR       _IO(MMAPDEV_MAGIC, 1)

/* Device registration */
static dev_t dev_number;
static struct cdev mmapdev_cdev;
static struct class *mmapdev_class;
static struct device *mmapdev_device;

/*
 * The shared buffer.
 * We use kmalloc with __GFP_COMP to get compound pages that are
 * physically contiguous — required for remap_pfn_range.
 *
 * In production, you might use dma_alloc_coherent() for DMA-capable
 * buffers, or vmalloc_user() for large non-contiguous mappings.
 */
static char *shared_buffer;
static DEFINE_MUTEX(dev_mutex);

static int mmapdev_open(struct inode *inode, struct file *filp)
{
	pr_info("mmapdev: opened by pid %d\n", current->pid);
	return 0;
}

static int mmapdev_release(struct inode *inode, struct file *filp)
{
	pr_info("mmapdev: closed by pid %d\n", current->pid);
	return 0;
}

/*
 * mmapdev_read - Read via syscall (for comparison with mmap)
 *
 * This works but requires a copy from kernel to user space.
 * mmap avoids this copy entirely.
 */
static ssize_t mmapdev_read(struct file *filp, char __user *user_buf,
			     size_t count, loff_t *offset)
{
	size_t bytes_to_read;

	mutex_lock(&dev_mutex);

	if (*offset >= BUFFER_SIZE) {
		mutex_unlock(&dev_mutex);
		return 0;
	}

	bytes_to_read = min(count, (size_t)(BUFFER_SIZE - *offset));

	if (copy_to_user(user_buf, shared_buffer + *offset, bytes_to_read)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	*offset += bytes_to_read;
	mutex_unlock(&dev_mutex);

	return bytes_to_read;
}

/*
 * mmapdev_write - Write via syscall (for comparison with mmap)
 */
static ssize_t mmapdev_write(struct file *filp, const char __user *user_buf,
			      size_t count, loff_t *offset)
{
	size_t bytes_to_write;

	mutex_lock(&dev_mutex);

	if (*offset >= BUFFER_SIZE) {
		mutex_unlock(&dev_mutex);
		return -ENOSPC;
	}

	bytes_to_write = min(count, (size_t)(BUFFER_SIZE - *offset));

	if (copy_from_user(shared_buffer + *offset, user_buf, bytes_to_write)) {
		mutex_unlock(&dev_mutex);
		return -EFAULT;
	}

	*offset += bytes_to_write;
	mutex_unlock(&dev_mutex);

	return bytes_to_write;
}

/*
 * mmapdev_mmap - Map the kernel buffer into user space
 *
 * After this call, the user-space program can access the buffer
 * directly through pointer operations — no read()/write() syscalls needed.
 *
 * How it works:
 *   1. User calls mmap(NULL, size, ..., fd, 0)
 *   2. Kernel creates a VMA (virtual memory area) for the mapping
 *   3. We call remap_pfn_range() to make the VMA's page table entries
 *      point to our physical buffer pages
 *   4. User-space pointer now accesses our kernel buffer directly
 *
 * Security note: We set VM_DONTEXPAND | VM_DONTDUMP to prevent the
 * mapping from being expanded or included in core dumps.
 */
static int mmapdev_mmap(struct file *filp, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;
	unsigned long pfn;

	/* Don't allow mapping more than our buffer */
	if (size > BUFFER_SIZE) {
		pr_err("mmapdev: mmap size %lu exceeds buffer %lu\n",
		       size, (unsigned long)BUFFER_SIZE);
		return -EINVAL;
	}

	/* Don't allow offset-based partial mappings beyond the buffer */
	if (vma->vm_pgoff * PAGE_SIZE + size > BUFFER_SIZE) {
		pr_err("mmapdev: mmap offset+size exceeds buffer\n");
		return -EINVAL;
	}

	/*
	 * Get the page frame number (PFN) of our buffer.
	 * virt_to_phys() converts virtual address → physical address.
	 * We then shift right by PAGE_SHIFT to get the PFN.
	 */
	pfn = virt_to_phys(shared_buffer) >> PAGE_SHIFT;
	pfn += vma->vm_pgoff;  /* Account for offset */

	/* Prevent the VMA from being expanded or dumped */
	vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);

	/*
	 * remap_pfn_range: Map physical pages into user virtual address space
	 *
	 * Parameters:
	 *   vma       - the virtual memory area to map into
	 *   vm_start  - user-space virtual start address
	 *   pfn       - page frame number of the first physical page
	 *   size      - number of bytes to map
	 *   vm_page_prot - page protection flags (read/write/exec)
	 */
	if (remap_pfn_range(vma, vma->vm_start, pfn, size,
			    vma->vm_page_prot)) {
		pr_err("mmapdev: remap_pfn_range failed\n");
		return -EAGAIN;
	}

	pr_info("mmapdev: mmap successful (size=%lu, pfn=0x%lx)\n",
		size, pfn);
	return 0;
}

static long mmapdev_ioctl(struct file *filp, unsigned int cmd,
			   unsigned long arg)
{
	struct mmapdev_info info;

	switch (cmd) {
	case MMAPDEV_GET_INFO:
		info.buffer_size = BUFFER_SIZE;
		info.page_size = PAGE_SIZE;
		info.num_pages = NUM_PAGES;
		info.phys_addr = virt_to_phys(shared_buffer);

		if (copy_to_user((void __user *)arg, &info, sizeof(info)))
			return -EFAULT;
		return 0;

	case MMAPDEV_CLEAR:
		mutex_lock(&dev_mutex);
		memset(shared_buffer, 0, BUFFER_SIZE);
		mutex_unlock(&dev_mutex);
		pr_info("mmapdev: buffer cleared\n");
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations mmapdev_fops = {
	.owner          = THIS_MODULE,
	.open           = mmapdev_open,
	.release        = mmapdev_release,
	.read           = mmapdev_read,
	.write          = mmapdev_write,
	.mmap           = mmapdev_mmap,
	.unlocked_ioctl = mmapdev_ioctl,
};

static int __init mmapdev_init(void)
{
	int ret;

	/*
	 * Allocate physically contiguous, page-aligned memory.
	 * get_order() calculates the allocation order for the given size.
	 * __GFP_ZERO zeroes the buffer.
	 */
	shared_buffer = (char *)__get_free_pages(GFP_KERNEL | __GFP_ZERO,
						  get_order(BUFFER_SIZE));
	if (!shared_buffer) {
		pr_err("mmapdev: failed to allocate %lu bytes\n",
		       (unsigned long)BUFFER_SIZE);
		return -ENOMEM;
	}

	pr_info("mmapdev: allocated %lu bytes (%u pages) at virt=0x%px phys=0x%llx\n",
		(unsigned long)BUFFER_SIZE, NUM_PAGES,
		shared_buffer, (unsigned long long)virt_to_phys(shared_buffer));

	ret = alloc_chrdev_region(&dev_number, 0, 1, DEVICE_NAME);
	if (ret < 0)
		goto err_alloc;

	cdev_init(&mmapdev_cdev, &mmapdev_fops);
	mmapdev_cdev.owner = THIS_MODULE;

	ret = cdev_add(&mmapdev_cdev, dev_number, 1);
	if (ret < 0)
		goto err_cdev;

	mmapdev_class = class_create(CLASS_NAME);
	if (IS_ERR(mmapdev_class)) {
		ret = PTR_ERR(mmapdev_class);
		goto err_class;
	}

	mmapdev_device = device_create(mmapdev_class, NULL, dev_number,
				       NULL, DEVICE_NAME);
	if (IS_ERR(mmapdev_device)) {
		ret = PTR_ERR(mmapdev_device);
		goto err_device;
	}

	pr_info("mmapdev: loaded (major %d, buffer %lu bytes)\n",
		MAJOR(dev_number), (unsigned long)BUFFER_SIZE);
	return 0;

err_device:
	class_destroy(mmapdev_class);
err_class:
	cdev_del(&mmapdev_cdev);
err_cdev:
	unregister_chrdev_region(dev_number, 1);
err_alloc:
	free_pages((unsigned long)shared_buffer, get_order(BUFFER_SIZE));
	return ret;
}

static void __exit mmapdev_exit(void)
{
	device_destroy(mmapdev_class, dev_number);
	class_destroy(mmapdev_class);
	cdev_del(&mmapdev_cdev);
	unregister_chrdev_region(dev_number, 1);
	free_pages((unsigned long)shared_buffer, get_order(BUFFER_SIZE));
	pr_info("mmapdev: unloaded\n");
}

module_init(mmapdev_init);
module_exit(mmapdev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Memory-mapped device driver demonstrating zero-copy mmap");
MODULE_VERSION("1.0");
