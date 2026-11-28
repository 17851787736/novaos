#include "pci.hpp"
#include "hw.hpp"
#include "console.hpp"

namespace nova {

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                    ((uint32_t)fn << 8) | (off & 0xFC);
    hw::outl(0xCF8, addr);
    return hw::inl(0xCFC);
}

void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value) {
    uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                    ((uint32_t)fn << 8) | (off & 0xFC);
    hw::outl(0xCF8, addr);
    hw::outl(0xCFC, value);
}

void pci_dump(Console& con, uint8_t max_lines) {
    uint8_t printed = 0;
    for (uint8_t dev = 0; dev < 32 && printed < max_lines; ++dev) {
        for (uint8_t fn = 0; fn < 8 && printed < max_lines; ++fn) {
            uint32_t id = pci_read32(0, dev, fn, 0x00);
            uint16_t vendor = (uint16_t)(id & 0xFFFF);
            if (vendor == 0xFFFF) continue;
            uint32_t cls = pci_read32(0, dev, fn, 0x08);
            ++printed;
            con << " pci " << (int)dev << ":" << (int)fn << " ";
            con.write_hex(vendor);
            con << ":";
            con.write_hex((id >> 16) & 0xFFFF);
            con << " cl=";
            con.write_hex((cls >> 8) & 0xFFFFFF);
            if (fn == 0 && (pci_read32(0, dev, 0, 0x0C) >> 16 & 0x80)) con << " mf";
            con << "\n";
        }
    }
}

}  // namespace nova
