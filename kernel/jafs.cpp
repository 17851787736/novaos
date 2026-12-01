#include "jafs.hpp"
#include "blockdev.hpp"
#include "kstd.hpp"

namespace nova {

Jafs jafs;
const uint32_t kJafsLba = 8192;
const uint32_t kJafsSectors = 2048;
const uint8_t kJafsPartType = 0x4A;
const uint32_t kJafsVersion = 3;
const uint32_t kJafsInodeTableBlocks = 24;     /* 96 inodes x 128 B */   /* 'J' - our own partition type byte */

namespace {
const uint32_t kMagicPos = 0;
const int kSuperLabelOff = 32;

/* CRC-32 (IEEE 802.3, the same polynomial zip/PNG use).  No table: the
 * kernel would rather spend a few cycles than 1 KiB of .rodata. */
uint32_t crc32_update(uint32_t crc, const void* data, uint32_t len) {
    const uint8_t* p = (const uint8_t*)data;
    for (uint32_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
    }
    return crc;
}

uint32_t crc32_of(const void* data, uint32_t len) {
    return ~crc32_update(0xFFFFFFFFu, data, len);
}

inline bool is_space(char c) { return c == ' ' || c == '\t'; }

/* case-insensitive for plain ASCII, byte-exact for UTF-8 */
bool name_equal(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return *a == 0 && *b == 0;
}
}  // namespace

bool Jafs::fail(const char* msg) {
    kstd::copy(error_, msg, sizeof(error_));
    return false;
}

bool Jafs::read_block(uint32_t block, void* dst) {
    if (block >= total_blocks_) return fail("block out of range");
    if (!blk_read(lba_ + block, 1, (void*)dst)) {
        return fail(blk_error());
    }
    return true;
}

bool Jafs::write_block(uint32_t block, const void* src) {
    if (block >= total_blocks_) return fail("block out of range");
    if (!blk_write(lba_ + block, 1, (const void*)src)) {
        return fail(blk_error());
    }
    return true;
}

bool Jafs::mount_auto() {
    /* Standalone partition: walk the MBR for a type 0x4A entry that really
     * carries the JAFS magic.  If the table has none (old images), fall back
     * to the historic fixed LBA so nothing regresses. */
    uint8_t mbr[512] = {};
    bool found = false;
    uint32_t found_lba = 0, found_len = 0;
    if (blk_read(0, 1, (void*)mbr)) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t* e = mbr + 446 + i * 16;
            if (e[4] != kJafsPartType) continue;
            uint32_t lba = kstd::read_u32(e + 8);
            uint32_t len = kstd::read_u32(e + 12);
            if (!lba || !len) continue;
            found = true;
            found_lba = lba;
            found_len = len;
            break;
        }
    }
    if (found) {
        for (int i = 0; i < 20; ++i) where_[i] = 0;
        kstd::copy(where_, "MBR part type 0x4A", sizeof(where_));
        return mount(found_lba, found_len);
    }
    kstd::copy(where_, "fixed LBA (no MBR entry)", sizeof(where_));
    return mount(kJafsLba, kJafsSectors);
}

bool Jafs::mount(uint32_t lba, uint32_t sectors) {
    mounted_ = false;
    error_[0] = 0;
    lba_ = lba;
    sectors_ = sectors;

    /* peek at the superblock without knowing total_blocks yet */
    uint8_t raw[512];
    if (!blk_read(lba, 1, (void*)raw)) return fail(blk_error());
    if (raw[0] != 'J' || raw[1] != 'A' || raw[2] != 'F' || raw[3] != 'S')
        return fail("no JAFS magic at the start of the partition");

    uint16_t version = (uint16_t)(raw[4] | (raw[5] << 8));
    if (version != (uint16_t)kJafsVersion)
        return fail("JAFS v1 image - rebuild the disk (builder writes v2)");
    total_blocks_ = kstd::read_u32(raw + 8);
    bitmap_block_ = kstd::read_u32(raw + 20);
    data_start_ = kstd::read_u32(raw + 24);
    root_inode_ = kstd::read_u32(raw + 28);
    inode_table_ = kstd::read_u32(raw + 16);

    if (total_blocks_ == 0 || total_blocks_ > sectors_)
        return fail("superblock block count does not fit the partition");
    if (total_blocks_ > (uint32_t)kBitmapMaxBlocks * 4096u)
        return fail("partition too large for the in-memory bitmap");

    for (int i = 0; i < 32; ++i) label_[i] = (char)raw[kSuperLabelOff + i];
    label_[31] = 0;

    if (!blk_read(lba + inode_table_, (uint32_t)kJafsInodeTableBlocks, (void*)inodes_))
        return fail(blk_error());
    if (!blk_read(lba + bitmap_block_, bitmap_blocks(), (void*)bitmap_)) return fail(blk_error());

    mounted_ = true;
    return true;
}

bool Jafs::info(JafsInfo* out) {
    if (!mounted_) return fail("not mounted");
    out->total_blocks = total_blocks_;
    out->free_blocks = 0;
    for (uint32_t b = 0; b < total_blocks_; ++b)
        if (!(bitmap_[b / 8] & (1 << (b % 8)))) ++out->free_blocks;
    out->used_inodes = 0;
    for (int i = 1; i < kInodeCount; ++i)
        if (inode_type(i) != 0) ++out->used_inodes;
    out->block_size = kBlockBytes;
    out->data_start = data_start_;
    out->root_inode = root_inode_;
    out->version = kJafsVersion;
    for (int i = 0; i < 32; ++i) out->label[i] = label_[i];
    return true;
}

/* --- inode helpers ---------------------------------------------------- */
uint16_t Jafs::inode_type(int ino) const {
    if (ino < 0 || ino >= kInodeCount) return 0;
    return *(const uint16_t*)(inodes_ + ino * kInodeSize);
}
uint32_t Jafs::inode_size(int ino) const {
    return kstd::read_u32(inodes_ + ino * kInodeSize + 4);
}
uint32_t Jafs::inode_indirect(int ino) const {
    return kstd::read_u32(inodes_ + ino * kInodeSize + 56);
}
uint32_t Jafs::inode_dindirect(int ino) const {
    return kstd::read_u32(inodes_ + ino * kInodeSize + 124);
}
uint32_t Jafs::inode_crc(int ino) const {
    return kstd::read_u32(inodes_ + ino * kInodeSize + 64);
}
uint32_t Jafs::inode_mtime(int ino) const {
    return kstd::read_u32(inodes_ + ino * kInodeSize + 60);
}
/* Data block i: the first 11 live in the inode, the rest in the indirect block. */
uint32_t Jafs::inode_block(int ino, int i) {
    if (i < 0 || i >= kMaxBlocks) return 0;
    if (i < kDirectBlocks) return kstd::read_u32(inodes_ + ino * kInodeSize + 12 + i * 4);
    uint8_t ptr[512];
    int rel = i - kDirectBlocks;
    if (rel < kIndirectSpan) {
        uint32_t ind = inode_indirect(ino);
        if (!ind) return 0;
        if (!read_block(ind, ptr)) return 0;
        return kstd::read_u32(ptr + rel * 4);
    }
    /* double indirect: dind -> table block -> 128 data blocks */
    rel -= kIndirectSpan;
    uint32_t dind = inode_dindirect(ino);
    if (!dind) return 0;
    if (!read_block(dind, ptr)) return 0;
    uint32_t sub = kstd::read_u32(ptr + (rel / kIndirectSpan) * 4);
    if (!sub) return 0;
    if (!read_block(sub, ptr)) return 0;
    return kstd::read_u32(ptr + (rel % kIndirectSpan) * 4);
}
const char* Jafs::inode_name(int ino) const {
    return (const char*)(inodes_ + ino * kInodeSize + 68);
}

bool Jafs::flush_inode(int ino) {
    /* write just the 128 bytes that belong to this inode */
    uint32_t block = inode_table_ + (uint32_t)(ino * kInodeSize / kBlockBytes);
    uint32_t off = (uint32_t)((ino * kInodeSize) % kBlockBytes);
    if (!read_block(block, block_)) return false;
    kstd::copy_bytes(block_ + off, inodes_ + ino * kInodeSize, kInodeSize);
    return write_block(block, block_);
}

uint32_t Jafs::bitmap_blocks() const {
    return (total_blocks_ + 4095u) / 4096u;
}

bool Jafs::flush_bitmap() {
    if (!blk_write(lba_ + bitmap_block_, bitmap_blocks(), (const void*)bitmap_))
        return fail(blk_error());
    return true;
}

int Jafs::free_inode() {
    for (int i = 2; i < kInodeCount; ++i)
        if (inode_type(i) == 0) return i;
    return -1;
}

int Jafs::alloc_block() {
    for (uint32_t b = data_start_; b < total_blocks_; ++b) {
        if (!(bitmap_[b / 8] & (1 << (b % 8)))) {
            bitmap_[b / 8] |= (uint8_t)(1 << (b % 8));   /* reserve it right away */
            return (int)b;
        }
    }
    return -1;
}

void Jafs::free_block(uint32_t b) {
    if (b < total_blocks_) bitmap_[b / 8] &= (uint8_t)~(1 << (b % 8));
}

/* --- directory -------------------------------------------------------- */
int Jafs::dir_lookup(int dir, const char* name) {
    uint32_t size = inode_size(dir);
    uint32_t nblocks = (size + kBlockBytes - 1) / kBlockBytes;
    for (uint32_t b = 0; b < nblocks && b < (uint32_t)kMaxBlocks; ++b) {
        if (!read_block(inode_block(dir, (int)b), block_)) return -1;
        for (uint32_t off = 0; off + 4 <= kBlockBytes && off < size; off += 4) {
            uint32_t ino = kstd::read_u32(block_ + off);
            if (!ino || (int)ino >= kInodeCount) continue;
            if (name_equal(inode_name((int)ino), name)) return (int)ino;
        }
    }
    return -1;
}

bool Jafs::dir_add(int dir, const char* name, int ino) {
    (void)name;
    uint32_t size = inode_size(dir);            /* entries * 4 */
    uint32_t nblocks = kstd::read_u32(inodes_ + dir * kInodeSize + 8);

    /* try to fit into the tail block */
    if (nblocks) {
        uint32_t off_in_block = size % kBlockBytes;
        if (off_in_block + 4 <= kBlockBytes) {
            if (!read_block(inode_block(dir, (int)(nblocks - 1)), block_)) return false;
            kstd::write_u32(block_ + off_in_block, (uint32_t)ino);
            if (!write_block(inode_block(dir, (int)(nblocks - 1)), block_)) return false;
            kstd::write_u32(inodes_ + dir * kInodeSize + 4, size + 4);
            return flush_inode(dir);
        }
    }
    if (nblocks >= (uint32_t)kMaxBlocks) return fail("directory is full");
    int blk = alloc_block();
    if (blk < 0) return fail("no free blocks");
    kstd::fill_bytes(block_, 0, kBlockBytes);
    kstd::write_u32(block_, (uint32_t)ino);
    if (!write_block((uint32_t)blk, block_)) return false;
    kstd::write_u32(inodes_ + dir * kInodeSize + 12 + (int)nblocks * 4, (uint32_t)blk);
    kstd::write_u32(inodes_ + dir * kInodeSize + 8, nblocks + 1);
    kstd::write_u32(inodes_ + dir * kInodeSize + 4, nblocks * kBlockBytes + 4);
    flush_inode(dir);
    return flush_bitmap();
}

bool Jafs::dir_remove(int dir, int ino) {
    static uint8_t dirbuf[512 * 12];
    uint32_t size = inode_size(dir);
    uint32_t nblocks = kstd::read_u32(inodes_ + dir * kInodeSize + 8);
    if (nblocks > (uint32_t)kMaxBlocks) return fail("directory too large");

    for (uint32_t b = 0; b < nblocks; ++b) {
        if (!read_block(inode_block(dir, (int)b), dirbuf + b * kBlockBytes)) return false;
    }

    bool found = false;
    uint32_t count = size / 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (kstd::read_u32(dirbuf + i * 4) == (uint32_t)ino) {
            for (uint32_t j = i; j + 1 < count; ++j)
                kstd::write_u32(dirbuf + j * 4, kstd::read_u32(dirbuf + (j + 1) * 4));
            found = true;
            break;
        }
    }
    if (!found) return fail("entry not found");

    uint32_t new_size = size - 4;
    for (uint32_t b = 0; b < nblocks; ++b) {
        if (!write_block(inode_block(dir, (int)b), dirbuf + b * kBlockBytes)) return false;
    }
    kstd::write_u32(inodes_ + dir * kInodeSize + 4, new_size);
    return flush_inode(dir);
}

/* --- paths ------------------------------------------------------------ */
int Jafs::resolve(const char* path) {
    int cur = (int)root_inode_;
    const char* p = path;
    char comp[32];

    while (*p == '/') ++p;
    if (!*p) return cur;

    while (*p) {
        int n = 0;
        while (*p && *p != '/') {
            if (n < 31) comp[n++] = *p;
            ++p;
        }
        comp[n] = 0;
        while (*p == '/') ++p;
        if (!n) break;

        if (inode_type(cur) != 2) return -1;
        int next = dir_lookup(cur, comp);
        if (next < 0) return -1;
        cur = next;
    }
    return cur;
}

int Jafs::find(const char* path) {
    if (!mounted_) { fail("not mounted"); return -1; }
    return resolve(path);
}

bool Jafs::stat(const char* path, JafsStat* out) {
    if (!mounted_) return fail("not mounted");
    int ino = resolve(path);
    if (ino < 0) return fail("no such file or directory");
    out->inode = (uint32_t)ino;
    out->size = inode_size(ino);
    out->type = inode_type(ino);
    out->nblocks = kstd::read_u32(inodes_ + ino * kInodeSize + 8);
    out->mtime = inode_mtime(ino);
    out->crc = inode_crc(ino);
    const char* nm = inode_name(ino);
    int i = 0;
    for (; i < 55 && nm[i]; ++i) out->name[i] = nm[i];
    out->name[i] = 0;
    return true;
}

int Jafs::scan_dir(int dir, JafsStat* out, int max, char* err, int errlen) {
    uint32_t size = inode_size(dir);            /* directory size counts entries (4 B each) */
    uint32_t nblocks = kstd::read_u32(inodes_ + dir * kInodeSize + 8);
    int count = 0;
    for (uint32_t b = 0; b < nblocks && b < (uint32_t)kMaxBlocks; ++b) {
        if (!read_block(inode_block(dir, (int)b), block_)) {
            kstd::copy(err, error_, (size_t)errlen);
            return -1;
        }
        for (uint32_t off = 0; off + 4 <= kBlockBytes && off < size; off += 4) {
            uint32_t ino = kstd::read_u32(block_ + off);
            if (!ino || (int)ino >= kInodeCount) continue;
            if (out && count < max) {
                JafsStat& st = out[count];
                st.inode = ino;
                st.size = inode_size((int)ino);
                st.type = inode_type((int)ino);
                st.nblocks = kstd::read_u32(inodes_ + ino * kInodeSize + 8);
                st.mtime = inode_mtime((int)ino);
                st.crc = inode_crc((int)ino);
                const char* nm = inode_name((int)ino);
                int i = 0;
                for (; i < 55 && nm[i]; ++i) st.name[i] = nm[i];
                st.name[i] = 0;
            }
            ++count;
        }
    }
    err[0] = 0;
    return count;
}

int Jafs::list_root(JafsStat* out, int max) {
    if (!mounted_) { fail("not mounted"); return -1; }
    return scan_dir((int)root_inode_, out, max, error_, (int)sizeof(error_));
}

bool Jafs::list_dir(const char* path, JafsStat* out, int max, int* count) {
    if (!mounted_) return fail("not mounted");
    int ino = resolve(path);
    if (ino < 0) return fail("no such directory");
    if (inode_type(ino) != 2) return fail("not a directory");
    int n = scan_dir(ino, out, max, error_, (int)sizeof(error_));
    if (n < 0) return false;
    *count = n;
    return true;
}

bool Jafs::read_file(const char* path, uint8_t* buf, uint32_t max, uint32_t* size) {
    if (!mounted_) return fail("not mounted");
    int ino = resolve(path);
    if (ino < 0) return fail("no such file or directory");
    if (inode_type(ino) != 1) return fail("not a regular file");
    uint32_t len = inode_size(ino);
    if (len > max) return fail("file larger than the buffer");
    uint32_t nblocks = (len + kBlockBytes - 1) / kBlockBytes;
    for (uint32_t b = 0; b < nblocks; ++b) {
        uint32_t blk = inode_block(ino, (int)b);
        if (!blk) return fail("hole in the block chain");
        if (!read_block(blk, block_)) return false;
        uint32_t chunk = len - b * kBlockBytes;
        if (chunk > kBlockBytes) chunk = kBlockBytes;
        kstd::copy_bytes(buf + b * kBlockBytes, block_, chunk);
    }
    *size = len;
    /* integrity check: a file whose CRC does not match is reported, not silently used */
    uint32_t crc = crc32_of(buf, len);
    if (crc != inode_crc(ino)) return fail("file is corrupt (CRC mismatch)");
    return true;
}

/* --- mutation --------------------------------------------------------- */
bool Jafs::write_file(const char* path, const uint8_t* data, uint32_t len, uint32_t mtime) {
    if (!mounted_) return fail("not mounted");
    if (len > (uint32_t)(kMaxBlocks * kBlockBytes)) return fail("file too large (max 8 MiB)");

    char parent[64], leaf[64];
    const char* slash = nullptr;
    for (const char* p = path; *p; ++p) if (*p == '/') slash = p;
    if (slash) {
        int n = (int)(slash - path);
        if (n > 63) return fail("path too long");
        for (int i = 0; i < n; ++i) parent[i] = path[i];
        parent[n] = 0;
        const char* l = slash + 1;
        int m = 0;
        while (*l && m < 55) leaf[m++] = *l++;
        leaf[m] = 0;
    } else {
        kstd::copy(parent, "/", sizeof(parent));
        int m = 0;
        while (path[m] && m < 55) { leaf[m] = path[m]; ++m; }
        leaf[m] = 0;
    }
    if (!leaf[0]) return fail("empty file name");
    int dir = resolve(parent);
    if (dir < 0 || inode_type(dir) != 2) return fail("no such directory");

    int ino = dir_lookup(dir, leaf);
    bool is_new = false;
    if (ino < 0) {
        ino = free_inode();
        if (ino < 0) return fail("no free inode");
        kstd::fill_bytes(inodes_ + ino * kInodeSize, 0, kInodeSize);
        *(uint16_t*)(inodes_ + ino * kInodeSize) = 1;
        kstd::copy_bytes(inodes_ + ino * kInodeSize + 68, leaf, (uint32_t)(kstd::strlen(leaf) + 1));
        is_new = true;
    }

    /* allocate the new chain first, so the old file stays intact if we fail */
    uint32_t nblocks = (len + kBlockBytes - 1) / kBlockBytes;
    static uint32_t blocks[kMaxBlocks];
    for (uint32_t i = 0; i < nblocks; ++i) {
        blocks[i] = (uint32_t)alloc_block();
        if ((int)blocks[i] < 0) return fail("disk full");
    }
    int indirect = -1;
    if (nblocks > (uint32_t)kDirectBlocks) {
        indirect = alloc_block();
        if (indirect < 0) return fail("disk full");
    }
    int dindirect = -1;
    static uint32_t dtable[kIndirectSpan];      /* one table block per 128 data blocks */
    uint32_t nsub = 0;
    if (nblocks > (uint32_t)(kDirectBlocks + kIndirectSpan)) {
        dindirect = alloc_block();
        if (dindirect < 0) return fail("disk full");
        nsub = (nblocks - kDirectBlocks - kIndirectSpan + kIndirectSpan - 1) / kIndirectSpan;
        for (uint32_t i = 0; i < nsub; ++i) {
            dtable[i] = (uint32_t)alloc_block();
            if ((int)dtable[i] < 0) return fail("disk full");
        }
    }

    /* data first ... */
    for (uint32_t b = 0; b < nblocks; ++b) {
        uint32_t chunk = len - b * kBlockBytes;
        if (chunk > kBlockBytes) chunk = kBlockBytes;
        kstd::fill_bytes(block_, 0, kBlockBytes);
        kstd::copy_bytes(block_, data + b * kBlockBytes, chunk);
        if (!write_block((uint32_t)blocks[b], block_)) return false;
    }
    if (indirect >= 0) {
        kstd::fill_bytes(block_, 0, kBlockBytes);
        uint32_t span_end = nblocks < (uint32_t)(kDirectBlocks + kIndirectSpan)
                                ? nblocks : (uint32_t)(kDirectBlocks + kIndirectSpan);
        for (uint32_t i = (uint32_t)kDirectBlocks; i < span_end; ++i)
            kstd::write_u32(block_ + (i - kDirectBlocks) * 4, blocks[i]);
        if (!write_block((uint32_t)indirect, block_)) return false;
    }
    if (dindirect >= 0) {
        kstd::fill_bytes(block_, 0, kBlockBytes);
        for (uint32_t i = 0; i < nsub; ++i) kstd::write_u32(block_ + i * 4, dtable[i]);
        if (!write_block((uint32_t)dindirect, block_)) return false;
        for (uint32_t i = 0; i < nsub; ++i) {
            kstd::fill_bytes(block_, 0, kBlockBytes);
            uint32_t base = (uint32_t)kDirectBlocks + kIndirectSpan + i * kIndirectSpan;
            for (uint32_t j = 0; j < (uint32_t)kIndirectSpan && base + j < nblocks; ++j)
                kstd::write_u32(block_ + j * 4, blocks[base + j]);
            if (!write_block(dtable[i], block_)) return false;
        }
    }

    /* ... then retire the old chain, then touch the inode last.  A crash before
     * the inode write leaves the old file exactly as it was. */
    uint32_t prev_n = kstd::read_u32(inodes_ + ino * kInodeSize + 8);
    uint32_t prev_flags = *(uint16_t*)(inodes_ + ino * kInodeSize + 2);
    uint32_t prev_ind = inode_indirect(ino);
    uint32_t prev_dind = inode_dindirect(ino);
    if (!is_new) {
        for (uint32_t i = 0; i < prev_n && i < (uint32_t)kDirectBlocks; ++i)
            free_block(inode_block(ino, (int)i));
        if (prev_flags & 1) {
            uint8_t ptr[512];
            if (read_block(prev_ind, ptr)) {
                for (int i = 0; i < kIndirectSpan; ++i) {
                    uint32_t b = kstd::read_u32(ptr + i * 4);
                    if (b) free_block(b);
                }
            }
            free_block(prev_ind);
        }
        if (prev_flags & 2) {
            uint8_t ptr[512];
            if (read_block(prev_dind, ptr)) {
                for (int i = 0; i < kIndirectSpan; ++i) {
                    uint32_t sub = kstd::read_u32(ptr + i * 4);
                    if (!sub) continue;
                    if (read_block(sub, ptr)) {
                        uint8_t sub_copy[512];
                        kstd::copy_bytes(sub_copy, ptr, 512);
                        for (int j = 0; j < kIndirectSpan; ++j) {
                            uint32_t b = kstd::read_u32(sub_copy + j * 4);
                            if (b) free_block(b);
                        }
                    }
                    free_block(sub);
                }
            }
            free_block(prev_dind);
        }
    }

    uint8_t* rec = inodes_ + ino * kInodeSize;
    kstd::write_u32(rec + 4, len);
    kstd::write_u32(rec + 8, nblocks);
    *(uint16_t*)(rec + 2) = (uint16_t)((indirect >= 0 ? 1 : 0) | (dindirect >= 0 ? 2 : 0));
    for (int i = 0; i < kDirectBlocks; ++i)
        kstd::write_u32(rec + 12 + i * 4,
                        i < (int)nblocks ? (uint32_t)blocks[i] : 0);
    kstd::write_u32(rec + 56, indirect >= 0 ? (uint32_t)indirect : 0);
    kstd::write_u32(rec + 124, dindirect >= 0 ? (uint32_t)dindirect : 0);
    kstd::write_u32(rec + 60, mtime);
    kstd::write_u32(rec + 64, crc32_of(data, len));

    if (is_new && !dir_add(dir, leaf, ino)) return false;
    if (!flush_inode(ino)) return false;
    return flush_bitmap();
}

bool Jafs::mkdir(const char* path) {
    if (!mounted_) return fail("not mounted");
    if (resolve(path) >= 0) return fail("already exists");
    char parent[64], leaf[32];
    const char* slash = nullptr;
    for (const char* p = path; *p; ++p) if (*p == '/') slash = p;
    if (slash) {
        int n = (int)(slash - path);
        if (n > 63) return fail("path too long");
        for (int i = 0; i < n; ++i) parent[i] = path[i];
        parent[n] = 0;
        const char* l = slash + 1;
        int m = 0;
        while (*l && m < 55) leaf[m++] = *l++;
        leaf[m] = 0;
    } else {
        kstd::copy(parent, "/", sizeof(parent));
        int m = 0;
        while (path[m] && m < 55) { leaf[m] = path[m]; ++m; }
        leaf[m] = 0;
    }
    int dir = resolve(parent);
    if (dir < 0 || inode_type(dir) != 2) return fail("no such directory");
    int ino = free_inode();
    if (ino < 0) return fail("no free inode");
    kstd::fill_bytes(inodes_ + ino * kInodeSize, 0, kInodeSize);
    *(uint16_t*)(inodes_ + ino * kInodeSize) = 2;
    kstd::copy_bytes(inodes_ + ino * kInodeSize + 68, leaf, (uint32_t)(kstd::strlen(leaf) + 1));
    if (!dir_add(dir, leaf, ino)) return false;
    return flush_inode(ino);
}

bool Jafs::remove(const char* path) {
    if (!mounted_) return fail("not mounted");
    int ino = resolve(path);
    if (ino < 0) return fail("no such file");
    if (ino == (int)root_inode_) return fail("cannot remove the root directory");
    if (inode_type(ino) == 2 && inode_size(ino) > 0) return fail("directory not empty");

    char parent[64], leaf[32];
    const char* slash = nullptr;
    for (const char* p = path; *p; ++p) if (*p == '/') slash = p;
    if (slash) {
        int n = (int)(slash - path);
        for (int i = 0; i < n && i < 63; ++i) parent[i] = path[i];
        parent[n] = 0;
        const char* l = slash + 1;
        int m = 0;
        while (*l && m < 55) leaf[m++] = *l++;
        leaf[m] = 0;
    } else {
        kstd::copy(parent, "/", sizeof(parent));
        int m = 0;
        while (path[m] && m < 55) { leaf[m] = path[m]; ++m; }
        leaf[m] = 0;
    }
    int dir = resolve(parent);
    if (dir < 0) return fail("no such directory");

    uint32_t nblocks = kstd::read_u32(inodes_ + ino * kInodeSize + 8);
    for (uint32_t i = 0; i < nblocks && i < (uint32_t)kMaxBlocks; ++i)
        free_block(inode_block(ino, (int)i));
    if (*(uint16_t*)(inodes_ + ino * kInodeSize + 2) & 1)
        free_block(inode_indirect(ino));            /* the pointer block itself */
    if (!dir_remove(dir, ino)) return false;
    kstd::fill_bytes(inodes_ + ino * kInodeSize, 0, kInodeSize);
    if (!flush_inode(ino)) return false;
    return flush_bitmap();
}


int Jafs::check_all(int* out_bad, char* bad_name, int bad_len) {
    if (!mounted_) { fail("not mounted"); return -1; }
    int checked = 0;
    int bad = 0;
    for (int ino = 2; ino < kInodeCount; ++ino) {
        if (inode_type(ino) != 1) continue;
        uint32_t len = inode_size(ino);
        uint32_t nblocks = (len + kBlockBytes - 1) / kBlockBytes;
        uint32_t crc = 0xFFFFFFFFu;
        bool read_ok = true;
        for (uint32_t b = 0; b < nblocks && read_ok; ++b) {
            uint32_t blk = inode_block(ino, (int)b);
            if (!blk || !read_block(blk, block_)) { read_ok = false; break; }
            uint32_t chunk = len - b * kBlockBytes;
            if (chunk > kBlockBytes) chunk = kBlockBytes;
            crc = crc32_update(crc, block_, chunk);
        }
        ++checked;
        if (!read_ok || (~crc) != inode_crc(ino)) {
            if (bad == 0 && bad_name) {
                const char* nm = inode_name(ino);
                int i = 0;
                for (; i < bad_len - 1 && nm[i]; ++i) bad_name[i] = nm[i];
                bad_name[i] = 0;
            }
            ++bad;
        }
    }
    if (out_bad) *out_bad = bad;
    return checked;
}

}  // namespace nova

