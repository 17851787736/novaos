#pragma once
#include <stdint.h>

namespace nova {

/* Decodes an MP3 byte stream and plays it through the SB16 driver. */
class Mp3 {
public:
    bool play(const uint8_t* data, uint32_t size, uint32_t* frames_out, const char** error);
};

extern Mp3 mp3;

}  // namespace nova
