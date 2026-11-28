#pragma once
#include <stdint.h>

namespace nova {

struct IsoEntry {
    char name[64];        /* without the ;1 version suffix */
    uint32_t size;
    uint32_t lba;
    uint8_t dir;
};

/* Minimal ISO 9660 (level 1) reader: primary volume descriptor at sector 16,
 * one extent per file, filenames from the root or a given directory. */
class Iso9660 {
public:
    bool mount();
    bool mounted() const { return mounted_; }
    const char* error() const { return error_; }
    uint32_t volume_sectors() const { return volume_sectors_; }
    uint32_t root_lba() const { return root_lba_; }

    bool list_root(IsoEntry* out, int max, int* count);
    bool find(const char* path, IsoEntry* out);      /* "README.TXT" or "DOCS/HELLO.TXT" */
    bool read_file(const IsoEntry& e, void* dst, uint32_t max, uint32_t* size);

private:
    bool mounted_ = false;
    char error_[48] = "not mounted";
    uint32_t root_lba_ = 0, root_size_ = 0;
    uint32_t volume_sectors_ = 0;

    bool read_dir_sector(uint32_t lba, const char* want, IsoEntry* out, int max,
                        int* count, bool match_only);
};

extern Iso9660 iso;

}  // namespace nova
