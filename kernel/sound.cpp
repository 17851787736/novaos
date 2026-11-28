#include "sound.hpp"
#include "hw.hpp"
#include "kstd.hpp"
#include "idt.hpp"

namespace nova {

Sound sound;

namespace {

constexpr uint16_t kBase = 0x220;
constexpr uint16_t kMixerAddr = 0x224;
constexpr uint16_t kMixerData = 0x225;
constexpr uint16_t kReset = 0x226;
constexpr uint16_t kRead = 0x22A;
constexpr uint16_t kWriteCmd = 0x22C;
constexpr uint16_t kWriteStatus = 0x22C;   /* bit 7 = busy */
constexpr uint16_t kReadStatus = 0x22E;    /* bit 7 = data available */

/* DMA bounce buffer, 64 KiB aligned so a chunk never crosses a boundary */
constexpr uint32_t kDmaPhys = 0x00060000;
constexpr uint32_t kChunkBytes = 32 * 1024;

void delay_us(uint32_t us) {
    for (uint32_t i = 0; i < us; ++i) hw::io_wait();
}

}  // namespace

void Sound::write_dsp(uint8_t value) {
    for (uint32_t i = 0; i < 10000; ++i)
        if (!(hw::inb(kWriteCmd) & 0x80)) break;
    hw::outb(kWriteCmd, value);
}

uint8_t Sound::read_dsp() {
    for (uint32_t i = 0; i < 10000; ++i)
        if (hw::inb(kReadStatus) & 0x80) return hw::inb(kRead);
    return 0xFF;
}

void Sound::mixer(uint8_t index, uint8_t value) {
    hw::outb(kMixerAddr, index);
    hw::outb(kMixerData, value);
}

bool Sound::init() {
    ready_ = false;
    kstd::copy(error_, "ok", sizeof(error_));
    version_ = 0;

    hw::outb(kReset, 1);
    delay_us(20);
    hw::outb(kReset, 0);
    delay_us(50);

    uint8_t ack = 0;
    for (uint32_t i = 0; i < 1000; ++i) {
        if (hw::inb(kReadStatus) & 0x80) {
            ack = hw::inb(kRead);
            if (ack == 0xAA) break;
        }
        delay_us(10);
    }
    if (ack != 0xAA) {
        kstd::copy(error_, "DSP reset failed (no 0xAA)", sizeof(error_));
        return false;
    }

    mixer(0x80, 0x00);              /* read back the mixer version */
    version_ = (uint16_t)(hw::inb(kMixerData) << 8);
    hw::outb(kMixerAddr, 0x81);
    version_ |= hw::inb(kMixerData);

    /* full volume on the mixer, then enable the speaker */
    mixer(0x00, 0x00);              /* reset mixer to defaults */
    write_dsp(0xD1);

    ready_ = true;
    return true;
}

bool Sound::play_chunk(const uint8_t* samples, uint32_t bytes, uint32_t rate) {
    if (bytes > kChunkBytes) bytes = kChunkBytes;
    kstd::copy_bytes((void*)kDmaPhys, samples, bytes);

    /* DMA channel 1: memory -> device */
    hw::outb(0x0A, 0x02);           /* mask channel 1 */
    hw::outb(0x0C, 0x00);           /* flip-flop reset */
    hw::outb(0x02, (uint8_t)(kDmaPhys & 0xFF));
    hw::outb(0x02, (uint8_t)((kDmaPhys >> 8) & 0xFF));
    hw::outb(0x83, (uint8_t)((kDmaPhys >> 16) & 0xFF));
    hw::outb(0x03, (uint8_t)((bytes - 1) & 0xFF));
    hw::outb(0x03, (uint8_t)(((bytes - 1) >> 8) & 0xFF));
    hw::outb(0x0B, 0x49);           /* single, memory read, channel 1 */
    hw::outb(0x0A, 0x01);           /* unmask */

    write_dsp(0x41);                /* set sample rate */
    write_dsp((uint8_t)(rate >> 8));
    write_dsp((uint8_t)(rate & 0xFF));

    write_dsp(0x14);                /* 8-bit single-cycle playback */
    write_dsp((uint8_t)((bytes - 1) & 0xFF));
    write_dsp((uint8_t)((((bytes - 1) >> 8) & 0xFF)));
    write_dsp(0x00);                /* mono */

    write_dsp(0xD1);                /* speaker on */

    /* wait for the transfer: duration plus a stanza of margin */
    uint32_t ms = (bytes / 8) * 1000 / (rate / 8) + 20;
    uint32_t start = uptime_ticks();
    while ((uptime_ticks() - start) * 10 < ms) hw::io_wait();
    ++chunks_;
    hw::outb(0x0A, 0x02);           /* mask the channel again */
    return true;
}

bool Sound::play(const uint8_t* samples, uint32_t bytes, uint32_t rate) {
    if (!ready_) { kstd::copy(error_, "sound card not ready", sizeof(error_)); return false; }
    if (rate < 1000 || rate > 44100) rate = 22050;
    for (uint32_t done = 0; done < bytes; done += kChunkBytes) {
        uint32_t n = bytes - done;
        if (n > kChunkBytes) n = kChunkBytes;
        if (!play_chunk(samples + done, n, rate)) return false;
    }
    return true;
}

}  // namespace nova
