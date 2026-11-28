#pragma once
#include <stdint.h>

namespace nova {

class Console;

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value);

struct PciDev {
    uint8_t bus = 0, dev = 0, fn = 0;
    uint16_t vendor = 0, device = 0;
    uint32_t bar[6] = {};
};

/* First function whose class code matches (pass 0xFFFFFF to match any). */
bool pci_find_class(uint32_t cls, PciDev* out);
/* Enable I/O + memory space + bus mastering. */
void pci_enable_io_mem(uint8_t bus, uint8_t dev, uint8_t fn);

/* One line per PCI function: "0:03.0 8086:1237 cl=060100".  Used to find out
 * what hardware a VM actually gives us (UTM/VirtualBox/real box differ). */
void pci_dump(Console& con, uint8_t max_lines = 12);

}  // namespace nova
