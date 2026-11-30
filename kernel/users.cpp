/* 1.0: accounts.  Table format, one account per line:
 *
 *     name:level:hash
 *
 * level is 0 admin / 1 user / 2 guest, hash is 8 hex digits of the FNV-1a
 * digest of the password or "-" when the account has no password.  Lines
 * starting with '#' are comments, so the file is readable on the desktop.
 */
#include "users.hpp"
#include "jafs.hpp"
#include "kstd.hpp"

namespace nova {

const char* Users::kPath = "/system/users.txt";

namespace {
const int kFileMax = 512;
uint8_t g_buf[kFileMax];

bool valid_name(const char* s) {
    int n = 0;
    if (!*s) return false;
    for (; *s; ++s, ++n) {
        char c = *s;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
        if (n >= 15) return false;
    }
    return true;
}

int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
}  // namespace

uint32_t Users::hash_password(const char* pw) {
    uint32_t h = 2166136261u;
    for (const char* p = pw; *p; ++p) {
        h ^= (uint32_t)(unsigned char)*p;
        h *= 16777619u;
    }
    return h;
}

const char* Users::level_name(uint8_t level) {
    switch (level) {
    case kAdmin: return "admin";
    case kUser: return "user";
    default: return "guest";
    }
}

bool Users::load() {
    n_ = 0;
    cur_ = 0;
    uint32_t size = 0;
    if (jafs.mounted() && jafs.read_file(kPath, g_buf, kFileMax - 1, &size)) {
        g_buf[size] = 0;
        char* line = (char*)g_buf;
        while (*line && n_ < kMaxUsers) {
            char* end = line;
            while (*end && *end != '\n') ++end;
            bool more = (*end == '\n');
            if (more) *end = 0;
            if (line[0] && line[0] != '#') {
                char* p = line;
                char* name = p;
                char* level = nullptr;
                char* hash = nullptr;
                for (int f = 0; *p; ++p) {
                    if (*p == ':') {
                        *p = 0;
                        if (f == 0) level = p + 1;
                        else if (f == 1) hash = p + 1;
                        ++f;
                    }
                }
                if (name[0] && level && hash && n_ < kMaxUsers) {
                    UserEntry& e = u_[n_];
                    kstd::copy(e.name, name, sizeof(e.name));
                    e.level = (uint8_t)kstd::parse_u32(level);
                    if (e.level > kGuest) e.level = kGuest;
                    e.has_password = (hash[0] != '-');
                    e.hash = 0;
                    if (e.has_password) {
                        for (const char* h = hash; *h; ++h) {
                            int d = hexval(*h);
                            if (d < 0) break;
                            e.hash = e.hash * 16u + (uint32_t)d;
                        }
                    }
                    ++n_;
                }
            }
            if (!more) break;
            line = end + 1;
        }
    }

    if (n_ == 0) {
        /* fresh disk: the two built-in accounts, admin is the one you land in */
        UserEntry& a = u_[0];
        kstd::copy(a.name, "admin", sizeof(a.name));
        a.level = kAdmin;
        a.hash = 0;
        a.has_password = false;
        UserEntry& g = u_[1];
        kstd::copy(g.name, "guest", sizeof(g.name));
        g.level = kGuest;
        g.hash = 0;
        g.has_password = false;
        n_ = 2;
        cur_ = 0;
        save();
        return true;
    }
    if (cur_ >= n_) cur_ = 0;
    return true;
}

bool Users::save() {
    char out[kFileMax];
    kstd::copy(out, "# NovaOS 1.0 accounts: name:level:hash (level 0 admin, 1 user, 2 guest)\n",
               sizeof(out));
    for (int i = 0; i < n_; ++i) {
        const UserEntry& e = u_[i];
        kstd::append_str(out, e.name, sizeof(out));
        kstd::append_str(out, ":", sizeof(out));
        kstd::append_str(out, level_name(e.level), sizeof(out));
        kstd::append_str(out, ":", sizeof(out));
        if (!e.has_password) {
            kstd::append_str(out, "-", sizeof(out));
        } else {
            char hex[12];
            const char* digits = "0123456789abcdef";
            int k = 0;
            for (int s = 28; s >= 0; s -= 4) hex[k++] = digits[(e.hash >> s) & 0xF];
            hex[k] = 0;
            kstd::append_str(out, hex, sizeof(out));
        }
        kstd::append_str(out, "\n", sizeof(out));
    }
    if (!jafs.mounted()) return false;
    return jafs.write_file(kPath, (const uint8_t*)out, (uint32_t)kstd::strlen(out));
}

int Users::find(const char* name) const {
    for (int i = 0; i < n_; ++i)
        if (kstd::strcmp(u_[i].name, name) == 0) return i;
    return -1;
}

bool Users::add(const char* name, uint8_t level, const char* password,
                char* err, int errlen) {
    if (!valid_name(name)) {
        if (err) kstd::copy(err, "invalid user name", errlen);
        return false;
    }
    if (find(name) >= 0) {
        if (err) kstd::copy(err, "user already exists", errlen);
        return false;
    }
    if (n_ >= kMaxUsers) {
        if (err) kstd::copy(err, "user table full", errlen);
        return false;
    }
    if (level > kGuest) level = kUser;
    UserEntry& e = u_[n_];
    kstd::fill_bytes(&e, 0, sizeof(e));
    kstd::copy(e.name, name, sizeof(e.name));
    e.level = level;
    if (password && *password) {
        e.has_password = true;
        e.hash = hash_password(password);
    }
    ++n_;
    return save();
}

bool Users::set_password(int idx, const char* password) {
    if (idx < 0 || idx >= n_) return false;
    UserEntry& e = u_[idx];
    if (!password || !*password) {
        e.has_password = false;
        e.hash = 0;
    } else {
        e.has_password = true;
        e.hash = hash_password(password);
    }
    return save();
}

bool Users::has_password(int idx) const {
    return (idx >= 0 && idx < n_) ? u_[idx].has_password : false;
}

bool Users::check_password(int idx, const char* pw) const {
    if (idx < 0 || idx >= n_) return false;
    if (!u_[idx].has_password) return true;
    return hash_password(pw ? pw : "") == u_[idx].hash;
}

Users users;

}  // namespace nova
