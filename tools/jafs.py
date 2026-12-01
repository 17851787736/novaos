"""JAFS v3: NovaOS Archive File System image writer.

Layout (all blocks are 512 bytes):
    block 0              superblock
    block 1 .. 24        inode table (96 inodes, 128 bytes each)
    block 25 ..          block bitmap, ceil(total/4096) blocks, one bit per block
    after the bitmap     data area

Inode (128 bytes):
    0   u16 type      0 = free, 1 = file, 2 = directory
    2   u16 flags     bit 0 = indirect block present
    4   u32 size      byte size
    8   u32 nblocks   number of *data* blocks (indirect block not counted)
    12  u32 blocks[11] direct block numbers
    56  u32 indirect  block of 128 u32 pointers (only if flags bit 0)
    60  u32 mtime     unix time
    64  u32 crc32     CRC-32 of the file contents
    68  char name[56] UTF-8, NUL padded (up to 55 bytes)
    124 u32 reserved

A directory is a file whose data holds u32 inode numbers (128 per block).

v2 advantages over v1 (and over FAT12):
  * names up to 55 bytes of UTF-8 instead of 8.3
  * files up to 11 + 128 blocks = 71,168 bytes, via one indirect block
  * every file carries a CRC-32, so corruption is detectable
  * real mtime taken from the RTC
"""

import os
import struct
import time
import zlib

BLOCK = 512
MAGIC = b"JAFS"
VERSION = 3
INODE_SIZE = 128
INODE_COUNT = 96
INODE_TABLE_BLOCK = 1
INODE_TABLE_BLOCKS = (INODE_COUNT * INODE_SIZE) // BLOCK
BITMAP_BLOCK = INODE_TABLE_BLOCK + INODE_TABLE_BLOCKS
ROOT_INODE = 1
DIRECT_BLOCKS = 11
INDIRECT_SPAN = BLOCK // 4
DIND_SPAN = INDIRECT_SPAN * INDIRECT_SPAN
MAX_FILE_BLOCKS = DIRECT_BLOCKS + INDIRECT_SPAN + DIND_SPAN   # 16,523 blocks = 8.07 MiB


def bitmap_blocks(total_blocks):
    return (total_blocks + BLOCK * 8 - 1) // (BLOCK * 8)


def data_start(total_blocks):
    return BITMAP_BLOCK + bitmap_blocks(total_blocks)
NAME_BYTES = 55


class JafsError(Exception):
    pass


class Node:
    def __init__(self, name, kind, data=b""):
        self.name = name
        self.kind = kind
        self.data = data
        self.inode = 0
        self.blocks = []
        self.indirect = 0
        self.dindirect = 0
        self.bsize = False
        self.size = 0
        self.children = {}

    def crc(self):
        return zlib.crc32(self.data) & 0xFFFFFFFF


def _tree(files, dirs=()):
    root = Node("/", 2)
    for path in dirs:
        parts = [p for p in path.split("/") if p]
        cur = root
        for p in parts:
            if p not in cur.children:
                cur.children[p] = Node(p, 2)
            cur = cur.children[p]
            if cur.kind != 2:
                raise JafsError(f"{path}: '{p}' is a file, not a directory")
    for path, data in files:
        parts = [p for p in path.split("/") if p]
        if not parts:
            continue
        cur = root
        for p in parts[:-1]:
            if p not in cur.children:
                d = Node(p, 2)
                cur.children[p] = d
            cur = cur.children[p]
            if cur.kind != 2:
                raise JafsError(f"{path}: '{p}' is a file, not a directory")
        name = parts[-1]
        if len(name.encode("utf-8")) > NAME_BYTES:
            raise JafsError(f"name too long for JAFS: {name}")
        cur.children[name] = Node(name, 1, data)
    return root


def build(files, total_blocks, mtime=None, label="NOVAOS", dirs=()):
    mtime = int(mtime if mtime is not None else time.time())
    root = _tree(files, dirs)
    root.inode = ROOT_INODE

    # inode numbers, breadth first
    nxt = 2
    stack = [root]
    while stack:
        d = stack.pop(0)
        for c in sorted(d.children.values(), key=lambda n: n.name):
            c.inode = nxt
            nxt += 1
            if c.kind == 2:
                stack.append(c)
    if nxt > INODE_COUNT:
        raise JafsError(f"too many inodes: {nxt} > {INODE_COUNT}")

    dstart = data_start(total_blocks)
    bitmap = [1] * dstart + [0] * (total_blocks - dstart)

    def alloc(n):
        run = 0
        start = None
        for b in range(dstart, total_blocks):
            if not bitmap[b]:
                run += 1
                if run == 1:
                    start = b
                if run == n:
                    for k in range(start, start + n):
                        bitmap[k] = 1
                    return list(range(start, start + n))
            else:
                run = 0
                start = None
        raise JafsError("JAFS image is full")

    def _dir_payload(d):
        return b"".join(struct.pack("<I", c.inode) for c in sorted(d.children.values(), key=lambda n: n.name))

    def alloc_node(n):
        n.data = n.data if n.kind == 1 else _dir_payload(n)
        n.size = len(n.data)
        blocks = (n.size + BLOCK - 1) // BLOCK
        if blocks > MAX_FILE_BLOCKS:
            raise JafsError(f"{n.name}: needs {blocks} blocks, max {MAX_FILE_BLOCKS}")
        n.blocks = alloc(blocks) if blocks else []
        n.bsize = blocks > DIRECT_BLOCKS
        if n.bsize:
            n.indirect = alloc(1)[0]
        n.dsize = blocks > DIRECT_BLOCKS + INDIRECT_SPAN
        if n.dsize:
            n.dindirect = alloc(1)[0]
            n.dind_blocks = alloc(INDIRECT_SPAN)   # one block per 128 data blocks

    def walk(n):
        yield n
        for c in sorted(n.children.values(), key=lambda x: x.name):
            yield from walk(c)

    # root first (predictable block), then everything else
    alloc_node(root)
    for n in walk(root):
        if n is not root:
            alloc_node(n)

    img = bytearray(total_blocks * BLOCK)
    sup = struct.pack("<4sHHIIIIIII", MAGIC, VERSION, BLOCK, total_blocks, INODE_COUNT,
                      INODE_TABLE_BLOCK, BITMAP_BLOCK, dstart, ROOT_INODE, mtime)
    img[0:len(sup)] = sup
    img[32:64] = label.encode("utf-8")[:31].ljust(32, b"\0")

    for n in [root] + [x for x in walk(root) if x is not root]:
        off = INODE_TABLE_BLOCK * BLOCK + n.inode * INODE_SIZE
        flags = (1 if n.bsize else 0) | (2 if getattr(n, "dsize", False) else 0)
        direct = n.blocks[:DIRECT_BLOCKS]
        rec = struct.pack("<HHII11I", n.kind, flags, n.size, len(n.blocks),
                          *(direct + [0] * (DIRECT_BLOCKS - len(direct))))
        rec += struct.pack("<III", n.indirect if n.bsize else 0, mtime, n.crc())
        rec += n.name.encode("utf-8")[:NAME_BYTES].ljust(NAME_BYTES + 1, b"\0")
        rec += struct.pack("<I", n.dindirect if getattr(n, "dsize", False) else 0)   # double indirect
        assert len(rec) == INODE_SIZE, len(rec)
        img[off:off + INODE_SIZE] = rec
        for i, blk in enumerate(n.blocks):
            chunk = n.data[i * BLOCK:(i + 1) * BLOCK]
            img[blk * BLOCK:blk * BLOCK + len(chunk)] = chunk
        if n.bsize:
            ptrs = n.blocks[DIRECT_BLOCKS:DIRECT_BLOCKS + INDIRECT_SPAN]
            payload = struct.pack("<%dI" % len(ptrs), *ptrs)
            img[n.indirect * BLOCK:n.indirect * BLOCK + len(payload)] = payload
        if getattr(n, "dsize", False):
            rest = n.blocks[DIRECT_BLOCKS + INDIRECT_SPAN:]
            dptr = struct.pack("<%dI" % len(n.dind_blocks), *n.dind_blocks)
            img[n.dindirect * BLOCK:n.dindirect * BLOCK + len(dptr)] = dptr
            for i, blk in enumerate(n.dind_blocks):
                sub = rest[i * INDIRECT_SPAN:(i + 1) * INDIRECT_SPAN]
                payload = struct.pack("<%dI" % len(sub), *sub)
                img[blk * BLOCK:blk * BLOCK + len(payload)] = payload

    nb = bitmap_blocks(total_blocks)
    bm = bytearray(nb * BLOCK)
    for b, used in enumerate(bitmap):
        if used:
            bm[b // 8] |= 1 << (b % 8)
    img[BITMAP_BLOCK * BLOCK:BITMAP_BLOCK * BLOCK + nb * BLOCK] = bm

    return bytes(img), {"total_blocks": total_blocks, "used": sum(bitmap),
                        "inodes": nxt - 1, "version": VERSION}


def build_tree(directory, total_blocks, label="NOVAOS"):
    files = []
    dirs = []
    for root, dnames, names in os.walk(directory):
        for d in sorted(dnames):
            rel = os.path.relpath(os.path.join(root, d), directory).replace(os.sep, "/")
            dirs.append(rel)
        for n in sorted(names):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, directory).replace(os.sep, "/")
            with open(full, "rb") as f:
                files.append((rel, f.read()))
    return build(files, total_blocks, label=label, dirs=dirs)


if __name__ == "__main__":
    import sys
    img, stats = build_tree(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 2048)
    open(sys.argv[3], "wb").write(img)
    print(stats)
