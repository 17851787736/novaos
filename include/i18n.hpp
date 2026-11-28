#pragma once
#include <stdint.h>

namespace nova {

/* The kernel carries both languages in its binary; `T()` picks one at
 * runtime.  Chinese needs the 16x16 CJK font, which only the graphics
 * console can draw, so `lang zh` switches to the linear framebuffer. */
enum Lang : uint8_t { LANG_EN = 0, LANG_ZH = 1 };

extern Lang g_lang;

inline const char* T(const char* en, const char* zh) { return g_lang == LANG_ZH ? zh : en; }

bool lang_zh_supported();
bool set_language(Lang lang, char* err, unsigned errlen);
const char* lang_name(Lang lang);

}  // namespace nova
