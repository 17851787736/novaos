#pragma once
#include <stdint.h>

namespace nova {

/* ATAPI CD-ROM (PIO, 2048-byte sectors).  Probes the four IDE positions. */
class Cdrom {
public:
    static const uint32_t kSectorSize = 2048;

    bool init();
    bool read(uint32_t lba, uint8_t count, void* buffer);   /* 2048-byte sectors */
    bool present() const { return ready_; }
    const char* last_error() const { return error_; }
    uint32_t capacity() const { return capacity_; }
    uint32_t sector_size() const;

private:
    uint16_t io_ = 0;
    uint8_t devsel_ = 0xA0;
    bool ready_ = false;
    uint32_t capacity_ = 0;
    char error_[48] = "not initialised";

    void fail(const char* what);
    bool probe(uint16_t io, uint8_t devsel);
    bool packet(uint8_t* cdb, uint8_t cdb_len, void* out, uint32_t bytes);
    bool wait_drq(uint32_t spin);
    bool wait_idle(uint32_t spin);
};

extern Cdrom cdrom;

}  // namespace nova
