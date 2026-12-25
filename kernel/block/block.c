#include <kernel/block/block.h>
#include <kernel/block/blockdev.h>
#include <kernel/drivers/virtio_blk.h>
#include <kernel/drivers/ata_pio.h>
#include <kernel/printk.h>
#include <string.h>

int blockdev_read(blockdev_t* d, uint64_t lba, uint32_t count, void* out);
int blockdev_write(blockdev_t* d, uint64_t lba, uint32_t count, const void* in);

static blockdev_t* g_root = 0;
static blockdev_t* g_devs[BLOCK_MAX_DEVS];
static int         g_dev_count = 0;

int block_register(blockdev_t* dev)
{
    if (!dev || g_dev_count >= BLOCK_MAX_DEVS) return -1;
    for (int i = 0; i < g_dev_count; i++) {
        if (g_devs[i] == dev) return i;
    }
    if (dev->name[0] == '\0') {
        dev->name[0] = 's';
        dev->name[1] = 'd';
        dev->name[2] = (char)('a' + g_dev_count);
        dev->name[3] = '\0';
    }
    g_devs[g_dev_count] = dev;
    return g_dev_count++;
}

int block_dev_count(void) { return g_dev_count; }

blockdev_t* block_get_dev(int index)
{
    if (index < 0 || index >= g_dev_count) return 0;
    return g_devs[index];
}

blockdev_t* block_find_dev(const char* name)
{
    if (!name) return 0;
    for (int i = 0; i < g_dev_count; i++) {
        if (g_devs[i] && strcmp(g_devs[i]->name, name) == 0) {
            return g_devs[i];
        }
    }
    return 0;
}

void block_set_root(blockdev_t* dev)
{
    g_root = dev;
    if (dev) {
        if (dev->name[0] == '\0') strcpy(dev->name, "sda");
        block_register(dev);
    }
}

blockdev_t* block_get_root(void) { return g_root; }
int block_has_root(void) { return g_root != 0; }

void block_init(void)
{
    g_root = 0;
    g_dev_count = 0;

    if (virtio_blk_init()) {
        blockdev_t* v = virtio_blk_get_dev();
        if (v) { block_set_root(v); return; }
    }

    if (ata_pio_init()) {
        blockdev_t* a = ata_pio_get_dev();
        if (a) { block_set_root(a); return; }
    }
}

int block_read(uint64_t lba, uint32_t count, void* out)
{
    if (!g_root) return 0;
    return blockdev_read(g_root, lba, count, out);
}

int block_write(uint64_t lba, uint32_t count, const void* in)
{
    if (!g_root) {
        printk("BLOCK: HATA - g_root null! Disk bagli degil.\n");
        return 0;
    }
    int res = blockdev_write(g_root, lba, count, in);
    if (!res) {
        printk("BLOCK: HATA - blockdev_write basarisiz (LBA: %llu)!\n", (unsigned long long)lba);
    }
    return res;
}