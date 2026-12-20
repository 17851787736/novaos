#pragma once
#include <stdint.h>

namespace nova {

/* Minimal windowed desktop for NovaOS: wallpaper, top bar, task bar, two
 * desktop shortcuts (file manager / terminal) and draggable windows.
 * Everything is drawn into the Gfx back buffer and presented once per frame. */
namespace gui {

enum Open { kOpenNone = 0, kOpenFiles = 1, kOpenTerm = 2 };

bool run(int open_mask = kOpenNone);   /* show the desktop until the user closes it */
/* Opens the browser window with `url` (nullptr = keep whatever is loaded).
 * Returns false when the desktop is not up. */
bool open_browser(const char* url);
bool running();        /* true while the desktop is up */
unsigned frames();

}  // namespace gui
}  // namespace nova
