/* MP3 decoding through minimp3 (CC0, Lieff).  The decoder is float based, so
 * samples are converted to 16-bit and then squashed to the 8-bit mono path the
 * SB16 driver uses. */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "third_party/minimp3.h"

#include "mp3.hpp"
#include "kstd.hpp"
#include "sound.hpp"

extern "C" void* memcpy(void* dst, const void* src, size_t n) { return kstd::copy_bytes(dst, src, n); }
extern "C" void* memset(void* dst, int c, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) d[i] = (uint8_t)c;
    return dst;
}
extern "C" void* memmove(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    if (d < s) for (size_t i = 0; i < n; ++i) d[i] = s[i];
    else for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1];
    return dst;
}
extern "C" int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* x = (const uint8_t*)a;
    const uint8_t* y = (const uint8_t*)b;
    for (size_t i = 0; i < n; ++i) if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}

namespace nova {

Mp3 mp3;

bool Mp3::play(const uint8_t* data, uint32_t size, uint32_t* frames_out, const char** error) {
    *frames_out = 0;
    if (!sound.ready()) {
        if (!sound.init()) { *error = sound.last_error(); return false; }
    }

    static mp3dec_t dec;
    static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    static uint8_t chunk[24 * 1024];
    mp3dec_init(&dec);

    mp3dec_frame_info_t info;
    uint32_t pos = 0;
    uint32_t used = 0;            /* bytes currently in chunk */
    uint32_t rate = 0;
    uint32_t total_frames = 0;

    while (pos + 4 <= size) {
        kstd::fill_bytes(&info, 0, sizeof(info));
        int samples = mp3dec_decode_frame(&dec, data + pos, (int)(size - pos), pcm, &info);
        if (info.frame_bytes == 0) break;
        pos += (uint32_t)info.frame_bytes;

        if (samples <= 0) continue;
        if (!rate) rate = (uint32_t)info.hz;
        if (!rate || rate < 1000) rate = 22050;

        for (int i = 0; i < samples; ++i) {
            int32_t acc = 0;
            for (int c = 0; c < info.channels; ++c) acc += pcm[i * info.channels + c];
            int32_t s = acc / info.channels;      /* 16-bit signed */
            int32_t u = (s >> 8) + 128;
            if (u < 0) u = 0;
            if (u > 255) u = 255;
            chunk[used++] = (uint8_t)u;
            if (used == sizeof(chunk)) {
                if (!sound.play(chunk, used, rate)) { *error = sound.last_error(); return false; }
                used = 0;
            }
        }
        total_frames += (uint32_t)samples;
    }

    if (used) {
        if (!sound.play(chunk, used, rate)) { *error = sound.last_error(); return false; }
    }
    if (!total_frames) { *error = "no MP3 frames decoded"; return false; }
    *frames_out = total_frames;
    return true;
}

}  // namespace nova
