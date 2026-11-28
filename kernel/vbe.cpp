#include "vbe.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

namespace {

/* Bochs / QEMU "dispi" VBE interface: two ports, no BIOS calls at all.
 * Works on QEMU's standard VGA (and Bochs, VirtualBox, UTM's QEMU backend). */
constexpr uint16_t kDispiIndex = 0x1CE;
constexpr uint16_t kDispiData = 0x1CF;

constexpr uint16_t kIdxId = 0x0;
constexpr uint16_t kIdxXres = 0x1;
constexpr uint16_t kIdxYres = 0x2;
constexpr uint16_t kIdxBpp = 0x3;
constexpr uint16_t kIdxEnable = 0x4;
constexpr uint16_t kIdxBank = 0x5;
constexpr uint16_t kIdxVirtWidth = 0x6;
constexpr uint16_t kIdxVirtHeight = 0x7;
constexpr uint16_t kIdxXOffset = 0x8;
constexpr uint16_t kIdxYOffset = 0x9;

constexpr uint16_t kEnableDisabled = 0x00;   /* plain VGA text mode */
constexpr uint16_t kEnableLfb = 0x41;        /* enabled | linear framebuffer */

/* Our own mode id for "640x480x32 through dispi". */
constexpr uint16_t kModeDispi640x480x32 = 0x0F01;

VbeInfo g_info = {};
uint32_t g_lfb = 0;          /* PCI BAR0 of the VGA device */
uint32_t g_mem_kb = 0;

void dispi_write(uint16_t index, uint16_t value) {
    hw::outw(kDispiIndex, index);
    hw::outw(kDispiData, value);
}

uint16_t dispi_read(uint16_t index) {
    hw::outw(kDispiIndex, index);
    return hw::inw(kDispiData);
}

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                    ((uint32_t)fn << 8) | (off & 0xFC);
    hw::outl(0xCF8, addr);
    return hw::inl(0xCFC);
}

void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                    ((uint32_t)fn << 8) | (off & 0xFC);
    hw::outl(0xCF8, addr);
    hw::outl(0xCFC, v);
}

/* Find the first VGA-compatible PCI function and return its framebuffer BAR. */
bool find_vga(uint32_t* lfb, uint32_t* mem_kb) {
    for (uint8_t dev = 0; dev < 32; ++dev) {
        for (uint8_t fn = 0; fn < 8; ++fn) {
            uint32_t id = pci_read32(0, dev, fn, 0x00);
            if ((id & 0xFFFF) == 0xFFFF) continue;
            uint32_t cls = pci_read32(0, dev, fn, 0x08) >> 8;
            if ((cls & 0xFFFFFF) != 0x030000) continue;

            /* enable memory space + bus mastering */
            uint32_t cmd = pci_read32(0, dev, fn, 0x04);
            pci_write32(0, dev, fn, 0x04, cmd | 0x0006);

            uint32_t bar0 = pci_read32(0, dev, fn, 0x10) & 0xFFFFFFF0u;
            if (!bar0) continue;
            *lfb = bar0;
            /* size probe: write all ones and read back */
            pci_write32(0, dev, fn, 0x10, 0xFFFFFFFF);
            uint32_t mask = pci_read32(0, dev, fn, 0x10) & 0xFFFFFFF0u;
            pci_write32(0, dev, fn, 0x10, bar0);
            uint32_t size = (~mask) + 1;
            *mem_kb = size / 1024;
            return true;
        }
    }
    return false;
}

}  // namespace

bool vbe_init() {
    g_info = VbeInfo();
    if (!find_vga(&g_lfb, &g_mem_kb)) return false;

    uint16_t id = dispi_read(kIdxId);
    /* Bochs reports 0xB0C0..0xB0C5, QEMU 0xB0C0+, some clones use other ids */
    if ((id & 0xFFF0) != 0xB0C0 && id != 0x1234 && id != 0x1111) return false;

    g_info.available = true;
    g_info.version = 0x0300;                 /* report as VBE 3.0 */
    g_info.video_mem_kb = g_mem_kb;
    const char* v = "Bochs/QEMU";
    for (int i = 0; v[i]; ++i) g_info.vendor[i] = v[i];
    const char* pr = "dispi VBE (PCI)";
    for (int i = 0; pr[i]; ++i) g_info.product[i] = pr[i];
    g_info.mode_count = 1;
    g_info.mode = kModeDispi640x480x32;

    VbeModeInfo& mi = g_info.mode_info;
    mi.attributes = 0x0081;
    mi.width = 640;
    mi.height = 480;
    mi.bpp = 32;
    mi.pitch = 640 * 4;
    mi.red_mask = 8;
    mi.red_pos = 16;
    mi.green_mask = 8;
    mi.green_pos = 8;
    mi.blue_mask = 8;
    mi.blue_pos = 0;
    mi.fb_phys = g_lfb;
    return true;
}

bool vbe_set_mode(uint16_t mode) {
    if (!g_info.available) return false;

    if (mode == 0x03) {                      /* back to VGA text */
        dispi_write(kIdxEnable, kEnableDisabled);
        return true;
    }
    if (mode != kModeDispi640x480x32) return false;

    dispi_write(kIdxEnable, kEnableDisabled);
    dispi_write(kIdxXres, 640);
    dispi_write(kIdxYres, 480);
    dispi_write(kIdxBpp, 32);
    dispi_write(kIdxVirtWidth, 640);
    dispi_write(kIdxVirtHeight, 480);
    dispi_write(kIdxXOffset, 0);
    dispi_write(kIdxYOffset, 0);
    dispi_write(kIdxBank, 0);
    dispi_write(kIdxEnable, kEnableLfb);
    return dispi_read(kIdxEnable) == kEnableLfb;
}

const VbeInfo& vbe_info() { return g_info; }
uint16_t vbe_mode_id() { return g_info.mode; }

}  // namespace nova
