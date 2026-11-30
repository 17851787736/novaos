#include "say.hpp"
#include "kstd.hpp"
#include "io.hpp"

namespace nova {

namespace {
SayFn g_sink = nullptr;
bool g_interactive = false;
}  // namespace

void say_set(SayFn fn) { g_sink = fn; }

/* True when the sink is a terminal that can ask questions. */
void say_set_interactive(bool on) { g_interactive = on; }
bool say_interactive() { return g_interactive; }

void say(const char* line) {
    if (g_sink) g_sink(line);
}

void say_num(const char* prefix, long v) {
    char buf[72];
    kstd::copy(buf, prefix, sizeof(buf));
    char num[24];
    int n = 0;
    if (v < 0) { num[n++] = '-'; v = -v; }
    char rev[20];
    int rn = 0;
    if (v == 0) rev[rn++] = '0';
    while (v > 0) { rev[rn++] = (char)('0' + (int)(v % 10)); v /= 10; }
    while (rn) num[n++] = rev[--rn];
    num[n] = 0;
    kstd::append_str(buf, num, sizeof(buf));
    say(buf);
}

const char* say_tr(const char* key) { return key ? key : ""; }

ReadLineFn io_read_line = nullptr;
ReadSecretFn io_read_secret = nullptr;
WarnFn io_warn = nullptr;

}  // namespace nova
