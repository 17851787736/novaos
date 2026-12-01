#pragma once
#include <stdint.h>

namespace nova {

/* 1.0 package manager, `apj`.
 *
 * A package is a plain ZIP archive with STORE (no compression) entries, named
 * `<name>-<version>.jaj.zip`.  Inside there is a `manifest.txt`:
 *
 *     name=calc
 *     version=v1.1
 *     kind=sh            (or `graphical`)
 *     entry=CALC.JAJ
 *
 * and the program itself.  Installing writes every entry into
 * /system/app/<kind>/ and registers the package in /system/app/installed.txt.
 *
 * The repository is a directory on JAFS (/repo) with `index.txt` listing
 *
 *     name version kind file
 *
 * one package per line.  `apj update` re-reads that index (in a networked
 * build it is the step that would download a fresh one).
 *
 * System updates are whole-system overlays: `apj updsys v1.1` opens
 * /upd/JAVAOS1.1.UPD.ZIP and copies every entry over /system/, which is exactly
 * the "unpack the zip and cover the system directory" behaviour asked for. */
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

    /* System update overlay: /upd/JAVAOS<ver>.UPD.ZIP -> /system/* */
    bool updsys(const char* version, char* msg, int errlen);

    /* 1.0 networking: pull /app/app.txt + /jsu/jsu.txt from the mirror named
     * in /system/apj.cfg (default http://10.0.2.2:8000), keep a copy in
     * /APJDO and refresh /repo/index.txt.  False when there is no NIC. */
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

    const char* last_error() const { return err_; }

private:
    struct Installed {
        char name[20];
        char version[10];
        char kind[12];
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

    void load_config();
    bool download_file(const char* name, char* out, int outlen, char* msg, int errlen);

    bool register_install(const char* name, const char* version, const char* kind,
                          char* msg, int errlen);
    bool extract(const char* zip_path, const char* target_dir, const char* ver_filter,
                 char* msg, int errlen, int* out_files);
};

extern Pkg pkg;

}  // namespace nova
