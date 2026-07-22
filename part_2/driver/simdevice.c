// SPDX-License-Identifier: GPL-2.0
/*
 * simdevice.c - char device driver for a simulated I2C EEPROM
 *
 * Binds (as a normal i2c_driver) to an i2c_client and exposes its
 * byte-addressable storage through /dev/simdeviceN using
 * i2c_smbus_read_byte_data() / i2c_smbus_write_byte_data().
 *
 * The client this driver binds to does not need to be real hardware: it
 * works identically against a device instantiated on the kernel's i2c-stub
 * test adapter. See driver/setup_stub.sh.
 *
 * Addressing model: the char device's file position (settable via lseek)
 * is used directly as the SMBus "command" byte, i.e. the simulated
 * EEPROM's register/byte address, in the range [0, SIMDEVICE_SIZE).
 * This mirrors how real byte-oriented I2C EEPROMs (e.g. 24Cxx-style parts)
 * are addressed.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/idr.h>
#include <linux/slab.h>
#include <linux/version.h>

#define SIMDEVICE_NAME       "simdevice"
#define SIMDEVICE_CLASS_NAME "simdevice_class"
#define SIMDEVICE_MAX_DEV    8
#define SIMDEVICE_SIZE       256U /* bytes addressable via the 8-bit smbus command field */

static dev_t simdevice_devt;
static struct class *simdevice_class;
static DEFINE_IDA(simdevice_ida);

struct simdevice_data {
	struct i2c_client *client;
	struct cdev cdev;
	struct device *dev;
	struct mutex lock;      /* serializes read/write/llseek on this device */
	atomic_t open_count;    /* enforces single-open (exclusive) semantics */
	int minor;
};

/* ---- file_operations ------------------------------------------------- */

static int simdevice_open(struct inode *inode, struct file *filp)
{
	struct simdevice_data *data = container_of(inode->i_cdev, struct simdevice_data, cdev);

	/* Only one opener at a time: a partial multi-byte transaction from one
	 * process interleaved with another's would corrupt both. Real EEPROM
	 * drivers serialize per-transaction instead; we serialize per-open
	 * for simplicity, and report it plainly rather than blocking silently.
	 */
	if (atomic_cmpxchg(&data->open_count, 0, 1) != 0)
		return -EBUSY;

	filp->private_data = data;
	return 0;
}

static int simdevice_release(struct inode *inode, struct file *filp)
{
	struct simdevice_data *data = filp->private_data;

	atomic_set(&data->open_count, 0);
	return 0;
}

static loff_t simdevice_llseek(struct file *filp, loff_t off, int whence)
{
	struct simdevice_data *data = filp->private_data;
	loff_t newpos;

	switch (whence) {
	case SEEK_SET:
		newpos = off;
		break;
	case SEEK_CUR:
		newpos = filp->f_pos + off;
		break;
	case SEEK_END:
		newpos = SIMDEVICE_SIZE + off;
		break;
	default:
		return -EINVAL;
	}

	if (newpos < 0 || newpos > SIMDEVICE_SIZE)
		return -EINVAL;

	mutex_lock(&data->lock);
	filp->f_pos = newpos;
	mutex_unlock(&data->lock);

	return newpos;
}

static ssize_t simdevice_read(struct file *filp, char __user *buf, size_t count, loff_t *ppos)
{
	struct simdevice_data *data = filp->private_data;
	u8 kbuf[SIMDEVICE_SIZE];
	size_t i = 0;
	int val;
	ssize_t ret;

	if (*ppos < 0 || *ppos >= SIMDEVICE_SIZE)
		return 0; /* EOF: reads past the end of the simulated device */

	if (count > SIMDEVICE_SIZE - *ppos)
		count = SIMDEVICE_SIZE - *ppos;
	if (count == 0)
		return 0;

	mutex_lock(&data->lock);

	for (i = 0; i < count; i++) {
		val = i2c_smbus_read_byte_data(data->client, (u8)(*ppos + i));
		if (val < 0) {
			dev_err(data->dev, "smbus read failed at offset %lld: %d\n",
				(long long)(*ppos + i), val);
			if (i == 0) {
				/* Nothing transferred yet: propagate the real
				 * error so the caller can distinguish "device
				 * not there" from "bus error" instead of getting
				 * silence. Confirmed live against i2c-stub: an
				 * address the stub isn't listening on yields
				 * -ENODEV (stub_xfer() in i2c-stub.c), not
				 * -ENXIO; a real adapter NAKing the address
				 * phase typically returns -ENXIO instead, and
				 * -EIO/-ETIMEDOUT are possible from real bus
				 * errors. Handle this as an errno class, not one
				 * specific value.
				 */
				ret = val;
				goto out;
			}
			/* Some bytes already read: return a short read rather
			 * than discarding data the caller could still use.
			 */
			break;
		}
		kbuf[i] = (u8)val;
	}

	if (copy_to_user(buf, kbuf, i)) {
		ret = -EFAULT;
		goto out;
	}

	*ppos += i;
	ret = i;

out:
	mutex_unlock(&data->lock);
	return ret;
}

static ssize_t simdevice_write(struct file *filp, const char __user *buf, size_t count, loff_t *ppos)
{
	struct simdevice_data *data = filp->private_data;
	u8 kbuf[SIMDEVICE_SIZE];
	size_t i = 0;
	int err;
	ssize_t ret;

	if (*ppos < 0 || *ppos >= SIMDEVICE_SIZE)
		return -ENOSPC; /* writing past the end of the simulated device */

	if (count > SIMDEVICE_SIZE - *ppos)
		count = SIMDEVICE_SIZE - *ppos;
	if (count == 0)
		return 0;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;

	mutex_lock(&data->lock);

	for (i = 0; i < count; i++) {
		err = i2c_smbus_write_byte_data(data->client, (u8)(*ppos + i), kbuf[i]);
		if (err < 0) {
			dev_err(data->dev, "smbus write failed at offset %lld: %d\n",
				(long long)(*ppos + i), err);
			if (i == 0) {
				ret = err;
				goto out;
			}
			break; /* short write: report how much actually landed */
		}
	}

	*ppos += i;
	ret = i;

out:
	mutex_unlock(&data->lock);
	return ret;
}

static const struct file_operations simdevice_fops = {
	.owner   = THIS_MODULE,
	.open    = simdevice_open,
	.release = simdevice_release,
	.read    = simdevice_read,
	.write   = simdevice_write,
	.llseek  = simdevice_llseek,
};

/* ---- i2c_driver bind/unbind -------------------------------------------
 *
 * Kernel API note: the single-argument i2c_driver.probe()/void remove()
 * signature below matches Linux >= 6.3 (this was written and tested
 * against 6.8). Pre-6.3 kernels used probe(client, id) and an int-returning
 * remove(); the guards below add that older shape back if you're building
 * against an older tree.
 */

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 3, 0)
static int simdevice_probe(struct i2c_client *client, const struct i2c_device_id *id)
#else
static int simdevice_probe(struct i2c_client *client)
#endif
{
	struct simdevice_data *data;
	int minor;
	int ret;

	/* Fail cleanly (not with a crash further down) if the adapter this
	 * client lives on can't actually do the SMBus transactions this
	 * driver depends on. Exercise this path with i2c-stub's
	 * `functionality=` module parameter -- see setup_stub.sh nofunc.
	 */
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_SMBUS_BYTE_DATA)) {
		dev_err(&client->dev,
			"adapter %s does not support I2C_FUNC_SMBUS_BYTE_DATA\n",
			client->adapter->name);
		return -EOPNOTSUPP;
	}

	data = kzalloc(sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	minor = ida_alloc_max(&simdevice_ida, SIMDEVICE_MAX_DEV - 1, GFP_KERNEL);
	if (minor < 0) {
		dev_err(&client->dev, "no free minor numbers (max %d devices)\n",
			SIMDEVICE_MAX_DEV);
		ret = minor;
		goto err_free_data;
	}

	data->client = client;
	data->minor = minor;
	mutex_init(&data->lock);
	atomic_set(&data->open_count, 0);

	cdev_init(&data->cdev, &simdevice_fops);
	data->cdev.owner = THIS_MODULE;

	ret = cdev_add(&data->cdev, MKDEV(MAJOR(simdevice_devt), minor), 1);
	if (ret) {
		dev_err(&client->dev, "cdev_add failed: %d\n", ret);
		goto err_free_minor;
	}

	data->dev = device_create(simdevice_class, &client->dev,
				   MKDEV(MAJOR(simdevice_devt), minor),
				   NULL, "simdevice%d", minor);
	if (IS_ERR(data->dev)) {
		ret = PTR_ERR(data->dev);
		dev_err(&client->dev, "device_create failed: %d\n", ret);
		goto err_cdev_del;
	}

	i2c_set_clientdata(client, data);

	dev_info(&client->dev, "simdevice%d bound to i2c client at 0x%02x on %s\n",
		 minor, client->addr, client->adapter->name);

	return 0;

err_cdev_del:
	cdev_del(&data->cdev);
err_free_minor:
	ida_free(&simdevice_ida, minor);
err_free_data:
	kfree(data);
	return ret;
}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 3, 0)
static int simdevice_remove(struct i2c_client *client)
#else
static void simdevice_remove(struct i2c_client *client)
#endif
{
	struct simdevice_data *data = i2c_get_clientdata(client);

	device_destroy(simdevice_class, MKDEV(MAJOR(simdevice_devt), data->minor));
	cdev_del(&data->cdev);
	ida_free(&simdevice_ida, data->minor);
	kfree(data);

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 3, 0)
	return 0;
#endif
}

static const struct i2c_device_id simdevice_id[] = {
	{ SIMDEVICE_NAME, 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, simdevice_id);

static struct i2c_driver simdevice_driver = {
	.driver = {
		.name = SIMDEVICE_NAME,
	},
	.probe    = simdevice_probe,
	.remove   = simdevice_remove,
	.id_table = simdevice_id,
};

/* ---- module init/exit -------------------------------------------------
 *
 * Not module_i2c_driver(): that helper only wires up i2c_add_driver(), and
 * this module also needs a chrdev region + class allocated exactly once at
 * load time, so init/exit are written out explicitly.
 */

static int __init simdevice_init(void)
{
	int ret;

	ret = alloc_chrdev_region(&simdevice_devt, 0, SIMDEVICE_MAX_DEV, SIMDEVICE_NAME);
	if (ret < 0) {
		pr_err("simdevice: alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 4, 0)
	simdevice_class = class_create(THIS_MODULE, SIMDEVICE_CLASS_NAME);
#else
	simdevice_class = class_create(SIMDEVICE_CLASS_NAME);
#endif
	if (IS_ERR(simdevice_class)) {
		ret = PTR_ERR(simdevice_class);
		pr_err("simdevice: class_create failed: %d\n", ret);
		goto err_unregister_region;
	}

	ret = i2c_add_driver(&simdevice_driver);
	if (ret) {
		pr_err("simdevice: i2c_add_driver failed: %d\n", ret);
		goto err_class_destroy;
	}

	return 0;

err_class_destroy:
	class_destroy(simdevice_class);
err_unregister_region:
	unregister_chrdev_region(simdevice_devt, SIMDEVICE_MAX_DEV);
	return ret;
}

static void __exit simdevice_exit(void)
{
	i2c_del_driver(&simdevice_driver);
	class_destroy(simdevice_class);
	unregister_chrdev_region(simdevice_devt, SIMDEVICE_MAX_DEV);
}

module_init(simdevice_init);
module_exit(simdevice_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Adnan Hajric");
MODULE_DESCRIPTION("Char device driver for a simulated I2C EEPROM (developed/tested against i2c-stub)");
