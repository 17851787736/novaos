#pragma once
#include <stdint.h>

namespace nova {

/* ATA PIO driver (primary bus, master drive, LBA28). */
class Ata {
public:
    static const uint16_t kSectorSize = 512;

    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);
    bool write(uint32_t lba, uint8_t count, const void* buffer);
    const char* last_error() const { return error_; }

private:
    char error_[48] = "ok";
    void fail(const char* what);
};

extern Ata ata;

}  // namespace nova
