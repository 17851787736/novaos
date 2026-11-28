#include "keyboard.hpp"
#include "hw.hpp"

namespace nova {

Keyboard kbd;

namespace {

/* Scan code set 1 -> ASCII, US layout. Index is the make code. */
const char kNormal[128] = {
    0,   27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,  'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,  '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
};

const char kShifted[128] = {
    0,   27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,  'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,  '|',  'Z', 'X', 'C', 'V',
    'B', 'N', 'M', '<', '>', '?', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
};

}  // namespace

void Keyboard::init() {
    /* drain any stale bytes so the first key is not a leftover */
    while (hw::inb(0x64) & 0x01) (void)hw::inb(0x60);
    
}

void Keyboard::push(int code) {
    unsigned next = (head_ + 1) % kBufferSize;
    if (next == tail_) return;      /* drop on overflow */
    buffer_[head_] = code;
    head_ = next;
    (void)next;
}

void Keyboard::on_irq() {
    uint8_t status = hw::inb(0x64);
    if (!(status & 0x01)) return;
    handle_scancode(hw::inb(0x60));
}

void Keyboard::handle_scancode(uint8_t code) {
    if (code == 0xE0) { extended_ = true; return; }
    if (code == 0xE1) { extended_ = false; return; }

    bool release = (code & 0x80) != 0;
    uint8_t make = (uint8_t)(code & 0x7F);

    if (extended_) {
        if (!release) {
            switch (make) {
                case 0x48: push(KeyUp); break;
                case 0x50: push(KeyDown); break;
                case 0x4B: push(KeyLeft); break;
                case 0x4D: push(KeyRight); break;
                case 0x53: push(KeyDelete); break;
                case 0x47: push(KeyHome); break;
                case 0x4F: push(KeyEnd); break;
                case 0x49: push(KeyPageUp); break;
                case 0x51: push(KeyPageDown); break;
                case 0x1C: push('\n'); break;
                case 0x35: push('/'); break;
                default: break;
            }
        }
        extended_ = false;
        return;
    }

    switch (make) {
        case 0x2A: case 0x36: shift_ = !release; return;
        case 0x1D: ctrl_ = !release; return;
        case 0x38: alt_ = !release; return;
        case 0x3A:
            if (!release) caps_ = !caps_;
            return;
        default: break;
    }
    if (release) return;

    char c = shift_ ? kShifted[make] : kNormal[make];
    if (caps_) {
        /* caps lock flips letter case only */
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        else if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    }
    if (c && ctrl_) {
        /* Ctrl+letter becomes its ASCII control code (Ctrl-C = 3, Ctrl-L = 12) */
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) c = (char)(c & 0x1F);
    }
    if (c) push((int)(unsigned char)c);
}

int Keyboard::get() {
    if (head_ != tail_) {
        int code = buffer_[tail_];
        tail_ = (tail_ + 1) % kBufferSize;
        return code;
    }
    /* serial console doubles as an input device, which also makes it testable */
    if (hw::inb(0x3F8 + 5) & 0x01) {
        char c = (char)hw::inb(0x3F8);
        if (c == '\r') c = '\n';
        return (int)(unsigned char)c;
    }
    return KeyNone;
}

}  // namespace nova
