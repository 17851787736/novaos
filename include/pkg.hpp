#pragma once
#include <stdint.h>

namespace nova {

/* apj - the NovaOS package manager.
 *
 * A package is a plain ZIP archive with STORE (no compression) entries, named
 * `<name>-<version>.jaj.zip`.  Inside there is a `manifest.txt`:
 *
 *     name=calc
 *     version=v1.1
 *     kind=sh            (or `graphical`)
 *     entry=CALC.JAJ
 *     desc=four-function calculator      (optional, shown by `apj info`)
 *     minver=1.0                          (optional, refused on older systems)
 *
 * and the program itself.  Installing writes every entry into /app/<kind>/ and
 * appends a row to /system/app/installed.txt:
 *
 *     name <TAB> version <TAB> kind <TAB> path <TAB> crc32
 *
 * which is what `apj installed`, `apj local` and `apj remove` work from - the
 * registry is the single source of truth for "what is on this machine".
 *
 * The repository is a directory (/repo, or the website mirror pulled into
 * /APJDO) with `index.txt` listing one package per line:
 *
 *     name version kind file size [description...]
 *
 * `apj update` re-reads that index, downloading it first when there is a NIC.
 *
 * System updates are whole-system overlays: `apj updsys v1.1` opens
 * /upd/JAVAOS1.1.UPD.ZIP and copies every entry over /system/, which is the
 * "unpack the zip and cover the system directory" behaviour asked for. */
class Pkg {
public:
    static const int kMaxPkg = 16;
    static const int kMaxZip = 24 * 1024;      /* package payload budget */

    struct Entry {
        char name[20];
        char version[10];
        char kind[12];
        char file[40];
        uint32_t size;
        bool installed;
        char desc[48];
    };

    bool scan(const char* repo = "/repo");
    int count() const { return n_; }
    const Entry* at(int i) const { return (i >= 0 && i < n_) ? &e_[i] : nullptr; }
    int find(const char* name) const;
    const char* repo() const { return repo_; }
    int index_lines() const { return lines_; }

    /* Install `name`, either the newest version or the one given ("v1.0" or
     * "1.0").  Prints progress through say(); fills `msg` with an English
     * error when it fails. */
    bool install(const char* name, const char* version, char* msg, int errlen);

    /* Remove an installed package: delete its files from /app/<kind>/ and drop
     * its row from installed.txt. */
    bool remove(const char* name, char* msg, int errlen);

    /* System update overlay: /upd/JAVAOS<ver>.UPD.ZIP -> /system/* */
    bool updsys(const char* version, char* msg, int errlen);

    /* Networking: pull <base>/app/app.txt + <base>/jsu/jsu.txt into /APJDO and
     * refresh /repo/index.txt.  False when there is no NIC. */
    bool refresh(char* msg, int errlen);

    /* Empties /APJDO (the download cache); never called automatically. */
    int clean(char* msg, int errlen);
    int cache_files() const { return cache_n_; }
    const char* base_url() const { return base_; }
    bool remote() const { return remote_; }

    /* Reads /system/app/installed.txt into the entry table (installed flags). */
    bool load_installed();
    int installed_count() const { return n_installed_; }
    const char* installed_name(int i) const { return i >= 0 && i < n_installed_ ? inst_[i].name : ""; }
    const char* installed_version(int i) const { return i >= 0 && i < n_installed_ ? inst_[i].version : ""; }
    const char* installed_kind(int i) const { return i >= 0 && i < n_installed_ ? inst_[i].kind : ""; }
    const char* installed_path(int i) const { return i >= 0 && i < n_installed_ ? inst_[i].path : ""; }
    const char* installed_crc(int i) const { return i >= 0 && i < n_installed_ ? inst_[i].crc : ""; }

    const char* last_error() const { return err_; }

private:
    struct Installed {
        char name[20];
        char version[10];
        char kind[12];
        char path[56];
        char crc[10];
    };

    Entry e_[kMaxPkg];
    int n_ = 0;
    int lines_ = 0;
    char repo_[40] = "/repo";
    char err_[48] = {};
    Installed inst_[kMaxPkg];
    int n_installed_ = 0;
    char base_[80] = "http://10.0.2.2:8000";
    int cache_n_ = 0;
    bool remote_ = false;
    uint32_t last_crc_ = 0;
    char last_entry_[40] = {};

    void load_config();
    bool download_file(const char* name, char* out, int outlen, char* msg, int errlen);

    bool register_install(const char* name, const char* version, const char* kind,
                          const char* path, const char* crc, char* msg, int errlen);
    bool extract(const char* zip_path, const char* target_dir, const char* ver_filter,
                 char* msg, int errlen, int* out_files);
    bool check_manifest(const char* zip_path, const char* want_name,
                        const char* want_version, const char* want_kind,
                        char* msg, int errlen);
};

extern Pkg pkg;

}  // namespace nova
