#include "ahci.hpp"
#include "pci.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Ahci ahci;

namespace {

constexpr uint32_t kPortBase = 0x100;
constexpr uint32_t kPortStride = 0x80;

/* Port registers, relative to the port base. */
constexpr uint32_t kPxCLB = 0x00;
constexpr uint32_t kPxFB = 0x08;
constexpr uint32_t kPxIS = 0x10;
constexpr uint32_t kPxIE = 0x14;
constexpr uint32_t kPxCMD = 0x18;
constexpr uint32_t kPxTFD = 0x20;
constexpr uint32_t kPxSIG = 0x24;
constexpr uint32_t kPxSSTS = 0x28;
constexpr uint32_t kPxSERR = 0x30;
constexpr uint32_t kPxCI = 0x38;

constexpr uint32_t kCmdSt = 0x0001;
constexpr uint32_t kCmdFre = 0x0010;
constexpr uint32_t kCmdCr = 0x8000;
constexpr uint32_t kCmdFr = 0x4000;

constexpr uint32_t kSpin = 8000000;

alignas(1024) uint8_t g_cmd_list[1024];    /* 32 command headers */
alignas(256) uint8_t g_fis[256];           /* received FIS */
alignas(512) uint8_t g_cmd_tbl[1024];      /* one command table + PRDT */
alignas(512) uint8_t g_bounce[65536];      /* DMA buffer */

inline uint32_t rd(uint32_t addr) { return *reinterpret_cast<volatile uint32_t*>(addr); }
inline void wr(uint32_t addr, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(addr) = v; }

}  // namespace

void Ahci::fail(const char* what) {
    kstd::copy(error_, what, sizeof(error_));
}

bool Ahci::init() {
    PciDev d;
    if (!pci_find_class(0x010601, &d)) { fail("no AHCI controller"); return false; }
    uint32_t bar5 = d.bar[5] & 0xFFFFFFF0u;
    if (!bar5) { fail("AHCI BAR5 missing"); return false; }
    pci_enable_io_mem(d.bus, d.dev, d.fn);
    abar_ = bar5;

    /* Global: enable AHCI mode. */
    wr(abar_ + 0x04, rd(abar_ + 0x04) | 0x80000000u);

    uint32_t pi = rd(abar_ + 0x0C);
    if (!pi) { fail("AHCI reports no ports"); return false; }

    for (uint8_t p = 0; p < 32; ++p) {
        if (!(pi & (1u << p))) continue;
        uint32_t pb = abar_ + kPortBase + p * kPortStride;
        uint32_t ssts = rd(pb + kPxSSTS);
        if ((ssts & 0x0F) != 0x03) continue;            /* no device attached */
        if (rd(pb + kPxSIG) != 0x00000101u) continue;   /* not a plain SATA disk */

        /* Stop the port before reprogramming its lists. */
        uint32_t cmd = rd(pb + kPxCMD);
        cmd &= ~(kCmdSt | kCmdFre);
        wr(pb + kPxCMD, cmd);
        for (uint32_t i = 0; i < kSpin; ++i) {
            cmd = rd(pb + kPxCMD);
            if (!(cmd & (kCmdCr | kCmdFr))) break;
        }

        wr(pb + kPxCLB, (uint32_t)(uintptr_t)g_cmd_list);
        wr(pb + kPxFB, (uint32_t)(uintptr_t)g_fis);
        wr(pb + kPxIE, 0);
        wr(pb + kPxSERR, 0xFFFFFFFFu);
        wr(pb + kPxIS, 0xFFFFFFFFu);
        cmd = rd(pb + kPxCMD) | kCmdSt | kCmdFre | 0x0002;   /* ST | FRE | POD */
        wr(pb + kPxCMD, cmd);

        port_ = p;
        kstd::copy(error_, "ok", sizeof(error_));
        return true;
    }
    fail("no SATA disk on any AHCI port");
    return false;
}

bool Ahci::transfer(uint32_t lba, uint8_t count, void* buffer, bool is_write) {
    if (port_ == 0xFF) { fail("no AHCI port"); return false; }
    if (count == 0 || count > 128) { fail("bad sector count"); return false; }
    uint32_t pb = abar_ + kPortBase + port_ * kPortStride;

    /* Command header 0. */
    uint32_t* hdr = reinterpret_cast<uint32_t*>(g_cmd_list);
    for (int i = 0; i < 8; ++i) hdr[i] = 0;
    hdr[0] = 5u | (1u << 16);          /* CFL = 5 (20-byte FIS), PRDTL = 1 */
    if (is_write) hdr[0] |= (1u << 6);
    hdr[2] = (uint32_t)(uintptr_t)g_cmd_tbl;

    uint8_t* fis = g_cmd_tbl;           /* CFIS at offset 0, 64 bytes */
    for (int i = 0; i < 64; ++i) fis[i] = 0;
    fis[0] = 0x27;                      /* H2D register FIS */
    fis[1] = 0x80;                      /* C: update command register */
    fis[2] = (uint8_t)(is_write ? 0x35 : 0x25);   /* WRITE/READ DMA EXT */
    fis[4] = (uint8_t)(lba & 0xFF);
    fis[5] = (uint8_t)((lba >> 8) & 0xFF);
    fis[6] = (uint8_t)((lba >> 16) & 0xFF);
    fis[7] = 0x40;                      /* LBA mode */
    fis[8] = (uint8_t)((lba >> 24) & 0xFF);
    fis[9] = (uint8_t)((lba >> 32) & 0xFF);
    fis[10] = (uint8_t)((lba >> 40) & 0xFF);
    fis[12] = count;
    fis[13] = 0;

    /* PRDT entry 0 at offset 0x80: bounce buffer. */
    uint32_t* prdt = reinterpret_cast<uint32_t*>(g_cmd_tbl + 0x80);
    uint32_t bytes = (uint32_t)count * 512u;
    prdt[0] = (uint32_t)(uintptr_t)g_bounce;
    prdt[1] = 0;
    prdt[2] = 0;
    prdt[3] = (bytes - 1u) | 0x80000000u;     /* I: interrupt on completion */

    if (is_write) kstd::copy_bytes(g_bounce, buffer, (size_t)bytes);

    wr(pb + kPxIS, 0xFFFFFFFFu);
    wr(pb + kPxSERR, 0xFFFFFFFFu);
    wr(pb + kPxCI, 1u);                 /* start command slot 0 */

    bool done = false;
    for (uint32_t spin = 0; spin < kSpin; ++spin) {
        uint32_t ci = rd(pb + kPxCI);
        uint32_t tfd = rd(pb + kPxTFD);
        if (tfd & 0x01) { fail("AHCI task file error"); return false; }
        if (!(ci & 1u)) { done = true; break; }
    }
    if (!done) { fail("AHCI command timeout"); return false; }

    if (!is_write) {
        kstd::copy_bytes(buffer, g_bounce, (size_t)bytes);
    }
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool Ahci::read(uint32_t lba, uint8_t count, void* buffer) {
    return transfer(lba, count, buffer, false);
}

bool Ahci::write(uint32_t lba, uint8_t count, const void* buffer) {
    return transfer(lba, count, const_cast<void*>(buffer), true);
}

}  // namespace nova
