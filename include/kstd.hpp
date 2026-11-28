/* Tiny string helpers - no libc on a freestanding kernel. */
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace kstd {

inline size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

inline int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

inline bool starts_with(const char* s, const char* prefix) {
    while (*prefix) {
        if (*s != *prefix) return false;
        ++s; ++prefix;
    }
    return true;
}

inline char* copy(char* dst, const char* src, size_t cap) {
    size_t i = 0;
    for (; i + 1 < cap && src[i]; ++i) dst[i] = src[i];
    dst[i] = 0;
    return dst;
}

inline void* copy_bytes(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

inline char* append_str(char* dst, const char* src, size_t cap) {
    size_t n = strlen(dst);
    size_t i = 0;
    for (; n + i + 1 < cap && src[i]; ++i) dst[n + i] = src[i];
    dst[n + i] = 0;
    return dst;
}

inline void fill_bytes(void* dst, uint8_t value, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) d[i] = value;
}

/* Formats a byte as two hex digits in a static-free way: caller passes a 3-byte buffer. */
inline const char* hex_byte_buf(uint8_t v, char* buf) {
    const char* digits = "0123456789abcdef";
    buf[0] = digits[(v >> 4) & 0xF];
    buf[1] = digits[v & 0xF];
    buf[2] = 0;
    return buf;
}

/* Display cells used by a UTF-8 string: ASCII 1, every other codepoint 2
 * (the console draws CJK in 16x16 pixels over two cells). */
inline unsigned display_width(const char* s) {
    unsigned cells = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) { ++cells; ++s; }
        else if ((c & 0xE0) == 0xC0) { cells += 2; s += 2; }
        else if ((c & 0xF0) == 0xE0) { cells += 2; s += 3; }
        else { cells += 2; s += 4; }
    }
    return cells;
}

inline uint32_t read_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void write_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

inline bool is_space(char c) { return c == ' ' || c == '\t'; }

/* Parses decimal or 0x-prefixed hex. */
inline uint32_t parse_u32(const char* s) {
    uint32_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s) {
            char c = *s++;
            uint32_t d;
            if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
            else break;
            v = (v << 4) | d;
        }
        return v;
    }
    while (*s >= '0' && *s <= '9') v = v * 10 + (uint32_t)(*s++ - '0');
    return v;
}

}  // namespace kstd
