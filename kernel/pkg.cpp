/* 1.0: `apj`, the package manager.
 *
 * Everything here is deliberately small and honest: the "network" of a 1.0
 * machine is the /repo directory on its own disk (a real build would point
 * scan() at a downloaded index), packages are real ZIP archives written with
 * the STORE method, and the system updater is a directory overlay.
 */
/* manifest.txt is a fixed set of key=value lines */
#define NOVA_MF_MAX 8

#include "pkg.hpp"
#include "jafs.hpp"
#include "kstd.hpp"
#include "say.hpp"
#include "net.hpp"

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

/* /system/apj.cfg is optional: one `url=` line points apj at a mirror.
 * The default is QEMU/UTM user-mode networking, where the host is 10.0.2.2. */
void Pkg::load_config() {
    uint32_t size = 0;
    if (!jafs.mounted()) return;
    if (!jafs.read_file("/system/apj.cfg", g_zip, kBufMax - 1, &size)) return;
    g_zip[size] = 0;
    char* line = (char*)g_zip;
    while (*line) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        bool more = (*end == '\n');
        if (more) *end = 0;
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (p[0] == 'u' && p[1] == 'r' && p[2] == 'l' && p[3] == '=') {
            kstd::copy(base_, p + 4, sizeof(base_));
            int n = (int)kstd::strlen(base_);
            while (n > 0 && (base_[n - 1] == ' ' || base_[n - 1] == '/' || base_[n - 1] == '\r'))
                base_[--n] = 0;
        }
        if (!more) break;
        line = end + 1;
    }
}

/* Install-time fetch: /APJDO first (never cleaned behind the user's back),
 * then the mirror.  On success `out` holds the JAFS path of the archive. */
bool Pkg::download_file(const char* name, char* out, int outlen, char* msg, int errlen) {
    char cache[80];
    kstd::copy(cache, "/APJDO/", sizeof(cache));
    kstd::append_str(cache, name, sizeof(cache));
    if (jafs.find(cache) >= 0) {
        char line[96];
        kstd::copy(line, "apj: using cached ", sizeof(line));
        kstd::append_str(line, cache, sizeof(line));
        say(line);
        kstd::copy(out, cache, (size_t)outlen);
        return true;
    }

    load_config();
    char url[128];
    kstd::copy(url, base_, sizeof(url));
    kstd::append_str(url, "/app/", sizeof(url));
    kstd::append_str(url, name, sizeof(url));

    char err[40] = {};
    int got = net.http_get(url, g_zip, kBufMax, err, sizeof(err));
    if (got < 0) {
        kstd::copy(msg, "download failed: ", errlen);
        kstd::append_str(msg, err, errlen);
        return false;
    }
    if (!jafs.write_file(cache, g_zip, (uint32_t)got)) {
        kstd::copy(msg, "cannot write ", errlen);
        kstd::append_str(msg, cache, errlen);
        return false;
    }
    char line[96];
    kstd::copy(line, "apj: downloaded ", sizeof(line));
    kstd::append_str(line, name, sizeof(line));
    kstd::append_str(line, " -> /APJDO (", sizeof(line));
    char num[12];
    long v = (long)got;
    int k = 0;
    if (v == 0) num[k++] = '0';
    else {
        char tmp[12];
        int t = 0;
        while (v > 0 && t < 11) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) num[k++] = tmp[--t];
    }
    num[k] = 0;
    kstd::append_str(line, num, sizeof(line));
    kstd::append_str(line, " B)", sizeof(line));
    say(line);
    kstd::copy(out, cache, (size_t)outlen);
    return true;
}

/* `apj update`: pull app/app.txt (and jsu/jsu.txt, best effort) from the
 * mirror, keep copies in /APJDO, and rewrite /repo/index.txt so `apj list`,
 * `apj install` and `apj refresh-after-boot` all see the same table. */
bool Pkg::refresh(char* msg, int errlen) {
    load_config();
    if (!net.probe()) {
        kstd::copy(msg, net.status(), errlen);
        return false;
    }
    char url[128];
    kstd::copy(url, base_, sizeof(url));
    kstd::append_str(url, "/app/app.txt", sizeof(url));

    char err[40] = {};
    int got = net.http_get(url, g_zip, kBufMax - 1, err, sizeof(err));
    if (got <= 0) {
        kstd::copy(msg, "index download failed: ", errlen);
        kstd::append_str(msg, err, errlen);
        return false;
    }
    g_zip[got] = 0;

    bool wrote = jafs.write_file("/repo/index.txt", g_zip, (uint32_t)got);
    (void)jafs.write_file("/APJDO/app.txt", g_zip, (uint32_t)got);

    char jurl[128];
    kstd::copy(jurl, base_, sizeof(jurl));
    kstd::append_str(jurl, "/jsu/jsu.txt", sizeof(jurl));
    int js = net.http_get(jurl, g_zip, kBufMax - 1, err, sizeof(err));
    if (js > 0) {
        g_zip[js] = 0;
        (void)jafs.write_file("/APJDO/jsu.txt", g_zip, (uint32_t)js);
    }

    if (!wrote) {
        kstd::copy(msg, "cannot write /repo/index.txt", errlen);
        return false;
    }
    remote_ = true;
    scan("/repo");
    return n_ > 0;
}

/* `apj clean`: wipe /APJDO.  Nothing else ever touches this directory. */
int Pkg::clean(char* msg, int errlen) {
    JafsStat st[32];
    int n = 0, removed = 0;
    if (!jafs.list_dir("/APJDO", st, 32, &n) || n == 0) {
        kstd::copy(msg, "/APJDO is already empty", errlen);
        cache_n_ = 0;
        return 0;
    }
    for (int i = 0; i < n; ++i) {
        if (st[i].type != 1) continue;
        char path[96];
        kstd::copy(path, "/APJDO/", sizeof(path));
        kstd::append_str(path, st[i].name, sizeof(path));
        if (jafs.remove(path)) ++removed;
    }
    cache_n_ = 0;
    kstd::copy(msg, "", errlen);
    return removed;
}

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
            /* column 5 is the size; anything after it is the description */
            char* desc = nullptr;
            if (nf >= 5) {
                char* q = f[4];
                while (*q && *q != ' ' && *q != '\t') ++q;
                if (*q) {
                    *q = 0;
                    desc = q + 1;
                    while (*desc == ' ' || *desc == '\t') ++desc;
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
                if (desc && *desc) kstd::copy(e.desc, desc, sizeof(e.desc));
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
        /* name<TAB>version<TAB>kind<TAB>path<TAB>crc  (path/crc optional) */
        char* parts[5] = {p, nullptr, nullptr, nullptr, nullptr};
        int np = 1;
        for (; *p && np < 5; ++p) {
            if (*p == ' ' || *p == '\t' || *p == ':') {
                *p = 0;
                parts[np++] = p + 1;
            }
        }
        if (parts[0] && parts[0][0] && np >= 3) {
            Installed& in = inst_[n_installed_];
            kstd::fill_bytes(&in, 0, sizeof(in));
            kstd::copy(in.name, parts[0], sizeof(in.name));
            kstd::copy(in.version, parts[1], sizeof(in.version));
            kstd::copy(in.kind, parts[2], sizeof(in.kind));
            if (np >= 4) kstd::copy(in.path, parts[3], sizeof(in.path));
            if (np >= 5) kstd::copy(in.crc, parts[4], sizeof(in.crc));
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
                           const char* path, const char* crc, char* msg, int errlen) {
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
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].path, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].crc, sizeof(out));
        kstd::append_str(out, "\n", sizeof(out));
    }
    kstd::append_str(out, name, sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, version, sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, kind, sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, path ? path : "", sizeof(out));
    kstd::append_str(out, "\t", sizeof(out));
    kstd::append_str(out, crc ? crc : "", sizeof(out));
    kstd::append_str(out, "\n", sizeof(out));
    (void)replaced;
    if (!jafs.write_file("/system/app/installed.txt", (const uint8_t*)out,
                         (uint32_t)kstd::strlen(out))) {
        kstd::copy(msg, "cannot write installed.txt", errlen);
        return false;
    }
    return load_installed();
}

/* "0A1B2C3D" - the zip crc32 kept in the registry so `apj local` can say
 * whether the file on disk is still the one that was installed. */
static void crc_hex(uint32_t v, char* out) {
    static const char* d = "0123456789ABCDEF";
    for (int i = 0; i < 8; ++i) out[7 - i] = d[(v >> (i * 4)) & 0xF];
    out[8] = 0;
}

/* Reads manifest.txt out of `zip_path` and checks it really describes the
 * package the index promised.  A mismatched archive is refused instead of
 * being unpacked, which is the whole point of having a manifest. */
bool Pkg::check_manifest(const char* zip_path, const char* want_name,
                         const char* want_version, const char* want_kind,
                         char* msg, int errlen) {
    uint32_t size = 0;
    if (!jafs.read_file(zip_path, g_zip, kBufMax, &size)) {
        kstd::copy(msg, "cannot read archive", errlen);
        return false;
    }
    long eocd = find_eocd(g_zip, size);
    if (eocd < 0) { kstd::copy(msg, "not a zip archive", errlen); return false; }
    uint32_t cd_off = kstd::read_u32(g_zip + eocd + 16);
    uint32_t entries = u16(g_zip + eocd + 10);
    if (cd_off >= size) { kstd::copy(msg, "bad central directory", errlen); return false; }

    /* the manifest is small: copy it out and parse it as text */
    char text[400];
    int text_len = 0;
    uint32_t p = cd_off;
    for (uint32_t i = 0; i < entries; ++i) {
        if (p + 46 > size || kstd::read_u32(g_zip + p) != kZipCd) break;
        uint32_t method = u16(g_zip + p + 10);
        uint32_t comp = kstd::read_u32(g_zip + p + 20);
        uint32_t nlen = u16(g_zip + p + 28);
        uint32_t elen = u16(g_zip + p + 30);
        uint32_t clen = u16(g_zip + p + 32);
        uint32_t local = kstd::read_u32(g_zip + p + 42);
        char nm[32];
        int nb = (int)(nlen < 31 ? nlen : 31);
        for (int k = 0; k < nb; ++k) nm[k] = (char)g_zip[p + 46 + k];
        nm[nb] = 0;
        if (kstd::strcmp(nm, "manifest.txt") == 0) {
            if (method != 0 || local + 30 > size) { kstd::copy(msg, "bad manifest", errlen); return false; }
            uint32_t lnlen = u16(g_zip + local + 26);
            uint32_t lelen = u16(g_zip + local + 28);
            uint32_t data = local + 30 + lnlen + lelen;
            if (data + comp > size || comp >= sizeof(text)) { kstd::copy(msg, "bad manifest", errlen); return false; }
            kstd::copy_bytes(text, g_zip + data, comp);
            text_len = (int)comp;
            break;
        }
        p += 46 + nlen + elen + clen;
    }
    if (text_len == 0) { kstd::copy(msg, "archive has no manifest.txt", errlen); return false; }
    text[text_len] = 0;

    char got[NOVA_MF_MAX][32];
    char* val[NOVA_MF_MAX];
    int nf = 0;
    char* line = text;
    while (*line && nf < NOVA_MF_MAX) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        bool more = (*end == '\n');
        if (more) *end = 0;
        char* q = line;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q && *q != '#') {
            char* eq = q;
            while (*eq && *eq != '=') ++eq;
            if (*eq == '=') {
                *eq = 0;
                char* v = eq + 1;
                while (*v == ' ' || *v == '\t') ++v;
                int n = 0;
                while (q[n] && n < 31) { got[nf][n] = q[n]; ++n; }
                got[nf][n] = 0;
                val[nf] = v;
                ++nf;
            }
        }
        if (!more) break;
        line = end + 1;
    }

    auto mf = [&](const char* key) -> const char* {
        for (int i = 0; i < nf; ++i)
            if (kstd::strcmp(got[i], key) == 0) return val[i];
        return nullptr;
    };
    const char* mn = mf("name");
    const char* mv = mf("version");
    const char* mk = mf("kind");
    const char* me = mf("entry");
    if (!mn || !mv || !mk || !me) { kstd::copy(msg, "manifest is missing name/version/kind/entry", errlen); return false; }
    if (kstd::strcmp(mn, want_name) != 0) { kstd::copy(msg, "manifest name does not match the index", errlen); return false; }
    if (kstd::strcmp(mk, want_kind) != 0) { kstd::copy(msg, "manifest kind does not match the index", errlen); return false; }
    /* v1.0 and 1.0 are the same version */
    const char* a = mv; if (*a == 'v' || *a == 'V') ++a;
    const char* b = want_version; if (*b == 'v' || *b == 'V') ++b;
    if (kstd::strcmp(a, b) != 0) { kstd::copy(msg, "manifest version does not match the index", errlen); return false; }
    if (!(kstd::strcmp(mk, "sh") == 0 || kstd::strcmp(mk, "graphical") == 0)) {
        kstd::copy(msg, "manifest kind must be sh or graphical", errlen);
        return false;
    }
    int el = (int)kstd::strlen(me);
    if (el < 5 || !(me[el - 4] == '.' &&
                    (me[el - 3] | 32) == 'j' && (me[el - 2] | 32) == 'a' && (me[el - 1] | 32) == 'j')) {
        kstd::copy(msg, "manifest entry must be a .JAJ file", errlen);
        return false;
    }
    return true;
}

bool Pkg::remove(const char* name, char* msg, int errlen) {
    load_installed();
    int idx = -1;
    for (int i = 0; i < n_installed_; ++i)
        if (kstd::strcmp(inst_[i].name, name) == 0) { idx = i; break; }
    if (idx < 0) {
        kstd::copy(msg, "not installed: ", errlen);
        kstd::append_str(msg, name, errlen);
        return false;
    }
    /* the file may already be gone; the registry is what matters */
    if (inst_[idx].path[0]) jafs.remove(inst_[idx].path);

    char out[512];
    kstd::copy(out, "", sizeof(out));
    for (int i = 0; i < n_installed_; ++i) {
        if (i == idx) continue;
        kstd::append_str(out, inst_[i].name, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].version, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].kind, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].path, sizeof(out));
        kstd::append_str(out, "\t", sizeof(out));
        kstd::append_str(out, inst_[i].crc, sizeof(out));
        kstd::append_str(out, "\n", sizeof(out));
    }
    if (!jafs.write_file("/system/app/installed.txt", (const uint8_t*)out,
                         (uint32_t)kstd::strlen(out))) {
        kstd::copy(msg, "cannot write installed.txt", errlen);
        return false;
    }
    load_installed();
    return true;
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
            kstd::copy(last_entry_, base, sizeof(last_entry_));
            last_crc_ = kstd::read_u32(g_zip + p + 16);   /* crc32 from the directory */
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
    /* Payload lands in the live app tree (/app/<kind> - empty on a fresh
     * install) and the install is registered in /system/app/installed.txt. */
    char target[40];
    kstd::copy(target, "/app/", sizeof(target));
    kstd::append_str(target, e.kind, sizeof(target));
    if (jafs.find("/app") < 0) jafs.mkdir("/app");
    if (jafs.find(target) < 0 && !jafs.mkdir(target)) {
        kstd::copy(msg, "cannot create ", errlen);
        kstd::append_str(msg, target, errlen);
        return false;
    }

    char zpath[80];
    kstd::copy(zpath, repo_, sizeof(zpath));
    if (zpath[kstd::strlen(zpath) - 1] != '/') kstd::append_str(zpath, "/", sizeof(zpath));
    kstd::append_str(zpath, e.file, sizeof(zpath));

    /* not in the bundled mirror? pull it over the network into /APJDO */
    if (jafs.find(zpath) < 0) {
        if (!download_file(e.file, zpath, sizeof(zpath), msg, errlen)) return false;
    }

    char mentry[40] = {};
    if (!check_manifest(zpath, e.name, e.version, e.kind, msg, errlen)) return false;

    last_entry_[0] = 0;
    last_crc_ = 0;
    int files = 0;
    if (!extract(zpath, target, e.version, msg, errlen, &files)) return false;
    if (files == 0) { kstd::copy(msg, "package contains no program file", errlen); return false; }

    if (!last_entry_[0]) kstd::copy(last_entry_, mentry, sizeof(last_entry_));
    char path[56];
    kstd::copy(path, target, sizeof(path));
    kstd::append_str(path, "/", sizeof(path));
    kstd::append_str(path, last_entry_, sizeof(path));
    char crc[10];
    crc_hex(last_crc_, crc);

    if (!register_install(e.name, e.version, e.kind, path, crc, msg, errlen)) return false;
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

    /* 1. /APJDO cache  2. the bundled /upd folder  3. the jsu/ mirror */
    char path[96];
    kstd::copy(path, "/APJDO/", sizeof(path));
    kstd::append_str(path, want, sizeof(path));
    if (jafs.find(path) < 0) {
        JafsStat st[24];
        int n = 0;
        const char* found = nullptr;
        if (jafs.list_dir("/upd", st, 24, &n) && n > 0) {
            for (int i = 0; i < n; ++i) {
                char up[64];
                kstd::copy(up, st[i].name, sizeof(up));
                upper(up);
                if (kstd::strcmp(up, want) == 0) { found = st[i].name; break; }
            }
        }
        if (found) {
            kstd::copy(path, "/upd/", sizeof(path));
            kstd::append_str(path, found, sizeof(path));
        } else {
            /* not on disk: fetch <base>/jsu/<file> */
            load_config();
            if (!net.probe()) { kstd::copy(msg, net.status(), errlen); return false; }
            char url[128];
            kstd::copy(url, base_, sizeof(url));
            kstd::append_str(url, "/jsu/", sizeof(url));
            kstd::append_str(url, want, sizeof(url));
            char err[40] = {};
            int got = net.http_get(url, g_zip, kBufMax, err, sizeof(err));
            if (got <= 0) {
                kstd::copy(msg, "download failed: ", errlen);
                kstd::append_str(msg, err, errlen);
                return false;
            }
            if (!jafs.write_file(path, g_zip, (uint32_t)got)) {
                kstd::copy(msg, "cannot write /APJDO", errlen);
                return false;
            }
            char line[96];
            kstd::copy(line, "apj: downloaded ", sizeof(line));
            kstd::append_str(line, want, sizeof(line));
            kstd::append_str(line, " -> /APJDO", sizeof(line));
            say(line);
        }
    }

    /* the overlay writes straight over /system */
    int files = 0;
    if (!extract(path, "/system", nullptr, msg, errlen, &files)) return false;
    if (files == 0) { kstd::copy(msg, "update archive is empty", errlen); return false; }
    return true;
}

}  // namespace nova
