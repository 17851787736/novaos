#pragma once
#include <stdint.h>

namespace nova {

/* AHCI (SATA) host controller, one port, DMA PIO-ish reads through PRDT.
 * Needed because a VM may hang the system disk off SATA instead of IDE. */
class Ahci {
public:
    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);
    bool write(uint32_t lba, uint8_t count, const void* buffer);
    bool ready() const { return port_ != 0xFF; }
    const char* last_error() const { return error_; }
    uint32_t port() const { return port_; }

private:
    char error_[56] = "not probed";
    uint32_t abar_ = 0;
    uint8_t port_ = 0xFF;
    void fail(const char* what);
    bool transfer(uint32_t lba, uint8_t count, void* buffer, bool write);
};

extern Ahci ahci;

}  // namespace nova
