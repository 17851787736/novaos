/* 1.0: `apj`, the package manager.
 *
 * Everything here is deliberately small and honest: the "network" of a 1.0
 * machine is the /repo directory on its own disk (a real build would point
 * scan() at a downloaded index), packages are real ZIP archives written with
 * the STORE method, and the system updater is a directory overlay.
 */
#include "pkg.hpp"
#include "jafs.hpp"
#include "kstd.hpp"
#include "say.hpp"

namespace nova {

namespace {
const int kBufMax = 24 * 1024;
uint8_t g_zip[kBufMax];

const uint32_t kZipEocd = 0x06054b50;
const uint32_t kZipCd = 0x02014b50;
const uint32_t kZipLocal = 0x04034b50;

uint32_t u16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

/* last path component of a zip entry, and whether it is a directory */
const char* base_name(const char* path, int* is_dir) {
    const char* b = path;
    for (const char* p = path; *p; ++p)
        if (*p == '/' || *p == '\\') b = p + 1;
    int n = (int)kstd::strlen(path);
    *is_dir = (n > 0 && (path[n - 1] == '/' || path[n - 1] == '\\')) || !*b;
    return b;
}

bool ci_equal(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return *a == *b;
}

void upper(char* s) {
    for (; *s; ++s)
        if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 32);
}

/* Finds the end-of-central-directory record; returns its offset or -1. */
long find_eocd(const uint8_t* buf, uint32_t size) {
    if (size < 22) return -1;
    long lowest = (long)size - 22 - 65535;
    if (lowest < 0) lowest = 0;
    for (long i = (long)size - 22; i >= lowest; --i) {
        if (kstd::read_u32(buf + i) == kZipEocd) return i;
    }
    return -1;
}
}  // namespace

Pkg pkg;

bool Pkg::scan(const char* repo) {
    n_ = 0;
    lines_ = 0;
    kstd::copy(repo_, repo ? repo : "/repo", sizeof(repo_));
    char path[64];
    kstd::copy(path, repo_, sizeof(path));
    kstd::append_str(path, "/index.txt", sizeof(path));

    uint32_t size = 0;
    if (!jafs.mounted() || !jafs.read_file(path, g_zip, kBufMax - 1, &size)) {
        kstd::copy(err_, "no package index at ", sizeof(err_));
        kstd::append_str(err_, path, sizeof(err_));
        return false;
    }
    g_zip[size] = 0;
    char* line = (char*)g_zip;
    while (*line && n_ < kMaxPkg) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        bool more = (*end == '\n');
        if (more) *end = 0;
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p && *p != '#') {
            char* f[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
            int nf = 0;
            f[nf++] = p;
            for (; *p && nf < 5; ++p) {
                if (*p == ' ' || *p == '\t') {
                    *p = 0;
                    while (p[1] == ' ' || p[1] == '\t') ++p;
                    f[nf++] = p + 1;
                }
            }
            if (nf >= 4) {
                Entry& e = e_[n_];
                kstd::fill_bytes(&e, 0, sizeof(e));
                kstd::copy(e.name, f[0], sizeof(e.name));
                kstd::copy(e.version, f[1], sizeof(e.version));
                kstd::copy(e.kind, f[2], sizeof(e.kind));
                kstd::copy(e.file, f[3], sizeof(e.file));
                e.size = nf >= 5 ? kstd::parse_u32(f[4]) : 0;
                ++n_;
                lines_ += nf >= 5 ? 2 : 1;
            }
        }
        if (!more) break;
        line = end + 1;
    }
    load_installed();
    return n_ > 0;
}

int Pkg::find(const char* name) const {
    for (int i = 0; i < n_; ++i)
        if (kstd::strcmp(e_[i].name, name) == 0) return i;
    return -1;
}

bool Pkg::load_installed() {
    n_installed_ = 0;
    for (int i = 0; i < n_; ++i) e_[i].installed = false;
    uint32_t size = 0;
    if (!jafs.mounted() || !jafs.read_file("/system/app/installed.txt", g_zip, kBufMax - 1, &size))
        return true;
    g_zip[size] = 0;
    char* line = (char*)g_zip;
    while (*line && n_installed_ < kMaxPkg) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        bool more = (*end == '\n');
        if (more) *end = 0;
        char* p = line;
        /* name<TAB>version<TAB>kind */
        char* parts[3] = {p, nullptr, nullptr};
        int np = 1;
        for (; *p && np < 3; ++p) {
            if (*p == ' ' || *p == '\t' || *p == ':') {
                *p = 0;
                parts[np++] = p + 1;
            }
        }
        if (parts[0] && parts[0][0] && np == 3) {
            Installed& in = inst_[n_installed_];
            kstd::copy(in.name, parts[0], sizeof(in.name));
            kstd::copy(in.version, parts[1], sizeof(in.version));
            kstd::copy(in.kind, parts[2], sizeof(in.kind));
            ++n_installed_;
            for (int i = 0; i < n_; ++i)
                if (kstd::strcmp(e_[i].name, parts[0]) == 0 &&
                    kstd::strcmp(e_[i].version, parts[1]) == 0)
                    e_[i].installed = true;
        }
        if (!more) break;
        line = end + 1;
    }
    return true;
}

bool Pkg::register_install(const char* name, const char* version, const char* kind,
                           char* msg, int errlen) {
    /* rewrite the table: one line per installed package, newest wins */
    char out[512];
    kstd::copy(out, "", sizeof(out));
    bool replaced = false;
    for (int i = 0; i < n_installed_; ++i) {
        if (kstd::strcmp(inst_[i].name, name) == 0) {
            replaced = true;
            continue;
        }
        kstd::append_str(out, inst_[i].name, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].version, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].kind, sizeof(out));
        kstd::append_str(out, "\n", sizeof(out));
    }
    kstd::append_str(out, name, sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, version, sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, kind, sizeof(out));
    kstd::append_str(out, "\n", sizeof(out));
    (void)replaced;
    if (!jafs.write_file("/system/app/installed.txt", (const uint8_t*)out,
                         (uint32_t)kstd::strlen(out))) {
        kstd::copy(msg, "cannot write installed.txt", errlen);
        return false;
    }
    return load_installed();
}

bool Pkg::extract(const char* zip_path, const char* target_dir, const char* ver_filter,
                  char* msg, int errlen, int* out_files) {
    uint32_t size = 0;
    if (!jafs.read_file(zip_path, g_zip, kBufMax, &size)) {
        kstd::copy(msg, "cannot read ", errlen);
        kstd::append_str(msg, zip_path, errlen);
        return false;
    }
    long eocd = find_eocd(g_zip, size);
    if (eocd < 0) { kstd::copy(msg, "not a zip archive", errlen); return false; }
    uint32_t cd_off = kstd::read_u32(g_zip + eocd + 16);
    uint32_t entries = u16(g_zip + eocd + 10);
    if (cd_off >= size) { kstd::copy(msg, "bad central directory", errlen); return false; }

    int files = 0;
    uint32_t p = cd_off;
    for (uint32_t i = 0; i < entries; ++i) {
        if (p + 46 > size || kstd::read_u32(g_zip + p) != kZipCd) {
            kstd::copy(msg, "bad central directory entry", errlen);
            return false;
        }
        uint32_t method = u16(g_zip + p + 10);
        uint32_t comp = kstd::read_u32(g_zip + p + 20);
        uint32_t uncomp = kstd::read_u32(g_zip + p + 24);
        uint32_t nlen = u16(g_zip + p + 28);
        uint32_t elen = u16(g_zip + p + 30);
        uint32_t clen = u16(g_zip + p + 32);
        uint32_t local = kstd::read_u32(g_zip + p + 42);
        if (p + 46 + nlen > size) { kstd::copy(msg, "truncated archive", errlen); return false; }
        /* the zip name field is not NUL-terminated: take nlen bytes */
        char nm[64];
        int nb = (int)(nlen < 63 ? nlen : 63);
        for (int k = 0; k < nb; ++k) nm[k] = (char)g_zip[p + 46 + k];
        nm[nb] = 0;

        int is_dir = 0;
        const char* base = base_name(nm, &is_dir);
        if (!is_dir && base[0]) {
            if (method != 0) {
                /* only STORE is supported: our packages are built that way */
                kstd::copy(msg, "unsupported compression (store only)", errlen);
                return false;
            }
            if (local + 30 > size || kstd::read_u32(g_zip + local) != kZipLocal) {
                kstd::copy(msg, "bad local header", errlen);
                return false;
            }
            uint32_t lnlen = u16(g_zip + local + 26);
            uint32_t lelen = u16(g_zip + local + 28);
            uint32_t data = local + 30 + lnlen + lelen;
            if (data + comp > size || comp != uncomp) {
                kstd::copy(msg, "entry data out of range", errlen);
                return false;
            }
            if (kstd::strcmp(base, "manifest.txt") == 0) {
                p += 46 + nlen + elen + clen;
                continue;                      /* metadata, not a payload file */
            }
            char dest[80];
            kstd::copy(dest, target_dir, sizeof(dest));
            if (dest[kstd::strlen(dest) - 1] != '/') kstd::append_str(dest, "/", sizeof(dest));
            kstd::append_str(dest, base, sizeof(dest));
            if (kstd::strlen(dest) > 60) { kstd::copy(msg, "path too long", errlen); return false; }
            if (!jafs.write_file(dest, g_zip + data, comp)) {
                kstd::copy(msg, "cannot write ", errlen);
                kstd::append_str(msg, dest, errlen);
                return false;
            }
            ++files;
        }
        p += 46 + nlen + elen + clen;
    }
    if (out_files) *out_files = files;
    (void)ver_filter;
    return true;
}

bool Pkg::install(const char* name, const char* version, char* msg, int errlen) {
    int idx = find(name);
    if (idx < 0) {
        /* the index may not be loaded yet, or the name is simply unknown */
        if (n_ == 0) scan(repo_);
        idx = find(name);
        if (idx < 0) {
            kstd::copy(msg, "no such app: ", errlen);
            kstd::append_str(msg, name, errlen);
            return false;
        }
    }

    /* pick the entry: requested version, or the newest one on offer */
    int pick = -1;
    char want[10];
    kstd::copy(want, version ? version : "", sizeof(want));
    if (want[0] == 'v' || want[0] == 'V') {
        for (char* p = want; *p; ++p) if (*p == 'V') *p = 'v';
    } else if (want[0]) {
        /* caller passed "1.1" */
        char tmp[10];
        tmp[0] = 'v';
        kstd::copy(tmp + 1, want, sizeof(tmp) - 1);
        kstd::copy(want, tmp, sizeof(want));
    }
    for (int i = 0; i < n_; ++i) {
        if (kstd::strcmp(e_[i].name, name) != 0) continue;
        if (want[0]) {
            if (kstd::strcmp(e_[i].version, want) == 0) pick = i;
        } else {
            if (pick < 0) { pick = i; continue; }
            if (kstd::strcmp(e_[i].version, e_[pick].version) > 0) pick = i;
        }
    }
    if (pick < 0) {
        if (want[0]) {
            kstd::copy(msg, "no such version: ", errlen);
            kstd::append_str(msg, want, errlen);
        } else {
            kstd::copy(msg, "no such app: ", errlen);
            kstd::append_str(msg, name, errlen);
        }
        return false;
    }

    const Entry& e = e_[pick];
    char target[40];
    kstd::copy(target, "/system/app/", sizeof(target));
    kstd::append_str(target, e.kind, sizeof(target));
    if (jafs.find(target) < 0) jafs.mkdir(target);

    char zpath[80];
    kstd::copy(zpath, repo_, sizeof(zpath));
    if (zpath[kstd::strlen(zpath) - 1] != '/') kstd::append_str(zpath, "/", sizeof(zpath));
    kstd::append_str(zpath, e.file, sizeof(zpath));

    int files = 0;
    if (!extract(zpath, target, e.version, msg, errlen, &files)) return false;

    if (!register_install(e.name, e.version, e.kind, msg, errlen)) return false;
    load_installed();
    return true;
}

bool Pkg::updsys(const char* version, char* msg, int errlen) {
    char v[10];
    kstd::copy(v, version ? version : "", sizeof(v));
    if (v[0] == 'v' || v[0] == 'V') kstd::copy(v, v + 1, sizeof(v));
    if (!v[0]) { kstd::copy(msg, "usage: apj updsys v<version>", errlen); return false; }

    /* look for JAVAOS<ver>.UPD.ZIP in /upd, case-insensitive */
    char want[32];
    kstd::copy(want, "JAVAOS", sizeof(want));
    kstd::append_str(want, v, sizeof(want));
    kstd::append_str(want, ".UPD.ZIP", sizeof(want));

    JafsStat st[24];
    int n = 0;
    if (!jafs.list_dir("/upd", st, 24, &n) || n == 0) {
        kstd::copy(msg, "no update found for v", errlen);
        kstd::append_str(msg, v, errlen);
        return false;
    }
    const char* found = nullptr;
    for (int i = 0; i < n; ++i) {
        char up[64];
        kstd::copy(up, st[i].name, sizeof(up));
        upper(up);
        if (kstd::strcmp(up, want) == 0) { found = st[i].name; break; }
    }
    if (!found) {
        kstd::copy(msg, "no update found for v", errlen);
        kstd::append_str(msg, v, errlen);
        return false;
    }

    char path[64];
    kstd::copy(path, "/upd/", sizeof(path));
    kstd::append_str(path, found, sizeof(path));

    /* the overlay writes straight over /system */
    int files = 0;
    if (!extract(path, "/system", nullptr, msg, errlen, &files)) return false;
    if (files == 0) { kstd::copy(msg, "update archive is empty", errlen); return false; }
    return true;
}

}  // namespace nova
