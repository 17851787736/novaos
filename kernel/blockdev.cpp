#include "blockdev.hpp"
#include "ata.hpp"
#include "ahci.hpp"
#include "virtio.hpp"
#include "kstd.hpp"

namespace nova {

namespace {

enum Kind { kNone = 0, kIde, kAhci, kVirtio };

Kind g_kind = kNone;
char g_error_[64] = "not probed";

}  // namespace

bool blk_init() {
    if (g_kind != kNone) return true;

    if (ata.init()) {
        g_kind = kIde;
        kstd::copy(g_error_, "ok", sizeof(g_error_));
        return true;
    }
    if (ahci.init()) {
        g_kind = kAhci;
        kstd::copy(g_error_, "ok", sizeof(g_error_));
        return true;
    }
    if (virtio.init()) {
        g_kind = kVirtio;
        kstd::copy(g_error_, "ok", sizeof(g_error_));
        return true;
    }
    g_kind = kNone;
    kstd::copy(g_error_, "no usable disk: no IDE, no AHCI, no virtio-blk", sizeof(g_error_));
    return false;
}

bool blk_read(uint32_t lba, uint8_t count, void* buffer) {
    switch (g_kind) {
        case kIde: return ata.read(lba, count, buffer);
        case kAhci: return ahci.read(lba, count, buffer);
        case kVirtio: return virtio.read(lba, count, buffer);
        default: return false;
    }
}

bool blk_write(uint32_t lba, uint8_t count, const void* buffer) {
    switch (g_kind) {
        case kIde: return ata.write(lba, count, const_cast<void*>(buffer));
        case kAhci: return ahci.write(lba, count, buffer);
        case kVirtio: return virtio.write(lba, count, buffer);
        default: return false;
    }
}

const char* blk_name() {
    switch (g_kind) {
        case kIde: return ata.where();      /* "primary master" etc. */
        case kAhci: return "ahci";
        case kVirtio: return "virtio-blk";
        default: return "none";
    }
}

const char* blk_kind() {
    switch (g_kind) {
        case kIde: return "ide";
        case kAhci: return "ahci";
        case kVirtio: return "virtio";
        default: return "none";
    }
}

const char* blk_error() {
    switch (g_kind) {
        case kIde: return ata.last_error();
        case kAhci: return ahci.last_error();
        case kVirtio: return virtio.last_error();
        default: return g_error_;
    }
}

bool blk_writable() { return g_kind != kNone; }

namespace {
bool blk_read_adapter(uint32_t lba, uint8_t count, void* buffer) {
    return blk_read(lba, count, buffer);
}
}  // namespace

const SectorDevice blkSectors = {blk_read_adapter, "block", 0};

}  // namespace nova
