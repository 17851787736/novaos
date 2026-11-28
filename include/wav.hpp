#pragma once
#include <stdint.h>

namespace nova {

struct WavInfo {
    uint32_t rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t data_offset;
    uint32_t data_bytes;
};

/* Parses a RIFF/WAVE header.  Only PCM (format 1) is accepted. */
bool wav_parse(const uint8_t* data, uint32_t size, WavInfo* out, const char** error);

/* Converts PCM to 8-bit unsigned mono.  Returns the number of bytes written. */
uint32_t wav_to_u8_mono(const uint8_t* data, const WavInfo& info, uint8_t* out, uint32_t max);

}  // namespace nova
