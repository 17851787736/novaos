#pragma once
#include <stdint.h>

namespace nova {

/* Argument block exchanged with vbe.S (lives at 0x4600). */
struct VbeBiosRegs {
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint16_t es, ds;
    uint16_t out_eax, out_ebx, out_ecx, out_edx, out_esi, out_edi;
    uint16_t out_es, out_ds;
};

struct VbeModeInfo {
    uint16_t attributes;
    uint16_t pitch;         /* bytes per scanline */
    uint16_t width, height;
    uint8_t bpp;
    uint8_t red_mask, red_pos;
    uint8_t green_mask, green_pos;
    uint8_t blue_mask, blue_pos;
    uint32_t fb_phys;
};

struct VbeInfo {
    bool available;
    uint16_t mode;          /* VBE mode id we selected */
    VbeModeInfo mode_info;
    char vendor[24];
    char product[36];
    uint16_t version;
    uint32_t video_mem_kb;
    uint32_t mode_count;
};

/* Queries the VBE controller and picks 640x480x32 (LFB).  Does not switch
 * modes; the shell decides when to. */
bool vbe_init();

/* Switches modes through the BIOS (real-mode trampoline). mode 0x03 = text. */
bool vbe_set_mode(uint16_t mode);

/* BIOS int 15h, E801: KB below 1 MiB and KB above 1 MiB.  Returns the raw AX
 * (AH != 0 means the call was refused). */
uint32_t bios_int15_e801(uint32_t* low_kb, uint32_t* ext_kb);

const VbeInfo& vbe_info();
uint16_t vbe_mode_id();

}  // namespace nova
