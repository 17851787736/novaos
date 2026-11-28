#include "floppy.hpp"
#include "sector.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Floppy floppy;

namespace {

constexpr uint16_t kBase = 0x3F0;
constexpr uint16_t kDOR = kBase + 2;
constexpr uint16_t kMSR = kBase + 4;
constexpr uint16_t kFIFO = kBase + 5;
constexpr uint16_t kCCR = kBase + 7;

/* DMA bounce area: must not cross a 64 KiB boundary, so it is pinned at 0x80000 */
constexpr uint32_t kDmaPhys = 0x00080000;
constexpr uint32_t kDmaBytes = 0x2400;          /* 18 sectors */

constexpr uint32_t kSpin = 400000;

const char* st0_text(uint8_t st0) {
    if ((st0 & 0xC0) == 0x00) return "normal";
    switch (st0 & 0xC0) {
        case 0x40: return "abnormal (bad cylinder)";
        case 0x80: return "invalid command";
        case 0xC0: return "drive not ready";
    }
    return "unknown";
}

}  // namespace

void Floppy::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
    ready_ = false;
}

bool Floppy::wait_rqm(bool to_cpu, uint32_t spin) {
    for (uint32_t i = 0; i < spin; ++i) {
        uint8_t msr = hw::inb(kMSR);
        if ((msr & 0x80) && (((msr & 0x40) != 0) == to_cpu)) return true;
    }
    return false;
}

bool Floppy::send(uint8_t value) {
    if (!wait_rqm(false, kSpin)) return false;
    hw::outb(kFIFO, value);
    return true;
}

uint8_t Floppy::recv() {
    if (!wait_rqm(true, kSpin)) return 0xFF;
    return hw::inb(kFIFO);
}

void Floppy::dma_setup(uint32_t phys, uint32_t bytes) {
    hw::outb(0x0A, 0x06);                 /* mask channel 2 */
    hw::outb(0x0C, 0x00);                 /* flip-flop reset */
    hw::outb(0x04, (uint8_t)(phys & 0xFF));
    hw::outb(0x04, (uint8_t)((phys >> 8) & 0xFF));
    hw::outb(0x81, (uint8_t)((phys >> 16) & 0xFF));
    hw::outb(0x05, (uint8_t)((bytes - 1) & 0xFF));
    hw::outb(0x05, (uint8_t)(((bytes - 1) >> 8) & 0xFF));
    hw::outb(0x0B, 0x46);                 /* single mode, read, channel 2 */
    hw::outb(0x0A, 0x02);                 /* unmask channel 2 */
}

bool Floppy::init() {
    ready_ = false;
    kstd::copy(error_, "ok", sizeof(error_));

    /* reset the controller and wait for it to come back */
    hw::outb(kDOR, 0x00);
    for (volatile int i = 0; i < 1000; ++i) {}
    hw::outb(kDOR, 0x0C);                 /* reset released, DMA off, drive A */
    for (uint32_t i = 0; i < kSpin; ++i) {
        if (hw::inb(kMSR) & 0x80) break;
    }

    /* four SENSE INTERRUPT polls clear the reset condition */
    for (int i = 0; i < 4; ++i) {
        if (!send(0x08)) { fail("reset: no RQM"); return false; }
        uint8_t st0 = recv();
        recv();                            /* PCN */
        if ((st0 & 0xC0) == 0x80) break;   /* invalid command: nothing pending */
    }

    hw::outb(kCCR, 0x00);                 /* 500 kbit/s */

    /* SPECIFY: step rate 6 ms, head unload 240 ms, head load 16 ms, DMA */
    if (!send(0x03)) { fail("specify: no RQM"); return false; }
    send(0xDF);
    send(0x02);

    /* Recalibrate to track 0.  SEEK/RECALIBRATE complete with an interrupt,
     * not with a result phase, so the status comes back through
     * SENSE INTERRUPT. */
    if (!send(0x07)) { fail("recalibrate: no RQM"); return false; }
    send(0x00);
    if (!send(0x08)) { fail("sense interrupt: no RQM"); return false; }
    if (!wait_rqm(true, kSpin)) { fail("no drive attached"); return false; }
    uint8_t st0 = recv();
    uint8_t pcn = recv();
    if ((st0 & 0xC0) != 0x00 || !(st0 & 0x20) || pcn != 0x00) {
        char h1[3], h2[3];
        kstd::copy(error_, "recal st0=", sizeof(error_));
        kstd::append_str(error_, kstd::hex_byte_buf(st0, h1), sizeof(error_));
        kstd::append_str(error_, " pcn=", sizeof(error_));
        kstd::append_str(error_, kstd::hex_byte_buf(pcn, h2), sizeof(error_));
        ready_ = false;
        return false;
    }

    /* turn the motor on and enable DMA in the DOR */
    hw::outb(kDOR, 0x1C);

    ready_ = true;
    return true;
}

bool Floppy::read(uint32_t lba, uint8_t count, void* buffer) {
    if (!ready_) { fail("floppy not ready"); return false; }
    if (count == 0 || count > 18) { fail("bad sector count"); return false; }

    const unsigned spt = 18, heads = 2;
    unsigned cyl = (unsigned)(lba / (spt * heads));
    unsigned head = (unsigned)((lba / spt) % heads);
    unsigned sector = (unsigned)(lba % spt) + 1;
    if (cyl >= 80) { fail("lba beyond disk"); return false; }

    uint32_t bytes = (uint32_t)count * 512;
    if (bytes > kDmaBytes) { fail("dma window overflow"); return false; }
    dma_setup(kDmaPhys, bytes);

    /* READ DATA: MT | MFM, 8 sectors per track of 512 bytes */
    if (!send(0xE6)) { fail("read: no RQM"); return false; }
    send((uint8_t)((head << 2) | 0));     /* drive 0, head */
    send((uint8_t)cyl);
    send((uint8_t)head);
    send((uint8_t)sector);
    send(0x02);                           /* 512 bytes per sector */
    send((uint8_t)(sector + count - 1 > spt ? spt : sector + count - 1));  /* EOT */
    send(0x1B);                           /* gap length */
    send(0xFF);                           /* data length (unused for N=2) */

    /* wait for the result phase */
    bool completed = false;
    for (uint32_t i = 0; i < 4000000; ++i) {
        uint8_t msr = hw::inb(kMSR);
        if ((msr & 0xC0) == 0xC0) { completed = true; break; }
    }
    if (!completed) { fail("read timeout"); hw::outb(0x0A, 0x06); return false; }

    uint8_t st0 = recv();
    uint8_t st1 = recv();
    uint8_t st2 = recv();
    recv();                               /* C */
    recv();                               /* H */
    recv();                               /* R */
    recv();                               /* N */

    hw::outb(0x0A, 0x06);                 /* mask DMA channel again */

    if ((st0 & 0xC0) != 0x00 || (st1 & 0x01) || (st1 & 0x20) || (st2 & 0x20)) {
        kstd::copy(error_, "read failed: ", sizeof(error_));
        kstd::append_str(error_, st0_text(st0), sizeof(error_));
        return false;
    }

    kstd::copy_bytes(buffer, (const void*)kDmaPhys, bytes);
    return true;
}

namespace {
bool floppy_read_adapter(uint32_t lba, uint8_t count, void* buffer) {
    return floppy.read(lba, count, buffer);
}
}  // namespace

const SectorDevice floppySectors = {floppy_read_adapter, "floppy", 2880};

}  // namespace nova
