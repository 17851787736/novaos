PY      ?= python3
QEMU    ?= qemu-system-i386
IMG     := novaos.img

.PHONY: all img run clean

all: img

img:
	$(PY) tools/build.py

run: img
	$(QEMU) -m 64 -drive file=$(IMG),format=raw,if=ide,index=0 \
	        -boot order=c -serial stdio

clean:
	rm -rf build $(IMG)
