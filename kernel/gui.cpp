/* Extra glyphs baked into the 16x16 font because they appear as file names
 * on disk: 文档 说明 示例 中文 文件管理器 终端 桌面 应用 系统 */
/* NovaOS 0.8 desktop.
 *
 * One framebuffer, one back buffer, no allocations: the desktop owns the
 * screen while it runs and re-draws everything on any event.  Windows are
 * plain structs; the file manager reads the real JAFS tree, the terminal runs
 * a handful of built-ins of its own. */
#include "gui.hpp"
#include "gfx.hpp"
#include "console.hpp"
#include "mouse.hpp"
#include "keyboard.hpp"
#include "jafs.hpp"
#include "kstd.hpp"
#include "hw.hpp"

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
const uint32_t kClose   = 0xD9534F;
const uint32_t kBtn     = 0x17364C;

struct Rect {
    int x, y, w, h;
    bool inside(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum Kind { KFiles = 0, KTerm = 1 };

struct Window {
    bool open = false;
    Rect r = {0, 0, 0, 0};
};

Window g_win[2];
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

/* geometry of the desktop shortcuts, filled by layout() */
Rect g_icon_files, g_icon_term, g_btn_files, g_btn_term, g_btn_exit, g_btn_power;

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

/* ---------------------------------------------------------------- */
/* small helpers                                                     */
/* ---------------------------------------------------------------- */
uint8_t cmos(uint8_t reg) {
    hw::outb(0x70, reg);
    return hw::inb(0x71);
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
    gfx.draw_text((g_w - 80) / 16, py, "NovaOS 0.8", 0x28486A, wall_rgb(py * 16));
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
    gfx.draw_text(2, 0, "NovaOS 0.8", kText, kBar);
    put_utf8(14 * 8, 0, "桌面", kDim, kBar);

    int min = 0;
    uint32_t hour = rtc_hour_min(&min);
    if (hour > 23) hour %= 24;
    if (min > 59) min %= 60;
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
    gfx.fill_rect(g_btn_files.x, g_btn_files.y, g_btn_files.w, g_btn_files.h, kBtn);
    gfx.fill_rect(g_btn_term.x, g_btn_term.y, g_btn_term.w, g_btn_term.h, kBtn);
    put_utf8(g_btn_files.x + 10, g_btn_files.y + 3, "文件管理器", kText, kBtn);
    put_utf8(g_btn_term.x + 26, g_btn_term.y + 3, "终端", kText, kBtn);
    put_utf8(g_w - 200, y + 7, "单击快捷方式打开", kDim, kBar);
}

void draw_icon(const Rect& r, int kind, const char* label) {
    gfx.fill_rect(r.x, r.y, r.w, r.h, kIconBg);
    gfx.frame_rect(r.x, r.y, r.w, r.h, 0x24506B);
    gfx.frame_rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, 0x0F2738);
    if (kind == KFiles) {
        /* a drawer: lid, body and two folders */
        int bx = r.x + 12, by = r.y + 14;
        gfx.fill_rect(bx, by + 8, r.w - 24, r.h - 26, 0x2A6C8F);
        gfx.fill_rect(bx, by + 8, 16, 6, 0x39E1C2);
        gfx.fill_rect(bx + 8, by + 20, r.w - 40, 10, 0xE8F4FF);
        gfx.fill_rect(bx + 20, by + 24, r.w - 48, 10, 0x9FE0FF);
    } else {
        int bx = r.x + 10, by = r.y + 12;
        gfx.fill_rect(bx, by, r.w - 20, r.h - 24, 0x102A3C);
        gfx.frame_rect(bx, by, r.w - 20, r.h - 24, kAccent);
        gfx.draw_text((bx + 6) / 8, (by + 8) / 16, ">_", kAccent, 0x102A3C);
    }
    center_utf8(r.x + r.w / 2, r.y + r.h + 6, label, kText, kWall);
}

void draw_window(int idx) {
    Window& w = g_win[idx];
    if (!w.open) return;
    Rect& r = w.r;
    gfx.fill_rect(r.x + 3, r.y + 3, r.w, r.h, 0x081A26);      /* drop shadow */
    gfx.fill_rect(r.x, r.y, r.w, r.h, kWinBody);
    gfx.fill_rect(r.x, r.y, r.w, 16, kTitleBar);
    gfx.frame_rect(r.x, r.y, r.w, r.h, 0x2C5E7C);

    const char* title = idx == KFiles ? "文件管理器" : "终端";
    put_utf8(r.x + 8, r.y, title, kText, kTitleBar);
    /* close button */
    gfx.fill_rect(r.x + r.w - 16, r.y, 16, 16, kClose);
    gfx.draw_char((r.x + r.w - 16) / 8, r.y / 16, 'x', 0xFFFFFF, kClose);

    int cx = r.x + 8, cy = r.y + 16;
    if (idx == KFiles) {
        cy += 4;
        put_utf8(cx, cy, "JAFS /", kAccent, kWinBody);
        cy += 20;
        JafsStat st[24];
        int n = jafs.mounted() ? jafs.list_root(st, 24) : 0;
        for (int i = 0; i < n; ++i) {
            if (cy + 16 > r.y + r.h - 8) break;
            const char* nm = st[i].name;
            gfx.fill_rect(cx, cy + 4, 10, 9, st[i].type == 2 ? 0x39E1C2 : 0x9FE0FF);
            put_utf8(cx + 16, cy, nm, kText, kWinBody);
            cy += 16;
        }
        if (n == 0) put_utf8(cx, cy, "JAFS 未挂载", 0xE0A0A0, kWinBody);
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
        gfx.fill_rect(cx + 50 + 8 * (int)g_input_n, py + 5, 6, 14, kAccent);
    }
}

void paint_region() {
    draw_wallpaper();
    draw_icon(g_icon_files, KFiles, "文件管理器");
    draw_icon(g_icon_term, KTerm, "终端");
    draw_window(KFiles);
    draw_window(KTerm);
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
    if (kstd::strcmp(cmd, "help") == 0) {
        term_echo("内置命令：help ver ls app system files term clear gui off");
        return;
    }
    if (kstd::strcmp(cmd, "ver") == 0) {
        term_echo("NovaOS 0.8  桌面终端  (内核 0.8, 800x600)");
        return;
    }
    if (kstd::strcmp(cmd, "ls") == 0) { term_ls("/"); return; }
    if (kstd::strcmp(cmd, "app") == 0) { term_ls("/app"); return; }
    if (kstd::strcmp(cmd, "system") == 0) { term_ls("/system"); return; }
    if (kstd::strcmp(cmd, "clear") == 0) { g_term_n = 0; return; }
    if (kstd::strcmp(cmd, "files") == 0) { open_win(KFiles); return; }
    if (kstd::strcmp(cmd, "term") == 0) { open_win(KTerm); return; }
    if (cmd[0] == 0) return;
    char msg[80];
    kstd::copy(msg, "  未知命令：", sizeof(msg));
    kstd::append_str(msg, cmd, sizeof(msg));
    term_echo(msg);
}

/* ---------------------------------------------------------------- */
/* input                                                             */
/* ---------------------------------------------------------------- */
bool key(int k) {
    if (k == KeyEsc) { g_exit = true; return false; }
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

bool close_button(int idx, int px, int py) {
    Window& w = g_win[idx];
    return w.open && Rect{w.r.x + w.r.w - 16, w.r.y, 16, 16}.inside(px, py);
}

void open_win(int idx) {
    if (g_win[idx].open) return;
    g_win[idx].open = true;
    if (idx == KFiles) g_win[idx].r = Rect{152, 96, 328, 240};
    else g_win[idx].r = Rect{216, 160, 464, 304};
    g_win[idx].r.y &= ~15;
    damage(win_rect(idx));
}

bool click(int px, int py) {
    /* close buttons first, then title bars, then everything else */
    for (int i = 0; i < 2; ++i) {
        if (close_button(i, px, py)) {
            damage(win_rect(i));
            g_win[i].open = false;
            damage(win_rect(i));
            return true;
        }
    }
    for (int i = 0; i < 2; ++i) {
        Window& w = g_win[i];
        if (w.open && Rect{w.r.x, w.r.y, w.r.w, 16}.inside(px, py)) {
            g_dragging = true; g_drag_win = i;
            g_grab_x = px - w.r.x; g_grab_y = py - w.r.y;
            return false;
        }
    }
    if (g_btn_exit.inside(px, py) || g_btn_power.inside(px, py)) { g_exit = true; return false; }
    if (g_icon_files.inside(px, py) || g_btn_files.inside(px, py)) { open_win(KFiles); return true; }
    if (g_icon_term.inside(px, py) || g_btn_term.inside(px, py)) { open_win(KTerm); return true; }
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
    g_win[KFiles].open = false;
    g_win[KTerm].open = false;
    g_dragging = false;
    g_drag_win = -1;
    g_term_n = 0;
    g_input_n = 0;
    g_input[0] = 0;
    damage_all();
    append_line("NovaOS 0.8 桌面终端");
    append_line("可用：help ver ls app system files term clear");
    append_line("输入 gui off 关闭桌面，回到文本终端");
}

}  // namespace

bool running() { return gfx.active(); }
unsigned frames() { return g_frames; }

bool run(int open_mask) {
    if (!gfx.active() && !enter_gfx()) return false;
    layout();
    if (open_mask & kOpenFiles) open_win(KFiles);
    if (open_mask & kOpenTerm) open_win(KTerm);
    draw_all();
    bool prev_left = mouse.state().left;
    int last_min = -1;
    Rect clock = Rect{(g_w - 50) / 8 * 8 - 8, 0, 64, 16};
    for (;;) {
        mouse.poll();
        bool dirty = false;
        int k;
        while ((k = kbd.get()) != KeyNone) {
            if (key(k)) { dirty = true; damage(win_rect(KTerm)); }
        }
        bool left = mouse.state().left;
        int mx = mouse.state().x, my = mouse.state().y;
        if (left && !prev_left) dirty |= click(mx, my);
        else if (left && prev_left && g_dragging) { drag_to(mx, my); dirty = true; }
        if (!left && prev_left) { g_dragging = false; g_drag_win = -1; }
        prev_left = left;

        /* only the clock glyph cells are repainted, once a minute */
        int now_min = 0;
        uint32_t hh = rtc_hour_min(&now_min);
        if (hh > 23) hh %= 24;
        int stamp = (int)(hh * 60 + (now_min > 59 ? 59 : now_min));
        if (stamp != last_min) { last_min = stamp; damage(clock); dirty = true; }

        if (g_exit) break;
        if (dirty) paint();
        asm volatile("sti; hlt");
    }
    g_exit = false;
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
