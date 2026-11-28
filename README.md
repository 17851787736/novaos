# NovaOS

一个从零自研的 32 位 x86 小型操作系统：**自己的引导扇区 + C++ 内核 + 交互式 C++ Shell**，
不需要 GRUB、不需要 nasm、不需要 libc，一条命令就能编译出可直接引导的 `novaos.img`，
在 iOS/iPadOS 的 **UTM（QEMU）** 里启动。

![boot](docs/screenshot-boot.png)

![shell](docs/screenshot-shell.png)

---

## 1. 它现在能做什么

- 自己写的 MBR 引导扇区：A20、BIOS EDD 读盘、进入保护模式、跳转内核
- 32 位 freestanding C++ 内核（`-ffreestanding -fno-exceptions -fno-rtti`）
- GDT/IDT、PIC 重映射、PIT 100 Hz 系统节拍、IRQ0/IRQ1
- 30+ 个异常入口保护，出错打印寄存器现场并停机（`fault` 命令可现场触发除零）
- VGA 80×25 彩色字符终端（含滚动、光标、颜色），同时镜像到 COM1 串口
- PS/2 键盘驱动（扫描码集 1、Shift/Caps/Ctrl、方向键、扩展键）
- C++ 运行时支持：`.init_array` 静态构造、`operator new/delete`（bump 分配器）
- Shell：命令表、带引号分词、命令行编辑、上下键历史、Ctrl-C / Ctrl-L

## 2. 目录结构

```
novaos/
├── boot/boot.S          512 字节引导扇区（唯一必须放磁盘 LBA 0 的东西）
├── boot/boot.ld         把引导扇区固定链接到 0x7c00，签名固定在偏移 510
├── kernel/entry.S       32 位内核入口：清 .bss、跑静态构造、调用 kmain
├── kernel/irq.S         48 个中断桩（异常 + IRQ），统一压一个中断帧
├── kernel/idt.cpp       IDT、PIC、PIT、异常分发
├── kernel/console.cpp   VGA 文本终端 + 串口
├── kernel/keyboard.cpp  PS/2 键盘（扫描码 → ASCII/功能键），串口输入兜底
├── kernel/main.cpp      内存布局、命令表、行编辑、各条命令实现
├── include/*.hpp        hw（端口 I/O）、console、keyboard、idt、kstd
├── kernel/kernel.ld     内核链接到物理 0x10000，导出 __bss/__init_array 边界
├── tools/build.py       一键构建（汇编 → 编译 → 链接 → objcopy → 拼镜像）
├── novaos.img           已构建好的可引导镜像（8 MiB 原始磁盘，raw）
├── novaos.qcow2         同一镜像的 QCOW2 版本（384 KiB，UTM 里优先用这个）
└── docs/                运行截图
```

## 3. 编译

只需要 `gcc / g++ / ld / objcopy`（任何 Linux 或装了 binutils 的 macOS 均可）：

```bash
python3 tools/build.py          # 生成 novaos.img，并顺带转出 novaos.qcow2
python3 tools/build.py --test   # 生成并用 QEMU 无头启动，串口回放
python3 tools/build.py --no-qcow2   # 只要 raw 镜像
```

`novaos.qcow2` 由 `qemu-img convert -f raw -O qcow2` 生成（机器上没有 `qemu-img` 时会自动跳过，
也可以用 `QEMU_IMG=/path/to/qemu-img python3 tools/build.py` 指定路径）。

或者：

```bash
make          # 同 build.py
make run      # 桌面 QEMU 直接开图形窗口跑
make clean
```

产物固定只有 512 B 引导扇区 + 约 10 KiB 内核，被放进 8 MiB 的原始镜像里（其余是空白扇区，
方便 BIOS/UTM 识别成 IDE 硬盘）。

## 4. 在 iOS / iPadOS 上启动（UTM）

> 前提说明：iOS **不允许** App 直接虚拟化别人的操作系统，所以"在 iOS 上跑自研 OS"的正确形态是
> **UTM（基于 QEMU 的模拟器）里跑**。UTM SE（App Store 免费）和侧载的完整版 UTM 都能引导本镜像；
> 完整版带 JIT，速度明显更快。

1. 安装 UTM（App Store 搜 `UTM SE`，或用 AltStore 侧载完整版 UTM）。
2. **新建虚拟机 → 模拟（Emulate）→ 架构选 `x86_64`**（QEMU 的 x86_64 机器同样能引导 32 位内核代码）。
3. 内存给 **128–256 MB** 就够（32 位无分页内核用不满）。
4. 驱动器：**新建 → 接口 IDE → 类型「磁盘映像」→ 从文件导入 `novaos.qcow2`**
   （QCOW2 是 UTM 原生推荐的格式：只有 384 KiB，支持快照和稀疏增长；用 raw 的 `novaos.img` 也能启动）。
5. 启动顺序：把这块硬盘放到第一位，删掉/禁用 CD-ROM。
6. 系统设置里**不要开 UEFI**（选 Legacy BIOS / SeaBIOS），否则我们的 MBR 不会被引导。
7. 启动虚拟机，看到 `NovaOS loader 0.1` → `Loading kernel at 0x10000...` → `nova>` 提示符。

键盘：UTM 自带屏幕键盘即可输入；外接蓝牙键盘后方向键、`Ctrl-C`、`Ctrl-L` 都能用。
如果模拟太慢，把 UTM 的「CPU 数量」设为 1、关掉调试日志即可。

桌面端调试同理（QCOW2 / raw 二选一）：

```bash
qemu-system-i386 -m 64 -drive file=novaos.qcow2,format=qcow2,if=ide -boot order=c -serial stdio
qemu-system-i386 -m 64 -drive file=novaos.img,format=raw,if=ide,index=0 -boot order=c -serial stdio
```

## 5. Shell 命令

| 命令 | 作用 |
| --- | --- |
| `help` | 列出全部命令 |
| `clear` | 清屏（`Ctrl-L` 也行） |
| `echo <text>` | 原样输出，支持双引号 |
| `ver` | 版本、编译器、内核起止地址、构建时间 |
| `uptime` | 节拍数与秒数（PIT 100 Hz 实测） |
| `mem` | 内核/堆/栈/VGA 的内存布局 |
| `cpu` | CPUID 厂商、品牌串、特性位 |
| `dev` | 当前内核驱动的设备清单 |
| `date` | 读 CMOS RTC（BCD/12 小时制都已处理） |
| `color <0-15>` | 改文字颜色 |
| `history` | 最近 8 条命令 |
| `peek <addr>` | 十六进制 dump 64 字节（试试 `peek 0x10000` 看内核开头） |
| `beep [ms]` | PC 喇叭发声（PIT 通道 2） |
| `banner` | 重印开机横幅 |
| `reboot` | 复位（8042 0xFE，失败则三重故障兜底） |
| `poweroff` | ACPI 关机 |
| `fault` | 故意除零，演示异常保护与寄存器现场 |

## 6. 技术细节

**引导**：MBR 在 LBA 0，内核从 LBA 1 起连续存放。引导扇区先开 A20，探测 `int 13h AH=41h` 的 EDD 支持，
用 `AH=42h` 的磁盘地址包逐扇区读 200 个扇区到 `0x10000`（每读一个扇区把 DAP 段值 +0x20，
顺便避开 64 KiB 边界），然后 `lgdt` + `CR0.PE` + 远跳转到 `pm_start`。
没有 CHS 回退，是为了把整个引导压进 512 字节（EDD 在 SeaBIOS、UTM、现代固件上都是标配）。

**内存布局**：

```
0x00000000 - 0x0009FFFF  低端内存（IVT/BDA/EBDA 由 BIOS 使用）
0x00010000 - ~0x023400   内核：.text / .rodata / .data / .init_array / .bss（含 64 KiB 堆）
0x00090000               内核栈顶，向下增长
0x000B8000               VGA 文本显存（80×25 个 16 位单元）
```

**中断**：`irq.S` 为 0–47 号向量各生成一个桩，统一把 `vector/error` 规范化后进 `isr_common`，
保存 8 个通用寄存器 + 4 个段寄存器，再交给 `irq_dispatch`。异常打印
`#DE/#GP/#PF...` 名称、错误码、EIP、CS、EFLAGS 与四个通用寄存器后 `hlt`；IRQ0 累加节拍，IRQ1 读 `0x60` 扫描码。

**C++ 运行时的三个坑（都已处理）**：
1. 没有 `libc`：`-ffreestanding`，自己实现 `strlen/strcmp/parse_u32` 等；
2. 文件作用域对象（如 `Console con`）的构造函数在 `.init_array` 里，裸机不会自动调用 →
   `entry.S` 手动遍历 `.init_array` 逐个 `call`，否则 `con` 的显存指针是 0，屏幕一片黑；
3. `new/delete` 必须存在才能用类 → 实现全局 `operator new/delete`，从 64 KiB 的 `.bss` 池里 bump 分配。

**为什么用 32 位而不是长模式**：i686 保护模式省掉分页/PAE、省掉 4 级页表，代码量小一个数量级，
在 iOS 的 TCG 模拟下也快得多；QEMU 的 x86_64 机器完全兼容 32 位 guest 代码。

## 7. 下一步可以怎么加

- **加命令**：在 `kernel/main.cpp` 的 `kCommands[]` 里加一行 `{"名字","用法","说明",函数}` 即可
- **加异常/中断**：`irq.S` 里加桩 → `idt.cpp` 里填 IDT → `irq_dispatch` 里分发
- **分页**：在 `entry.S` 之后建 4 级/2 级页表，把内核映射到高半区（`0xC0000000`）
- **堆**：把 bump 分配器换成 free-list 或 slab
- **文件系统**：先接 ATA PIO 读扇区，再做 FAT16/自定义 FS
- **用户态**：TSS + `iret` 到 ring 3 + `int 0x80` 系统调用
- **图形**：切 VGA 模式 13h 或 VBE，做像素画布和简单窗口

## 8. 已知限制

- 无分页、无多核、无 ACPI 解析；`poweroff` 依赖 QEMU/Bochs 的 ACPI 端口
- 无文件系统、无用户态、无网络
- 只支持 VGA 文本和 ASCII；没有中文字库
- 仅在 QEMU（SeaBIOS）上实测通过；实体机 `dd` 写盘有风险，不建议拿真机做实验
- 引导只走 EDD，极老的 486 级 BIOS 可能不认（那种机器请自行加 CHS 回退）

---

**别把 `novaos.img` 写到真机硬盘上** —— 它只有 8 MiB，却会覆盖目标磁盘的引导记录。
只在 UTM / QEMU / VirtualBox 之类的虚拟机里玩。
