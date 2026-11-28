#include "cdrom.hpp"
#include "hw.hpp"
#include "kstd.hpp"
#include "sector.hpp"

namespace nova {

Cdrom cdrom;

namespace {

struct IdePorts {
    uint16_t io;
    uint16_t ctrl;
    uint8_t devsel;
};

const IdePorts kCandidates[4] = {
    {0x1F0, 0x3F6, 0xA0},   /* primary master */
    {0x1F0, 0x3F6, 0xB0},   /* primary slave */
    {0x170, 0x376, 0xA0},   /* secondary master */
    {0x170, 0x376, 0xB0},   /* secondary slave */
};

/* register offsets inside the 8-byte command block */
constexpr uint16_t kData = 0;
constexpr uint16_t kError = 1;
constexpr uint16_t kCount = 2;
constexpr uint16_t kLba0 = 3;
constexpr uint16_t kLba1 = 4;
constexpr uint16_t kLba2 = 5;
constexpr uint16_t kDevHead = 6;
constexpr uint16_t kStatus = 7;

constexpr uint8_t kStatusErr = 0x01;
constexpr uint8_t kStatusDrq = 0x08;
constexpr uint8_t kStatusDf = 0x20;
constexpr uint8_t kStatusDrdy = 0x40;
constexpr uint8_t kStatusBsy = 0x80;

/* 10 ms of port polls: each poll is a few microseconds on emulated hardware */
constexpr uint32_t kSpin = 400000;

}  // namespace

void Cdrom::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
    ready_ = false;
}

bool Cdrom::wait_idle(uint32_t spin) {
    for (uint32_t i = 0; i < spin; ++i) {
        uint8_t st = hw::inb(io_ + kStatus);
        if (!(st & kStatusBsy)) return true;
    }
    return false;
}

bool Cdrom::wait_drq(uint32_t spin) {
    for (uint32_t i = 0; i < spin; ++i) {
        uint8_t st = hw::inb(io_ + kStatus);
        if (st & (kStatusErr | kStatusDf)) return false;
        if (st & kStatusDrq) return true;
    }
    return false;
}

bool Cdrom::probe(uint16_t io, uint8_t devsel) {
    io_ = io;
    devsel_ = devsel;
    hw::outb(io + kDevHead, devsel);
    for (uint32_t i = 0; i < 1000; ++i) hw::inb(io + kStatus);

    /* ATAPI devices normally show the 0x14/0xEB signature, but some
     * emulators only set it after a reset.  The authoritative test is
     * whether IDENTIFY PACKET DEVICE is accepted, so try that either way. */
    uint8_t lo = hw::inb(io + kLba1);
    uint8_t hi = hw::inb(io + kLba2);
    bool signature = (lo == 0x14 && hi == 0xEB);

    hw::outb(io + kDevHead, devsel);
    if (!wait_idle(kSpin)) return false;

    /* IDENTIFY PACKET DEVICE */
    hw::outb(io + kStatus, 0xA1);
    for (uint32_t i = 0; i < 40000; ++i) {
        uint8_t st = hw::inb(io + kStatus);
        if (st & (kStatusErr | kStatusDf)) return false;   /* not ATAPI */
        if (st & kStatusDrq) break;
    }
    if (!(hw::inb(io + kStatus) & kStatusDrq)) return false;

    uint16_t ident[256];
    for (int i = 0; i < 256; ++i) ident[i] = hw::inw(io + kData);

    /* words 60..61: total addressable LBA count (little endian) */
    capacity_ = (uint32_t)ident[60] | ((uint32_t)ident[61] << 16);
    (void)signature;
    return true;
}

bool Cdrom::init() {
    ready_ = false;
    kstd::copy(error_, "ok", sizeof(error_));
    capacity_ = 0;

    for (const IdePorts& c : kCandidates) {
        if (probe(c.io, c.devsel)) {
            ready_ = true;
            return true;
        }
    }
    fail("no ATAPI device found");
    return false;
}

uint32_t Cdrom::sector_size() const { return kSectorSize; }

bool Cdrom::packet(uint8_t* cdb, uint8_t cdb_len, void* out, uint32_t bytes) {
    if (!ready_) { fail("cdrom not ready"); return false; }
    if (!wait_idle(kSpin)) { fail("busy before packet"); return false; }

    hw::outb(io_ + kDevHead, devsel_);
    hw::outb(io_ + kCount, 0x00);
    hw::outb(io_ + kLba0, 0x00);
    hw::outb(io_ + kLba1, (uint8_t)((bytes >> 8) & 0xFF));
    hw::outb(io_ + kLba2, (uint8_t)(bytes & 0xFF));
    hw::outb(io_ + kStatus, 0xA0);       /* PACKET, PIO data-in */

    if (!wait_drq(kSpin)) {
        uint8_t err = hw::inb(io_ + kError);
        kstd::copy(error_, "packet command rejected [", sizeof(error_));
        char hexb[3];
        kstd::append_str(error_, kstd::hex_byte_buf(err, hexb), sizeof(error_));
        kstd::append_str(error_, "]", sizeof(error_));
        return false;
    }

    for (int i = 0; i < cdb_len; i += 2) {
        uint16_t w = (uint16_t)cdb[i];
        if (i + 1 < cdb_len) w |= (uint16_t)(cdb[i + 1] << 8);
        hw::outw(io_ + kData, w);
    }

    uint16_t* dst = (uint16_t*)out;
    uint32_t words = bytes / 2;
    uint32_t done = 0;
    while (done < words) {
        if (!wait_drq(kSpin)) {
            fail("PIO transfer stalled");
            return false;
        }
        for (uint32_t i = 0; i < 256 && done < words; ++i, ++done)
            dst[done] = hw::inw(io_ + kData);
    }

    /* the device raises BSY while it finishes the command; wait for it to drop */
    wait_idle(kSpin);
    uint8_t st = hw::inb(io_ + kStatus);
    if (st & (kStatusErr | kStatusDf)) {
        fail("PIO transfer error");
        return false;
    }
    return true;
}

bool Cdrom::read(uint32_t lba, uint8_t count, void* buffer) {
    if (count == 0 || count > 16) { fail("bad cd sector count"); return false; }
    uint8_t cdb[12] = {0};
    cdb[0] = 0xA8;                        /* READ (12) */
    cdb[2] = (uint8_t)((lba >> 24) & 0xFF);
    cdb[3] = (uint8_t)((lba >> 16) & 0xFF);
    cdb[4] = (uint8_t)((lba >> 8) & 0xFF);
    cdb[5] = (uint8_t)(lba & 0xFF);
    cdb[6] = 0;
    cdb[7] = 0;
    cdb[8] = 0;
    cdb[9] = (uint8_t)count;              /* transfer length, big endian */
    return packet(cdb, 12, buffer, (uint32_t)count * kSectorSize);
}

namespace {
bool cdrom_read_adapter(uint32_t lba, uint8_t count, void* buffer) {
    /* present a 512-byte view on top of the 2048-byte CD sectors */
    static uint8_t sector[2048];
    uint8_t* out = (uint8_t*)buffer;
    uint32_t byte_off = lba * 512;
    for (uint32_t i = 0; i < (uint32_t)count * 512; ++i) {
        uint32_t pos = byte_off + i;
        if (!(pos % 2048) || i == 0) {
            if (!cdrom.read(pos / 2048, 1, sector)) return false;
        }
        out[i] = sector[pos % 2048];
    }
    return true;
}
}  // namespace

const SectorDevice cdromSectors = {cdrom_read_adapter, "cdrom", 0};

}  // namespace nova
