NovaOS 0.2 - FAT12 partition readme
===================================

This file lives on the FAT12 partition that tools/build.py generated
from the rootfs/ directory of the source tree.

How it works
  boot sector (LBA 0)      our own MBR, partition table at offset 446
  kernel (LBA 1..200)      flat 32-bit binary loaded by the boot sector
  FAT12 partition (LBA 2048)  2 MiB, 1 sector per cluster, 2 FATs

Try these commands
  ls                 list files (this listing)
  cat README.TXT     print this file
  stat WELCOME.MSG   size / timestamp / first cluster
  fs                 FAT geometry and ATA status
  exec HELLO.JAJ     run the compiled user program
  exec COUNT.JAJ     count with sleeps, any key aborts
  DEMO.JSH           run a script: ver, echo, ls
  kbd / mouse        PS/2 diagnostics

Adding files
  drop them into rootfs/ and rebuild. Names must fit 8.3
  (up to 8 characters, optional .EXT up to 3). Subdirectories are
  not copied yet in 0.2.
