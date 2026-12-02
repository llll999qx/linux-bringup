/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __OBC_START_H
#define __OBC_START_H

struct obc_fdt_region {
	int dev;
	int hwpart;
	unsigned long offset;
	unsigned long capacity;
};

int obc_start(void);

int obc_get_fdt_region(const char *label,
		      struct obc_fdt_region *region);

			  
int obc_load_fdt(const char *slot);

#endif