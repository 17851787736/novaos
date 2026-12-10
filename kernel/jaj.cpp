#include "jaj.hpp"
#include "assoc.hpp"
#include "console.hpp"
#include "fat12.hpp"
#include "jafs.hpp"
#include "hw.hpp"
#include "idt.hpp"
#include "keyboard.hpp"
#include "kstd.hpp"

namespace nova {

namespace {

/* ---- the API table user programs call through ---- */
/* 1.1: the desktop redirects this to its terminal window, so a .jaj opened
 * from the file manager prints where the user can see it. */
void (*g_out)(char) = nullptr;
void (*g_clear)() = nullptr;

void api_putc(char c) {
    if (g_out) g_out(c);
    else con << c;
}
void api_puts(const char* text) {
    if (g_out) { for (const char* p = text; *p; ++p) g_out(*p); }
    else con << text;
}

/* Non-blocking: returns -1 when no key is pending, so programs stay
 * responsive (they can sleep and poll). */
int api_getkey() {
    int k = kbd.get();
    return k == KeyNone ? -1 : k;
}

void api_clear() {
    if (g_clear) g_clear();
    else con.clear();
}
uint32_t api_ticks() { return uptime_ticks(); }

void api_sleep_ms(uint32_t ms) {
    uint32_t start = uptime_ticks();
    while ((uptime_ticks() - start) * 10 < ms) hw::io_wait();
}

/* Reads a whole file into `dst`. Returns false on I/O error. */
bool load_file(const char* file, void* dst, uint32_t max, uint32_t* size, char* err, unsigned errlen) {
    uint32_t bytes = 0;
    /* 1.0 apps live in JAFS (/app/sh/...); the FAT12 path stays for old disks */
    if (jafs.mounted() && jafs.read_file(file, (uint8_t*)dst, max, &bytes)) {
        *size = bytes;
        return true;
    }
    if (!fs.read_file(file, dst, max, &bytes)) {
        kstd::copy(err, jafs.mounted() ? "not found in JAFS" : fs.error(), errlen);
        return false;
    }
    *size = bytes;
    return true;
}

}  // namespace

void jaj_set_output(void (*putc)(char), void (*clear)()) {
    g_out = putc;
    g_clear = clear;
}

int jaj_run(const char* file, int argc, char** argv, char* err, unsigned errlen) {
    uint32_t size = 0;
    if (!load_file(file, (void*)kJajLoadAddress, kJajMaxBytes, &size, err, errlen)) return -1;

    const uint8_t* header = (const uint8_t*)kJajLoadAddress;
    if (size < 8 || header[0] != 'J' || header[1] != 'A' || header[2] != 'J' || header[3] != '1') {
        kstd::copy(err, "not a JAJ1 program (bad magic)", errlen);
        return -1;
    }
    uint32_t entry_rva = *(const uint32_t*)(header + 4);
    if (entry_rva >= size || entry_rva < 8) {
        kstd::copy(err, "bad entry point in JAJ header", errlen);
        return -1;
    }

    JajApi api = {};
    api.putc = api_putc;
    api.puts = api_puts;
    api.getkey = api_getkey;
    api.clear = api_clear;
    api.ticks = api_ticks;
    api.sleep_ms = api_sleep_ms;
    api.argc = argc;
    api.argv = argv;

    typedef int (*Entry)(JajApi*);
    Entry entry = (Entry)(kJajLoadAddress + entry_rva);
    int code = entry(&api);
    return code;
}

}  // namespace nova
