// SPDX-License-Identifier: GPL-2.0
#include <linux/init.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/string.h>

#include "obc_demo.h"

static struct obc_data stored_data;
static DEFINE_MUTEX(data_lock);

static ssize_t obc_write(struct file *file,
			 const char __user *buf,
			 size_t count, loff_t *ppos)
{
	struct obc_data incoming;

	/* 每次写入一份完整的数据结构。 */
	if (count != sizeof(incoming))
		return -EINVAL;

	if (copy_from_user(&incoming, buf, sizeof(incoming)))
		return -EFAULT;

	/* 字符串必须在数组范围内结束。 */
	if (!memchr(incoming.text, '\0', sizeof(incoming.text)))
		return -EINVAL;

	mutex_lock(&data_lock);
	stored_data = incoming;
	mutex_unlock(&data_lock);

	*ppos = 0;

	printk(KERN_INFO
	       "obc_demo: write number=%d text=%s id=%d value=%d\n",
	       incoming.number, incoming.text,
	       incoming.sample.id, incoming.sample.value);

	return sizeof(incoming);
}

static ssize_t obc_read(struct file *file,
			char __user *buf,
			size_t count, loff_t *ppos)
{
	struct obc_data snapshot;
	ssize_t ret;

	mutex_lock(&data_lock);
	snapshot = stored_data;
	mutex_unlock(&data_lock);

	ret = simple_read_from_buffer(buf, count, ppos,
				      &snapshot, sizeof(snapshot));

	printk(KERN_DEBUG "obc_demo: read returned %zd\n", ret);
	return ret;
}

static long obc_ioctl(struct file *file,
		      unsigned int cmd, unsigned long arg)
{
	void __user *user = (void __user *)arg;
	__s32 number;
	struct obc_text text = {0};
	struct obc_sample sample = {0};

	switch (cmd) {
	case OBC_SET_INT:
		if (copy_from_user(&number, user, sizeof(number)))
			return -EFAULT;

		mutex_lock(&data_lock);
		stored_data.number = number;
		mutex_unlock(&data_lock);

		printk(KERN_INFO "obc_demo: ioctl SET_INT=%d\n", number);
		return 0;

	case OBC_GET_INT:
		mutex_lock(&data_lock);
		number = stored_data.number;
		mutex_unlock(&data_lock);

		if (copy_to_user(user, &number, sizeof(number)))
			return -EFAULT;
		return 0;

	case OBC_SET_TEXT:
		if (copy_from_user(&text, user, sizeof(text)))
			return -EFAULT;

		/* 不接受没有字符串结束符的数据。 */
		if (!memchr(text.text, '\0', sizeof(text.text)))
			return -EINVAL;

		mutex_lock(&data_lock);
		memcpy(stored_data.text, text.text, sizeof(text.text));
		mutex_unlock(&data_lock);

		printk(KERN_INFO "obc_demo: ioctl SET_TEXT=%s\n",
		       text.text);
		return 0;

	case OBC_GET_TEXT:
		mutex_lock(&data_lock);
		memcpy(text.text, stored_data.text, sizeof(text.text));
		mutex_unlock(&data_lock);

		if (copy_to_user(user, &text, sizeof(text)))
			return -EFAULT;
		return 0;

	case OBC_SET_SAMPLE:
		if (copy_from_user(&sample, user, sizeof(sample)))
			return -EFAULT;

		mutex_lock(&data_lock);
		stored_data.sample = sample;
		mutex_unlock(&data_lock);

		printk(KERN_INFO
		       "obc_demo: ioctl SET_SAMPLE id=%d value=%d\n",
		       sample.id, sample.value);
		return 0;

	case OBC_GET_SAMPLE:
		mutex_lock(&data_lock);
		sample = stored_data.sample;
		mutex_unlock(&data_lock);

		if (copy_to_user(user, &sample, sizeof(sample)))
			return -EFAULT;
		return 0;

	default:
		/* 不支持的 ioctl 命令。 */
		return -ENOTTY;
	}
}
static const struct file_operations obc_fops = {
	.owner = THIS_MODULE,
	.read = obc_read,
	.write = obc_write,
	.unlocked_ioctl = obc_ioctl,
};

static struct miscdevice obc_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "obc_demo",
	.fops = &obc_fops,
	.mode = 0600,
};

static int __init obc_demo_init(void)
{
	int ret;

	ret = misc_register(&obc_device);
	if (ret) {
		printk(KERN_ERR "obc_demo: registration failed: %d\n",
		       ret);
		return ret;
	}

	printk(KERN_INFO "obc_demo: registered /dev/obc_demo\n");
	return 0;
}

static void __exit obc_demo_exit(void)
{
	misc_deregister(&obc_device);
	printk(KERN_INFO "obc_demo: module unloaded\n");
}

module_init(obc_demo_init);
module_exit(obc_demo_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("XQ999");
MODULE_DESCRIPTION("Read/write learning device");