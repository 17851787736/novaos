#include "gfx.hpp"
#include "font16x16.hpp"
#include "font8x16.hpp"
#include "kstd.hpp"
#include "vbe.hpp"

namespace nova {

Gfx gfx;

namespace {

const uint32_t kPalette[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
    0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
    0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

}  // namespace

uint32_t Gfx::palette(uint8_t index) { return kPalette[index & 0x0F]; }

/* The back buffer lives at a fixed physical address instead of .bss: 800x600x32
 * is 1.9 MiB and growing .bss again would run into the kernel stack. */
constexpr uint32_t kBackPhys = 0x00400000;

bool Gfx::init() {
    const VbeInfo& info = vbe_info();
    m_ = GfxMode();
    if (!info.available || !info.mode_info.fb_phys) return false;
    if (info.mode_info.bpp != 32) return false;
    m_.active = true;
    m_.fb = info.mode_info.fb_phys;
    m_.pitch = info.mode_info.pitch;
    m_.width = info.mode_info.width;
    m_.height = info.mode_info.height;
    m_.bpp = info.mode_info.bpp;
    buf_ = reinterpret_cast<uint32_t*>(kBackPhys);
    m_.cols = (uint16_t)(m_.width / m_.cell_w);
    m_.rows = (uint16_t)(m_.height / m_.cell_h);
    return true;
}

void Gfx::present() {
    if (!m_.active || !buf_) return;
    for (uint16_t y = 0; y < m_.height; ++y) {
        uint32_t* dst = (uint32_t*)(m_.fb + (uint32_t)y * m_.pitch);
        const uint32_t* src = buf_ + (size_t)y * m_.width;
        for (uint16_t x = 0; x < m_.width; ++x) dst[x] = src[x];
    }
}

void Gfx::scroll_up(int pixels, uint32_t fill) {
    if (!m_.active || !buf_) return;
    if (pixels <= 0 || pixels >= (int)m_.height) { clear(fill); return; }
    uint32_t words = (uint32_t)(m_.height - pixels) * m_.width;
    const uint32_t* src = buf_ + (uint32_t)pixels * m_.width;
    uint32_t* dst = buf_;
    for (uint32_t i = 0; i < words; ++i) dst[i] = src[i];
    fill_rect(0, (int)m_.height - pixels, (int)m_.width, pixels, fill);
}

void Gfx::clear(uint32_t rgb) {
    if (!m_.active) return;
    for (uint16_t y = 0; y < m_.height; ++y) {
        uint32_t* row = at(0, y);
        for (uint16_t x = 0; x < m_.width; ++x) row[x] = rgb;
    }
}

void Gfx::pixel(int x, int y, uint32_t rgb) {
    if (!m_.active || x < 0 || y < 0 || x >= (int)m_.width || y >= (int)m_.height) return;
    *at(x, y) = rgb;
}

uint32_t Gfx::pixel_at(int x, int y) const {
    if (!m_.active || x < 0 || y < 0 || x >= (int)m_.width || y >= (int)m_.height) return 0;
    return *at(x, y);
}

void Gfx::fill_rect(int x, int y, int w, int h, uint32_t rgb) {
    if (!m_.active) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)m_.width) w = (int)m_.width - x;
    if (y + h > (int)m_.height) h = (int)m_.height - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; ++row) {
        uint32_t* dst = at(x, y + row);
        for (int col = 0; col < w; ++col) dst[col] = rgb;
    }
}

void Gfx::line(int x0, int y0, int x1, int y1, uint32_t rgb) {
    int dx = x1 - x0, dy = y1 - y0;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    for (;;) {
        pixel(x0, y0, rgb);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

void Gfx::frame_rect(int x, int y, int w, int h, uint32_t rgb) {
    line(x, y, x + w - 1, y, rgb);
    line(x, y + h - 1, x + w - 1, y + h - 1, rgb);
    line(x, y, x, y + h - 1, rgb);
    line(x + w - 1, y, x + w - 1, y + h - 1, rgb);
}

void Gfx::draw_char(int col, int row, char ch, uint32_t fg, uint32_t bg) {
    if (!m_.active) return;
    unsigned code = (unsigned char)ch;
    if (code < 32 || code > 127) code = '?';
    const uint8_t* glyph = kFont8x16[code - 32];
    int x0 = col * m_.cell_w;
    int y0 = row * m_.cell_h;
    for (int y = 0; y < m_.cell_h; ++y) {
        uint8_t bits = glyph[y];
        uint32_t* dst = at(x0, y0 + y);
        for (int x = 0; x < m_.cell_w; ++x)
            dst[x] = (bits & (0x80 >> x)) ? fg : bg;
    }
}

bool Gfx::draw_glyph16(int col, int row, uint32_t cp, uint32_t fg, uint32_t bg) {
    int lo = 0, hi = (int)kGlyph16Count - 1;
    const Glyph16* g = nullptr;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (kGlyphs16[mid].cp == cp) { g = &kGlyphs16[mid]; break; }
        if (kGlyphs16[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    if (!g) return false;

    int x0 = col * text_width();
    int y0 = row * text_height();
    /* two text cells wide: 16x16 pixels, no gap */
    for (int y = 0; y < 16; ++y) {
        uint16_t bits = g->rows[y];
        for (int x = 0; x < 16; ++x)
            pixel(x0 + x, y0 + y, (bits & (1u << (15 - x))) ? fg : bg);
    }
    return true;
}

void Gfx::draw_text(int col, int row, const char* text, uint32_t fg, uint32_t bg) {
    for (int i = 0; text[i]; ++i) draw_char(col + i, row, text[i], fg, bg);
}

bool Gfx::save(int x, int y, int w, int h, uint32_t* out) {
    if (!m_.active || !out) return false;
    if (x < 0 || y < 0 || x + w > (int)m_.width || y + h > (int)m_.height) return false;
    for (int row = 0; row < h; ++row) {
        const uint32_t* src = at(x, y + row);
        for (int col = 0; col < w; ++col) out[row * w + col] = src[col];
    }
    return true;
}

void Gfx::restore(int x, int y, int w, int h, const uint32_t* in) {
    if (!m_.active || !in) return;
    if (x < 0 || y < 0 || x + w > (int)m_.width || y + h > (int)m_.height) return;
    for (int row = 0; row < h; ++row) {
        uint32_t* dst = at(x, y + row);
        for (int col = 0; col < w; ++col) dst[col] = in[row * w + col];
    }
}

}  // namespace nova
