/* count.jaj - proves the kernel API table works: prints, sleeps, reads keys.
 * Press any key while it runs to abort early.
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
    api->puts("counting to 10, 300 ms per step (any key aborts)\n");
    for (uint32_t i = 1; i <= 10; ++i) {
        api->puts("  step ");
        print_num(api, i);
        api->puts(" at ");
        print_num(api, api->ticks());
        api->puts(" ticks\n");
        api->sleep_ms(300);
        if (api->getkey() != -1) {
            api->puts("aborted by key press\n");
            return 2;
        }
    }
    api->puts("done\n");
    return 0;
}
