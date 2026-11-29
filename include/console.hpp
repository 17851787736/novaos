#pragma once
#include <stdint.h>
#include "hw.hpp"

namespace nova {

/* Console: 80x25 VGA text, or 80x30 on the VBE 640x480 framebuffer.
 * Output is mirrored to COM1 either way. */
class Console {
public:
    static const unsigned WIDTH = 80;
    static const unsigned HEIGHT = 25;      /* text-mode rows */

    enum Color : uint8_t {
        Black = 0, Blue, Green, Cyan, Red, Magenta, Brown, LightGray,
        DarkGray, LightBlue, LightGreen, LightCyan, LightRed, LightMagenta,
        Yellow, White
    };

    void init();
    void clear();
    void putc(char c);
    void write(const char* s);
    /* Bounded UTF-8 writer: used for file contents (skips CR, keeps CJK). */
    void write_utf8(const char* s, unsigned n);
    /* Draws one decoded codepoint: ASCII via the 8x16 font, CJK via the
     * 16x16 subset (graphics mode only). */
    void put_wide(uint32_t cp);
    void write_hex(uint32_t v);
    void write_hex64(uint64_t v);
    void write_dec(int32_t v);
    void set_color(uint8_t c) { color_ = c; }
    uint8_t color() const { return color_; }
    unsigned row() const { return row_; }
    unsigned rows() const { return rows_; }
    void set_cursor(unsigned row, unsigned col) { row_ = row; col_ = col; sync_cursor(); }
    bool gfx_mode() const { return gfx_; }

    /* Switch backends.  The caller performs the actual VBE mode change;
     * this only re-initialises the drawing surface. */
    void use_gfx(bool on);

    /* Re-draw the 80x25 VGA text buffer into the framebuffer, so switching to
     * graphics leaves the screen readable instead of blank. */
    void replay_text_buffer(const uint16_t* cells, unsigned src_rows);
    /* Put a saved text-mode screen back into 0xB8000 (used when coming out of
     * graphics mode) and leave the cursor on a fresh line. */
    void blit_text(const uint16_t* cells, unsigned src_rows);

    /* Called before every character so an overlay (the mouse pointer) puts
     * back what it was hiding. */
    using OverlayErase = void (*)();
    void set_overlay_erase(OverlayErase fn) { overlay_erase_ = fn; }

    /* Graphics mode repaints the whole framebuffer per character, which is
     * fine for a prompt but painful for a full page.  Between begin_batch()
     * and end_batch() the present is deferred to one blit. */
    void begin_batch() { batch_ = true; }
    void end_batch();

    Console& operator<<(const char* s) { write(s); return *this; }
    Console& operator<<(char c) { putc(c); return *this; }
    Console& operator<<(int v) { write_dec(v); return *this; }
    Console& operator<<(unsigned v) { write_dec((int32_t)v); return *this; }

private:
    uint16_t* mem_ = nullptr;
    unsigned row_ = 0, col_ = 0;
    unsigned rows_ = HEIGHT;
    uint8_t color_ = LightGray;
    bool gfx_ = false;
    bool dirty_ = false;
    bool batch_ = false;
    void flush();
    OverlayErase overlay_erase_ = nullptr;

    void newline();
    void scroll();
    void sync_cursor();
    void plot(unsigned row, unsigned col, char ch, uint8_t attr);
};

extern Console con;

}  // namespace nova
