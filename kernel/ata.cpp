#include "ata.hpp"
#include "sector.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Ata ata;

namespace {

const uint8_t kStatusBsy = 0x80;
const uint8_t kStatusDrdy = 0x40;
const uint8_t kStatusDf = 0x20;
const uint8_t kStatusDrq = 0x08;
const uint8_t kStatusErr = 0x01;

const uint32_t kSpinLimit = 4000000;   /* generous: TCG on ARM is slow */

uint8_t reg_status(uint16_t base) { return hw::inb((uint16_t)(base + 7)); }
uint8_t reg_error(uint16_t base) { return hw::inb((uint16_t)(base + 1)); }

}  // namespace

void Ata::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
    uint8_t err = reg_error(base_);
    uint8_t st = reg_status(base_);
    if (kstd::strlen(error_) < sizeof(error_) - 12) {
        const char* hex = "0123456789abcdef";
        size_t n = kstd::strlen(error_);
        error_[n++] = ' ';
        error_[n++] = '[';
        error_[n++] = hex[(err >> 4) & 0xF];
        error_[n++] = hex[err & 0xF];
        error_[n++] = '/';
        error_[n++] = hex[(st >> 4) & 0xF];
        error_[n++] = hex[st & 0xF];
        error_[n++] = ']';
        error_[n] = 0;          /* err/status register pair */
    }
}

namespace {

bool wait_idle(uint16_t base, uint16_t alt, uint8_t* status) {
    for (uint32_t spin = 0; spin < kSpinLimit; ++spin) {
        uint8_t st = reg_status(base);
        if (!(st & kStatusBsy)) { if (status) *status = st; return true; }
        hw::inb(alt);            /* 400ns delay */
    }
    return false;
}

bool wait_drq(uint16_t base, uint16_t alt, uint8_t* status) {
    for (uint32_t spin = 0; spin < kSpinLimit; ++spin) {
        uint8_t st = reg_status(base);
        if (st & (kStatusErr | kStatusDf)) { if (status) *status = st; return false; }
        if (!(st & kStatusBsy) && (st & kStatusDrq)) { if (status) *status = st; return true; }
        hw::inb(alt);
    }
    return false;
}

}  // namespace

/* Talk to one (base, drive) slot and check that a real drive answers IDENTIFY. */
bool Ata::selftest(uint16_t base, uint16_t alt, uint8_t drive) {
    if (hw::inb((uint16_t)(base + 7)) == 0xFF) return false;   /* floating bus */

    hw::outb((uint16_t)(base + 6), drive);                      /* select */
    for (uint32_t i = 0; i < 20; ++i) hw::inb(alt);

    hw::outb((uint16_t)(base + 2), 0);                          /* sector count */
    hw::outb((uint16_t)(base + 3), 0);
    hw::outb((uint16_t)(base + 4), 0);
    hw::outb((uint16_t)(base + 5), 0);

    for (uint32_t i = 0; i < 20; ++i) hw::inb(alt);
    hw::outb((uint16_t)(base + 7), 0xEC);                       /* IDENTIFY */

    uint8_t st = 0;
    if (!wait_idle(base, alt, &st)) return false;
    if (st == 0) return false;                                  /* no device */
    /* Non-ATA device answers with ERR and ABRT (it is an ATAPI/SCSI unit). */
    if (st & kStatusErr) {
        if (reg_error(base) == 0x04) return false;
    } else if (st & kStatusDrq) {
        for (uint16_t i = 0; i < 256; ++i) hw::inw((uint16_t)(base + 0));
        return true;
    }
    return false;
}

bool Ata::init() {
    struct Slot { uint16_t base, alt; uint8_t drive; const char* name; };
    static const Slot kSlots[] = {
        {0x1F0, 0x3F6, 0xA0, "primary master"},
        {0x1F0, 0x3F6, 0xB0, "primary slave"},
        {0x170, 0x376, 0xA0, "secondary master"},
        {0x170, 0x376, 0xB0, "secondary slave"},
    };

    const char* tried = "no ATA drive at 1f0/170";
    for (const Slot& s : kSlots) {
        if (!selftest(s.base, s.alt, s.drive)) continue;
        base_ = s.base;
        alt_ = s.alt;
        drive_ = s.drive;
        ready_ = true;
        kstd::copy(where_, s.name, sizeof(where_));
        kstd::copy(error_, "ok", sizeof(error_));
        return true;
    }
    ready_ = false;
    kstd::copy(where_, "none", sizeof(where_));
    kstd::copy(error_, tried, sizeof(error_));
    return false;
}

bool Ata::read(uint32_t lba, uint8_t count, void* buffer) {
    if (!ready_) { fail("no drive"); return false; }
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }
    uint8_t st = 0;

    if (!wait_idle(base_, alt_, &st)) { fail("read: busy before setup"); return false; }
    hw::outb((uint16_t)(base_ + 6), (uint8_t)(0xE0 | (drive_ & 0x10) | ((lba >> 24) & 0x0F)));
    hw::outb((uint16_t)(base_ + 2), count);
    hw::outb((uint16_t)(base_ + 3), (uint8_t)(lba & 0xFF));
    hw::outb((uint16_t)(base_ + 4), (uint8_t)((lba >> 8) & 0xFF));
    hw::outb((uint16_t)(base_ + 5), (uint8_t)((lba >> 16) & 0xFF));
    hw::outb((uint16_t)(base_ + 7), 0x20);   /* READ SECTORS */

    uint16_t* out = reinterpret_cast<uint16_t*>(buffer);
    for (uint8_t sector = 0; sector < count; ++sector) {
        if (!wait_drq(base_, alt_, &st)) { fail("read: DRQ timeout"); return false; }
        for (uint16_t i = 0; i < 256; ++i) out[sector * 256 + i] = hw::inw(base_);
    }
    if (!wait_idle(base_, alt_, &st)) { fail("read: busy after transfer"); return false; }
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool Ata::write(uint32_t lba, uint8_t count, const void* buffer) {
    if (!ready_) { fail("no drive"); return false; }
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }
    uint8_t st = 0;

    if (!wait_idle(base_, alt_, &st)) { fail("write: busy before setup"); return false; }
    hw::outb((uint16_t)(base_ + 6), (uint8_t)(0xE0 | (drive_ & 0x10) | ((lba >> 24) & 0x0F)));
    hw::outb((uint16_t)(base_ + 2), count);
    hw::outb((uint16_t)(base_ + 3), (uint8_t)(lba & 0xFF));
    hw::outb((uint16_t)(base_ + 4), (uint8_t)((lba >> 8) & 0xFF));
    hw::outb((uint16_t)(base_ + 5), (uint8_t)((lba >> 16) & 0xFF));
    hw::outb((uint16_t)(base_ + 7), 0x30);   /* WRITE SECTORS */

    const uint16_t* in = reinterpret_cast<const uint16_t*>(buffer);
    for (uint8_t sector = 0; sector < count; ++sector) {
        if (!wait_drq(base_, alt_, &st)) { fail("write: DRQ timeout"); return false; }
        for (uint16_t i = 0; i < 256; ++i) hw::outw(base_, in[sector * 256 + i]);
    }
    for (uint32_t i = 0; i < 20; ++i) hw::inb(alt_);
    hw::outb((uint16_t)(base_ + 7), 0xE7);   /* FLUSH CACHE */
    if (!wait_idle(base_, alt_, &st)) { fail("write: flush timeout"); return false; }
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
