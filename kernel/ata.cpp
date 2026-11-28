#include "ata.hpp"
#include "sector.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Ata ata;

namespace {

const uint16_t kData = 0x1F0;
const uint16_t kError = 0x1F1;
const uint16_t kSectorCount = 0x1F2;
const uint16_t kLba0 = 0x1F3;
const uint16_t kLba1 = 0x1F4;
const uint16_t kLba2 = 0x1F5;
const uint16_t kDrive = 0x1F6;
const uint16_t kCommand = 0x1F7;
const uint16_t kStatus = 0x1F7;
const uint16_t kAltStatus = 0x3F6;

const uint8_t kStatusBsy = 0x80;
const uint8_t kStatusDrdy = 0x40;
const uint8_t kStatusDrq = 0x08;
const uint8_t kStatusErr = 0x01;
const uint8_t kStatusDf = 0x20;

const uint32_t kSpinLimit = 2000000;

/* Poll until BSY clears. Bit 7 = controller busy. */
bool wait_idle(uint8_t* status) {
    for (uint32_t spin = 0; spin < kSpinLimit; ++spin) {
        uint8_t st = hw::inb(kStatus);
        if (!(st & kStatusBsy)) {
            if (status) *status = st;
            return true;
        }
        hw::inb(kAltStatus);   /* 400ns delay */
    }
    return false;
}

bool wait_drq(uint8_t* status) {
    for (uint32_t spin = 0; spin < kSpinLimit; ++spin) {
        uint8_t st = hw::inb(kStatus);
        if (st & (kStatusErr | kStatusDf)) { if (status) *status = st; return false; }
        if (!(st & kStatusBsy) && (st & kStatusDrq)) { if (status) *status = st; return true; }
        hw::inb(kAltStatus);
    }
    return false;
}

}  // namespace

void Ata::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
    uint8_t err = hw::inb(kError);
    if (kstd::strlen(error_) < sizeof(error_) - 8) {
        const char* hex = "0123456789abcdef";
        size_t n = kstd::strlen(error_);
        error_[n++] = ' ';
        error_[n++] = '[';
        error_[n++] = hex[(err >> 4) & 0xF];
        error_[n++] = hex[err & 0xF];
        error_[n++] = ']';
        error_[n] = 0;
    }
}

bool Ata::init() {
    uint8_t st = hw::inb(kStatus);
    if (st == 0xFF) { fail("no drive (floating bus)"); return false; }  /* no controller */
    if (!wait_idle(nullptr)) { fail("controller busy"); return false; }

    /* Soft reset: DRV with SRST bit, then clear. */
    hw::outb(kDrive, 0xA0);
    for (uint32_t i = 0; i < 20; ++i) hw::inb(kAltStatus);
    if (!wait_idle(&st)) { fail("reset timeout"); return false; }
    if (st & kStatusErr) { fail("reset error"); return false; }

    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool Ata::read(uint32_t lba, uint8_t count, void* buffer) {
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }
    uint8_t st = 0;

    if (!wait_idle(&st)) { fail("read: busy before setup"); return false; }
    hw::outb(kDrive, (uint8_t)(0xE0 | ((lba >> 24) & 0x0F)));
    hw::outb(kSectorCount, count);
    hw::outb(kLba0, (uint8_t)(lba & 0xFF));
    hw::outb(kLba1, (uint8_t)((lba >> 8) & 0xFF));
    hw::outb(kLba2, (uint8_t)((lba >> 16) & 0xFF));
    hw::outb(kCommand, 0x20);   /* READ SECTORS */

    uint16_t* out = reinterpret_cast<uint16_t*>(buffer);
    for (uint8_t sector = 0; sector < count; ++sector) {
        if (!wait_drq(&st)) { fail("read: DRQ timeout"); return false; }
        for (uint16_t i = 0; i < 256; ++i) out[sector * 256 + i] = hw::inw(kData);
    }
    if (!wait_idle(&st)) { fail("read: busy after transfer"); return false; }
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool Ata::write(uint32_t lba, uint8_t count, const void* buffer) {
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }
    uint8_t st = 0;

    if (!wait_idle(&st)) { fail("write: busy before setup"); return false; }
    hw::outb(kDrive, (uint8_t)(0xE0 | ((lba >> 24) & 0x0F)));
    hw::outb(kSectorCount, count);
    hw::outb(kLba0, (uint8_t)(lba & 0xFF));
    hw::outb(kLba1, (uint8_t)((lba >> 8) & 0xFF));
    hw::outb(kLba2, (uint8_t)((lba >> 16) & 0xFF));
    hw::outb(kCommand, 0x30);   /* WRITE SECTORS */

    const uint16_t* in = reinterpret_cast<const uint16_t*>(buffer);
    for (uint8_t sector = 0; sector < count; ++sector) {
        if (!wait_drq(&st)) { fail("write: DRQ timeout"); return false; }
        for (uint16_t i = 0; i < 256; ++i) hw::outw(kData, in[sector * 256 + i]);
    }
    /* Flush the drive cache and wait for completion. */
    for (uint32_t i = 0; i < 20; ++i) hw::inb(kAltStatus);
    hw::outb(kCommand, 0xE7);   /* FLUSH CACHE */
    if (!wait_idle(&st)) { fail("write: flush timeout"); return false; }
    if (st & kStatusErr) { fail("write: error after flush"); return false; }
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

namespace {
bool ata_read_adapter(uint32_t lba, uint8_t count, void* buffer) {
    return ata.read(lba, count, buffer);
}
}  // namespace

const SectorDevice ataSectors = {ata_read_adapter, "ata", 0};

}  // namespace nova
