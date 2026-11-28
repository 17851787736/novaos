#pragma once
#include <stdint.h>

namespace nova {

/* ATA PIO driver, LBA28.  Probes all four positions (primary/secondary x
 * master/slave) instead of assuming primary master: a VM may put the disk
 * anywhere, and a machine with two disks would otherwise talk to the wrong one. */
class Ata {
public:
    static const uint16_t kSectorSize = 512;

    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);
    bool write(uint32_t lba, uint8_t count, const void* buffer);
    const char* last_error() const { return error_; }
    /* "primary master" / "secondary slave" / "none" */
    const char* where() const { return where_; }

private:
    char error_[48] = "not probed";
    char where_[20] = "none";
    uint16_t base_ = 0x1F0;
    uint8_t drive_ = 0xA0;       /* 0xA0 master, 0xB0 slave */
    uint16_t alt_ = 0x3F6;
    bool ready_ = false;

    void fail(const char* what);
    bool selftest(uint16_t base, uint16_t alt, uint8_t drive);
};

extern Ata ata;

}  // namespace nova
