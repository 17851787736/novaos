#pragma once
#include <stdint.h>
#include "hw.hpp"

namespace nova {

/* 80x25 VGA text console, mirrored onto COM1 so it can be read over a serial line. */
class Console {
public:
    static const unsigned WIDTH = 80;
    static const unsigned HEIGHT = 25;

    enum Color : uint8_t {
        Black = 0, Blue, Green, Cyan, Red, Magenta, Brown, LightGray,
        DarkGray, LightBlue, LightGreen, LightCyan, LightRed, LightMagenta,
        Yellow, White
    };

    void init();
    void clear();
    void putc(char c);
    void write(const char* s);
    void write_hex(uint32_t v);
    void write_hex64(uint64_t v);
    void write_dec(int32_t v);
    void set_color(uint8_t c) { color_ = c; }
    /* Called before every character so a text-mode overlay (the mouse pointer)
     * restores the cell it was hiding.  Without this the pointer would eat
     * one glyph of every line printed underneath it. */
    using OverlayErase = void (*)();
    void set_overlay_erase(OverlayErase fn) { overlay_erase_ = fn; }
    uint8_t color() const { return color_; }
    unsigned row() const { return row_; }

    Console& operator<<(const char* s) { write(s); return *this; }
    Console& operator<<(char c) { putc(c); return *this; }
    Console& operator<<(int v) { write_dec(v); return *this; }
    Console& operator<<(unsigned v) { write_dec((int32_t)v); return *this; }

private:
    uint16_t* mem_ = nullptr;
    unsigned row_ = 0, col_ = 0;
    uint8_t color_ = LightGray;
    OverlayErase overlay_erase_ = nullptr;

    void newline();
    void scroll();
    void sync_cursor();
};

extern Console con;

}  // namespace nova
