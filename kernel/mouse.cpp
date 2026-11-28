#include "mouse.hpp"
#include "hw.hpp"
#include "kstd.hpp"
#include "gfx.hpp"

namespace nova {

Mouse mouse;

namespace {

const uint16_t kPs2Data = 0x60;
const uint16_t kPs2Status = 0x64;
const uint16_t kPs2Command = 0x64;

const uint8_t kStatusOutputFull = 0x01;
const uint8_t kStatusInputFull = 0x02;

bool wait_input_empty() {
    for (uint32_t i = 0; i < 200000; ++i)
        if (!(hw::inb(kPs2Status) & kStatusInputFull)) return true;
    return false;
}

bool wait_output_full() {
    for (uint32_t i = 0; i < 200000; ++i)
        if (hw::inb(kPs2Status) & kStatusOutputFull) return true;
    return false;
}

void flush_output() {
    for (uint32_t i = 0; i < 64; ++i) {
        if (!(hw::inb(kPs2Status) & kStatusOutputFull)) return;
        hw::inb(kPs2Data);
    }
}

bool kbc_command(uint8_t cmd) {
    if (!wait_input_empty()) return false;
    hw::outb(kPs2Command, cmd);
    return true;
}

bool kbc_write_data(uint8_t value) {
    if (!wait_input_empty()) return false;
    hw::outb(kPs2Data, value);
    return true;
}

/* Send one byte to the auxiliary (mouse) device and wait for its ACK. */
bool mouse_command(uint8_t value) {
    flush_output();
    if (!kbc_command(0xD4)) return false;      /* next byte goes to the aux port */
    if (!kbc_write_data(value)) return false;
    if (!wait_output_full()) return false;
    uint8_t ack = hw::inb(kPs2Data);
    return ack == 0xFA;
}

}  // namespace

bool Mouse::init() {
    init_stage_ = 0;
    /* Same reason as the keyboard: the IRQ12 handler would otherwise consume
     * the ACK bytes this handshake polls for. */
    hw::interrupts_off();
    /* 8042: enable the auxiliary port and its interrupt. */
    init_stage_ = 1;
    if (!kbc_command(0xA8)) return false;      /* enable auxiliary device */
    /* Read-modify-write the configuration byte.  If the controller does not
     * answer the read (some emulators are picky right after keyboard setup),
     * fall back to a sane default instead of failing the whole driver. */
    init_stage_ = 2;
    uint8_t config = 0x45;                     /* translation + both IRQs */
    if (kbc_command(0x20) && wait_output_full()) {
        config = hw::inb(kPs2Data);
    } else {
        init_stage_ = 92;                      /* remember the fallback */
        flush_output();
    }
    config |= 0x02;                            /* aux interrupt on */
    config &= (uint8_t)~0x20;                  /* aux clock enabled */
    config |= 0x01;                            /* keyboard interrupt on */
    if (kbc_command(0x60)) {                   /* write config byte */
        kbc_write_data(config);
    }

    init_stage_ = 3;
    flush_output();
    if (!mouse_command(0xFF)) return false;    /* reset */
    init_stage_ = 4;
    if (!wait_output_full()) return false;
    uint8_t self_test = hw::inb(kPs2Data);
    if (self_test != 0xAA) {
        /* Some emulated controllers skip the BAT result; keep going. */
    }
    init_stage_ = 5;
    flush_output();
    if (!mouse_command(0xF6)) return false;    /* set defaults */
    init_stage_ = 6;
    if (!mouse_command(0xF3)) return false;    /* set sample rate... */
    if (!mouse_command(100)) return false;     /* ...to 100 Hz */
    /* 0xE8 (set resolution) takes a data byte of its own; skipping it keeps
     * the handshake in sync, which is what actually matters here. */
    init_stage_ = 8;
    if (!mouse_command(0xF4)) return false;    /* enable data reporting */
    init_stage_ = 0;
    hw::interrupts_on();

    ready_ = true;
    state_ = {kWidth / 2, kHeight / 2, false, false, false};
    return true;
}

void Mouse::on_irq() {
    ++irqs_;
    uint8_t status = hw::inb(kPs2Status);
    if (!(status & kStatusOutputFull)) return;
    if (!(status & 0x20)) return;          /* byte belongs to the keyboard */
    process(hw::inb(kPs2Data));
}

/* Belt and braces: some controllers drop the aux interrupt edge, so the
 * shell polls this between keystrokes. */
void Mouse::poll() {
    for (int i = 0; i < 16; ++i) {
        uint8_t status = hw::inb(kPs2Status);
        if (!(status & kStatusOutputFull) || !(status & 0x20)) return;
        process(hw::inb(kPs2Data));
    }
}

void Mouse::process(uint8_t byte) {
    if (!ready_) return;
    if (index_ == 0 && !(byte & 0x08)) return;  /* first byte must have bit 3 set */

    packet_[index_++] = byte;
    if (index_ < 3) return;
    index_ = 0;
    ++packets_;

    uint8_t flags = packet_[0];
    if (flags & 0xC0) return;                   /* X/Y overflow: drop the packet */

    int dx = (int8_t)packet_[1];
    int dy = (int8_t)packet_[2];

    state_.left = (flags & 0x01) != 0;
    state_.right = (flags & 0x02) != 0;
    state_.middle = (flags & 0x04) != 0;

    /* Classic 2:1 mouse acceleration, then clamp to the virtual screen. */
    state_.x += dx + (dx > 0 ? dx / 2 : dx / 2);
    state_.y -= dy + (dy > 0 ? dy / 2 : dy / 2);
    /* follow the active framebuffer instead of the 640x480 assumption */
    int mx = gfx.active() ? (int)gfx.mode().width - 1 : kWidth - 1;
    int my = gfx.active() ? (int)gfx.mode().height - 1 : kHeight - 1;
    if (state_.x < 0) state_.x = 0;
    if (state_.y < 0) state_.y = 0;
    if (state_.x > mx) state_.x = mx;
    if (state_.y > my) state_.y = my;
    draw();
}

void Mouse::move_to(int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > kWidth - 1) x = kWidth - 1;
    if (y > kHeight - 1) y = kHeight - 1;
    state_.x = x;
    state_.y = y;
    draw();
}

void Mouse::restore() {
    if (gfx.active()) {
        if (ptr_valid_) {
            gfx.restore(ptr_x_, ptr_y_, kPtrW, kPtrH, saved_pixels_);
            ptr_valid_ = false;
        }
        return;
    }
    if (cursor_col_ < 0) return;
    uint16_t* vga = reinterpret_cast<uint16_t*>(0xB8000);
    vga[cursor_row_ * 80 + cursor_col_] = saved_cell_;
    cursor_col_ = cursor_row_ = -1;
}

namespace {
/* 8x12 arrow: 1 = white fill, 2 = dark outline, 0 = transparent */
const uint8_t kArrow[12][8] = {
    {1,0,0,0,0,0,0,0},
    {1,1,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0},
    {1,2,2,1,0,0,0,0},
    {1,2,2,2,1,0,0,0},
    {1,2,2,2,2,1,0,0},
    {1,2,2,2,2,2,1,0},
    {1,2,2,2,2,2,2,1},
    {1,2,2,2,1,1,1,1},
    {1,2,1,2,1,0,0,0},
    {1,1,0,1,2,1,0,0},
    {0,0,0,0,1,1,0,0},
};
}  // namespace

void Mouse::draw() {
    if (gfx.active()) {
        int x = state_.x, y = state_.y;
        int mx = (int)gfx.mode().width - kPtrW, my = (int)gfx.mode().height - kPtrH;
        if (x > mx) x = mx;
        if (y > my) y = my;
        if (ptr_valid_ && x == ptr_x_ && y == ptr_y_) return;
        restore();
        if (!gfx.save(x, y, kPtrW, kPtrH, saved_pixels_)) return;
        (void)0;
        for (int row = 0; row < 12; ++row)
            for (int col = 0; col < 8; ++col) {
                uint8_t kind = kArrow[row][col];
                if (!kind) continue;
                uint32_t rgb = (kind == 1) ? 0xFFFFFF : 0x000000;
                gfx.pixel(x + col, y + row, rgb);
            }
        ptr_x_ = x;
        ptr_y_ = y;
        ptr_valid_ = true;
        gfx.present();
        return;
    }

    uint16_t* vga = reinterpret_cast<uint16_t*>(0xB8000);
    int col = state_.x / 8;
    int row = state_.y / 16;
    if (col > 79) col = 79;
    if (row > 24) row = 24;
    if (col == cursor_col_ && row == cursor_row_) return;

    restore();
    saved_cell_ = vga[row * 80 + col];
    /* Reverse video on the glyph that is already there.  We cannot use the
     * 0xDB full-block character: the CJK font we load replaces the VGA glyph
     * table, so 0xDB has no bitmap here and the "cursor" came out as a plain
     * grey rectangle.  Swapping fg/bg keeps the character readable. */
    uint8_t old_attr = (uint8_t)(saved_cell_ >> 8);
    uint8_t attr = (uint8_t)(((old_attr & 0x0F) << 4) | (old_attr >> 4));
    vga[row * 80 + col] = (uint16_t)((saved_cell_ & 0xFF) | ((uint16_t)attr << 8));
    cursor_col_ = col;
    cursor_row_ = row;
}

void Mouse::redraw() {
    /* Do NOT forget where the cursor is: that made draw() "restore" a cell it
     * never saved, capture the block glyph as the background, and leave a
     * trail of grey blocks across the text screen.  draw() is idempotent when
     * the position has not changed. */
    draw();
}

}  // namespace nova
