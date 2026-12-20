/* 1.0 commands: apj (packages), usr / su / whoami (accounts), calc.
 *
 * Everything prints through say(), so the text console and the desktop
 * terminal show exactly the same lines.  Password questions go through the
 * io_read_secret hook, which only the text console installs. */
#include "shell10.hpp"
#include "say.hpp"
#include "io.hpp"
#include "users.hpp"
#include "pkg.hpp"
#include "net.hpp"
#include "assoc.hpp"
#include "hw.hpp"
#include "jaj.hpp"
#include "calc.hpp"
#include "jafs.hpp"
#include "kstd.hpp"

namespace nova {

namespace {
void pad_to(char* line, unsigned width, const char* text, int cap) {
    for (unsigned i = kstd::strlen(text); i < width; ++i) kstd::append_str(line, " ", (size_t)cap);
}

/* case-insensitive substring test, used by `apj search` */
bool has_text(const char* hay, const char* needle) {
    if (!needle || !*needle) return true;
    for (const char* h = hay; *h; ++h) {
        const char* a = h;
        const char* b = needle;
        while (*a && *b && ((*a | 32) == (*b | 32))) { ++a; ++b; }
        if (!*b) return true;
    }
    return false;
}

void append_num(char* dst, unsigned cap, uint32_t n) {
    char d[12];
    int k = 0;
    if (n == 0) d[k++] = '0';
    else {
        char tmp[12];
        int t = 0;
        while (n > 0 && t < 11) { tmp[t++] = (char)('0' + n % 10); n /= 10; }
        while (t > 0) d[k++] = tmp[--t];
    }
    d[k] = 0;
    kstd::append_str(dst, d, cap);
}

void say_file_size(uint32_t n) {
    char line[40];
    line[0] = 0;
    char d[12];
    int k = 0;
    if (n == 0) d[k++] = '0';
    else {
        char tmp[12];
        int t = 0;
        uint32_t v = n;
        while (v > 0 && t < 11) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) d[k++] = tmp[--t];
    }
    d[k] = 0;
    kstd::append_str(line, d, sizeof(line));
    kstd::append_str(line, " B", sizeof(line));
    say(line);
}
}  // namespace

void cmd10_calc(int argc, char** argv) {
    if (argc < 2) { say("usage: calc <expression>   e.g. calc (1+2)*3^2"); return; }
    char expr[80];
    kstd::copy(expr, "", sizeof(expr));
    for (int i = 1; i < argc; ++i) kstd::append_str(expr, argv[i], sizeof(expr));
    double v = 0;
    char err[40] = {};
    if (!calc_eval(expr, &v, err, sizeof(err))) {
        say("calc: syntax error");
        say(err);
        return;
    }
    char buf[32];
    calc_format(buf, sizeof(buf), v);
    char line[96];
    kstd::copy(line, expr, sizeof(line));
    kstd::append_str(line, " = ", sizeof(line));
    kstd::append_str(line, buf, sizeof(line));
    say(line);
}

void cmd10_whoami(int, char**) {
    char line[48];
    kstd::copy(line, users.me().name, sizeof(line));
    kstd::append_str(line, "  (", sizeof(line));
    kstd::append_str(line, users.level_name(users.me().level), sizeof(line));
    kstd::append_str(line, ")", sizeof(line));
    say(line);
}

void cmd10_usr(int argc, char** argv) {
    if (argc >= 2 && kstd::strcmp(argv[1], "add") == 0) {
        if (argc < 3) { say("usage: usr add <name>"); return; }
        if (!users.is_admin()) { say("usr: permission denied (admin only)"); return; }
        if (!say_interactive() || !io_read_secret) {
            say("usr add: needs the text console, it asks for a password");
            return;
        }

        const char* name = argv[2];
        char pw[32] = {};
        char pw2[32] = {};
        int empty = 0;

        say("password (Enter = none): ");
        if (!io_read_secret(pw, sizeof(pw), &empty)) return;
        if (empty) {
            if (io_warn)
                io_warn("warning: no password typed - the account will have no password\n");
            else
                say("warning: no password typed - the account will have no password");
            say("type YES or NO (Enter = YES): ");
            char ans[16] = {};
            if (!io_read_line || !io_read_line(ans)) return;
            if (ans[0] == 'n' || ans[0] == 'N') {
                say("password (Enter = none): ");
                if (!io_read_secret(pw, sizeof(pw), &empty)) return;
                if (empty) { say("usr: cancelled, no password was set"); return; }
            }
        }
        if (!empty) {
            say("confirm password: ");
            int e2 = 0;
            if (!io_read_secret(pw2, sizeof(pw2), &e2)) return;
            if (kstd::strcmp(pw, pw2) != 0) { say("usr: passwords do not match"); return; }
        }

        say("level (admin / user / guest): ");
        char lvl[16] = {};
        if (!io_read_line || !io_read_line(lvl)) return;
        uint8_t level = kUser;
        if (kstd::strcmp(lvl, "admin") == 0) level = kAdmin;
        else if (kstd::strcmp(lvl, "user") == 0) level = kUser;
        else if (kstd::strcmp(lvl, "guest") == 0) level = kGuest;
        else { say("usr: level must be admin, user or guest"); return; }

        char err[40] = {};
        if (!users.add(name, level, empty ? nullptr : pw, err, sizeof(err))) {
            say(err);
            return;
        }
        char line[96];
        kstd::copy(line, "usr: ", sizeof(line));
        kstd::append_str(line, name, sizeof(line));
        kstd::append_str(line, " created (", sizeof(line));
        kstd::append_str(line, users.level_name(level), sizeof(line));
        kstd::append_str(line, empty ? "), no password" : "), password set", sizeof(line));
        say(line);
        return;
    }
    if (argc >= 2 && kstd::strcmp(argv[1], "list") != 0 && kstd::strcmp(argv[1], "add") != 0)
        say("usr: unknown subcommand (try: usr add, usr list)");

    say("  name              level   password   (current)");
    for (int i = 0; i < users.count(); ++i) {
        const UserEntry* u = users.at(i);
        if (!u) break;
        char line[88];
        kstd::copy(line, "  ", sizeof(line));
        kstd::append_str(line, u->name, sizeof(line));
        pad_to(line, 18, u->name, sizeof(line));
        kstd::append_str(line, users.level_name(u->level), sizeof(line));
        pad_to(line, 8, users.level_name(u->level), sizeof(line));
        kstd::append_str(line, u->has_password ? "set" : "none", sizeof(line));
        if (i == users.current()) kstd::append_str(line, "          *", sizeof(line));
        say(line);
    }
}

void cmd10_su(int argc, char** argv) {
    const char* name = (argc >= 2) ? argv[1] : "admin";
    int idx = users.find(name);
    if (idx < 0) { say("su: user not found"); return; }
    if (users.has_password(idx)) {
        if (!io_read_secret || !say_interactive()) {
            say("su: this account has a password, use the text console");
            return;
        }
        char pw[32] = {};
        int e = 0;
        say("password: ");
        if (!io_read_secret(pw, sizeof(pw), &e)) return;
        if (!users.check_password(idx, pw)) { say("su: wrong password"); return; }
    }
    users.login(idx);
    char line[64];
    kstd::copy(line, "su: now ", sizeof(line));
    kstd::append_str(line, users.me().name, sizeof(line));
    kstd::append_str(line, " (", sizeof(line));
    kstd::append_str(line, users.level_name(users.me().level), sizeof(line));
    kstd::append_str(line, ")", sizeof(line));
    say(line);
}

void cmd10_apj(int argc, char** argv) {
    if (!users.is_admin()) { say("apj: permission denied (admin only)"); return; }
    if (argc < 2) {
        say("usage: apj list [installed] | apj search <text> | apj info <app>");
        say("       apj install [v<ver>] <app> | apj remove <app>");
        say("       apj update | apj updsys v<ver> | apj clean | apj local");
        return;
    }

    if (kstd::strcmp(argv[1], "version") == 0) {
        say("apj 1.1 - NovaOS package manager");
        say("     repo mirror: /repo (bundled) + /APJDO (downloads)");
        return;
    }

    if (kstd::strcmp(argv[1], "clean") == 0) {
        char msg[80] = {};
        int n = pkg.clean(msg, sizeof(msg));
        char line[96];
        kstd::copy(line, "apj: removed ", sizeof(line));
        char num[12];
        int k = 0;
        if (n == 0) num[k++] = '0';
        else {
            char tmp[12];
            int t = 0;
            while (n > 0 && t < 11) { tmp[t++] = (char)('0' + n % 10); n /= 10; }
            while (t > 0) num[k++] = tmp[--t];
        }
        num[k] = 0;
        kstd::append_str(line, num, sizeof(line));
        kstd::append_str(line, " file(s) from /APJDO", sizeof(line));
        say(line);
        if (msg[0]) say(msg);
        return;
    }

    if (kstd::strcmp(argv[1], "update") == 0 || kstd::strcmp(argv[1], "refresh") == 0) {
        char msg[80] = {};
        if (pkg.refresh(msg, sizeof(msg))) {
            char line[96];
            kstd::copy(line, "apj: index downloaded from ", sizeof(line));
            kstd::append_str(line, pkg.base_url(), sizeof(line));
            kstd::append_str(line, " -> /repo/index.txt, /APJDO/app.txt", sizeof(line));
            say(line);
            say_num("     packages on offer: ", pkg.count());
            return;
        }
        /* no network: the bundled mirror is still usable */
        char line[96];
        kstd::copy(line, "apj: network index unavailable (", sizeof(line));
        kstd::append_str(line, msg, sizeof(line));
        kstd::append_str(line, ") - using /repo", sizeof(line));
        say(line);
        if (!pkg.scan("/repo")) { say(pkg.last_error()); return; }
        say_num("     packages on offer: ", pkg.count());
        return;
    }

    if (kstd::strcmp(argv[1], "list") == 0) {
        if (pkg.count() == 0) pkg.scan("/repo");
        say("  app        version   kind        state");
        for (int i = 0; i < pkg.count(); ++i) {
            const Pkg::Entry* e = pkg.at(i);
            char line[88];
            kstd::copy(line, "  ", sizeof(line));
            kstd::append_str(line, e->name, sizeof(line));
            pad_to(line, 11, e->name, sizeof(line));
            kstd::append_str(line, e->version, sizeof(line));
            pad_to(line, 10, e->version, sizeof(line));
            kstd::append_str(line, e->kind, sizeof(line));
            pad_to(line, 12, e->kind, sizeof(line));
            kstd::append_str(line, e->installed ? "installed" : "available", sizeof(line));
            say(line);
        }
        return;
    }

    if (kstd::strcmp(argv[1], "install") == 0) {
        if (argc < 3) { say("usage: apj install [v<ver>] <app>"); return; }
        const char* app = argv[2];
        const char* ver = nullptr;
        if (argc >= 4 && (argv[2][0] == 'v' || argv[2][0] == 'V')) { ver = argv[2]; app = argv[3]; }
        if (pkg.count() == 0) pkg.scan("/repo");
        char msg[80] = {};
        char line[96];
        kstd::copy(line, "apj: installing ", sizeof(line));
        kstd::append_str(line, app, sizeof(line));
        if (ver) { kstd::append_str(line, " ", sizeof(line)); kstd::append_str(line, ver, sizeof(line)); }
        else kstd::append_str(line, " (latest)", sizeof(line));
        say(line);
        if (!pkg.install(app, ver, msg, sizeof(msg))) { say(msg); return; }
        kstd::copy(line, "apj: ", sizeof(line));
        kstd::append_str(line, app, sizeof(line));
        kstd::append_str(line, " installed -> /app/", sizeof(line));
        for (int i = 0; i < pkg.count(); ++i) {
            const Pkg::Entry* e = pkg.at(i);
            if (e->installed && kstd::strcmp(e->name, app) == 0) {
                kstd::append_str(line, e->kind, sizeof(line));
                kstd::append_str(line, " ", sizeof(line));
                kstd::append_str(line, e->version, sizeof(line));
            }
        }
        say(line);
        return;
    }

    if (kstd::strcmp(argv[1], "search") == 0) {
        if (argc < 3) { say("usage: apj search <text>"); return; }
        if (pkg.count() == 0) pkg.scan("/repo");
        int hits = 0;
        for (int i = 0; i < pkg.count(); ++i) {
            const Pkg::Entry* e = pkg.at(i);
            bool hit = has_text(e->name, argv[2]) || has_text(e->desc, argv[2]);
            if (!hit) continue;
            char line[88];
            kstd::copy(line, "  ", sizeof(line));
            kstd::append_str(line, e->name, sizeof(line));
            pad_to(line, 12, e->name, sizeof(line));
            kstd::append_str(line, e->version, sizeof(line));
            pad_to(line, 10, e->version, sizeof(line));
            kstd::append_str(line, e->kind, sizeof(line));
            pad_to(line, 12, e->kind, sizeof(line));
            kstd::append_str(line, e->desc[0] ? e->desc : "-", sizeof(line));
            say(line);
            ++hits;
        }
        if (hits == 0) {
            char line[64];
            kstd::copy(line, "apj: nothing matches \"", sizeof(line));
            kstd::append_str(line, argv[2], sizeof(line));
            kstd::append_str(line, "\"", sizeof(line));
            say(line);
        }
        return;
    }

    if (kstd::strcmp(argv[1], "info") == 0) {
        if (argc < 3) { say("usage: apj info <app>"); return; }
        if (pkg.count() == 0) pkg.scan("/repo");
        const Pkg::Entry* newest = nullptr;
        char line[96];
        for (int i = 0; i < pkg.count(); ++i) {
            const Pkg::Entry* e = pkg.at(i);
            if (kstd::strcmp(e->name, argv[2]) != 0) continue;
            kstd::copy(line, "  ", sizeof(line));
            kstd::append_str(line, e->version, sizeof(line));
            pad_to(line, 10, e->version, sizeof(line));
            kstd::append_str(line, e->kind, sizeof(line));
            pad_to(line, 12, e->kind, sizeof(line));
            kstd::append_str(line, e->file, sizeof(line));
            pad_to(line, 26, e->file, sizeof(line));
            kstd::append_str(line, e->installed ? "installed" : "available", sizeof(line));
            say(line);
            newest = e;
        }
        if (!newest) {
            kstd::copy(line, "apj: no such app: ", sizeof(line));
            kstd::append_str(line, argv[2], sizeof(line));
            say(line);
            return;
        }
        kstd::copy(line, "  desc: ", sizeof(line));
        kstd::append_str(line, newest->desc[0] ? newest->desc : "-", sizeof(line));
        say(line);
        if (newest->size) {
            kstd::copy(line, "  size: ", sizeof(line));
            append_num(line, sizeof(line), newest->size);
            kstd::append_str(line, " bytes", sizeof(line));
            say(line);
        }
        return;
    }

    if (kstd::strcmp(argv[1], "remove") == 0) {
        if (argc < 3) { say("usage: apj remove <app>"); return; }
        char msg[80] = {};
        char line[96];
        kstd::copy(line, "apj: removing ", sizeof(line));
        kstd::append_str(line, argv[2], sizeof(line));
        say(line);
        if (!pkg.remove(argv[2], msg, sizeof(msg))) { say(msg); return; }
        kstd::copy(line, "apj: ", sizeof(line));
        kstd::append_str(line, argv[2], sizeof(line));
        kstd::append_str(line, " removed from /app", sizeof(line));
        say(line);
        return;
    }

    if (kstd::strcmp(argv[1], "installed") == 0) {
        pkg.load_installed();
        if (pkg.installed_count() == 0) { say("apj: nothing is installed yet"); return; }
        say("  app        version   kind        path                         crc");
        for (int i = 0; i < pkg.installed_count(); ++i) {
            char line[110];
            kstd::copy(line, "  ", sizeof(line));
            kstd::append_str(line, pkg.installed_name(i), sizeof(line));
            pad_to(line, 12, pkg.installed_name(i), sizeof(line));
            kstd::append_str(line, pkg.installed_version(i), sizeof(line));
            pad_to(line, 10, pkg.installed_version(i), sizeof(line));
            kstd::append_str(line, pkg.installed_kind(i), sizeof(line));
            pad_to(line, 12, pkg.installed_kind(i), sizeof(line));
            kstd::append_str(line, pkg.installed_path(i), sizeof(line));
            pad_to(line, 29, pkg.installed_path(i), sizeof(line));
            kstd::append_str(line, pkg.installed_crc(i), sizeof(line));
            say(line);
        }
        return;
    }

    if (kstd::strcmp(argv[1], "local") == 0) {
        /* what is actually on the disk, which is not always what the registry
         * claims: this is the command that shows a half-finished install */
        static const char* dirs[2] = {"/app/sh", "/app/graphical"};
        int total = 0;
        for (int d = 0; d < 2; ++d) {
            JafsStat st[24];
            int n = 0;
            char head[48];
            kstd::copy(head, "", sizeof(head));
            kstd::append_str(head, dirs[d], sizeof(head));
            kstd::append_str(head, ":", sizeof(head));
            say(head);
            if (jafs.list_dir(dirs[d], st, 24, &n) && n > 0) {
                for (int i = 0; i < n; ++i) {
                    if (st[i].type == 2) continue;
                    char line[96];
                    kstd::copy(line, "  ", sizeof(line));
                    kstd::append_str(line, st[i].name, sizeof(line));
                    pad_to(line, 20, st[i].name, sizeof(line));
                    say(line);
                    ++total;
                }
            } else {
                say("  (empty)");
            }
        }
        say_num("  files on disk: ", total);
        return;
    }

    if (kstd::strcmp(argv[1], "updsys") == 0) {
        if (argc < 3) { say("usage: apj updsys v<version>"); return; }
        char v[10];
        kstd::copy(v, argv[2], sizeof(v));
        if (v[0] == 'v' || v[0] == 'V') kstd::copy(v, v + 1, sizeof(v));
        char line[96];
        kstd::copy(line, "apj: applying system update v", sizeof(line));
        kstd::append_str(line, v, sizeof(line));
        kstd::append_str(line, " (covers /system)", sizeof(line));
        say(line);
        char msg[80] = {};
        if (!pkg.updsys(argv[2], msg, sizeof(msg))) { say(msg); return; }
        kstd::copy(line, "apj: system is now v", sizeof(line));
        kstd::append_str(line, v, sizeof(line));
        say(line);
        return;
    }

    say("apj: unknown subcommand (list / install / update / updsys / clean / version)");
}

void cmd10_net(int argc, char** argv) {
    if (argc >= 2 && kstd::strcmp(argv[1], "get") == 0 && argc >= 3) {
        static uint8_t buf[4096];
        char err[40] = {};
        int n = net.http_get(argv[2], buf, sizeof(buf) - 1, err, sizeof(err));
        if (n < 0) { say(err); return; }
        char line[96];
        kstd::copy(line, "net: ", sizeof(line));
        kstd::append_str(line, argv[2], sizeof(line));
        kstd::append_str(line, " <- ", sizeof(line));
        int v = n, k = 0;
        char num[12], tmp[12];
        while (v > 0 && k < 11) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
        if (k == 0) tmp[k++] = '0';
        int j = 0;
        while (k > 0) num[j++] = tmp[--k];
        num[j++] = ' ';
        num[j++] = 'B';
        num[j] = 0;
        kstd::append_str(line, num, sizeof(line));
        say(line);
        /* first few lines, each clipped to the console width */
        int start = 0;
        int shown = 0;
        for (int i = 0; i <= n && shown < 6; ++i) {
            if (i == n || (char)buf[i] == '\n') {
                char out[80];
                int c = i - start;
                if (c > 76) c = 76;
                if (c > 0) kstd::copy_bytes(out, buf + start, (size_t)c);
                out[c] = 0;
                say(out);
                ++shown;
                start = i + 1;
            }
        }
        return;
    }
    if (argc >= 2 && kstd::strcmp(argv[1], "diag") == 0) {
        char out[128];
        net.diagnose(out, sizeof(out));
        say(out);
        return;
    }
    /* net up / net dhcp: ask a DHCP server, no numbers typed by hand */
    if (argc >= 2 && (kstd::strcmp(argv[1], "up") == 0 || kstd::strcmp(argv[1], "dhcp") == 0)) {
        if (!net.ready() && !net.probe()) { say(net.status()); return; }
        char err[56] = {};
        say("net: sending DHCPDISCOVER ...");
        bool ok = net.dhcp(err, sizeof(err));
        if (!ok) { say(err); return; }
        char ip[16], mask[16], gw[16], dns[16], line[112];
        Net::ip_str(net.local_ip(), ip, sizeof(ip));
        Net::ip_str(net.netmask(), mask, sizeof(mask));
        Net::ip_str(net.gateway(), gw, sizeof(gw));
        Net::ip_str(net.dns(), dns, sizeof(dns));
        kstd::copy(line, "net: leased ", sizeof(line));
        kstd::append_str(line, ip, sizeof(line));
        kstd::append_str(line, "/", sizeof(line));
        kstd::append_str(line, mask, sizeof(line));
        kstd::append_str(line, "  gw ", sizeof(line));
        kstd::append_str(line, gw, sizeof(line));
        say(line);
        kstd::copy(line, "     dns ", sizeof(line));
        kstd::append_str(line, dns, sizeof(line));
        kstd::append_str(line, "  lease ", sizeof(line));
        char num[12], tmp[12];
        int v = (int)net.lease_secs(), k = 0;
        if (v == 0) tmp[k++] = '0';
        while (v > 0 && k < 11) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
        int j = 0;
        while (k > 0) num[j++] = tmp[--k];
        num[j] = 0;
        kstd::append_str(line, num, sizeof(line));
        kstd::append_str(line, "s", sizeof(line));
        say(line);
        return;
    }
    /* net static <ip> <mask> <gw> [dns] */
    if (argc >= 2 && kstd::strcmp(argv[1], "static") == 0) {
        if (argc < 5) { say("usage: net static <ip> <mask> <gateway> [dns]"); return; }
        uint32_t ip = 0, mask = 0, gw = 0, dns = 0;
        if (!Net::parse_ipv4(argv[2], &ip) || !Net::parse_ipv4(argv[3], &mask) ||
            !Net::parse_ipv4(argv[4], &gw)) {
            say("net static: address, mask and gateway must be dotted quads");
            return;
        }
        if (argc >= 6 && !Net::parse_ipv4(argv[5], &dns)) {
            say("net static: dns must be a dotted quad");
            return;
        }
        char err[56] = {};
        if (!net.use_static(ip, mask, gw, dns, err, sizeof(err))) { say(err); return; }
        say("net: static address set");
        return;
    }
    /* net dns <host> */
    if (argc >= 2 && kstd::strcmp(argv[1], "dns") == 0) {
        if (argc < 3) { say("usage: net dns <host>"); return; }
        if (!net.ready() && !net.probe()) { say(net.status()); return; }
        uint32_t ip = 0;
        char line[112];
        if (!net.resolve(argv[2], &ip)) {
            kstd::copy(line, "net dns: cannot resolve ", sizeof(line));
            kstd::append_str(line, argv[2], sizeof(line));
            say(line);
            return;
        }
        char s[16];
        Net::ip_str(ip, s, sizeof(s));
        kstd::copy(line, "net dns: ", sizeof(line));
        kstd::append_str(line, argv[2], sizeof(line));
        kstd::append_str(line, " -> ", sizeof(line));
        kstd::append_str(line, s, sizeof(line));
        say(line);
        return;
    }
    if (argc >= 2 && kstd::strcmp(argv[1], "down") == 0) {
        net.down();
        say("net: lease dropped, card still up");
        return;
    }

    if (!net.ready() && !net.probe()) { say(net.status()); return; }
    char line[112];
    kstd::copy(line, "net: ", sizeof(line));
    kstd::append_str(line, net.status(), sizeof(line));
    kstd::append_str(line, "   driver ", sizeof(line));
    kstd::append_str(line, net.driver(), sizeof(line));
    say(line);
    kstd::copy(line, "     mac ", sizeof(line));
    kstd::append_str(line, net.mac(), sizeof(line));
    kstd::append_str(line, "   cfg ", sizeof(line));
    kstd::append_str(line, net.source(), sizeof(line));
    say(line);
    if (net.configured()) {
        char ip[16], mask[16], gw[16], dns[16];
        Net::ip_str(net.local_ip(), ip, sizeof(ip));
        Net::ip_str(net.netmask(), mask, sizeof(mask));
        Net::ip_str(net.gateway(), gw, sizeof(gw));
        Net::ip_str(net.dns(), dns, sizeof(dns));
        kstd::copy(line, "     ip ", sizeof(line));
        kstd::append_str(line, ip, sizeof(line));
        kstd::append_str(line, "  mask ", sizeof(line));
        kstd::append_str(line, mask, sizeof(line));
        say(line);
        kstd::copy(line, "     gw ", sizeof(line));
        kstd::append_str(line, gw, sizeof(line));
        kstd::append_str(line, "  dns ", sizeof(line));
        kstd::append_str(line, dns, sizeof(line));
        say(line);
    }
    say("     usage: net up | net static <ip> <mask> <gw> [dns] | net dns <host> | net down");
    say("            net get http://example.com/  |  net diag");
}

/* ---- 1.1: file associations --------------------------------------- */

void cmd10_assoc(int argc, char** argv) {
    if (argc >= 4 && kstd::strcmp(argv[1], "set") == 0) {
        const char* ext = argv[2];
        int h = AssocTable::handler_by_name(argv[3]);
        if (h < 0) {
            say("assoc: unknown handler (use viewer, exec or shell)");
            return;
        }
        if (!assoc.set(ext, h)) {
            say("assoc: cannot write /system/assoc.txt");
            return;
        }
        char line[64];
        kstd::copy(line, "assoc: ", sizeof(line));
        kstd::append_str(line, ext, sizeof(line));
        kstd::append_str(line, " -> ", sizeof(line));
        kstd::append_str(line, AssocTable::handler_name(h), sizeof(line));
        say(line);
        return;
    }
    if (argc >= 2 && kstd::strcmp(argv[1], "reload") == 0) {
        assoc.load();
        say("assoc: reloaded /system/assoc.txt");
        return;
    }
    char line[80];
    kstd::copy(line, "assoc: ", sizeof(line));
    char cnt[8];
    int v = assoc.count(), k = 0, rn = 0;
    char rev[8];
    if (v == 0) rev[rn++] = '0';
    while (v > 0 && rn < 7) { rev[rn++] = (char)('0' + v % 10); v /= 10; }
    while (rn > 0) cnt[k++] = rev[--rn];
    cnt[k] = 0;
    kstd::append_str(line, cnt, sizeof(line));
    kstd::append_str(line, " rule(s) from ", sizeof(line));
    kstd::append_str(line, "/system/assoc.txt", sizeof(line));
    kstd::append_str(line, assoc.from_file() ? "" : "  (missing - built-in defaults)", sizeof(line));
    say(line);
    for (int i = 0; i < assoc.count(); ++i) {
        char row[40];
        kstd::copy(row, "  ", sizeof(row));
        kstd::append_str(row, assoc.ext_at(i), sizeof(row));
        pad_to(row, 12, assoc.ext_at(i), (int)sizeof(row));
        kstd::append_str(row, AssocTable::handler_name(assoc.handler_at(i)), sizeof(row));
        say(row);
    }
    say("     usage: assoc | assoc set <ext> <viewer|exec|shell> | assoc reload");
}

/* `open` asks the table what to do with a file, the same way the desktop does */
void cmd10_open(int argc, char** argv) {
    if (argc < 2) { say("usage: open <file>"); return; }
    const char* path = argv[1];
    int h = assoc.handler_for(path);
    char line[96];
    kstd::copy(line, "open: ", sizeof(line));
    kstd::append_str(line, path, sizeof(line));
    kstd::append_str(line, " -> ", sizeof(line));
    kstd::append_str(line, AssocTable::handler_name(h), sizeof(line));
    say(line);

    if (h == kAssocExec) {
        char err[48] = {};
        int code = jaj_run(path, argc - 1, argv + 1, err, sizeof(err));
        if (code < 0) {
            kstd::copy(line, "exec: ", sizeof(line));
            kstd::append_str(line, err, sizeof(line));
            say(line);
            return;
        }
        kstd::copy(line, "[program exited with code ", sizeof(line));
        char num[8];
        int v = code, k = 0, rn = 0;
        char rev[8];
        if (v == 0) rev[rn++] = '0';
        while (v > 0 && rn < 7) { rev[rn++] = (char)('0' + v % 10); v /= 10; }
        while (rn > 0) num[k++] = rev[--rn];
        num[k] = 0;
        kstd::append_str(line, num, sizeof(line));
        kstd::append_str(line, "]", sizeof(line));
        say(line);
        return;
    }
    if (h == kAssocSound) { assoc_play(path); return; }
    if (h == kAssocShell) {
        static char script[1024];
        uint32_t n = 0;
        if (!jafs.read_file(path, (uint8_t*)script, sizeof(script) - 1, &n)) {
            kstd::copy(line, "open: ", sizeof(line));
            kstd::append_str(line, jafs.error(), sizeof(line));
            say(line);
            return;
        }
        script[n] = 0;
        char* p = script;
        while (*p) {
            char* e = p;
            while (*e && *e != '\n') ++e;
            char more = *e;
            *e = 0;
            if (*p && *p != '#') shell_exec_line(p);
            if (!more) break;
            p = e + 1;
        }
        return;
    }

    static uint8_t buf[4096];
    uint32_t size = 0;
    if (!jafs.read_file(path, buf, sizeof(buf) - 1, &size)) {
        kstd::copy(line, "open: ", sizeof(line));
        kstd::append_str(line, jafs.error(), sizeof(line));
        say(line);
        return;
    }
    buf[size] = 0;
    say_num("open: viewer, ", (long)size);
    int start = 0;
    int shown = 0;
    for (uint32_t i = 0; i <= size && shown < 12; ++i) {
        if (i == size || buf[i] == '\n') {
            char out[80];
            int c = (int)i - start;
            if (c > 76) c = 76;
            if (c > 0) kstd::copy_bytes(out, buf + start, (size_t)c);
            out[c] = 0;
            say(out);
            ++shown;
            start = (int)i + 1;
        }
    }
}

}  // namespace nova
