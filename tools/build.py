#!/usr/bin/env python3
"""NovaOS build script.

Produces novaos.img: a raw, bootable disk image with
  * LBA 0        MBR boot sector (partition table at offset 446)
  * LBA 1..200   the kernel, loaded by the boot sector
  * LBA 2048..   partition 1: FAT12 built from rootfs/ (plus user/*.c
                 compiled into .jaj programs), type 0x01
  * LBA 8192..   partition 2: JAFS, its own MBR partition (type 0x4A), no
                 FAT structures involved

No nasm, no GRUB, no libc required - only gcc/binutils/objcopy.

    python3 tools/build.py            # build the image
    python3 tools/build.py --test     # build + boot it in QEMU over serial
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import sys as _sys
import tempfile
import time

_sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
STAGE = os.path.join(BUILD, "rootfs")
IMAGE = os.path.join(ROOT, "novaos.img")
QCOW2_IMAGE = os.path.join(ROOT, "novaos.qcow2")
FLOPPY_IMAGE = os.path.join(ROOT, "novaos.flp")
CD_IMAGE = os.path.join(ROOT, "novaos.iso")
JAFS_LBA = 2048                   # JAFS: the whole disk after the kernel, 1 MiB in
JAFS_SECTORS = 14336              # 8 MiB disk minus the 1 MiB head = 7 MiB
JAFS_TYPE = 0x4A                  # MBR type byte of the JAFS partition

KERNEL_SECTORS = 640              # 640 * 512 = 320 KiB reserved for the kernel
IMAGE_BYTES = 8 * 1024 * 1024     # 8 MiB raw disk
PART_LBA = JAFS_LBA               # only one partition now: JAFS
PART_SECTORS = JAFS_SECTORS
SECTOR = 512

# FAT12 partition parameters (one sector per cluster keeps the driver simple)
FAT_RESERVED = 1
FAT_COUNT = 2
FAT_ROOT_ENTRIES = 224
FAT_SPC = 1
FAT_MEDIA = 0xF0

CFLAGS = [
    "-m32", "-std=c++17", "-ffreestanding", "-fno-exceptions", "-fno-rtti",
    "-fno-pic", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
    "-Os", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-I", os.path.join(ROOT, "tools", "shim"), "-I", os.path.join(ROOT, "include"),
]

USER_CFLAGS = [
    "-m32", "-std=c99", "-ffreestanding", "-fno-pic", "-fno-stack-protector",
    "-fno-asynchronous-unwind-tables", "-nostdlib", "-Os", "-Wall", "-no-pie", "-static",
    "-I", os.path.join(ROOT, "include"),
]

QEMU = os.environ.get("QEMU_BIN", "qemu-system-i386")
QEMU_SHARE = os.environ.get("QEMU_SHARE", "")


def run(cmd):
    print("  $", " ".join(cmd))
    subprocess.run(cmd, check=True)


# --------------------------------------------------------------------------
# FAT12 disk image writer
# --------------------------------------------------------------------------
def fat_size_sectors(clusters):
    fat_bytes = (clusters + 2) * 3 // 2 + 1
    return (fat_bytes + SECTOR - 1) // SECTOR


def to_83(name):
    """'readme.txt' -> ('README', 'TXT'). Raises for names that do not fit."""
    if "." in name:
        base, ext = name.rsplit(".", 1)
    else:
        base, ext = name, ""
    allowed = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$~!#%&-{}()@^`'")
    def clean(s):
        out = ""
        for ch in s.upper():
            out += ch if ch in allowed else "_"
        return out
    base, ext = clean(base), clean(ext)
    if not base or len(base) > 8 or len(ext) > 3:
        raise ValueError(f"{name!r} does not fit 8.3 (base<=8, ext<=3)")
    return base, ext


def fat_date_time(mtime):
    t = time.localtime(mtime)
    if t.tm_year < 1980:
        return 0x0021, 0x0000          # 1980-01-01 00:00
    date = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
    tm = (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2)
    return date, tm


def to_iso(name):
    base, ext = to_83(name)
    return base + "." + ext if ext else base


def build_fat12(files, total_sectors=PART_SECTORS, spc=FAT_SPC, media=FAT_MEDIA,
                reserved=FAT_RESERVED, fat_count=FAT_COUNT, root_entries=FAT_ROOT_ENTRIES,
                spt=63, heads=255, hidden=PART_LBA, label=b"NOVAOS     "):
    """files: list of (name, bytes, mtime). Returns the filesystem image."""
    root_secs = (root_entries * 32 + SECTOR - 1) // SECTOR

    fat_secs = 1
    for _ in range(8):
        data_secs = total_sectors - reserved - fat_count * fat_secs - root_secs
        clusters = data_secs // spc
        new_fat = fat_size_sectors(clusters)
        if new_fat == fat_secs:
            break
        fat_secs = new_fat
    clusters = (total_sectors - reserved - fat_count * fat_secs - root_secs) // spc
    if clusters > 4084:
        raise ValueError(f"{clusters} clusters exceeds the FAT12 limit (4084)")

    # --- FAT tables ------------------------------------------------------
    fat = bytearray(fat_secs * SECTOR)
    def set_entry(idx, value):
        off = idx * 3 // 2
        if idx & 1:
            fat[off] = (fat[off] & 0x0F) | ((value & 0x00F) << 4)
            fat[off + 1] = (value >> 4) & 0xFF
        else:
            fat[off] = value & 0xFF
            fat[off + 1] = (fat[off + 1] & 0xF0) | ((value >> 8) & 0x00F)

    set_entry(0, 0xF00 | media)
    set_entry(1, 0xFFF)

    # --- data region + directory entries --------------------------------
    data = bytearray()
    entries = bytearray()
    next_cluster = 2
    used_names = set()

    for name, content, mtime in files:
        base, ext = to_83(name)
        key = (base, ext)
        if key in used_names:
            raise ValueError(f"duplicate 8.3 name after conversion: {base}.{ext}")
        used_names.add(key)

        nclusters = max(1, (len(content) + spc * SECTOR - 1) // (spc * SECTOR))
        start = next_cluster
        for i in range(nclusters):
            cur = start + i
            set_entry(cur, cur + 1 if i < nclusters - 1 else 0xFFF)
        next_cluster += nclusters
        if next_cluster - 2 > clusters:
            raise ValueError(f"partition full while adding {name}")

        chunk = content + b"\0" * (nclusters * spc * SECTOR - len(content))
        data += chunk

        date, tm = fat_date_time(mtime)
        entry = bytearray(32)
        entry[0:8] = base.ljust(8).encode()
        entry[8:11] = ext.ljust(3).encode()
        entry[11] = 0x20                       # archive
        entry[22:24] = struct.pack("<H", tm)
        entry[24:26] = struct.pack("<H", date)
        entry[26:28] = struct.pack("<H", start)
        entry[28:32] = struct.pack("<I", len(content))
        entries += entry

    # --- boot sector with a BPB -----------------------------------------
    bpb = bytearray(SECTOR)
    bpb[0:3] = b"\xEB\x3C\x90"
    bpb[3:11] = b"NOVAOS  "
    struct.pack_into("<H", bpb, 11, SECTOR)
    bpb[13] = spc
    struct.pack_into("<H", bpb, 14, reserved)
    bpb[16] = fat_count
    struct.pack_into("<H", bpb, 17, root_entries)
    struct.pack_into("<H", bpb, 19, total_sectors)
    bpb[21] = media
    struct.pack_into("<H", bpb, 22, fat_secs)
    struct.pack_into("<H", bpb, 24, spt)         # sectors per track
    struct.pack_into("<H", bpb, 26, heads)       # heads
    struct.pack_into("<I", bpb, 28, hidden)      # hidden sectors
    bpb[36] = 0x80                             # drive number
    bpb[38] = 0x29                             # extended boot signature
    struct.pack_into("<I", bpb, 39, 0x12345678)
    bpb[43:54] = label
    bpb[54:62] = b"FAT12   "
    bpb[510:512] = b"\x55\xAA"

    image = bytearray()
    image += bpb
    image += fat * fat_count
    image += entries.ljust(root_secs * SECTOR, b"\0")
    image += data
    pad_to = total_sectors * SECTOR
    if len(image) > pad_to:
        raise ValueError("partition image overflow")
    image += b"\0" * (pad_to - len(image))
    return bytes(image), fat_secs, clusters


def chs_bytes(lba):
    heads, spt = 255, 63
    cyl = lba // (heads * spt)
    head = (lba // spt) % heads
    sector = lba % spt + 1
    return bytes([
        head & 0xFF,
        (sector & 0x3F) | ((cyl >> 2) & 0xC0),
        cyl & 0xFF,
    ])


def partition_entry(index, lba, sectors, ptype):
    """One MBR partition table entry (16 bytes)."""
    entry = bytearray(16)
    entry[0] = 0x00                                  # not bootable
    entry[1:4] = chs_bytes(lba)
    entry[4] = ptype
    entry[5:8] = chs_bytes(min(lba + sectors - 1, 0xFFFFFF))
    entry[8:12] = struct.pack("<I", lba)
    entry[12:16] = struct.pack("<I", sectors)
    table_offset = 446 + index * 16
    return table_offset, entry


def patch_partition_table(boot_data):
    """MBR: one active partition, type 0x4A (JAFS), covering the whole disk after
    the 1 MiB head.  The bootable flag is 0x80 so disk tools see an active
    partition; our own boot sector still loads the kernel from raw LBA 1."""
    blob = bytearray(boot_data)
    blob = blob.ljust(512, b"\0")
    off, entry = partition_entry(0, PART_LBA, PART_SECTORS, JAFS_TYPE)
    entry = bytearray(entry)
    entry[0] = 0x80                                  # bootable / active
    blob[off:off + 16] = entry
    blob[510:512] = b"\x55\xAA"
    return bytes(blob)


# --------------------------------------------------------------------------
# .jaj user programs
# --------------------------------------------------------------------------
JAJ_LOAD_BASE = 0x400000   # above kernel .bss (0x200000..) - see include/jaj.hpp
JAJ_HEADER_BYTES = 8


def build_user_programs(stage_dir):
    """Compile user/*.c into stage_dir/NAME.JAJ (8-byte header + flat code)."""
    src_dir = os.path.join(ROOT, "user")
    if not os.path.isdir(src_dir):
        return []
    obj_dir = os.path.join(BUILD, "user")
    os.makedirs(obj_dir, exist_ok=True)
    produced = []

    for name in sorted(os.listdir(src_dir)):
        if not name.endswith(".c"):
            continue
        stem = os.path.splitext(name)[0]
        elf = os.path.join(obj_dir, stem + ".elf")
        run(["gcc"] + USER_CFLAGS +
            [f"-Wl,-Ttext={JAJ_LOAD_BASE + JAJ_HEADER_BYTES:#x}",
             "-Wl,--build-id=none", "-o", elf, os.path.join(src_dir, name)])
        raw = os.path.join(obj_dir, stem + ".bin")
        run(["objcopy", "-O", "binary", elf, raw])
        code = open(raw, "rb").read()

        # The entry is not necessarily the first function: read _start from the
        # symbol table and store its RVA in the 8-byte header.
        symbols = subprocess.run(["nm", "-n", elf], capture_output=True, text=True, check=True).stdout
        entry = None
        for line in symbols.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2] == "_start":
                entry = int(parts[0], 16)
        if entry is None:
            raise SystemExit(f"{name}: no _start symbol")
        rva = entry - JAJ_LOAD_BASE
        if rva < JAJ_HEADER_BYTES or rva >= len(code):
            raise SystemExit(f"{name}: _start at {hex(entry)} outside the image")
        header = b"JAJ1" + struct.pack("<I", rva)
        out = header + code
        jaj_name = stem.upper() + ".JAJ"
        with open(os.path.join(stage_dir, jaj_name), "wb") as f:
            f.write(out)
        produced.append((jaj_name, len(out)))
    return produced


import mkpkg


def build_apps_and_packages(tree):
    """Lay out the 1.0 app tree and build the apj repository.

        /app/sh/CALC.JAJ            the shell calculator (.jaj)
        /app/graphical/计算器.GUI    desktop launcher descriptor
        /system/app/{sh,graphical}  where apj drops installed packages
        /repo/index.txt             package index (name version kind file size)
        /repo/calc-1.0.jaj.zip      calc v1.0 (sh)
        /repo/calc-1.1.jaj.zip      calc v1.1 (sh, adds abs()/sqr())
        /upd/JAVAOS1.1.UPD.ZIP      system overlay: /system/version.txt + boot.cfg
    """
    calc_bin = os.path.join(BUILD, "user", "calc.bin")
    if not os.path.isfile(calc_bin):
        print("  apps    : no calc binary, skipping the app tree")
        return
    code = open(calc_bin, "rb").read()

    # rebuild the .jaj container from the objcopy output (header + entry RVA)
    elf = os.path.join(BUILD, "user", "calc.elf")
    rva = None
    symbols = subprocess.run(["nm", "-n", elf], capture_output=True, text=True, check=True).stdout
    for line in symbols.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == "_start":
            rva = int(parts[0], 16) - JAJ_LOAD_BASE
    if rva is None:
        print("  apps    : calc.elf has no _start, skipping")
        return
    jaj = b"JAJ1" + struct.pack("<I", rva) + code

    # 1.0: /app ships EMPTY - nothing lives there until `apj install` puts
    # something there.  /system/app keeps the install registry, /APJDO keeps
    # every archive apj downloaded (never cleaned automatically).
    app_dir = os.path.join(tree, "app")
    app_sh = os.path.join(app_dir, "sh")
    app_gui = os.path.join(app_dir, "graphical")
    sys_app_sh = os.path.join(tree, "system", "app", "sh")
    sys_app_gui = os.path.join(tree, "system", "app", "graphical")
    apjdo = os.path.join(tree, "APJDO")
    repo = os.path.join(tree, "repo")
    upd = os.path.join(tree, "upd")
    for d in (app_dir, app_sh, app_gui, sys_app_sh, sys_app_gui, apjdo, repo, upd):
        os.makedirs(d, exist_ok=True)
    open(os.path.join(apjdo, "README.TXT"), "w", encoding="utf-8").write(
        "APJDO - every archive apj downloaded goes here and stays here.\n"
        "Nothing cleans this directory automatically; `apj clean` empties it.\n")

    # packages: the same program, two versions, so version pinning is visible
    pkg_10 = mkpkg.store_zip([
        ("manifest.txt", mkpkg.manifest("calc", "v1.0", "sh", "CALC.JAJ",
                                        desc="four-function calculator")),
        ("CALC.JAJ", jaj),
    ])
    pkg_11 = mkpkg.store_zip([
        ("manifest.txt", mkpkg.manifest("calc", "v1.1", "sh", "CALC.JAJ",
                                        desc="four-function calculator")),
        ("CALC.JAJ", jaj),
    ])
    open(os.path.join(repo, "calc-1.0.jaj.zip"), "wb").write(pkg_10)
    open(os.path.join(repo, "calc-1.1.jaj.zip"), "wb").write(pkg_11)

    # curl: a normal /app/sh package, built from user/curl.c
    curl_path = os.path.join(STAGE, "CURL.JAJ")
    pkg_curl = None
    if os.path.isfile(curl_path):
        pkg_curl = mkpkg.store_zip([
            ("manifest.txt", mkpkg.manifest("curl", "v1.0", "sh", "CURL.JAJ",
                                            desc="http client: curl <url>, -o, -I, -i, -v")),
            ("CURL.JAJ", open(curl_path, "rb").read()),
        ])
        open(os.path.join(repo, "curl-1.0.jaj.zip"), "wb").write(pkg_curl)

    # browser: the graphical package.  /app/graphical stays empty until this is
    # installed, and the desktop shortcut refuses to open without it.
    browser_path = os.path.join(STAGE, "BROWSER.JAJ")
    pkg_browser = None
    if os.path.isfile(browser_path):
        pkg_browser = mkpkg.store_zip([
            ("manifest.txt", mkpkg.manifest("browser", "v1.0", "graphical", "BROWSER.JAJ",
                                            desc="plain-text web browser (no images, no JS)")),
            ("BROWSER.JAJ", open(browser_path, "rb").read()),
        ])
        open(os.path.join(repo, "browser-1.0.jaj.zip"), "wb").write(pkg_browser)
    open(os.path.join(repo, "README.TXT"), "w", encoding="utf-8").write(
        "NovaOS apj repository\n"
        "===================\n"
        "index.txt lists: name version kind file size\n"
        "Packages are STORE-only zip archives with manifest.txt inside.\n"
        "apj install [v<ver>] <app>   install (newest by default)\n"
        "apj update                   refresh index from this directory\n"
        "apj updsys v<ver>            apply /upd/JAVAOS<ver>.UPD.ZIP over /system\n")
    index_rows = [
        "# name version kind file size description",
        "calc v1.0 sh calc-1.0.jaj.zip {} four-function calculator".format(len(pkg_10)),
        "calc v1.1 sh calc-1.1.jaj.zip {} four-function calculator".format(len(pkg_11)),
    ]
    if pkg_curl:
        index_rows.append("curl v1.0 sh curl-1.0.jaj.zip {} http client (-o -I -i -v)"
                          .format(len(pkg_curl)))
    if pkg_browser:
        index_rows.append("browser v1.0 graphical browser-1.0.jaj.zip {} plain-text web browser"
                          .format(len(pkg_browser)))
    open(os.path.join(repo, "index.txt"), "w", encoding="utf-8").write(
        "\n".join(index_rows) + "\n")

    # system overlay for 1.1
    overlay = mkpkg.store_zip([
        ("version.txt", b"NovaOS 1.1 (system overlay applied by apj updsys)\n"),
        ("boot.cfg", b"version=1.1\nui=dirty-rect presenter, apj packages, accounts, calculator\n"),
    ])
    open(os.path.join(upd, "JAVAOS1.1.UPD.ZIP"), "wb").write(overlay)
    open(os.path.join(upd, "README.TXT"), "w", encoding="utf-8").write(
        "System updates live here as JAVAOS<version>.UPD.ZIP.\n"
        "apj updsys v1.1 unpacks JAVAOS1.1.UPD.ZIP and covers /system with it.\n")

    # 1.1: the association table the desktop and `open` both read.  Editing this
    # file is the supported way to change what a double-click does.
    open(os.path.join(tree, "system", "assoc.txt"), "w", encoding="utf-8").write(
        "# NovaOS file associations: <ext> <handler>\n"
        "# handlers: viewer (text window), exec (kernel runs it), shell (script), sound\n"
        "txt viewer\n"
        "md  viewer\n"
        "log viewer\n"
        "cfg viewer\n"
        "ini viewer\n"
        "msg viewer\n"
        "bat viewer\n"
        "csv viewer\n"
        "jaj exec\n"
        "jsh shell\n"
        "wav sound\n"
        "mp3 sound\n")

    open(os.path.join(tree, "system", "app", "README.TXT"), "w", encoding="utf-8").write(
        "Third-party apps installed by apj land here:\n"
        "  sh/        command-line programs (.jaj run from the shell)\n"
        "  graphical/ windowed programs\n"
        "installed.txt keeps the name, version and kind of every installed app.\n")

    # --- the same repository, published on the website, so a networked apj
    # --- can fetch <base>/app/app.txt + <base>/app/<file> and
    # --- <base>/jsu/jsu.txt + <base>/jsu/JAVAOS<ver>.UPD.ZIP
    docs = os.path.join(ROOT, "docs")
    dapp = os.path.join(docs, "app")
    djsu = os.path.join(docs, "jsu")
    os.makedirs(dapp, exist_ok=True)
    os.makedirs(djsu, exist_ok=True)
    index_text = open(os.path.join(repo, "index.txt"), encoding="utf-8").read()
    open(os.path.join(dapp, "calc-1.0.jaj.zip"), "wb").write(pkg_10)
    open(os.path.join(dapp, "calc-1.1.jaj.zip"), "wb").write(pkg_11)
    if pkg_curl:
        open(os.path.join(dapp, "curl-1.0.jaj.zip"), "wb").write(pkg_curl)
    if pkg_browser:
        open(os.path.join(dapp, "browser-1.0.jaj.zip"), "wb").write(pkg_browser)

    # one package that only exists on the mirror: `apj install count` has to
    # download it into /APJDO, which is what the network path is for.
    count_jaj = None
    count_bin = os.path.join(BUILD, "user", "count.bin")
    count_elf = os.path.join(BUILD, "user", "count.elf")
    if os.path.isfile(count_bin) and os.path.isfile(count_elf):
        crva = None
        csym = subprocess.run(["nm", "-n", count_elf], capture_output=True, text=True).stdout
        for line in csym.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2] == "_start":
                crva = int(parts[0], 16) - JAJ_LOAD_BASE
        if crva is not None:
            count_jaj = b"JAJ1" + struct.pack("<I", crva) + open(count_bin, "rb").read()
    extra = ""                      # curl is already in index.txt; only count is mirror-only
    if count_jaj:
        pkg_count = mkpkg.store_zip([
            ("manifest.txt", mkpkg.manifest("count", "v1.0", "sh", "COUNT.JAJ")),
            ("COUNT.JAJ", count_jaj),
        ])
        open(os.path.join(dapp, "count-1.0.jaj.zip"), "wb").write(pkg_count)
        extra += "count v1.0 sh count-1.0.jaj.zip {} counts up forever \n".format(len(pkg_count))
    open(os.path.join(dapp, "app.txt"), "w", encoding="utf-8").write(index_text + extra)
    open(os.path.join(dapp, "README.TXT"), "w", encoding="utf-8").write(
        "This folder is the apj app repository.\n"
        "app.txt lists: name version kind file size\n"
        "apj on a networked machine fetches app.txt and the .jaj.zip files below.\n")
    open(os.path.join(djsu, "JAVAOS1.1.UPD.ZIP"), "wb").write(overlay)
    open(os.path.join(djsu, "jsu.txt"), "w", encoding="utf-8").write(
        "version file size\n"
        "v1.1 JAVAOS1.1.UPD.ZIP {} \n".format(len(overlay)))
    open(os.path.join(djsu, "README.TXT"), "w", encoding="utf-8").write(
        "System update archives: JAVAOS<version>.UPD.ZIP, unpacked over /system "
        "by `apj updsys v<version>`.\n")

    print("  apps    : /app empty by design, /repo %d packages, /upd 1 overlay, "
          "docs/app + docs/jsu mirror published"
          % (2 + (1 if pkg_curl else 0) + (1 if pkg_browser else 0)))


def build(args):
    os.makedirs(BUILD, exist_ok=True)
    objs = []

    # --- boot sector -------------------------------------------------
    boot_o = os.path.join(BUILD, "boot.o")
    run(["gcc", "-m32", f"-DKERNEL_SECTORS={KERNEL_SECTORS}", "-c",
         os.path.join(ROOT, "boot", "boot.S"), "-o", boot_o])
    boot_elf = os.path.join(BUILD, "boot.elf")
    run(["ld", "-m", "elf_i386", "-T", os.path.join(ROOT, "boot", "boot.ld"),
         boot_o, "-o", boot_elf])
    boot_bin = os.path.join(BUILD, "boot.bin")
    run(["objcopy", "-O", "binary", boot_elf, boot_bin])

    boot_size = os.path.getsize(boot_bin)
    if boot_size > 512:
        sys.exit(f"boot sector is {boot_size} bytes, limit 512")

    # --- kernel sources ---------------------------------------------
    for name in ("entry.S", "irq.S", "vbe.S"):
        src = os.path.join(ROOT, "kernel", name)
        obj = os.path.join(BUILD, name.replace(".S", ".asm.o"))
        run(["gcc", "-m32", "-c", src, "-o", obj])
        objs.append(obj)

    for name in sorted(os.listdir(os.path.join(ROOT, "kernel"))):
        if not name.endswith(".cpp"):
            continue
        src = os.path.join(ROOT, "kernel", name)
        obj = os.path.join(BUILD, name.replace(".cpp", ".o"))
        run(["g++"] + CFLAGS + ["-c", src, "-o", obj])
        objs.append(obj)

    kernel_elf = os.path.join(BUILD, "kernel.elf")
    run(["ld", "-m", "elf_i386", "-T", os.path.join(ROOT, "kernel", "kernel.ld"),
         "-o", kernel_elf] + objs + ["-L/usr/lib/gcc/x86_64-linux-gnu/11"])

    kernel_bin = os.path.join(BUILD, "kernel.bin")
    run(["objcopy", "-O", "binary", kernel_elf, kernel_bin])

    ksize = os.path.getsize(kernel_bin)
    if ksize > KERNEL_SECTORS * 512:
        sys.exit(f"kernel is {ksize} bytes, exceeds the {KERNEL_SECTORS * 512} byte load window")

    # --- stage rootfs/ (+ compiled .jaj programs) ---------------------
    shutil.rmtree(STAGE, ignore_errors=True)
    os.makedirs(STAGE, exist_ok=True)
    files = []
    rootfs = os.path.join(ROOT, "rootfs")
    if os.path.isdir(rootfs):
        for name in sorted(os.listdir(rootfs)):
            src = os.path.join(rootfs, name)
            if not os.path.isfile(src):
                print(f"  rootfs: skipping non-file {name} (subdirs unsupported)")
                continue
            shutil.copyfile(src, os.path.join(STAGE, name))

    programs = build_user_programs(STAGE)
    for name in sorted(os.listdir(STAGE)):
        path = os.path.join(STAGE, name)
        files.append((name, open(path, "rb").read(), os.path.getmtime(path)))

    # v0.7.5: no FAT12 partition on the hard disk any more - every file, system
    # files included, lives in JAFS.  The FAT12 writer stays for the floppy.
    print("  fat12   : not built (hard disk is all JAFS now)")
    for name, size in programs:
        print(f"  program : {name} ({size} bytes)")

    # --- assemble the raw disk image --------------------------------
    def pad(data, size):
        return data + b"\0" * (size - len(data))

    boot_data = patch_partition_table(open(boot_bin, "rb").read())
    kernel_data = open(kernel_bin, "rb").read()
    head = boot_data + pad(kernel_data, KERNEL_SECTORS * SECTOR)
    if JAFS_LBA * SECTOR < len(head):
        sys.exit("kernel overlaps the JAFS partition")
    with open(IMAGE, "wb") as f:
        f.write(head)
        f.write(b"\0" * (IMAGE_BYTES - len(head)))
    # --- JAFS area (our own filesystem, inside the same disk) -----------
    import jafs as jafslib
    jafs_dir = os.path.join(ROOT, "jafs")
    jafs_tree = os.path.join(BUILD, "jafstree")
    shutil.rmtree(jafs_tree, ignore_errors=True)
    os.makedirs(jafs_tree, exist_ok=True)
    if os.path.isdir(jafs_dir):
        for name in os.listdir(jafs_dir):
            src = os.path.join(jafs_dir, name)
            dst = os.path.join(jafs_tree, name)
            if os.path.isdir(src):
                shutil.copytree(src, dst)
            else:
                shutil.copyfile(src, dst)
    # 1.0: calculator/count ship as apj packages only, so they must not also
    # sit in the JAFS root - `apj install` is the one way in.
    skip_root = {"CALC.JAJ", "COUNT.JAJ", "CURL.JAJ", "BROWSER.JAJ"}
    for name in sorted(os.listdir(STAGE)):          # rootfs + .jaj programs go to JAFS root
        src = os.path.join(STAGE, name)
        if os.path.isfile(src) and name not in skip_root:
            shutil.copyfile(src, os.path.join(jafs_tree, name))

    # --- 1.0: app tree, package repository and the system updater -----
    build_apps_and_packages(jafs_tree)
    try:
        jimg, jstats = jafslib.build_tree(jafs_tree, JAFS_SECTORS, label="NOVAOS JAFS")
        with open(IMAGE, "r+b") as f:
            f.seek(JAFS_LBA * SECTOR)
            f.write(jimg)
        print("  jafs    : LBA {} (+{}), {} of {} blocks used, {} inodes"
              .format(JAFS_LBA, JAFS_SECTORS, jstats["used"], jstats["total_blocks"], jstats["inodes"]))
    except Exception as exc:                          # noqa: BLE001
        print(f"  jafs    : skipped ({exc})")

    # --- floppy image (1.44 MB superfloppy with its own BPB) ------------
    floppy_dir = os.path.join(ROOT, "floppy")
    ffl = []
    if os.path.isdir(floppy_dir):
        for name in sorted(os.listdir(floppy_dir)):
            path = os.path.join(floppy_dir, name)
            if os.path.isfile(path):
                ffl.append((name, open(path, "rb").read(), os.path.getmtime(path)))
    fimg, _, _ = build_fat12(ffl, total_sectors=2880, spc=1, media=0xF0, reserved=1,
                             fat_count=2, root_entries=224, spt=18, heads=2, hidden=0,
                             label=b"NOVAOSFLOPY")
    with open(FLOPPY_IMAGE, "wb") as f:
        f.write(fimg)
    print(f"  floppy  : {FLOPPY_IMAGE} ({len(ffl)} files)")

    # --- CD image (ISO 9660, read through ATAPI) -----------------------
    cd_dir = os.path.join(ROOT, "cdrom")
    if os.path.isdir(cd_dir):
        try:
            import pycdlib
            isoimg = pycdlib.PyCdlib()
            isoimg.new(interchange_level=1, joliet=False)
            for name in sorted(os.listdir(cd_dir)):
                path = os.path.join(cd_dir, name)
                if not os.path.isfile(path):
                    continue
                isoimg.add_file(path, iso_path="/" + to_iso(name))
            isoimg.write(CD_IMAGE)
            isoimg.close()
            print(f"  cdrom   : {CD_IMAGE}")
        except Exception as exc:                      # noqa: BLE001
            print(f"  cdrom ISO skipped: {exc}")

    print(f"  boot    : {boot_size} bytes, kernel: {ksize} bytes")
    print(f"  image   : {IMAGE} ({os.path.getsize(IMAGE)} bytes)")

    # --- optional QCOW2 copy --------------------------------------
    # qemu-img likes to take a file lock, which some network filesystems do not
    # support, so the conversion happens in a temp dir and is then copied over.
    qemuimg = os.environ.get("QEMU_IMG") or shutil.which("qemu-img")
    if not qemuimg:
        # 同一目录里常常只有 qemu-system-i386，没有 qemu-img；别静默跳过，
        # 否则旧的 qcow2 会一直留在磁盘上，看起来像"版本没更新"。
        guess = os.path.join(os.path.dirname(os.environ.get("QEMU_BIN", "")), "qemu-img")
        if os.environ.get("QEMU_BIN") and os.path.exists(guess):
            qemuimg = guess
    if qemuimg and not args.no_qcow2:
        tmpdir = tempfile.mkdtemp(prefix="novaos-")
        try:
            tmp = os.path.join(tmpdir, "novaos.qcow2")
            run([qemuimg, "convert", "-f", "raw", "-O", "qcow2", IMAGE, tmp])
            shutil.copyfile(tmp, QCOW2_IMAGE)
            print(f"  qcow2   : {QCOW2_IMAGE} ({os.path.getsize(QCOW2_IMAGE)} bytes)")
        except Exception as exc:                      # noqa: BLE001
            print(f"  qcow2 **NOT updated** ({exc}) - the file on disk is stale")
        finally:
            shutil.rmtree(tmpdir, ignore_errors=True)
    elif not args.no_qcow2:
        print("  qcow2 **NOT updated** (qemu-img not found) - the file on disk is stale")


def test():
    if shutil.which(QEMU) is None:
        print("QEMU not found, skipping boot test")
        return
    cmd = [QEMU, "-m", "64", "-drive", f"file={IMAGE},format=raw,if=ide,index=0",
           "-boot", "order=c", "-display", "none", "-serial", "stdio", "-no-reboot"]
    if QEMU_SHARE:
        cmd += ["-L", QEMU_SHARE]
    print("  booting in QEMU (Ctrl-A x to quit)...")
    subprocess.run(cmd, input=b"ver\nls\ncat README.TXT\n", timeout=15)


def write_buildstamp():
    """A short stamp baked into the banner so a screenshot proves which build runs."""
    import datetime
    stamp = datetime.datetime.now().strftime("%m-%d %H:%M")
    path = os.path.join(ROOT, "include", "buildstamp.hpp")
    with open(path, "w") as f:
        f.write('#pragma once\n#define NOVA_BUILD_STAMP "%s"\n' % stamp)
    return stamp


def main():
    write_buildstamp()
    parser = argparse.ArgumentParser()
    parser.add_argument("--test", action="store_true", help="boot the image in QEMU")
    parser.add_argument("--no-qcow2", action="store_true", help="skip the QCOW2 copy")
    args = parser.parse_args()
    build(args)
    if args.test:
        test()


if __name__ == "__main__":
    main()
