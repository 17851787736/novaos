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
#include "calc.hpp"
#include "jafs.hpp"
#include "kstd.hpp"

namespace nova {

namespace {
void pad_to(char* line, unsigned width, const char* text, int cap) {
    for (unsigned i = kstd::strlen(text); i < width; ++i) kstd::append_str(line, " ", (size_t)cap);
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
        say("usage: apj list | apj install [v<ver>] <app> | apj update | apj updsys v<ver>");
        return;
    }

    if (kstd::strcmp(argv[1], "update") == 0) {
        if (!pkg.scan("/repo")) { say(pkg.last_error()); return; }
        char line[96];
        kstd::copy(line, "apj: package index refreshed from ", sizeof(line));
        kstd::append_str(line, pkg.repo(), sizeof(line));
        say(line);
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
        kstd::append_str(line, " installed -> /system/app/", sizeof(line));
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

    say("apj: unknown subcommand (list / install / update / updsys)");
}

}  // namespace nova
