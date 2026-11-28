#include "wav.hpp"
#include "kstd.hpp"

namespace nova {

namespace {
uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
bool tag(const uint8_t* p, const char* t) {
    return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3];
}
}  // namespace

bool wav_parse(const uint8_t* data, uint32_t size, WavInfo* out, const char** error) {
    *out = WavInfo();
    if (size < 44) { *error = "file too small for a WAV header"; return false; }
    if (!tag(data, "RIFF") || !tag(data + 8, "WAVE")) {
        *error = "not a RIFF/WAVE file";
        return false;
    }

    uint32_t pos = 12;
    bool have_fmt = false, have_data = false;
    while (pos + 8 <= size && !(have_fmt && have_data)) {
        uint32_t len = rd32(data + pos + 4);
        const uint8_t* chunk = data + pos + 8;
        if (pos + 8 + len > size) len = size - (pos + 8);

        if (tag(data + pos, "fmt ")) {
            if (len < 16) { *error = "short fmt chunk"; return false; }
            uint16_t format = rd16(chunk + 0);
            if (format != 1) { *error = "only PCM (format 1) is supported"; return false; }
            out->channels = rd16(chunk + 2);
            out->rate = rd32(chunk + 4);
            out->bits = rd16(chunk + 14);
            have_fmt = true;
        } else if (tag(data + pos, "data")) {
            out->data_offset = pos + 8;
            out->data_bytes = len;
            have_data = true;
        }
        pos += 8 + len + (len & 1);        /* chunks are word aligned */
    }

    if (!have_fmt || !have_data) { *error = "missing fmt or data chunk"; return false; }
    if (out->channels < 1 || out->channels > 2) { *error = "only mono/stereo"; return false; }
    if (out->bits != 8 && out->bits != 16) { *error = "only 8 or 16-bit PCM"; return false; }
    if (out->rate < 4000 || out->rate > 48000) { *error = "unsupported sample rate"; return false; }
    return true;
}

uint32_t wav_to_u8_mono(const uint8_t* data, const WavInfo& info, uint8_t* out, uint32_t max) {
    uint32_t frame_bytes = (uint32_t)info.channels * (info.bits / 8);
    uint32_t frames = info.data_bytes / frame_bytes;
    if (frames > max) frames = max;

    const uint8_t* src = data + info.data_offset;
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t acc = 0;
        if (info.bits == 8) {
            for (int c = 0; c < info.channels; ++c)
                acc += (int32_t)src[i * frame_bytes + c] - 128;
        } else {
            for (int c = 0; c < info.channels; ++c) {
                int16_t v = (int16_t)(src[i * frame_bytes + c * 2] |
                                     (src[i * frame_bytes + c * 2 + 1] << 8));
                acc += v;
            }
        }
        int32_t s = acc / info.channels;
        if (info.bits == 16) s >>= 8;
        int32_t u = s + 128;
        if (u < 0) u = 0;
        if (u > 255) u = 255;
        out[i] = (uint8_t)u;
    }
    return frames;
}

}  // namespace nova
