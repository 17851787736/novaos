/* ABI for NovaOS .jaj programs (keep in sync with include/jaj.hpp).
 * A program is linked at 0x200008 and entered through:
 *     int _start(JajApi* api);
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
} JajApi;

#endif
