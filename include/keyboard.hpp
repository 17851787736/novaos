#pragma once
#include <stdint.h>

namespace nova {

/* Values >= 0x100 are non-printable keys returned by Keyboard::get(). */
enum Key : int {
    KeyNone    = -1,
    KeyUp      = 0x101,
    KeyDown    = 0x102,
    KeyLeft    = 0x103,
    KeyRight   = 0x104,
    KeyDelete  = 0x105,
    KeyHome    = 0x106,
    KeyEnd     = 0x107,
    KeyPageUp  = 0x108,
    KeyPageDown= 0x109,
    KeyEsc     = 0x10A,
    KeyCtrlL   = 0x10B,
    KeyCtrlR   = 0x10C,
    KeyAlt     = 0x10D,
    KeyInsert  = 0x10E,
    KeyF1      = 0x120,          /* F1..F10 are 0x120..0x129 */
    KeyF10     = 0x129,
};

/* Diagnostics snapshot, printed by the `kbd` command. */
struct KbdInfo {
    uint8_t status;        /* last read of port 0x64 */
    uint8_t last_code;     /* last scancode seen */
    uint32_t events;       /* scancodes processed */
    uint32_t dropped;      /* bytes lost because the buffer was full */
    bool ready;            /* 0xF4 (enable scanning) was acknowledged */
    bool scan_enabled;
    bool translation;      /* 8042 is translating set 2 -> set 1 */
    uint32_t makes;        /* make (press) codes */
    uint32_t breaks;       /* break (release) codes */
    uint32_t ghosts;       /* 0xFF / 0x00 bytes thrown away */
    uint32_t uart_bytes;   /* bytes actually read from COM1 */
    uint32_t uart_junk;    /* of those: 0x00 / 0xFF phantom bytes */
    uint8_t in_log[16];    /* last COM1 bytes, ring */
    uint8_t in_n;
    uint8_t in_head;
    uint8_t log[16];       /* last scancodes, ring */
    uint8_t log_n;         /* how many valid entries in log */
    uint8_t log_head;
};

class Keyboard {
public:
    bool init();          /* true if the controller answered our setup */
    void on_irq();        /* called from the IRQ1 handler */
    int get();            /* next key or KeyNone; does not block */
    bool shift() const { return shift_; }
    bool ctrl() const { return ctrl_; }
    bool numlock() const { return num_; }
    const KbdInfo& info() const { return info_; }
    void note_uart_byte(uint8_t b);
    void set_leds();

private:
    static const unsigned kBufferSize = 256;
    uint8_t last_make_ = 0;   /* previous make code, for the stuck-key guard */
    uint8_t repeat_ = 0;
    char flood_char_ = 0;     /* same character repeated suspiciously fast */
    uint8_t flood_count_ = 0;
    uint32_t flood_tick_ = 0;
    int buffer_[kBufferSize] = {};
    unsigned head_ = 0, tail_ = 0;

    bool shift_ = false, ctrl_ = false, alt_ = false, caps_ = false, num_ = false;
    bool extended_ = false;
    bool pending_prefix_ = false;
    KbdInfo info_ = {};

    void push(int code);
    void handle_scancode(uint8_t code);
};

extern Keyboard kbd;

}  // namespace nova
