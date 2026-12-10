#pragma once
#include <stdint.h>

namespace nova {

/* 1.1: what happens when a file is opened from the desktop file manager (or
 * with `open` in the shell).  The table is a plain text file on the disk,
 * /system/assoc.txt, one `ext handler` pair per line, so it can be edited by
 * hand like any other config. */
enum AssocHandler {
    kAssocViewer = 0,   /* the text viewer window */
    kAssocExec,         /* the kernel loads the image and runs it (.jaj) */
    kAssocShell,        /* the shell reads the script line by line (.jsh) */
    kAssocSound,        /* the sound layer plays the file (.wav / .mp3) */
    kAssocHandlerCount
};

class AssocTable {
public:
    static const int kMax = 24;
    static const int kExtLen = 8;

    /* Always ends up usable: a missing or damaged file leaves the built-in
     * defaults in place and `from_file_` stays false, so callers can say so. */
    bool load();
    bool save() const;                      /* rewrite /system/assoc.txt */
    bool set(const char* ext, int handler); /* change one row, then save */

    int handler_for(const char* name) const;   /* by the file's extension */
    static int handler_by_name(const char* word);   /* "viewer"/"exec"/"shell" */
    static const char* handler_name(int h);

    int count() const { return n_; }
    const char* ext_at(int i) const { return (i >= 0 && i < n_) ? e_[i].ext : ""; }
    int handler_at(int i) const { return (i >= 0 && i < n_) ? e_[i].handler : kAssocViewer; }
    bool from_file() const { return from_file_; }
    const char* path() const { return "/system/assoc.txt"; }

private:
    struct Entry { char ext[kExtLen]; uint8_t handler; };
    void defaults();
    int find(const char* ext) const;

    Entry e_[kMax];
    int n_ = 0;
    bool from_file_ = false;
};

extern AssocTable assoc;

/* Plays a .wav / .mp3 through the SB16 driver, reading it from JAFS. */
bool assoc_play(const char* path);

/* Points the .jaj runtime at another character sink (the desktop terminal
 * uses it), or back at the text console when `putc` is null. */
void jaj_set_output(void (*putc)(char), void (*clear)());

}  // namespace nova