/* ABI for NovaOS .jaj programs (keep in sync with include/jaj.hpp).
 * A program is linked at 0x200008 and entered through:
 *     int _start(JajApi* api);
 *
 * Everything added after 1.0 goes at the END of this struct, so programs built
 * against the old header keep working (they simply never touch the new slots).
 */
#ifndef NOVAOS_JAJ_H
#define NOVAOS_JAJ_H

#include <stdint.h>

typedef struct JajApi {
    void     (*putc)(char c);
    void     (*puts)(const char* text);
    int      (*getkey)(void);   /* non-blocking: -1 when no key is pending */
    void     (*clear)(void);
    uint32_t (*ticks)(void);
    void     (*sleep_ms)(uint32_t ms);
    int argc;
    char** argv;

    /* ---- 1.1: networking and files, so curl lives in /app/sh like any
     * other package instead of being welded into the kernel ---- */
    int      (*http_get)(const char* url, char* buf, int max);  /* bytes, <0 on error */
    int      (*file_write)(const char* path, const char* data, int len);
    int      (*file_read)(const char* path, char* buf, int max); /* bytes, <0 on error */
    int      (*net_up)(void);                                   /* 0 = configured */
    const char* (*net_info)(void);                              /* one line, static */
    int      (*http_head)(const char* url, char* buf, int max);  /* status + headers */
    int      (*gui_open)(const char* what, const char* arg);     /* "browser" -> window */
} JajApi;

#endif
