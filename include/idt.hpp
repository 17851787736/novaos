#pragma once
#include <stdint.h>

namespace nova {

/* Exactly matches the stack layout built by isr_common in irq.S. */
struct InterruptFrame {
    uint32_t edi, esi, ebp, esp_dummy, ebx, edx, ecx, eax;
    uint32_t gs, fs, es, ds;
    uint32_t vector, error, eip, cs, eflags;
};

void idt_init();
uint32_t uptime_ticks();

}  // namespace nova

extern "C" void irq_dispatch(nova::InterruptFrame* frame);
