#include "idt.hpp"
#include "console.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

namespace {

struct __attribute__((packed)) IdtEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t offset_high;
};

struct __attribute__((packed)) IdtPointer {
    uint16_t limit;
    uint32_t base;
};

IdtEntry g_idt[48];
IdtPointer g_idt_ptr;
extern "C" void* isr_stub_table[];

const char* const kExceptionNames[32] = {
    "#DE divide error",        "#DB debug",              "NMI",                     "#BP breakpoint",
    "#OF overflow",            "#BR bound range",        "#UD invalid opcode",      "#NM device not available",
    "#DF double fault",        "coprocessor segment",    "#TS invalid TSS",          "#NP segment not present",
    "#SS stack fault",        "#GP general protection",  "#PF page fault",           "reserved",
    "#MF x87 float error",     "#AC alignment check",    "#MC machine check",        "#XM SIMD float error",
    "#VE virtualization",      "#CP control protection", "reserved",                 "reserved",
    "reserved",                "reserved",               "reserved",                 "reserved",
    "reserved",                "reserved",               "#SX security",             "reserved",
};

void pic_remap() {
    hw::outb(0x20, 0x11); hw::io_wait();
    hw::outb(0xA0, 0x11); hw::io_wait();
    hw::outb(0x21, 0x20); hw::io_wait();   /* master IRQ0 -> vector 32 */
    hw::outb(0xA1, 0x28); hw::io_wait();   /* slave  IRQ0 -> vector 40 */
    hw::outb(0x21, 0x04); hw::io_wait();
    hw::outb(0xA1, 0x02); hw::io_wait();
    hw::outb(0x21, 0x01); hw::io_wait();
    hw::outb(0xA1, 0x01); hw::io_wait();
    hw::outb(0x21, 0xF8);  /* IRQ0 timer, IRQ1 keyboard, IRQ2 cascade unmasked */
    hw::outb(0xA1, 0xEF);  /* slave: only IRQ12 (PS/2 mouse) unmasked */
}

void pit_init_100hz() {
    uint16_t divisor = 11932;   /* 1193182 Hz / 100 */
    hw::outb(0x43, 0x36);       /* channel 0, lo/hi byte, mode 3 */
    hw::outb(0x40, (uint8_t)(divisor & 0xFF));
    hw::outb(0x40, (uint8_t)(divisor >> 8));
}

void exception_panic(InterruptFrame* f) {
    con.set_color(Console::LightRed);
    con << "\n*** KERNEL PANIC ***\n";
    con.set_color(Console::LightGray);
    con << "  exception : " << kExceptionNames[f->vector < 32 ? f->vector : 31] << "\n";
    con << "  vector    : 0x"; con.write_hex(f->vector);
    con << "   error: 0x"; con.write_hex(f->error);
    con << "\n  eip       : 0x"; con.write_hex(f->eip);
    con << "   cs: 0x"; con.write_hex(f->cs);
    con << "   eflags: 0x"; con.write_hex(f->eflags);
    con << "\n  eax=0x"; con.write_hex(f->eax);
    con << "  ebx=0x"; con.write_hex(f->ebx);
    con << "  ecx=0x"; con.write_hex(f->ecx);
    con << "  edx=0x"; con.write_hex(f->edx);
    con << "\n  System halted. Press the reset button (or restart the VM).\n";
    for (;;) {
        hw::interrupts_off();
        hw::cpu_halt();
    }
}

}  // namespace

uint32_t g_ticks = 0;
uint32_t uptime_ticks() { return g_ticks; }

void idt_init() {
    pic_remap();
    pit_init_100hz();

    for (uint32_t i = 0; i < 48; ++i) {
        uint32_t addr = (uint32_t)isr_stub_table[i];
        g_idt[i].offset_low = (uint16_t)(addr & 0xFFFF);
        g_idt[i].selector = 0x08;
        g_idt[i].zero = 0;
        g_idt[i].flags = 0x8E;    /* present, ring 0, 32-bit interrupt gate */
        g_idt[i].offset_high = (uint16_t)(addr >> 16);
    }
    g_idt_ptr.limit = (uint16_t)(sizeof(g_idt) - 1);
    g_idt_ptr.base = (uint32_t)&g_idt[0];
    asm volatile("lidt %0" ::"m"(g_idt_ptr));

    hw::interrupts_on();
}

}  // namespace nova

extern "C" void irq_dispatch(nova::InterruptFrame* f) {
    using namespace nova;
    if (f->vector >= 32 && f->vector < 48) {
        uint8_t irq = (uint8_t)(f->vector - 32);
        if (irq == 0) ++g_ticks;
        else if (irq == 1) kbd.on_irq();
        else if (irq == 12) mouse.on_irq();
        if (irq >= 8) hw::outb(0xA0, 0x20);
        hw::outb(0x20, 0x20);
        return;
    }
    exception_panic(f);
}
