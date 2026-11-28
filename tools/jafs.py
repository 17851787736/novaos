"""JAFS: NovaOS Archive File System image writer.

Layout (all blocks are 512 bytes):
    block 0              superblock
    block 1 .. 18        inode table (96 inodes, 96 bytes each)
    block 19             block bitmap (one bit per block)
    block 20 ..          data area

Inode (96 bytes):
    0   u16 type      0 = free, 1 = file, 2 = directory
    2   u16 links
    4   u32 size      byte size
    8   u32 nblocks   number of allocated blocks
    12  u32 blocks[12] direct block numbers
    60  u32 mtime     unix time
    64  char name[32] UTF-8, NUL padded

A directory is a file whose data holds u32 inode numbers (128 per block).
"""

import os
import struct
import time

BLOCK = 512
MAGIC = b"JAFS"
INODE_SIZE = 96
INODE_COUNT = 96
INODE_TABLE_BLOCK = 1
INODE_TABLE_BLOCKS = (INODE_COUNT * INODE_SIZE) // BLOCK
BITMAP_BLOCK = INODE_TABLE_BLOCK + INODE_TABLE_BLOCKS
DATA_START = BITMAP_BLOCK + 1
ROOT_INODE = 1
MAX_FILE_BLOCKS = 12


class JafsError(Exception):
    pass


class Node:
    def __init__(self, name, kind, data=b""):
        self.name = name
        self.kind = kind
        self.data = data
        self.inode = 0
        self.blocks = []
        self.children = {}


def _tree(files):
    root = Node("/", 2)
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
        if len(name.encode("utf-8")) > 31:
            raise JafsError(f"name too long for JAFS: {name}")
        cur.children[name] = Node(name, 1, data)
    return root


def build(files, total_blocks, mtime=None, label="NOVAOS"):
    mtime = int(mtime if mtime is not None else time.time())
    root = _tree(files)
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

    bitmap = [1] * DATA_START + [0] * (total_blocks - DATA_START)

    def alloc(n):
        run = 0
        start = None
        for b in range(DATA_START, total_blocks):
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

    def alloc_node(n):
        n.data = n.data if n.kind == 1 else _dir_payload(n)
        blocks = (len(n.data) + BLOCK - 1) // BLOCK
        if blocks > MAX_FILE_BLOCKS:
            raise JafsError(f"{n.name}: needs {blocks} blocks, max {MAX_FILE_BLOCKS}")
        n.blocks = alloc(blocks) if blocks else []

    def _dir_payload(d):
        return b"".join(struct.pack("<I", c.inode) for c in sorted(d.children.values(), key=lambda n: n.name))

    def walk(n):
        yield n
        for c in sorted(n.children.values(), key=lambda x: x.name):
            yield from walk(c)

    # root first (predictable block 20), then everything else
    alloc_node(root)
    for n in walk(root):
        if n is not root:
            alloc_node(n)

    img = bytearray(total_blocks * BLOCK)
    sup = struct.pack("<4sHHIIIIIII", MAGIC, 1, BLOCK, total_blocks, INODE_COUNT,
                      INODE_TABLE_BLOCK, BITMAP_BLOCK, DATA_START, ROOT_INODE, mtime)
    img[0:len(sup)] = sup
    img[32:64] = label.encode("utf-8")[:32].ljust(32, b"\0")

    for n in [root] + [x for x in walk(root) if x is not root]:
        off = INODE_TABLE_BLOCK * BLOCK + n.inode * INODE_SIZE
        rec = struct.pack("<HHII12I", n.kind, 1, len(n.data), len(n.blocks),
                          *(n.blocks + [0] * (MAX_FILE_BLOCKS - len(n.blocks))))
        rec += struct.pack("<I", mtime) + n.name.encode("utf-8")[:31].ljust(32, b"\0")
        assert len(rec) == INODE_SIZE
        img[off:off + INODE_SIZE] = rec
        for i, blk in enumerate(n.blocks):
            chunk = n.data[i * BLOCK:(i + 1) * BLOCK]
            img[blk * BLOCK:blk * BLOCK + len(chunk)] = chunk

    bm = bytearray(BLOCK)
    for b, used in enumerate(bitmap):
        if used:
            bm[b // 8] |= 1 << (b % 8)
    img[BITMAP_BLOCK * BLOCK:BITMAP_BLOCK * BLOCK + BLOCK] = bm

    return bytes(img), {"total_blocks": total_blocks, "used": sum(bitmap),
                        "inodes": nxt - 1}


def build_tree(directory, total_blocks, label="NOVAOS"):
    files = []
    for root, _, names in os.walk(directory):
        for n in sorted(names):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, directory).replace(os.sep, "/")
            with open(full, "rb") as f:
                files.append((rel, f.read()))
    return build(files, total_blocks, label=label)


if __name__ == "__main__":
    import sys
    img, stats = build_tree(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 2048)
    open(sys.argv[3], "wb").write(img)
    print(stats)
