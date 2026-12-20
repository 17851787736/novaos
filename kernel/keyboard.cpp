#include "keyboard.hpp"
#include "hw.hpp"
#include "idt.hpp"

namespace nova {

Keyboard kbd;

namespace {

/* Scan code set 1 -> ASCII, US layout.  Numpad keys are handled separately
 * because their meaning depends on Num Lock. */
const char kNormal[88] = {
    0,   27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,  'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,  '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0,   0,   0,   ' ', 0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,
};

const char kShifted[88] = {
    0,   27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,  'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,  '|',  'Z', 'X', 'C', 'V',
    'B', 'N', 'M', '<', '>', '?', 0,   0,   0,   ' ', 0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,
};

const uint16_t kPs2Data = 0x60;
const uint16_t kPs2Status = 0x64;
const uint16_t kPs2Command = 0x64;

bool wait_input_empty() {
    for (uint32_t i = 0; i < 200000; ++i)
        if (!(hw::inb(kPs2Status) & 0x02)) return true;
    return false;
}

bool wait_output_full() {
    for (uint32_t i = 0; i < 200000; ++i)
        if (hw::inb(kPs2Status) & 0x01) return true;
    return false;
}

void flush_output() {
    for (uint32_t i = 0; i < 64; ++i) {
        if (!(hw::inb(kPs2Status) & 0x01)) return;
        (void)hw::inb(kPs2Data);
    }
}

bool controller_command(uint8_t cmd) {
    if (!wait_input_empty()) return false;
    hw::outb(kPs2Command, cmd);
    return true;
}

/* Send a byte to the keyboard and wait for 0xFA (ACK). Resends once. */
bool kbd_command(uint8_t value) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        flush_output();
        if (!wait_input_empty()) return false;
        hw::outb(kPs2Data, value);
        if (!wait_output_full()) {
            /* Some controllers swallow the first byte right after the
             * interrupt config write; retry once. */
            for (uint32_t i = 0; i < 1000; ++i) hw::inb(0x80);
            continue;
        }
        uint8_t ack = hw::inb(kPs2Data);
        if (ack == 0xFA) return true;
        if (ack == 0xFE) continue;   /* resend request */
    }
    return false;
}

}  // namespace

bool Keyboard::init() {
    info_ = KbdInfo();
    /* Polling the ACKs below must not race with the IRQ handlers, otherwise
     * the ISR eats the 0xFA and init "fails" on healthy hardware. */
    hw::interrupts_off();
    /* 1. Drain stale bytes so the first key is not a leftover. */
    flush_output();

    /* 2. Read the 8042 configuration byte: enable translation, unmask both
     *    interrupts, and make sure the keyboard clock is running.  This is
     *    the part that breaks when a VM hands the guest a USB keyboard
     *    without "force PS/2" - the controller still answers, but no data
     *    ever arrives. */
    if (controller_command(0x20) && wait_output_full()) {
        uint8_t config = hw::inb(kPs2Data);
        info_.translation = (config & 0x40) != 0;
        config |= 0x40;            /* translate set 2 -> set 1 */
        config |= 0x01;            /* keyboard interrupt */
        config |= 0x02;            /* auxiliary (mouse) interrupt */
        config &= (uint8_t)~0x10;  /* keyboard clock enabled */
        config &= (uint8_t)~0x20;  /* aux clock enabled */
        controller_command(0x60);
        wait_input_empty();
        hw::outb(kPs2Data, config);
    }

    /* 3. Enable the keyboard interface, then scanning itself. */
    controller_command(0xAE);
    info_.scan_enabled = kbd_command(0xF4);
    info_.ready = info_.scan_enabled;

    /* 4. A reset is optional; if the keyboard supports it we get 0xFA + 0xAA
     *    and a sane LED state.  A missing answer is not fatal. */
    if (info_.scan_enabled) {
        set_leds();
    }

    /* 5. KBD interrupt is already unmasked on the PIC in idt.cpp. */
    hw::interrupts_on();
    return info_.ready;
}

void Keyboard::set_leds() {
    uint8_t leds = (uint8_t)((caps_ ? 0x04 : 0) | (num_ ? 0x02 : 0));
    if (!kbd_command(0xED)) return;
    kbd_command(leds);
}

void Keyboard::push(int code) {
    unsigned next = (head_ + 1) % kBufferSize;
    if (next == tail_) { ++info_.dropped; return; }
    buffer_[head_] = code;
    head_ = next;
}

void Keyboard::on_irq() {
    uint8_t status = hw::inb(kPs2Status);
    info_.status = status;
    if (!(status & 0x01)) return;
    /* Bit 5 of the status port means "byte came from the aux port": the
     * mouse driver owns those, so do not eat them here. */
    if (status & 0x20) return;
    handle_scancode(hw::inb(kPs2Data));
}

void Keyboard::handle_scancode(uint8_t code) {
    ++info_.events;
    info_.last_code = code;

    /* Keep a small ring of raw scancodes so `kbdlog` can show what the
     * controller actually sent - the only way to tell a stuck key apart
     * from a broken scan code table. */
    info_.log[info_.log_head & 15] = code;
    info_.log_head = (uint8_t)((info_.log_head + 1) & 15);
    if (info_.log_n < 16) ++info_.log_n;

    /* 0xFF is the "controller has nothing" byte that some BIOSes and VM
     * keyboards hand out; 0x00 is a phantom.  Neither is a real key. */
    if (code == 0x00 || code == 0xFF) { ++info_.ghosts; return; }
    if (code & 0x80) ++info_.breaks; else ++info_.makes;

    if (code == 0xE0 || code == 0xE1) { pending_prefix_ = true; return; }

    bool release = (code & 0x80) != 0;
    uint8_t make = (uint8_t)(code & 0x7F);

    if (pending_prefix_) {
        pending_prefix_ = false;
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
                case 0x52: push(KeyInsert); break;
                case 0x1C: push('\n'); break;      /* keypad Enter */
                case 0x35: push('/'); break;       /* keypad divide */
                default: break;
            }
        }
        return;
    }

    switch (make) {
        case 0x2A: case 0x36: shift_ = !release; return;
        case 0x1D: ctrl_ = !release; return;
        case 0x38: alt_ = !release; return;
        case 0x3A:
            if (!release) { caps_ = !caps_; set_leds(); }
            return;
        case 0x45:
            if (!release) { num_ = !num_; set_leds(); }
            return;
        case 0x46:
            return;   /* scroll lock: ignored, but at least not a stray glyph */
        default: break;
    }
    if (release) {
        if (make == last_make_) repeat_ = 0;
        return;
    }

    /* ESC arrives as scan code 0x01.  The old table mapped it to the ASCII
     * control byte 27, which the shell never treated as a key: the desktop
     * could not be closed with Esc at all.  Push the real key code instead. */
    if (make == 0x01) { push(KeyEsc); return; }

    /* F1..F10 (0x3B..0x44) as KeyF1+0x10: the desktop binds them to its
     * windows, which is also the only precise way to drive it from a test
     * harness.  Without this the scan-code table yields '\0' and they vanish. */
    if (make >= 0x3B && make <= 0x44) { push(0x120 + (make - 0x3B)); return; }

    /* Numpad block 0x47..0x53 behaves as digits with Num Lock, otherwise as
     * cursor navigation.  Mapping them explicitly kills the "numpad garbage"
     * bug of 0.1. */
    if (make >= 0x47 && make <= 0x53) {
        if (num_) {
            static const char kNumDigits[] = {'7', '8', '9', '-', '4', '5', '6', '+', '1', '2', '3', '0', '.'};
            char c = kNumDigits[make - 0x47];
            push((int)(unsigned char)c);
        } else {
            switch (make) {
                case 0x48: push(KeyUp); break;
                case 0x50: push(KeyDown); break;
                case 0x4B: push(KeyLeft); break;
                case 0x4D: push(KeyRight); break;
                case 0x47: push(KeyHome); break;
                case 0x4F: push(KeyEnd); break;
                case 0x49: push(KeyPageUp); break;
                case 0x51: push(KeyPageDown); break;
                case 0x52: push(KeyInsert); break;
                case 0x53: push(KeyDelete); break;
                default: break;
            }
        }
        return;
    }

    char c = 0;
    if (make < 88) c = shift_ ? kShifted[make] : kNormal[make];
    if (caps_) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        else if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    }
    if (c && ctrl_) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) c = (char)(c & 0x1F);
    }
    /* Guard against a stuck key: if the same make code arrives again and again
     * with no release in between (seen with some VM keyboards feeding a held
     * key forever), stop flooding the shell after 8 repeats. */
    if (make == last_make_) {
        if (++repeat_ > 8) return;
    } else {
        last_make_ = make;
        repeat_ = 0;
    }

    /* A physically stuck key (or a VM that keeps re-sending one) shows up as
     * the same character many times per second.  Real typing never exceeds
     * ~15/s for one character, so above that we drop the rest of the burst
     * until a different key arrives. */
    if (c) {
        uint32_t now = uptime_ticks();
        if (c == flood_char_ && now - flood_tick_ < 300) {
            ++flood_count_;
            if (flood_count_ > 6) return;
        } else {
            flood_char_ = c;
            flood_count_ = 1;
            flood_tick_ = now;
        }
        push((int)(unsigned char)c);
    }
}

void Keyboard::note_uart_byte(uint8_t b) {
    info_.in_log[info_.in_head & 15] = b;
    info_.in_head = (uint8_t)((info_.in_head + 1) & 15);
    if (info_.in_n < 16) ++info_.in_n;
}

int Keyboard::get() {
    if (head_ != tail_) {
        int code = buffer_[tail_];
        tail_ = (tail_ + 1) % kBufferSize;
        return code;
    }
    /* serial console doubles as an input device, which also makes it testable */
    if (hw::inb(0x3F8 + 5) & 0x01) {
        unsigned char c = hw::inb(0x3F8);
        ++info_.uart_bytes;
        note_uart_byte(c);
        /* A UART with no terminal behind it hands out 0xFF/0x00 forever.
         * Those are not typed text, and the UTF-8 decoder would turn them
         * into a screenful of '?'. */
        if (c == 0x00 || c == 0xFF) { ++info_.uart_junk; return KeyNone; }
        char ch = (char)c;
        if (ch == '\r') ch = '\n';
        return (int)(unsigned char)ch;
    }
    return KeyNone;
}

}  // namespace nova
