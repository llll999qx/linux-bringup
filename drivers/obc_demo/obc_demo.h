#ifndef OBC_DEMO_H
#define OBC_DEMO_H

#include <linux/types.h>
#include <linux/ioctl.h>

struct obc_sample {
	__s32 id;
	__s32 value;
};

struct obc_text {
	char text[64];
};

/* 原来的 read/write 格式保留。 */
struct obc_data {
	__s32 number;
	char text[64];
	struct obc_sample sample;
};

/* 本实验使用的 ioctl 命令组标识。 */
#define OBC_IOC_MAGIC 'O'

#define OBC_SET_INT    _IOW(OBC_IOC_MAGIC, 1, __s32)
#define OBC_GET_INT    _IOR(OBC_IOC_MAGIC, 2, __s32)

#define OBC_SET_TEXT   _IOW(OBC_IOC_MAGIC, 3, struct obc_text)
#define OBC_GET_TEXT   _IOR(OBC_IOC_MAGIC, 4, struct obc_text)

#define OBC_SET_SAMPLE _IOW(OBC_IOC_MAGIC, 5, struct obc_sample)
#define OBC_GET_SAMPLE _IOR(OBC_IOC_MAGIC, 6, struct obc_sample)

#endif