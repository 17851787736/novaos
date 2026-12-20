/* NovaOS kernel: console + interrupt plumbing + a small C++ shell. */
#include <stdint.h>
#include <stddef.h>

#include "console.hpp"
#include "hw.hpp"
#include "idt.hpp"
#include "keyboard.hpp"
#include "kstd.hpp"
#include "ata.hpp"
#include "fat12.hpp"
#include "pci.hpp"
#include "buildstamp.hpp"
#include "blockdev.hpp"
#include "jaj.hpp"
#include "mouse.hpp"
#include "vbe.hpp"
#include "floppy.hpp"
#include "cdrom.hpp"
#include "iso9660.hpp"
#include "sound.hpp"
#include "wav.hpp"
#include "mp3.hpp"
#include "jafs.hpp"
#include "sector.hpp"
#include "gfx.hpp"
#include "gui.hpp"
#include "say.hpp"
#include "users.hpp"
#include "pkg.hpp"
#include "assoc.hpp"
#include "net.hpp"
#include "calc.hpp"
#include "shell10.hpp"
#include "io.hpp"

namespace nova {

extern "C" uint8_t _kernel_end;

bool enter_gfx(bool quiet = false);
void leave_gfx(bool quiet = false);

namespace {

/* ---------------------------------------------------------------- */
/* heap: a bump allocator over a static pool, enough for shell objects */
/* ---------------------------------------------------------------- */
constexpr unsigned kHeapSize = 64 * 1024;
alignas(16) uint8_t g_heap[kHeapSize];
unsigned g_heap_used = 0;

/* ---------------------------------------------------------------- */
/* command table                                                     */
/* ---------------------------------------------------------------- */
using CmdFn = void (*)(int argc, char** argv);

struct Command {
    const char* name;
    const char* usage;
    const char* desc;
    const char* desc_zh;
    CmdFn fn;
};

void cmd_help(int argc, char** argv);
void cmd_clear(int, char**);
void cmd_echo(int argc, char** argv);
void cmd_ver(int, char**);
void cmd_uptime(int, char**);
void cmd_mem(int, char**);
void cmd_fps(int, char**);
void cmd_cpu(int, char**);
void cmd_dev(int, char**);
void cmd_disk(int, char**);
void cmd_pci(int, char**);
void cmd_date(int, char**);
void cmd_color(int argc, char** argv);
void cmd_history(int, char**);
void cmd_peek(int argc, char** argv);
void cmd_beep(int argc, char** argv);
void cmd_banner(int, char**);
void cmd_reboot(int, char**);
void cmd_poweroff(int, char**);
void cmd_fault(int, char**);
void cmd_ls(int, char**);
void cmd_cat(int argc, char** argv);
void cmd_stat(int argc, char** argv);
void cmd_fs(int, char**);
void cmd_sect(int argc, char** argv);
void cmd_mouse(int, char**);
void cmd_kbd(int, char**);
void cmd_kbdlog(int, char**);
void cmd_inputlog(int, char**);
void cmd_exec(int argc, char** argv);
void cmd_sh(int argc, char** argv);
void cmd_gfx(int argc, char** argv);
void cmd_gui(int argc, char** argv);
void cmd_demo(int argc, char** argv);
void cmd_font(int argc, char** argv);
void cmd_floppy(int argc, char** argv);
void cmd_fls(int argc, char** argv);
void cmd_fcat(int argc, char** argv);
void cmd_fstat(int argc, char** argv);
void cmd_cdinfo(int argc, char** argv);
void cmd_cdprobe(int argc, char** argv);
void cmd_sound(int argc, char** argv);
void cmd_wav(int argc, char** argv);
void cmd_mp3(int argc, char** argv);
void cmd_jinfo(int argc, char** argv);
void cmd_jls(int argc, char** argv);
void cmd_jstat(int argc, char** argv);
void cmd_jcat(int argc, char** argv);
void cmd_jwrite(int argc, char** argv);
void cmd_jmkdir(int argc, char** argv);
void cmd_jrm(int argc, char** argv);
void cmd_jcheck(int, char**);
void cmd_jput(int argc, char** argv);
void cmd_cdls(int argc, char** argv);
void cmd_cdcat(int argc, char** argv);


const Command kCommands[] = {
    {"help", "help", "list all commands, 8 per page", "列出全部命令，每 8 条一页", cmd_help},
    {"clear", "clear", "clear the screen", "清屏", cmd_clear},
    {"echo", "echo <text>", "print the given text", "原样输出文字", cmd_echo},
    {"ver", "ver", "kernel version and build info", "内核版本与构建信息", cmd_ver},
    {"uptime", "uptime", "ticks and seconds since boot", "开机以来的节拍与秒数", cmd_uptime},
    {"mem", "mem", "RAM map: BIOS total, kernel, heap, back buffer", "内存地图：BIOS 报的总内存、内核、堆、后备缓冲", cmd_mem},
    {"fps", "fps", "framebuffer presenter stats (bytes/rects per frame)", "刷新统计：每帧拷贝字节数与矩形数", cmd_fps},
    {"cpu", "cpu", "CPUID vendor and brand string", "CPUID 厂商与型号", cmd_cpu},
    {"dev", "dev", "devices this kernel drives", "本内核驱动的设备清单", cmd_dev},
    {"disk", "disk", "block device backend and probe result", "块设备后端与探测结果", cmd_disk},
    {"kbdlog", "kbdlog", "last 16 raw scancodes", "最近 16 个原始扫描码", cmd_kbdlog},
    {"inputlog", "inputlog", "last 16 bytes read from COM1", "最近 16 个来自串口的字节", cmd_inputlog},
    {"pci", "pci", "print the PCI inventory", "打印 PCI 设备清单", cmd_pci},
    {"date", "date", "read the CMOS real-time clock", "读取 CMOS 实时时钟", cmd_date},
    {"color", "color <0-15>", "set the text color", "设置文字颜色", cmd_color},
    {"history", "history", "show the command history", "查看历史命令", cmd_history},
    {"peek", "peek <addr>", "hex dump 64 bytes at an address", "按地址转储 64 字节", cmd_peek},
    {"beep", "beep [ms]", "PC speaker beep", "PC 喇叭发声", cmd_beep},
    {"banner", "banner", "print the boot banner", "重印开机横幅", cmd_banner},
    {"reboot", "reboot", "reboot the machine", "重启", cmd_reboot},
    {"poweroff", "poweroff", "shut the machine down", "关机", cmd_poweroff},
    {"fault", "fault", "trigger a divide-by-zero panic", "故意除零，演示异常处理", cmd_fault},
    {"ls", "ls", "list the JAFS root directory", "列出 JAFS 根目录", cmd_ls},
    {"cat", "cat <file>", "print a text file", "打印文本文件", cmd_cat},
    {"stat", "stat <file>", "inode details: size, block count, mtime, CRC", "inode 详情：大小、块数、mtime、CRC", cmd_stat},
    {"fs", "fs", "JAFS partition geometry and ATA state", "JAFS 分区几何与 ATA 状态", cmd_fs},
    {"sect", "sect <lba> [n]", "raw sector hex dump", "原始扇区十六进制转储", cmd_sect},
    {"mouse", "mouse", "PS/2 mouse state", "PS/2 鼠标状态", cmd_mouse},
    {"kbd", "kbd", "8042 / keyboard diagnostics", "8042 与键盘诊断", cmd_kbd},
    {"exec", "exec <file> [args]", "run .jaj or .jsh from disk", "运行磁盘上的 .jaj 或 .jsh", cmd_exec},
    {"sh", "sh <file.jsh>", "run a command script", "运行命令脚本", cmd_sh},
    {"gui", "gui on|off", "open / close the desktop", "打开或关闭桌面（gui on / gui off）", cmd_gui},
    {"gfx", "gfx info", "framebuffer state", "帧缓冲状态", cmd_gfx},
    {"demo", "demo", "draw shapes + text on the LFB", "在帧缓冲上画图形与文字", cmd_demo},
    {"font", "font", "ASCII 8x16 sample page", "ASCII 8x16 字形样例页", cmd_font},
    {"floppy", "floppy", "floppy controller + drive A", "软盘控制器与 A 盘", cmd_floppy},
    {"fls", "fls", "list files on the floppy", "列出软盘文件", cmd_fls},
    {"fcat", "fcat <file>", "print a file from the floppy", "打印软盘上的文件", cmd_fcat},
    {"fstat", "fstat <file>", "floppy file size/cluster/date", "软盘文件的大小与日期", cmd_fstat},
    {"cdinfo", "cdinfo", "ATAPI + ISO9660 state", "ATAPI 与 ISO9660 状态", cmd_cdinfo},
    {"cdprobe", "cdprobe", "raw IDE/ATAPI signature probe", "IDE/ATAPI 原始探测", cmd_cdprobe},
    {"cdls", "cdls [dir]", "list files on the CD", "列出光盘文件", cmd_cdls},
    {"cdcat", "cdcat <path>", "print a file from the CD", "按路径打印光盘文件", cmd_cdcat},
    {"sound", "sound", "Sound Blaster 16 state", "Sound Blaster 16 状态", cmd_sound},
    {"wav", "wav <file>", "play a PCM WAV from the disk", "播放磁盘上的 PCM WAV", cmd_wav},
    {"mp3", "mp3 <file>", "decode + play an MP3 (minimp3)", "用 minimp3 解码播放 MP3", cmd_mp3},
    {"apj", "apj list|install|update|updsys|clean", "1.0 package manager (admin only)", "1.0 包管理器：安装/更新/系统升级（仅管理员）", cmd10_apj},
    {"assoc", "assoc | assoc set <ext> <h>", "file associations (/system/assoc.txt)", "文件关联表：查看 / 修改打开方式", cmd10_assoc},
    {"open", "open <file>", "open a file the way the desktop would", "按文件关联打开一个文件", cmd10_open},
    {"net", "net | net get <url>", "network card state and a plain-HTTP fetch", "网卡状态与 HTTP 下载（apj 联网用）", cmd10_net},
    {"usr", "usr add <name>|usr list", "accounts: add a user, list them", "用户管理：新建用户 / 列出用户", cmd10_usr},
    {"su", "su <name>", "switch account", "切换账户", cmd10_su},
    {"whoami", "whoami", "current account and level", "当前账户与权限等级", cmd10_whoami},
    {"calc", "calc <expr>", "evaluate an arithmetic expression", "计算算式（支持括号、乘方、sqrt）", cmd10_calc},
    {"jinfo", "jinfo", "JAFS superblock / free space", "JAFS 超级块与剩余空间", cmd_jinfo},
    {"jls", "jls [dir]", "list files in JAFS", "列出 JAFS 文件", cmd_jls},
    {"jstat", "jstat <file>", "inode details of a JAFS file", "JAFS 文件 inode 详情", cmd_jstat},
    {"jcat", "jcat <file>", "print a JAFS text file", "打印 JAFS 文本文件", cmd_jcat},
    {"jwrite", "jwrite <f> <text>", "create/overwrite a JAFS text file", "新建/覆盖 JAFS 文本文件", cmd_jwrite},
    {"jmkdir", "jmkdir <dir>", "create a JAFS directory", "新建 JAFS 目录", cmd_jmkdir},
    {"jrm", "jrm <file>", "delete a JAFS file", "删除 JAFS 文件", cmd_jrm},
    {"jcheck", "jcheck", "verify every JAFS file's CRC-32", "校验 JAFS 全部文件的 CRC-32", cmd_jcheck},
    {"jput", "jput <fat> <jafs>", "copy a FAT12 file into JAFS", "把 FAT12 文件拷进 JAFS", cmd_jput},
};
constexpr int kCommandCount = (int)(sizeof(kCommands) / sizeof(kCommands[0]));

/* ---------------------------------------------------------------- */
/* line editing with history                                         */
/* ---------------------------------------------------------------- */
constexpr unsigned kLineMax = 128;
constexpr unsigned kHistoryMax = 8;

char g_history[kHistoryMax][kLineMax];
unsigned g_history_count = 0;
unsigned g_history_next = 0;

void history_add(const char* line) {
    kstd::copy(g_history[g_history_next], line, kLineMax);
    g_history_next = (g_history_next + 1) % kHistoryMax;
    if (g_history_count < kHistoryMax) ++g_history_count;
}

const char* history_at(unsigned back) {  /* back = 0 is the newest */
    if (back >= g_history_count) return nullptr;
    unsigned idx = (g_history_next + kHistoryMax - 1 - back) % kHistoryMax;
    return g_history[idx];
}

void erase_chars(unsigned n) {
    for (unsigned i = 0; i < n; ++i) con << '\b';
}

void mouse_hide() { mouse.hide(); }

/* 1.0: the console is the say() sink and the only place that can ask for a
 * password.  read_secret echoes '*' so a password never lands on screen. */
int wait_key();
bool read_line(char* out);
void console_say_line(const char* line) {
    con << line << "\n";
}

bool read_secret(char* out, int cap, int* was_empty) {
    int len = 0;
    out[0] = 0;
    for (;;) {
        int k = wait_key();
        if (k == '\n') { con << "\n"; if (was_empty) *was_empty = (len == 0); return true; }
        if (k == 3) { con << "^C\n"; out[0] = 0; if (was_empty) *was_empty = true; return false; }
        if (k == '\b') { if (len) { --len; out[len] = 0; con << "\b \b"; } continue; }
        if (k >= 32 && k < 127 && len + 1 < cap) { out[len++] = (char)k; out[len] = 0; con << '*'; }
    }
}

bool io_line(char* out) { return read_line(out); }

void io_yellow(const char* text) {
    con.set_color(Console::Yellow);
    con << text;
    con.set_color(Console::LightGray);
}

int wait_key() {
    int k;
    while ((k = kbd.get()) == KeyNone) {
        mouse.poll();
        mouse.redraw();
        asm volatile("sti; hlt");
    }
    return k;
}

/* Reads a line with echo. Returns false when the user pressed Ctrl-C. */
bool read_line(char* out) {
    static bool warned_uart = false;
    if (!warned_uart && kbd.info().uart_junk > 4) {
        warned_uart = true;
        con.set_color(Console::DarkGray);
        con << "note: COM1 has " << kbd.info().uart_junk
            << " phantom bytes (no terminal attached) - ignored\n";
        con.set_color(Console::LightGray);
    }
    static int run_ch_ = 0;          /* flood guard across prompts */
    static unsigned run_n_ = 0;
    static bool run_wiped_ = false;
    unsigned len = 0;
    unsigned browsing = 0;
    out[0] = 0;
    unsigned char utf[4] = {};
    int utf_need = 0, utf_have = 0;

    for (;;) {
        int k = wait_key();

        if (k == '\n') {
            con << "\n";
            out[len] = 0;
            return true;
        }
        if (k == '\b') {
            if (len) {
                --len;
                con << '\b';
                browsing = 0;
            }
            continue;
        }
        if (k == 12) { con.clear(); return false; }   /* Ctrl-L */
        if (k == KeyDelete) continue;
        if (k == KeyUp) {
            const char* h = history_at(browsing);
            if (!h) continue;
            ++browsing;
            erase_chars(len);
            kstd::copy(out, h, kLineMax);
            len = (unsigned)kstd::strlen(out);
            con << out;
            continue;
        }
        if (k == KeyDown) {
            if (browsing == 0) continue;
            --browsing;
            erase_chars(len);
            const char* h = browsing ? history_at(browsing - 1) : "";
            kstd::copy(out, h, kLineMax);
            len = (unsigned)kstd::strlen(out);
            con << out;
            continue;
        }
        if (k >= 0x80 && k < 0x100 && len + 1 < kLineMax) {
            /* UTF-8 input (serial console or a pasted string): echo only once
             * the whole sequence is in, so the CJK glyph pops out atomically */
            unsigned char b = (unsigned char)k;
            /* A continuation byte with no lead byte (or a lead byte in the
             * middle of another sequence) is junk, not text: drop it instead
             * of letting it become a '?'. */
            if (utf_have && (b & 0xC0) != 0x80) { utf_have = 0; }
            if (!utf_have && (b & 0xC0) == 0x80) continue;
            out[len++] = (char)b;
            out[len] = 0;
            if (!utf_have) {
                utf_need = (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
                utf[0] = b; utf_have = 1;
            } else {
                utf[utf_have++] = b;
            }
            if (utf_have == utf_need) {
                uint32_t cp = (utf_need == 2) ? (utf[0] & 0x1Fu)
                              : (utf_need == 3) ? (utf[0] & 0x0Fu)
                              : (utf[0] & 0x07u);
                for (int i = 1; i < utf_need; ++i) cp = (cp << 6) | (uint32_t)(utf[i] & 0x3F);
                con.put_wide(cp);
                utf_have = 0;
            }
            browsing = 0;
            continue;
        }
        if (k < 0x100 && k >= 32 && k < 127) {
            /* A VM can start spamming one character on its own (stuck key state
             * that never sends a release).  After the 5th identical character in
             * a row we treat the rest as noise: wipe the 5 we already echoed and
             * swallow anything more of the same until a different key arrives. */
            if (k == run_ch_) {
                ++run_n_;
                if (run_n_ >= 6) {
                    if (!run_wiped_) {
                        run_wiped_ = true;
                        for (unsigned i = 0; i < 5 && len; ++i) {
                            --len;
                            con << '\b';
                        }
                    }
                    out[len] = 0;
                    continue;
                }
            } else {
                run_ch_ = k;
                run_n_ = 1;
                run_wiped_ = false;
            }
            if (len + 1 < kLineMax) {
                out[len++] = (char)k;
                con << (char)k;
            }
            browsing = 0;
            continue;
        }
        if (k == 3) {                                  /* Ctrl-C */
            con << "^C\n";
            out[0] = 0;
            return false;
        }
    }
}

/* ---------------------------------------------------------------- */
/* command helpers                                                   */
/* ---------------------------------------------------------------- */
const Command* find_command(const char* name) {
    for (int i = 0; i < kCommandCount; ++i)
        if (kstd::strcmp(kCommands[i].name, name) == 0) return &kCommands[i];
    return nullptr;
}

void cmd_help(int argc, char** argv) {
    bool zh = false;
    if (argc > 1) {
        if (kstd::strcmp(argv[1], "zh") == 0 || kstd::strcmp(argv[1], "cn") == 0) {
            zh = true;
        } else {
            con << "usage: help [zh]\n";
            return;
        }
    }

    /* Chinese needs 16x16 glyphs and only the VBE console draws them, so the
     * page goes up in 640x480x32 and the text screen comes back afterwards. */
    bool switched = false;
    if (zh && !con.gfx_mode()) {
        if (!enter_gfx(true)) {
            con << "help: no VBE mode, the Chinese page needs the graphics console\n";
            return;
        }
        switched = true;
    }

    const int per_page = 8;
    const int pages = (kCommandCount + per_page - 1) / per_page;

    for (int page = 0; page < pages; ++page) {
        con.clear();
        con.begin_batch();
        con.set_color(Console::LightCyan);
        if (zh) {
            con << "NovaOS 命令列表   第 " << (page + 1) << " / " << pages << " 页\n";
        } else {
            con << "NovaOS shell commands  (" << (page + 1) << "/" << pages << ")\n";
        }
        con.set_color(Console::DarkGray);
        if (zh) {
            con << "  每屏 8 条，回车翻页。全系统只有这一页和桌面是中文\n\n";
        } else {
            con << "  8 commands per screen, [Enter] for the next one\n";
            con << "  'help zh' shows the same list in Chinese (VBE console only)\n\n";
        }
        con.set_color(Console::LightGray);

        int first = page * per_page;
        int last = first + per_page;
        if (last > kCommandCount) last = kCommandCount;
        for (int i = first; i < last; ++i) {
            const Command& c = kCommands[i];
            con.set_color(Console::White);
            con << "  " << c.name;
            for (unsigned pad = kstd::display_width(c.name); pad < 11; ++pad) con << ' ';
            con.set_color(Console::DarkGray);
            con << (zh ? c.desc_zh : c.desc) << "\n";
        }
        con.set_color(Console::LightGray);

        if (page + 1 < pages) {
            con << "\n";
            con.set_color(Console::Yellow);
            con << (zh ? "[回车] 下一页   [q] 退出" : "[Enter] next page   [q] quit");
            con << "  ";
            con.end_batch();
            int k = wait_key();
            con << "\n";
            if (k == 'q' || k == 'Q' || k == KeyEsc || k == 3) break;
        }
    }

    con.end_batch();
    if (switched) {
        leave_gfx(true);
        con << "help: Chinese page closed, back in the text shell\n";
        return;
    }
    con << "\n";
    con.set_color(Console::LightGray);
}

void cmd_clear(int, char**) {
    con.clear();
    mouse.redraw();
}

void cmd_echo(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (i > 1) con << ' ';
        con << argv[i];
    }
    con << "\n";
}

void cmd_banner(int, char**);

void cmd_ver(int, char**) {
    con << "NovaOS 1.0\n";
    con << "  kernel   : 32-bit x86, freestanding C++ (" << __VERSION__ << ")\n";
    con << "  loaded at: 0x10000, end 0x";
    con.write_hex((uint32_t)&_kernel_end);
    con << "\n  build    : " << __DATE__ << " " << __TIME__ << "\n";
    con << "  v0.2     : ATA PIO rw, FAT12, mouse, .jaj/.jsh loader\n";
    con << "  v0.3     : VBE linear fb, floppy, ATAPI+ISO9660, SB16 wav/mp3\n";
    con << "  v0.4     : help paging, JAFS (read/write), zh page with 16x16 CJK font\n";
    con << "  v0.6     : double buffered framebuffer, 800x600x32, clean text restore\n";
    con << "  v0.7     : gui on / gui off desktop, app/ + system/ tree, boot emblem\n";
    con << "  v0.7.1   : shell back to English, Chinese only in 'help zh' + desktop\n";
    con << "  v0.7.5   : JAFS owns the whole 7 MiB disk as the single active 0x4A\n"
           "             partition, no FAT12 payload, 4-block bitmap, double indirect\n"
           "             -> files up to 8 MiB, CRC-32 per file, real mtime\n";
    con << "  v0.8     : partial-screen presenter - only 16x16 cells that changed are\n"
           "             copied, clock repaints 8 cells, 'fps' + 'mem' show the numbers\n";
    con << "  v0.9     : keyboard focus + raise on click, file manager walks into\n"
           "             directories, third window views file contents, scrollbars\n";
    con << "  v1.0     : apj + virtio-net mirror, app tree (/app), accounts\n"
           "             (usr/su/whoami), calculator (shell + desktop window)\n";
}

void cmd_uptime(int, char**) {
    uint32_t ticks = uptime_ticks();
    con << "up " << ticks << " ticks (" << (ticks / 100) << "s)\n";
    con << "  timer: PIT channel 0 @ 100 Hz, IRQ0\n";
}

uint8_t cmos_read(uint8_t reg) {
    hw::outb(0x70, (uint8_t)(0x80 | reg)); /* select register, NMI off while reading */
    hw::io_wait();
    uint8_t v = hw::inb(0x71);
    hw::outb(0x70, 0x00);
    return v;
}

void cmd_mem(int, char**) {
    uint32_t heap_end = (uint32_t)g_heap + kHeapSize;
    /* BIOS int 15h/E801 in a real-mode trampoline hung this kernel, so the RAM
     * size is read from the CMOS bytes the firmware fills in:
     * 0x30/0x31 = KiB above 1 MiB (up to 16 MiB), 0x34/0x35 = 64 KiB blocks
     * above 16 MiB. */
    uint32_t ext_kb = ((uint32_t)cmos_read(0x31) << 8) | cmos_read(0x30);
    uint32_t above_blocks = ((uint32_t)cmos_read(0x35) << 8) | cmos_read(0x34);
    /* 0x30/31 already counts everything above 1 MiB and saturates at 0xFF00
     * (16 MiB); only when it is saturated does 0x34/35 carry the rest. */
    uint32_t total_kb = 1024 + ext_kb;
    if (ext_kb >= 0xFF00 && above_blocks) total_kb += above_blocks * 64;
    con << "ram      : cmos 0x30/31 = " << ext_kb << " KiB above 1 MiB, 0x34/35 = "
        << above_blocks << " x 64 KiB above 16 MiB\n";
    if (ext_kb || above_blocks) {
        con << "ram total: " << (int)(total_kb / 1024) << " MiB installed "
               "(BIOS-reported, same number the VM was started with)\n";
    } else {
        con << "ram total: cmos not filled by this firmware - run the VM and compare\n";
    }
    con << "kernel   : 0x00010000 .. 0x";
    con.write_hex((uint32_t)&_kernel_end);
    con << "\n";
    con << "heap     : 0x";
    con.write_hex((uint32_t)g_heap);
    con << " .. 0x";
    con.write_hex(heap_end);
    con << "  (" << (kHeapSize / 1024) << " KiB, bump allocator)\n";
    con << "heap used: " << g_heap_used << " bytes\n";
    con << "stack    : 0x00800000 (grows down)\n";
    con << "backbuf  : 0x00400000 .. 0x009C2C00 (800x600x32, fixed physical)\n";
    con << "bss      : parked at 0x00200000 so it cannot touch the VGA window\n";
    con << "paging   : off - every byte above is identity mapped; extra RAM is\n"
           "           head-room for future buffers, not something we grow into yet\n";
    con << "vga      : 0x000B8000 (" << Console::WIDTH << "x" << Console::HEIGHT << " cells)\n";
}

void cmd_fps(int, char**) {
    con << "desktop  : " << (gui::running() ? "open" : "text mode") << "\n";
    con << "frames   : " << gui::frames() << " repaint(s) since the desktop opened\n";
    con << "presents : " << gfx.presents() << " present(s) total\n";
    con << "last blit: " << gfx.last_bytes() << " bytes in " << gfx.last_rects()
        << " rectangle(s)\n";
    uint32_t full = (uint32_t)gfx.mode().width * gfx.mode().height * 4u;
    con << "full frame: " << full << " bytes (800x600x32)  -> last frame was "
        << (full ? (int)(gfx.last_bytes() * 100u / full) : 0) << "% of that\n";
}

void cmd_cpu(int, char**) {
    uint32_t a, b, c, d;
    char vendor[13];
    hw::cpuid(0, &a, &b, &c, &d);
    *(uint32_t*)&vendor[0] = b;
    *(uint32_t*)&vendor[4] = d;
    *(uint32_t*)&vendor[8] = c;
    vendor[12] = 0;
    con << "vendor   : " << vendor << "\n";
    con << "max leaf : 0x";
    con.write_hex(a);
    con << "\n";

    uint32_t max_ext;
    hw::cpuid(0x80000000, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000004) {
        char brand[49];
        for (uint32_t leaf = 0; leaf < 3; ++leaf) {
            hw::cpuid(0x80000002 + leaf, &a, &b, &c, &d);
            *(uint32_t*)&brand[leaf * 16 + 0] = a;
            *(uint32_t*)&brand[leaf * 16 + 4] = b;
            *(uint32_t*)&brand[leaf * 16 + 8] = c;
            *(uint32_t*)&brand[leaf * 16 + 12] = d;
        }
        brand[48] = 0;
        /* trim leading spaces */
        const char* p = brand;
        while (*p == ' ') ++p;
        con << "brand    : " << p << "\n";
    }
    con << "features : ";
    hw::cpuid(1, &a, &b, &c, &d);
    if (d & (1u << 0)) con << "fpu ";
    if (d & (1u << 4)) con << "tsc ";
    if (d & (1u << 5)) con << "msr ";
    if (d & (1u << 6)) con << "pae ";
    if (d & (1u << 9)) con << "apic ";
    if (d & (1u << 25)) con << "sse ";
    if (d & (1u << 26)) con << "sse2 ";
    con << "\n";
}

void cmd_disk(int, char**) {
    if (!blk_init()) {
        con.set_color(Console::Yellow);
        con << "no block device: " << blk_error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con << "backend : " << blk_kind() << "\n";
    con << "where   : " << blk_name() << "\n";
    /* Self-test: read sector 0 and look for the boot signature. */
    uint8_t sec[512] = {};
    if (blk_read(0, 1, sec)) {
        con << "probe   : sector 0 read ok, signature ";
        con.write_hex((uint32_t)(sec[510] | (sec[511] << 8)));
        con << "\n";
    } else {
        con.set_color(Console::Yellow);
        con << "probe   : sector 0 read FAILED (" << blk_error() << ")\n";
        con.set_color(Console::LightGray);
    }
    con << "write   : " << (blk_writable() ? "enabled" : "disabled") << "\n";

    /* MBR partition table summary. */
    if (blk_read(0, 1, sec)) {
        con << "partitions:\n";
        for (int i = 0; i < 4; ++i) {
            const uint8_t* e = sec + 446 + i * 16;
            if (e[4] == 0) continue;
            uint32_t lba = (uint32_t)(e[8] | (e[9] << 8) | (e[10] << 16) |
                                      ((uint32_t)e[11] << 24));
            uint32_t len = (uint32_t)(e[12] | (e[13] << 8) | (e[14] << 16) |
                                      ((uint32_t)e[15] << 24));
            con << "  " << (i + 1) << ": type 0x";
            con.write_hex(e[4]);
            con << "  LBA " << lba << "  " << len << " sectors";
            if (e[4] == 0x01) con << "  (FAT12)";
            else if (e[4] == kJafsPartType) con << "  (JAFS)";
            con << "\n";
        }
    }
}

void cmd_pci(int, char**) {
    pci_dump(con, 24);
}

void cmd_kbdlog(int, char**) {
    const KbdInfo& i = kbd.info();
    con << "raw scancodes (oldest first), " << i.log_n << " of 16:\n  ";
    for (uint8_t n = 0; n < i.log_n; ++n) {
        uint8_t idx = (uint8_t)((i.log_head + 16 - i.log_n + n) & 15);
        con << "0x";
        if (i.log[idx] < 16) con << "0";
        con.write_hex(i.log[idx]);
        con << " ";
    }
    con << "\n  make=" << i.makes << " break=" << i.breaks << " ghost=" << i.ghosts << "\n";
}

void cmd_inputlog(int, char**) {
    const KbdInfo& i = kbd.info();
    con << "COM1 bytes seen : " << i.uart_bytes << " (" << i.uart_junk << " phantom 0x00/0xFF)\n";
    con << "last 16 bytes   : ";
    for (uint8_t n = 0; n < i.in_n; ++n) {
        uint8_t idx = (uint8_t)((i.in_head + 16 - i.in_n + n) & 15);
        con << "0x";
        if (i.in_log[idx] < 16) con << "0";
        con.write_hex(i.in_log[idx]);
        con << " ";
    }
    con << "\n";
}

void cmd_dev(int, char**) {
    con << "vga-text   0xB8000  80x25 color text, CRTC cursor\n";
    con << "ps2-kbd    0x60/64  scan code set 1 -> ASCII, IRQ1\n";
    con << "pic        0x20/0xA0 remapped to vectors 32..47\n";
    con << "pit        0x40     100 Hz system tick, IRQ0\n";
    con << "serial     0x3F8    COM1 115200 8N1, console mirror + input\n";
    con << "cmos-rtc   0x70/71  wall clock (see 'date')\n";
    con << "speaker    0x61+PIT channel 2 (see 'beep')\n";
    con << "ata-ide    0x1F0/0x170 PIO LBA28, probes master+slave on both buses\n";
    con << "ahci-sata  PCI 010601      DMA reads through PRDT (see 'disk')\n";
    con << "virtio-blk PCI 1AF4:1001   legacy virtqueue (see 'disk')\n";
    con << "fat12      legacy driver (no partition on this disk), still used for the floppy\n";
    con << "ps2-aux    0x60/64  PS/2 mouse on IRQ12 (see 'mouse')\n";
    con << "jafs-v3    part 0x4A, 7 MiB, 128 B inodes, CRC-32, indirect + double indirect\n";
}

/* Read one CMOS RTC register, waiting out any update cycle. */
uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

/* Sakamoto's method: 0 = Sunday. */
const char* weekday_name(uint32_t y, uint32_t m, uint32_t d) {
    static const char* const kNames[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const int kOffset[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12 || d < 1 || d > 31) return "?";
    if (m < 3) y -= 1;
    uint32_t idx = (y + y / 4 - y / 100 + y / 400 + (uint32_t)kOffset[m - 1] + d) % 7;
    return kNames[idx];
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian, the usual civil algorithm). */
static int32_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* Current time as a Unix timestamp, straight from the CMOS RTC. */
uint32_t rtc_unix() {
    uint8_t sec, min, hour, day, mon, year;
    do {
        while (cmos_read(0x0A) & 0x80) {}
        sec  = cmos_read(0x00);
        min  = cmos_read(0x02);
        hour = cmos_read(0x04);
        day  = cmos_read(0x07);
        mon  = cmos_read(0x08);
        year = cmos_read(0x09);
    } while (sec != cmos_read(0x00));
    uint8_t status_b = cmos_read(0x0B);
    if (!(status_b & 0x04)) {
        sec = bcd_to_bin(sec); min = bcd_to_bin(min); hour = bcd_to_bin(hour);
        day = bcd_to_bin(day); mon = bcd_to_bin(mon); year = bcd_to_bin(year);
    }
    if (!(status_b & 0x02)) {
        bool pm = (hour & 0x80) != 0;
        hour &= 0x7F;
        hour = (uint8_t)((hour % 12) + (pm ? 12 : 0));
    }
    if (mon < 1 || mon > 12) return 0;
    int32_t days = days_from_civil(2000 + year, mon, day);
    return (uint32_t)((days * 86400) + hour * 3600 + min * 60 + sec);
}

/* mtime as "MM-DD HH:MM" in UTC, so jls stays one line per file. */
static void print_mtime(uint32_t t) {
    if (!t) { con << "     --     "; return; }
    uint32_t days = t / 86400;
    uint32_t rem = t % 86400;
    int z = (int)days + 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = yoe + era * 400;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    int d = doy - (153 * mp + 2) / 5 + 1;
    int m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    (void)y;
    if (m < 10) con << '0';
    con << m << '-';
    if (d < 10) con << '0';
    con << d << ' ';
    int hh = (int)(rem / 3600), mi = (int)((rem % 3600) / 60);
    if (hh < 10) con << '0';
    con << hh << ':';
    if (mi < 10) con << '0';
    con << mi;
}

void cmd_date(int, char**) {
    uint8_t sec, min, hour, day, mon, year;
    do {
        while (cmos_read(0x0A) & 0x80) {}
        sec  = cmos_read(0x00);
        min  = cmos_read(0x02);
        hour = cmos_read(0x04);
        day  = cmos_read(0x07);
        mon  = cmos_read(0x08);
        year = cmos_read(0x09);
    } while (sec != cmos_read(0x00));

    uint8_t status_b = cmos_read(0x0B);
    if (!(status_b & 0x04)) {  /* BCD mode */
        sec = bcd_to_bin(sec); min = bcd_to_bin(min); hour = bcd_to_bin(hour);
        day = bcd_to_bin(day); mon = bcd_to_bin(mon); year = bcd_to_bin(year);
    }
    if (!(status_b & 0x02)) {  /* 12-hour clock */
        bool pm = (hour & 0x80) != 0;
        hour &= 0x7F;
        hour = (uint8_t)((hour % 12) + (pm ? 12 : 0));
    }

    con << "rtc  : 20";
    if (year < 10) con << '0';
    con << (int)year << '-';
    if (mon < 10) con << '0';
    con << (int)mon << '-';
    if (day < 10) con << '0';
    con << (int)day << ' ';
    if (hour < 10) con << '0';
    con << (int)hour << ':';
    if (min < 10) con << '0';
    con << (int)min << ':';
    if (sec < 10) con << '0';
    con << (int)sec << "\n";
    con << "weekday: " << weekday_name(2000u + year, mon, day) << "  (Sakamoto, from the RTC date)\n";
    con << "note : the kernel has no timezone database, it prints the RTC as-is\n";
}

void cmd_color(int argc, char** argv) {
    if (argc < 2) {
        con << "current color: " << (int)(con.color() & 0x0F) << "\n";
        con << "usage: color <0-15>\n";
        return;
    }
    uint32_t v = kstd::parse_u32(argv[1]);
    if (v > 15) { con << "color must be 0..15\n"; return; }
    con.set_color((uint8_t)v);
    con << "color set to " << (int)v << "\n";
}

void cmd_history(int, char**) {
    if (!g_history_count) { con << "(no history yet)\n"; return; }
    /* oldest first */
    for (unsigned i = g_history_count; i > 0; --i) {
        con << "  " << (int)(g_history_count - i + 1) << "  " << history_at(i - 1) << "\n";
    }
}

void cmd_peek(int argc, char** argv) {
    if (argc < 2) { con << "usage: peek <hex address>\n"; return; }
    uint32_t addr = kstd::parse_u32(argv[1]) & ~0xFu;
    const uint8_t* p = (const uint8_t*)addr;
    for (unsigned row = 0; row < 4; ++row) {
        con << "0x";
        con.write_hex(addr + row * 16);
        con << ": ";
        for (unsigned b = 0; b < 16; ++b) {
            uint8_t v = p[row * 16 + b];
            con << "0123456789abcdef"[(v >> 4) & 0xF] << "0123456789abcdef"[v & 0xF] << ' ';
        }
        con << '\n';
    }
}

void cmd_beep(int argc, char** argv) {
    uint32_t ms = argc > 1 ? kstd::parse_u32(argv[1]) : 200;
    if (ms > 2000) ms = 2000;

    /* program PIT channel 2 for ~880 Hz */
    uint16_t div = (uint16_t)(1193182 / 880);
    hw::outb(0x43, 0xB6);
    hw::outb(0x42, (uint8_t)(div & 0xFF));
    hw::outb(0x42, (uint8_t)(div >> 8));
    hw::outb(0x61, (uint8_t)(hw::inb(0x61) | 0x03));

    /* busy-wait using the 100 Hz tick so it is roughly right */
    uint32_t start = uptime_ticks();
    while ((uptime_ticks() - start) * 10 < ms) { hw::io_wait(); }

    hw::outb(0x61, (uint8_t)(hw::inb(0x61) & ~0x03));
    con << "beep " << (int)ms << " ms\n";
}

void cmd_banner(int, char**);

void cmd_reboot(int, char**) {
    con << "rebooting...\n";
    hw::machine_reboot();
}

void cmd_poweroff(int, char**) {
    con << "shutting down...\n";
    hw::machine_shutdown();
}

void cmd_fault(int, char**) {
    con << "dividing by zero on purpose...\n";
    volatile int zero = 0;
    volatile int boom = 1 / zero;
    (void)boom;
    con << "unreachable\n";
}

/* ---------------------------------------------------------------- */
/* FAT12 and program-loading commands                                */
/* ---------------------------------------------------------------- */
constexpr uint32_t kFileBufferBytes = 64 * 1024;
constexpr uint32_t kScriptBytes = 16 * 1024;
uint8_t g_file_buf[kFileBufferBytes];
char g_script_buf[kScriptBytes];

void pad_right(const char* text, int width) {
    con << text;
    for (int i = (int)kstd::strlen(text); i < width; ++i) con << ' ';
}

void pad_left(uint32_t value, int width) {
    char digits[12];
    int n = 0;
    if (value == 0) digits[n++] = '0';
    while (value > 0) { digits[n++] = (char)('0' + value % 10); value /= 10; }
    for (int i = n; i < width; ++i) con << ' ';
    for (int i = n - 1; i >= 0; --i) con << digits[i];
}

void print_fat_date(uint16_t date) {
    uint32_t year = 1980 + (date >> 9);
    uint32_t month = (date >> 5) & 0x0F;
    uint32_t day = date & 0x1F;
    con << year << '-';
    if (month < 10) con << '0';
    con << month << '-';
    if (day < 10) con << '0';
    con << day;
}

void print_fat_time(uint16_t time) {
    uint32_t hour = (time >> 11) & 0x1F;
    uint32_t minute = (time >> 5) & 0x3F;
    uint32_t second = (time & 0x1F) * 2;
    if (hour < 10) con << '0';
    con << hour << ':';
    if (minute < 10) con << '0';
    con << minute << ':';
    if (second < 10) con << '0';
    con << second;
}

bool ci_equal(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
        char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

/* "FILE.JAJ" -> "JAJ"; null when there is no dot. */
const char* extension_of(const char* name) {
    const char* dot = nullptr;
    for (const char* p = name; *p; ++p)
        if (*p == '.') dot = p;
    return dot ? dot + 1 : nullptr;
}

void cmd_ls(int, char**) {
    if (jafs.mounted()) {
        JafsStat st[32];
        int n = 0;
        if (!jafs.list_dir("/", st, 32, &n)) {
            con.set_color(Console::LightRed);
            con << "ls: " << jafs.error() << "\n";
            con.set_color(Console::LightGray);
            return;
        }
        con.set_color(Console::LightCyan);
        con << "NAME                          TYPE     SIZE\n";
        con.set_color(Console::LightGray);
        for (int i = 0; i < n; ++i) {
            con.set_color(st[i].type == 2 ? Console::LightCyan : Console::White);
            con << "  " << st[i].name;
            if (st[i].type == 2) con << '/';
            for (unsigned pad = kstd::display_width(st[i].name) + (st[i].type == 2 ? 1 : 0); pad < 26; ++pad)
                con << ' ';
            con.set_color(Console::DarkGray);
            con << (st[i].type == 2 ? "dir      " : "file     ");
            con.set_color(Console::White);
            con << st[i].size << " B\n";
            con.set_color(Console::LightGray);
        }
        con << "\n" << n << " entr" << (n == 1 ? "y" : "ies") << " in JAFS / @ LBA "
            << jafs.lba() << "\n";
        return;
    }
    FatEntry entries[32];
    int count = 0;
    if (!fs.list(entries, 32, &count)) {
        con.set_color(Console::LightRed);
        con << "ls: " << fs.error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con.set_color(Console::LightCyan);
    con << "NAME          SIZE     DATE        TIME\n";
    con.set_color(Console::LightGray);
    for (int i = 0; i < count; ++i) {
        const FatEntry& e = entries[i];
        pad_right(e.name, 14);
        pad_left(e.size, 8);
        con << "  ";
        print_fat_date(e.date);
        con << "  ";
        print_fat_time(e.time);
        if (e.attr & 0x10) con << "  <DIR>";
        con << "\n";
    }
    con << "\n" << count << " file(s) on FAT12 partition @ LBA " << fs.part_lba() << "\n";
}

void cmd_cat(int argc, char** argv) {
    if (argc < 2) { con << "usage: cat <file>\n"; return; }
    if (jafs.mounted()) {
        static uint8_t buf[kFileBufferBytes];
        uint32_t n = 0;
        if (jafs.read_file(argv[1], buf, kFileBufferBytes, &n)) {
            con.set_color(Console::White);
            con.write_utf8((const char*)buf, n);
            if (n && buf[n - 1] != '\n') con << '\n';
            con.set_color(Console::LightGray);
            return;
        }
        con.set_color(Console::LightRed);
        con << "cat: " << jafs.error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buf, kFileBufferBytes, &size)) {
        con.set_color(Console::LightRed);
        con << "cat: " << fs.error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con.set_color(Console::White);
    con.write_utf8((const char*)g_file_buf, size);
    if (size && g_file_buf[size - 1] != '\n') con << '\n';
    con.set_color(Console::LightGray);
}

void cmd_stat(int argc, char** argv) {
    if (argc < 2) { con << "usage: stat <file>\n"; return; }
    if (jafs.mounted()) {
        JafsStat st;
        if (!jafs.stat(argv[1], &st)) {
            con.set_color(Console::LightRed);
            con << "stat: " << jafs.error() << "\n";
            con.set_color(Console::LightGray);
            return;
        }
        con << "  file    : " << st.name << "\n";
        con << "  type    : " << (st.type == 2 ? "directory" : "file") << "\n";
        con << "  size    : " << st.size << " bytes\n";
        con << "  inode   : " << st.inode << ", " << st.nblocks << " block(s)\n";
        con << "  mtime   : " << st.mtime << "\n";
        con << "  crc32   : 0x";
        con.write_hex(st.crc);
        con << "\n  fs      : JAFS v" << (int)kJafsVersion << " @ LBA " << jafs.lba() << "\n";
        return;
    }
    FatEntry e;
    if (!fs.stat(argv[1], &e)) {
        con.set_color(Console::LightRed);
        con << "stat: file not found: " << argv[1] << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    con << "  file    : " << e.name << "\n";
    con << "  size    : " << e.size << " bytes ("
        << ((e.size + 511u) / 512u) << " sector(s))\n";
    con << "  modified: ";
    print_fat_date(e.date);
    con << ' ';
    print_fat_time(e.time);
    con << "\n  cluster : " << (int)e.cluster << "\n";
    con << "  attr    : 0x";
    con.write_hex(e.attr);
    if (e.attr & 0x01) con << " read-only";
    if (e.attr & 0x10) con << " directory";
    con << "\n";
}

void cmd_fs(int, char**) {
    JafsInfo ji;
    if (jafs.mounted() && jafs.info(&ji)) {
        con << "disk      : all JAFS v" << (int)ji.version << " (no FAT partition)\n";
        con << "partition : LBA " << jafs.lba() << ", " << jafs.sectors() << " sectors ("
            << (jafs.sectors() * 512u) / 1024u << " KiB), bootable type 0x4A\n";
        con << "blocks    : " << ji.total_blocks << " x " << ji.block_size << " B, "
            << ji.free_blocks << " free\n";
        con << "inodes    : " << ji.used_inodes << " used of 96, data starts at block "
            << ji.data_start << "\n";
        con << "fat12     : legacy driver, no partition on this disk"
            << "\n";
        con << "ata       : " << ata.last_error() << "\n";
        return;
    }
    con << "partition : LBA " << fs.part_lba() << ", " << fs.total_sectors() << " sectors\n";
    con << "layout    : FAT12, 2 FATs of " << (int)fs.fat_sectors() << " sector(s)\n";
    con << "data area : " << fs.cluster_count() << " clusters x "
        << (int)fs.sectors_per_cluster() << " sector(s) = "
        << (fs.cluster_count() * fs.sectors_per_cluster() * 512u) / 1024u << " KiB\n";
    con << "ata       : " << ata.last_error() << "\n";
}

void cmd_sect(int argc, char** argv) {
    if (argc < 2) { con << "usage: sect <lba> [count]\n"; return; }
    uint32_t lba = kstd::parse_u32(argv[1]);
    uint32_t count = argc > 2 ? kstd::parse_u32(argv[2]) : 1;
    if (count == 0 || count > 8) count = 1;
    static uint8_t buf[8 * 512];
    if (!ata.read(lba, (uint8_t)count, buf)) {
        con.set_color(Console::LightRed);
        con << "sect: " << ata.last_error() << "\n";
        con.set_color(Console::LightGray);
        return;
    }
    for (uint32_t s = 0; s < count; ++s) {
        con << "LBA " << (lba + s) << ":\n";
        for (unsigned row = 0; row < 32; ++row) {
            con << "  ";
            con.write_hex((lba + s) * 512 + row * 16);
            con << ": ";
            for (unsigned b = 0; b < 16; ++b) {
                uint8_t v = buf[s * 512 + row * 16 + b];
                con << "0123456789abcdef"[(v >> 4) & 0xF] << "0123456789abcdef"[v & 0xF] << ' ';
            }
            con << '\n';
        }
    }
}

void cmd_mouse(int, char**) {
    const MouseState& m = mouse.state();
    con << "ps2-aux  : IRQ12, " << mouse.irqs() << " irq(s), " << mouse.packets() << " packet(s)\n";
    con << "init     : " << (mouse.ready() ? "ok" : "failed at step ")
        << (int)mouse.init_stage() << "\n";
    con << "position : (" << m.x << ", " << m.y << ")  -> text cell ("
        << (m.x / 8) << ", " << (m.y / 16) << ")\n";
    con << "buttons  : left=" << (m.left ? "down" : "up")
        << " middle=" << (m.middle ? "down" : "up")
        << " right=" << (m.right ? "down" : "up") << "\n";
}

void cmd_kbd(int, char**) {
    const KbdInfo& i = kbd.info();
    con << "8042     : status=0x";
    con.write_hex(i.status);
    con << "  last scancode=0x";
    con.write_hex(i.last_code);
    con << "\n";
    con << "scanning : " << (i.scan_enabled ? "enabled (0xF4 acked)" : "NOT enabled")
        << ", translation " << (i.translation ? "on" : "off") << "\n";
    con << "events   : " << i.events << " scancode(s), " << i.dropped << " dropped\n";
    con << "split    : " << i.makes << " make, " << i.breaks << " break, " << i.ghosts << " ghost\n";
    con << "modifiers: shift=" << (kbd.shift() ? 1 : 0) << " ctrl=" << (kbd.ctrl() ? 1 : 0)
        << " numlock=" << (kbd.numlock() ? 1 : 0) << "\n";
    if (i.events == 0) {
        con.set_color(Console::Yellow);
        con << "warning  : no scancodes yet. In UTM/virt-manager make sure the input\n"
               "           device is a PS/2 keyboard (UTM: tick 'force PS/2'); a pure\n"
               "           USB keyboard looks exactly like this.\n";
        con.set_color(Console::LightGray);
    }
}

}  // namespace

/* ---------------------------------------------------------------- */
/* graphics (external: the desktop in gui.cpp drives the mode)        */
/* ---------------------------------------------------------------- */
/* The VBE mode set clobbers the text buffer, so take a copy before switching. */
static uint16_t g_text_snapshot[80 * 25];

bool enter_gfx(bool quiet) {
    const VbeInfo& info = vbe_info();
    if (!info.available || info.mode == 0) {
        con << "gfx: no linear-framebuffer VBE mode found\n";
        con.set_color(Console::Yellow);
        con << "      neither the Bochs/QEMU 'dispi' ports nor the card's VBE BIOS (int 10h\n"
               "      4F02h) offered 800x600x32 or 640x480x32 with a linear framebuffer.\n"
               "      UTM: Display > Graphics = 'VGA (std)' (16 MB) or 'VirtIO GPU';\n"
               "      QEMU: -vga std (not -vga none, not ramfb).\n";
        con.set_color(Console::LightGray);
        return false;
    }
    {
        const uint16_t* vga = reinterpret_cast<const uint16_t*>(0xB8000);
        for (int i = 0; i < 80 * 25; ++i) g_text_snapshot[i] = vga[i];
    }
    if (!vbe_set_mode(info.mode)) {
        con << "gfx: BIOS refused mode 0x";
        con.write_hex(info.mode);
        con << "\n";
        return false;
    }
    con.use_gfx(true);
    if (!gfx.active()) {
        vbe_set_mode(0x03);
        con.use_gfx(false);
        con << "gfx: framebuffer init failed (bpp != 32?)\n";
        return false;
    }
    /* the mode switch wiped the screen: paint the text we had back onto the
     * framebuffer so the user still sees the banner and the prompt */
    con.replay_text_buffer(g_text_snapshot, 25);
    if (!quiet) con << "gfx: mode 0x";
    con.write_hex(info.mode);
    con << " " << gfx.mode().width << "x" << gfx.mode().height << "x" << (int)gfx.mode().bpp
        << ", fb 0x";
    if (!quiet) {
        con.write_hex(gfx.mode().fb);
        con << ", " << (int)gfx.mode().cols << "x" << (int)gfx.mode().rows << " text cells\n";
    }
    return true;
}

void leave_gfx(bool quiet) {
    if (!vbe_set_mode(0x03)) { con << "gfx: could not restore VGA text mode\n"; return; }
    con.use_gfx(false);
    con.blit_text(g_text_snapshot, 25);
    if (!quiet) {
        con << "gfx: back to VGA text mode (font reloaded) [cell0=0x";
        con.write_hex((uint32_t)*(volatile uint16_t*)0xB8000);
        con << "]\n";
    }
}

namespace {

void cmd_gfx(int argc, char** argv) {
    if (argc < 2 || kstd::strcmp(argv[1], "info") == 0) {
        const VbeInfo& i = vbe_info();
        con << "VBE      : " << (i.available ? "available" : "not available")
            << " v" << ((i.version >> 8) & 0xFF) << "." << ((i.version >> 4) & 0x0F) << "\n";
        con << "buffer   : 0x";
        con.write_hex((uint32_t)(uintptr_t)gfx.buffer());
        con << " (" << (gfx.active() ? "active" : "not active") << ")\n";
        if (i.available) {
            con << "vendor   : " << i.vendor << "\n";
            con << "product  : " << i.product << "\n";
            con << "video    : " << i.video_mem_kb << " KiB, " << i.mode_count << " mode(s) advertised\n";
            con << "selected : mode 0x";
            con.write_hex(i.mode);
            con << " -> " << i.mode_info.width << "x" << i.mode_info.height << "x"
                << (int)i.mode_info.bpp << ", pitch " << i.mode_info.pitch
                << ", fb 0x";
            con.write_hex(i.mode_info.fb_phys);
            con << "\n";
        }
        con << "current  : " << (con.gfx_mode() ? "framebuffer" : "VGA text") << "\n";
        return;
    }
    con << "usage: gfx info   (use 'gui on' / 'gui off' for the desktop)\n";
}

void cmd_gui(int argc, char** argv) {
    if (argc < 2) {
        con << "usage: gui on [files|term]   (open the desktop)\n"
               "       gui off  (close the desktop, back to this terminal)\n";
        return;
    }
    if (kstd::strcmp(argv[1], "on") == 0) {
        if (gui::running()) { con << "gui: the desktop is already up\n"; return; }
        int mask = gui::kOpenNone;
        if (argc > 2 && kstd::strcmp(argv[2], "files") == 0) mask = gui::kOpenFiles;
        else if (argc > 2 && kstd::strcmp(argv[2], "term") == 0) mask = gui::kOpenTerm;
        con << "gui: starting the desktop (icons: file manager, terminal)\n";
        gui::run(mask);
        return;
    }
    if (kstd::strcmp(argv[1], "off") == 0) {
        if (!gui::running()) { con << "gui: no desktop running - already at the terminal\n"; return; }
        con << "gui: closed from the terminal\n";
        return;
    }
    con << "usage: gui on|off\n";
}

void cmd_demo(int, char**) {
    if (!con.gfx_mode() && !enter_gfx()) return;
    const GfxMode& m = gfx.mode();
    gfx.clear(0x101820);
    for (int i = 0; i < 16; ++i)
        gfx.fill_rect(16 + i * 38, 24, 36, 40, Gfx::palette((uint8_t)i));
    gfx.draw_text(2, 5, "NovaOS 1.0  windowed desktop, apj + accounts", 0xFFFFFF, 0x101820);
    gfx.draw_text(2, 6, "16-colour palette, rects, lines, 8x16 font", 0x9FE0FF, 0x101820);
    for (int i = 0; i < 40; ++i) {
        uint32_t c = ((uint32_t)(i * 6) << 16) | ((uint32_t)(255 - i * 6) << 8) | 0x60;
        gfx.line(20, (int)m.height - 80, 20 + i * (int)m.width / 40, (int)m.height - 20, c);
    }
    gfx.frame_rect(8, 8, m.width - 16, m.height - 16, 0x00FFAA);
    con.set_cursor(m.rows - 3, 0);
    /* a sine-ish wave drawn with integer maths */
    int prev_y = 0;
    for (int x = 0; x < (int)m.width; ++x) {
        int y = (int)m.height / 2 + ((x * 7) % 90) - 45;
        if (x) gfx.line(x - 1, prev_y, x, y, 0xFFAA00);
        prev_y = y;
    }
    gfx.present();
    con.set_cursor(m.rows - 3, 0);
    con << "demo: drew on 0x";
    con.write_hex(m.fb);
    con << " (" << m.width << "x" << m.height << ")\n";
}

void cmd_font(int, char**) {
    if (!con.gfx_mode() && !enter_gfx()) return;
    gfx.clear(0x000000);
    for (int i = 0; i < 6; ++i) {
        char line[65];
        int n = 0;
        for (int c = 32 + i * 16; c < 32 + (i + 1) * 16; ++c) line[n++] = (char)c;
        line[n] = 0;
        gfx.draw_text(2, i * 2, line, 0xFFFFFF, 0x000000);
    }
    gfx.draw_text(2, 13, "The quick brown fox jumps over the lazy dog 0123456789", 0x55FF55, 0x000000);
    gfx.draw_text(2, 15, "nova> exec HELLO.JAJ a1 b2", 0xFFFF55, 0x000000);
    gfx.present();
    con.set_cursor(18, 0);
    con << "font: 96 ASCII glyphs rendered at 8x16\n";
}

/* ---------------------------------------------------------------- */
/* floppy + CD-ROM                                                   */
/* ---------------------------------------------------------------- */
static Fat12 g_floppy_fs;
static bool g_floppy_mounted = false;
static uint8_t g_file_buffer[48 * 1024];

static bool mount_floppy() {
    if (g_floppy_mounted) return true;
    if (!g_floppy_fs.mount(&floppySectors, false)) {
        con << "floppy: " << g_floppy_fs.error() << "\n";
        return false;
    }
    g_floppy_mounted = true;
    return true;
}

void cmd_floppy(int, char**) {
    bool ok = floppy.init();
    con << "fdc  : " << (ok ? "ready" : "not ready");
    if (!ok) con << " (" << floppy.last_error() << ")";
    con << "\n";
    if (ok)
        con << "drive: A, 1.44 MB, " << floppy.sectors_per_track() << " sectors/track, "
            << floppy.heads() << " heads, 80 cylinders, DMA channel 2\n";
    if (mount_floppy())
        con << "fat12: mounted (superfloppy, BPB at sector 0)\n";
}

void cmd_fls(int, char**) {
    if (!mount_floppy()) return;
    FatEntry entries[32];
    int count = 0;
    if (!g_floppy_fs.list(entries, 32, &count)) { con << "fls: " << g_floppy_fs.error() << "\n"; return; }
    con << count << " file(s) on the floppy:\n";
    for (int i = 0; i < count; ++i) {
        con << "  " << entries[i].name << "  " << entries[i].size << " bytes\n";
    }
}

void cmd_fstat(int argc, char** argv) {
    if (argc < 2) { con << "usage: fstat <file>\n"; return; }
    if (!mount_floppy()) return;
    FatEntry e;
    if (!g_floppy_fs.stat(argv[1], &e)) { con << "fstat: " << g_floppy_fs.error() << "\n"; return; }
    con << e.name << "\n  size    : " << e.size << " bytes\n  cluster : " << e.cluster
        << "\n  date    : " << (int)((e.date >> 9) + 1980) << "-" << (int)((e.date >> 5) & 0xF)
        << "-" << (int)(e.date & 0x1F) << " " << (int)(e.time >> 11) << ":" << (int)((e.time >> 5) & 0x3F)
        << "\n";
}

void cmd_fcat(int argc, char** argv) {
    if (argc < 2) { con << "usage: fcat <file>\n"; return; }
    if (!mount_floppy()) return;
    uint32_t size = 0;
    if (!g_floppy_fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "fcat: " << g_floppy_fs.error() << "\n";
        return;
    }
    for (uint32_t i = 0; i < size; ++i) con.putc((char)g_file_buffer[i]);
    if (!size || g_file_buffer[size - 1] != '\n') con << "\n";
}

void cmd_cdinfo(int, char**) {
    if (!iso.mount()) { con << "cdinfo: " << iso.error() << "\n"; return; }
    con << "atapi: CD-ROM present, " << cdrom.capacity() << " sectors of 2048 bytes ("
        << (cdrom.capacity() * 2048) / (1024 * 1024) << " MiB)\n";
    con << "iso  : mounted, PVD sector 16, volume " << iso.volume_sectors() << " sectors\n";
}

void cmd_cdprobe(int, char**) {
    struct Cand { uint16_t io; uint8_t dev; const char* name; };
    static const Cand cands[4] = {
        {0x1F0, 0xA0, "primary master"},
        {0x1F0, 0xB0, "primary slave"},
        {0x170, 0xA0, "secondary master"},
        {0x170, 0xB0, "secondary slave"},
    };
    for (const Cand& c : cands) {
        hw::outb(c.io + 6, c.dev);
        for (int i = 0; i < 4; ++i) hw::inb(0x3F6);
        uint8_t st = hw::inb(c.io + 7);
        uint8_t sc = hw::inb(c.io + 2);
        uint8_t lo = hw::inb(c.io + 4);
        uint8_t hi = hw::inb(c.io + 5);
        con << c.name << ": status 0x";
        con.write_hex(st);
        con << " count 0x";
        con.write_hex(sc);
        con << " cyl 0x";
        con.write_hex(hi * 256 + lo);
        con << (lo == 0x14 && hi == 0xEB ? "  [ATAPI]" : (st == 0xFF ? "  [none]" : "  [ata?]"));
        con << "\n";
    }
}

void cmd_cdls(int argc, char** argv) {
    if (!iso.mount()) { con << "cdls: " << iso.error() << "\n"; return; }
    IsoEntry entries[32];
    int count = 0;
    if (!iso.list_root(entries, 32, &count)) { con << "cdls: " << iso.error() << "\n"; return; }
    con << count << " entr(ies) in the ISO root:\n";
    for (int i = 0; i < count; ++i) {
        con << "  " << (entries[i].dir ? "<DIR> " : "      ") << entries[i].name;
        if (!entries[i].dir) con << "  " << entries[i].size << " bytes";
        con << "\n";
    }
}

void cmd_cdcat(int argc, char** argv) {
    if (argc < 2) { con << "usage: cdcat <path>\n"; return; }
    if (!iso.mount()) { con << "cdcat: " << iso.error() << "\n"; return; }
    IsoEntry e;
    if (!iso.find(argv[1], &e)) { con << "cdcat: " << iso.error() << "\n"; return; }
    uint32_t size = 0;
    if (!iso.read_file(e, g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "cdcat: " << iso.error() << "\n";
        return;
    }
    for (uint32_t i = 0; i < size; ++i) con.putc((char)g_file_buffer[i]);
    if (!size || g_file_buffer[size - 1] != '\n') con << "\n";
}

/* ---------------------------------------------------------------- */
/* sound                                                             */
/* ---------------------------------------------------------------- */
static uint8_t g_pcm_buffer[64 * 1024];

void cmd_sound(int, char**) {
    if (!sound.init()) { con << "sound: " << sound.last_error() << "\n"; return; }
    con << "sb16 : DSP ready at 0x220, version 0x";
    con.write_hex(sound.version());
    con << "\n      8-bit mono PIO-free playback, DMA channel 1, IRQ 5\n";
    con << "mixer: " << (sound.ready() ? "initialised" : "not initialised") << "\n";
}

void cmd_wav(int argc, char** argv) {
    if (argc < 2) { con << "usage: wav <file.wav>\n"; return; }
    if (!sound.init()) { con << "wav: " << sound.last_error() << "\n"; return; }

    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "wav: " << fs.error() << "\n";
        return;
    }
    WavInfo info;
    const char* err = "";
    if (!wav_parse(g_file_buffer, size, &info, &err)) { con << "wav: " << err << "\n"; return; }

    uint32_t bytes = wav_to_u8_mono(g_file_buffer, info, g_pcm_buffer, sizeof(g_pcm_buffer));
    con << argv[1] << ": " << info.rate << " Hz, " << info.channels << " ch, "
        << info.bits << "-bit, " << bytes << " mono bytes (" << (bytes * 10 / info.rate) / 10 << "s)\n";
    if (!bytes) { con << "wav: empty\n"; return; }
    if (!sound.play(g_pcm_buffer, bytes, info.rate)) { con << "wav: " << sound.last_error() << "\n"; return; }
    con << "wav: done (" << sound.chunks() << " DMA chunks)\n";
}

/* ---------------------------------------------------------------- */
/* JAFS                                                              */
/* ---------------------------------------------------------------- */
static void print_jstat_line(const JafsStat& st) {
    char name[64];
    kstd::copy(name, st.name, sizeof(name));
    con << "  " << name;
    int pad = 24 - (int)kstd::display_width(name);
    for (int i = 0; i < pad; ++i) con << ' ';
    con.set_color(Console::DarkGray);
    print_mtime(st.mtime);
    con << "  ";
    if (st.type == 2) con << "<dir>";
    else { con << st.size << " bytes"; }
    con << "  inode " << st.inode << "  " << st.nblocks << " blk\n";
    con.set_color(Console::LightGray);
}

void cmd_jinfo(int, char**) {
    JafsInfo in;
    if (!jafs.info(&in)) { con << "jafs: " << jafs.error() << "\n"; return; }
    con << "jafs  : mounted at LBA 8192, label \"" << in.label << "\"\n";
    con << "        block " << in.block_size << " B, " << in.total_blocks << " blocks ("
        << (in.total_blocks * in.block_size) / 1024 << " KiB), data from block " << in.data_start << "\n";
    con << "        format  : JAFS v" << in.version << " (128 B inodes, CRC-32 per file, "
        << "indirect block, names to 55 bytes)\n";
    con << "        free " << in.free_blocks << " blocks ("
        << (in.free_blocks * in.block_size) / 1024 << " KiB), inodes " << in.used_inodes
        << "/96 used, root inode " << in.root_inode << "\n";
}

void cmd_jls(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "/";
    JafsStat st;
    int ino = jafs.find(dir);
    if (ino < 0) { con << "jls: " << jafs.error() << "\n"; return; }
    if (!jafs.stat(dir, &st) || st.type != 2) { con << "jls: not a directory: " << dir << "\n"; return; }

    /* list the requested directory by scanning its entries */
    JafsStat entries[128];
    int n = 0;
    uint8_t buffer[6144];
    uint32_t size = 0;
    if (jafs.list_dir(dir, entries, 128, &n) && n > 0) {
        con << dir << ": " << n << " entr" << (n == 1 ? "y" : "ies") << "\n";
        for (int i = 0; i < n; ++i) print_jstat_line(entries[i]);
    } else if (n == 0) {
        con << dir << ": empty\n";
    } else {
        con << "jls: " << jafs.error() << "\n";
    }
}

void cmd_jstat(int argc, char** argv) {
    if (argc < 2) { con << "usage: jstat <file>\n"; return; }
    JafsStat st;
    if (!jafs.stat(argv[1], &st)) { con << "jstat: " << jafs.error() << "\n"; return; }
    con << "name   : " << st.name << "\n";
    con << "inode  : " << st.inode << (st.type == 2 ? " (directory)" : " (file)") << "\n";
    con << "size   : " << st.size << " bytes (" << st.nblocks << " blocks)\n";
    con << "blocks :";
    for (uint32_t i = 0; i < st.nblocks && i < 11; ++i) {
        con << " " << jafs.inode_block_of(st.inode, (int)i);
    }
    if (st.nblocks > 11) con << " + " << (st.nblocks - 11) << " via indirect block";
    con << "\n";
    con << "mtime  : " << st.mtime << " (";
    print_mtime(st.mtime);
    con << " UTC)\n";
    con << "crc32  : ";
    con.write_hex(st.crc);
    con << "  (stored in the inode, checked by jcat/jcheck)\n";
}

void cmd_jcheck(int, char**) {
    int bad = 0;
    char first_bad[64] = {};
    int n = jafs.check_all(&bad, first_bad, (int)sizeof(first_bad));
    if (n < 0) { con << "jcheck: " << jafs.error() << "\n"; return; }
    if (bad == 0) {
        con << "jcheck: " << n << " file(s), all CRC-32 match - no corruption\n";
    } else {
        con.set_color(Console::Yellow);
        con << "jcheck: " << n << " file(s), " << bad << " bad (first: " << first_bad << ")\n";
        con.set_color(Console::LightGray);
    }
}

/* Copy a FAT12 file into JAFS - the two partitions are independent, this is
 * the one command that bridges them. */
void cmd_jput(int argc, char** argv) {
    if (argc < 3) { con << "usage: jput <fat12 file> <jafs path>\n"; return; }
    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "jput: " << fs.error() << "\n";
        return;
    }
    if (!jafs.write_file(argv[2], g_file_buffer, size, rtc_unix())) {
        con << "jput: " << jafs.error() << "\n";
        return;
    }
    con << "jput: " << argv[1] << " (" << size << " bytes) -> " << argv[2] << "\n";
}

void cmd_jcat(int argc, char** argv) {
    if (argc < 2) { con << "usage: jcat <file>\n"; return; }
    uint32_t size = 0;
    if (!jafs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "jcat: " << jafs.error() << "\n";
        return;
    }
    con.write_utf8((const char*)g_file_buffer, size);
    if (size && g_file_buffer[size - 1] != '\n') con << "\n";
}

void cmd_jwrite(int argc, char** argv) {
    if (argc < 3) { con << "usage: jwrite <file> <text...>\n"; return; }
    char text[256];
    text[0] = 0;
    size_t len = 0;
    for (int i = 2; i < argc; ++i) {
        if (i > 2 && len + 1 < sizeof(text)) text[len++] = ' ';
        const char* a = argv[i];
        while (*a && len + 1 < sizeof(text)) text[len++] = *a++;
    }
    text[len++] = '\n';
    text[len] = 0;
    if (!jafs.write_file(argv[1], (const uint8_t*)text, (uint32_t)len, rtc_unix())) {
        con << "jwrite: " << jafs.error() << "\n";
        return;
    }
    con << "jafs: wrote " << len << " bytes to " << argv[1] << "\n";
}

void cmd_jmkdir(int argc, char** argv) {
    if (argc < 2) { con << "usage: jmkdir <dir>\n"; return; }
    if (!jafs.mkdir(argv[1])) { con << "jmkdir: " << jafs.error() << "\n"; return; }
    con << "jafs: directory " << argv[1] << " created\n";
}

void cmd_jrm(int argc, char** argv) {
    if (argc < 2) { con << "usage: jrm <file>\n"; return; }
    if (!jafs.remove(argv[1])) { con << "jrm: " << jafs.error() << "\n"; return; }
    con << "jafs: " << argv[1] << " removed\n";
}

void cmd_mp3(int argc, char** argv) {
    if (argc < 2) { con << "usage: mp3 <file.mp3>\n"; return; }
    uint32_t size = 0;
    if (!fs.read_file(argv[1], g_file_buffer, sizeof(g_file_buffer), &size)) {
        con << "mp3: " << fs.error() << "\n";
        return;
    }
    con << argv[1] << ": " << size << " bytes, decoding with minimp3...\n";
    uint32_t frames = 0;
    const char* err = "";
    if (!mp3.play(g_file_buffer, size, &frames, &err)) { con << "mp3: " << err << "\n"; return; }
    con << "mp3: decoded " << frames << " samples, played through the SB16\n";
}

/* ---------------------------------------------------------------- */
void tokenize(char* line, char** argv, int max_args) {
    int argc = 0;
    char* p = line;
    while (*p && argc < max_args) {
        while (kstd::is_space(*p)) ++p;
        if (!*p) break;
        if (*p == '"') {
            ++p;
            argv[argc++] = p;
            while (*p && *p != '"') ++p;
            if (*p == '"') *p++ = 0;
            continue;
        }
        argv[argc++] = p;
        while (*p && !kstd::is_space(*p)) ++p;
        if (*p) *p++ = 0;
    }
    argv[argc] = nullptr;
}

void execute(char* line, int depth);

/* Runs a program or script by file name.  Returns true when it was handled. */
bool run_program(const char* name, int argc, char** argv, int depth);

void execute(char* line, int depth) {
    char* argv[16] = {};
    tokenize(line, argv, 15);
    if (!argv[0]) return;

    int argc = 0;
    while (argv[argc]) ++argc;

    const Command* cmd = find_command(argv[0]);
    if (!cmd) {
        if (run_program(argv[0], argc - 1, argv + 1, depth)) return;
        /* an apj package can be called by its bare name: `curl http://...` */
        {
            char perr[48] = {};
            int code = run_app(argv[0], argc, argv, perr, sizeof(perr));
            if (code != -2) {
                if (code < 0) {
                    con.set_color(Console::LightRed);
                    con << argv[0] << ": " << perr << "\n";
                    con.set_color(Console::LightGray);
                } else {
                    con.set_color(Console::DarkGray);
                    con << "[program exited with code " << code << "]\n";
                    con.set_color(Console::LightGray);
                }
                return;
            }
        }
        con.set_color(Console::LightRed);
        con << "unknown command: " << argv[0] << "\n";
        con.set_color(Console::LightGray);
        con << "type 'help' for the command list\n";
        return;
    }
    cmd->fn(argc, argv);
}

/* Program / script execution ---------------------------------------- */

bool run_program(const char* name, int argc, char** argv, int depth) {
    const char* ext = extension_of(name);
    if (!ext) return false;

    char err[48] = {};
    if (ci_equal(ext, "jaj")) {
        char* args[16];
        int n = 0;
        args[n++] = (char*)name;                 /* argv[0] = program name */
        for (int i = 0; i < argc && n < 15; ++i) args[n++] = argv[i];
        int code = jaj_run(name, n, args, err, sizeof(err));
        if (code < 0) {
            con.set_color(Console::LightRed);
            con << "exec: " << name << ": " << err << "\n";
            con.set_color(Console::LightGray);
            return true;
        }
        con.set_color(Console::DarkGray);
        con << "[program exited with code " << code << "]\n";
        con.set_color(Console::LightGray);
        return true;
    }

    if (ci_equal(ext, "jsh")) {
        if (depth > 3) {
            con << "sh: nested too deep (max 4 levels)\n";
            return true;
        }
        uint32_t size = 0;
        bool ok = jafs.mounted() && jafs.read_file(name, (uint8_t*)g_script_buf, kScriptBytes - 1, &size);
        if (!ok) ok = fs.read_file(name, g_script_buf, kScriptBytes - 1, &size);
        if (!ok) {
            con.set_color(Console::LightRed);
            con << "sh: " << (jafs.mounted() ? "not found in JAFS" : fs.error()) << "\n";
            con.set_color(Console::LightGray);
            return true;
        }
        g_script_buf[size] = 0;
        char* line = g_script_buf;
        while (*line) {
            char* end = line;
            while (*end && *end != '\n') ++end;
            if (*end == '\n') { *end = 0; ++end; }
            unsigned len = (unsigned)kstd::strlen(line);
            while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0;
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p && *p != '#') {
                con.set_color(Console::DarkGray);
                con << "> " << p << "\n";
                con.set_color(Console::LightGray);
                execute(p, depth + 1);
            }
            line = end;
        }
        return true;
    }

    if (ci_equal(ext, "txt") || ci_equal(ext, "msg") || ci_equal(ext, "md")) {
        /* Typing a readable text file name just prints it. */
        char* argv2[2] = {(char*)name, nullptr};
        cmd_cat(1, argv2);
        return true;
    }
    return false;
}

void cmd_exec(int argc, char** argv) {
    if (argc < 2) { con << "usage: exec <file> [args]\n"; return; }
    if (!run_program(argv[1], argc - 2, argv + 2, 0)) {
        con.set_color(Console::LightRed);
        con << "exec: don't know how to run " << argv[1] << "\n";
        con.set_color(Console::LightGray);
        con << "supported: .jaj (binary), .jsh (script)\n";
    }
}

void cmd_sh(int argc, char** argv) {
    if (argc < 2) { con << "usage: sh <file.jsh>\n"; return; }
    if (!run_program(argv[1], 0, nullptr, 0)) {
        con.set_color(Console::LightRed);
        con << "sh: no such script: " << argv[1] << "\n";
        con.set_color(Console::LightGray);
    }
}

void banner() {
    con.set_color(Console::LightCyan);
    con << "  +--------------------------------------------------------------+\n"
           "  |  NovaOS 1.0  apj packages, accounts, calculator             |\n"
           "  |  gfx / floppy / cd / sound - PS/2 - FAT12 - JAFS             |\n"
           "  |  type 'help' to list commands      build " NOVA_BUILD_STAMP "          |\n"
           "  +--------------------------------------------------------------+\n";
    con.set_color(Console::LightGray);
    con << "\n";
}

void cmd_banner(int, char**) { banner(); }

void shell_loop() {
    char line[kLineMax];
    for (;;) {
        con.set_color(Console::LightGreen);
        con << "nova";
        con.set_color(Console::White);
        con << "> ";
        con.set_color(Console::LightGray);

        if (!read_line(line)) continue;
        if (!line[0]) continue;

        history_add(line);
        execute(line, 0);
        mouse.redraw();
    }
}




}  // namespace

/* 1.1: lets `open` run a .jsh with the same command table as the prompt */
void shell_exec_line(char* line) { execute(line, 0); }

}  // namespace nova

/* ------------------------------------------------------------------ */
/* global allocators: the shell is C++, so new/delete must exist       */
/* ------------------------------------------------------------------ */
void* operator new(size_t size) {
    using namespace nova;
    unsigned aligned = (g_heap_used + 15u) & ~15u;
    if (aligned + size > kHeapSize) return nullptr;
    void* p = g_heap + aligned;
    g_heap_used = aligned + (unsigned)size;
    return p;
}

void* operator new[](size_t size) { return operator new(size); }

void operator delete(void*) noexcept {}
void operator delete[](void*) noexcept {}
void operator delete(void*, size_t) noexcept {}
void operator delete[](void*, size_t) noexcept {}

/* ------------------------------------------------------------------ */
/* system emblem + filesystem layout                                  */
/* ------------------------------------------------------------------ */
namespace nova {

static void boot_emblem() {
    static const char* art[5] = {
        "#   #   ###   #   #    #",
        "##  #  #   #  #   #   # #",
        "# # #  #   #  #   #  #####",
        "#  ##  #   #   # #   #   #",
        "#   #   ###     #    #   #",
    };
    con.set_color(Console::LightCyan);
    con << "\n";
    for (int i = 0; i < 5; ++i) con << "     " << art[i] << "\n";
    con.set_color(Console::Cyan);
    con << "     " << "N O V A   O S   1 . 0   /   x 8 6   k e r n e l" << "\n";
    con.set_color(Console::DarkGray);
    con << "     " << "================================================" << "\n";
    con.set_color(Console::LightGray);
}

/* The /app and /system tree ships inside the JAFS image (built from the
 * jafs/ directory by tools/build.py).  The kernel only reports what it found
 * so an older disk shows up as MISSING instead of being written behind the
 * user's back. */
void ensure_system_layout() {
    if (!jafs.mounted()) return;
    JafsStat st;
    bool app = jafs.stat("/app", &st);
    bool sys = jafs.stat("/system", &st);
    con << " fs: app/ " << (app ? "ok" : "MISSING")
        << ", system/ " << (sys ? "ok" : "MISSING");
    if (app) {
        JafsStat e[16];
        int c = 0;
        if (jafs.list_dir("/app", e, 16, &c)) con << " (" << c << " entries in app/)";
    }
    if (sys) {
        JafsStat e[16];
        int c = 0;
        if (jafs.list_dir("/system", e, 16, &c)) con << " (" << c << " entries in system/)";
    }
    con << "\n";
    JafsStat cache_st;
    bool cache = jafs.stat("/APJDO", &cache_st);
    if (!cache) jafs.mkdir("/APJDO");
    con << " fs: /APJDO " << (cache ? "ok" : "created")
        << " (apj download cache), /app has no packages yet\n";
    if (!app) con << "     hint: this disk was made before 0.7 - run 'jmkdir app' + 'jmkdir system'\n";
}

}  // namespace nova

extern "C" void kmain() {
    using namespace nova;

    con.init();
    con.set_color(Console::LightGray);
    boot_emblem();
    banner();
    idt_init();
    vbe_init();
    kbd.init();
    mouse.init();
    con.set_overlay_erase(mouse_hide);

    con.set_color(Console::DarkGray);
    pci_dump(con);
    con << " disk: ";
    if (blk_init()) {
        con << blk_kind() << " (" << blk_name() << ") ok\n";
    } else {
        con.set_color(Console::Yellow);
        con << "NONE - " << blk_error() << "\n";
        con.set_color(Console::DarkGray);
    }
    if (fs.mount()) {
        con << " fat12: mounted at LBA " << fs.part_lba() << ", "
            << fs.cluster_count() << " clusters\n";
    } else {
        con.set_color(Console::DarkGray);
        con << " fat12: no partition (the whole disk is JAFS, see below)\n";
    }
    con << " kbd scanning: " << (kbd.info().scan_enabled ? "on" : "off")
        << "   mouse: " << (mouse.ready() ? "ok" : "FAILED") << "\n";
    const VbeInfo& vinfo = vbe_info();
    con << " vbe: " << (vinfo.available ? "available" : "missing") << " mode 0x";
    con.write_hex(vinfo.mode);
    con << " (gui on / demo / font)\n";
    if (jafs.mount_auto()) {
        JafsInfo ji;
        jafs.info(&ji);
        con << " jafs: partition 1 @ LBA " << jafs.lba() << " (0x";
        con.write_hex(kJafsPartType);
        con << "), \"" << ji.label << "\", " << ji.total_blocks << " blocks ("
            << (ji.total_blocks * 512u) / 1024u << " KiB), " << ji.free_blocks << " free\n";
        if (jafs.where()[0] == 'f') {
            con.set_color(Console::DarkGray);
            con << "       (no 0x4A entry in the MBR, used the fixed LBA fallback)\n";
            con.set_color(Console::LightGray);
        }
    } else {
        con.set_color(Console::Yellow);
        con << " jafs: not mounted (" << jafs.error() << ")\n";
    }
    con.set_color(Console::LightGray);
    if (jafs.mounted()) ensure_system_layout();

    /* 1.0: accounts and the package index are part of the boot, not of a
     * command: you land in the admin account, as the spec asks. */
    say_set(console_say_line);
    say_set_interactive(true);
    io_read_line = io_line;
    io_read_secret = read_secret;
    io_warn = io_yellow;
    if (jafs.mounted()) {
        users.load();
        pkg.scan("/repo");
        assoc.load();
        con << " assoc: " << assoc.count() << " rule(s) from " << assoc.path()
            << (assoc.from_file() ? "" : " (built-in defaults)") << "\n";
        con << " apj: " << pkg.count() << " package(s) in " << pkg.repo()
            << "   login: " << users.me().name << " (" << users.level_name(users.me().level) << ")\n";
        int installed = pkg.installed_count();
        con << " acct: " << users.count() << " account(s), " << installed << " app(s) installed"
            << (installed ? "" : " - try 'apj install calc'") << "\n";
        if (net.probe()) {
            con << " net: " << net.driver() << " " << net.mac() << ", "
                << net.status() << " - 'net up' for DHCP\n";
        } else {
            con.set_color(Console::DarkGray);
            con << " net: " << net.status() << " - apj falls back to /repo\n";
            con.set_color(Console::LightGray);
        }
    }
    con << "\n";

    shell_loop();
}
