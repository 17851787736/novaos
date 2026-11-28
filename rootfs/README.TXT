NovaOS 0.4 - FAT12 partition readme
===================================

This file lives on the FAT12 partition that tools/build.py generated
from the rootfs/ directory of the source tree.

How it works
  boot sector (LBA 0)        our own MBR, partition table at offset 446
  kernel (LBA 1..400)        flat 32-bit binary loaded by the boot sector
  FAT12 partition (LBA 2048) 2 MiB, 1 sector per cluster, 2 FATs
  JAFS partition (LBA 8192)  1 MiB, our own filesystem (see jinfo/jls)

New in 0.4
  help               paged: 8 commands per screen, Enter for next page
  lang zh            switch the UI to Chinese (auto graphics 640x480x32)
  lang en            back to English
  jls / jcat / jstat JAFS: our own filesystem, UTF-8 names, read + write
  jwrite TEST.TXT hi create a file right from the shell
  jmkdir / jrm       directories and deletion

Try these commands
  ls                 list files (this listing)
  cat README.TXT     print this file
  stat WELCOME.MSG   size / timestamp / first cluster
  fs                 FAT geometry and ATA status
  exec HELLO.JAJ     run the compiled user program
  DEMO.JSH           run a script: ver, echo, ls
  gfx on / demo      linear framebuffer 640x480x32
  floppy / fls       drive A and its FAT12 superfloppy
  cdls / cdcat       the ISO9660 CD
  sound / wav SOUND.WAV / mp3 TONE.MP3   SB16 audio
  kbd / mouse        PS/2 diagnostics

Adding files
  drop them into rootfs/ and rebuild. Names must fit 8.3
  (up to 8 characters, optional .EXT up to 3). Subdirectories are
  not copied yet. JAFS has no 8.3 limit: put anything into jafs/.
