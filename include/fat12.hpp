#pragma once
#include <stdint.h>

namespace nova {

struct FatEntry {
    char name[13];      /* 8.3, e.g. README.TXT */
    uint32_t size;
    uint16_t cluster;
    uint16_t time;
    uint16_t date;
    uint8_t attr;
};

/* Read-only FAT12 driver on top of the ATA PIO driver.  The filesystem lives
 * in the first MBR partition (type 0x01), which the build script fills from
 * the rootfs/ directory. */
class Fat12 {
public:
    bool mount();
    bool list(FatEntry* out, int max, int* count);
    bool stat(const char* name, FatEntry* out);
    bool read_file(const char* name, void* dst, uint32_t max, uint32_t* size);
    const char* error() const { return error_; }

    uint32_t part_lba() const { return part_lba_; }
    uint32_t total_sectors() const { return total_sec_; }
    uint32_t cluster_count() const { return clusters_; }
    uint8_t sectors_per_cluster() const { return spc_; }
    uint8_t fat_sectors() const { return fat_secs_; }

private:
    static const uint32_t kFatBufferBytes = 16 * 512;
    static const uint32_t kMaxSectors = 128;

    uint8_t fat_[kFatBufferBytes] = {};
    uint32_t part_lba_ = 0, total_sec_ = 0, fat_lba_ = 0, root_lba_ = 0, data_lba_ = 0;
    uint32_t root_secs_ = 0, clusters_ = 0;
    uint8_t spc_ = 0, num_fats_ = 0, fat_secs_ = 0;
    uint16_t root_entries_ = 0;
    bool mounted_ = false;
    char error_[48] = "not mounted";

    uint16_t next_cluster(uint16_t cluster) const;
    bool read_dir_sector(uint32_t index, FatEntry* out, int max, int* count);
};

extern Fat12 fs;

}  // namespace nova
