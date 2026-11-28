/* Minimal freestanding types and port I/O helpers. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

namespace hw {

inline void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" ::"a"(value), "Nd"(port));
}

inline uint8_t inb(uint16_t port) {
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

inline void outw(uint16_t port, uint16_t value) {
    asm volatile("outw %0, %1" ::"a"(value), "Nd"(port));
}

inline uint16_t inw(uint16_t port) {
    uint16_t v;
    asm volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

inline void io_wait() { outb(0x80, 0); }
inline void cpu_halt() { asm volatile("hlt"); }
inline void interrupts_on() { asm volatile("sti"); }
inline void interrupts_off() { asm volatile("cli"); }

inline void outl(uint16_t port, uint32_t value) {
    asm volatile("outl %0, %1" ::"a"(value), "Nd"(port));
}

inline uint32_t inl(uint16_t port) {
    uint32_t v;
    asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

inline uint64_t rdtsc() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

inline void cpuid(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

/* Reboot through the 8042 keyboard controller, falling back to a triple fault. */
inline void machine_reboot() {
    while (inb(0x64) & 0x02) {}
    outb(0x64, 0xFE);
    for (volatile int i = 0; i < 100000; ++i) {}
    struct __attribute__((packed)) { uint16_t limit; uint32_t base; } null_idt = {0, 0};
    asm volatile("lidt %0" ::"m"(null_idt));
    asm volatile("int3");
}

/* Bochs/QEMU-style ACPI-less power off. */
inline void machine_shutdown() {
    outw(0x604, 0x2000);   /* QEMU: ACPI PM1a control */
    outw(0xB004, 0x2000);  /* Bochs */
    for (;;) {
        interrupts_off();
        cpu_halt();
    }
}

}  // namespace hw
