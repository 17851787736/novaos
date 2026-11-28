#include "fat12.hpp"
#include "ata.hpp"
#include "blockdev.hpp"
#include "floppy.hpp"
#include "cdrom.hpp"
#include "kstd.hpp"

namespace nova {

Fat12 fs;

namespace {

uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Turn a raw 8.3 directory entry into "NAME.EXT". */
void format_name(const uint8_t* de, FatEntry* out) {
    int n = 0;
    for (int i = 0; i < 8 && de[i] != ' ' && de[i]; ++i) out->name[n++] = de[i];
    bool has_ext = false;
    for (int i = 8; i < 11 && de[i] != ' ' && de[i]; ++i) {
        if (!has_ext) { out->name[n++] = '.'; has_ext = true; }
        out->name[n++] = de[i];
    }
    out->name[n] = 0;
}

/* "readme.txt" == "README.TXT" == "README" (extension optional). */
bool name_matches(const char* entry, const char* wanted) {
    if (kstd::strcmp(entry, wanted) == 0) return true;
    /* case-insensitive compare */
    const char* a = entry;
    const char* b = wanted;
    while (*a && *b) {
        char ca = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        char cb = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

bool parse_dir_entry(const uint8_t* de, FatEntry* out) {
    if (de[0] == 0x00) return false;            /* end of directory */
    if (de[0] == 0xE5) return false;            /* deleted */
    uint8_t attr = de[11];
    if (attr == 0x0F) return false;             /* long file name slot */
    if (attr & 0x08) return false;              /* volume label */
    format_name(de, out);
    out->attr = attr;
    out->cluster = rd16(de + 26);
    out->size = rd32(de + 28);
    out->time = rd16(de + 22);
    out->date = rd16(de + 24);
    return true;
}

}  // namespace

uint16_t Fat12::next_cluster(uint16_t cluster) const {
    uint32_t offset = (uint32_t)cluster + (cluster >> 1);   /* *1.5 */
    if (offset + 1 >= kFatBufferBytes) return 0xFFF;
    uint16_t value = (uint16_t)(fat_[offset] | (fat_[offset + 1] << 8));
    return (cluster & 1) ? (uint16_t)(value >> 4) : (uint16_t)(value & 0x0FFF);
}

bool Fat12::mount(const SectorDevice* dev, bool use_mbr) {
    mounted_ = false;
    kstd::copy(error_, "not mounted", sizeof(error_));
    dev_ = dev ? dev : &blkSectors;
    if (dev_ == &blkSectors) {
        if (!blk_init()) {
            kstd::copy(error_, blk_error(), sizeof(error_));
            return false;
        }
    } else if (dev_ == &ataSectors) {
        if (!ata.init()) {
            kstd::copy(error_, ata.last_error(), sizeof(error_));
            return false;
        }
    } else if (dev_ == &floppySectors) {
        if (!floppy.init()) {
            kstd::copy(error_, floppy.last_error(), sizeof(error_));
            return false;
        }
    } else if (dev_ == &cdromSectors) {
        if (!cdrom.init()) {
            kstd::copy(error_, cdrom.last_error(), sizeof(error_));
            return false;
        }
    }

    /* Sector 0 is our own MBR: look for a FAT12 partition entry. */
    uint8_t mbr[512] = {};
    if (!dev_->read(0, 1, mbr)) {
        kstd::copy(error_, "sector 0 read failed", sizeof(error_));
        return false;
    }
    uint32_t start = 0;
    uint32_t sectors = 0;
    const uint8_t* pt = mbr + 446;
    /* Prefer a real FAT type byte: the same table also carries the JAFS
     * partition (0x4A), and taking the first non-empty entry would lose. */
    for (int pass = 0; pass < 2 && start == 0; ++pass) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t* e = pt + i * 16;
            if (pass == 0 && e[4] != 0x01) continue;
            if (pass == 1 && (e[4] == 0 || e[4] == 0xEE)) continue;
            start = rd32(e + 8);
            sectors = rd32(e + 12);
            break;
        }
    }
    if (start == 0 && use_mbr) {
        kstd::copy(error_, "no FAT12 partition in MBR", sizeof(error_));
        return false;
    }

    uint8_t bpb[512] = {};
    if (!dev_->read(start, 1, bpb)) {
        kstd::copy(error_, "boot sector read failed", sizeof(error_));
        return false;
    }
    if (rd16(bpb + 11) != 512) {
        kstd::copy(error_, "unsupported sector size", sizeof(error_));
        return false;
    }
    spc_ = bpb[13];
    uint16_t reserved = rd16(bpb + 14);
    num_fats_ = bpb[16];
    root_entries_ = rd16(bpb + 17);
    total_sec_ = rd16(bpb + 19) ? rd16(bpb + 19) : rd32(bpb + 32);
    fat_secs_ = rd16(bpb + 22);
    if (total_sec_ == 0 || fat_secs_ == 0) {
        kstd::copy(error_, "no BPB (blank partition?)", sizeof(error_));
        return false;
    }

    part_lba_ = start;
    root_secs_ = ((uint32_t)root_entries_ * 32 + 511) / 512;
    fat_lba_ = start + reserved;
    root_lba_ = fat_lba_ + (uint32_t)num_fats_ * fat_secs_;
    data_lba_ = root_lba_ + root_secs_;
    clusters_ = (total_sec_ - (reserved + (uint32_t)num_fats_ * fat_secs_ + root_secs_)) / spc_;

    if ((uint32_t)fat_secs_ * 512 > kFatBufferBytes) {
        kstd::copy(error_, "FAT too big for buffer", sizeof(error_));
        return false;
    }
    if (!dev_->read(fat_lba_, fat_secs_, fat_)) {
        kstd::copy(error_, "FAT read failed", sizeof(error_));
        return false;
    }

    mounted_ = true;
    kstd::copy(error_, "ok", sizeof(error_));
    return true;
}

bool Fat12::list(FatEntry* out, int max, int* count) {
    if (!mounted_) { *count = 0; return false; }
    int found = 0;
    uint8_t sector[512];
    for (uint32_t s = 0; s < root_secs_ && found < max; ++s) {
        if (!dev_->read(root_lba_ + s, 1, sector)) {
            kstd::copy(error_, "root directory read failed", sizeof(error_));
            return false;
        }
        for (int i = 0; i < 16 && found < max; ++i) {
            const uint8_t* de = sector + i * 32;
            if (de[0] == 0x00) { *count = found; return true; }   /* free slot: done */
            FatEntry entry;
            if (parse_dir_entry(de, &entry)) out[found++] = entry;
        }
    }
    *count = found;
    return true;
}

bool Fat12::stat(const char* name, FatEntry* out) {
    if (!mounted_) return false;
    uint8_t sector[512];
    for (uint32_t s = 0; s < root_secs_; ++s) {
        if (!dev_->read(root_lba_ + s, 1, sector)) {
            kstd::copy(error_, "root directory read failed", sizeof(error_));
            return false;
        }
        for (int i = 0; i < 16; ++i) {
            const uint8_t* de = sector + i * 32;
            if (de[0] == 0x00) break;
            FatEntry entry;
            if (!parse_dir_entry(de, &entry)) continue;
            if (name_matches(entry.name, name)) {
                *out = entry;
                return true;
            }
        }
    }
    return false;
}

bool Fat12::read_file(const char* name, void* dst, uint32_t max, uint32_t* size) {
    if (!mounted_) return false;
    FatEntry entry;
    if (!stat(name, &entry)) {
        if (kstd::strcmp(error_, "ok") == 0) kstd::copy(error_, "file not found", sizeof(error_));
        return false;
    }
    if (entry.attr & 0x10) { kstd::copy(error_, "is a directory", sizeof(error_)); return false; }
    if (entry.size > max) { kstd::copy(error_, "file too large for buffer", sizeof(error_)); return false; }

    uint32_t done = 0;
    uint16_t cluster = entry.cluster;
    uint8_t* out = reinterpret_cast<uint8_t*>(dst);
    while (cluster >= 2 && cluster < 0xFF8 && done < entry.size) {
        uint32_t lba = data_lba_ + (uint32_t)(cluster - 2) * spc_;
        uint32_t want = entry.size - done;
        if (want > (uint32_t)spc_ * 512) want = (uint32_t)spc_ * 512;
        uint8_t sectors_needed = (uint8_t)((want + 511) / 512);
        if (sectors_needed == 0) break;
        if (!dev_->read(lba, (uint8_t)sectors_needed, (uint8_t*)out + done)) {
            kstd::copy(error_, "file read failed", sizeof(error_));
            return false;
        }
        done += want;
        cluster = next_cluster(cluster);
    }
    *size = entry.size;
    return true;
}

}  // namespace nova
