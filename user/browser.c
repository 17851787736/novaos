/* browser - the graphical browser package for NovaOS.
 *
 * The window itself is drawn by the kernel (one framebuffer, no per-program
 * rendering yet), so this program is the switch that turns it on: it asks the
 * desktop for a browser window and hands it the address it was given.
 *
 *   browser                     open with the last address (or the default)
 *   browser http://host/path    open and load that page
 *
 * Uninstalling the package removes the shortcut's meaning: the desktop checks
 * for /app/graphical/BROWSER.JAJ before it opens anything.
 */
#include "jaj.h"

int _start(JajApi* api) {
    const char* url = 0;
    for (int i = 1; i < api->argc; ++i) {
        const char* a = api->argv[i];
        if (a && a[0] == 'h') url = a;
    }
    int rc = api->gui_open("browser", url);
    if (rc == 0) return 0;
    if (rc == -1) {
        api->puts("browser: no desktop is running - start it with `gui on`\n");
        return 1;
    }
    api->puts("browser: this build has no such window\n");
    return 2;
}
