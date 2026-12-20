#pragma once
#include <stdint.h>

namespace nova {

/* Function table handed to every .jaj program.  It is the only way a user
 * program talks to the kernel, so the ABI stays stable across versions.
 *
 * 1.1 appends networking and file calls at the end; programs built against the
 * 1.0 header only look at the first nine fields, so they keep working. */
struct JajApi {
    void (*putc)(char c);
    void (*puts)(const char* text);
    int  (*getkey)();
    void (*clear)();
    uint32_t (*ticks)();
    void (*sleep_ms)(uint32_t ms);
    int argc;
    char** argv;
    int  (*http_get)(const char* url, char* buf, int max);
    int  (*file_write)(const char* path, const char* data, int len);
    int  (*file_read)(const char* path, char* buf, int max);
    int  (*net_up)();
    const char* (*net_info)();
    int  (*http_head)(const char* url, char* buf, int max);
    int  (*gui_open)(const char* what, const char* arg);
};

/* Address the program image is loaded at.  The 8-byte header sits at
 * 0x400000, code starts at 0x400008 (the linker script puts _start there).
 *
 * 1.1 moved this off 0x200000: kernel.bss is linked from 0x200000 upwards, so
 * every .jaj program used to be loaded straight on top of the kernel's own
 * zeroed data.  Small programs happened to land in an unused buffer and worked,
 * which is the worst kind of bug.  .bss ends below 0x300000, so 4 MiB is clear
 * of both it and the VGA window. */
constexpr uint32_t kJajLoadAddress = 0x400000;
constexpr uint32_t kJajMaxBytes = 384 * 1024;

/* Runs a .jaj file from the FAT12 partition.  Returns the program's exit
 * code, or -1 on error with `err` filled in (never panics). */
int jaj_run(const char* file, int argc, char** argv, char* err, unsigned errlen);

/* "curl" -> /app/sh/CURL.JAJ -> run it.  Returns -2 when no such app exists, so
 * the caller can fall back to "unknown command".  This is what makes an
 * installed package typeable by its bare name. */
int run_app(const char* name, int argc, char** argv, char* err, unsigned errlen);

}  // namespace nova
