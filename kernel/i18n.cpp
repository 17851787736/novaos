#include "i18n.hpp"
#include "console.hpp"
#include "vbe.hpp"
#include "kstd.hpp"

namespace nova {

Lang g_lang = LANG_EN;

bool lang_zh_supported() {
    return vbe_info().available;
}

const char* lang_name(Lang lang) { return lang == LANG_ZH ? "zh" : "en"; }

bool set_language(Lang lang, char* err, unsigned errlen) {
    if (errlen) err[0] = 0;
    if (lang == LANG_ZH) {
        if (!lang_zh_supported()) {
            if (errlen) kstd::copy(err, "no VBE mode available for the CJK console", errlen);
            return false;
        }
        if (!con.gfx_mode()) {
            /* Chinese glyphs are 16x16 pixels: text mode simply has no room,
             * so ask the VBE driver for the 640x480x32 mode first */
            const VbeInfo& info = vbe_info();
            if (!vbe_set_mode(info.mode)) {
                if (errlen) kstd::copy(err, "VBE refused the graphics mode", errlen);
                return false;
            }
            con.use_gfx(true);
            /* SeaBIOS repaints the old text-mode screen into the LFB right
             * after the mode set, so wipe it once more before we draw. */
            con.clear();
            if (!con.gfx_mode()) {
                if (errlen) kstd::copy(err, "graphics console failed to start", errlen);
                return false;
            }
        }
    }
    g_lang = lang;
    return true;
}

}  // namespace nova
