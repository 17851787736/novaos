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
};

class Keyboard {
public:
    void init();
    void on_irq();        /* called from the IRQ1 handler */
    int get();            /* next key or KeyNone; does not block */
    bool shift() const { return shift_; }
    bool ctrl() const { return ctrl_; }

private:
    static const unsigned kBufferSize = 256;
    int buffer_[kBufferSize] = {};
    unsigned head_ = 0, tail_ = 0;

    bool shift_ = false, ctrl_ = false, alt_ = false, caps_ = false;
    bool extended_ = false;

    void push(int code);
    void handle_scancode(uint8_t code);
};

extern Keyboard kbd;

}  // namespace nova
