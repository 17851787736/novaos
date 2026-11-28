#!/usr/bin/env python3
"""NovaOS build script.

Produces novaos.img: a raw, bootable disk image (MBR boot sector + raw kernel).
No nasm, no GRUB, no libc required - only gcc/binutils/objcopy.

    python3 tools/build.py            # build the image
    python3 tools/build.py --test     # build + boot it in QEMU over serial
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
IMAGE = os.path.join(ROOT, "novaos.img")
QCOW2_IMAGE = os.path.join(ROOT, "novaos.qcow2")

KERNEL_SECTORS = 200              # 200 * 512 = 100 KiB reserved for the kernel
IMAGE_BYTES = 8 * 1024 * 1024     # 8 MiB raw disk

CFLAGS = [
    "-m32", "-std=c++17", "-ffreestanding", "-fno-exceptions", "-fno-rtti",
    "-fno-pic", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
    "-Os", "-Wall", "-Wextra", "-Wno-unused-parameter", "-I", os.path.join(ROOT, "include"),
]

QEMU = os.environ.get("QEMU_BIN", "qemu-system-i386")
QEMU_SHARE = os.environ.get("QEMU_SHARE", "")


def run(cmd):
    print("  $", " ".join(cmd))
    subprocess.run(cmd, check=True)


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

    size = os.path.getsize(boot_bin)
    if size > 512:
        sys.exit(f"boot sector is {size} bytes, limit 512")

    # --- kernel sources ---------------------------------------------
    for name in ("entry.S", "irq.S"):
        src = os.path.join(ROOT, "kernel", name)
        obj = os.path.join(BUILD, name.replace(".S", ".o"))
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
    print(f"  boot sector: {size} bytes, kernel: {ksize} bytes")

    # --- assemble the raw disk image --------------------------------
    def pad(data, size):
        return data + b"\0" * (size - len(data))

    boot_data = open(boot_bin, "rb").read()
    kernel_data = open(kernel_bin, "rb").read()
    with open(IMAGE, "wb") as f:
        f.write(pad(boot_data, 512))
        f.write(pad(kernel_data, KERNEL_SECTORS * 512))
        f.write(b"\0" * (IMAGE_BYTES - 512 - KERNEL_SECTORS * 512))
    print(f"  image: {IMAGE} ({os.path.getsize(IMAGE)} bytes)")

    # --- optional QCOW2 copy --------------------------------------
    # qemu-img likes to take a file lock, which some network filesystems do not
    # support, so the conversion happens in a temp dir and is then copied over.
    qemuimg = os.environ.get("QEMU_IMG") or shutil.which("qemu-img")
    if qemuimg and not args.no_qcow2:
        tmpdir = tempfile.mkdtemp(prefix="novaos-")
        try:
            tmp = os.path.join(tmpdir, "novaos.qcow2")
            run([qemuimg, "convert", "-f", "raw", "-O", "qcow2", IMAGE, tmp])
            shutil.copyfile(tmp, QCOW2_IMAGE)
            print(f"  qcow2: {QCOW2_IMAGE} ({os.path.getsize(QCOW2_IMAGE)} bytes)")
        except Exception as exc:                      # noqa: BLE001
            print(f"  qcow2 conversion skipped: {exc}")
        finally:
            shutil.rmtree(tmpdir, ignore_errors=True)


def test():
    if shutil.which(QEMU) is None:
        print("QEMU not found, skipping boot test")
        return
    cmd = [QEMU, "-m", "64", "-drive", f"file={IMAGE},format=raw,if=ide,index=0",
           "-boot", "order=c", "-display", "none", "-serial", "stdio", "-no-reboot"]
    if QEMU_SHARE:
        cmd += ["-L", QEMU_SHARE]
    print("  booting in QEMU (Ctrl-A x to quit)...")
    subprocess.run(cmd, input=b"ver\nmem\nhelp\n", timeout=10)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--test", action="store_true", help="boot the image in QEMU")
    parser.add_argument("--no-qcow2", action="store_true", help="skip the QCOW2 copy")
    args = parser.parse_args()
    build(args)
    if args.test:
        test()


if __name__ == "__main__":
    main()
