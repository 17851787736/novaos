#include "console.hpp"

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
    serial_init();
    clear();
}

void Console::sync_cursor() {
    /* Defensive clamp: every write path goes through here, so a bad row/col
     * can never push the hardware cursor (or a cell index) past the buffer. */
    if (row_ >= HEIGHT) row_ = HEIGHT - 1;
    if (col_ >= WIDTH) col_ = WIDTH - 1;
    unsigned pos = row_ * WIDTH + col_;
    hw::outb(0x3D4, 0x0F);
    hw::outb(0x3D5, (uint8_t)(pos & 0xFF));
    hw::outb(0x3D4, 0x0E);
    hw::outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

void Console::clear() {
    for (unsigned i = 0; i < WIDTH * HEIGHT; ++i)
        mem_[i] = (uint16_t)(' ' | ((uint16_t)0x07 << 8));
    row_ = col_ = 0;
    sync_cursor();
}

void Console::scroll() {
    for (unsigned i = 0; i < (HEIGHT - 1) * WIDTH; ++i)
        mem_[i] = mem_[i + WIDTH];
    for (unsigned i = (HEIGHT - 1) * WIDTH; i < HEIGHT * WIDTH; ++i)
        mem_[i] = (uint16_t)(' ' | ((uint16_t)0x07 << 8));
    row_ = HEIGHT - 1;
}

void Console::newline() {
    col_ = 0;
    if (++row_ >= HEIGHT) scroll();
}

void Console::putc(char c) {
    serial_putc(c);
    if (overlay_erase_) overlay_erase_();
    if (row_ >= HEIGHT) row_ = HEIGHT - 1;
    if (col_ >= WIDTH) { col_ = 0; if (++row_ >= HEIGHT) scroll(); }
    if (c == '\n') { newline(); sync_cursor(); return; }
    if (c == '\r') return;
    if (c == '\t') {
        for (int i = 0; i < 4; ++i) putc(' ');
        return;
    }
    if (c == '\b') {
        if (col_ > 0) --col_;
        else if (row_ > 0) { --row_; col_ = WIDTH - 1; }
        mem_[row_ * WIDTH + col_] = (uint16_t)(' ' | ((uint16_t)0x07 << 8));
        sync_cursor();
        return;
    }
    mem_[row_ * WIDTH + col_] = (uint16_t)((uint8_t)c | ((uint16_t)color_ << 8));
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
    /* pad the low half to 8 digits */
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint8_t d = (uint8_t)((v >> shift) & 0xF);
        putc((char)(d < 10 ? '0' + d : 'a' + d - 10));
    }
}

}  // namespace nova
