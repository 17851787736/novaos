/* NovaOS kernel: console + interrupt plumbing + a small C++ shell. */
#include <stdint.h>
#include <stddef.h>

#include "console.hpp"
#include "hw.hpp"
#include "idt.hpp"
#include "keyboard.hpp"
#include "kstd.hpp"

namespace nova {

extern "C" uint8_t _kernel_end;

namespace {

/* ---------------------------------------------------------------- */
/* heap: a bump allocator over a static pool, enough for shell objects */
/* ---------------------------------------------------------------- */
constexpr unsigned kHeapSize = 64 * 1024;
alignas(16) uint8_t g_heap[kHeapSize];
unsigned g_heap_used = 0;

/* ---------------------------------------------------------------- */
/* command table                                                     */
/* ---------------------------------------------------------------- */
using CmdFn = void (*)(int argc, char** argv);

struct Command {
    const char* name;
    const char* usage;
    const char* desc;
    CmdFn fn;
};

void cmd_help(int, char**);
void cmd_clear(int, char**);
void cmd_echo(int argc, char** argv);
void cmd_ver(int, char**);
void cmd_uptime(int, char**);
void cmd_mem(int, char**);
void cmd_cpu(int, char**);
void cmd_dev(int, char**);
void cmd_date(int, char**);
void cmd_color(int argc, char** argv);
void cmd_history(int, char**);
void cmd_peek(int argc, char** argv);
void cmd_beep(int argc, char** argv);
void cmd_banner(int, char**);
void cmd_reboot(int, char**);
void cmd_poweroff(int, char**);
void cmd_fault(int, char**);

const Command kCommands[] = {
    {"help",     "help",              "list all commands",              cmd_help},
    {"clear",    "clear",             "clear the screen",               cmd_clear},
    {"echo",     "echo <text>",       "print the given text",           cmd_echo},
    {"ver",      "ver",               "kernel version and build info",   cmd_ver},
    {"uptime",   "uptime",            "ticks and seconds since boot",    cmd_uptime},
    {"mem",      "mem",               "kernel layout and heap usage",    cmd_mem},
    {"cpu",      "cpu",               "CPUID vendor and brand string",   cmd_cpu},
    {"dev",      "dev",               "devices this kernel drives",      cmd_dev},
    {"date",     "date",              "read the CMOS real-time clock",   cmd_date},
    {"color",    "color <0-15>",      "set the text color",              cmd_color},
    {"history",  "history",           "show the command history",        cmd_history},
    {"peek",     "peek <addr>",       "hex dump 64 bytes at an address", cmd_peek},
    {"beep",     "beep [ms]",         "PC speaker beep",                 cmd_beep},
    {"banner",   "banner",            "print the boot banner",           cmd_banner},
    {"reboot",   "reboot",            "reboot the machine",              cmd_reboot},
    {"poweroff", "poweroff",          "shut the machine down",           cmd_poweroff},
    {"fault",    "fault",             "trigger a divide-by-zero panic",   cmd_fault},
};
constexpr int kCommandCount = (int)(sizeof(kCommands) / sizeof(kCommands[0]));

/* ---------------------------------------------------------------- */
/* line editing with history                                         */
/* ---------------------------------------------------------------- */
constexpr unsigned kLineMax = 128;
constexpr unsigned kHistoryMax = 8;

char g_history[kHistoryMax][kLineMax];
unsigned g_history_count = 0;
unsigned g_history_next = 0;

void history_add(const char* line) {
    kstd::copy(g_history[g_history_next], line, kLineMax);
    g_history_next = (g_history_next + 1) % kHistoryMax;
    if (g_history_count < kHistoryMax) ++g_history_count;
}

const char* history_at(unsigned back) {  /* back = 0 is the newest */
    if (back >= g_history_count) return nullptr;
    unsigned idx = (g_history_next + kHistoryMax - 1 - back) % kHistoryMax;
    return g_history[idx];
}

void erase_chars(unsigned n) {
    for (unsigned i = 0; i < n; ++i) con << '\b';
}

int wait_key() {
    int k;
    while ((k = kbd.get()) == KeyNone) {
        asm volatile("sti; hlt");
    }
    return k;
}

/* Reads a line with echo. Returns false when the user pressed Ctrl-C. */
bool read_line(char* out) {
    unsigned len = 0;
    unsigned browsing = 0;
    out[0] = 0;

    for (;;) {
        int k = wait_key();

        if (k == '\n') {
            con << "\n";
            out[len] = 0;
            return true;
        }
        if (k == '\b') {
            if (len) {
                --len;
                con << '\b';
                browsing = 0;
            }
            continue;
        }
        if (k == 12) { con.clear(); return false; }   /* Ctrl-L */
        if (k == KeyDelete) continue;
        if (k == KeyUp) {
            const char* h = history_at(browsing);
            if (!h) continue;
            ++browsing;
            erase_chars(len);
            kstd::copy(out, h, kLineMax);
            len = (unsigned)kstd::strlen(out);
            con << out;
            continue;
        }
        if (k == KeyDown) {
            if (browsing == 0) continue;
            --browsing;
            erase_chars(len);
            const char* h = browsing ? history_at(browsing - 1) : "";
            kstd::copy(out, h, kLineMax);
            len = (unsigned)kstd::strlen(out);
            con << out;
            continue;
        }
        if (k < 0x100 && len + 1 < kLineMax && k >= 32 && k < 127) {
            out[len++] = (char)k;
            con << (char)k;
            browsing = 0;
            continue;
        }
        if (k == 3) {                                  /* Ctrl-C */
            con << "^C\n";
            out[0] = 0;
            return false;
        }
    }
}

/* ---------------------------------------------------------------- */
/* command helpers                                                   */
/* ---------------------------------------------------------------- */
const Command* find_command(const char* name) {
    for (int i = 0; i < kCommandCount; ++i)
        if (kstd::strcmp(kCommands[i].name, name) == 0) return &kCommands[i];
    return nullptr;
}

void cmd_help(int, char**) {
    con << "NovaOS shell commands\n\n";
    for (int i = 0; i < kCommandCount; ++i) {
        const Command& c = kCommands[i];
        con << "  " << c.name;
        for (int pad = (int)kstd::strlen(c.name); pad < 10; ++pad) con << ' ';
        con.set_color(Console::DarkGray);
        con << c.desc << "\n";
        con.set_color(Console::LightGray);
    }
}

void cmd_clear(int, char**) {
    con.clear();
}

void cmd_echo(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (i > 1) con << ' ';
        con << argv[i];
    }
    con << "\n";
}

void cmd_banner(int, char**);

void cmd_ver(int, char**) {
    con << "NovaOS 0.1\n";
    con << "  kernel   : 32-bit x86, freestanding C++ (" << __VERSION__ << ")\n";
    con << "  loaded at: 0x10000, end 0x";
    con.write_hex((uint32_t)&_kernel_end);
    con << "\n  build    : " << __DATE__ << " " << __TIME__ << "\n";
}

void cmd_uptime(int, char**) {
    uint32_t ticks = uptime_ticks();
    con << "up " << ticks << " ticks (" << (ticks / 100) << "s)\n";
    con << "  timer: PIT channel 0 @ 100 Hz, IRQ0\n";
}

void cmd_mem(int, char**) {
    uint32_t heap_end = (uint32_t)g_heap + kHeapSize;
    con << "kernel   : 0x00010000 .. 0x";
    con.write_hex((uint32_t)&_kernel_end);
    con << "\n";
    con << "heap     : 0x";
    con.write_hex((uint32_t)g_heap);
    con << " .. 0x";
    con.write_hex(heap_end);
    con << "  (" << (kHeapSize / 1024) << " KiB, bump allocator)\n";
    con << "heap used: " << g_heap_used << " bytes\n";
    con << "stack    : 0x00090000 (grows down)\n";
    con << "vga      : 0x000B8000 (" << Console::WIDTH << "x" << Console::HEIGHT << " cells)\n";
}

void cmd_cpu(int, char**) {
    uint32_t a, b, c, d;
    char vendor[13];
    hw::cpuid(0, &a, &b, &c, &d);
    *(uint32_t*)&vendor[0] = b;
    *(uint32_t*)&vendor[4] = d;
    *(uint32_t*)&vendor[8] = c;
    vendor[12] = 0;
    con << "vendor   : " << vendor << "\n";
    con << "max leaf : 0x";
    con.write_hex(a);
    con << "\n";

    uint32_t max_ext;
    hw::cpuid(0x80000000, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000004) {
        char brand[49];
        for (uint32_t leaf = 0; leaf < 3; ++leaf) {
            hw::cpuid(0x80000002 + leaf, &a, &b, &c, &d);
            *(uint32_t*)&brand[leaf * 16 + 0] = a;
            *(uint32_t*)&brand[leaf * 16 + 4] = b;
            *(uint32_t*)&brand[leaf * 16 + 8] = c;
            *(uint32_t*)&brand[leaf * 16 + 12] = d;
        }
        brand[48] = 0;
        /* trim leading spaces */
        const char* p = brand;
        while (*p == ' ') ++p;
        con << "brand    : " << p << "\n";
    }
    con << "features : ";
    hw::cpuid(1, &a, &b, &c, &d);
    if (d & (1u << 0)) con << "fpu ";
    if (d & (1u << 4)) con << "tsc ";
    if (d & (1u << 5)) con << "msr ";
    if (d & (1u << 6)) con << "pae ";
    if (d & (1u << 9)) con << "apic ";
    if (d & (1u << 25)) con << "sse ";
    if (d & (1u << 26)) con << "sse2 ";
    con << "\n";
}

void cmd_dev(int, char**) {
    con << "vga-text   0xB8000  80x25 color text, CRTC cursor\n";
    con << "ps2-kbd    0x60/64  scan code set 1 -> ASCII, IRQ1\n";
    con << "pic        0x20/0xA0 remapped to vectors 32..47\n";
    con << "pit        0x40     100 Hz system tick, IRQ0\n";
    con << "serial     0x3F8    COM1 115200 8N1, console mirror + input\n";
    con << "cmos-rtc   0x70/71  wall clock (see 'date')\n";
    con << "speaker    0x61+PIT channel 2 (see 'beep')\n";
}

/* Read one CMOS RTC register, waiting out any update cycle. */
uint8_t cmos_read(uint8_t reg) {
    hw::outb(0x70, (uint8_t)(0x80 | reg)); /* select register, NMI off while reading */
    hw::io_wait();
    uint8_t v = hw::inb(0x71);
    hw::outb(0x70, 0x00);
    return v;
}

uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

void cmd_date(int, char**) {
    uint8_t sec, min, hour, day, mon, year;
    do {
        while (cmos_read(0x0A) & 0x80) {}
        sec  = cmos_read(0x00);
        min  = cmos_read(0x02);
        hour = cmos_read(0x04);
        day  = cmos_read(0x07);
        mon  = cmos_read(0x08);
        year = cmos_read(0x09);
    } while (sec != cmos_read(0x00));

    uint8_t status_b = cmos_read(0x0B);
    if (!(status_b & 0x04)) {  /* BCD mode */
        sec = bcd_to_bin(sec); min = bcd_to_bin(min); hour = bcd_to_bin(hour);
        day = bcd_to_bin(day); mon = bcd_to_bin(mon); year = bcd_to_bin(year);
    }
    if (!(status_b & 0x02)) {  /* 12-hour clock */
        bool pm = (hour & 0x80) != 0;
        hour &= 0x7F;
        hour = (uint8_t)((hour % 12) + (pm ? 12 : 0));
    }

    con << "rtc  : 20";
    if (year < 10) con << '0';
    con << (int)year << '-';
    if (mon < 10) con << '0';
    con << (int)mon << '-';
    if (day < 10) con << '0';
    con << (int)day << ' ';
    if (hour < 10) con << '0';
    con << (int)hour << ':';
    if (min < 10) con << '0';
    con << (int)min << ':';
    if (sec < 10) con << '0';
    con << (int)sec << "  (local, from CMOS)\n";
    con << "note : the kernel has no timezone database, it prints the RTC as-is\n";
}

void cmd_color(int argc, char** argv) {
    if (argc < 2) {
        con << "current color: " << (int)(con.color() & 0x0F) << "\n";
        con << "usage: color <0-15>\n";
        return;
    }
    uint32_t v = kstd::parse_u32(argv[1]);
    if (v > 15) { con << "color must be 0..15\n"; return; }
    con.set_color((uint8_t)v);
    con << "color set to " << (int)v << "\n";
}

void cmd_history(int, char**) {
    if (!g_history_count) { con << "(no history yet)\n"; return; }
    /* oldest first */
    for (unsigned i = g_history_count; i > 0; --i) {
        con << "  " << (int)(g_history_count - i + 1) << "  " << history_at(i - 1) << "\n";
    }
}

void cmd_peek(int argc, char** argv) {
    if (argc < 2) { con << "usage: peek <hex address>\n"; return; }
    uint32_t addr = kstd::parse_u32(argv[1]) & ~0xFu;
    const uint8_t* p = (const uint8_t*)addr;
    for (unsigned row = 0; row < 4; ++row) {
        con << "0x";
        con.write_hex(addr + row * 16);
        con << ": ";
        for (unsigned b = 0; b < 16; ++b) {
            uint8_t v = p[row * 16 + b];
            con << "0123456789abcdef"[(v >> 4) & 0xF] << "0123456789abcdef"[v & 0xF] << ' ';
        }
        con << '\n';
    }
}

void cmd_beep(int argc, char** argv) {
    uint32_t ms = argc > 1 ? kstd::parse_u32(argv[1]) : 200;
    if (ms > 2000) ms = 2000;

    /* program PIT channel 2 for ~880 Hz */
    uint16_t div = (uint16_t)(1193182 / 880);
    hw::outb(0x43, 0xB6);
    hw::outb(0x42, (uint8_t)(div & 0xFF));
    hw::outb(0x42, (uint8_t)(div >> 8));
    hw::outb(0x61, (uint8_t)(hw::inb(0x61) | 0x03));

    /* busy-wait using the 100 Hz tick so it is roughly right */
    uint32_t start = uptime_ticks();
    while ((uptime_ticks() - start) * 10 < ms) { hw::io_wait(); }

    hw::outb(0x61, (uint8_t)(hw::inb(0x61) & ~0x03));
    con << "beep " << (int)ms << " ms\n";
}

void cmd_banner(int, char**);

void cmd_reboot(int, char**) {
    con << "rebooting...\n";
    hw::machine_reboot();
}

void cmd_poweroff(int, char**) {
    con << "shutting down...\n";
    hw::machine_shutdown();
}

void cmd_fault(int, char**) {
    con << "dividing by zero on purpose...\n";
    volatile int zero = 0;
    volatile int boom = 1 / zero;
    (void)boom;
    con << "unreachable\n";
}

/* ---------------------------------------------------------------- */
void tokenize(char* line, char** argv, int max_args) {
    int argc = 0;
    char* p = line;
    while (*p && argc < max_args) {
        while (kstd::is_space(*p)) ++p;
        if (!*p) break;
        if (*p == '"') {
            ++p;
            argv[argc++] = p;
            while (*p && *p != '"') ++p;
            if (*p == '"') *p++ = 0;
            continue;
        }
        argv[argc++] = p;
        while (*p && !kstd::is_space(*p)) ++p;
        if (*p) *p++ = 0;
    }
    argv[argc] = nullptr;
}

void execute(char* line) {
    char* argv[8] = {};
    tokenize(line, argv, 7);
    if (!argv[0]) return;

    const Command* cmd = find_command(argv[0]);
    if (!cmd) {
        con.set_color(Console::LightRed);
        con << "unknown command: " << argv[0] << "\n";
        con.set_color(Console::LightGray);
        con << "type 'help' for the command list\n";
        return;
    }
    int argc = 0;
    while (argv[argc]) ++argc;
    cmd->fn(argc, argv);
}

void banner() {
    con.set_color(Console::LightCyan);
    con <<
        "  +--------------------------------------------------------------+\n"
        "  |  NovaOS 0.1   a small x86 kernel with a C++ shell            |\n"
        "  |  32-bit protected mode - VGA text - PS/2 - PIT 100 Hz        |\n"
        "  |  type 'help' to list commands                                |\n"
        "  +--------------------------------------------------------------+\n";
    con.set_color(Console::LightGray);
    con << "\n";
}

void cmd_banner(int, char**) { banner(); }

void shell_loop() {
    char line[kLineMax];
    for (;;) {
        con.set_color(Console::LightGreen);
        con << "nova";
        con.set_color(Console::White);
        con << "> ";
        con.set_color(Console::LightGray);

        if (!read_line(line)) continue;
        if (!line[0]) continue;

        history_add(line);
        execute(line);
    }
}

}  // namespace
}  // namespace nova

/* ------------------------------------------------------------------ */
/* global allocators: the shell is C++, so new/delete must exist       */
/* ------------------------------------------------------------------ */
void* operator new(size_t size) {
    using namespace nova;
    unsigned aligned = (g_heap_used + 15u) & ~15u;
    if (aligned + size > kHeapSize) return nullptr;
    void* p = g_heap + aligned;
    g_heap_used = aligned + (unsigned)size;
    return p;
}

void* operator new[](size_t size) { return operator new(size); }

void operator delete(void*) noexcept {}
void operator delete[](void*) noexcept {}
void operator delete(void*, size_t) noexcept {}
void operator delete[](void*, size_t) noexcept {}

extern "C" void kmain() {
    using namespace nova;

    con.init();
    con.set_color(Console::LightGray);
    banner();
    idt_init();
    kbd.init();

    shell_loop();
}
