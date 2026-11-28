#include "iso9660.hpp"
#include "cdrom.hpp"
#include "kstd.hpp"

namespace nova {

Iso9660 iso;

namespace {
uint32_t rd32le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint16_t rd16le(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* Copy an ISO filename, dropping the ";1" version suffix and the trailing dot. */
void copy_name(const uint8_t* rec, char* out, unsigned cap) {
    uint8_t len = rec[32];
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 1 < cap; ++i) {
        char c = (char)rec[33 + i];
        if (c == ';') break;
        out[n++] = c;
    }
    /* level-1 names end in a dot ("README.TXT."): drop it */
    if (n && out[n - 1] == '.') --n;
    out[n] = 0;
}
}  // namespace

bool Iso9660::mount() {
    mounted_ = false;
    kstd::copy(error_, "not mounted", sizeof(error_));
    if (!cdrom.init()) {
        kstd::copy(error_, cdrom.last_error(), sizeof(error_));
        return false;
    }

    static uint8_t pvd[2048];
    if (!cdrom.read(16, 1, pvd)) {
        kstd::copy(error_, cdrom.last_error(), sizeof(error_));
        return false;
    }
    if (pvd[0] != 1 || pvd[1] != 'C' || pvd[2] != 'D' || pvd[3] != '0' || pvd[4] != '0' || pvd[5] != '1') {
        kstd::copy(error_, "no ISO9660 primary volume descriptor", sizeof(error_));
        return false;
    }
    volume_sectors_ = rd32le(pvd + 80);
    const uint8_t* root = pvd + 156;
    root_lba_ = rd32le(root + 2);
    root_size_ = rd32le(root + 10);
    mounted_ = true;
    return true;
}

bool Iso9660::read_dir_sector(uint32_t lba, const char* want, IsoEntry* out, int max,
                              int* count, bool match_only) {
    static uint8_t sector[2048];
    if (!cdrom.read(lba, 1, sector)) {
        kstd::copy(error_, cdrom.last_error(), sizeof(error_));
        return false;
    }
    unsigned pos = 0;
    while (pos < 2048) {
        uint8_t len = sector[pos];
        if (len == 0) break;            /* rest of the sector is padding */
        if (pos + len > 2048) break;
        const uint8_t* rec = sector + pos;
        IsoEntry e = {};
        copy_name(rec, e.name, sizeof(e.name));
        e.size = rd32le(rec + 10);
        e.lba = rd32le(rec + 2);
        e.dir = (rec[25] & 0x02) ? 1 : 0;

        if (e.name[0] == 0 && rec[32] == 1) {
            /* the "." entry */
        } else if (rec[32] == 1 && rec[33] == 1) {
            /* the ".." entry */
        } else if (match_only) {
            if (kstd::strcmp(e.name, want) == 0) {
                *out = e;
                return true;
            }
        } else if (*count < max) {
            out[*count] = e;
            ++(*count);
        }
        pos += len;
    }
    return true;
}

bool Iso9660::list_root(IsoEntry* out, int max, int* count) {
    *count = 0;
    if (!mounted_) { kstd::copy(error_, "not mounted", sizeof(error_)); return false; }
    uint32_t sectors = (root_size_ + 2047) / 2048;
    for (uint32_t s = 0; s < sectors; ++s) {
        if (!read_dir_sector(root_lba_ + s, nullptr, out, max, count, false)) return false;
    }
    return true;
}

bool Iso9660::find(const char* path, IsoEntry* out) {
    if (!mounted_) { kstd::copy(error_, "not mounted", sizeof(error_)); return false; }

    char part[64];
    uint32_t dir_lba = root_lba_, dir_size = root_size_;
    const char* p = path;
    for (;;) {
        unsigned n = 0;
        while (*p && *p != '/' && n + 1 < sizeof(part)) {
            char c = *p++;
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            part[n++] = c;
        }
        part[n] = 0;
        bool last = (*p != '/');
        if (last) {
            char want[64];
            kstd::copy(want, part, sizeof(want));
            IsoEntry hit = {};
            uint32_t sectors = (dir_size + 2047) / 2048;
            for (uint32_t s = 0; s < sectors; ++s) {
                read_dir_sector(dir_lba + s, want, &hit, 0, nullptr, true);
                if (hit.lba != 0) break;
            }
            if (hit.lba == 0) {
                kstd::copy(error_, "no such file", sizeof(error_));
                return false;
            }
            *out = hit;
            return true;
        }
        IsoEntry dir = {};
        uint32_t sectors = (dir_size + 2047) / 2048;
        for (uint32_t s = 0; s < sectors && dir.lba == 0; ++s) {
            read_dir_sector(dir_lba + s, part, &dir, 0, nullptr, true);
        }
        if (dir.lba == 0 || !dir.dir) { kstd::copy(error_, "no such directory", sizeof(error_)); return false; }
        dir_lba = dir.lba;
        dir_size = dir.size;
        ++p;   /* skip the slash */
    }
}

bool Iso9660::read_file(const IsoEntry& e, void* dst, uint32_t max, uint32_t* size) {
    uint8_t* out = (uint8_t*)dst;
    uint32_t done = 0;
    uint32_t want = e.size < max ? e.size : max;
    while (done < want) {
        static uint8_t sector[2048];
        uint32_t lba = e.lba + done / 2048;
        if (!cdrom.read(lba, 1, sector)) {
            kstd::copy(error_, cdrom.last_error(), sizeof(error_));
            return false;
        }
        uint32_t chunk = 2048 - (done % 2048);
        if (chunk > want - done) chunk = want - done;
        kstd::copy_bytes(out + done, sector + (done % 2048), chunk);
        done += chunk;
    }
    *size = done;
    return true;
}

}  // namespace nova
