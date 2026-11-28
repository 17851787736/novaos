/* NovaOS kernel: console + interrupt plumbing + a small C++ shell. */
#include <stdint.h>
#include <stddef.h>

#include "console.hpp"
#include "hw.hpp"
#include "idt.hpp"
#include "keyboard.hpp"
#include "kstd.hpp"
#include "ata.hpp"
#include "fat12.hpp"
#include "jaj.hpp"
#include "mouse.hpp"
#include "vbe.hpp"
#include "floppy.hpp"
#include "cdrom.hpp"
#include "iso9660.hpp"
#include "sound.hpp"
#include "wav.hpp"
#include "mp3.hpp"
#include "sector.hpp"
#include "gfx.hpp"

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
void cmd_ls(int, char**);
void cmd_cat(int argc, char** argv);
void cmd_stat(int argc, char** argv);
void cmd_fs(int, char**);
void cmd_sect(int argc, char** argv);
void cmd_mouse(int, char**);
void cmd_kbd(int, char**);
void cmd_exec(int argc, char** argv);
void cmd_sh(int argc, char** argv);
void cmd_gfx(int argc, char** argv);
void cmd_demo(int argc, char** argv);
void cmd_font(int argc, char** argv);
void cmd_floppy(int argc, char** argv);
void cmd_fls(int argc, char** argv);
void cmd_fcat(int argc, char** argv);
void cmd_fstat(int argc, char** argv);
void cmd_cdinfo(int argc, char** argv);
void cmd_cdprobe(int argc, char** argv);
void cmd_sound(int argc, char** argv);
void cmd_wav(int argc, char** argv);
void cmd_mp3(int argc, char** argv);
void cmd_cdls(int argc, char** argv);
void cmd_cdcat(int argc, char** argv);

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
    {"ls",       "ls",                "list files on the FAT12 partition", cmd_ls},
    {"cat",      "cat <file>",        "print a text file",               cmd_cat},
    {"stat",     "stat <file>",       "size, timestamp, cluster",        cmd_stat},
    {"fs",       "fs",                "FAT12 geometry and ATA state",    cmd_fs},
    {"sect",     "sect <lba> [n]",    "raw sector hex dump",             cmd_sect},
    {"mouse",    "mouse",             "PS/2 mouse state",               cmd_mouse},
    {"kbd",     "kbd",                "8042 / keyboard diagnostics",     cmd_kbd},
    {"exec",     "exec <file> [args]","run .jaj or .jsh from disk",      cmd_exec},
    {"sh",       "sh <file.jsh>",     "run a command script",            cmd_sh},
    {"gfx",      "gfx [on|off|info]", "VBE graphics mode (640x480x32)",  cmd_gfx},
    {"demo",     "demo",              "draw shapes + text on the LFB",   cmd_demo},
    {"font",     "font",              "ASCII 8x16 sample page",          cmd_font},
    {"floppy",   "floppy",           "floppy controller + drive A",     cmd_floppy},
    {"fls",      "fls",              "list files on the floppy",        cmd_fls},
    {"fcat",     "fcat <file>",      "print a file from the floppy",    cmd_fcat},
    {"fstat",    "fstat <file>",     "floppy file size/cluster/date",   cmd_fstat},
    {"cdinfo",   "cdinfo",           "ATAPI + ISO9660 state",           cmd_cdinfo},
    {"cdprobe",  "cdprobe",          "raw IDE/ATAPI signature probe",   cmd_cdprobe},
    {"cdls",     "cdls [dir]",       "list files on the CD",            cmd_cdls},
    {"cdcat",    "cdcat <path>",     "print a file from the CD",        cmd_cdcat},
    {"sound",    "sound",            "Sound Blaster 16 state",          cmd_sound},
    {"wav",      "wav <file>",       "play a PCM WAV from the disk",    cmd_wav},
    {"mp3",      "mp3 <file>",       "decode + play an MP3 (minimp3)",  cmd_mp3},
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

void mouse_hide() { mouse.hide(); }

int wait_key() {
    int k;
    while ((k = kbd.get()) == KeyNone) {
        mouse.poll();
        mouse.redraw();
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
    mouse.redraw();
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
    con << "NovaOS 0.3\n";
    con << "  kernel   : 32-bit x86, freestanding C++ (" << __VERSION__ << ")\n";
    con << "  loaded at: 0x10000, end 0x";
    con.write_hex((uint32_t)&_kernel_end);
    con << "\n  build    : " << __DATE__ << " " << __TIME__ << "\n";
    con << "  v0.2     : ATA PIO rw, FAT12, mouse, .jaj/.jsh loader\n";
    con << "  v0.3     : VBE linear fb, floppy, ATAPI+ISO9660, SB16 wav/mp3\n";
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
    con << "ata-ide    0x1F0    PIO LBA28 reader/writer (see 'fs', 'sect')\n";
    con << "fat12      part@LBA 2048  read-only fs, 8.3 names (see 'ls')\n";
    con << "ps2-aux    0x60/64  PS/2 mouse on IRQ12 (see 'mouse')\n";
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

/* Sakamoto's method: 0 = Sunday. */
const char* weekday_name(uint32_t y, uint32_t m, uint32_t d) {
    static const char* const kNames[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const int kOffset[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12 || d < 1 || d > 31) return "?";
    if (m < 3) y -= 1;
    uint32_t idx = (y + y / 4 - y / 100 + y / 400 + (uint32_t)kOffset[m - 1] + d) % 7;
    return kNames[idx];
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
    con << (int)sec << "\n";
    con << "weekday: " << weekday_name(2000u + year, mon, day) << "  (Sakamoto, from the RTC date)\n";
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
/* FAT12 and program-loading commands                                */
/* ---------------------------------------------------------------- */
constexpr uint32_t kFileBufferBytes = 64 * 1024;
constexpr uint32_t kScriptBytes = 16 * 1024;
uint8_t g_file_buf[kFileBufferBytes];
char g_script_buf[kScriptBytes];

void pad_right(const char* text, int width) {
    con << text;
    for (int i = (int)kstd::strlen(text); i < width; ++i) con << ' ';
}

void pad_left(uint32_t value, int width) {
    char digits[12];
    int n = 0;
    if (value == 0) digits[n++] = '0';
    while (value > 0) { digits[n++] = (char)('0' + value % 10); value /= 10; }
    for (int i = n; i < width; ++i) con << ' ';
    for (int i = n - 1; i >= 0; --i) con << digits[i];
}

void print_fat_date(uint16_t date) {
    uint32_t year = 1980 + (date >> 9);
    uint32_t month = (date >> 5) & 0x0F;
    uint32_t day = date & 0x1F;
    con << year << '-';
    if (month < 10) con << '0';
    con << month << '-';
    if (day < 10) con << '0';
    con << day;
}

void print_fat_time(uint16_t time) {
    uint32_t hour = (time >> 11) & 0x1F;
    uint32_t minute = (time >> 5) & 0x3F;
    uint32_t second = (time & 0x1F) * 2;
    if (hour < 10) con << '0';
    con << hour << ':';
    if (minute < 10) con << '0';
    con << minute << ':';
    if (second < 10) con << '0';
    con << second;
}

bool ci_equal(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
        char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

/* "FILE.JAJ" -> "JAJ"; null when there is no dot. */
const char* extension_of(const char* name) {
    const char* dot = nullptr;
    for (const char* p = name; *p; ++p)
        if (*p == '.') dot = p;
    return dot ? dot + 1 : nullptr;
}

void cmd_ls(int, char**) {
    FatEntry entries[32];
    int count = 0;
    if (!fs.list(entries, 32, &count)) {
        con.set_color(Console::LightRed);
        con << "ls: " << fs.error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con.set_color(Console::LightCyan);
    con << "NAME          SIZE     DATE        TIME\n";
    con.set_color(Console::LightGray);
    for (int i = 0; i < count; ++i) {
        const FatEntry& e = entries[i];
        pad_right(e.name, 14);
        pad_left(e.size, 8);
        con << "  ";
        print_fat_date(e.date);
        con << "  ";
        print_fat_time(e.time);
        if (e.attr & 0x10) con << "  <DIR>";
        con << "\n";
    }
    con << "\n" << count << " file(s) on FAT12 partition @ LBA " << fs.part_lba() << "\n";
}

void cmd_cat(int argc, char** argv) {
    if (argc < 2) { con << "usage: cat <file>\n"; return; }
    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buf, kFileBufferBytes, &size)) {
        con.set_color(Console::LightRed);
        con << "cat: " << fs.error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con.set_color(Console::White);
    for (uint32_t i = 0; i < size; ++i) {
        char c = (char)g_file_buf[i];
        if (c == '\r') continue;
        con << c;
    }
    if (size && g_file_buf[size - 1] != '\n') con << '\n';
    con.set_color(Console::LightGray);
}

void cmd_stat(int argc, char** argv) {
    if (argc < 2) { con << "usage: stat <file>\n"; return; }
    FatEntry e;
    if (!fs.stat(argv[1], &e)) {
        con.set_color(Console::LightRed);
        con << "stat: file not found: " << argv[1] << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con << "  file    : " << e.name << "\n";
    con << "  size    : " << e.size << " bytes ("
        << ((e.size + 511u) / 512u) << " sector(s))\n";
    con << "  modified: ";
    print_fat_date(e.date);
    con << ' ';
    print_fat_time(e.time);
    con << "\n  cluster : " << (int)e.cluster << "\n";
    con << "  attr    : 0x";
    con.write_hex(e.attr);
    if (e.attr & 0x01) con << " read-only";
    if (e.attr & 0x10) con << " directory";
    con << "\n";
}

void cmd_fs(int, char**) {
    con << "partition : LBA " << fs.part_lba() << ", " << fs.total_sectors() << " sectors\n";
    con << "layout    : FAT12, 2 FATs of " << (int)fs.fat_sectors() << " sector(s)\n";
    con << "data area : " << fs.cluster_count() << " clusters x "
        << (int)fs.sectors_per_cluster() << " sector(s) = "
        << (fs.cluster_count() * fs.sectors_per_cluster() * 512u) / 1024u << " KiB\n";
    con << "ata       : " << ata.last_error() << "\n";
}

void cmd_sect(int argc, char** argv) {
    if (argc < 2) { con << "usage: sect <lba> [count]\n"; return; }
    uint32_t lba = kstd::parse_u32(argv[1]);
    uint32_t count = argc > 2 ? kstd::parse_u32(argv[2]) : 1;
    if (count == 0 || count > 8) count = 1;
    static uint8_t buf[8 * 512];
    if (!ata.read(lba, (uint8_t)count, buf)) {
        con.set_color(Console::LightRed);
        con << "sect: " << ata.last_error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    for (uint32_t s = 0; s < count; ++s) {
        con << "LBA " << (lba + s) << ":\n";
        for (unsigned row = 0; row < 32; ++row) {
            con << "  ";
            con.write_hex((lba + s) * 512 + row * 16);
            con << ": ";
            for (unsigned b = 0; b < 16; ++b) {
                uint8_t v = buf[s * 512 + row * 16 + b];
                con << "0123456789abcdef"[(v >> 4) & 0xF] << "0123456789abcdef"[v & 0xF] << ' ';
            }
            con << '\n';
        }
    }
}

void cmd_mouse(int, char**) {
    const MouseState& m = mouse.state();
    con << "ps2-aux  : IRQ12, " << mouse.irqs() << " irq(s), " << mouse.packets() << " packet(s)\n";
    con << "init     : " << (mouse.ready() ? "ok" : "failed at step ")
        << (int)mouse.init_stage() << "\n";
    con << "position : (" << m.x << ", " << m.y << ")  -> text cell ("
        << (m.x / 8) << ", " << (m.y / 16) << ")\n";
    con << "buttons  : left=" << (m.left ? "down" : "up")
        << " middle=" << (m.middle ? "down" : "up")
        << " right=" << (m.right ? "down" : "up") << "\n";
}

void cmd_kbd(int, char**) {
    const KbdInfo& i = kbd.info();
    con << "8042     : status=0x";
    con.write_hex(i.status);
    con << "  last scancode=0x";
    con.write_hex(i.last_code);
    con << "\n";
    con << "scanning : " << (i.scan_enabled ? "enabled (0xF4 acked)" : "NOT enabled")
        << ", translation " << (i.translation ? "on" : "off") << "\n";
    con << "events   : " << i.events << " scancode(s), " << i.dropped << " dropped\n";
    con << "modifiers: shift=" << (kbd.shift() ? 1 : 0) << " ctrl=" << (kbd.ctrl() ? 1 : 0)
        << " numlock=" << (kbd.numlock() ? 1 : 0) << "\n";
    if (i.events == 0) {
        con.set_color(Console::Yellow);
        con << "warning  : no scancodes yet. In UTM/virt-manager make sure the input\n"
               "           device is a PS/2 keyboard (UTM: tick 'force PS/2'); a pure\n"
               "           USB keyboard looks exactly like this.\n";
        con.set_color(Console::LightGray);
    }
}

/* ---------------------------------------------------------------- */
/* graphics                                                          */
/* ---------------------------------------------------------------- */
bool enter_gfx() {
    const VbeInfo& info = vbe_info();
    if (!info.available || info.mode == 0) {
        con << "gfx: no VBE mode 640x480x32 with a linear framebuffer\n";
        return false;
    }
    if (!vbe_set_mode(info.mode)) {
        con << "gfx: BIOS refused mode 0x";
        con.write_hex(info.mode);
        con << "\n";
        return false;
    }
    con.use_gfx(true);
    if (!gfx.active()) {
        vbe_set_mode(0x03);
        con.use_gfx(false);
        con << "gfx: framebuffer init failed (bpp != 32?)\n";
        return false;
    }
    con << "gfx: mode 0x";
    con.write_hex(info.mode);
    con << " " << gfx.mode().width << "x" << gfx.mode().height << "x" << (int)gfx.mode().bpp
        << ", fb 0x";
    con.write_hex(gfx.mode().fb);
    con << ", " << (int)gfx.mode().cols << "x" << (int)gfx.mode().rows << " text cells\n";
    return true;
}

void leave_gfx() {
    vbe_set_mode(0x03);
    con.use_gfx(false);
    con << "gfx: back to VGA text mode\n";
}

void cmd_gfx(int argc, char** argv) {
    if (argc < 2 || kstd::strcmp(argv[1], "info") == 0) {
        const VbeInfo& i = vbe_info();
        con << "VBE      : " << (i.available ? "available" : "not available")
            << " v" << ((i.version >> 8) & 0xFF) << "." << ((i.version >> 4) & 0x0F) << "\n";
        if (i.available) {
            con << "vendor   : " << i.vendor << "\n";
            con << "product  : " << i.product << "\n";
            con << "video    : " << i.video_mem_kb << " KiB, " << i.mode_count << " mode(s) advertised\n";
            con << "selected : mode 0x";
            con.write_hex(i.mode);
            con << " -> " << i.mode_info.width << "x" << i.mode_info.height << "x"
                << (int)i.mode_info.bpp << ", pitch " << i.mode_info.pitch
                << ", fb 0x";
            con.write_hex(i.mode_info.fb_phys);
            con << "\n";
        }
        con << "current  : " << (con.gfx_mode() ? "framebuffer" : "VGA text") << "\n";
        return;
    }
    if (kstd::strcmp(argv[1], "on") == 0) {
        if (con.gfx_mode()) { con << "gfx: already on\n"; return; }
        enter_gfx();
        mouse.redraw();
        return;
    }
    if (kstd::strcmp(argv[1], "off") == 0) {
        if (!con.gfx_mode()) { con << "gfx: already in text mode\n"; return; }
        leave_gfx();
        return;
    }
    con << "usage: gfx [on|off|info]\n";
}

void cmd_demo(int, char**) {
    if (!con.gfx_mode() && !enter_gfx()) return;
    const GfxMode& m = gfx.mode();
    gfx.clear(0x101820);
    for (int i = 0; i < 16; ++i)
        gfx.fill_rect(16 + i * 38, 24, 36, 40, Gfx::palette((uint8_t)i));
    gfx.draw_text(2, 5, "NovaOS 0.3  linear framebuffer demo", 0xFFFFFF, 0x101820);
    gfx.draw_text(2, 6, "16-colour palette, rects, lines, 8x16 font", 0x9FE0FF, 0x101820);
    for (int i = 0; i < 40; ++i) {
        uint32_t c = ((uint32_t)(i * 6) << 16) | ((uint32_t)(255 - i * 6) << 8) | 0x60;
        gfx.line(20, 400, 20 + i * 15, 460 - (i % 2) * 0, c);
    }
    gfx.frame_rect(8, 8, m.width - 16, m.height - 16, 0x00FFAA);
    con.set_cursor(m.rows - 3, 0);
    /* a sine-ish wave drawn with integer maths */
    int prev_y = 0;
    for (int x = 0; x < (int)m.width; ++x) {
        int y = 300 + ((x * 7) % 90) - 45;
        if (x) gfx.line(x - 1, prev_y, x, y, 0xFFAA00);
        prev_y = y;
    }
    con << "demo: drew on 0x";
    con.write_hex(m.fb);
    con << " (" << m.width << "x" << m.height << ")\n";
}

void cmd_font(int, char**) {
    if (!con.gfx_mode() && !enter_gfx()) return;
    gfx.clear(0x000000);
    for (int i = 0; i < 6; ++i) {
        char line[65];
        int n = 0;
        for (int c = 32 + i * 16; c < 32 + (i + 1) * 16; ++c) line[n++] = (char)c;
        line[n] = 0;
        gfx.draw_text(2, i * 2, line, 0xFFFFFF, 0x000000);
    }
    gfx.draw_text(2, 13, "The quick brown fox jumps over the lazy dog 0123456789", 0x55FF55, 0x000000);
    gfx.draw_text(2, 15, "nova> exec HELLO.JAJ a1 b2", 0xFFFF55, 0x000000);
    con.set_cursor(18, 0);
    con << "font: 96 ASCII glyphs rendered at 8x16\n";
}

/* ---------------------------------------------------------------- */
/* floppy + CD-ROM                                                   */
/* ---------------------------------------------------------------- */
static Fat12 g_floppy_fs;
static bool g_floppy_mounted = false;
static uint8_t g_file_buffer[48 * 1024];

static bool mount_floppy() {
    if (g_floppy_mounted) return true;
    if (!g_floppy_fs.mount(&floppySectors, false)) {
        con << "floppy: " << g_floppy_fs.error() << "\n";
        return false;
    }
    g_floppy_mounted = true;
    return true;
}

void cmd_floppy(int, char**) {
    bool ok = floppy.init();
    con << "fdc  : " << (ok ? "ready" : "not ready");
    if (!ok) con << " (" << floppy.last_error() << ")";
    con << "\n";
    if (ok)
        con << "drive: A, 1.44 MB, " << floppy.sectors_per_track() << " sectors/track, "
            << floppy.heads() << " heads, 80 cylinders, DMA channel 2\n";
    if (mount_floppy())
        con << "fat12: mounted (superfloppy, BPB at sector 0)\n";
}

void cmd_fls(int, char**) {
    if (!mount_floppy()) return;
    FatEntry entries[32];
    int count = 0;
    if (!g_floppy_fs.list(entries, 32, &count)) { con << "fls: " << g_floppy_fs.error() << "\n"; return; }
    con << count << " file(s) on the floppy:\n";
    for (int i = 0; i < count; ++i) {
        con << "  " << entries[i].name << "  " << entries[i].size << " bytes\n";
    }
}

void cmd_fstat(int argc, char** argv) {
    if (argc < 2) { con << "usage: fstat <file>\n"; return; }
    if (!mount_floppy()) return;
    FatEntry e;
    if (!g_floppy_fs.stat(argv[1], &e)) { con << "fstat: " << g_floppy_fs.error() << "\n"; return; }
    con << e.name << "\n  size    : " << e.size << " bytes\n  cluster : " << e.cluster
        << "\n  date    : " << (int)((e.date >> 9) + 1980) << "-" << (int)((e.date >> 5) & 0xF)
        << "-" << (int)(e.date & 0x1F) << " " << (int)(e.time >> 11) << ":" << (int)((e.time >> 5) & 0x3F)
        << "\n";
}

void cmd_fcat(int argc, char** argv) {
    if (argc < 2) { con << "usage: fcat <file>\n"; return; }
    if (!mount_floppy()) return;
    uint32_t size = 0;
    if (!g_floppy_fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "fcat: " << g_floppy_fs.error() << "\n";
        return;
    }
    for (uint32_t i = 0; i < size; ++i) con.putc((char)g_file_buffer[i]);
    if (!size || g_file_buffer[size - 1] != '\n') con << "\n";
}

void cmd_cdinfo(int, char**) {
    if (!iso.mount()) { con << "cdinfo: " << iso.error() << "\n"; return; }
    con << "atapi: CD-ROM present, " << cdrom.capacity() << " sectors of 2048 bytes ("
        << (cdrom.capacity() * 2048) / (1024 * 1024) << " MiB)\n";
    con << "iso  : mounted, PVD sector 16, volume " << iso.volume_sectors() << " sectors\n";
}

void cmd_cdprobe(int, char**) {
    struct Cand { uint16_t io; uint8_t dev; const char* name; };
    static const Cand cands[4] = {
        {0x1F0, 0xA0, "primary master"},
        {0x1F0, 0xB0, "primary slave"},
        {0x170, 0xA0, "secondary master"},
        {0x170, 0xB0, "secondary slave"},
    };
    for (const Cand& c : cands) {
        hw::outb(c.io + 6, c.dev);
        for (int i = 0; i < 4; ++i) hw::inb(0x3F6);
        uint8_t st = hw::inb(c.io + 7);
        uint8_t sc = hw::inb(c.io + 2);
        uint8_t lo = hw::inb(c.io + 4);
        uint8_t hi = hw::inb(c.io + 5);
        con << c.name << ": status 0x";
        con.write_hex(st);
        con << " count 0x";
        con.write_hex(sc);
        con << " cyl 0x";
        con.write_hex(hi * 256 + lo);
        con << (lo == 0x14 && hi == 0xEB ? "  [ATAPI]" : (st == 0xFF ? "  [none]" : "  [ata?]"));
        con << "\n";
    }
}

void cmd_cdls(int argc, char** argv) {
    if (!iso.mount()) { con << "cdls: " << iso.error() << "\n"; return; }
    IsoEntry entries[32];
    int count = 0;
    if (!iso.list_root(entries, 32, &count)) { con << "cdls: " << iso.error() << "\n"; return; }
    con << count << " entr(ies) in the ISO root:\n";
    for (int i = 0; i < count; ++i) {
        con << "  " << (entries[i].dir ? "<DIR> " : "      ") << entries[i].name;
        if (!entries[i].dir) con << "  " << entries[i].size << " bytes";
        con << "\n";
    }
}

void cmd_cdcat(int argc, char** argv) {
    if (argc < 2) { con << "usage: cdcat <path>\n"; return; }
    if (!iso.mount()) { con << "cdcat: " << iso.error() << "\n"; return; }
    IsoEntry e;
    if (!iso.find(argv[1], &e)) { con << "cdcat: " << iso.error() << "\n"; return; }
    uint32_t size = 0;
    if (!iso.read_file(e, g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "cdcat: " << iso.error() << "\n";
        return;
    }
    for (uint32_t i = 0; i < size; ++i) con.putc((char)g_file_buffer[i]);
    if (!size || g_file_buffer[size - 1] != '\n') con << "\n";
}

/* ---------------------------------------------------------------- */
/* sound                                                             */
/* ---------------------------------------------------------------- */
static uint8_t g_pcm_buffer[64 * 1024];

void cmd_sound(int, char**) {
    if (!sound.init()) { con << "sound: " << sound.last_error() << "\n"; return; }
    con << "sb16 : DSP ready at 0x220, version 0x";
    con.write_hex(sound.version());
    con << "\n      8-bit mono PIO-free playback, DMA channel 1, IRQ 5\n";
    con << "mixer: " << (sound.ready() ? "initialised" : "not initialised") << "\n";
}

void cmd_wav(int argc, char** argv) {
    if (argc < 2) { con << "usage: wav <file.wav>\n"; return; }
    if (!sound.init()) { con << "wav: " << sound.last_error() << "\n"; return; }

    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "wav: " << fs.error() << "\n";
        return;
    }
    WavInfo info;
    const char* err = "";
    if (!wav_parse(g_file_buffer, size, &info, &err)) { con << "wav: " << err << "\n"; return; }

    uint32_t bytes = wav_to_u8_mono(g_file_buffer, info, g_pcm_buffer, sizeof(g_pcm_buffer));
    con << argv[1] << ": " << info.rate << " Hz, " << info.channels << " ch, "
        << info.bits << "-bit, " << bytes << " mono bytes (" << (bytes * 10 / info.rate) / 10 << "s)\n";
    if (!bytes) { con << "wav: empty\n"; return; }
    if (!sound.play(g_pcm_buffer, bytes, info.rate)) { con << "wav: " << sound.last_error() << "\n"; return; }
    con << "wav: done (" << sound.chunks() << " DMA chunks)\n";
}

void cmd_mp3(int argc, char** argv) {
    if (argc < 2) { con << "usage: mp3 <file.mp3>\n"; return; }
    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "mp3: " << fs.error() << "\n";
        return;
    }
    con << argv[1] << ": " << size << " bytes, decoding with minimp3...\n";
    uint32_t frames = 0;
    const char* err = "";
    if (!mp3.play(g_file_buffer, size, &frames, &err)) { con << "mp3: " << err << "\n"; return; }
    con << "mp3: decoded " << frames << " samples, played through the SB16\n";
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

void execute(char* line, int depth);

/* Runs a program or script by file name.  Returns true when it was handled. */
bool run_program(const char* name, int argc, char** argv, int depth);

void execute(char* line, int depth) {
    char* argv[16] = {};
    tokenize(line, argv, 15);
    if (!argv[0]) return;

    int argc = 0;
    while (argv[argc]) ++argc;

    const Command* cmd = find_command(argv[0]);
    if (!cmd) {
        if (run_program(argv[0], argc - 1, argv + 1, depth)) return;
        con.set_color(Console::LightRed);
        con << "unknown command: " << argv[0] << "\n";
        con.set_color(Console::LightGray);
        con << "type 'help' for the command list\n";
        return;
    }
    cmd->fn(argc, argv);
}

/* Program / script execution ---------------------------------------- */

bool run_program(const char* name, int argc, char** argv, int depth) {
    const char* ext = extension_of(name);
    if (!ext) return false;

    char err[48] = {};
    if (ci_equal(ext, "jaj")) {
        char* args[16];
        int n = 0;
        args[n++] = (char*)name;                 /* argv[0] = program name */
        for (int i = 0; i < argc && n < 15; ++i) args[n++] = argv[i];
        int code = jaj_run(name, n, args, err, sizeof(err));
        if (code < 0) {
            con.set_color(Console::LightRed);
            con << "exec: " << name << ": " << err << "\n";
            con.set_color(Console::LightGray);
            return true;
        }
        con.set_color(Console::DarkGray);
        con << "[program exited with code " << code << "]\n";
        con.set_color(Console::LightGray);
        return true;
    }

    if (ci_equal(ext, "jsh")) {
        if (depth > 3) {
            con << "sh: nested too deep (max 4 levels)\n";
            return true;
        }
        uint32_t size = 0;
        if (!fs.read_file(name, g_script_buf, kScriptBytes - 1, &size)) {
            con.set_color(Console::LightRed);
            con << "sh: " << fs.error() << "\n";
            con.set_color(Console::LightGray);
            return true;
        }
        g_script_buf[size] = 0;
        char* line = g_script_buf;
        while (*line) {
            char* end = line;
            while (*end && *end != '\n') ++end;
            if (*end == '\n') { *end = 0; ++end; }
            unsigned len = (unsigned)kstd::strlen(line);
            while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0;
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p && *p != '#') {
                con.set_color(Console::DarkGray);
                con << "> " << p << "\n";
                con.set_color(Console::LightGray);
                execute(p, depth + 1);
            }
            line = end;
        }
        return true;
    }

    if (ci_equal(ext, "txt") || ci_equal(ext, "msg") || ci_equal(ext, "md")) {
        /* Typing a readable text file name just prints it. */
        char* argv2[2] = {(char*)name, nullptr};
        cmd_cat(1, argv2);
        return true;
    }
    return false;
}

void cmd_exec(int argc, char** argv) {
    if (argc < 2) { con << "usage: exec <file> [args]\n"; return; }
    if (!run_program(argv[1], argc - 2, argv + 2, 0)) {
        con.set_color(Console::LightRed);
        con << "exec: don't know how to run " << argv[1] << "\n";
        con.set_color(Console::LightGray);
        con << "supported: .jaj (binary), .jsh (script)\n";
    }
}

void cmd_sh(int argc, char** argv) {
    if (argc < 2) { con << "usage: sh <file.jsh>\n"; return; }
    if (!run_program(argv[1], 0, nullptr, 0)) {
        con.set_color(Console::LightRed);
        con << "sh: no such script: " << argv[1] << "\n";
        con.set_color(Console::LightGray);
    }
}

void banner() {
    con.set_color(Console::LightCyan);
    con <<
        "  +--------------------------------------------------------------+\n"
        "  |  NovaOS 0.3   a small x86 kernel with a C++ shell            |\n"
        "  |  protected mode - gfx/floppy/cd/sound - PS/2 - FAT12          |\n"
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
        execute(line, 0);
        mouse.redraw();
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
    vbe_init();
    kbd.init();
    mouse.init();
    con.set_overlay_erase(mouse_hide);

    con.set_color(Console::DarkGray);
    con << " ata: " << ata.last_error() << "\n";
    if (fs.mount()) {
        con << " fat12: mounted at LBA " << fs.part_lba() << ", "
            << fs.cluster_count() << " clusters\n";
    } else {
        con.set_color(Console::Yellow);
        con << " fat12: not mounted (" << fs.error() << ") - ls/cat/stat disabled\n";
    }
    con << " kbd scanning: " << (kbd.info().scan_enabled ? "on" : "off")
        << "   mouse: " << (mouse.ready() ? "ok" : "FAILED") << "\n";
    const VbeInfo& vinfo = vbe_info();
    con << " vbe: " << (vinfo.available ? "available" : "missing") << " mode 0x";
    con.write_hex(vinfo.mode);
    con << " (gfx on / demo / font to switch)\n";
    con.set_color(Console::LightGray);
    con << "\n";

    shell_loop();
}
