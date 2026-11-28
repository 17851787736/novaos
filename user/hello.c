/* hello.jaj - the smallest NovaOS user program.
 * The build script compiles every user program into NAME.JAJ on the disk image.
 */
#include "jaj.h"

static void print_num(JajApi* api, uint32_t value) {
    char digits[11];
    int n = 0;
    if (value == 0) digits[n++] = '0';
    while (value > 0) { digits[n++] = (char)('0' + value % 10); value /= 10; }
    while (n > 0) api->putc(digits[--n]);
}

int _start(JajApi* api) {
    api->puts("hello from a .jaj user program!\n");
    api->puts("  running at ring 0, 32-bit, linked for 0x200008\n");
    api->puts("  arguments: ");
    print_num(api, (uint32_t)api->argc);
    api->putc('\n');
    for (int i = 1; i < api->argc; ++i) {
        api->puts("    argv[");
        print_num(api, (uint32_t)i);
        api->puts("] = ");
        api->puts(api->argv[i]);
        api->putc('\n');
    }
    api->puts("  uptime ticks at entry: ");
    print_num(api, api->ticks());
    api->putc('\n');
    return 0;
}
