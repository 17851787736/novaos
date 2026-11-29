#include "console.hpp"
#include "gfx.hpp"
#include "kstd.hpp"

namespace nova {

Console con;

static void serial_init() {
    hw::outb(0x3F8 + 1, 0x00);  /* no interrupts */
    hw::outb(0x3F8 + 3, 0x80);  /* DLAB on */
    hw::outb(0x3F8 + 0, 0x01);  /* divisor low: 115200 baud */
    hw::outb(0x3F8 + 1, 0x00);
    hw::outb(0x3F8 + 3, 0x03);  /* 8N1 */
    hw::outb(0x3F8 + 2, 0xC7);  /* FIFO on, clear, 14-byte threshold */
    hw::outb(0x3F8 + 4, 0x03);
}

static void serial_putc(char c) {
    while (!(hw::inb(0x3F8 + 5) & 0x20)) {}
    hw::outb(0x3F8, (uint8_t)c);
}

void Console::init() {
    mem_ = reinterpret_cast<uint16_t*>(0xB8000);
    color_ = LightGray;
    rows_ = HEIGHT;
    gfx_ = false;
    serial_init();
    clear();
}

void Console::use_gfx(bool on) {
    if (on) {
        if (!gfx.init()) {
            gfx_ = false;
            rows_ = HEIGHT;
            mem_ = reinterpret_cast<uint16_t*>(0xB8000);
            return;
        }
        gfx_ = true;
        rows_ = gfx.mode().rows;
        row_ = col_ = 0;
    } else {
        gfx.deactivate();       /* stop the mouse overlay from poking the LFB */
        gfx_ = false;
        rows_ = HEIGHT;
        row_ = col_ = 0;
    }
    clear();
}

void Console::sync_cursor() {
    if (gfx_) return;
    /* Defensive clamp: every write path goes through here, so a bad row/col
     * can never push the hardware cursor past the text buffer. */
    if (row_ >= rows_) row_ = rows_ - 1;
    if (col_ >= WIDTH) col_ = WIDTH - 1;
    unsigned pos = row_ * WIDTH + col_;
    hw::outb(0x3D4, 0x0F);
    hw::outb(0x3D5, (uint8_t)(pos & 0xFF));
    hw::outb(0x3D4, 0x0E);
    hw::outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

void Console::plot(unsigned row, unsigned col, char ch, uint8_t attr) {
    if (gfx_) {
        gfx.draw_char((int)col, (int)row, ch,
                      Gfx::palette((uint8_t)(attr & 0x0F)),
                      Gfx::palette((uint8_t)(attr >> 4)));
        dirty_ = true;
    } else {
        mem_[row * WIDTH + col] = (uint16_t)((uint8_t)ch | ((uint16_t)attr << 8));
    }
}

void Console::clear() {
    if (gfx_) {
        gfx.clear(Gfx::palette((uint8_t)(color_ >> 4)));
    } else {
        for (unsigned i = 0; i < WIDTH * HEIGHT; ++i)
            mem_[i] = (uint16_t)(' ' | ((uint16_t)0x07 << 8));
    }
    row_ = col_ = 0;
    sync_cursor();
}

void Console::scroll() {
    if (gfx_) {
        uint32_t fb = gfx.mode().fb;
        unsigned pitch = gfx.mode().pitch;
        unsigned cell = gfx.mode().cell_h;
        unsigned keep = (rows_ - 1) * cell;
        unsigned pixels = gfx.mode().width;
        for (unsigned y = 0; y < keep; ++y) {
            uint32_t* dst = (uint32_t*)(fb + y * pitch);
            uint32_t* src = (uint32_t*)(fb + (y + cell) * pitch);
            for (unsigned x = 0; x < pixels; ++x) dst[x] = src[x];
        }
        gfx.fill_rect(0, (int)((rows_ - 1) * cell), gfx.mode().width, cell,
                      Gfx::palette((uint8_t)(color_ >> 4)));
    } else {
        for (unsigned i = 0; i < (HEIGHT - 1) * WIDTH; ++i)
            mem_[i] = mem_[i + WIDTH];
        for (unsigned i = (HEIGHT - 1) * WIDTH; i < HEIGHT * WIDTH; ++i)
            mem_[i] = (uint16_t)(' ' | ((uint16_t)0x07 << 8));
    }
    row_ = rows_ - 1;
}

void Console::newline() {
    col_ = 0;
    if (++row_ >= rows_) scroll();
}

void Console::putc(char c) {
    serial_putc(c);
    if (overlay_erase_) overlay_erase_();
    if (row_ >= rows_) row_ = rows_ - 1;
    if (col_ >= WIDTH) { col_ = 0; if (++row_ >= rows_) scroll(); }

    if (c == '\n') { newline(); sync_cursor(); flush(); return; }
    if (c == '\r') return;
    if (c == '\t') {
        for (int i = 0; i < 4; ++i) putc(' ');
        return;
    }
    if (c == '\b') {
        if (col_ > 0) --col_;
        else if (row_ > 0) { --row_; col_ = WIDTH - 1; }
        plot(row_, col_, ' ', (uint8_t)((color_ & 0x0F) | (color_ << 4)));
        sync_cursor();
        flush();
        return;
    }
    plot(row_, col_, c, color_);
    if (++col_ >= WIDTH) newline();
    sync_cursor();
    flush();
}

/* One blit per character would be wasteful when a whole screen is being
 * repainted (replay_text_buffer does 80x25 of them), so the present call is
 * explicit: plot() only marks the buffer dirty. */
void Console::flush() {
    if (gfx_ && dirty_ && !batch_) { dirty_ = false; gfx.present(); }
}

void Console::end_batch() {
    batch_ = false;
    if (gfx_ && dirty_) { dirty_ = false; gfx.present(); }
}

void Console::put_wide(uint32_t cp) {
    if (cp < 0x80) { putc((char)cp); return; }

    if (overlay_erase_) overlay_erase_();
    if (row_ >= rows_) row_ = rows_ - 1;
    if (col_ >= WIDTH) { col_ = 0; if (++row_ >= rows_) scroll(); }

    if (gfx_ && col_ + 2 <= WIDTH && row_ < rows_) {
        uint32_t fg = Gfx::palette((uint8_t)(color_ & 0x0F));
        uint32_t bg = Gfx::palette((uint8_t)(color_ >> 4));
        if (gfx.draw_glyph16((int)col_, (int)row_, cp, fg, bg)) {
            col_ += 2;
            if (col_ >= WIDTH) newline();
            dirty_ = true;
            sync_cursor();
            flush();
            return;
        }
    }
    /* text mode (or a codepoint outside the baked subset) */
    putc('?');
    sync_cursor();
}

void Console::replay_text_buffer(const uint16_t* cells, unsigned src_rows) {
    if (!gfx_ || !cells) return;
    unsigned rows = src_rows < rows_ ? src_rows : rows_;
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x < WIDTH; ++x) {
            uint16_t cell = cells[y * WIDTH + x];
            char ch = (char)(cell & 0xFF);
            uint8_t attr = (uint8_t)(cell >> 8);
            if (!ch) ch = ' ';
            plot(y, x, ch, attr);
        }
    dirty_ = true;
    flush();
    row_ = rows;
    if (row_ >= rows_) row_ = rows_ - 1;
    col_ = 0;
    sync_cursor();
}

void Console::blit_text(const uint16_t* cells, unsigned src_rows) {
    if (!cells || gfx_) return;
    unsigned rows = src_rows < rows_ ? src_rows : rows_;
    uint16_t* dst = reinterpret_cast<uint16_t*>(0xB8000);
    unsigned last = 0;
    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < WIDTH; ++x) {
            uint16_t cell = cells[y * WIDTH + x];
            dst[y * WIDTH + x] = cell;
            if ((cell & 0xFF) && (cell & 0xFF) != ' ') last = y;
        }
    }
    row_ = last + 1 < rows_ ? last + 1 : rows_ - 1;
    col_ = 0;
    sync_cursor();
}

void Console::write(const char* s) {
    write_utf8(s, (unsigned)kstd::strlen(s));
}

void Console::write_utf8(const char* s, unsigned n) {
    const char* end = s + n;
    while (s < end && *s) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) { if (c != '\r') putc(*s); ++s; continue; }

        int need;
        uint32_t cp;
        if ((c & 0xE0) == 0xC0) { need = 2; cp = c & 0x1Fu; }
        else if ((c & 0xF0) == 0xE0) { need = 3; cp = c & 0x0Fu; }
        else if ((c & 0xF8) == 0xF0) { need = 4; cp = c & 0x07u; }
        else { putc('?'); ++s; continue; }

        const char* p = s + 1;
        bool ok = p + (need - 1) <= end;
        for (int i = 1; i < need && ok; ++i) {
            if ((*p & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (uint32_t)(*p & 0x3F);
            ++p;
        }
        if (!ok) { putc('?'); ++s; continue; }

        /* keep the serial log in real UTF-8 so tests stay readable */
        for (const char* q = s; q < p; ++q) serial_putc(*q);
        put_wide(cp);
        s = p;
    }
}

void Console::write_dec(int32_t v) {
    char buf[12];
    int n = 0;
    if (v < 0) { putc('-'); v = -v; }
    if (v == 0) { putc('0'); return; }
    while (v > 0 && n < 11) { buf[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) putc(buf[--n]);
}

void Console::write_hex(uint32_t v) {
    bool lead = false;
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint8_t d = (uint8_t)((v >> shift) & 0xF);
        if (d || lead || shift == 0) {
            putc((char)(d < 10 ? '0' + d : 'a' + d - 10));
            lead = true;
        }
    }
}

void Console::write_hex64(uint64_t v) {
    write_hex((uint32_t)(v >> 32));
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint8_t d = (uint8_t)((v >> shift) & 0xF);
        putc((char)(d < 10 ? '0' + d : 'a' + d - 10));
    }
}

}  // namespace nova
