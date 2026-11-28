#pragma once
#include <stdint.h>

namespace nova {

/* Function table handed to every .jaj program.  It is the only way a user
 * program talks to the kernel, so the ABI stays stable across versions. */
struct JajApi {
    void (*putc)(char c);
    void (*puts)(const char* text);
    int  (*getkey)();
    void (*clear)();
    uint32_t (*ticks)();
    void (*sleep_ms)(uint32_t ms);
    int argc;
    char** argv;
};

/* Address the program image is loaded at.  The 8-byte header sits at
 * 0x200000, code starts at 0x200008 (the linker script puts _start there). */
constexpr uint32_t kJajLoadAddress = 0x200000;
constexpr uint32_t kJajMaxBytes = 384 * 1024;

/* Runs a .jaj file from the FAT12 partition.  Returns the program's exit
 * code, or -1 on error with `err` filled in (never panics). */
int jaj_run(const char* file, int argc, char** argv, char* err, unsigned errlen);

}  // namespace nova
