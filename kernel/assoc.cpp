#include "assoc.hpp"
#include "idt.hpp"
#include "jafs.hpp"
#include "kstd.hpp"
#include "mp3.hpp"
#include "say.hpp"
#include "sound.hpp"
#include "wav.hpp"

namespace nova {

AssocTable assoc;

namespace {
uint8_t g_buf[1024];

char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

void lower_copy(char* dst, const char* src, int cap) {
    int i = 0;
    for (; src[i] && i < cap - 1; ++i) dst[i] = lower(src[i]);
    dst[i] = 0;
}

/* "PROGRAM.JAJ" -> "jaj"; "" when the name has no dot at all */
int ext_of(const char* name, char* out, int cap) {
    int dot = -1;
    for (int i = 0; name[i]; ++i) if (name[i] == '.') dot = i;
    if (dot < 0) { out[0] = 0; return 0; }
    int k = 0;
    for (int i = dot + 1; name[i] && k < cap - 1; ++i) out[k++] = lower(name[i]);
    out[k] = 0;
    return k;
}

int append_num(char* dst, int v, size_t cap) {
    char rev[12];
    int rn = 0;
    if (v <= 0) { rev[rn++] = '0'; }
    while (v > 0 && rn < 11) { rev[rn++] = (char)('0' + v % 10); v /= 10; }
    char num[12];
    int k = 0;
    while (rn > 0) num[k++] = rev[--rn];
    num[k] = 0;
    kstd::append_str(dst, num, cap);
    return k;
}
}  // namespace

void AssocTable::defaults() {
    n_ = 0;
    struct Row { const char* ext; uint8_t h; };
    /* text first, so anything unknown still opens in the viewer */
    const Row rows[] = {
        {"txt", kAssocViewer}, {"md", kAssocViewer},  {"log", kAssocViewer},
        {"cfg", kAssocViewer}, {"ini", kAssocViewer}, {"msg", kAssocViewer},
        {"bat", kAssocViewer}, {"csv", kAssocViewer},
        {"jaj", kAssocExec},   {"jsh", kAssocShell},
        {"wav", kAssocSound},  {"mp3", kAssocSound},
    };
    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        kstd::copy(e_[n_].ext, rows[i].ext, kExtLen);
        e_[n_].handler = rows[i].h;
        ++n_;
    }
}

int AssocTable::find(const char* ext) const {
    for (int i = 0; i < n_; ++i)
        if (kstd::strcmp(e_[i].ext, ext) == 0) return i;
    return -1;
}

int AssocTable::handler_by_name(const char* word) {
    if (kstd::strcmp(word, "viewer") == 0 || kstd::strcmp(word, "text") == 0) return kAssocViewer;
    if (kstd::strcmp(word, "exec") == 0 || kstd::strcmp(word, "run") == 0) return kAssocExec;
    if (kstd::strcmp(word, "shell") == 0 || kstd::strcmp(word, "sh") == 0) return kAssocShell;
    if (kstd::strcmp(word, "sound") == 0 || kstd::strcmp(word, "play") == 0) return kAssocSound;
    return -1;
}

const char* AssocTable::handler_name(int h) {
    switch (h) {
    case kAssocExec:  return "exec";
    case kAssocShell: return "shell";
    case kAssocSound: return "sound";
    default:          return "viewer";
    }
}

bool AssocTable::load() {
    defaults();
    from_file_ = false;
    if (!jafs.mounted()) return false;

    uint32_t size = 0;
    if (!jafs.read_file(path(), g_buf, sizeof(g_buf) - 1, &size)) return false;
    g_buf[size] = 0;

    int parsed = 0;
    char* line = (char*)g_buf;
    while (*line) {
        char* end = line;
        while (*end && *end != '\n' && *end != '\r') ++end;
        char more = *end;
        *end = 0;

        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p && *p != '#') {
            char* ext = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '=') ++p;
            if (*p) { *p = 0; ++p; }
            while (*p == ' ' || *p == '\t' || *p == '=') ++p;
            char* word = p;
            while (*p && *p != ' ' && *p != '\t') ++p;
            *p = 0;
            if (ext[0] == '.') ++ext;              /* accept ".txt" too */
            int h = handler_by_name(word);
            if (ext[0] && h >= 0 && n_ < kMax) {
                char low[kExtLen];
                lower_copy(low, ext, kExtLen);
                int at = find(low);
                if (at < 0) at = n_++;
                kstd::copy(e_[at].ext, low, kExtLen);
                e_[at].handler = (uint8_t)h;
                ++parsed;
            }
        }
        if (!more) break;
        line = end + 1;
        if (more == '\r' && *line == '\n') ++line;
    }
    from_file_ = parsed > 0;
    return from_file_;
}

bool AssocTable::save() const {
    if (!jafs.mounted()) return false;
    char out[512];
    kstd::copy(out, "# NovaOS file associations: <ext> <handler>\n", sizeof(out));
    kstd::append_str(out, "# handlers: viewer (text window), exec (kernel runs it), shell (script)\n",
                     sizeof(out));
    for (int i = 0; i < n_; ++i) {
        if (kstd::strlen(out) > sizeof(out) - 24) break;
        kstd::append_str(out, e_[i].ext, sizeof(out));
        kstd::append_str(out, " ", sizeof(out));
        kstd::append_str(out, handler_name(e_[i].handler), sizeof(out));
        kstd::append_str(out, "\n", sizeof(out));
    }
    return jafs.write_file(path(), (const uint8_t*)out, (uint32_t)kstd::strlen(out),
                           (uint32_t)uptime_ticks());
}

bool AssocTable::set(const char* ext, int handler) {
    if (!ext || !ext[0] || handler < 0 || handler >= kAssocHandlerCount) return false;
    if (ext[0] == '.') ++ext;
    char low[kExtLen];
    lower_copy(low, ext, kExtLen);
    int at = find(low);
    if (at < 0) {
        if (n_ >= kMax) return false;
        at = n_++;
        kstd::copy(e_[at].ext, low, kExtLen);
    }
    e_[at].handler = (uint8_t)handler;
    return save();
}

/* The sound handler: reads the file from JAFS (the old `wav` / `mp3` console
 * commands still go through FAT12) and plays it.  Failures are reported, not
 * fatal, so a missing sound card just says so. */
bool assoc_play(const char* path) {
    static uint8_t in[48 * 1024];
    static uint8_t pcm[64 * 1024];
    uint32_t size = 0;
    char line[112];

    if (!jafs.read_file(path, in, sizeof(in), &size)) {
        kstd::copy(line, "sound: ", sizeof(line));
        kstd::append_str(line, jafs.error(), sizeof(line));
        say(line);
        return false;
    }

    const char* dot = path;
    for (const char* q = path; *q; ++q) if (*q == '.') dot = q;
    bool is_mp3 = (dot[1] == 'm' || dot[1] == 'M') && (dot[2] == 'p' || dot[2] == 'P');

    if (!sound.init()) {
        kstd::copy(line, "sound: ", sizeof(line));
        kstd::append_str(line, sound.last_error(), sizeof(line));
        say(line);
        return false;
    }

    if (is_mp3) {
        uint32_t frames = 0;
        const char* err = "";
        if (!mp3.play(in, size, &frames, &err)) {
            kstd::copy(line, "sound: ", sizeof(line));
            kstd::append_str(line, err, sizeof(line));
            say(line);
            return false;
        }
        kstd::copy(line, "sound: ", sizeof(line));
        kstd::append_str(line, path, sizeof(line));
        kstd::append_str(line, " played (mp3)", sizeof(line));
        say(line);
        return true;
    }

    WavInfo info;
    const char* err = "";
    if (!wav_parse(in, size, &info, &err)) {
        kstd::copy(line, "sound: ", sizeof(line));
        kstd::append_str(line, err, sizeof(line));
        say(line);
        return false;
    }
    uint32_t bytes = wav_to_u8_mono(in, info, pcm, sizeof(pcm));
    if (!bytes) { say("sound: empty"); return false; }
    if (!sound.play(pcm, bytes, info.rate)) {
        kstd::copy(line, "sound: ", sizeof(line));
        kstd::append_str(line, sound.last_error(), sizeof(line));
        say(line);
        return false;
    }
    kstd::copy(line, "sound: ", sizeof(line));
    kstd::append_str(line, path, sizeof(line));
    kstd::append_str(line, " played", sizeof(line));
    say(line);
    return true;
}

int AssocTable::handler_for(const char* name) const {
    char ext[kExtLen];
    if (!ext_of(name, ext, kExtLen)) return kAssocViewer;   /* no dot: text */
    int at = find(ext);
    if (at < 0) return kAssocViewer;                        /* unknown: text */
    return e_[at].handler;
}

}  // namespace nova