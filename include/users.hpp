#pragma once
#include <stdint.h>

namespace nova {

/* 1.0 account model: three levels, exactly as the spec asks - an administrator
 * that may use apj, an ordinary user, and a guest.  The table lives in
 * /system/users.txt so it survives a reboot; passwords are stored as a 32-bit
 * FNV-1a digest, never in clear text.  A user with no password is allowed:
 * that is the "skip the password" branch of `usr add`. */
enum UserLevel : uint8_t { kAdmin = 0, kUser = 1, kGuest = 2 };

struct UserEntry {
    char name[24];
    uint8_t level;
    uint32_t hash;
    bool has_password;
};

class Users {
public:
    static const char* kPath;
    static const int kMaxUsers = 8;

    /* Reads /system/users.txt; if it is missing or broken the built-in
     * accounts (admin, guest) are installed and written back. */
    bool load();
    bool save();

    int count() const { return n_; }
    const UserEntry* at(int i) const { return (i >= 0 && i < n_) ? &u_[i] : nullptr; }
    int find(const char* name) const;

    /* Creates an account.  `password` may be null or empty for "no password".
     * Returns false with `err` set in English. */
    bool add(const char* name, uint8_t level, const char* password, char* err, int errlen);
    bool set_password(int idx, const char* password);

    bool check_password(int idx, const char* pw) const;
    bool has_password(int idx) const;

    int current() const { return cur_; }
    const UserEntry& me() const { return u_[cur_]; }
    bool login(int idx) { if (idx < 0 || idx >= n_) return false; cur_ = idx; return true; }
    bool is_admin() const { return u_[cur_].level == kAdmin; }

    static const char* level_name(uint8_t level);
    static uint32_t hash_password(const char* pw);

private:
    UserEntry u_[kMaxUsers];
    int n_ = 0;
    int cur_ = 0;
    int dirty_ = 0;
};

extern Users users;

}  // namespace nova
