#pragma once
#include <stdint.h>

namespace nova {

/* virtio-blk (legacy PCI interface).  Some VMs hand the boot disk to the
 * guest as virtio-blk, where there is no IDE or SATA controller at all. */
class VirtioBlk {
public:
    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);
    bool write(uint32_t lba, uint8_t count, const void* buffer);
    bool ready() const { return ready_; }
    const char* last_error() const { return error_; }

private:
    char error_[56] = "not probed";
    uint16_t io_ = 0;
    uint16_t qsize_ = 0;
    uint16_t used_idx_ = 0;
    bool ready_ = false;
    void fail(const char* what);
    bool transfer(uint32_t lba, uint8_t count, void* buffer, bool is_write);
};

extern VirtioBlk virtio;

}  // namespace nova
