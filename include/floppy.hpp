#pragma once
#include <stdint.h>

namespace nova {

/* 82077-compatible floppy controller (primary, drive A, 1.44 MB, DMA ch2).
 * Reads whole sectors into a caller buffer through a low-memory bounce area,
 * because ISA DMA cannot cross a 64 KiB boundary. */
class Floppy {
public:
    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);   /* 512-byte sectors */
    bool present() const { return ready_; }
    const char* last_error() const { return error_; }

    uint32_t total_sectors() const { return 18 * 2 * 80; }
    unsigned sectors_per_track() const { return 18; }
    unsigned heads() const { return 2; }

private:
    bool ready_ = false;
    char error_[48] = "not initialised";

    bool wait_rqm(bool to_cpu, uint32_t spin);
    bool send(uint8_t value);
    uint8_t recv();
    void dma_setup(uint32_t phys, uint32_t bytes);
    void fail(const char* what);
};

extern Floppy floppy;

}  // namespace nova
