#include "jaj.hpp"
#include "assoc.hpp"
#include "net.hpp"
#include "gui.hpp"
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

/* ---- 1.1: network and files for user programs ------------------------- */

/* Returns the body length, or a negative number when the fetch failed.  A
 * program has no console to show `err` on, so the failure is just the code. */
int api_http_get(const char* url, char* buf, int max) {
    if (!url || !buf || max <= 1) return -1;
    char err[48] = {};
    if (!net.ready() && !net.probe()) return -2;
    if (!net.configured()) {
        if (!net.dhcp(err, sizeof(err))) return -3;
    }
    int n = net.http_get(url, (uint8_t*)buf, max - 1, err, sizeof(err));
    if (n < 0) return -4;
    buf[n] = 0;
    return n;
}

int api_http_head(const char* url, char* buf, int max) {
    if (!url || !buf || max <= 1) return -1;
    char err[48] = {};
    if (!net.ready() && !net.probe()) return -2;
    if (!net.configured() && !net.dhcp(err, sizeof(err))) return -3;
    int n = net.http_head(url, (uint8_t*)buf, max - 1, err, sizeof(err));
    if (n < 0) return -4;
    buf[n] = 0;
    return n;
}

/* The one graphical entry point in 1.1: a program asks the desktop to open a
 * window rather than drawing itself.  Real per-program drawing is 1.2 work. */
int api_gui_open(const char* what, const char* arg) {
    if (!what) return -1;
    if (kstd::strcmp(what, "browser") == 0) return gui::open_browser(arg) ? 0 : -1;
    return -2;
}

int api_file_write(const char* path, const char* data, int len) {
    if (!path || !data || len < 0) return -1;
    if (!jafs.mounted()) return -1;
    return jafs.write_file(path, (const uint8_t*)data, (uint32_t)len) ? 0 : -1;
}

int api_file_read(const char* path, char* buf, int max) {
    if (!path || !buf || max <= 1) return -1;
    uint32_t got = 0;
    if (jafs.mounted() && jafs.read_file(path, (uint8_t*)buf, (uint32_t)max - 1, &got)) {
        buf[got] = 0;
        return (int)got;
    }
    return -1;
}

int api_net_up() {
    if (!net.ready() && !net.probe()) return -1;
    if (net.configured()) return 0;
    char err[48] = {};
    return net.dhcp(err, sizeof(err)) ? 0 : -1;
}

/* One static line describing the lease; the program may print it as-is. */
const char* api_net_info() {
    static char line[96];
    line[0] = 0;
    kstd::copy(line, net.driver(), sizeof(line));
    kstd::append_str(line, " ", sizeof(line));
    if (!net.configured()) {
        kstd::append_str(line, "unconfigured", sizeof(line));
        return line;
    }
    char ip[16], gw[16], dns[16];
    Net::ip_str(net.local_ip(), ip, sizeof(ip));
    Net::ip_str(net.gateway(), gw, sizeof(gw));
    Net::ip_str(net.dns(), dns, sizeof(dns));
    kstd::append_str(line, ip, sizeof(line));
    kstd::append_str(line, " gw ", sizeof(line));
    kstd::append_str(line, gw, sizeof(line));
    kstd::append_str(line, " dns ", sizeof(line));
    kstd::append_str(line, dns, sizeof(line));
    return line;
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
    api.http_get = api_http_get;
    api.file_write = api_file_write;
    api.file_read = api_file_read;
    api.net_up = api_net_up;
    api.net_info = api_net_info;
    api.http_head = api_http_head;
    api.gui_open = api_gui_open;

    typedef int (*Entry)(JajApi*);
    Entry entry = (Entry)(kJajLoadAddress + entry_rva);
    int code = entry(&api);
    return code;
}

/* Bare-name lookup: `curl ...` finds /app/sh/CURL.JAJ without the caller
 * knowing where packages land.  Command-line packages win over graphical ones
 * of the same name, because this path has no window to draw into. */
int run_app(const char* name, int argc, char** argv, char* err, unsigned errlen) {
    if (!name || !*name) return -2;
    char up[24];
    int n = 0;
    for (const char* p = name; *p && n < 20; ++p)
        up[n++] = (char)((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
    up[n] = 0;

    char path[56];
    kstd::copy(path, "/app/sh/", sizeof(path));
    kstd::append_str(path, up, sizeof(path));
    kstd::append_str(path, ".JAJ", sizeof(path));
    if (jafs.mounted() && jafs.find(path) >= 0) return jaj_run(path, argc, argv, err, errlen);

    kstd::copy(path, "/app/graphical/", sizeof(path));
    kstd::append_str(path, up, sizeof(path));
    kstd::append_str(path, ".JAJ", sizeof(path));
    if (jafs.mounted() && jafs.find(path) >= 0) return jaj_run(path, argc, argv, err, errlen);
    return -2;
}

}  // namespace nova
