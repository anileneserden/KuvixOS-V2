#pragma once
#include <stdint.h>
#include "blockdev.h"

#define BLOCK_MAX_DEVS 16

// block subsystem
void block_init(void);

// device registry (sda, sdb, sdc...)
int         block_register(blockdev_t* dev);
int         block_dev_count(void);
blockdev_t* block_get_dev(int index);
blockdev_t* block_find_dev(const char* name);

// root block device (VirtIO vb.) set/get
void        block_set_root(blockdev_t* dev);
blockdev_t* block_get_root(void);
int         block_has_root(void);

// wrappers (root üzerinden)
int block_read(uint64_t lba, uint32_t count, void* out);
int block_write(uint64_t lba, uint32_t count, const void* in);