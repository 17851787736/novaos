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
    gw_ = ((int)m_.width + kCell - 1) / kCell;
    gh_ = ((int)m_.height + kCell - 1) / kCell;
    if (gw_ > kMaxCellsX) gw_ = kMaxCellsX;
    if (gh_ > kMaxCellsY) gh_ = kMaxCellsY;
    cx0_ = cy0_ = 0;
    cx1_ = (int)m_.width;
    cy1_ = (int)m_.height;
    damage_all();
    return true;
}

void Gfx::set_clip(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)m_.width) w = (int)m_.width - x;
    if (y + h > (int)m_.height) h = (int)m_.height - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    cx0_ = x; cy0_ = y; cx1_ = x + w; cy1_ = y + h;
}

void Gfx::clear_clip() { cx0_ = 0; cy0_ = 0; cx1_ = m_.width; cy1_ = m_.height; }

void Gfx::mark(int x0, int y0, int x1, int y1) {
    if (x1 < 0 || y1 < 0 || x0 >= (int)m_.width || y0 >= (int)m_.height) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= (int)m_.width) x1 = (int)m_.width - 1;
    if (y1 >= (int)m_.height) y1 = (int)m_.height - 1;
    int gx0 = x0 / kCell, gx1 = x1 / kCell, gy0 = y0 / kCell, gy1 = y1 / kCell;
    for (int gy = gy0; gy <= gy1; ++gy) {
        uint8_t* row = dirty_ + (size_t)gy * gw_;
        for (int gx = gx0; gx <= gx1; ++gx) row[gx] = 1;
    }
}

void Gfx::damage_all() {
    for (int i = 0; i < gw_ * gh_; ++i) dirty_[i] = 1;
}

void Gfx::damage(int x, int y, int w, int h) { mark(x, y, x + w - 1, y + h - 1); }

void Gfx::blit(int x, int y, int w, int h) {
    for (int row = 0; row < h; ++row) {
        uint32_t* dst = (uint32_t*)(m_.fb + (uint32_t)(y + row) * m_.pitch) + x;
        const uint32_t* src = buf_ + (size_t)(y + row) * m_.width + x;
        for (int i = 0; i < w; ++i) dst[i] = src[i];
    }
}

void Gfx::present() {
    if (!m_.active || !buf_) return;
    ++presents_;
    last_bytes_ = 0;
    last_rects_ = 0;
    for (int gy = 0; gy < gh_; ++gy) {
        int gx = 0;
        uint8_t* drow = dirty_ + (size_t)gy * gw_;
        while (gx < gw_) {
            while (gx < gw_ && !drow[gx]) ++gx;
            if (gx >= gw_) break;
            int start = gx;
            while (gx < gw_ && drow[gx]) ++gx;
            int px = start * kCell;
            int pw = (gx - start) * kCell;
            if (px + pw > (int)m_.width) pw = (int)m_.width - px;
            int py = gy * kCell;
            int ph = kCell;
            if (py + ph > (int)m_.height) ph = (int)m_.height - py;
            blit(px, py, pw, ph);
            last_bytes_ += (uint32_t)(pw * ph * 4);
            ++last_rects_;
        }
    }
    for (int i = 0; i < gw_ * gh_; ++i) dirty_[i] = 0;
}

void Gfx::present_full() {
    if (!m_.active || !buf_) return;
    ++presents_;
    last_bytes_ = (uint32_t)m_.width * m_.height * 4;
    last_rects_ = 1;
    blit(0, 0, m_.width, m_.height);
    for (int i = 0; i < gw_ * gh_; ++i) dirty_[i] = 0;
}

void Gfx::scroll_up(int pixels, uint32_t fill) {
    if (!m_.active || !buf_) return;
    if (pixels <= 0 || pixels >= (int)m_.height) { clear(fill); return; }
    damage_all();
    uint32_t words = (uint32_t)(m_.height - pixels) * m_.width;
    const uint32_t* src = buf_ + (uint32_t)pixels * m_.width;
    uint32_t* dst = buf_;
    for (uint32_t i = 0; i < words; ++i) dst[i] = src[i];
    fill_rect(0, (int)m_.height - pixels, (int)m_.width, pixels, fill);
}

void Gfx::clear(uint32_t rgb) {
    if (!m_.active) return;
    damage_all();
    for (uint16_t y = 0; y < m_.height; ++y) {
        uint32_t* row = at(0, y);
        for (uint16_t x = 0; x < m_.width; ++x) row[x] = rgb;
    }
}

void Gfx::pixel(int x, int y, uint32_t rgb) {
    if (!m_.active || x < cx0_ || y < cy0_ || x >= cx1_ || y >= cy1_) return;
    *at(x, y) = rgb;
    mark(x, y, x, y);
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
    if (x < cx0_) { w -= cx0_ - x; x = cx0_; }
    if (y < cy0_) { h -= cy0_ - y; y = cy0_; }
    if (x + w > cx1_) w = cx1_ - x;
    if (y + h > cy1_) h = cy1_ - y;
    if (w <= 0 || h <= 0) return;
    mark(x, y, x + w - 1, y + h - 1);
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
    int bx = col * m_.cell_w;
    int by = row * m_.cell_h;
    if (bx >= cx1_ || by >= cy1_ || bx + m_.cell_w <= cx0_ || by + m_.cell_h <= cy0_) return;
    mark(bx, by, bx + m_.cell_w - 1, by + m_.cell_h - 1);
    for (int y = 0; y < m_.cell_h; ++y) {
        int py = by + y;
        if (py < cy0_ || py >= cy1_) continue;
        uint8_t bits = glyph[y];
        uint32_t* dst = at(bx, py);
        for (int x = 0; x < m_.cell_w; ++x)
            if (bx + x >= cx0_ && bx + x < cx1_)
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
    mark(x0, y0, x0 + 15, y0 + 15);
    for (int y = 0; y < 16; ++y) {
        int py = y0 + y;
        if (py < cy0_ || py >= cy1_) continue;
        uint16_t bits = g->rows[y];
        for (int x = 0; x < 16; ++x)
            pixel(x0 + x, py, (bits & (1u << (15 - x))) ? fg : bg);
    }
    return true;
}

void Gfx::draw_text(int col, int row, const char* text, uint32_t fg, uint32_t bg) {
    int x0 = col * m_.cell_w;
    int x1 = x0;
    for (int i = 0; text[i]; ++i) x1 += m_.cell_w;   /* conservative: every byte is one cell */
    if (x1 <= cx0_ || x0 >= cx1_) return;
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
    mark(x, y, x + w - 1, y + h - 1);
    for (int row = 0; row < h; ++row) {
        uint32_t* dst = at(x, y + row);
        for (int col = 0; col < w; ++col) dst[col] = in[row * w + col];
    }
}

}  // namespace nova
