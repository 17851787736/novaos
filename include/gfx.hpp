#pragma once
#include <stdint.h>

namespace nova {

struct GfxMode {
    bool active = false;
    uint32_t fb = 0;
    uint32_t pitch = 0;      /* bytes per scanline */
    uint16_t width = 0, height = 0;
    uint8_t bpp = 0;         /* only 32bpp is accelerated here */
    uint16_t cell_w = 8, cell_h = 16;
    uint16_t cols = 0, rows = 0;
};

/* Linear framebuffer drawing.  Everything is little-endian 0x00RRGGBB. */
class Gfx {
public:
    bool init();                     /* from the VBE mode info, after set_mode */
    const GfxMode& mode() const { return m_; }
    bool active() const { return m_.active; }
    uint32_t* buffer() const { return buf_; }

    /* Everything is drawn into an off-screen buffer and copied to the real
     * framebuffer by present(), so a frame never shows half-drawn content. */
    void present();
    void deactivate() { m_.active = false; }
    void scroll_up(int pixels, uint32_t fill);

    void clear(uint32_t rgb);
    void pixel(int x, int y, uint32_t rgb);
    uint32_t pixel_at(int x, int y) const;
    void fill_rect(int x, int y, int w, int h, uint32_t rgb);
    void line(int x0, int y0, int x1, int y1, uint32_t rgb);
    void frame_rect(int x, int y, int w, int h, uint32_t rgb);

    void draw_char(int col, int row, char ch, uint32_t fg, uint32_t bg);
    void draw_text(int col, int row, const char* text, uint32_t fg, uint32_t bg);
    /* 16x16 CJK / full-width glyph; returns false when the codepoint is not
     * in the baked subset (the console then falls back to '?'). */
    bool draw_glyph16(int col, int row, uint32_t cp, uint32_t fg, uint32_t bg);

    /* Save/restore a rectangle for overlay drawing (the mouse pointer). */
    bool save(int x, int y, int w, int h, uint32_t* out);
    void restore(int x, int y, int w, int h, const uint32_t* in);

    static uint32_t palette(uint8_t index);   /* 16-colour VGA palette as RGB */
    static int text_width() { return 8; }
    static int text_height() { return 16; }

private:
    GfxMode m_;
    uint32_t* buf_ = nullptr;    /* back buffer, fixed physical page */

    uint32_t* at(int x, int y) { return buf_ + (uint32_t)y * m_.width + (uint32_t)x; }
    const uint32_t* at(int x, int y) const { return buf_ + (uint32_t)y * m_.width + (uint32_t)x; }
};

extern Gfx gfx;

}  // namespace nova
