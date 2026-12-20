/* Extra glyphs baked into the 16x16 font because they appear as file names
 * on disk: 文档 说明 示例 中文 文件管理器 终端 桌面 应用 系统 */
/* NovaOS 1.0 desktop.
 *
 * One framebuffer, one back buffer, no allocations: the desktop owns the
 * screen while it runs and repaints only the rectangles that changed (0.8).
 * 0.9 added keyboard focus and the file viewer; 1.0 adds the calculator
 * window (phone keypad + an advanced row), the apj/usr commands in the
 * terminal, and a taskbar button per window. */
#include "gui.hpp"
#include "gfx.hpp"
#include "console.hpp"
#include "mouse.hpp"
#include "keyboard.hpp"
#include "jafs.hpp"
#include "kstd.hpp"
#include "hw.hpp"
#include "calc.hpp"
#include "say.hpp"
#include "shell10.hpp"
#include "assoc.hpp"
#include "jaj.hpp"
#include "users.hpp"
#include "net.hpp"
#include "idt.hpp"
#include "html.hpp"

namespace nova {

bool enter_gfx(bool quiet = false);
void leave_gfx(bool quiet = false);

namespace gui {
namespace {

/* ---------------------------------------------------------------- */
/* palette                                                           */
/* ---------------------------------------------------------------- */
const uint32_t kWall    = 0x0D1E30;
const uint32_t kWallTop = 0x102A42;
const uint32_t kWallBot = 0x081420;
const uint32_t kBar     = 0x0A1622;
const uint32_t kBarLine = 0x1D4A63;
const uint32_t kAccent  = 0x39E1C2;
const uint32_t kText    = 0xE8F4FF;
const uint32_t kDim     = 0x8FA9BF;
const uint32_t kIconBg  = 0x16344A;
const uint32_t kIconFg  = 0x39E1C2;
const uint32_t kWinBg   = 0x122636;
const uint32_t kWinBody = 0x0E1E2C;
const uint32_t kTitleBar= 0x1B4159;
const uint32_t kTitleIdle= 0x122B3B;
const uint32_t kClose   = 0xD9534F;
const uint32_t kBtn     = 0x17364C;

struct Rect {
    int x, y, w, h;
    bool inside(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum Kind { KFiles = 0, KTerm = 1, KViewer = 2, KCalc = 3, KBrowser = 4, kWinCount = 5 };

struct Window {
    bool open = false;
    Rect r = {0, 0, 0, 0};
    int sel = 0;          /* file manager: selected row */
    int top = 0;          /* file manager / viewer: first visible row */
};

Window g_win[kWinCount];

/* stacking order, bottom first; the top one owns the keyboard.  -1 = desktop */
int g_z[kWinCount] = {KFiles, KTerm, KViewer, KCalc, KBrowser};
int g_focus = -1;

/* ---- file manager: current directory and a cached listing ---- */
const int kMaxEnt = 40;
char g_dir[72] = "/";
bool g_up = false;                 /* there is a synthetic ".." row on top */
JafsStat g_ent[kMaxEnt];
int g_ent_n = 0;
bool g_ent_dirty = true;

/* ---- viewer: the file's bytes plus a wrapped line index ---- */
const int kViewMax = 8192;
const int kViewLines = 300;
uint8_t g_vbuf[kViewMax];
uint32_t g_vsize = 0;
uint32_t g_vtotal = 0;         /* the file's real size on disk */
bool g_vbinary = false;        /* not text: the viewer says so instead of drawing noise */
char g_vname[64] = "";
struct VLine { uint32_t off; uint16_t len; };
VLine g_vline[kViewLines];
int g_vline_n = 0;
int g_vcols = 60;
/* ---- browser (1.1): an HTTP response rendered as plain text ----
 * No images, no CSS layout, no JavaScript: the response is turned into text
 * by html_to_text() and hard-wrapped into rows.  That is enough to read a
 * documentation page, and it is honest about what it cannot do. */
const int kBrowseMax = 20 * 1024;
const int kBrowseText = 14 * 1024;
const int kBrowseLines = 260;
const int kBrowseCols = 72;
char g_burl[100] = "http://10.0.2.2:8000/";
int g_burl_n = 24;
char g_bbuf[kBrowseMax];
char g_btxt[kBrowseText];
int g_btxt_n = 0;
struct BLine { uint32_t off; uint16_t len; };
BLine g_bline[kBrowseLines];
int g_bline_n = 0;
char g_bstatus[72] = "回车加载地址，Esc 关闭";
bool g_bloaded = false;

bool g_exit = false;
unsigned g_frames = 0;

bool g_dragging = false;
int g_drag_win = -1;
int g_grab_x = 0, g_grab_y = 0;

/* terminal buffer */
const int kTermLines = 9;
const int kTermCols = 56;
char g_term[kTermLines][kTermCols];
int g_term_n = 0;
char g_input[80];
unsigned g_input_n = 0;

/* ---- calculator (1.0): phone-style keypad + an advanced row ---- */
char g_calc_expr[48] = "";
char g_calc_out[28] = "0";
bool g_calc_adv = false;
bool g_calc_err = false;

/* geometry of the desktop shortcuts, filled by layout() */
Rect g_icon_files, g_icon_term, g_icon_calc, g_icon_browser;
Rect g_btn_files, g_btn_term, g_btn_calc, g_btn_browser, g_btn_exit, g_btn_power;

int g_w = 800, g_h = 600;
const int kTopBar = 26;
const int kTaskBar = 30;

/* ---------------------------------------------------------------- */
/* damage list: 0.8 repaints only what changed                       */
/* ---------------------------------------------------------------- */
const int kMaxDamage = 12;
Rect g_dmg[kMaxDamage];
int g_dmg_n = 0;

Rect clip_screen(Rect r) {
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > g_w) r.w = g_w - r.x;
    if (r.y + r.h > g_h) r.h = g_h - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

Rect united(const Rect& a, const Rect& b) {
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int x1 = (a.x + a.w > b.x + b.w) ? a.x + a.w : b.x + b.w;
    int y1 = (a.y + a.h > b.y + b.h) ? a.y + a.h : b.y + b.h;
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

bool overlaps(const Rect& a, const Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void damage(const Rect& in) {
    Rect r = clip_screen(in);
    if (r.w <= 0 || r.h <= 0) return;
    for (int i = 0; i < g_dmg_n; ++i) {
        if (!overlaps(g_dmg[i], r)) continue;
        g_dmg[i] = united(g_dmg[i], r);
        /* the union may now swallow the neighbours too: merge again */
        for (int j = 0; j < g_dmg_n; ++j) {
            if (j == i || !overlaps(g_dmg[j], g_dmg[i])) continue;
            g_dmg[i] = united(g_dmg[i], g_dmg[j]);
            g_dmg[j] = g_dmg[--g_dmg_n];
            j = -1;
        }
        return;
    }
    if (g_dmg_n < kMaxDamage) { g_dmg[g_dmg_n++] = r; return; }
    g_dmg[0] = Rect{0, 0, g_w, g_h};      /* list full: just repaint everything */
    g_dmg_n = 1;
}

void damage_all() {
    g_dmg[0] = Rect{0, 0, g_w, g_h};
    g_dmg_n = 1;
}

Rect win_rect(int idx) {
    Rect r = g_win[idx].r;
    if (!g_win[idx].open) return Rect{0, 0, 0, 0};
    return Rect{r.x - 2, r.y - 2, r.w + 8, r.h + 8};   /* cover the 3 px shadow */
}

void load_dir();
void paint();
void focus_win(int idx);
uint32_t rtc_hour_min(int* out_min);
void go_up();
void open_entry(int i);
void open_by_assoc(const char* path, const char* name, uint32_t size);
void open_win(int idx);
void run_line();
void append_line(const char* s);
void jaj_sink_putc(char c);
void jaj_sink_clear();
void jaj_sink_flush();
void open_viewer(const char* path, const char* name, uint32_t size);
void load_viewer(const char* path, const char* name, uint32_t size);

int stack_pos(int idx) {
    for (int i = 0; i < kWinCount; ++i) if (g_z[i] == idx) return i;
    return kWinCount - 1;
}

/* Give a window the keyboard and put it on top.  Raising changes pixels only
 * inside the raised window's own rectangle, so that is all we repaint. */
void refocus_top() {
    g_focus = -1;
    for (int i = kWinCount - 1; i >= 0; --i) {
        int idx = g_z[i];
        if (g_win[idx].open) { focus_win(idx); return; }
    }
}

void focus_win(int idx) {
    if (idx < 0 || idx >= kWinCount) return;
    if (g_focus != idx && g_focus >= 0 && g_win[g_focus].open) {
        Window& o = g_win[g_focus];
        damage(Rect{o.r.x, o.r.y, o.r.w, 20});          /* old title bar */
    }
    g_focus = idx;
    int i = stack_pos(idx);
    if (i != kWinCount - 1) {          /* restacking changes overlap everywhere */
        for (; i + 1 < kWinCount; ++i) g_z[i] = g_z[i + 1];
        g_z[kWinCount - 1] = idx;
        damage_all();
    } else if (g_win[idx].open) {
        damage(win_rect(idx));
    }
}

int disp_count() { return g_ent_n + (g_up ? 1 : 0); }

const JafsStat* disp_at(int i) {
    int k = i - (g_up ? 1 : 0);
    if (k < 0 || k >= g_ent_n) return 0;
    return &g_ent[k];
}

void join_path(char* out, int cap, const char* dir, const char* name) {
    kstd::copy(out, dir, cap);
    if (kstd::strcmp(dir, "/") != 0) kstd::append_str(out, "/", cap);
    kstd::append_str(out, name, cap);
}

void load_dir() {
    g_ent_n = 0;
    g_up = (kstd::strcmp(g_dir, "/") != 0);
    int n = 0;
    if (jafs.mounted() && jafs.list_dir(g_dir, g_ent, kMaxEnt, &n) && n > 0)
        g_ent_n = n > kMaxEnt ? kMaxEnt : n;
    g_ent_dirty = false;
    Window& w = g_win[KFiles];
    int cnt = disp_count();
    if (w.sel >= cnt) w.sel = cnt > 0 ? cnt - 1 : 0;
    if (w.sel < 0) w.sel = 0;
}

void go_up() {
    if (kstd::strcmp(g_dir, "/") == 0) return;
    int n = (int)kstd::strlen(g_dir);
    while (n > 0 && g_dir[n - 1] != '/') --n;
    if (n <= 1) { g_dir[0] = '/'; g_dir[1] = 0; }
    else g_dir[n - 1] = 0;
    load_dir();
    g_win[KFiles].sel = 0;
    g_win[KFiles].top = 0;
}

void open_entry(int i) {
    if (g_up && i == 0) { go_up(); return; }
    const JafsStat* e = disp_at(i);
    if (!e) return;
    char path[72];
    join_path(path, sizeof(path), g_dir, e->name);
    if (e->type == 2) {
        kstd::copy(g_dir, path, sizeof(g_dir));
        load_dir();
        g_win[KFiles].sel = 0;
        g_win[KFiles].top = 0;
        return;
    }
    open_by_assoc(path, e->name, e->size);
}

/* 1.1: /system/assoc.txt decides what "open" means.  .jaj goes back into the
 * kernel as a program, .jsh runs line by line, everything else is text. */
void open_by_assoc(const char* path, const char* name, uint32_t size) {
    int h = assoc.handler_for(name);
    if (h == kAssocExec) {
        open_win(KTerm);
        char line[80];
        kstd::copy(line, "run ", sizeof(line));
        kstd::append_str(line, path, sizeof(line));
        append_line(line);
        char err[48] = {};
        char* argv[2];
        argv[0] = (char*)path;
        argv[1] = nullptr;
        jaj_set_output(jaj_sink_putc, jaj_sink_clear);
        int code = jaj_run(path, 1, argv, err, sizeof(err));
        jaj_set_output(nullptr, nullptr);
        jaj_sink_flush();
        if (code < 0) {
            char msg[96];
            kstd::copy(msg, "exec: ", sizeof(msg));
            kstd::append_str(msg, err, sizeof(msg));
            append_line(msg);
        } else {
            char msg[48];
            kstd::copy(msg, "[exited ", sizeof(msg));
            char rev[8];
            int rn = 0, v = code;
            if (v == 0) rev[rn++] = '0';
            while (v > 0 && rn < 7) { rev[rn++] = (char)('0' + v % 10); v /= 10; }
            char num[8];
            int k = 0;
            while (rn > 0) num[k++] = rev[--rn];
            num[k] = 0;
            kstd::append_str(msg, num, sizeof(msg));
            kstd::append_str(msg, "]", sizeof(msg));
            append_line(msg);
        }
        focus_win(KTerm);
        damage(win_rect(KTerm));
        return;
    }
    if (h == kAssocSound) {
        open_win(KTerm);
        char line[80];
        kstd::copy(line, "play ", sizeof(line));
        kstd::append_str(line, path, sizeof(line));
        append_line(line);
        assoc_play(path);
        focus_win(KTerm);
        damage(win_rect(KTerm));
        return;
    }
    if (h == kAssocShell) {
        static char script[1024];
        uint32_t n = 0;
        open_win(KTerm);
        if (!jafs.read_file(path, (uint8_t*)script, sizeof(script) - 1, &n)) {
            char msg[96];
            kstd::copy(msg, "sh: ", sizeof(msg));
            kstd::append_str(msg, jafs.error(), sizeof(msg));
            append_line(msg);
        } else {
            script[n] = 0;
            char* p = script;
            while (*p) {
                char* e = p;
                while (*e && *e != '\n') ++e;
                char more = *e;
                *e = 0;
                if (*p && *p != '#') {
                    kstd::copy(g_input, p, sizeof(g_input));
                    g_input_n = (int)kstd::strlen(g_input);
                    run_line();
                }
                if (!more) break;
                p = e + 1;
            }
        }
        focus_win(KTerm);
        damage(win_rect(KTerm));
        return;
    }
    open_viewer(path, name, size);
}

/* Wrap the file into lines that fit the window: cut at '\n', and hard-wrap
 * once the cell budget is used up (a wide glyph costs two cells). */
/* A quick guess: NUL bytes or a pile of control characters mean the text
 * viewer has nothing useful to show, so it says so instead of printing noise. */
bool looks_binary(const uint8_t* b, uint32_t n) {
    uint32_t sample = n < 512 ? n : 512;
    int bad = 0;
    for (uint32_t i = 0; i < sample; ++i) {
        uint8_t c = b[i];
        if (c == 0) return true;
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') ++bad;
    }
    return sample >= 32 && bad * 5 > (int)sample;
}

void load_viewer(const char* path, const char* name, uint32_t size) {
    g_vsize = 0;
    g_vline_n = 0;
    g_vtotal = size;
    kstd::copy(g_vname, name, sizeof(g_vname));
    g_vbinary = false;
    if (!jafs.read_file(path, g_vbuf, kViewMax, &g_vsize)) g_vsize = 0;
    else g_vbinary = looks_binary(g_vbuf, g_vsize);
    Window& w = g_win[KViewer];
    g_vcols = (w.r.w - 32) / 8;          /* keep a margin off the frame */
    if (g_vcols < 8) g_vcols = 8;
    uint32_t i = 0;
    while (i < g_vsize && g_vline_n < kViewLines) {
        uint32_t start = i, brk = i;     /* brk: last space we could break at */
        int cells = 0;
        while (i < g_vsize && g_vbuf[i] != '\n') {
            unsigned char c = g_vbuf[i];
            int step = 1, add = 1;
            if (c >= 0xF0) { step = 4; add = 2; }
            else if (c >= 0xE0) { step = 3; add = 2; }
            else if (c >= 0xC0) { step = 2; add = 2; }
            if (cells + add > g_vcols) break;
            cells += add;
            i += (uint32_t)step;
            if (c == ' ') brk = i;       /* break after the space, not inside a word */
            if (i > g_vsize) { i = g_vsize; break; }
        }
        if (i < g_vsize && g_vbuf[i] != '\n' && brk > start) i = brk;
        g_vline[g_vline_n].off = start;
        g_vline[g_vline_n].len = (uint16_t)(i - start);
        ++g_vline_n;
        if (i < g_vsize && g_vbuf[i] == '\n') ++i;
    }
    w.top = 0;
}

void open_viewer(const char* path, const char* name, uint32_t size) {
    Window& w = g_win[KViewer];
    if (!w.open) {
        w.open = true;
        w.r = Rect{120, 96, 560, 368};
        w.r.x &= ~7; w.r.y &= ~15;      /* text is drawn in 8x16 cells */
    }
    load_viewer(path, name, size);
    focus_win(KViewer);
    damage(win_rect(KViewer));
}

/* ---------------------------------------------------------------- */
/* small helpers                                                     */
/* ---------------------------------------------------------------- */
uint8_t cmos(uint8_t reg) {
    hw::outb(0x70, reg);
    return hw::inb(0x71);
}

/* The clock is read from the CMOS once a second and cached.  paint() calls
 * draw_topbar() for every damaged rectangle, so the old code hit the RTC a few
 * hundred times a second - and rtc_hour_min() spins on the update-in-progress
 * bit, which is not cheap on real hardware. */
uint32_t g_clock_hh = 0;
int g_clock_mm = 0;
uint32_t g_clock_at = 0;
bool g_clock_valid = false;

void clock_tick() {
    uint32_t now = uptime_ticks();
    if (g_clock_valid && (uint32_t)(now - g_clock_at) < 100) return;   /* 1 s */
    g_clock_at = now;
    g_clock_valid = true;
    int m = 0;
    uint32_t h = rtc_hour_min(&m);
    g_clock_hh = h > 23 ? h % 24 : h;
    g_clock_mm = m > 59 ? 59 : (m < 0 ? 0 : m);
}

uint32_t rtc_hour_min(int* out_min) {
    uint8_t min, hour;
    do {
        while (cmos(0x0A) & 0x80) {}
        min = cmos(0x02);
        hour = cmos(0x04);
    } while (min != cmos(0x02));
    if (!(cmos(0x0B) & 0x04)) {          /* BCD clock */
        min = (uint8_t)((min & 0x0F) + ((min >> 4) * 10));
        hour = (uint8_t)((hour & 0x0F) + ((hour >> 4) * 10));
    }
    if (out_min) *out_min = min;
    return hour;
}

void append_line(const char* s) {
    if (g_term_n == kTermLines) {
        for (int i = 1; i < kTermLines; ++i) kstd::copy(g_term[i - 1], g_term[i], kTermCols);
        --g_term_n;
    }
    kstd::copy(g_term[g_term_n++], s, kTermCols);
}

/* 1.1: a .jaj program opened from the file manager writes here instead of the
 * text console, wrapping at the window width one line at a time. */
char g_jline[kTermCols];
int g_jlen = 0;

void jaj_sink_putc(char c) {
    if (c == '\r') return;
    if (c == '\n') {
        g_jline[g_jlen] = 0;
        append_line(g_jline);
        g_jlen = 0;
        return;
    }
    if (g_jlen >= kTermCols - 1) {
        g_jline[g_jlen] = 0;
        append_line(g_jline);
        g_jlen = 0;
    }
    g_jline[g_jlen++] = c;
}

void jaj_sink_clear() {
    g_term_n = 0;
    g_jlen = 0;
    damage_all();
}

void jaj_sink_flush() {
    if (g_jlen) {
        g_jline[g_jlen] = 0;
        append_line(g_jline);
        g_jlen = 0;
    }
}

void put_text(int px, int py, const char* s, uint32_t fg) {
    gfx.draw_text(px / 8, py / 16, s, fg, kWinBody);
}

/* UTF-8 drawing where every non-ASCII codepoint is a 16x16 cell pair. */
void put_utf8(int px, int py, const char* s, uint32_t fg, uint32_t bg) {
    int col = px / 8, row = py / 16;
    while (*s) {
        if (*s == '\n') { ++row; col = px / 8; ++s; continue; }
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) {
            gfx.draw_char(col, row, (char)c, fg, bg);
            ++col; ++s;
            continue;
        }
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) { cp = (uint32_t)(c & 0x1F); s += 1; cp = (cp << 6) | (uint32_t)(*s & 0x3F); }
        else if ((c & 0xF0) == 0xE0) { cp = (uint32_t)(c & 0x0F); s += 1; cp = (cp << 6) | (uint32_t)(*s & 0x3F); s += 1; cp = (cp << 6) | (uint32_t)(*s & 0x3F); }
        else { cp = 0; s += 2; }
        if (gfx.draw_glyph16(col, row, cp, fg, bg)) col += 2;
        else { gfx.draw_char(col, row, '?', fg, bg); ++col; }
        ++s;
    }
}

void center_utf8(int cx, int py, const char* s, uint32_t fg, uint32_t bg) {
    int w = (int)kstd::display_width(s) * 8;
    put_utf8(cx - w / 2, py, s, fg, bg);
}

/* ---------------------------------------------------------------- */
/* drawing                                                           */
/* ---------------------------------------------------------------- */
uint32_t wall_rgb(int y) {
    int t = y * 255 / (g_h - 1);
    uint8_t r = (uint8_t)(((kWallTop >> 16) & 0xFF) * (255 - t) / 255 + ((kWallBot >> 16) & 0xFF) * t / 255);
    uint8_t g = (uint8_t)(((kWallTop >> 8) & 0xFF) * (255 - t) / 255 + ((kWallBot >> 8) & 0xFF) * t / 255);
    uint8_t b = (uint8_t)((kWallTop & 0xFF) * (255 - t) / 255 + (kWallBot & 0xFF) * t / 255);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

void draw_wallpaper() {
    for (int y = 0; y < g_h; ++y) gfx.fill_rect(0, y, g_w, 1, wall_rgb(y));
    /* faint watermark wordmark in the middle of the desktop */
    const char* wm[5] = {
        "#   #   ###   #   #    #",
        "##  #  #   #  #   #   # ",
        "# # #  #   #  #   #  ####",
        "#  ##  #   #   # #   #   ",
        "#   #   ###     #    #   ",
    };
    uint32_t wm_color = 0x1E3A55;
    for (int i = 0; i < 5; ++i) {
        int cols = (int)kstd::strlen(wm[i]);
        int px = (g_w - cols * 8) / 2;
        int py = (g_h / 2 - 40) / 16 + i;
        gfx.draw_text(px / 8, py, wm[i], wm_color, wall_rgb(py * 16));
    }
    int py = (g_h / 2 + 60) / 16;
    gfx.draw_text((g_w - 80) / 16, py, "NovaOS 1.0", 0x28486A, wall_rgb(py * 16));
}

void draw_logo_mark(int x, int y, int s, uint32_t bg) {
    /* a hexagon badge with an N inside: the boot emblem shrunk down */
    gfx.fill_rect(x, y, s, s, bg);
    uint32_t c = kAccent;
    int h = s / 2;
    for (int i = 0; i < h / 2; ++i) {
        gfx.fill_rect(x + h / 2 - i, y + i, i * 2 + 1, 1, c);
        gfx.fill_rect(x + h / 2 - i, y + s - 1 - i, i * 2 + 1, 1, c);
    }
    gfx.frame_rect(x, y, s, s, 0x1D4A63);
    gfx.draw_char(x / 8 + 1, y / 16 + 1, 'N', kAccent, bg);
}

void draw_topbar() {
    gfx.fill_rect(0, 0, g_w, kTopBar, kBar);
    gfx.fill_rect(0, kTopBar - 1, g_w, 1, kBarLine);
    gfx.draw_char(1, 0, 'N', kAccent, kBar);
    gfx.draw_text(2, 0, "NovaOS 1.0", kText, kBar);
    put_utf8(14 * 8, 0, "桌面", kDim, kBar);

    clock_tick();
    uint32_t hour = g_clock_hh;
    int min = g_clock_mm;
    char t[8];
    t[0] = (char)('0' + (int)(hour / 10) % 10);
    t[1] = (char)('0' + (int)hour % 10);
    t[2] = ':';
    t[3] = (char)('0' + min / 10 % 10);
    t[4] = (char)('0' + min % 10);
    t[5] = 0;
    gfx.draw_text((g_w - 50) / 8, 0, t, kText, kBar);

    /* exit / close buttons on the right of the top bar */
    g_btn_exit = Rect{g_w - 150, 3, 60, 20};
    gfx.fill_rect(g_btn_exit.x, g_btn_exit.y, g_btn_exit.w, g_btn_exit.h, 0x24303C);
    put_utf8(g_btn_exit.x + 12, 0, "退出", kText, 0x24303C);
    g_btn_power = Rect{g_w - 80, 3, 20, 20};
    gfx.fill_rect(g_btn_power.x, g_btn_power.y, g_btn_power.w, g_btn_power.h, 0x5A2A2A);
    gfx.draw_char(g_btn_power.x / 8, 0, 'x', kText, 0x5A2A2A);
}

void draw_taskbar() {
    int y = g_h - kTaskBar;
    gfx.fill_rect(0, y, g_w, kTaskBar, kBar);
    gfx.fill_rect(0, y, g_w, 1, kBarLine);
    g_btn_files = Rect{6, y + 4, 96, 22};
    g_btn_term = Rect{108, y + 4, 96, 22};
    g_btn_calc = Rect{210, y + 4, 76, 22};
    g_btn_browser = Rect{292, y + 4, 76, 22};
    uint32_t bf = (g_focus == KFiles) ? 0x1B4159 : kBtn;
    uint32_t bt = (g_focus == KTerm) ? 0x1B4159 : kBtn;
    uint32_t bc = (g_focus == KCalc) ? 0x1B4159 : kBtn;
    gfx.fill_rect(g_btn_files.x, g_btn_files.y, g_btn_files.w, g_btn_files.h, bf);
    gfx.fill_rect(g_btn_term.x, g_btn_term.y, g_btn_term.w, g_btn_term.h, bt);
    put_utf8(g_btn_files.x + 10, g_btn_files.y + 3, "文件管理器", kText, (g_focus == KFiles) ? 0x1B4159 : kBtn);
    put_utf8(g_btn_term.x + 26, g_btn_term.y + 3, "终端", kText, (g_focus == KTerm) ? 0x1B4159 : kBtn);
    gfx.fill_rect(g_btn_calc.x, g_btn_calc.y, g_btn_calc.w, g_btn_calc.h, bc);
    put_utf8(g_btn_calc.x + 14, g_btn_calc.y + 3, "计算器", kText, bc);
    uint32_t bb = (g_focus == KBrowser) ? 0x1B4159 : kBtn;
    gfx.fill_rect(g_btn_browser.x, g_btn_browser.y, g_btn_browser.w, g_btn_browser.h, bb);
    put_utf8(g_btn_browser.x + 14, g_btn_browser.y + 3, "浏览器", kText, bb);
    put_utf8(g_w - 200, y + 7, "单击快捷方式打开", kDim, kBar);
}

void draw_icon(const Rect& r, int kind, const char* label) {
    gfx.fill_rect(r.x, r.y, r.w, r.h, kIconBg);
    gfx.frame_rect(r.x, r.y, r.w, r.h, 0x24506B);
    gfx.frame_rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, 0x0F2738);
    if (kind == KCalc) {
        /* a phone-style keypad: a screen strip and a 3x3 grid of keys */
        int bx = r.x + 14, by = r.y + 12;
        gfx.fill_rect(bx, by, r.w - 28, 14, 0x081A26);
        gfx.fill_rect(bx + 2, by + 12, r.w - 32, 1, kAccent);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                gfx.fill_rect(bx + 2 + col * 12, by + 20 + row * 8, 9, 6, 0x9FE0FF);
    } else if (kind == KFiles) {
        /* a drawer: lid, body and two folders */
        int bx = r.x + 12, by = r.y + 14;
        gfx.fill_rect(bx, by + 8, r.w - 24, r.h - 26, 0x2A6C8F);
        gfx.fill_rect(bx, by + 8, 16, 6, 0x39E1C2);
        gfx.fill_rect(bx + 8, by + 20, r.w - 40, 10, 0xE8F4FF);
        gfx.fill_rect(bx + 20, by + 24, r.w - 48, 10, 0x9FE0FF);
    } else if (kind == KBrowser) {
        /* a page: title bar strip, then a few lines of "text" */
        int bx = r.x + 10, by = r.y + 12;
        gfx.fill_rect(bx, by, r.w - 20, r.h - 24, 0x102A3C);
        gfx.frame_rect(bx, by, r.w - 20, r.h - 24, kAccent);
        gfx.fill_rect(bx + 2, by + 2, r.w - 24, 7, 0x1D4A63);
        for (int row = 0; row < 3; ++row)
            gfx.fill_rect(bx + 5, by + 13 + row * 6, r.w - 32 - row * 6, 2, 0x9FE0FF);
    } else {
        int bx = r.x + 10, by = r.y + 12;
        gfx.fill_rect(bx, by, r.w - 20, r.h - 24, 0x102A3C);
        gfx.frame_rect(bx, by, r.w - 20, r.h - 24, kAccent);
        gfx.draw_text((bx + 6) / 8, (by + 8) / 16, ">_", kAccent, 0x102A3C);
    }
    center_utf8(r.x + r.w / 2, r.y + r.h + 6, label, kText, kWall);
}

int u2s(char* dst, uint32_t v) {
    char rev[12];
    int n = 0, k = 0;
    if (v == 0) { dst[k++] = '0'; return k; }
    while (v > 0) { rev[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    while (n) dst[k++] = rev[--n];
    return k;
}

void size_text(char* out, int cap, uint32_t v) {
    char num[20];
    int k = 0;
    if (v >= 1024) {
        uint32_t kk = v / 1024, rem = (v % 1024) * 10 / 1024;
        k = u2s(num, kk);
        num[k++] = '.';
        num[k++] = (char)('0' + (int)rem);
        num[k++] = 'K';
    } else {
        k = u2s(num, v);
        num[k++] = 'B';
    }
    num[k] = 0;
    kstd::copy(out, num, cap);
}

int files_rows(Window& w) {
    int rows = (w.r.y + w.r.h - 8 - (w.r.y + 40)) / 16;
    return rows < 1 ? 1 : rows;
}


/* ---------------------------------------------------------------- */
/* calculator window                                                 */
/* ---------------------------------------------------------------- */
const int kCalcCols = 4;
int calc_rows() { return g_calc_adv ? 6 : 5; }

/* "+ - * / % ^ ( )" keys plus digits, Enter-style equals and backspace. */
const char* calc_key(int row, int col) {
    static const char* basic[5][4] = {
        {"C", "(", ")", "/"},
        {"7", "8", "9", "*"},
        {"4", "5", "6", "-"},
        {"1", "2", "3", "+"},
        {"0", ".", "=", "退格"},
    };
    static const char* adv[1][4] = {{"sqrt", "^", "%", "abs"}};
    if (g_calc_adv && row == 0) return adv[0][col];
    int r = g_calc_adv ? row - 1 : row;
    if (r < 0 || r > 4 || col < 0 || col >= kCalcCols) return "";
    return basic[r][col];
}

Rect calc_display_rect() {
    Window& w = g_win[KCalc];
    return Rect{w.r.x + 10, w.r.y + 22, w.r.w - 92, 48};
}

Rect calc_key_rect(int row, int col) {
    Window& w = g_win[KCalc];
    int pad = 10, gap = 6;
    int top = w.r.y + 22 + 48 + 10;
    int rows = calc_rows();
    int bw = (w.r.w - 2 * pad - (kCalcCols - 1) * gap) / kCalcCols;
    int bh = (w.r.h - (top - w.r.y) - pad - (rows - 1) * gap) / rows;
    return Rect{w.r.x + pad + col * (bw + gap), top + row * (bh + gap), bw, bh};
}

/* the 高级 toggle sits in the display corner */
Rect calc_adv_rect() {
    Window& w = g_win[KCalc];
    return Rect{w.r.x + w.r.w - 76, w.r.y + 34, 66, 24};
}

void calc_append(const char* text) {
    unsigned n = kstd::strlen(g_calc_expr);
    for (const char* p = text; *p && n + 2 < sizeof(g_calc_expr); ++p) g_calc_expr[n++] = *p;
    g_calc_expr[n] = 0;
}

void calc_backspace() {
    unsigned n = kstd::strlen(g_calc_expr);
    if (n) g_calc_expr[--n] = 0;
}

void calc_equals() {
    if (!g_calc_expr[0]) { kstd::copy(g_calc_out, "0", sizeof(g_calc_out)); return; }
    double v = 0;
    char err[32] = {};
    if (!calc_eval(g_calc_expr, &v, err, sizeof(err))) {
        g_calc_err = true;
        kstd::copy(g_calc_out, err, sizeof(g_calc_out));
        return;
    }
    g_calc_err = false;
    calc_format(g_calc_out, sizeof(g_calc_out), v);
}

void calc_press(const char* key) {
    if (!key[0]) return;
    if (kstd::strcmp(key, "C") == 0) {
        g_calc_expr[0] = 0;
        kstd::copy(g_calc_out, "0", sizeof(g_calc_out));
        g_calc_err = false;
    } else if (kstd::strcmp(key, "退格") == 0) {
        calc_backspace();
    } else if (kstd::strcmp(key, "=") == 0) {
        calc_equals();
    } else if (kstd::strcmp(key, "sqrt") == 0) {
        calc_append("sqrt(");
    } else if (kstd::strcmp(key, "abs") == 0) {
        calc_append("abs(");
    } else {
        calc_append(key);
    }
}

void draw_calc() {
    Window& w = g_win[KCalc];
    Rect& r = w.r;
    Rect d = calc_display_rect();
    gfx.fill_rect(d.x, d.y, d.w, d.h, 0x081A26);
    gfx.frame_rect(d.x, d.y, d.w, d.h, 0x24506B);

    /* expression, right aligned, one 8x16 cell per byte */
    int cells = (int)kstd::strlen(g_calc_expr);
    int maxc = (d.w - 12) / 8;
    int skip = cells > maxc ? cells - maxc : 0;
    char shown[48];
    kstd::copy(shown, g_calc_expr + skip, sizeof(shown));
    int nx = d.x + 6 + (maxc - (int)kstd::strlen(shown)) * 8;
    gfx.draw_text(nx / 8, (d.y + 6) / 16, shown, kAccent, 0x081A26);
    /* result */
    const char* out = g_calc_out;
    int oc = (int)kstd::strlen(out);
    int ox = d.x + d.w - 8 - oc * 8;
    gfx.draw_text(ox / 8, (d.y + 28) / 16, out, g_calc_err ? 0xE07070 : kText, 0x081A26);

    /* 高级 toggle */
    Rect ab = calc_adv_rect();
    gfx.fill_rect(ab.x, ab.y, ab.w, ab.h, g_calc_adv ? kAccent : kBtn);
    put_utf8(ab.x + 6, ab.y + 2, g_calc_adv ? "高级 开" : "高级 关",
             g_calc_adv ? 0x081A26 : kText, g_calc_adv ? kAccent : kBtn);

    int rows = calc_rows();
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < kCalcCols; ++col) {
            const char* key = calc_key(row, col);
            Rect k = calc_key_rect(row, col);
            bool is_eq = kstd::strcmp(key, "=") == 0;
            uint32_t bg = is_eq ? kAccent : kBtn;
            uint32_t fg = is_eq ? 0x081A26 : kText;
            gfx.fill_rect(k.x, k.y, k.w, k.h, bg);
            gfx.frame_rect(k.x, k.y, k.w, k.h, 0x24506B);
            if (kstd::strcmp(key, "退格") == 0 || kstd::strcmp(key, "高级 开") == 0) {
                put_utf8(k.x + (k.w - 32) / 2, k.y + (k.h - 16) / 2, key, fg, bg);
            } else if (*key) {
                int kc = (int)kstd::strlen(key);
                gfx.draw_text((k.x + (k.w - kc * 8) / 2) / 8, (k.y + (k.h - 16) / 2) / 16,
                              key, fg, bg);
            }
        }
    }
}

/* mouse press inside the calculator: returns true when it was consumed */
bool calc_click(int px, int py) {
    Window& w = g_win[KCalc];
    if (!w.open || !w.r.inside(px, py)) return false;
    if (calc_adv_rect().inside(px, py)) {
        g_calc_adv = !g_calc_adv;
        return true;
    }
    int rows = calc_rows();
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < kCalcCols; ++col) {
            Rect k = calc_key_rect(row, col);
            if (!k.inside(px, py)) continue;
            calc_press(calc_key(row, col));
            return true;
        }
    return true;
}

/* keyboard input for the calculator window */
bool calc_key_input(int k) {
    if (k == '\t') { g_calc_adv = !g_calc_adv; return true; }
    if (k == 'c' || k == 'C') { g_calc_expr[0] = 0; kstd::copy(g_calc_out, "0", sizeof(g_calc_out)); return true; }
    if (k == 's' || k == 'S') { calc_append("sqrt("); return true; }
    if (k == 'a' || k == 'A') { calc_append("abs("); return true; }
    if (k == '\n') { calc_equals(); return true; }
    if (k == '\b') { calc_backspace(); return true; }
    if (k >= '0' && k <= '9') {
        char d[2] = {(char)k, 0};
        calc_append(d);
        return true;
    }
    char o[2] = {(char)k, 0};
    if (k == '+' || k == '-' || k == '*' || k == '/' || k == '^' ||
        k == '%' || k == '(' || k == ')' || k == '.') {
        calc_append(o);
        return true;
    }
    return false;
}

/* Hard-wrap the plain text into rows of kBrowseCols characters.  UTF-8
 * sequences are kept whole, so a Chinese title never gets a half glyph. */
void browse_wrap() {
    g_bline_n = 0;
    uint32_t i = 0, start = 0;
    int col = 0;
    int n = g_btxt_n;
    while ((int)i < n && g_bline_n < kBrowseLines) {
        unsigned char c = (unsigned char)g_btxt[i];
        if (c == '\n') {
            g_bline[g_bline_n].off = start;
            g_bline[g_bline_n].len = (uint16_t)(i - start);
            ++g_bline_n;
            ++i;
            start = i;
            col = 0;
            continue;
        }
        int cl = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        if ((int)i + cl > n) cl = 1;
        if (col + 1 > kBrowseCols) {
            g_bline[g_bline_n].off = start;
            g_bline[g_bline_n].len = (uint16_t)(i - start);
            ++g_bline_n;
            start = i;
            col = 0;
            continue;                     /* re-test this same character */
        }
        i += (uint32_t)cl;
        ++col;
    }
    if (g_bline_n < kBrowseLines && (int)start < n) {
        g_bline[g_bline_n].off = start;
        g_bline[g_bline_n].len = (uint16_t)(n - start);
        ++g_bline_n;
    }
}

/* Fetch `url` and load it into the window.  Blocking: the desktop is frozen
 * for the length of the exchange, which is what a single-threaded kernel can
 * offer, and the status line says so while it happens. */
void browse_load(const char* url) {
    if (!url || !*url) return;
    kstd::copy(g_burl, url, sizeof(g_burl));
    g_burl_n = (int)kstd::strlen(g_burl);
    kstd::copy(g_bstatus, "\xE5\x8A\xA0\xE8\xBD\xBD\xE4\xB8\xAD ...", sizeof(g_bstatus));
    damage(win_rect(KBrowser));

    char err[48] = {};
    int n = net.http_get(url, (uint8_t*)g_bbuf, kBrowseMax - 1, err, sizeof(err));
    if (n < 0) {
        kstd::copy(g_bstatus, "\xE5\xA4\xB1\xE8\xB4\xA5\xEF\xBC\x9A", sizeof(g_bstatus));
        kstd::append_str(g_bstatus, err, sizeof(g_bstatus));
        g_btxt_n = 0;
        g_bline_n = 0;
        return;
    }
    g_bbuf[n] = 0;
    g_btxt_n = html_to_text(g_bbuf, n, g_btxt, kBrowseText);
    browse_wrap();
    g_bloaded = true;

    char num[12];
    int k = u2s(num, (uint32_t)n);
    num[k] = 0;
    kstd::copy(g_bstatus, "\xE5\xB7\xB2\xE5\x8A\xA0\xE8\xBD\xBD ", sizeof(g_bstatus));
    kstd::append_str(g_bstatus, num, sizeof(g_bstatus));
    kstd::append_str(g_bstatus, " B / ", sizeof(g_bstatus));
    k = u2s(num, (uint32_t)g_bline_n);
    num[k] = 0;
    kstd::append_str(g_bstatus, num, sizeof(g_bstatus));
    kstd::append_str(g_bstatus, " \xE8\xA1\x8C", sizeof(g_bstatus));
}

bool browse_key(int k) {
    Window& w = g_win[KBrowser];
    int rows = (w.r.h - 76) / 16;
    if (rows < 1) rows = 1;
    if (k == '\n') { browse_load(g_burl); damage(win_rect(KBrowser)); return true; }
    if (k == '\b') { if (g_burl_n > 0) { g_burl[--g_burl_n] = 0; } return true; }
    if (k == KeyUp) { if (w.top > 0) --w.top; return true; }
    if (k == KeyDown) { ++w.top; return true; }
    if (k == KeyPageUp) { w.top -= rows; if (w.top < 0) w.top = 0; return true; }
    if (k == KeyPageDown) { w.top += rows; return true; }
    if (k == KeyHome) { w.top = 0; return true; }
    if (k == KeyEnd) { w.top = g_bline_n; return true; }
    if (k >= 32 && k < 127) {
        if (g_burl_n < (int)sizeof(g_burl) - 1) {
            g_burl[g_burl_n++] = (char)k;
            g_burl[g_burl_n] = 0;
        }
        return true;
    }
    return false;
}

void draw_window(int idx) {
    Window& w = g_win[idx];
    if (!w.open) return;
    Rect& r = w.r;
    bool active = (idx == g_focus);
    gfx.fill_rect(r.x + 3, r.y + 3, r.w, r.h, 0x081A26);      /* drop shadow */
    gfx.fill_rect(r.x, r.y, r.w, r.h, kWinBody);
    uint32_t tb = active ? kTitleBar : kTitleIdle;
    gfx.fill_rect(r.x, r.y, r.w, 16, tb);
    gfx.frame_rect(r.x, r.y, r.w, r.h, active ? 0x2C5E7C : 0x183448);

    const char* title = idx == KFiles ? "文件管理器"
                      : idx == KTerm ? "终端"
                      : idx == KCalc ? "计算器"
                      : idx == KBrowser ? "浏览器" : "文件查看器";
    put_utf8(r.x + 8, r.y, title, active ? kText : kDim, tb);
    /* close button */
    gfx.fill_rect(r.x + r.w - 16, r.y, 16, 16, kClose);
    gfx.draw_char((r.x + r.w - 16) / 8, r.y / 16, 'x', 0xFFFFFF, kClose);

    int cx = r.x + 8, cy = r.y + 16;
    if (idx == KCalc) {
        draw_calc();
    } else if (idx == KFiles) {
        cy += 4;
        put_utf8(cx, cy, g_dir, kAccent, kWinBody);
        char cnt[16];
        int k = u2s(cnt, (uint32_t)disp_count());
        cnt[k++] = 0;
        put_utf8(r.x + r.w - 8 * (k + 4), cy, cnt, kDim, kWinBody);
        cy += 20;

        int rows = files_rows(w);
        if (w.sel < w.top) w.top = w.sel;
        if (w.sel >= w.top + rows) w.top = w.sel - rows + 1;
        if (w.top < 0) w.top = 0;
        int total = disp_count();
        for (int i = w.top; i < total && i < w.top + rows; ++i) {
            const JafsStat* e = disp_at(i);
            bool hi = (i == w.sel);
            uint32_t bg = hi ? (active ? 0x1B4159 : 0x16303F) : kWinBody;
            if (hi) gfx.fill_rect(cx - 4, cy, r.w - 20, 16, bg);
            if (!e) {
                gfx.fill_rect(cx, cy + 4, 10, 9, 0x39E1C2);
                put_utf8(cx + 16, cy, "..  上一级", kDim, bg);
            } else {
                gfx.fill_rect(cx, cy + 4, 10, 9, e->type == 2 ? 0x39E1C2 : 0x9FE0FF);
                put_utf8(cx + 16, cy, e->name, kText, bg);
                char sz[16];
                size_text(sz, sizeof(sz), e->size);
                put_utf8(r.x + r.w - 64, cy, sz, kDim, bg);
            }
            cy += 16;
        }
        if (total == 0)
            put_utf8(cx, cy, jafs.mounted() ? "（空目录）" : "JAFS 未挂载", 0xE0A0A0, kWinBody);

        if (total > rows) {                       /* scrollbar on the right edge */
            int bx = r.x + r.w - 8, by = r.y + 40, bh = rows * 16;
            gfx.fill_rect(bx, by, 4, bh, 0x16303F);
            int th = bh * rows / total;
            if (th < 10) th = 10;
            int span = total - rows;
            int off = span > 0 ? (bh - th) * w.top / span : 0;
            gfx.fill_rect(bx, by + off, 4, th, kAccent);
        }
    } else if (idx == KViewer) {
        cy += 4;
        int rows = (r.y + r.h - 30 - cy) / 16;
        if (rows < 1) rows = 1;
        int max_top = g_vline_n - rows;
        if (max_top < 0) max_top = 0;
        if (w.top > max_top) w.top = max_top;
        if (w.top < 0) w.top = 0;
        char tmp[256];
        int drew = 0;
        for (int i = 0; i < rows; ++i) {
            int ln = w.top + i;
            if (ln >= g_vline_n) break;
            const VLine& l = g_vline[ln];
            int len = l.len;
            if (len > (int)sizeof(tmp) - 1) len = (int)sizeof(tmp) - 1;
            for (int j = 0; j < len; ++j) tmp[j] = (char)g_vbuf[l.off + (uint32_t)j];
            tmp[len] = 0;
            put_utf8(cx, cy, tmp, kText, kWinBody);
            cy += 16;
            ++drew;
        }
        if (drew == 0) {
            const char* why = "（空文件）";
            if (g_vbinary) why = "（二进制文件，文本查看器读不了；用 open 或改成对应的打开方式）";
            else if (g_vtotal > kViewMax) why = "（文件超过 8 KiB，查看器只读前 8 KiB）";
            put_utf8(cx, cy, why, kDim, kWinBody);
        }

        gfx.fill_rect(cx, r.y + r.h - 22, r.w - 16, 1, 0x2C5E7C);
        char st[96];
        kstd::copy(st, g_vname, sizeof(st));
        kstd::append_str(st, "  ", sizeof(st));
        char sz[16];
        size_text(sz, sizeof(sz), g_vsize);
        kstd::append_str(st, sz, sizeof(st));
        kstd::append_str(st, "    上下翻页   Esc 关闭", sizeof(st));
        put_utf8(cx, r.y + r.h - 20, st, kDim, kWinBody);
    } else if (idx == KBrowser) {
        /* address bar */
        gfx.fill_rect(cx - 4, cy + 2, r.w - 12, 18, 0x081A26);
        gfx.frame_rect(cx - 4, cy + 2, r.w - 12, 18, 0x1D4A63);
        put_utf8(cx, cy + 2, g_burl, kAccent, 0x081A26);
        if (active) {
            int px = cx + 8 * g_burl_n;
            if (px > r.x + r.w - 14) px = r.x + r.w - 14;
            gfx.fill_rect(px, cy + 5, 6, 12, kAccent);
        }
        cy += 24;

        int rows = (r.y + r.h - 26 - cy) / 16;
        if (rows < 1) rows = 1;
        int max_top = g_bline_n - rows;
        if (max_top < 0) max_top = 0;
        if (w.top > max_top) w.top = max_top;
        if (w.top < 0) w.top = 0;

        char tmp[300];
        int drew = 0;
        for (int i = 0; i < rows; ++i) {
            int ln = w.top + i;
            if (ln >= g_bline_n) break;
            const BLine& l = g_bline[ln];
            int len = l.len;
            if (len > (int)sizeof(tmp) - 1) len = (int)sizeof(tmp) - 1;
            for (int j = 0; j < len; ++j) tmp[j] = g_btxt[l.off + (uint32_t)j];
            tmp[len] = 0;
            put_utf8(cx, cy, tmp, kText, kWinBody);
            cy += 16;
            ++drew;
        }
        if (drew == 0)
            put_utf8(cx, cy, "（回车加载地址栏里的网址）", kDim, kWinBody);

        gfx.fill_rect(cx, r.y + r.h - 22, r.w - 16, 1, 0x2C5E7C);
        put_utf8(cx, r.y + r.h - 20, g_bstatus, kDim, kWinBody);
    } else {
        cy += 4;
        for (int i = 0; i < g_term_n; ++i) {
            if (cy + 16 > r.y + r.h - 32) break;
            put_utf8(cx, cy, g_term[i], kText, kWinBody);
            cy += 16;
        }
        /* prompt line */
        int py = r.y + r.h - 24;
        gfx.fill_rect(cx, py, r.w - 16, 1, 0x2C5E7C);
        gfx.draw_text((cx + 2) / 8, (py + 4) / 16, "nova>", kAccent, kWinBody);
        gfx.draw_text((cx + 50) / 8, (py + 4) / 16, g_input, kText, kWinBody);
        if (active)
            gfx.fill_rect(cx + 50 + 8 * (int)g_input_n, py + 5, 6, 14, kAccent);
    }
}

void paint_region() {
    draw_wallpaper();
    draw_icon(g_icon_files, KFiles, "文件管理器");
    draw_icon(g_icon_term, KTerm, "终端");
    draw_icon(g_icon_calc, KCalc, "计算器");
    draw_icon(g_icon_browser, KBrowser, "浏览器");
    for (int i = 0; i < kWinCount; ++i) draw_window(g_z[i]);
    draw_topbar();
    draw_taskbar();
}

/* Repaint every damaged rectangle with the clip set to it, then let the
 * damage map inside Gfx decide which pixels actually reach the framebuffer. */
void paint() {
    if (!gfx.active()) return;
    mouse.hide();
    for (int i = 0; i < g_dmg_n; ++i) {
        Rect r = g_dmg[i];
        gfx.set_clip(r.x, r.y, r.w, r.h);
        paint_region();
    }
    gfx.clear_clip();
    g_dmg_n = 0;
    gfx.present();
    ++g_frames;
    mouse.redraw();
}

void draw_all() {
    damage_all();
    paint();
}

/* ---------------------------------------------------------------- */
/* terminal built-ins                                                */
/* ---------------------------------------------------------------- */
void term_echo(const char* s) { append_line(s); }

void term_ls(const char* path) {
    JafsStat st[24];
    int n = 0;
    if (!jafs.list_dir(path, st, 24, &n) || n <= 0) { term_echo("  （空目录或无法读取）"); return; }
    char line[64];
    for (int i = 0; i < n && i < 12; ++i) {
        kstd::copy(line, "  ", sizeof(line));
        kstd::append_str(line, st[i].name, sizeof(line));
        if (st[i].type == 2) kstd::append_str(line, "/", sizeof(line));
        char num[16];
        int v = (int)st[i].size, k = 0;
        if (v == 0) num[k++] = '0';
        char rev[12]; int rn = 0;
        while (v > 0) { rev[rn++] = (char)('0' + v % 10); v /= 10; }
        while (rn) num[k++] = rev[--rn];
        num[k] = 0;
        kstd::append_str(line, "  ", sizeof(line));
        kstd::append_str(line, num, sizeof(line));
        kstd::append_str(line, " B", sizeof(line));
        term_echo(line);
    }
}

void open_win(int idx);

/* splits the typed line into words for the 1.0 command table */
int split_words(char* s, char** out, int max) {
    int n = 0;
    while (*s && n < max) {
        while (*s == ' ' || *s == '\t') ++s;
        if (!*s) break;
        out[n++] = s;
        while (*s && *s != ' ' && *s != '\t') ++s;
        if (*s) *s++ = 0;
    }
    return n;
}

void run_line() {
    g_input[g_input_n] = 0;
    char cmd[80];
    kstd::copy(cmd, g_input, sizeof(cmd));
    char shown[80];
    kstd::copy(shown, "nova> ", sizeof(shown));
    kstd::append_str(shown, cmd, sizeof(shown));
    term_echo(shown);
    g_input_n = 0;
    g_input[0] = 0;

    if (kstd::strcmp(cmd, "gui off") == 0 || kstd::strcmp(cmd, "exit") == 0 ||
        kstd::strcmp(cmd, "quit") == 0) {
        term_echo("正在关闭桌面 ...");
        g_exit = true;
        return;
    }
    if (kstd::starts_with(cmd, "view ") || kstd::starts_with(cmd, "cat ")) {
        const char* p = cmd + (cmd[1] == 'i' ? 5 : 4);   /* 5 for "view ", 4 for "cat " */
        while (*p == ' ') ++p;
        if (*p) {
            const char* nm = p;
            for (const char* q = p; *q; ++q) if (*q == '/') nm = q + 1;
            open_by_assoc(p, nm, 0);
            return;
        }
    }
    if (kstd::strcmp(cmd, "help") == 0) {
        term_echo("内置命令：help ver ls app system files view term calc assoc open clear gui off");
        return;
    }
    if (kstd::strcmp(cmd, "ver") == 0) {
        term_echo("NovaOS 1.0  桌面终端  (内核 1.0, 800x600)");
        return;
    }
    if (kstd::strcmp(cmd, "ls") == 0) { term_ls("/"); return; }
    if (kstd::strcmp(cmd, "app") == 0) { term_ls("/app"); return; }
    if (kstd::strcmp(cmd, "system") == 0) { term_ls("/system"); return; }
    if (kstd::strcmp(cmd, "clear") == 0) { g_term_n = 0; return; }
    if (kstd::strcmp(cmd, "files") == 0) { open_win(KFiles); return; }
    if (kstd::strcmp(cmd, "view") == 0 || kstd::strcmp(cmd, "cat") == 0) {
        open_viewer("/README.TXT", "README.TXT", 0);
        return;
    }
    if (kstd::strcmp(cmd, "term") == 0) { open_win(KTerm); return; }
    if (kstd::strcmp(cmd, "calc") == 0 || kstd::strcmp(cmd, "计算器") == 0) {
        open_win(KCalc);                 /* bare word: show the keypad */
        return;
    }
    {
        /* 1.0: the package / account / calculator commands live in cmds10.cpp
         * so the text console and this window behave identically.  Their say()
         * output lands here because run() installed the window sink. */
        char* words[16];
        int n = split_words(cmd, words, 15);
        if (n > 0 && (kstd::strcmp(words[0], "apj") == 0 ||
                      kstd::strcmp(words[0], "usr") == 0 ||
                      kstd::strcmp(words[0], "su") == 0 ||
                      kstd::strcmp(words[0], "whoami") == 0 ||
                      kstd::strcmp(words[0], "calc") == 0 ||
                      kstd::strcmp(words[0], "assoc") == 0 ||
                      kstd::strcmp(words[0], "open") == 0 ||
                      kstd::strcmp(words[0], "net") == 0 ||
                      kstd::strcmp(words[0], "计算器") == 0)) {
            if (kstd::strcmp(words[0], "apj") == 0) cmd10_apj(n, words);
            else if (kstd::strcmp(words[0], "usr") == 0) cmd10_usr(n, words);
            else if (kstd::strcmp(words[0], "su") == 0) cmd10_su(n, words);
            else if (kstd::strcmp(words[0], "whoami") == 0) cmd10_whoami(n, words);
            else if (kstd::strcmp(words[0], "assoc") == 0) cmd10_assoc(n, words);
            else if (kstd::strcmp(words[0], "net") == 0) cmd10_net(n, words);
            else if (kstd::strcmp(words[0], "open") == 0) {
                /* a .jaj opened this way must print into this window too */
                jaj_set_output(jaj_sink_putc, jaj_sink_clear);
                cmd10_open(n, words);
                jaj_set_output(nullptr, nullptr);
                jaj_sink_flush();
            }
            else cmd10_calc(n, words);
            damage_all();
            return;
        }
    }
    if (cmd[0] == 0) return;
    {
        /* an installed package, called by its bare name */
        char* words[16];
        int n = split_words(cmd, words, 15);
        if (n > 0) {
            char err[48] = {};
            jaj_set_output(jaj_sink_putc, jaj_sink_clear);
            int code = run_app(words[0], n, words, err, sizeof(err));
            jaj_set_output(nullptr, nullptr);
            jaj_sink_flush();
            if (code != -2) {
                if (code < 0) term_echo(err);
                else term_echo("[program exited]");
                damage_all();
                return;
            }
        }
    }
    char msg[80];
    kstd::copy(msg, "  未知命令：", sizeof(msg));
    kstd::append_str(msg, cmd, sizeof(msg));
    term_echo(msg);
}

/* ---------------------------------------------------------------- */
/* input                                                             */
/* ---------------------------------------------------------------- */
/* terminal window: type a line, Enter runs it */
bool term_key(int k) {
    if (k == '\n') { run_line(); return true; }
    if (k == '\b') { if (g_input_n) { g_input[--g_input_n] = 0; return true; } return false; }
    if (k >= 0x100) return false;
    if (g_input_n < sizeof(g_input) - 1) {
        g_input[g_input_n++] = (char)k;
        g_input[g_input_n] = 0;
        return true;
    }
    return false;
}

/* file manager: move the cursor, Enter opens, Backspace walks up a level */
bool files_key(int k) {
    Window& w = g_win[KFiles];
    int total = disp_count();
    int rows = files_rows(w);
    switch (k) {
    case KeyUp:    if (w.sel > 0) --w.sel; return true;
    case KeyDown:  if (w.sel + 1 < total) ++w.sel; return true;
    case KeyHome:  w.sel = 0; w.top = 0; return true;
    case KeyEnd:   w.sel = total > 0 ? total - 1 : 0; return true;
    case KeyPageUp: w.sel -= rows; if (w.sel < 0) w.sel = 0; return true;
    case KeyPageDown: w.sel += rows; if (w.sel >= total) w.sel = total > 0 ? total - 1 : 0; return true;
    case '\n':    open_entry(w.sel); return true;
    case '\b':
    case KeyLeft: go_up(); return true;
    default: return false;
    }
}

/* viewer: scroll by a line (or a screenful), Esc is handled globally */
bool viewer_key(int k) {
    Window& w = g_win[KViewer];
    int rows = (w.r.h - 46) / 16;
    if (rows < 1) rows = 1;
    switch (k) {
    case KeyUp:   if (w.top > 0) --w.top; return true;
    case KeyDown: ++w.top; return true;
    case KeyPageUp: w.top -= rows; if (w.top < 0) w.top = 0; return true;
    case KeyPageDown: w.top += rows; return true;
    case KeyHome: w.top = 0; return true;
    case KeyEnd:  w.top = g_vline_n; return true;    /* clamped on draw */
    default: return false;
    }
}

bool key(int k) {
    if (k == KeyEsc) {
        if (g_focus >= 0 && g_win[g_focus].open) {
            int idx = g_focus;
            damage(win_rect(idx));
            g_win[idx].open = false;
            /* hand the keyboard to whatever is still open: leaving it on -1
             * made the desktop look frozen after closing a window with Esc */
            refocus_top();
            return true;
        }
        g_exit = true;
        return false;
    }
    /* F1..F5 open the four built-in windows plus the browser */
    if (k >= KeyF1 && k <= KeyF1 + 4) {
        int idx = k - KeyF1;
        if (idx == KBrowser) open_browser(nullptr);
        else { open_win(idx); damage(win_rect(idx)); }
        return true;
    }
    if (g_focus == KFiles) return files_key(k);
    if (g_focus == KViewer) return viewer_key(k);
    if (g_focus == KBrowser) return browse_key(k);
    if (g_focus == KCalc) return calc_key_input(k);
    if (g_focus == KTerm) return term_key(k);
    return false;
}

bool close_button(int idx, int px, int py) {
    Window& w = g_win[idx];
    return w.open && Rect{w.r.x + w.r.w - 16, w.r.y, 16, 16}.inside(px, py);
}

void open_win(int idx) {
    if (g_win[idx].open) { focus_win(idx); damage(win_rect(idx)); return; }
    g_win[idx].open = true;
    if (idx == KFiles) g_win[idx].r = Rect{140, 80, 344, 264};
    else if (idx == KTerm) g_win[idx].r = Rect{216, 160, 464, 304};
    else if (idx == KCalc) g_win[idx].r = Rect{470, 110, 268, 380};
    else if (idx == KBrowser) g_win[idx].r = Rect{120, 56, 620, 424};
    else g_win[idx].r = Rect{120, 96, 560, 368};
    g_win[idx].r.y &= ~15;
    if (idx == KFiles) { load_dir(); g_win[idx].sel = 0; g_win[idx].top = 0; }
    focus_win(idx);
    damage_all();                      /* a new window sits over everything */
}

/* top-most window under the pointer, -1 for the desktop */
int hit_win(int px, int py) {
    for (int i = kWinCount - 1; i >= 0; --i) {
        int idx = g_z[i];
        Window& w = g_win[idx];
        if (w.open && w.r.inside(px, py)) return idx;
    }
    return -1;
}

/* which file-manager row sits under the pointer, -1 for none */
int files_row_at(int px, int py) {
    Window& w = g_win[KFiles];
    if (!w.open || !w.r.inside(px, py)) return -1;
    int top = w.r.y + 40;
    if (py < top) return -1;
    int row = (py - top) / 16 + w.top;
    if (row < 0 || row >= disp_count()) return -1;
    if (px > w.r.x + w.r.w - 20) return -1;          /* scrollbar gutter */
    return row;
}

bool click(int px, int py) {
    /* close buttons first, top-most window wins */
    for (int i = kWinCount - 1; i >= 0; --i) {
        int idx = g_z[i];
        if (!close_button(idx, px, py)) continue;
        damage(win_rect(idx));
        g_win[idx].open = false;
        if (g_focus == idx) refocus_top();
        damage(win_rect(idx));
        return true;
    }

    int idx = hit_win(px, py);
    if (idx >= 0) {
        Window& w = g_win[idx];
        bool was = (g_focus == idx);
        if (!was) focus_win(idx);
        if (Rect{w.r.x, w.r.y, w.r.w, 16}.inside(px, py)) {
            g_dragging = true; g_drag_win = idx;
            g_grab_x = px - w.r.x; g_grab_y = py - w.r.y;
            return true;
        }
        if (idx == KCalc) { calc_click(px, py); damage(win_rect(idx)); return true; }
        if (idx == KFiles) {
            int row = files_row_at(px, py);
            if (row >= 0) {
                if (row == w.sel && was) open_entry(row);   /* second click opens */
                else w.sel = row;
            }
        }
        damage(win_rect(idx));
        return true;
    }

    if (g_btn_exit.inside(px, py) || g_btn_power.inside(px, py)) { g_exit = true; return false; }
    if (g_icon_files.inside(px, py) || g_btn_files.inside(px, py)) { open_win(KFiles); return true; }
    if (g_icon_term.inside(px, py) || g_btn_term.inside(px, py)) { open_win(KTerm); return true; }
    if (g_icon_calc.inside(px, py) || g_btn_calc.inside(px, py)) { open_win(KCalc); return true; }
    if (g_icon_browser.inside(px, py) || g_btn_browser.inside(px, py)) { open_browser(nullptr); return true; }
    /* clicking the wallpaper drops the focus */
    if (g_focus >= 0) {
        if (g_win[g_focus].open) damage(Rect{g_win[g_focus].r.x, g_win[g_focus].r.y, g_win[g_focus].r.w, 20});
        g_focus = -1;
    }
    return false;
}

void drag_to(int px, int py) {
    if (!g_dragging || g_drag_win < 0) return;
    Window& w = g_win[g_drag_win];
    Rect before = win_rect(g_drag_win);
    int nx = px - g_grab_x, ny = py - g_grab_y;
    if (nx < 0) nx = 0;
    if (ny < kTopBar) ny = kTopBar;
    nx &= ~7;                       /* snap to the 8x16 text grid */
    ny &= ~15;
    if (nx + w.r.w > g_w) nx = g_w - w.r.w;
    if (ny + w.r.h > g_h - kTaskBar) ny = g_h - kTaskBar - w.r.h;
    w.r.x = nx; w.r.y = ny;
    damage(before);                 /* erase the pixels the window just left */
    damage(win_rect(g_drag_win));
}

void layout() {
    const GfxMode& m = gfx.mode();
    g_w = (int)m.width;
    g_h = (int)m.height;
    int s = 64;
    g_icon_files = Rect{48, 70, s, s};
    g_icon_term = Rect{48 + s + 40, 70, s, s};
    g_icon_calc = Rect{48 + (s + 40) * 2, 70, s, s};
    g_icon_browser = Rect{48 + (s + 40) * 3, 70, s, s};
    for (int i = 0; i < kWinCount; ++i) { g_win[i].open = false; g_win[i].sel = 0; g_win[i].top = 0; }
    g_z[0] = KFiles; g_z[1] = KTerm; g_z[2] = KViewer; g_z[3] = KCalc; g_z[4] = KBrowser;
    g_focus = -1;
    g_dragging = false;
    g_drag_win = -1;
    g_term_n = 0;
    g_input_n = 0;
    g_input[0] = 0;
    g_dir[0] = '/'; g_dir[1] = 0;
    g_ent_dirty = true;
    g_vsize = 0; g_vline_n = 0; g_vname[0] = 0;
    damage_all();
    append_line("NovaOS 1.0 桌面终端");
    append_line("可用：help ver ls app system calc assoc open net apj usr su whoami");
    append_line("点击窗口即可把键盘交给它，Esc 关闭窗口，再按一次退出桌面");
}

}  // namespace

bool running() { return gfx.active(); }

/* The browser is an apj package: without /app/graphical/BROWSER.JAJ the
 * shortcut explains where to get it instead of pretending it exists. */
bool open_browser(const char* url) {
    if (!gfx.active()) return false;
    bool installed = jafs.mounted() && jafs.find("/app/graphical/BROWSER.JAJ") >= 0;
    if (!installed) {
        open_win(KTerm);
        append_line("浏览器还没有安装：先执行  apj install browser");
        damage_all();
        return false;
    }
    open_win(KBrowser);
    if (url && *url) browse_load(url);
    else if (!g_bloaded) browse_load(g_burl);
    damage(win_rect(KBrowser));
    return true;
}
unsigned frames() { return g_frames; }

void term_say(const char* line) { append_line(line); }

void console_say_local(const char* line) {
    con.set_color(Console::LightGray);
    con << line << "\n";
}

bool run(int open_mask) {
    if (!gfx.active() && !enter_gfx()) return false;
    say_set(term_say);
    say_set_interactive(false);
    layout();
    if (open_mask & kOpenFiles) open_win(KFiles);
    /* a desktop with no window would have nothing to type into: always give
     * the keyboard to the terminal window unless the caller asked otherwise */
    if ((open_mask & kOpenTerm) || open_mask == kOpenNone) open_win(KTerm);
    draw_all();
    bool prev_left = mouse.state().left;
    int last_min = -1;
    /* exactly the five glyph cells "hh:mm", not the power button next to them */
    Rect clock = Rect{(g_w - 50) / 8 * 8, 0, 5 * 8 + 8, 16};
    for (;;) {
        mouse.poll();
        bool dirty = false;
        int k;
        while ((k = kbd.get()) != KeyNone) {
            if (key(k)) {
                dirty = true;
                if (g_focus >= 0) damage(win_rect(g_focus));
            }
        }
        bool left = mouse.state().left;
        int mx = mouse.state().x, my = mouse.state().y;
        if (left && !prev_left) dirty |= click(mx, my);
        else if (left && prev_left && g_dragging) { drag_to(mx, my); dirty = true; }
        if (!left && prev_left) { g_dragging = false; g_drag_win = -1; }
        prev_left = left;

        /* only the clock glyph cells are repainted, and only when the minute
         * really changed - the RTC itself is polled at most once a second */
        clock_tick();
        int stamp = (int)(g_clock_hh * 60 + g_clock_mm);
        if (stamp != last_min) {
            last_min = stamp;
            damage(clock);
            dirty = true;
        }

        if (g_exit) break;
        if (dirty) paint();
        asm volatile("sti; hlt");
    }
    g_exit = false;
    say_set(console_say_local);
    say_set_interactive(true);
    /* the desktop owns the screen; hand it back to the text console */
    if (gfx.active()) {
        mouse.hide();
        leave_gfx();
    }
    con.set_color(Console::LightGray);
    con << "gui: desktop closed, back to the terminal\n";
    return true;
}

}  // namespace gui
}  // namespace nova
