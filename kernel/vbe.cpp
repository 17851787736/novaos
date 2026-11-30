#include "vbe.hpp"
#include "hw.hpp"
#include "kstd.hpp"
#include "font8x16.hpp"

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

/* The BIOS stub in vbe.S runs int 10h from protected mode.  Going back to
 * text mode through it is the only reliable path on QEMU: hand-programming
 * the CRTC after a Bochs-VBE mode leaves the legacy window dead, and 800x600
 * is worse than 640x480. */
extern "C" void vbe_bios_int10();  /* kernel/vbe.S - not linked yet */
constexpr uint32_t kBiosRegs = 0x4600;

[[maybe_unused]] void bios_int10(uint16_t ax, uint16_t bx, uint16_t cx) {
    volatile uint32_t* r = reinterpret_cast<volatile uint32_t*>(kBiosRegs);
    r[0] = ax;  r[1] = bx;  r[2] = cx;  r[3] = 0;
    r[4] = 0;   r[5] = 0;
    *(reinterpret_cast<volatile uint16_t*>(kBiosRegs + 0x18)) = 0;  /* es */
    *(reinterpret_cast<volatile uint16_t*>(kBiosRegs + 0x1A)) = 0;  /* ds */
    vbe_bios_int10();
}
constexpr uint16_t kEnableLfb = 0x41;        /* enabled | linear framebuffer */

/* Our own mode ids: 0x0F01 was 640x480x32, 0x0F02 is the new 800x600x32. */
constexpr uint16_t kModeDispi640x480x32 = 0x0F01;
constexpr uint16_t kModeDispi800x600x32 = 0x0F02;

VbeInfo g_info = {};
bool g_preswitched = false;   /* generic dispi probe already set the mode */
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
    /* Bochs reports 0xB0C0..0xB0C5, QEMU 0xB0C0+, some clones use other ids.
     * If the id is odd, don't give up straight away: write the 800x600x32
     * mode through the same two ports and see whether the enable byte
     * (0x41 = on + linear framebuffer) actually sticks.  A card without the
     * interface ignores the writes / reads back 0, which is harmless. */
    bool id_ok = ((id & 0xFFF0) == 0xB0C0 || id == 0x1234 || id == 0x1111);
    if (!id_ok) {
        dispi_write(kIdxEnable, kEnableDisabled);
        dispi_write(kIdxXres, 800);
        dispi_write(kIdxYres, 600);
        dispi_write(kIdxBpp, 32);
        dispi_write(kIdxVirtWidth, 800);
        dispi_write(kIdxVirtHeight, 600);
        dispi_write(kIdxEnable, kEnableLfb);
        if (dispi_read(kIdxEnable) != kEnableLfb) {
            dispi_write(kIdxEnable, kEnableDisabled);
            return false;
        }
        g_preswitched = true;          /* already in 800x600x32 */
    }

    g_info.available = true;
    g_info.version = 0x0300;                 /* report as VBE 3.0 */
    g_info.video_mem_kb = g_mem_kb;
    const char* v = "Bochs/QEMU";
    for (int i = 0; v[i]; ++i) g_info.vendor[i] = v[i];
    const char* pr = "dispi VBE (PCI)";
    for (int i = 0; pr[i]; ++i) g_info.product[i] = pr[i];
    g_info.mode_count = 2;
    g_info.mode = kModeDispi800x600x32;

    VbeModeInfo& mi = g_info.mode_info;
    mi.attributes = 0x0081;
    mi.width = 800;
    mi.height = 600;
    mi.bpp = 32;
    mi.pitch = 800 * 4;
    mi.red_mask = 8;
    mi.red_pos = 16;
    mi.green_mask = 8;
    mi.green_pos = 8;
    mi.blue_mask = 8;
    mi.blue_pos = 0;
    mi.fb_phys = g_lfb;
    return true;
}


/* Full restore of the legacy 80x25 text mode.  Just clearing the dispi
 * "linear framebuffer" bit is not enough: the VGA plane/CRTC state stays in
 * whatever the VBE mode left behind, so 0xB8000 becomes unreadable (reads
 * come back 0xFFFF and the screen keeps the stale bitmap).  Re-program the
 * five standard groups instead. */
namespace {

void crtc(uint8_t i, uint8_t v) { hw::outb(0x3D4, i); hw::outb(0x3D5, v); }
void seq(uint8_t i, uint8_t v)  { hw::outb(0x3C4, i); hw::outb(0x3C5, v); }
void gfxr(uint8_t i, uint8_t v) { hw::outb(0x3CE, i); hw::outb(0x3CF, v); }
void attr(uint8_t i, uint8_t v) { (void)hw::inb(0x3DA); hw::outb(0x3C0, i); hw::outb(0x3C0, v); }

/* The VBE mode switch also leaves the character generator (plane 2) in
 * whatever the graphics mode last put there, which renders every cell as a
 * stripe.  Re-upload the 8x16 ASCII font. */
/* Standard 16-colour DAC ramp.  Leaving the DAC to whatever VBE/BIOS last
 * loaded is what turned a "restored" text screen into a blue-striped mess. */
void vga_dac_standard() {
    static const uint8_t kDac[16][3] = {
        {0x00, 0x00, 0x00}, {0x00, 0x00, 0x2A}, {0x00, 0x2A, 0x00}, {0x00, 0x2A, 0x2A},
        {0x2A, 0x00, 0x00}, {0x2A, 0x00, 0x2A}, {0x2A, 0x15, 0x00}, {0x2A, 0x2A, 0x2A},
        {0x15, 0x15, 0x15}, {0x15, 0x15, 0x3F}, {0x15, 0x3F, 0x15}, {0x15, 0x3F, 0x3F},
        {0x3F, 0x15, 0x15}, {0x3F, 0x15, 0x3F}, {0x3F, 0x3F, 0x15}, {0x3F, 0x3F, 0x3F},
    };
    hw::outb(0x3C8, 0x00);
    for (uint8_t i = 0; i < 16; ++i) {
        hw::outb(0x3C9, kDac[i][0]);
        hw::outb(0x3C9, kDac[i][1]);
        hw::outb(0x3C9, kDac[i][2]);
    }
}

void vga_font_reload() {
    seq(0x00, 0x01);            /* reset */
    seq(0x04, 0x06);            /* extended memory, font writes need plane 2 */
    seq(0x02, 0x04);            /* map mask: plane 2 only */
    gfxr(0x04, 0x02);           /* read plane select: plane 2 */
    gfxr(0x05, 0x00);           /* shift/rotate off */
    gfxr(0x06, 0x00);           /* A0000 window, no odd/even */

    volatile uint8_t* dst = reinterpret_cast<uint8_t*>(0xA0000);
    for (unsigned c = 0; c < 256; ++c) {
        for (unsigned row = 0; row < 32; ++row) {
            uint8_t bits = 0;
            if (c >= 32 && c < 128 && row < 16)
                bits = kFont8x16[c - 32][row];
            dst[c * 32 + row] = bits;
        }
    }

    seq(0x02, 0x03);            /* planes 0/1: text + attribute */
    gfxr(0x04, 0x00);
    gfxr(0x05, 0x10);
    gfxr(0x06, 0x0E);
    seq(0x04, 0x02);
    seq(0x00, 0x03);
}

void vga_text_mode() {
    /* sequencer: synchronous reset, 8-dot chars, plane mask, memory mode */
    seq(0x00, 0x01);
    seq(0x01, 0x00);
    seq(0x02, 0x03);
    seq(0x03, 0x00);
    seq(0x04, 0x02);

    /* unlock CRTC (CR11 bit 7), then the classic mode-3 timing set */
    crtc(0x11, 0x0E);
    crtc(0x00, 0x5F); crtc(0x01, 0x4F); crtc(0x02, 0x50); crtc(0x03, 0x82);
    crtc(0x04, 0x55); crtc(0x05, 0x81); crtc(0x06, 0xBF); crtc(0x07, 0x1F);
    crtc(0x08, 0x00); crtc(0x09, 0x4F); crtc(0x0A, 0x0D); crtc(0x0B, 0x0E);
    crtc(0x0C, 0x00); crtc(0x0D, 0x00); crtc(0x0E, 0x00); crtc(0x0F, 0x00);
    crtc(0x10, 0x9C); crtc(0x11, 0x8E); crtc(0x12, 0x8F); crtc(0x13, 0x28);
    crtc(0x14, 0x1F); crtc(0x15, 0x96); crtc(0x16, 0xB9); crtc(0x17, 0xA3);

    /* graphics controller: text mode, B8000 window, odd/even */
    gfxr(0x00, 0x00); gfxr(0x01, 0x00); gfxr(0x02, 0x00); gfxr(0x03, 0x00);
    gfxr(0x04, 0x00); gfxr(0x05, 0x10); gfxr(0x06, 0x0E); gfxr(0x08, 0xFF);

    /* attribute controller: standard palette + video on */
    /* standard EGA palette, in 6-bit DAC values (plain 0..15 would come out
     * half-bright, which made the restored console look washed out) */
    static const uint8_t kPal[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
                                     0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F};
    for (uint8_t i = 0; i < 16; ++i) attr(i, i);
    vga_dac_standard();
    attr(0x10, 0x0C);
    attr(0x11, 0x00);
    attr(0x12, 0x0F);
    attr(0x13, 0x08);
    attr(0x20, 0x00);

    seq(0x00, 0x03);          /* release the reset */
    vga_font_reload();
}
}  // namespace

bool vbe_set_mode(uint16_t mode) {
    if (!g_info.available) return false;

    if (mode == 0x03) {                      /* back to VGA text */
        dispi_write(kIdxEnable, kEnableDisabled);
        vga_text_mode();                     /* CRTC + font + palette restore */
        return true;
    }
    uint16_t w = 0, h = 0;
    if (mode == kModeDispi640x480x32) { w = 640; h = 480; }
    else if (mode == kModeDispi800x600x32) { w = 800; h = 600; }
    else return false;

    dispi_write(kIdxEnable, kEnableDisabled);
    dispi_write(kIdxXres, w);
    dispi_write(kIdxYres, h);
    dispi_write(kIdxBpp, 32);
    dispi_write(kIdxVirtWidth, w);
    dispi_write(kIdxVirtHeight, h);
    dispi_write(kIdxXOffset, 0);
    dispi_write(kIdxYOffset, 0);
    dispi_write(kIdxBank, 0);
    dispi_write(kIdxEnable, kEnableLfb);
    return dispi_read(kIdxEnable) == kEnableLfb;
}

uint32_t bios_int15_e801(uint32_t* low_kb, uint32_t* ext_kb) {
    volatile uint16_t* w = reinterpret_cast<volatile uint16_t*>(kBiosRegs);
    w[0] = 0xE801;              /* AX = function */
    w[2] = 0; w[4] = 0; w[6] = 0;
    *(volatile uint16_t*)(kBiosRegs + 0x18) = 0;   /* es */
    *(volatile uint16_t*)(kBiosRegs + 0x1A) = 0;   /* ds */
    *(volatile uint8_t*)(kBiosRegs + 0x30) = 0x15; /* vector */
    vbe_bios_int10();
    uint32_t ax = *(volatile uint16_t*)(kBiosRegs + 0x1C);
    uint32_t bx = *(volatile uint16_t*)(kBiosRegs + 0x1E);
    uint32_t cx = *(volatile uint16_t*)(kBiosRegs + 0x20);
    if (ax & 0xFF00) return ax;
    if (low_kb) *low_kb = bx;                       /* KB between 1 and 16 MiB */
    if (ext_kb) *ext_kb = bx + cx * 64;             /* CX counts 64 KiB blocks */
    return ax;
}

const VbeInfo& vbe_info() { return g_info; }
uint16_t vbe_mode_id() { return g_info.mode; }

}  // namespace nova
