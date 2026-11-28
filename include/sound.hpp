#pragma once
#include <stdint.h>

namespace nova {

/* Sound Blaster 16 at 0x220, 8-bit mono playback through DMA channel 1.
 * All PCM is converted to 8-bit unsigned mono before it reaches the card, so
 * WAV and MP3 output share one path. */
class Sound {
public:
    bool init();
    bool ready() const { return ready_; }
    const char* last_error() const { return error_; }
    uint16_t version() const { return version_; }

    /* Blocking playback. rate in Hz (4000..44100 typical). */
    bool play(const uint8_t* samples, uint32_t bytes, uint32_t rate);

    uint32_t chunks() const { return chunks_; }

private:
    bool ready_ = false;
    uint16_t version_ = 0;
    uint32_t chunks_ = 0;
    char error_[48] = "not initialised";

    void write_dsp(uint8_t value);
    uint8_t read_dsp();
    void mixer(uint8_t index, uint8_t value);

    bool play_chunk(const uint8_t* samples, uint32_t bytes, uint32_t rate);
};

extern Sound sound;

}  // namespace nova
