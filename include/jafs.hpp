#pragma once
#include <stdint.h>

namespace nova {

struct JafsStat {
    char name[32];
    uint32_t inode;
    uint32_t size;
    uint32_t nblocks;
    uint32_t mtime;
    uint16_t type;          /* 1 file, 2 directory */
};

struct JafsInfo {
    uint32_t total_blocks;
    uint32_t free_blocks;
    uint32_t used_inodes;
    uint32_t block_size;
    uint32_t data_start;
    uint32_t root_inode;
    char label[32];
};

/* NovaOS Archive File System: 512-byte blocks, 96-byte inodes, 12 direct
 * extents per file (6 KiB), UTF-8 names, 8.3-free.  Read/write. */
class Jafs {
public:
    bool mount(uint32_t lba, uint32_t sectors);
    /* Find our own partition in the MBR (type 0x4A) and mount it.  Nothing
     * here touches FAT12: JAFS only needs the block layer. */
    bool mount_auto();
    uint32_t lba() const { return lba_; }
    uint32_t sectors() const { return sectors_; }
    const char* where() const { return where_; }
    bool mounted() const { return mounted_; }
    const char* error() const { return error_; }
    bool info(JafsInfo* out);

    int list_root(JafsStat* out, int max);
    bool list_dir(const char* path, JafsStat* out, int max, int* count);
    uint32_t inode_block_of(uint32_t ino, int i) { return inode_block((int)ino, i); }
    int scan_dir(int dir, JafsStat* out, int max, char* err, int errlen);
    int find(const char* path);
    bool stat(const char* path, JafsStat* out);
    bool read_file(const char* path, uint8_t* buf, uint32_t max, uint32_t* size);
    bool write_file(const char* path, const uint8_t* data, uint32_t len);
    bool mkdir(const char* path);
    bool remove(const char* path);

private:
    static const int kInodeCount = 96;
    static const int kInodeSize = 96;
    static const int kMaxBlocks = 12;
    static const int kBlockBytes = 512;

    uint32_t lba_ = 0;
    uint32_t sectors_ = 0;
    bool mounted_ = false;
    char error_[64] = {};
    char where_[24] = "fixed LBA";

    uint32_t total_blocks_ = 0;
    uint32_t data_start_ = 0;
    uint32_t bitmap_block_ = 0;
    uint32_t root_inode_ = 1;
    char label_[32] = {};

    uint8_t bitmap_[512] = {};
    uint8_t inodes_[kInodeCount * kInodeSize] = {};
    uint8_t block_[512] = {};

    bool read_block(uint32_t block, void* dst);
    bool write_block(uint32_t block, const void* src);
    bool flush_inode(int ino);
    bool flush_bitmap();

    uint16_t inode_type(int ino) const;
    uint32_t inode_size(int ino) const;
    uint32_t inode_block(int ino, int i) const;
    const char* inode_name(int ino) const;
    int free_inode();
    int alloc_block();
    void free_block(uint32_t block);
    int dir_lookup(int dir, const char* name);
    bool dir_add(int dir, const char* name, int ino);
    bool dir_remove(int dir, int ino);
    int resolve(const char* path);
    bool fail(const char* msg);
};

extern Jafs jafs;
extern const uint32_t kJafsLba;
extern const uint32_t kJafsSectors;
extern const uint8_t kJafsPartType;

}  // namespace nova
