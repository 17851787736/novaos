#include "virtio.hpp"
#include "pci.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

VirtioBlk virtio;

namespace {

/* Legacy virtio-blk register offsets from BAR0 (I/O space). */
constexpr uint16_t kHostFeatures = 0x00;
constexpr uint16_t kGuestFeatures = 0x04;
constexpr uint16_t kQueueAddr = 0x08;
constexpr uint16_t kQueueSize = 0x0C;
constexpr uint16_t kQueueSelect = 0x0E;
constexpr uint16_t kQueueNotify = 0x10;
constexpr uint16_t kStatus = 0x12;
constexpr uint16_t kIsr = 0x13;

constexpr uint8_t kAck = 0x01;
constexpr uint8_t kDriver = 0x02;
constexpr uint8_t kDriverOk = 0x04;
constexpr uint8_t kFailed = 0x80;

constexpr uint16_t kDescNext = 0x0001;
constexpr uint16_t kDescWrite = 0x0002;

constexpr uint32_t kSpin = 8000000;

/* One page-aligned block holding desc / avail / used rings. */
alignas(4096) uint8_t g_vq[3 * 4096];
alignas(64) uint8_t g_req[16];
alignas(64) uint8_t g_status;
alignas(512) uint8_t g_bounce[65536];

struct Desc { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };

inline uint16_t avail_flags() { return *reinterpret_cast<uint16_t*>(g_vq + 4096 + 0); }
inline uint16_t& avail_idx() { return *reinterpret_cast<uint16_t*>(g_vq + 4096 + 2); }
inline uint16_t* avail_ring() { return reinterpret_cast<uint16_t*>(g_vq + 4096 + 4); }
inline uint16_t used_idx_raw() { return *reinterpret_cast<uint16_t*>(g_vq + 8192 + 2); }
inline uint16_t& used_len() { return *reinterpret_cast<uint16_t*>(g_vq + 8192 + 4); }

}  // namespace

void VirtioBlk::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
}

bool VirtioBlk::init() {
    PciDev d;
    if (!pci_find_class(0x010000, &d)) { fail("no mass-storage controller"); return false; }
    if (!(d.vendor == 0x1AF4 && (d.device == 0x1001 || d.device == 0x1042))) {
        fail("not virtio-blk");
        return false;
    }
    if (!(d.bar[0] & 1)) { fail("virtio BAR0 is not I/O space"); return false; }
    io_ = (uint16_t)(d.bar[0] & 0xFFFC);
    pci_enable_io_mem(d.bus, d.dev, d.fn);

    hw::outb(io_ + kStatus, 0);
    hw::outb(io_ + kStatus, kAck | kDriver);
    hw::outl(io_ + kGuestFeatures, 0);   /* accept no optional features */

    hw::outw(io_ + kQueueSelect, 0);
    qsize_ = hw::inw(io_ + kQueueSize);
    if (qsize_ < 4 || qsize_ > 256) { fail("virtio queue size unusable"); return false; }

    for (uint32_t i = 0; i < 3 * 4096; ++i) g_vq[i] = 0;
    hw::outl(io_ + kQueueAddr, (uint32_t)(uintptr_t)g_vq >> 12);   /* PFN */
    used_idx_ = 0;
    hw::outb(io_ + kStatus, kAck | kDriver | kDriverOk);
    if (hw::inb(io_ + kStatus) & kFailed) { fail("virtio refused to start"); return false; }

    ready_ = true;
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool VirtioBlk::transfer(uint32_t lba, uint8_t count, void* buffer, bool is_write) {
    if (!ready_) { fail("no virtio device"); return false; }
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }

    uint32_t bytes = (uint32_t)count * 512u;
    *(uint32_t*)(g_req + 0) = is_write ? 1u : 0u;
    *(uint32_t*)(g_req + 4) = 0;
    *(uint64_t*)(g_req + 8) = lba;
    g_status = 0xFF;

    if (is_write) kstd::copy_bytes(g_bounce, buffer, bytes);

    Desc* desc = reinterpret_cast<Desc*>(g_vq);
    desc[0].addr = (uint64_t)(uintptr_t)g_req;
    desc[0].len = 16;
    desc[0].flags = kDescNext;
    desc[0].next = 1;

    desc[1].addr = (uint64_t)(uintptr_t)g_bounce;
    desc[1].len = bytes;
    desc[1].flags = kDescNext | (uint16_t)(is_write ? 0 : kDescWrite);
    desc[1].next = 2;

    desc[2].addr = (uint64_t)(uintptr_t)&g_status;
    desc[2].len = 1;
    desc[2].flags = kDescWrite;
    desc[2].next = 0;

    uint16_t slot = avail_idx();
    avail_ring()[slot % qsize_] = 0;
    __asm__ volatile("mfence" ::: "memory");
    avail_idx() = (uint16_t)(slot + 1);
    hw::outw(io_ + kQueueNotify, 0);

    bool done = false;
    for (uint32_t spin = 0; spin < kSpin; ++spin) {
        __asm__ volatile("pause");
        if (used_idx_raw() != used_idx_) { done = true; break; }
    }
    if (!done) { fail("virtio request timeout"); return false; }
    used_idx_ = (uint16_t)(used_idx_ + 1);
    if (g_status != 0) { fail("virtio device returned an error"); return false; }

    if (!is_write) kstd::copy_bytes(buffer, g_bounce, bytes);
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool VirtioBlk::read(uint32_t lba, uint8_t count, void* buffer) {
    return transfer(lba, count, buffer, false);
}

bool VirtioBlk::write(uint32_t lba, uint8_t count, const void* buffer) {
    return transfer(lba, count, const_cast<void*>(buffer), true);
}

}  // namespace nova
