#pragma once
#include "sector.hpp"

namespace nova {

/* The one block device the file systems sit on.  Probes IDE (all four
 * positions), then AHCI/SATA, then virtio-blk, and remembers which one
 * answered.  FAT12 and JAFS read through this instead of ATA directly. */
bool blk_init();
bool blk_read(uint32_t lba, uint8_t count, void* buffer);
bool blk_write(uint32_t lba, uint8_t count, const void* buffer);
const char* blk_name();      /* "primary master", "ahci", "virtio-blk", "none" */
const char* blk_kind();      /* "ide", "ahci", "virtio", "none" */
const char* blk_error();
bool blk_writable();

extern const SectorDevice blkSectors;

}  // namespace nova
