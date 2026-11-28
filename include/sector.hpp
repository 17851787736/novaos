#pragma once
#include <stdint.h>

namespace nova {

/* Anything that can hand out 512-byte sectors.  FAT12 / ISO9660 mount on top
 * of this instead of talking to ATA directly. */
struct SectorDevice {
    bool (*read)(uint32_t lba, uint8_t count, void* buffer);
    const char* name;
    uint32_t sectors;      /* total size, if known */
};

extern const SectorDevice ataSectors;
extern const SectorDevice floppySectors;
extern const SectorDevice cdromSectors;

}  // namespace nova
