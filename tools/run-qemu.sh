#!/bin/sh
# Boot novaos.img in a desktop QEMU window (build first: python3 tools/build.py).
set -e
cd "$(dirname "$0")/.."
exec qemu-system-i386 -m 64 \
    -drive file=novaos.img,format=raw,if=ide,index=0 \
    -boot order=c -serial stdio "$@"
