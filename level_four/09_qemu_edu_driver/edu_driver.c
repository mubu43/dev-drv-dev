/*
 * edu_driver.c - Linux Driver for the QEMU "edu" Educational PCI Device
 *
 * The QEMU "edu" device is a virtual PCI device designed specifically for
 * teaching kernel driver development. It provides:
 *   - MMIO registers for identification and liveness checks
 *   - A hardware factorial computation engine
 *   - An interrupt controller (INTx and MSI)
 *   - A DMA controller with a 4KB on-device buffer
 *
 * PCI ID: 1234:11e8
 * MMIO BAR: Region 0 (1 MB)
 *
 * This driver exposes the edu device as /dev/edu0 and provides:
 *   - read()  : Read the last factorial result
 *   - write() : Request a factorial computation
 *   - ioctl() : Various device operations (liveness, DMA, status)
 *   - sysfs   : Device identification, status, IRQ count
 *
 * To use: run QEMU with  -device edu
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/pci.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/dma-mapping.h>

#define DRIVER_NAME  "edu"
#define CLASS_NAME   "edu_class"

/* PCI Vendor/Device ID for the QEMU edu device */
#define EDU_VENDOR_ID  0x1234
#define EDU_DEVICE_ID  0x11e8

/*
 * MMIO Register Map (from QEMU edu device spec)
 *
 * Offset  Size  Access  Description
 * ------  ----  ------  ------------------------------------------
 * 0x00    4     RO      Identification (0xRRrr00edu)
 * 0x04    4     RW      Liveness check (inverts value)
 * 0x08    4     RW      Factorial computation
 * 0x20    4     RW      Status register
 * 0x24    4     RO      Interrupt status register
 * 0x60    4     WO      Interrupt raise register
 * 0x64    4     WO      Interrupt acknowledge register
 * 0x80    8     RW      DMA source address
 * 0x88    8     RW      DMA destination address
 * 0x90    8     RW      DMA transfer count
 * 0x98    8     RW      DMA command register
 */
#define EDU_REG_ID           0x00
#define EDU_REG_LIVENESS     0x04
#define EDU_REG_FACTORIAL    0x08
#define EDU_REG_STATUS       0x20
#define EDU_REG_IRQ_STATUS   0x24
#define EDU_REG_IRQ_RAISE    0x60
#define EDU_REG_IRQ_ACK      0x64
#define EDU_REG_DMA_SRC      0x80
#define EDU_REG_DMA_DST      0x88
#define EDU_REG_DMA_COUNT    0x90
#define EDU_REG_DMA_CMD      0x98

/* Status register bits */
#define EDU_STATUS_COMPUTING   0x01  /* Factorial computation in progress */
#define EDU_STATUS_IRQ_ENABLE  0x80  /* Enable interrupt on factorial completion */

/* DMA command register bits */
#define EDU_DMA_START      0x01  /* Start DMA transfer */
#define EDU_DMA_FROM_DEV   0x02  /* Direction: 0=RAM→device, 1=device→RAM */
#define EDU_DMA_IRQ        0x04  /* Raise IRQ 0x100 when DMA completes */

/* DMA buffer inside the edu device is at offset 0x40000, size 4096 */
#define EDU_DMA_BUF_OFFSET 0x40000
#define EDU_DMA_BUF_SIZE   4096

/* IRQ status bits */
#define EDU_IRQ_FACT_DONE  0x01   /* Factorial computation completed */
#define EDU_IRQ_DMA_DONE   0x100  /* DMA transfer completed */

/* Shared IOCTL definitions (also used by user-space test programs) */
#include "edu_ioctl.h"

/* Per-device structure */
struct edu_device {
	struct pci_dev *pdev;
	void __iomem *mmio;        /* Mapped MMIO region */
	struct cdev cdev;
	dev_t devno;
	struct device *dev;

	/* DMA buffer */
	void *dma_buf;
	dma_addr_t dma_handle;     /* Physical/bus address for DMA */

	/* Interrupt handling */
	atomic_t irq_count;
	u32 irq_status;            /* Last interrupt status */
	wait_queue_head_t irq_wq;
	bool fact_done;            /* Factorial computation completed */
	bool dma_done;             /* DMA transfer completed */

	struct mutex lock;
};

static struct class *edu_class;
static int edu_major;

/* ===== MMIO Helpers ===== */

static inline u32 edu_read32(struct edu_device *edu, u32 offset)
{
	return ioread32(edu->mmio + offset);
}

static inline void edu_write32(struct edu_device *edu, u32 offset, u32 value)
{
	iowrite32(value, edu->mmio + offset);
}

static inline u64 edu_read64(struct edu_device *edu, u32 offset)
{
	u32 lo = ioread32(edu->mmio + offset);
	u32 hi = ioread32(edu->mmio + offset + 4);
	return ((u64)hi << 32) | lo;
}

static inline void edu_write64(struct edu_device *edu, u32 offset, u64 value)
{
	iowrite32((u32)value, edu->mmio + offset);
	iowrite32((u32)(value >> 32), edu->mmio + offset + 4);
}

/* ===== Interrupt Handler ===== */

/*
 * edu_irq_handler - Handle interrupts from the edu device
 *
 * The edu device raises interrupts for:
 *   - Factorial computation complete (bit 0x01)
 *   - DMA transfer complete (bit 0x100)
 *
 * We read the interrupt status, acknowledge it, and wake up
 * any waiters.
 */
static irqreturn_t edu_irq_handler(int irq, void *dev_id)
{
	struct edu_device *edu = dev_id;
	u32 status;

	/* Read interrupt status */
	status = edu_read32(edu, EDU_REG_IRQ_STATUS);
	if (status == 0)
		return IRQ_NONE;  /* Not our interrupt */

	/* Acknowledge the interrupt (clear the bits) */
	edu_write32(edu, EDU_REG_IRQ_ACK, status);

	/* Record what happened */
	edu->irq_status = status;
	atomic_inc(&edu->irq_count);

	if (status & EDU_IRQ_FACT_DONE) {
		edu->fact_done = true;
		pr_debug("edu: factorial computation complete (IRQ)\n");
	}

	if (status & EDU_IRQ_DMA_DONE) {
		edu->dma_done = true;
		pr_debug("edu: DMA transfer complete (IRQ)\n");
	}

	/* Wake up anyone waiting */
	wake_up_interruptible(&edu->irq_wq);

	return IRQ_HANDLED;
}

/* ===== Character Device Operations ===== */

static int edu_open(struct inode *inode, struct file *filp)
{
	struct edu_device *edu;

	edu = container_of(inode->i_cdev, struct edu_device, cdev);
	filp->private_data = edu;

	pr_info("edu: device opened\n");
	return 0;
}

static int edu_release(struct inode *inode, struct file *filp)
{
	pr_info("edu: device closed\n");
	return 0;
}

/*
 * edu_read - Read the current factorial result
 *
 * Returns the 4-byte value from the factorial register.
 * If a computation is in progress, blocks until it completes
 * (if interrupts are enabled).
 */
static ssize_t edu_read(struct file *filp, char __user *user_buf,
			 size_t count, loff_t *offset)
{
	struct edu_device *edu = filp->private_data;
	u32 value;
	u32 status;
	int ret;

	if (count < sizeof(u32))
		return -EINVAL;

	if (*offset > 0)
		return 0;

	mutex_lock(&edu->lock);

	/* Check if computation is in progress */
	status = edu_read32(edu, EDU_REG_STATUS);
	if (status & EDU_STATUS_COMPUTING) {
		mutex_unlock(&edu->lock);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		/* Wait for completion interrupt */
		ret = wait_event_interruptible(edu->irq_wq, edu->fact_done);
		if (ret)
			return -ERESTARTSYS;

		mutex_lock(&edu->lock);
	}

	value = edu_read32(edu, EDU_REG_FACTORIAL);
	edu->fact_done = false;

	mutex_unlock(&edu->lock);

	if (copy_to_user(user_buf, &value, sizeof(value)))
		return -EFAULT;

	*offset += sizeof(value);
	return sizeof(value);
}

/*
 * edu_write - Start a factorial computation
 *
 * Writes a 4-byte integer to the factorial register.
 * The device computes factorial(n) asynchronously.
 * Enable IRQ in status register to get notified when done.
 */
static ssize_t edu_write(struct file *filp, const char __user *user_buf,
			  size_t count, loff_t *offset)
{
	struct edu_device *edu = filp->private_data;
	u32 value;

	if (count < sizeof(u32))
		return -EINVAL;

	if (copy_from_user(&value, user_buf, sizeof(value)))
		return -EFAULT;

	mutex_lock(&edu->lock);

	/* Enable interrupt on completion */
	edu_write32(edu, EDU_REG_STATUS, EDU_STATUS_IRQ_ENABLE);
	edu->fact_done = false;

	/* Write the value — starts computation */
	edu_write32(edu, EDU_REG_FACTORIAL, value);

	pr_info("edu: factorial(%u) computation started\n", value);

	mutex_unlock(&edu->lock);
	return sizeof(value);
}

/*
 * edu_ioctl - Device control operations
 */
static long edu_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct edu_device *edu = filp->private_data;
	struct edu_liveness live;
	struct edu_dma_op dma_op;
	u32 val32;
	int ret;

	switch (cmd) {
	case EDU_IOCTL_GET_ID:
		val32 = edu_read32(edu, EDU_REG_ID);
		if (copy_to_user((void __user *)arg, &val32, sizeof(val32)))
			return -EFAULT;
		return 0;

	case EDU_IOCTL_LIVENESS:
		if (copy_from_user(&live, (void __user *)arg, sizeof(live)))
			return -EFAULT;

		mutex_lock(&edu->lock);
		edu_write32(edu, EDU_REG_LIVENESS, live.input);
		live.output = edu_read32(edu, EDU_REG_LIVENESS);
		mutex_unlock(&edu->lock);

		if (copy_to_user((void __user *)arg, &live, sizeof(live)))
			return -EFAULT;
		return 0;

	case EDU_IOCTL_GET_STATUS:
		val32 = edu_read32(edu, EDU_REG_STATUS);
		if (copy_to_user((void __user *)arg, &val32, sizeof(val32)))
			return -EFAULT;
		return 0;

	case EDU_IOCTL_DMA_TO_DEV:
		if (copy_from_user(&dma_op, (void __user *)arg, sizeof(dma_op)))
			return -EFAULT;

		if (dma_op.length == 0 || dma_op.length > EDU_DMA_BUF_SIZE)
			return -EINVAL;

		mutex_lock(&edu->lock);

		/* Copy user data into our DMA buffer */
		memcpy(edu->dma_buf, dma_op.data, dma_op.length);

		/* Program the DMA controller: RAM → device */
		edu->dma_done = false;
		edu_write64(edu, EDU_REG_DMA_SRC, edu->dma_handle);
		edu_write64(edu, EDU_REG_DMA_DST, EDU_DMA_BUF_OFFSET);
		edu_write64(edu, EDU_REG_DMA_COUNT, dma_op.length);
		edu_write64(edu, EDU_REG_DMA_CMD,
			    EDU_DMA_START | EDU_DMA_IRQ);

		mutex_unlock(&edu->lock);

		/* Wait for DMA completion interrupt */
		ret = wait_event_interruptible_timeout(edu->irq_wq,
						       edu->dma_done,
						       HZ * 5);
		if (ret == 0)
			return -ETIMEDOUT;
		if (ret < 0)
			return -ERESTARTSYS;

		pr_info("edu: DMA to device complete (%u bytes)\n",
			dma_op.length);
		return 0;

	case EDU_IOCTL_DMA_FROM_DEV:
		if (copy_from_user(&dma_op, (void __user *)arg, sizeof(dma_op)))
			return -EFAULT;

		if (dma_op.length == 0 || dma_op.length > EDU_DMA_BUF_SIZE)
			return -EINVAL;

		mutex_lock(&edu->lock);

		/* Program DMA: device → RAM */
		memset(edu->dma_buf, 0, EDU_DMA_BUF_SIZE);
		edu->dma_done = false;
		edu_write64(edu, EDU_REG_DMA_SRC, EDU_DMA_BUF_OFFSET);
		edu_write64(edu, EDU_REG_DMA_DST, edu->dma_handle);
		edu_write64(edu, EDU_REG_DMA_COUNT, dma_op.length);
		edu_write64(edu, EDU_REG_DMA_CMD,
			    EDU_DMA_START | EDU_DMA_FROM_DEV | EDU_DMA_IRQ);

		mutex_unlock(&edu->lock);

		/* Wait for DMA completion */
		ret = wait_event_interruptible_timeout(edu->irq_wq,
						       edu->dma_done,
						       HZ * 5);
		if (ret == 0)
			return -ETIMEDOUT;
		if (ret < 0)
			return -ERESTARTSYS;

		/* Copy result back to user */
		memcpy(dma_op.data, edu->dma_buf, dma_op.length);
		if (copy_to_user((void __user *)arg, &dma_op, sizeof(dma_op)))
			return -EFAULT;

		pr_info("edu: DMA from device complete (%u bytes)\n",
			dma_op.length);
		return 0;

	case EDU_IOCTL_RAISE_IRQ:
		if (copy_from_user(&val32, (void __user *)arg, sizeof(val32)))
			return -EFAULT;
		edu_write32(edu, EDU_REG_IRQ_RAISE, val32);
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations edu_fops = {
	.owner          = THIS_MODULE,
	.open           = edu_open,
	.release        = edu_release,
	.read           = edu_read,
	.write          = edu_write,
	.unlocked_ioctl = edu_ioctl,
};

/* ===== Sysfs Attributes ===== */

static ssize_t identification_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct edu_device *edu = dev_get_drvdata(dev);
	u32 id = edu_read32(edu, EDU_REG_ID);

	return sysfs_emit(buf, "0x%08x (version %d.%d)\n",
			  id, (id >> 24) & 0xff, (id >> 16) & 0xff);
}
static DEVICE_ATTR_RO(identification);

static ssize_t irq_count_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct edu_device *edu = dev_get_drvdata(dev);
	return sysfs_emit(buf, "%d\n", atomic_read(&edu->irq_count));
}
static DEVICE_ATTR_RO(irq_count);

static ssize_t status_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct edu_device *edu = dev_get_drvdata(dev);
	u32 status = edu_read32(edu, EDU_REG_STATUS);

	return sysfs_emit(buf, "0x%02x (computing=%d, irq_enable=%d)\n",
			  status,
			  !!(status & EDU_STATUS_COMPUTING),
			  !!(status & EDU_STATUS_IRQ_ENABLE));
}
static DEVICE_ATTR_RO(status);

static ssize_t liveness_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct edu_device *edu = dev_get_drvdata(dev);
	u32 test_val = 0xDEADBEEF;
	u32 result;

	mutex_lock(&edu->lock);
	edu_write32(edu, EDU_REG_LIVENESS, test_val);
	result = edu_read32(edu, EDU_REG_LIVENESS);
	mutex_unlock(&edu->lock);

	return sysfs_emit(buf, "wrote=0x%08x read=0x%08x expected=0x%08x %s\n",
			  test_val, result, ~test_val,
			  result == ~test_val ? "PASS" : "FAIL");
}
static DEVICE_ATTR_RO(liveness);

static struct attribute *edu_sysfs_attrs[] = {
	&dev_attr_identification.attr,
	&dev_attr_irq_count.attr,
	&dev_attr_status.attr,
	&dev_attr_liveness.attr,
	NULL,
};

static const struct attribute_group edu_sysfs_group = {
	.attrs = edu_sysfs_attrs,
};

/* ===== PCI Driver Callbacks ===== */

/*
 * edu_probe - Called when the kernel finds our PCI device
 *
 * This is the PCI equivalent of module_init, but device-specific.
 * It runs when a PCI device matching our ID table is discovered.
 *
 * Steps:
 *   1. Enable the PCI device
 *   2. Request MMIO region (BAR 0)
 *   3. Map MMIO into kernel virtual address space
 *   4. Set up DMA
 *   5. Request interrupt
 *   6. Create character device
 */
static int edu_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct edu_device *edu;
	int ret;
	u32 dev_id;

	pr_info("edu: probing PCI device %s\n", pci_name(pdev));

	/* Allocate our per-device structure */
	edu = devm_kzalloc(&pdev->dev, sizeof(*edu), GFP_KERNEL);
	if (!edu)
		return -ENOMEM;

	edu->pdev = pdev;
	mutex_init(&edu->lock);
	init_waitqueue_head(&edu->irq_wq);
	atomic_set(&edu->irq_count, 0);

	/* Step 1: Enable PCI device */
	ret = pci_enable_device(pdev);
	if (ret) {
		dev_err(&pdev->dev, "failed to enable PCI device\n");
		return ret;
	}

	/* Step 2: Request MMIO region (BAR 0) */
	ret = pci_request_region(pdev, 0, DRIVER_NAME);
	if (ret) {
		dev_err(&pdev->dev, "failed to request BAR 0\n");
		goto err_disable;
	}

	/* Step 3: Map MMIO region into kernel address space */
	edu->mmio = pci_iomap(pdev, 0, 0);
	if (!edu->mmio) {
		dev_err(&pdev->dev, "failed to map BAR 0\n");
		ret = -ENOMEM;
		goto err_release;
	}

	/* Verify device by reading identification register */
	dev_id = edu_read32(edu, EDU_REG_ID);
	dev_info(&pdev->dev, "edu device found: ID=0x%08x (v%d.%d)\n",
		 dev_id, (dev_id >> 24) & 0xff, (dev_id >> 16) & 0xff);

	/* Step 4: Set up DMA */
	pci_set_master(pdev);  /* Enable bus mastering for DMA */

	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(28));
	if (ret) {
		dev_err(&pdev->dev, "failed to set DMA mask\n");
		goto err_unmap;
	}

	edu->dma_buf = dma_alloc_coherent(&pdev->dev, EDU_DMA_BUF_SIZE,
					   &edu->dma_handle, GFP_KERNEL);
	if (!edu->dma_buf) {
		dev_err(&pdev->dev, "failed to allocate DMA buffer\n");
		ret = -ENOMEM;
		goto err_unmap;
	}
	dev_info(&pdev->dev, "DMA buffer: virt=%px bus=0x%llx\n",
		 edu->dma_buf, (unsigned long long)edu->dma_handle);

	/* Step 5: Request interrupt */
	ret = request_irq(pdev->irq, edu_irq_handler, IRQF_SHARED,
			  DRIVER_NAME, edu);
	if (ret) {
		dev_err(&pdev->dev, "failed to request IRQ %d\n", pdev->irq);
		goto err_dma;
	}
	dev_info(&pdev->dev, "using IRQ %d\n", pdev->irq);

	/* Step 6: Create character device /dev/edu0 */
	edu->devno = MKDEV(edu_major, 0);
	cdev_init(&edu->cdev, &edu_fops);
	edu->cdev.owner = THIS_MODULE;

	ret = cdev_add(&edu->cdev, edu->devno, 1);
	if (ret) {
		dev_err(&pdev->dev, "failed to add cdev\n");
		goto err_irq;
	}

	edu->dev = device_create(edu_class, &pdev->dev, edu->devno,
				 edu, "edu0");
	if (IS_ERR(edu->dev)) {
		ret = PTR_ERR(edu->dev);
		goto err_cdev;
	}

	/* Create sysfs attributes */
	ret = sysfs_create_group(&edu->dev->kobj, &edu_sysfs_group);
	if (ret)
		dev_warn(&pdev->dev, "failed to create sysfs group\n");

	/* Store our device struct for later use */
	pci_set_drvdata(pdev, edu);

	dev_info(&pdev->dev, "edu driver loaded successfully\n");
	return 0;

err_cdev:
	cdev_del(&edu->cdev);
err_irq:
	free_irq(pdev->irq, edu);
err_dma:
	dma_free_coherent(&pdev->dev, EDU_DMA_BUF_SIZE,
			  edu->dma_buf, edu->dma_handle);
err_unmap:
	pci_iounmap(pdev, edu->mmio);
err_release:
	pci_release_region(pdev, 0);
err_disable:
	pci_disable_device(pdev);
	return ret;
}

/*
 * edu_remove - Called when the PCI device is removed or module unloaded
 *
 * Undo everything in reverse order of probe.
 */
static void edu_remove(struct pci_dev *pdev)
{
	struct edu_device *edu = pci_get_drvdata(pdev);

	sysfs_remove_group(&edu->dev->kobj, &edu_sysfs_group);
	device_destroy(edu_class, edu->devno);
	cdev_del(&edu->cdev);
	free_irq(pdev->irq, edu);
	dma_free_coherent(&pdev->dev, EDU_DMA_BUF_SIZE,
			  edu->dma_buf, edu->dma_handle);
	pci_iounmap(pdev, edu->mmio);
	pci_release_region(pdev, 0);
	pci_disable_device(pdev);

	dev_info(&pdev->dev, "edu driver removed\n");
}

/* PCI device ID table — tells the kernel which devices we handle */
static const struct pci_device_id edu_pci_ids[] = {
	{ PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
	{ 0 }  /* Sentinel */
};
MODULE_DEVICE_TABLE(pci, edu_pci_ids);

/* PCI driver structure */
static struct pci_driver edu_pci_driver = {
	.name     = DRIVER_NAME,
	.id_table = edu_pci_ids,
	.probe    = edu_probe,
	.remove   = edu_remove,
};

static int __init edu_init(void)
{
	int ret;
	dev_t devno;

	/* Allocate a major number for our char device */
	ret = alloc_chrdev_region(&devno, 0, 1, DRIVER_NAME);
	if (ret < 0) {
		pr_err("edu: failed to allocate chrdev region\n");
		return ret;
	}
	edu_major = MAJOR(devno);

	/* Create device class */
	edu_class = class_create(CLASS_NAME);
	if (IS_ERR(edu_class)) {
		ret = PTR_ERR(edu_class);
		goto err_chrdev;
	}

	/* Register PCI driver — probe will be called for matching devices */
	ret = pci_register_driver(&edu_pci_driver);
	if (ret) {
		pr_err("edu: failed to register PCI driver\n");
		goto err_class;
	}

	pr_info("edu: driver initialized (major=%d)\n", edu_major);
	return 0;

err_class:
	class_destroy(edu_class);
err_chrdev:
	unregister_chrdev_region(devno, 1);
	return ret;
}

static void __exit edu_exit(void)
{
	pci_unregister_driver(&edu_pci_driver);
	class_destroy(edu_class);
	unregister_chrdev_region(MKDEV(edu_major, 0), 1);
	pr_info("edu: driver exited\n");
}

module_init(edu_init);
module_exit(edu_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Driver for the QEMU edu educational PCI device");
MODULE_VERSION("1.0");
