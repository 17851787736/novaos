#include "console.hpp"
#include "gfx.hpp"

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

    if (c == '\n') { newline(); sync_cursor(); return; }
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
        return;
    }
    plot(row_, col_, c, color_);
    if (++col_ >= WIDTH) newline();
    sync_cursor();
}

void Console::write(const char* s) {
    while (*s) putc(*s++);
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
