# NovaOS

一个从零自研的 32 位 x86 小型操作系统：**自己的引导扇区 + C++ 内核 + 交互式 C++ Shell，
外加 FAT12 文件系统和自己定义的二进制程序格式**。不需要 GRUB、不需要 nasm、不需要 libc，
一条命令编译出可直接引导的 `novaos.img`，在 iOS/iPadOS 的 **UTM（QEMU）** 里启动。

当前版本 **0.2**。

![files](docs/screenshot-files.png)

能 `ls`、`cat`、`stat` 磁盘上的真文件，能 `exec` 自己编译的 `.jaj` 程序：

![jaj](docs/screenshot-jaj.png)

还有一个真的会动的 PS/2 鼠标指针（文本模式下用反显块表示，坐标是像素级的，留给以后的图形模式）：

![mouse](docs/screenshot-mouse.png)

---

## 1. v0.2 相对 v0.1 做了什么

| 需求 | 实现情况 |
| --- | --- |
| PS/2 键鼠驱动加固 | 8042 配置字节读写、`0xAE` 使能键盘口、`0xF4` 使能扫描（带 ACK 重试）、`0xE0/0xE1` 前缀、小键盘映射、`kbd` 诊断命令 |
| 鼠标驱动 | IRQ12 + 从片 PIC 放开、3 字节包协议、溢出丢弃、1.5× 加速、640×400 虚拟像素 → 80×25 文本格叠加显示 |
| 图形基础 | 鼠标坐标/事件/绘制后端已分层（`MouseState` 是像素坐标，绘制函数独立），模式 13h 留到 0.3 |
| FAT12 驱动 | 从 MBR 分区表找到分区 → 读 BPB → 2 份 FAT → 根目录 → 簇链，`ls`/`cat`/`stat`/`fs` |
| ATA PIO 重构 | 通用扇区接口 `ata.read` / `ata.write`（LBA28），超时 / BUSY / ERR / DF 全部回传错误字符串，绝不 panic |
| 构建脚本 | 自动写入带分区表的 MBR、生成 FAT12 分区、把 `rootfs/` 里的文件（以及 `user/*.c` 编译出的 `.jaj`）打进镜像、顺手转 QCOW2 |
| 键盘扩展键乱码 | 小键盘按 NumLock 状态映射成数字或导航键；扫描码表越界保护 |
| RTC 日期 | 补星期（Sakamoto 算法）、12 小时制、BCD 与非法值兜底 |
| 控制台长行花屏 | 所有写入路径统一钳制 `row/col`，光标寄存器永不越界 |
| 加载二进制程序 | 自研 `.jaj` 格式（8 字节头 + 平铺代码 + 函数指针 API），以及 `.jsh` 文本脚本（逐行交给 shell） |

## 2. 目录结构

```
novaos/
├── boot/boot.S            512 字节引导扇区 = MBR，偏移 446 是分区表（构建时写入）
├── boot/boot.ld           链接到 0x7c00，ASSERT 代码段 ≤ 446 字节，签名固定在 510
├── kernel/entry.S         32 位入口：清 .bss → 跑 .init_array → kmain
├── kernel/irq.S           48 个中断桩，统一中断帧
├── kernel/idt.cpp         IDT / PIC 重映射（IRQ2 级联、IRQ12 放开）/ PIT / 异常分发
├── kernel/console.cpp     VGA 文本 + 串口镜像，游标钳制，鼠标叠加层回调
├── kernel/keyboard.cpp    PS/2 键盘：8042 初始化、扫描码表、小键盘、诊断计数
├── kernel/mouse.cpp       PS/2 鼠标：握手、IRQ12、轮询兜底、文本模式绘制
├── kernel/ata.cpp         ATA PIO，LBA28，读写扇区 + 错误上报
├── kernel/fat12.cpp       FAT12 只读：mount / list / stat / read_file
├── kernel/jaj.cpp         .jaj 加载器 + 给用户程序的 API 表
├── kernel/main.cpp        命令表、行编辑、全部 shell 命令
├── kernel/kernel.ld       内核链接到 0x10000
├── include/*.hpp          各模块头文件；include/jaj.h 是给用户程序用的 ABI
├── user/hello.c           示例程序 → 构建成 HELLO.JAJ
├── user/count.c           示例程序：sleep + 轮询按键 → COUNT.JAJ
├── rootfs/                会被打进 FAT12 分区的文件（README.TXT / WELCOME.MSG / DEMO.JSH）
├── tools/build.py         一键构建：汇编 → 编译内核 → 编译 .jaj → 造 FAT12 → 拼镜像 → QCOW2
├── tools/run-qemu.sh      本地 QEMU 启动脚本
└── docs/                  截图
```

## 3. 磁盘布局

```
LBA 0            引导扇区（我们的 MBR；分区表在偏移 446，类型 0x01 = FAT12）
LBA 1  .. 200    内核（引导扇区用 BIOS EDD 读 200 个扇区到 0x10000）
LBA 201 .. 2047  空
LBA 2048 .. 6143 FAT12 分区（2 MiB）：1 个保留扇区 + 2 份 FAT（各 12 扇区）+ 224 项根目录 + 数据区
LBA 6144 ..      空（镜像总共 8 MiB）
```

关键点：**引导代码不再硬编码分区位置**，内核启动后读 MBR 分区表拿到起始 LBA，
所以分区挪位置只要构建脚本同步改就行。

FAT12 参数：512 B/扇区、1 扇区/簇、2 份 FAT、224 个根目录项、4057 个簇（≈1.98 MiB 数据区）。
只支持根目录下的 8.3 文件名（`README.TXT`、`HELLO.JAJ`），不支持子目录和长文件名 —— 这是 0.2 的范围。

## 4. 编译

只需要 `gcc / g++ / ld / objcopy`：

```bash
python3 tools/build.py             # 生成 novaos.img + novaos.qcow2
python3 tools/build.py --no-qcow2  # 只要 raw 镜像
python3 tools/build.py --test      # 构建后无头启动，串口回放 ver/ls/cat
QEMU_IMG=/path/to/qemu-img python3 tools/build.py
```

想往镜像里加文件：把文件丢进 `rootfs/`，重新构建即可（8.3 名字，不能有子目录）：

```
rootfs/
├── README.TXT
├── WELCOME.MSG
└── DEMO.JSH         # 脚本：ver / echo / ls / cat
```

想加自己的程序：在 `user/` 下写 `xxx.c`，实现 `int _start(JajApi* api)`，构建后会变成 `XXX.JAJ`。

## 5. 在 iOS / iPadOS 上启动（UTM）

> iOS 不允许 App 直接虚拟化别人的系统，正确形态是 **UTM（基于 QEMU）里跑**。

1. 安装 UTM（App Store 的 UTM SE，或侧载带 JIT 的完整版）。
2. **新建 → 模拟（Emulate）→ 架构 x86_64**（x86_64 机器完全兼容 32 位 guest 代码）。
3. 内存 128–256 MB；驱动器：**IDE 接口 → 磁盘映像 → 导入 `novaos.qcow2`**。
4. 启动顺序把硬盘放第一，删掉 CD-ROM；**不要开 UEFI**（必须 Legacy BIOS / SeaBIOS）。
5. **输入设备选 PS/2 键盘 + PS/2 鼠标，勾上「强制 PS/2」（Force PS/2）。**

第 5 条是 v0.1 踩过的大坑：如果 UTM 把 USB 键盘以 USB HID 方式交给 guest，我们的 8042 控制器
照样应答、`0xF4` 也能 ACK，但**永远收不到扫描码** —— 表现就是 `nova>` 后面打不出字。
v0.2 加了 `kbd` 命令专门诊断：`events: 0 scancode(s)` 基本就是这个原因；
鼠标不动时 `mouse` 命令会显示 `0 packet(s)`，同理。

桌面端（QCOW2 或 raw 二选一）：

```bash
qemu-system-i386 -m 64 -drive file=novaos.qcow2,format=qcow2,if=ide -boot order=c -serial stdio
qemu-system-i386 -m 64 -drive file=novaos.img,format=raw,if=ide,index=0 -boot order=c -serial stdio
```

## 6. Shell 命令

| 命令 | 作用 |
| --- | --- |
| `help` | 列出全部命令 |
| `clear` | 清屏（`Ctrl-L` 也行） |
| `echo <text>` | 原样输出，支持双引号 |
| `ver` | 版本、编译器、内核起止地址、构建时间 |
| `uptime` | 节拍数与秒数（PIT 100 Hz） |
| `mem` | 内核/堆/栈/VGA 内存布局 |
| `cpu` | CPUID 厂商、品牌串、特性位 |
| `dev` | 已驱动设备清单（含 ATA / FAT12 / PS2 aux） |
| `date` | RTC 时间 + 星期（处理 BCD / 12 小时制 / 非法值） |
| `color <0-15>` | 改文字颜色 |
| `history` | 最近 8 条命令 |
| `peek <addr>` | dump 64 字节内存 |
| `beep [ms]` | PC 喇叭 |
| `banner` | 重印横幅 |
| `ls` | **列出 FAT12 根目录：名字、大小、日期、时间** |
| `cat <file>` | **打印文本文件（自动跳过 CR）** |
| `stat <file>` | **大小、修改时间、首簇、属性** |
| `fs` | **FAT 几何参数 + ATA 状态** |
| `sect <lba> [n]` | **原始扇区十六进制 dump（越界打印 ATA 错误而不是崩）** |
| `exec <file> [args]` | **运行 `.jaj` 程序或 `.jsh` 脚本** |
| `sh <file.jsh>` | **运行命令脚本** |
| `kbd` | **8042 状态、扫描码计数、扫描是否使能；没输入时提示「强制 PS/2」** |
| `mouse` | **IRQ 次数、包数、像素坐标、按键状态、初始化结果** |
| `reboot` / `poweroff` | 重启 / 关机 |
| `fault` | 故意除零，演示异常现场 |

小技巧：命令名找不到且带扩展名时会直接按文件执行 —— `HELLO.JAJ` 等同 `exec HELLO.JAJ`，
`README.TXT` 等同 `cat README.TXT`。

## 7. `.jaj` 程序格式与 ABI

8 字节文件头，后面是平铺的机器码（链接地址 0x200008）：

```
offset 0  char   magic[4]     = "JAJ1"
offset 4  uint32 entry_rva    相对于 0x200000 的入口偏移（构建脚本从 _start 符号取）
offset 8  ...    code...      链接参数 -Wl,-Ttext=0x200008
```

内核把它整块加载到 `0x200000`，校验 magic，然后调用 `0x200000 + entry_rva`，原型：

```c
int _start(JajApi* api);
```

`JajApi` 是一张函数指针表（`include/jaj.h` 与 `include/jaj.hpp` 必须保持一致）：

```c
typedef struct JajApi {
    void     (*putc)(char c);
    void     (*puts)(const char* text);
    int      (*getkey)(void);      /* 非阻塞：没有按键返回 -1 */
    void     (*clear)(void);
    uint32_t (*ticks)(void);       /* 100 Hz 节拍 */
    void     (*sleep_ms)(uint32_t ms);
    int argc;
    char** argv;                   /* argv[0] 是程序名 */
} JajApi;
```

示例（`user/hello.c`）：

```c
#include "jaj.h"

int _start(JajApi* api) {
    api->puts("hello from a .jaj program\n");
    api->sleep_ms(300);
    return 0;
}
```

目前是**内核态直接调用**（ring 0，没有用户态隔离），所以程序写坏内存照样会崩；
等 0.3 加了 TSS + ring 3 + `int 0x80` 再把程序关进隔离区。

`.jsh` 更简单：纯文本，一行一条命令，`#` 开头是注释，逐行交给 shell 执行（最多嵌套 4 层）：

```
# DEMO.JSH
ver
echo hello from a script
ls
```

## 8. 技术细节

**ATA PIO（`kernel/ata.cpp`）**：LBA28，`0x1F0` 端口组。每次读写先等 BSY 清零（带 2,000,000 次自旋上限），
再检查 ERR/DF 并把错误寄存器拼成 `"read: DRQ timeout [04]"` 这样的字符串。
写操作末尾发 `FLUSH CACHE (0xE7)`。所有失败都返回 `false` + `last_error()`，由命令打印，**不会 panic**。

**FAT12（`kernel/fat12.cpp`）**：读 MBR 偏移 446 的分区表 → 读 BPB（校验 512 B/扇区）→
把第一份 FAT 读进 8 KiB 缓冲 → 根目录 14 个扇区线性扫描 → 12 位簇链
（`offset = cluster * 1.5`，奇数簇取高 12 位）。`read_file` 按簇边界分段读扇区，
最后一簇只读到真正需要的扇区数，不会踩坏调用者的缓冲区。

**鼠标（`kernel/mouse.cpp`）**：`0xA8` 开辅口 → 读改配置字节（开 bit1 辅中断、清 bit5 辅时钟）→
`0xFF` 复位 → `0xF6` 默认参数 → `0xF3 100` 采样率 → `0xF4` 开数据上报。
初始化全程 `cli`（否则 IRQ12/IRQ1 会把 ACK 字节当数据吃掉，握手直接失败）。
3 字节包：`bit3` 标记包首、`0xC0` 溢出位丢弃整包、`bit0/1/2` 左右中键。
shell 等待按键的循环里还有 `mouse.poll()` 轮询兜底，防止某些控制器丢中断边沿。

**键盘（`kernel/keyboard.cpp`）**：读 8042 配置字节（开键盘中断、开翻译、清时钟禁止位），
`0xAE` 使能键盘口，`0xF4` 使能扫描（`0xFA` 超时重发一次），`0xED` 写 LED。
`0xE0/0xE1` 前缀消费掉，小键盘 0x47–0x53 按 NumLock 映射成数字或导航键，查表前判 `make < 88`。

**RTC 星期**：Sakamoto 公式（处理闰年），`date` 输出 `weekday: Saturday`；月份/日为 0 时打印 `?`。

**控制台**：`putc()` 入口先钳制 `row/col` 再写显存，`sync_cursor()` 里再钳一次，
所以就算有人直接改内部状态，光标寄存器也不会指到 0xB8000 之外。
另外 `con.set_overlay_erase()` 让鼠标叠加层在每次输出前先恢复被遮住的字符 ——
否则打印出来的行会被指针吃掉一个字。

## 9. 踩过的坑（都修了，记下来免得重犯）

1. **UTM 没勾「强制 PS/2」**：8042 一切正常、`0xF4` 也 ACK，但永远没有扫描码。`kbd` 命令就是为此加的。
2. **初始化时中断抢 ACK**：键盘/鼠标握手靠轮询 `0xFA`，可 IRQ1/IRQ12 同时在读 `0x60`，ACK 随机丢 → 握手失败。
   解决：初始化阶段 `cli`，结束再 `sti`。
3. **`0xE8` 命令要带数据字节**：只发 `0xE8` 不发参数，下一个字节（`0xF4`）会被鼠标当成分辨率，
   数据上报永远开不起来。0.2 干脆不发 `0xE8`，用默认分辨率。
4. **BPB 卷标长度**：`bpb[43:54] = b"NO_NO_NAME  "`（12 字节）把 512 字节的引导扇区悄悄撑成 513，
   整份 FAT 表错位一个字节，`ls` 永远是 0 个文件。教训：切片赋值先数清楚字节数。
5. **`-no-pie -static`**：不加这两个参数，`objcopy -O binary` 会带出 2 MB 的 ELF 空洞；
   而且入口不一定是 `_start`（编译器会先排别的函数），所以入口偏移从 `nm` 符号表里读。
6. **引导扇区再也长不大**：`.text` 358 字节 + 64 字节分区表后只剩 90 字节余量，
   `boot.ld` 里 `ASSERT(SIZEOF(.text) <= 446)` 超界时直接构建失败。

## 10. 下一步（0.3 候选）

- VGA 模式 13h（320×200×256）或 VBE 线性帧缓冲，鼠标指针换成真正的像素绘制
- FAT12 写入（新建/删除/覆盖），`rootfs` 支持子目录
- 用户态：TSS + ring 3 + `int 0x80`，`.jaj` 程序跑在 ring 3，崩溃只杀进程不杀内核
- 分页 + 简单堆（slab）
- `.jaj` 支持重定位/符号表，程序之间能互相调用库函数

## 11. 已知限制

- 无分页、无多核、无 ACPI 解析；`poweroff` 依赖 QEMU/Bochs 的 ACPI 端口
- FAT12 只读、只有根目录 8.3 名字（不支持长文件名/子目录）
- `.jaj` 程序跑在内核态（ring 0），没有内存保护
- 只支持 VGA 文本和 ASCII，没有中文字库
- 只在 QEMU（SeaBIOS）上实测通过

---

**别把 `novaos.img` 写到真机硬盘上** —— 它只有 8 MiB，却会覆盖目标磁盘的引导记录。
只在 UTM / QEMU / VirtualBox 之类的虚拟机里玩。
