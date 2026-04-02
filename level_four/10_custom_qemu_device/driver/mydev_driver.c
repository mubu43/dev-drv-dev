/*
 * mydev_driver.c - Linux Driver for the Custom QEMU "mydev" PCI Device
 *
 * This driver talks to the virtual PCI device we created in QEMU
 * (pci_mydev.c). Together, they form a complete hardware-software
 * co-design project.
 *
 * The device is a "crypto accelerator" that XOR-encrypts data using
 * an on-device engine with a configurable key. The driver provides:
 *
 *   - /dev/mydev0 character device for crypto operations
 *   - MMIO-based buffer access (write data in, encrypt, read data out)
 *   - DMA path for bulk data transfers
 *   - Interrupt-driven completion notification
 *   - sysfs attributes for status and statistics
 *
 * PCI ID: 1234:BEEF
 *
 * This file is intentionally structured to mirror pci_mydev.c so you
 * can see both sides of every register access:
 *   Driver writes REG_CRYPTO_KEY → Device stores s->crypto_key
 *   Driver writes REG_DOORBELL   → Device starts timer → IRQ fires
 *   Driver reads  REG_STATUS     → Device returns s->status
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

#include "mydev_common.h"

#define DRIVER_NAME  "mydev"
#define CLASS_NAME   "mydev_class"

/* Per-device state (driver side) */
struct mydev_device {
	struct pci_dev *pdev;
	void __iomem *mmio;        /* BAR 0 mapped address */
	struct cdev cdev;
	dev_t devno;
	struct device *dev;

	/* DMA buffer for bulk operations */
	void *dma_buf;
	dma_addr_t dma_handle;

	/* Interrupt handling */
	atomic_t irq_count;
	u32 last_irq_status;
	wait_queue_head_t irq_wq;
	bool op_done;              /* Crypto operation completed */
	bool dma_done;             /* DMA transfer completed */

	struct mutex lock;
};

static struct class *mydev_class;
static int mydev_major;

/* ===== MMIO Helpers ===== */

/*
 * These are thin wrappers around ioread32/iowrite32.
 * Each call here corresponds to a call to mydev_mmio_read or
 * mydev_mmio_write in the QEMU device — trace the register
 * offset through both files to understand the full path.
 */
static inline u32 mydev_read(struct mydev_device *dev, u32 reg)
{
	return ioread32(dev->mmio + reg);
}

static inline void mydev_write(struct mydev_device *dev, u32 reg, u32 val)
{
	iowrite32(val, dev->mmio + reg);
}

/*
 * Read/write the on-device data buffer.
 * The buffer is at MMIO offset 0x100, 256 bytes.
 */
static void mydev_buf_write(struct mydev_device *dev,
			    const void *data, u32 len)
{
	const u32 *src = data;
	u32 i;

	if (len > MYDEV_DATA_BUF_SIZE)
		len = MYDEV_DATA_BUF_SIZE;

	/* Write in 4-byte chunks via MMIO */
	for (i = 0; i + 3 < len; i += 4)
		iowrite32(src[i / 4], dev->mmio + MYDEV_DATA_BUF_OFFSET + i);

	/* Handle remaining bytes */
	if (i < len) {
		u32 last = 0;
		memcpy(&last, (const u8 *)data + i, len - i);
		iowrite32(last, dev->mmio + MYDEV_DATA_BUF_OFFSET + i);
	}
}

static void mydev_buf_read(struct mydev_device *dev, void *data, u32 len)
{
	u32 *dst = data;
	u32 i;

	if (len > MYDEV_DATA_BUF_SIZE)
		len = MYDEV_DATA_BUF_SIZE;

	for (i = 0; i + 3 < len; i += 4)
		dst[i / 4] = ioread32(dev->mmio + MYDEV_DATA_BUF_OFFSET + i);

	if (i < len) {
		u32 last = ioread32(dev->mmio + MYDEV_DATA_BUF_OFFSET + i);
		memcpy((u8 *)data + i, &last, len - i);
	}
}

/* ===== Interrupt Handler ===== */

/*
 * mydev_irq_handler - Handle interrupts from our device
 *
 * When the QEMU device fires an interrupt (via pci_set_irq),
 * the kernel delivers it here. We:
 *   1. Read IRQ_STATUS to see what happened
 *   2. Acknowledge by writing back the same bits (write-to-clear)
 *   3. Wake up any threads waiting for completion
 *
 * Note how this mirrors the QEMU side:
 *   QEMU: s->irq_status |= IRQ_OP_DONE; mydev_update_irq(s);
 *   Driver: status = ioread32(IRQ_STATUS); → gets IRQ_OP_DONE
 */
static irqreturn_t mydev_irq_handler(int irq, void *dev_id)
{
	struct mydev_device *mdev = dev_id;
	u32 status;

	status = mydev_read(mdev, MYDEV_REG_IRQ_STATUS);
	if (status == 0)
		return IRQ_NONE;  /* Not our interrupt */

	/* Acknowledge: write-to-clear */
	mydev_write(mdev, MYDEV_REG_IRQ_STATUS, status);

	mdev->last_irq_status = status;
	atomic_inc(&mdev->irq_count);

	if (status & MYDEV_IRQ_OP_DONE) {
		mdev->op_done = true;
		pr_debug("mydev: crypto operation complete\n");
	}

	if (status & MYDEV_IRQ_DMA_DONE) {
		mdev->dma_done = true;
		pr_debug("mydev: DMA transfer complete\n");
	}

	if (status & MYDEV_IRQ_ERROR)
		dev_warn(&mdev->pdev->dev, "device reported error\n");

	wake_up_interruptible(&mdev->irq_wq);

	return IRQ_HANDLED;
}

/*
 * Wait for the device to complete an operation.
 * Returns 0 on success, negative on error/timeout.
 */
static int mydev_wait_op(struct mydev_device *mdev)
{
	int ret;

	ret = wait_event_interruptible_timeout(mdev->irq_wq,
					       mdev->op_done,
					       HZ * 5);
	if (ret == 0)
		return -ETIMEDOUT;
	if (ret < 0)
		return -ERESTARTSYS;

	return 0;
}

static int mydev_wait_dma(struct mydev_device *mdev)
{
	int ret;

	ret = wait_event_interruptible_timeout(mdev->irq_wq,
					       mdev->dma_done,
					       HZ * 5);
	if (ret == 0)
		return -ETIMEDOUT;
	if (ret < 0)
		return -ERESTARTSYS;

	return 0;
}

/* ===== Character Device Operations ===== */

static int mydev_open(struct inode *inode, struct file *filp)
{
	struct mydev_device *mdev;

	mdev = container_of(inode->i_cdev, struct mydev_device, cdev);
	filp->private_data = mdev;
	return 0;
}

static int mydev_release(struct inode *inode, struct file *filp)
{
	return 0;
}

/*
 * mydev_ioctl - Main interface for crypto operations
 *
 * User space → ioctl → driver programs MMIO registers → QEMU device
 * responds → interrupt fires → driver returns result to user space.
 */
static long mydev_ioctl(struct file *filp, unsigned int cmd,
			unsigned long arg)
{
	struct mydev_device *mdev = filp->private_data;
	struct mydev_crypto_op cop;
	struct mydev_stats stats;
	u32 val;
	int ret;

	switch (cmd) {
	case MYDEV_IOCTL_GET_ID:
		val = mydev_read(mdev, MYDEV_REG_DEVICE_ID);
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_GET_VERSION:
		val = mydev_read(mdev, MYDEV_REG_VERSION);
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_GET_STATUS:
		val = mydev_read(mdev, MYDEV_REG_STATUS);
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_SET_KEY:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		mutex_lock(&mdev->lock);
		mydev_write(mdev, MYDEV_REG_CRYPTO_KEY, val);
		mutex_unlock(&mdev->lock);
		return 0;

	case MYDEV_IOCTL_GET_KEY:
		val = mydev_read(mdev, MYDEV_REG_CRYPTO_KEY);
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_ENCRYPT:
	case MYDEV_IOCTL_DECRYPT:
		/*
		 * MMIO-based crypto path:
		 *   1. Write data into device buffer via MMIO
		 *   2. Set data length
		 *   3. Enable IRQ mask
		 *   4. Ring doorbell (ENCRYPT or DECRYPT)
		 *   5. Wait for OP_DONE interrupt
		 *   6. Read encrypted/decrypted data back from buffer
		 */
		if (copy_from_user(&cop, (void __user *)arg, sizeof(cop)))
			return -EFAULT;

		if (cop.length == 0 || cop.length > MYDEV_DATA_BUF_SIZE)
			return -EINVAL;

		mutex_lock(&mdev->lock);

		/* Step 1: Write data to device buffer */
		mydev_buf_write(mdev, cop.data, cop.length);

		/* Step 2: Set data length */
		mydev_write(mdev, MYDEV_REG_DATA_LEN, cop.length);

		/* Step 3: Enable operation-done interrupt */
		mydev_write(mdev, MYDEV_REG_IRQ_MASK, MYDEV_IRQ_OP_DONE);

		/* Step 4: Ring the doorbell */
		mdev->op_done = false;
		mydev_write(mdev, MYDEV_REG_DOORBELL,
			    cmd == MYDEV_IOCTL_ENCRYPT ? MYDEV_CMD_ENCRYPT
						       : MYDEV_CMD_DECRYPT);

		mutex_unlock(&mdev->lock);

		/* Step 5: Wait for completion interrupt */
		ret = mydev_wait_op(mdev);
		if (ret < 0)
			return ret;

		/* Step 6: Read result back from device buffer */
		mutex_lock(&mdev->lock);
		mydev_buf_read(mdev, cop.data, cop.length);
		mutex_unlock(&mdev->lock);

		if (copy_to_user((void __user *)arg, &cop, sizeof(cop)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_DMA_ENCRYPT:
		/*
		 * DMA-based crypto path (3 doorbell operations):
		 *   1. Copy user data into DMA buffer
		 *   2. DMA_READ: transfer DMA buffer → device buffer
		 *   3. ENCRYPT: XOR device buffer with key
		 *   4. DMA_WRITE: transfer device buffer → DMA buffer
		 *   5. Copy DMA buffer back to user
		 *
		 * This exercises the full DMA pipeline.
		 */
		if (copy_from_user(&cop, (void __user *)arg, sizeof(cop)))
			return -EFAULT;

		if (cop.length == 0 || cop.length > MYDEV_DATA_BUF_SIZE)
			return -EINVAL;

		mutex_lock(&mdev->lock);

		/* Copy user data into DMA buffer */
		memcpy(mdev->dma_buf, cop.data, cop.length);

		/* --- DMA READ: RAM → device buffer --- */
		mydev_write(mdev, MYDEV_REG_DATA_LEN, cop.length);
		mydev_write(mdev, MYDEV_REG_DATA_SRC_LO,
			    (u32)(mdev->dma_handle & 0xFFFFFFFF));
		mydev_write(mdev, MYDEV_REG_DATA_SRC_HI,
			    (u32)(mdev->dma_handle >> 32));
		mydev_write(mdev, MYDEV_REG_IRQ_MASK, MYDEV_IRQ_DMA_DONE);
		mdev->dma_done = false;
		mydev_write(mdev, MYDEV_REG_DOORBELL, MYDEV_CMD_DMA_READ);

		mutex_unlock(&mdev->lock);

		ret = mydev_wait_dma(mdev);
		if (ret < 0)
			return ret;

		/* --- ENCRYPT in-place on device --- */
		mutex_lock(&mdev->lock);
		mydev_write(mdev, MYDEV_REG_IRQ_MASK, MYDEV_IRQ_OP_DONE);
		mdev->op_done = false;
		mydev_write(mdev, MYDEV_REG_DOORBELL, MYDEV_CMD_ENCRYPT);
		mutex_unlock(&mdev->lock);

		ret = mydev_wait_op(mdev);
		if (ret < 0)
			return ret;

		/* --- DMA WRITE: device buffer → RAM --- */
		mutex_lock(&mdev->lock);
		mydev_write(mdev, MYDEV_REG_DATA_DST_LO,
			    (u32)(mdev->dma_handle & 0xFFFFFFFF));
		mydev_write(mdev, MYDEV_REG_DATA_DST_HI,
			    (u32)(mdev->dma_handle >> 32));
		mydev_write(mdev, MYDEV_REG_IRQ_MASK, MYDEV_IRQ_DMA_DONE);
		mdev->dma_done = false;
		mydev_write(mdev, MYDEV_REG_DOORBELL, MYDEV_CMD_DMA_WRITE);
		mutex_unlock(&mdev->lock);

		ret = mydev_wait_dma(mdev);
		if (ret < 0)
			return ret;

		/* Copy result back to user */
		memcpy(cop.data, mdev->dma_buf, cop.length);
		if (copy_to_user((void __user *)arg, &cop, sizeof(cop)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_GET_STATS:
		stats.bytes_processed = mydev_read(mdev,
						   MYDEV_REG_BYTES_PROCESSED);
		stats.op_count = mydev_read(mdev, MYDEV_REG_OP_COUNT);
		stats.irq_count = atomic_read(&mdev->irq_count);
		if (copy_to_user((void __user *)arg, &stats, sizeof(stats)))
			return -EFAULT;
		return 0;

	case MYDEV_IOCTL_RESET_STATS:
		mutex_lock(&mdev->lock);
		mydev_write(mdev, MYDEV_REG_DOORBELL, MYDEV_CMD_RESET_STATS);
		atomic_set(&mdev->irq_count, 0);
		mutex_unlock(&mdev->lock);
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations mydev_fops = {
	.owner          = THIS_MODULE,
	.open           = mydev_open,
	.release        = mydev_release,
	.unlocked_ioctl = mydev_ioctl,
};

/* ===== Sysfs Attributes ===== */

static ssize_t identity_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	struct mydev_device *mdev = dev_get_drvdata(dev);
	u32 id = mydev_read(mdev, MYDEV_REG_DEVICE_ID);
	u32 ver = mydev_read(mdev, MYDEV_REG_VERSION);

	return sysfs_emit(buf, "ID=0x%08x version=%d.%d\n",
			  id, (ver >> 16) & 0xFFFF, ver & 0xFFFF);
}
static DEVICE_ATTR_RO(identity);

static ssize_t status_show(struct device *dev,
			   struct device_attribute *attr, char *buf)
{
	struct mydev_device *mdev = dev_get_drvdata(dev);
	u32 status = mydev_read(mdev, MYDEV_REG_STATUS);

	return sysfs_emit(buf,
			  "0x%02x (busy=%d error=%d dma=%d)\n",
			  status,
			  !!(status & MYDEV_STATUS_BUSY),
			  !!(status & MYDEV_STATUS_ERROR),
			  !!(status & MYDEV_STATUS_DMA_ACTIVE));
}
static DEVICE_ATTR_RO(status);

static ssize_t stats_show(struct device *dev,
			  struct device_attribute *attr, char *buf)
{
	struct mydev_device *mdev = dev_get_drvdata(dev);
	u32 bytes = mydev_read(mdev, MYDEV_REG_BYTES_PROCESSED);
	u32 ops = mydev_read(mdev, MYDEV_REG_OP_COUNT);

	return sysfs_emit(buf,
			  "bytes_processed=%u ops=%u irqs=%d\n",
			  bytes, ops, atomic_read(&mdev->irq_count));
}
static DEVICE_ATTR_RO(stats);

static ssize_t crypto_key_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct mydev_device *mdev = dev_get_drvdata(dev);
	u32 key = mydev_read(mdev, MYDEV_REG_CRYPTO_KEY);

	return sysfs_emit(buf, "0x%08x\n", key);
}

static ssize_t crypto_key_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct mydev_device *mdev = dev_get_drvdata(dev);
	u32 key;
	int ret;

	ret = kstrtou32(buf, 0, &key);
	if (ret)
		return ret;

	mutex_lock(&mdev->lock);
	mydev_write(mdev, MYDEV_REG_CRYPTO_KEY, key);
	mutex_unlock(&mdev->lock);

	return count;
}
static DEVICE_ATTR_RW(crypto_key);

static struct attribute *mydev_sysfs_attrs[] = {
	&dev_attr_identity.attr,
	&dev_attr_status.attr,
	&dev_attr_stats.attr,
	&dev_attr_crypto_key.attr,
	NULL,
};

static const struct attribute_group mydev_sysfs_group = {
	.attrs = mydev_sysfs_attrs,
};

/* ===== PCI Driver Callbacks ===== */

static int mydev_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct mydev_device *mdev;
	int ret;
	u32 dev_id, ver;

	dev_info(&pdev->dev, "probing mydev PCI device %s\n", pci_name(pdev));

	mdev = devm_kzalloc(&pdev->dev, sizeof(*mdev), GFP_KERNEL);
	if (!mdev)
		return -ENOMEM;

	mdev->pdev = pdev;
	mutex_init(&mdev->lock);
	init_waitqueue_head(&mdev->irq_wq);
	atomic_set(&mdev->irq_count, 0);

	/* Enable PCI device */
	ret = pci_enable_device(pdev);
	if (ret) {
		dev_err(&pdev->dev, "failed to enable PCI device\n");
		return ret;
	}

	/* Request BAR 0 */
	ret = pci_request_region(pdev, 0, DRIVER_NAME);
	if (ret) {
		dev_err(&pdev->dev, "failed to request BAR 0\n");
		goto err_disable;
	}

	/* Map MMIO */
	mdev->mmio = pci_iomap(pdev, 0, MYDEV_DATA_BUF_OFFSET +
				       MYDEV_DATA_BUF_SIZE);
	if (!mdev->mmio) {
		dev_err(&pdev->dev, "failed to map BAR 0\n");
		ret = -ENOMEM;
		goto err_release;
	}

	/* Verify device identity */
	dev_id = mydev_read(mdev, MYDEV_REG_DEVICE_ID);
	ver = mydev_read(mdev, MYDEV_REG_VERSION);
	if (dev_id != MYDEV_ID_MAGIC) {
		dev_err(&pdev->dev,
			"unexpected device ID 0x%08x (expected 0x%08x)\n",
			dev_id, MYDEV_ID_MAGIC);
		ret = -ENODEV;
		goto err_unmap;
	}
	dev_info(&pdev->dev, "mydev found: ID=0x%08x v%d.%d\n",
		 dev_id, (ver >> 16) & 0xFFFF, ver & 0xFFFF);

	/* Set up DMA */
	pci_set_master(pdev);
	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	if (ret) {
		dev_err(&pdev->dev, "failed to set DMA mask\n");
		goto err_unmap;
	}

	mdev->dma_buf = dma_alloc_coherent(&pdev->dev, MYDEV_DATA_BUF_SIZE,
					    &mdev->dma_handle, GFP_KERNEL);
	if (!mdev->dma_buf) {
		dev_err(&pdev->dev, "failed to allocate DMA buffer\n");
		ret = -ENOMEM;
		goto err_unmap;
	}

	/* Request interrupt */
	ret = request_irq(pdev->irq, mydev_irq_handler, IRQF_SHARED,
			  DRIVER_NAME, mdev);
	if (ret) {
		dev_err(&pdev->dev, "failed to request IRQ %d\n", pdev->irq);
		goto err_dma;
	}

	/* Create char device */
	mdev->devno = MKDEV(mydev_major, 0);
	cdev_init(&mdev->cdev, &mydev_fops);
	mdev->cdev.owner = THIS_MODULE;

	ret = cdev_add(&mdev->cdev, mdev->devno, 1);
	if (ret) {
		dev_err(&pdev->dev, "failed to add cdev\n");
		goto err_irq;
	}

	mdev->dev = device_create(mydev_class, &pdev->dev, mdev->devno,
				  mdev, "mydev0");
	if (IS_ERR(mdev->dev)) {
		ret = PTR_ERR(mdev->dev);
		goto err_cdev;
	}

	/* Create sysfs attributes */
	ret = sysfs_create_group(&mdev->dev->kobj, &mydev_sysfs_group);
	if (ret)
		dev_warn(&pdev->dev, "failed to create sysfs group\n");

	pci_set_drvdata(pdev, mdev);

	dev_info(&pdev->dev, "mydev driver loaded (IRQ %d)\n", pdev->irq);
	return 0;

err_cdev:
	cdev_del(&mdev->cdev);
err_irq:
	free_irq(pdev->irq, mdev);
err_dma:
	dma_free_coherent(&pdev->dev, MYDEV_DATA_BUF_SIZE,
			  mdev->dma_buf, mdev->dma_handle);
err_unmap:
	pci_iounmap(pdev, mdev->mmio);
err_release:
	pci_release_region(pdev, 0);
err_disable:
	pci_disable_device(pdev);
	return ret;
}

static void mydev_remove(struct pci_dev *pdev)
{
	struct mydev_device *mdev = pci_get_drvdata(pdev);

	sysfs_remove_group(&mdev->dev->kobj, &mydev_sysfs_group);
	device_destroy(mydev_class, mdev->devno);
	cdev_del(&mdev->cdev);
	free_irq(pdev->irq, mdev);
	dma_free_coherent(&pdev->dev, MYDEV_DATA_BUF_SIZE,
			  mdev->dma_buf, mdev->dma_handle);
	pci_iounmap(pdev, mdev->mmio);
	pci_release_region(pdev, 0);
	pci_disable_device(pdev);

	dev_info(&pdev->dev, "mydev driver removed\n");
}

/* PCI ID table */
static const struct pci_device_id mydev_pci_ids[] = {
	{ PCI_DEVICE(MYDEV_VENDOR_ID, MYDEV_DEVICE_ID) },
	{ 0 }
};
MODULE_DEVICE_TABLE(pci, mydev_pci_ids);

static struct pci_driver mydev_pci_driver = {
	.name     = DRIVER_NAME,
	.id_table = mydev_pci_ids,
	.probe    = mydev_probe,
	.remove   = mydev_remove,
};

static int __init mydev_init(void)
{
	int ret;
	dev_t devno;

	ret = alloc_chrdev_region(&devno, 0, 1, DRIVER_NAME);
	if (ret < 0)
		return ret;
	mydev_major = MAJOR(devno);

	mydev_class = class_create(CLASS_NAME);
	if (IS_ERR(mydev_class)) {
		ret = PTR_ERR(mydev_class);
		goto err_chrdev;
	}

	ret = pci_register_driver(&mydev_pci_driver);
	if (ret)
		goto err_class;

	pr_info("mydev: driver initialized (major=%d)\n", mydev_major);
	return 0;

err_class:
	class_destroy(mydev_class);
err_chrdev:
	unregister_chrdev_region(devno, 1);
	return ret;
}

static void __exit mydev_exit(void)
{
	pci_unregister_driver(&mydev_pci_driver);
	class_destroy(mydev_class);
	unregister_chrdev_region(MKDEV(mydev_major, 0), 1);
	pr_info("mydev: driver exited\n");
}

module_init(mydev_init);
module_exit(mydev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Driver for custom QEMU mydev PCI crypto accelerator");
MODULE_VERSION("1.0");
