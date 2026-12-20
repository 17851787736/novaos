# NovaOS

一个从零自研的 32 位 x86 小型操作系统：**自己的引导扇区 + C++ 内核 + 交互式 C++ Shell，
外加 FAT12 文件系统、VBE 线性帧缓冲、软驱/光驱/声卡驱动和自己定义的二进制程序格式**。
不需要 GRUB、不需要 nasm、不需要 libc，一条命令编译出可直接引导的 `novaos.img`，
在 iOS/iPadOS 的 **UTM（QEMU）** 里启动。

官网 <https://17851787736.github.io/novaos/>，**0.1 到 1.0 每个版本都能在浏览器里直接跑**
（页面把镜像 gzip 后交给 v86 的 WebAssembly 模拟器，不装东西、不上传）：
<https://17851787736.github.io/novaos/play.html?v=v1.0>

当前版本 **1.0**：**第一个正式版 —— 有了包管理器和账号系统**，桌面上多了第三个窗口：计算器。
`apj` 联网从网站上的 `/app`、`/jsu` 两个包目录抓 `.jaj.zip` 包（先缓存进 `/APJDO`，再解到 `/app/sh` 或 `/app/graphical`），
`apj updsys v<ver>` 用 `/upd` 里的整包覆盖 `/system`；`usr add` / `su` / `whoami` 管三级账号
（admin / user / guest），只有 admin 能用 `apj`，来宾和普通用户会被 `apj: permission denied (admin only)` 挡住。
系统目录新开 `/system/app/` 专门放第三方 app，`/app/sh/` 放命令行程序、`/app/graphical/` 放图形程序。

**1.1 第二轮（软件库，开发中）做的是装软件这件事本身**：

- `apj` 变成能查、能装、能卸的东西：`apj search <关键词>`、`apj info <app>`（各版本、大小、装没装）、
  `apj installed`（名字/版本/类型/落盘路径/CRC32）、`apj local`（磁盘上真实有什么，和登记表对不上的半截安装一眼能看出来）、
  `apj remove <app>`（删文件 + 注销登记）。
- 每个包解压前先校验 `manifest.txt`：`name`/`version`/`kind` 必须和索引写的一致，`kind` 只能是 `sh` 或 `graphical`，
  `entry` 必须是 `.JAJ`。对不上就拒绝安装，不再「下错包也照装」。
- `/system/app/installed.txt` 从三列变成五列（`name/version/kind/path/crc32`），旧的只有三列的行照样能读。
- **`curl` 是一个普通的软件包**，装在 `/app/sh/CURL.JAJ`：`curl <url>`、`-i`（带头）、`-I`（只要头）、
  `-o <文件>`、`-v`。它跑在 `.jaj` 沙箱里，靠这轮新加的 5 个内核调用上网（`http_get` / `http_head` / `file_write` / `file_read` / `net_up`）。
- **`browser` 是第一个图形软件包**（`/app/graphical/BROWSER.JAJ`）。桌面第 4 个图标和 `F5` 都会检查它装没装，
  没装就提示 `apj install browser`。窗口本身由内核画：地址栏 + 正文 + 状态行，纯文字渲染
  （HTML 标签丢掉、`<br>/<p>/<div>/<li>` 变成换行、`&mdash;` 之类实体解码、`<script>/<style>` 整段跳过），
  不加载图片、不执行 JavaScript。翻页用 ↑↓/PgUp/PgDn，回车重新加载，地址栏可以直接改。

![browser](docs/screenshot-11-browser.png)

![browser scrolled](docs/screenshot-11-browser-scroll.png)

- 修掉三个「小东西」：**`.jaj` 程序原来被加载到 `0x200000`，那正好是 `kernel.bss` 的起点**——
  每跑一个用户程序都在覆盖内核自己的清零区，小程序碰巧落在没人用的缓冲里所以看着正常，这是最坏的一种 bug；
  现在加载地址挪到 `0x400000`。**时钟每秒读几百次 CMOS**（`paint()` 每重绘一块都调 `draw_topbar()`，
  而 `rtc_hour_min()` 会自旋等 RTC 的「更新中」位），改成每秒缓存一次、只有分钟真的变了才重绘那 5 个字符格。
  **关掉窗口后键盘就没了**（`Esc` 或点 × 之后焦点停在 -1），改成自动交给还开着的、最上面那个窗口。

**上一轮（1.1 网卡）**：现在不只有 virtio-net，还认 Intel 82540EM（`e1000`，
QEMU `-device e1000`、VMware/VirtualBox 都用它）；地址不再写死成 `10.0.2.15`，
`net up` 走 DHCP 拿 IP/掩码/网关/DNS/租期，`net static` 手工配，`net dns <host>` 真的去查 A 记录，
`net get http://域名/路径` 能按名字上网。顺手修掉一个从 1.0 就在的隐蔽 bug：
以太网会把短帧垫到 60 字节、再挂 4 字节 CRC，一个裸 TCP ACK 到驱动手里像是「6 字节数据」，
把序号记账带偏，于是 HTTP 响应被当成乱序丢掉——表现就是小文件必然抓不到、大文件偶尔能成。

![dhcp](docs/screenshot-11-net-state.png)

![net get](docs/screenshot-11-net-http.png)

0.9 是桌面能用了。`gui on` 切到 800×600×32 双缓冲桌面，`gui off` 回文本终端；
桌面上两个真快捷方式（**文件管理器**、**终端**），点开是可拖动、可关闭的窗口；
根目录 `app/`（放程序）和 `system/`（放内核与机器配置）在构建镜像时就写进 JAFS；
开机第一屏是 NovaOS 自己的徽标（`N O V A   O S` 方块字标）。

0.7.1 只调整中文的范围：**文本 shell 全部回到英文，中文只留两处** —— `help zh` 的中文命令页，
和图形桌面（顶栏、任务栏、窗口标题、窗口内容、终端窗口里的内建输出）。
原来的 `lang zh` 整屏汉化连同 `lang` 命令一起删掉，`i18n.cpp` / `i18n.hpp` 也不在了。

0.6 的能力：双缓冲（后备缓冲放 `0x00400000`，`present()` 一次 blit 上屏）、800×600×32 模式、`gfx off` 干净返回 VGA 文本模式。

0.4 的能力：`help` 自动分页（每屏 8 条、回车翻页）、**JAFS 自制文件系统（可读可写）**、**中文界面（16×16 点阵字库，可中英切换）**。

![help](docs/screenshot-zh-help.png)

![jafs](docs/screenshot-jafs.png)

中文不是贴图：汉字按 16×16 点阵逐点画进 640×480×32 的线性帧缓冲，
文件名是 UTF-8，所以 `jls` 里能直接列出 `说明.TXT`。

底层图形是 0.3 打下的：线性帧缓冲 640×480×32，16 色调色条、8×16 点阵字体、射线与方波，全是我们自己算的像素。
`font` 命令能把 96 个 ASCII 字形铺成一页看着玩：

![font](docs/screenshot-font.png)

![files](docs/screenshot-files.png)

能 `ls`、`cat`、`stat` 磁盘上的真文件，能 `exec` 自己编译的 `.jaj` 程序：

![jaj](docs/screenshot-jaj.png)

还有一个真的会动的 PS/2 鼠标指针（文本模式下用反显块表示，坐标是像素级的，留给以后的图形模式）：

![mouse](docs/screenshot-mouse.png)

![desktop](docs/screenshot-desktop-07.png)

![files window](docs/screenshot-files-window-07.png)

![terminal window](docs/screenshot-terminal-window-07.png)

![help zh](docs/screenshot-help-zh.png)

![back to text](docs/screenshot-back-to-text-07.png)

![boot emblem](docs/screenshot-boot-emblem-07.png)

---

## 1.0 第一个正式版：apj 包管理器 + 账号系统 + 计算器

0.9 的桌面上只有文件管理器、终端、文件查看器三个窗口，程序只能靠构建时写进镜像。
1.0 把"装东西"和"换个人用"这两件事补上，同时给桌面加了第三个能算数的窗口。

![desktop 1.0](docs/screenshot-10-desktop.png)

![apj install](docs/screenshot-10-apj.png)

![usr add](docs/screenshot-10-usr-add.png)

![calc advanced](docs/screenshot-10-calc-advanced.png)

### apj：联网装包、缓存、升级系统

- **仓库在网站上**：`docs/app/` 放应用包（`app.txt` + `calc-1.0.jaj.zip` 这种包体），
  `docs/jsu/` 放系统更新包（`jsu.txt` + `JAVAOS1.1.UPD.ZIP`）。内核这边默认镜像地址
  `http://10.0.2.2:8000`（QEMU user networking 的宿主），可以在 `/system/apj.cfg` 里用
  `url=` 改成别的地址。
- 联网链路是内核自己写的：网卡驱动 + ARP/IPv4/UDP/TCP + DHCP + DNS + HTTP/1.0 GET，
  全轮询无中断。`net` 打印状态，`net up` 跑 DHCP，`net get <url>` 直接抓一段正文。
- **两张网卡都认**：先找 virtio-net（PCI `1AF4:1000`/`1041`，legacy virtqueue），
  再找 Intel 82540EM（`8086:100E`，QEMU `-device e1000`、VMware/VirtualBox 都给这张）。
  `net` 那行会告诉当前用的是哪个驱动。
- **地址不再写死**：`net up` 发 DHCPDISCOVER/REQUEST，拿回 IP、掩码、网关、DNS 和租期；
  `net static <ip> <mask> <gw> [dns]` 手工配；`net down` 丢掉租约；`net dns <host>`
  走 DNS 查 A 记录（实测 `example.com -> 172.66.147.243`）。`http_get` 在没配置时
  会自己先跑一次 DHCP，所以 `apj` 不必先手动 `net up`。
- 实测（QEMU user networking）：`net: leased 10.0.2.15/255.255.255.0  gw 10.0.2.2` /
  `dns 10.0.2.3  lease 86400s`，随后 `net get http://10.0.2.2:8000/docs/app/app.txt` 拿回 140 B。
- **修掉一个 1.0 就存在的隐蔽 bug**：以太网把短帧补齐到 60 字节并附 CRC，一个裸 TCP ACK
  到了驱动手里像是「6 字节数据」，把序号记账带偏，于是响应被当成乱序丢掉——症状是
  小文件必然抓不到、大文件偶尔能成。现在每帧都按自己的 IP 总长裁掉填充。
- `apj update` 取 `<base>/app/app.txt` 写进 `/repo/index.txt`，顺手把 `jsu.txt` 拉下来；
  装包时先看 `/repo` 有没有本地包体，没有就 `<base>/app/<file>` 下载进 **`/APJDO`** 再解包。
  实测：`apj: downloaded count-1.0.jaj.zip -> /APJDO (4476 B)`，
  `apj: count installed -> /app/sh v1.0`（`count` 这个包只存在于网页上，专门用来验联网路径）。
- **`/app` 初始是空的**：镜像里只有 `app/sh`、`app/graphical` 两个空层，装完才有东西；
  包体解出来的 `.jaj` 落进 `/app/<kind>/`，同时登记进 `/system/app/installed.txt`
  （`name<TAB>version<TAB>kind`）。
- **`/APJDO` 是下载缓存**：下载的包体和 `app.txt` / `jsu.txt` 都堆在这，从不自动清理，
  `apj clean` 才逐文件删掉（实测 `apj: removed 4 file(s) from /APJDO`，再 `jls /APJDO` 是 empty）。
- `apj install calc` 取最新版本（按版本号比较），`apj install v1.0 calc` 钉住老版本；
  版本不存在说 `no such version: v9.9`，包不存在说 `no such app: nope`，全是英文。
- `apj updsys v1.1` 找 `JAVAOS1.1.UPD.ZIP`：`/APJDO` 缓存 → `/upd/` 本地 → 再从网页下载，
  解出的整包覆盖 `/system`（`.upd.zip` 就当普通 zip 看，里面是 `version.txt`、`boot.cfg`）。
- 没有网卡时 `apj` 回退到镜像自带的 `/repo`（开机那行会灰字打
  `net: no ethernet controller - apj falls back to /repo`），网页体验页（v86）就是这条路。
- 版本信息：`cat /system/version.txt` → `NovaOS 1.0`，`apj version` → `apj 1.0 - NovaOS 1.0 package manager`。


### 文件关联：/system/assoc.txt

- 以前文件管理器里回车，什么文件都丢给文本查看器——`.jaj` 打开是一堆乱码。现在打开方式由
  `/system/assoc.txt` 决定，一行 `扩展名 处理方式`，注释用 `#`：

  ```
  txt viewer      # 文本查看器
  jaj exec        # 内核直接把镜像装进去跑
  jsh shell       # 逐行丢给命令表执行
  wav sound       # 走 SB16 播放（mp3 同）
  ```

- 认不出的扩展名一律按 `viewer` 处理，所以 `assoc.txt` 丢了也不会把文件「打不开」，
  内核里带一份同样的默认表，开机会打印 `assoc: 12 rule(s) from /system/assoc.txt`。
- 三条命令：`assoc` 列出当前表，`assoc set <ext> <viewer|exec|shell|sound>` 改一行并写回文件，
  `assoc reload` 重新读盘。`open <file>` 按同一张表打开文件，命令行和桌面行为一致。
- `.jaj` 从桌面打开走的是内核的加载器：`open /HELLO.JAJ` → `open: /HELLO.JAJ -> exec`，
  程序输出直接落在桌面终端窗口里（`jaj_set_output` 把 putc 重定向过去），退出码单独一行。
- 二进制文件（wav/mp3 之类）如果被强制用文本查看器打开，查看器会说
  `（二进制文件，文本查看器读不了…）`，而不是肯出乱码。

### 账号：admin / user / guest

- 账号表落在 `/system/users.txt`，一行一个 `name:level:hash`，`level` 是
  `admin` / `user` / `guest`，`hash` 是 FNV-1a 32 位十六进制（空密码写 `-`）。
  第一次开机表不存在就自动装 `admin`（无密码）和 `guest`，默认登录 `admin`。
- `usr add <name>` 连问三句：密码、确认密码、权限等级。密码直接回车就是不设密码，
  这时先弹一条黄色警告 `warning: no password typed - the account will have no password`，
  再问 `type YES or NO (Enter = YES)`，回车默认 YES 继续建号。
- `usr list` 列出所有账号和当前是谁；`su <name>` 切账号；`whoami` 报当前身份。
  切到 `guest` 或普通用户后 `apj` 一律拒绝（`apj: permission denied (admin only)`），
  只有 `admin` 能装包、能改系统。

### 计算器：命令行一个，桌面一个

- `/app/sh/CALC.JAJ` 是命令行计算器，语法是 `calc <算式>`（也可以装好后直接跑 `.jaj`）：
  支持 `+ - * / % ^`、括号、`sqrt()`、`abs()`、`sqr()`，乘方右结合、非整数指数走 exp/ln 近似。
  数字格式化是自己写的（整数直接打，超过 2^31 走 `1.234567890e+18` 科学记数）。
  `calc (1+2)*3^2` 打 `27`。
- 桌面第三个图标「计算器」打开的是手机式窗口：上面一行算式、中间结果、4×5 键盘
  （`C ( ) /` / `7 8 9 *` / `4 5 6 -` / `1 2 3 +` / `0 . = 退格`），右上角
  「高级 开/关」按钮一点，顶上多出 `sqrt ^ % abs` 一排。键盘也能直接输入（Tab 切高级，
  `C` 或 `c` 清空，`s` 插 `sqrt(`，`a` 插 `abs(`，回车求值），所以 qemu 里不发鼠标也能算。

---

## 0.9 桌面能用了：焦点、目录、查看器

0.8 把画面变快了，但窗口还是三块"画上去的板子"：键盘永远只喂终端，文件管理器只能看根目录，
看不到文件里面是什么。0.9 补上这三件事。

- **焦点与层叠**：每个窗口有自己的一条记录（选中行、滚动位置），点击任意窗口把它提到最上层并
  接管键盘；被压在下面的窗口标题栏变暗、终端里那个光标方块也不再闪。点桌面空白处则收回焦点。
- **键盘跟着焦点走**：终端窗口收字符、回车跑命令；文件管理器收方向键（上下选行、Home/End、
  翻页）、回车进入目录或打开文件、退格/左键回到上一级；查看器收上下键翻页。
- **文件管理器真的能走目录**：维护一个当前路径 `g_dir` 和一个 40 条的目录缓存，非根目录顶部
  多出一行 `.. 上一级`；右侧一列显示大小（B / K），行数超出窗口时右边出现滚动条。
- **第三个窗口：文件查看器**：回车打开文件，读进 8 KiB 缓冲，按 `'\n'` 切行、按窗口宽度硬折行
  （英文尽量在空格处断，中文按 16 像素格子断），底部状态栏写文件名、大小和操作提示。
  文件超过 8 KiB 或读不出来时明确写出原因，不会假装是空文件。
- **Esc 终于能用**：`sendkey esc` 一直送来的是 ASCII 27，键盘表把它当控制字符塞进了输入缓冲，
  所以 0.8 的 `if (k == KeyEsc)` 从来没命中过。这次在扫描码 0x01 处直接 `push(KeyEsc)`：
  Esc 关掉当前焦点窗口，没有窗口时退出桌面。
- 顺带把 0.7 起就错的横幅修了（`N O V A   O S   0 . 7` 写死在开机方块字标里），并重跑
  `tools/genfont16.py`，新加的界面汉字（点击 / 窗口 / 键盘 / 翻页 …）都有字形了（278 个）。

操作：点图标开窗 → 点列表行选中 → 再点一次进入/打开 → 任务栏两个按钮切焦点 → Esc 逐层关窗。

![files 09](docs/screenshot-files-09.png)

![viewer 09](docs/screenshot-viewer-09.png)

![focus 09](docs/screenshot-focus-09.png)

![ver 09](docs/screenshot-ver-09.png)

## 0.8 图形变快：只刷脏的那几块

0.7 之后桌面开始"微微吃力"，原因不是内存不够，而是 `present()` 每帧把 1.9 MB 的
800×600×32 后备缓冲整屏拷进显存。0.8 把这条路换成**脏矩形刷新**：

- 后备缓冲（`0x00400000`）旁边挂一张 16×16 像素的脏格位图（50×38 = 1900 格，约 1.9 KiB）；
  `pixel / fill_rect / draw_char / draw_glyph16 / restore / clear / scroll_up` 每写一次就把覆盖到的格子标脏；
- `present()` 只把脏格合并成连续矩形逐条 blit，写完清空脏位图，并把本次**字节数与矩形数**记下来；
- 桌面侧另有一份"损坏矩形"列表：开窗、关窗、拖动、输入、翻页只把受影响的矩形交给
  `paint()`，`paint()` 用 `set_clip()` 把整屏绘制裁到该矩形里重画，漏标就整屏兜底；
- 顶栏时钟不再每秒重画整条，只在分钟变化时刷时间那 8 个字符格（`Rect{(g_w-50)/8*8-8, 0, 64, 16}`）。

实测（QEMU 6.2，`-m 64`，IDE 第二通道主盘）：

```text
nova> fps
desktop  : text mode
frames   : 177 repaint(s) since the desktop opened
presents : 422 present(s) total
last blit: 2048 bytes in 2 rectangle(s)
full frame: 1920000 bytes (800x600x32)  -> last frame was 0% of that
```

也就是一帧只搬 2 048 字节（整屏的 0.1%），静态桌面的开销基本只剩鼠标指针那一小块。

`mem` 也重写了，顺带把"到底给了多少内存"摆到台面上：

```text
nova> mem
ram      : cmos 0x30/31 = 64512 KiB above 1 MiB, 0x34/35 = 768 x 64 KiB above 16 MiB
ram total: 64 MiB installed (BIOS-reported, same number the VM was started with)
...
backbuf  : 0x00400000 .. 0x009C2C00 (800x600x32, fixed physical)
bss      : parked at 0x00200000 so it cannot touch the VGA window
paging   : off - every byte above is identity mapped; extra RAM is
           head-room for future buffers, not something we grow into yet
```

内存大小走 CMOS `0x30/0x31`（1 MiB 以上、单位 KiB，封顶 `0xFF00`）加 `0x34/0x35`（16 MiB 以上、64 KiB 块），
不用 BIOS。原先试过 `int 15h / E801` 走实模式跳板，结果那次调用把内核卡死（shell 再也不打印），
所以 `kernel/vbe.S` 里的跳板保留但只在 `int 10h` 路径上用，`E801` 撤掉。

![desktop 08](docs/screenshot-desktop-08.png)

![files window 08](docs/screenshot-files-08.png)

![fps](docs/screenshot-fps-08.png)

![mem](docs/screenshot-mem-08.png)

## 0.75 整盘只剩 JAFS：0.7.5 干了什么

0.7.1 的盘在 DiskGenius 里是这个样子：主分区(0) FAT12 2.0 MB、主分区(1) Unknown 1.0 MB（标识 `4A`）、
后面还空着 3.0 MB，而且**没有活动分区**——BIOS 那套老规矩会拒绝启动。
更要紧的是系统文件还躺在 FAT12 里，JAFS 只是个"盘尾小抽屉"。

0.7.5 把这张表重画了：

| 项 | 0.7.1 | 0.7.5 |
| --- | --- | --- |
| MBR 条目 | 两条：`0x01` FAT12 @2048/4096、`0x4A` JAFS @8192/2048 | **只有一条**：`0x80` `0x4A` @2048/**14336** |
| 活动标志 | 无（DiskGenius：没有活动扇区无法启动） | 条目 0 `flag=0x80`，唯一的可启动分区 |
| 硬盘上的 FAT12 | 2 MiB，装系统文件 | **不建了**：`fat12: no partition (the whole disk is JAFS, see below)` |
| JAFS 容量 | 1 MiB / 2048 块 | **7 MiB / 14336 块**（1 MiB 老区 + 3 MiB 空闲 + 中间空档全并进来） |
| 系统文件在哪 | FAT12 的根目录 | JAFS 的 `/app`、`/system`、`文档/`、`说明.TXT` |
| 单文件上限 | 71,168 B | **8 MiB**（`kMaxBlocks = 16523`） |

JAFS 顺势升到 **v3**：

- 超级块 `version=3`；布局 `0` 超级块 / `1..24` inode 表 / `25..28` 位图 / `data_start = 29`；
- 位图按 `ceil(总块数 / 4096)` 给，每 512 B 管 4096 块；内核侧 `bitmap_` 扩到 8 KiB（`kBitmapMaxBlocks = 16`），
  挂载时多块读、卸载时多块写，容量上限 65536 块 = 32 MiB；
- inode 里把原来的 `reserved` 字段（偏移 124）改成 **双间接指针**：
  `kDirectBlocks = 11` / `kIndirectSpan = 128` / `kDoubleSpan = 16384` → 最大 16523 块 ≈ 8 MiB；
- 写路径支持到 8 MiB：先分配双间接表块、写完数据再退役旧链，旧链三级回收。

实测（QEMU，同一块 8 MiB IDE 盘）：

```text
fat12: no partition (the whole disk is JAFS, see below)
jafs : partition 1 @ LBA 2048 (0x4a), "NOVAOS JAFS", 14336 blocks (7168 KiB), 179 used, 157 free
fs   : app/ ok, system/ ok (3 entries in app/) (4 entries in system/)
```

- MBR 字节读回：`entry0 flag=80 type=4a lba=2048 len=14336`，条目 1–3 全空，签名 `55aa`；
- `ls` 列出的根目录是 JAFS 的：`app/` `system/` `文档/` `说明.TXT` `README.TXT` `SOUND.WAV` `TONE.MP3` `WELCOME.MSG` `JAFS.TXT` `COUNT.JAJ` `HELLO.JAJ` `DEMO.JSH`；
- `fs` 打 `disk: all JAFS v3 (no FAT partition)`，`data starts at block 29`；
- 为了验双间接，临时塞过一个 2.6 MB 的 `BIG.BIN`（5388 块，全走双间接），
  `jcheck: 18 file(s), all CRC-32 match` 通过，然后删掉；
- 收尾 `jcheck: 17 file(s), all CRC-32 match - no corruption`。

也踩了一个新坑（写进第 9 节）：**内核 BSS 长大以后跨过了 `0xA0000`**。
0.7.5 给 JAFS 加了 66 KB 的块链数组和 8 KB 位图，`.bss` 从 `0x35000` 一路铺到 `0xca000`，
正好盖住 VGA 文本缓冲（`0xB8000`）和视频窗口 —— 结果屏幕上的字把自己的 `VbeInfo` 结构写成了 `0xFFFF`，
表现成 `gfx info` 报 `video -1 KiB, mode 0xffff, fb 0xffffffff`、`gui on` 报 `gfx: BIOS refused mode 0xffff`。
修法是 `kernel.ld` 里把 `.bss` 直接放到 `0x200000`（NOBITS 不占镜像字节，也不用管加载），
低 640 KiB 留给 BIOS 和 VGA，桌面立刻回到 `mode 0x0f02 -> 800x600x32, fb 0xfd000000`。

![jafs only](docs/screenshot-jafs-only-075.png)

![desktop 075](docs/screenshot-desktop-075.png)

`ver` 补上了 v0.7.1 与 v0.7.5 两行历史：

![boot 075](docs/screenshot-boot-075.png)

---

## 0.7 的桌面

```text
nova> gui on          # 打开桌面（也可以 gui on files / gui on term 直接带窗口）
nova> gui off         # 关掉桌面，回到这个文本终端
```

桌面结构：

- 顶栏：徽标、版本、CMOS 时钟，右边是 `退出` 和关机按钮
- 桌面：两个快捷方式 `文件管理器` / `终端`（单击图标或点任务栏都能开）
- 中文只在图形界面和 `help zh` 里：shell 的报错、`ls`/`ver`/`banner` 一律英文
- 窗口：标题栏可拖动、右上角 `x` 关闭，内容按 8×16 字符格对齐
- 终端窗口自带内建命令：`help` `ver` `ls` `app` `system` `files` `term` `clear` `gui off`

文件布局（构建时由 `jafs/` 目录生成进 JAFS 分区，内核只读校验）：

```text
/app/       files.app  term.app  README.TXT     ← 程序
/system/    KERNEL.SYS boot.cfg version.txt LOGO.TXT   ← 内核与机器配置
```

旧的磁盘如果没有这层目录，启动会打印 `fs: app/ MISSING`，按提示 `jmkdir app` / `jmkdir system` 即可。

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

## 1.1 v0.3 相对 v0.2 做了什么

| 需求 | 实现情况 |
| --- | --- |
| 图形 | Bochs/QEMU **dispi VBE**（端口 `0x1CE/0x1CF`）+ PCI BAR0 拿线性帧缓冲，运行时切 640×480×32 并**能切回 VGA 文本**；`Gfx` 单例负责清屏/像素/矩形/线/字符/保存恢复，控制台变成双后端（80×25 文本 / 80×30 图形），鼠标指针在图形模式下改用 8×12 像素箭头 |
| 软盘驱动 | 82077 FDC（`0x3F0-0x3F7`）+ ISA DMA ch2，1.44 MB / 18 扇区 / 2 磁头 / 80 柱面；复位后必须用 `SENSE INTERRUPT` 取结果，否则永远等不到中断 |
| 光盘驱动 | ATAPI PIO（四个 IDE 位置自动探测）+ `READ(12)`；上面套一层 ISO9660（PVD、根目录记录、目录项遍历、路径查找） |
| 声卡 | Sound Blaster 16（`0x220`）：DSP reset 握手、mixer 版本、单周期 8-bit 单声道 DMA ch1，缓冲区在物理 `0x60000` |
| WAV 播放 | 自己写 RIFF 解析（只认 PCM），8/16-bit、单/双声道统一转成 8-bit 无符号单声道再喂给 SB16 |
| MP3 播放 | **minimp3**（CC0 单头文件）编进内核，`MINIMP3_ONLY_MP3` + 关 SIMD；浮点解码后压成 8-bit 单声道走同一条 DMA 路径 |
| 文件系统通用化 | 新增 `SectorDevice` 抽象，FAT12 变成「给什么设备就读什么设备」，主盘/软盘（superfloppy，BPB 在 LBA0）/光盘（2048→512 视图）共用一个驱动 |
| 构建脚本 | 除 `novaos.img`/`novaos.qcow2` 之外再产出 `novaos.flp`（FAT12 软盘）和 `novaos.iso`（ISO9660 光盘） |

**MP4 播放推迟到 0.4**：MP3 的帧解码已经够占内存和算力，MP4 还要 H.264 + 音频同步 + YUV→RGB，
留到有分页和更大堆之后再上。

## 1.25 v0.5：JAFS 独立分区

0.4 的 JAFS 虽然有自己的超级块和 inode，位置却是写死在 `kJafsLba = 8192` 的"盘尾裸区"，
MBR 分区表里没有它，所以它天然绑着 FAT12 那套主轴布局，想挪分区就得改代码。

0.5 把它变成真正的一块分区：

| 改动 | 说明 |
| --- | --- |
| MBR 长出第二条 | 条目 1 = `0x01` FAT12（LBA 2048 / 4096 扇区），条目 2 = `0x4A` JAFS（LBA 8192 / 2048 扇区），由 `tools/build.py` 一起写入 |
| `Jafs::mount_auto()` | 内核读 MBR，按类型 `0x4A` 找到 JAFS 分区，取其起始 LBA 与长度再挂载；表里没有这一条（老镜像）才退回写死的 LBA |
| 不依赖 FAT12 | JAFS 只调用 `blk_read/blk_write`，不读 BPB、不碰 FAT 表、不碰簇链；FAT12 驱动同样不知道 JAFS 存在 |
| FAT12 选表更严 | 之前是"第一个非空条目"，现在优先挑类型 `0x01`，避免两条分区并存时选错 |
| `disk` 打印分区表 | 逐条列出类型、起始 LBA、扇区数，`0x01` 标注 FAT12、`0x4A` 标注 JAFS；开机行改成 `jafs: partition @ LBA 8192 (2048 sectors, MBR part type 0x4A)` |

`disk` 现在会把 MBR 分区表逐条列出来：

![partitions](docs/screenshot-partitions.png)

中文模式下 `jls` 直接列出 JAFS 里的 `文档/` 与 `说明.TXT`：

![jafs partition](docs/screenshot-partition-jafs.png)

实测（QEMU，IDE 第二通道主盘）：

* 正常盘：`jafs: partition @ LBA 8192 (2048 sectors, MBR part type 0x4A)`，`jls/jcat/jwrite/jrm` 全通；
* **把整块 FAT12 分区（4096 扇区）写成全零**：启动行变成 `fat12: not mounted (unsupported sector size)`，
  而 JAFS 依然 `mounted`，`jls` 照常列出三个文件 —— 这就是"不依赖 FAT12"的证据；
* 手动删掉 MBR 里的 `0x4A` 条目：回退成 `fixed LBA (no MBR entry)`，老镜像仍能挂载。

## 1.26 JAFS v2：它比 FAT12 强在哪

0.5 里的 JAFS 升到 v2（128 B inode、96 个、位图在 block 25、数据从 block 26 起），
不是为了"更大"，而是为了给出一组 FAT12 给不了的东西：

| 能力 | JAFS v2 | FAT12 |
| --- | --- | --- |
| 文件名 | UTF-8，最长 **55 字节**（约 18 个汉字），大小写不敏感比较 | 8.3，8 字节名 + 3 字节扩展名 |
| 单文件上限 | **71,168 B**：11 个直接块 + 1 个间接块（128 个指针），`jstat` 会把"`+ N via indirect block`"打出来 | 受簇链与 FAT 表容量限制，且要连续寻链 |
| 完整性 | 每个文件 inode 里存 **CRC-32**；`jcheck` 全盘校验，`jcat` 读到坏数据直接报 `file is corrupt (CRC mismatch)` | 没有任何校验，坏一块静默返回坏数据 |
| 时间 | RTC 真实 mtime（`rtc_unix()` 算真 Unix 时间），`jls` 显示 `MM-DD HH:MM` | 目录项只有日期，没有精确时间 |
| 写入顺序 | **先写数据块和新链 → 再回收旧链 → 最后落 inode**，崩在中间时磁盘上仍是旧文件，不会出现半截文件 | 改 FAT 表与目录项，掉电容易半截 |
| 目录 | 目录本身也是文件，条目是 u32 inode 号，没有 224 项上限 | 根目录固定 224 项 |
| 独立分区 | MBR 类型 `0x4A`，与 FAT12 各管各的 | — |

新增两条命令：

* `jcheck` —— 遍历所有普通文件，按块流式计算 CRC-32 与 inode 里存的比，输出 `N file(s), all CRC-32 match` 或列出第一个坏文件名；
* `jput <fat12 file> <jafs path>` —— 把 FAT12 分区里的文件整块读进内存再写进 JAFS，顺便验证间接块写入路径（`jput tone.mp3 /tone.mp3` 会写出 56 块 + 1 个间接块）。

![jafs v2](docs/screenshot-jafs-v2.png)

实测（QEMU）：

* `jls` 带日期与大小，`文档/`、`说明.TXT` 名称完整；
* `jput tone.mp3 /tone.mp3`（28,282 B，56 块）→ `jstat` 显示 `blocks: 31..41 + 45 via indirect block`，`jcheck` 全部通过；
* `jrm /tone.mp3` 后 `jinfo` 的剩余块精确回到 2017（直接块 + 间接块都回收干净）；
* 手工把 `说明.TXT` 数据区某一个字节改成 `X`：`jcheck` 报 `1 bad (first: 说明.TXT)`，`jcat` 打印 `file is corrupt (CRC mismatch)`；
* 老镜像（JAFS v1 的 96 B inode）会在挂载时明确报 `JAFS v1 image - rebuild the disk (builder writes v2)`，而不是读到垃圾。

## 1.2 v0.4 相对 v0.3 做了什么

| 需求 | 实现情况 |
| --- | --- |
| `help` 一次放不完 | 改成 **每页 8 条**，页尾提示「按回车继续下一页，按 q 退出」，中文界面下提示也同步汉化 |
| 自制文件系统 | **JAFS**（NovaOS Archive File System）：512 B 块、96 B inode、每文件 12 个直接块（6 KiB）、块位图、UTF-8 文件名、目录项就是 inode 号；**可读可写**，支持 `jls/jstat/jcat/jwrite/jmkdir/jrm` |
| 更多驱动 | 磁盘不再绑死 IDE：**ATA（四个槽位全探测）+ AHCI/SATA（PCI 010601，PRDT DMA）+ virtio-blk（legacy virtqueue）**，谁应答就用谁；FAT12 与 JAFS 统一走 `blk_read/blk_write`。新增 `disk`（后端/自检/可写性）与 `pci`（设备清单）命令；键鼠新增幽灵字节过滤与卡键限流 |
| 中文汉化 | 控制台支持 UTF-8 解码，图形模式用 **16×16 点阵中文字库**（从 Noto Sans CJK 烤出来的子集，220 字形、约 13 KiB）绘制，`lang zh` 一键切换（自动切 640×480×32 图形模式），`lang en` 切回英文 |

中文界面效果（命令名英文、描述中文，每页 8 条）：

![zh](docs/screenshot-zh-help.png)

JAFS 里的中文文件名、中文文件内容都能正常显示：

![jafs](docs/screenshot-jafs.png)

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
├── kernel/gfx.cpp         图形绘制原语 + 16 色 VGA 调色板 + 8×16 字体渲染
├── kernel/vbe.cpp         dispi VBE：PCI 找显卡、BAR0、切/退 640×480×32
├── kernel/floppy.cpp      82077 FDC + ISA DMA ch2（1.44 MB）
├── kernel/cdrom.cpp       ATAPI PIO：IDENTIFY PACKET、PACKET + READ(12)
├── kernel/iso9660.cpp     ISO9660：PVD、根目录、查找、读文件
├── kernel/sound.cpp       SB16：DSP、mixer、单周期 8-bit DMA
├── kernel/wav.cpp         RIFF/PCM 解析 + 统一转 8-bit 单声道
├── kernel/mp3.cpp         minimp3 封装（含 freestanding 的 memcpy/memset/memmove）
├── kernel/third_party/    minimp3.h（CC0）
├── kernel/jafs.cpp        JAFS：超级块 / inode / 位图 / 目录 / 读写
├── kernel/i18n.cpp        语言切换（zh 会自动切到图形控制台）
├── kernel/jaj.cpp         .jaj 加载器 + 给用户程序的 API 表
├── kernel/main.cpp        命令表、行编辑、全部 shell 命令
├── kernel/kernel.ld       内核链接到 0x10000
├── include/font16x16.hpp  tools/genfont16.py 生成的中文点阵（只含源码里用到的字）
├── include/*.hpp          各模块头文件；include/jaj.h 是给用户程序用的 ABI
├── user/hello.c           示例程序 → 构建成 HELLO.JAJ
├── user/count.c           示例程序：sleep + 轮询按键 → COUNT.JAJ
├── rootfs/                会被打进 FAT12 主盘分区的文件（含 SOUND.WAV / TONE.MP3 音频测试素材）
├── floppy/                会被打进 novaos.flp 的文件（FLOP.TXT）
├── cdrom/                 会被打进 novaos.iso 的文件（CDTEST.TXT）
├── jafs/                  会被打进 JAFS 分区的文件（说明.TXT / JAFS.TXT / 文档/示例.TXT）
├── tools/genfont.py       用 PIL 把 TTF 烤成 8×16 点阵 → include/font8x16.hpp
├── tools/genfont16.py     扫描源码里的中文 → 16×16 点阵 → include/font16x16.hpp
├── tools/jafs.py          JAFS 镜像生成器（build.py 调它）
├── tools/shim/            freestanding 用的 stdlib.h / string.h 垫片（给 minimp3）
├── tools/build.py         一键构建：汇编 → 编译内核 → 编译 .jaj → 造 FAT12 → 拼镜像 → QCOW2
├── tools/run-qemu.sh      本地 QEMU 启动脚本
└── docs/                  截图
```

## 3. 磁盘布局

```
LBA 0            引导扇区（我们的 MBR；分区表在偏移 446）
                   条目 1：flag 0x80（活动）、类型 0x4A = JAFS，LBA 2048，14336 扇区
                   条目 2–4：空
LBA 1  .. 400    内核（引导扇区用 BIOS EDD 读 400 个扇区到 0x10000；不依赖活动标志，直接读）
LBA 401 .. 2047  空
LBA 2048 .. 16383 分区 1（唯一）= JAFS v3（7 MiB = 14336 个 512 B 块）
                   块 0 超级块 / 1..24 inode 表 / 25..28 位图 / 29 起数据区
                   （镜像总共 8 MiB，整盘一块分区，再没有 FAT12）
```

另外两个副盘由同一条构建命令生成：

```
novaos.flp   1.44 MB superfloppy：BPB 直接在 LBA 0，没有 MBR（FAT12，media 0xF0，18 扇区/道）
novaos.iso   ISO9660（interchange level 1，无 Joliet）：CDTEST.TXT，2048 字节/扇区

JAFS 在 MBR 里是**唯一**一条（类型 `0x4A`、flag `0x80`），起始 LBA 与长度都从分区表读。
```

关键点：**引导代码不再硬编码分区位置**，内核启动后读 MBR 分区表拿到起始 LBA，
所以分区挪位置只要构建脚本同步改就行。

FAT12 参数：512 B/扇区、1 扇区/簇、2 份 FAT、224 个根目录项、4057 个簇（≈1.98 MiB 数据区）。
只支持根目录下的 8.3 文件名（`README.TXT`、`HELLO.JAJ`），不支持子目录和长文件名 —— 这是 0.2 的范围。

## 4. 编译

只需要 `gcc / g++ / ld / objcopy`：

```bash
python3 tools/build.py             # 生成 novaos.img + novaos.qcow2 + novaos.flp + novaos.iso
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
| `mem` | CMOS 报的总内存 + 内核/堆/栈/后备缓冲布局 |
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
| `gfx [on\|off\|info]` | **切图形 640×480×32 / 回文本模式 / 打印模式与帧缓冲地址** |
| `fps` | 刷新统计：上一帧搬了多少字节、合并成几个矩形 |
| `demo` | **画 16 色调色条、文字、射线、方波、边框（验证绘制原语）** |
| `font` | **铺一页 96 个 ASCII 字形（验证点阵字体）** |
| `floppy` | **初始化 FDC、报告驱动器与 FAT12 superfloppy 挂载结果** |
| `fls` / `fcat` / `fstat` | **列 / 打印 / 查看软盘上的文件** |
| `cdprobe` | **四个 IDE 位置的 ATAPI 探测原始状态（排查光盘用）** |
| `cdinfo` / `cdls` / `cdcat` | **ISO 卷信息 / 列根目录 / 按路径打印文件（支持 `DOCS/HELLO.TXT`）** |
| `sound` | **SB16 是否就绪、DSP 版本、mixer 状态** |
| `wav <file>` | **播放磁盘上的 PCM WAV** |
| `mp3 <file>` | **用 minimp3 解码并播放 MP3（受 48 KiB 读缓冲限制，约 3–5 秒素材）** |
| `jinfo` | **JAFS 超级块：块大小、总块/空闲块、inode 使用数、卷标** |
| `jls [dir]` | **列出 JAFS 目录（支持 `/文档` 这种路径，中文名照常显示）** |
| `jstat <file>` | **inode 号、类型、字节数、占用块号、mtime** |
| `help zh` | **中文命令页：切到 640×480×32 图形控制台画 16×16 汉字，翻完自动回文本模式** |
| `jcat <file>` | **打印 JAFS 文本文件（UTF-8 + 中文）** |
| `jwrite <file> <text>` | **新建或覆盖一个文本文件（分配块、更新位图）** |
| `jmkdir <dir>` / `jrm <file>` | **建目录 / 删文件（回收块与 inode）** |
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

## 9.0 起不来时先看这四行

开机横幅下面这几行就是自检结果，出错时不用猜：

```
 pci 0:0 8086:1237 cl=60000        <- 主板芯片组（i440fx）
 pci 2:0 1234:1111 cl=30000        <- 显卡；1234:1111 才是 Bochs/QEMU 标准 VGA
 disk: ide (primary master) ok      <- 磁盘挂在哪；也可能是 ahci / virtio-blk
 vbe: available mode 0xf01         <- 图形模式
```

- `disk: NONE - no usable disk: no IDE, no AHCI, no virtio-blk`：三种后端都没应答，
  说明磁盘挂成了 USB/SCSI/NVMe，SeaBIOS 能启动它但内核摸不到（换 IDE/AHCI/virtio 即可）。
- `disk: ide (secondary master) ok` / `ahci` / `virtio-blk`：当前用的是哪一个后端。
  老版本只认第一通道主盘，磁盘挂在第二通道时会出现 `reset error`。
  驱动会依次试 `主/从 × 第一/第二` 四个槽位，四个都没有就说明磁盘被挂成了
  SCSI / USB / virtio，SeaBIOS 能启动它，但内核的 ATA 端口读写碰不到它。
  UTM 里把驱动器接口改回 **IDE** 即可。
- `vbe: missing mode 0x0`：显卡不是 Bochs/QEMU VBE（`cl=30000` 但 id 不是
  `1234:1111`，例如 Cirrus `1013:00b8`）。中文界面必须走 640×480×32 图形，
  所以 UTM 的显示卡要选 **VGA**，不要 Cirrus / virtio-gpu。
- `fat12 / jafs: not mounted`：先看 `ata:` 那行的槽位对不对。
- `pci` 只列出前 12 个功能，够判断磁盘/显卡在哪一类设备上了。

## 9.04 开机满屏问号：找到真凶了

不是键盘卡住，是**串口输入通道**。COM1 后面没接终端时，UART 会一直报"有数据"，
读出来全是 `0xFF`。0.1–0.3 的输入行把这堆字节当普通字符原样画出来，字形是空的，
所以"看起来正常"；0.4 加了 UTF-8 解码，`0xFF` 组成不了合法序列，控制台就每个给它画一个
`?` —— 一开机就是十几个到几十个问号，而且没人碰键盘。

修法两层：

- `Keyboard::get()` 的串口分支丢掉 `0x00 / 0xFF`，这类字节不当作输入；
- `read_line` 解 UTF-8 时校验续字节：孤立的续字节（或序列里混进非续字节）直接丢弃，
  不再让它变成 `?`。

验证：往串口灌 12 个 `0xFF` 再发 `ver`，修之前屏幕是 `nova> ????ver`，修之后是
干净的 `nova> ver` 并正常执行。

原来针对键盘的三道防抖（幽灵字节、卡键限流、输入行擦除）也留着，属于另一类情况。

## 9.045 顺带处理的三类键盘噪声

虚拟机（或真键盘）卡住一个键时，同一个字符会被反复送进 8042，终端就刷出一整行 `?`
（`?` 来自 `Shift + /`，说明斜杠和 Shift 都卡着）。v0.4 加了三道过滤：

1. 丢掉 `0xFF` / `0x00` 这种“控制器没东西”的幽灵字节；
2. 同一 make 码连续重复（没有 break）超过 8 次就不再转发；
3. 同一字符在 3 秒内重复超过 6 次就判定为卡键，整段丢弃，直到换成别的字符。

4. 输入行再兜一次底：同一字符连续第 6 个开始，把已经回显的 5 个一起擦掉，
   后面同字符全部吞掉，直到来了别的键：

最后一道挡的是"某个键被按住 / VM 反复重发同一个键"，和串口幽灵字节是两回事，
但效果都是屏幕上不再堆问号。

真正卡键时（人为灌 60 次 `Shift+/`）现在最多闪 5 个，然后被擦掉：

![flood](docs/screenshot-keycap.png)

真打字不受影响（人手很难 3 秒按同一个键 6 次）。想确认到底发生了什么，用：

```
nova> kbdlog
raw scancodes (oldest first), 16 of 16:
  0xe0 0x35 0xe0 0xb5 0x2a 0x35 0xaa 0xb5 ...
  make=37 break=36 ghost=0
nova> kbd
```

`0x35` = `/` 键，前面带 `0xe0` 的是小键盘除号；`0x2a/0xaa` 是左 Shift 的按下/抬起。
看到 `make` 远多于 `break` 就是有键卡住了（换键或者重启 VM 即可解卡）。

## 9.05 三种磁盘后端

| 后端 | 探测方式 | 访问方式 |
| --- | --- | --- |
| `ide` | 端口 `0x1F0/0x170`，按 主/从 × 第一/第二 四个槽位轮流 IDENTIFY | PIO，LBA28，`in/out` 一次一个 16 位字 |
| `ahci` | PCI class `010601`，取 BAR5 的 MMIO，遍历 PI 里所有端口，找 `PxSIG=0x101` 且 `PxSSTS.DET=3` 的那个 | 命令表 + H2D FIS + PRDT，READ/WRITE DMA EXT（0x25/0x35），一块 64 KiB 反弹缓冲 |
| `virtio-blk` | PCI `1AF4:1001`，BAR0 是 I/O 空间 | legacy virtqueue：3 个描述符（请求头 16 B / 数据 / 状态字节），轮询 used ring |

三者都实现成 `SectorDevice`，`blk_read/blk_write` 按顺序试：IDE → AHCI → virtio。
FAT12、JAFS 全部走这一层，所以镜像塞在哪个控制器上都能挂上。
新增命令 `disk`（后端、槽位、扇区 0 自检、可写性）和 `pci`（设备清单）。

![disk](docs/screenshot-disk.png)

## 9.048 鼠标一动满屏灰方块

起因是 `Mouse::redraw()` 里写了 `cursor_col_ = cursor_row_ = -1`，把“光标现在在哪、原字符是什么”一起忘了。
于是下一次 `draw()` 认为“没画过”，直接去读当前单元当背景——可那个单元里躺着的正是上一帧画上去的
光标块，于是块被当成原始字符存进 `saved_cell_`；之后每次 `restore()` 都把块写回去，鼠标稍微动一下，
文字控制台就被几十个灰方块糊住。

两处改动：

1. `redraw()` 不再清坐标，只调用 `draw()`；`draw()` 在位置没变时直接返回，天然幂等，erase 之后再 redraw 也能补画。
2. 光标不再用 `0xDB` 全块字符：v0.4 的中文点阵会把 VGA 字形表整个换掉，`0xDB` 在这里没有点阵，
   画出来就是一坨纯色方块。现在改为**对当前字符做反显**（fg/bg 互换），字符本身还看得见，光标也清楚。

QEMU 里用 monitor 连续注入 80 次 `mouse_move`（文本模式）与图形模式 `demo` 下的箭头，均无残留。

## 9.049 `gfx on` 之后只剩两行

现象：文本模式下 `gfx on`，屏幕瞬间全黑，只剩 `gfx: mode 0xf01 ...` 和提示符；再 `gfx off`
也不回不到原来的画面。三个独立 bug 叠在一起：

1. **VBE 切模式会毁掉 0xB8000**。切完再去读文本缓冲，读回来是一片 `0xFFFF`（ch/attr 都是 0xFF），
   拿它重绘就是整屏刷白。改成在 `vbe_set_mode()` **之前**把 80×25 的 cell 快照到
   `g_text_snapshot`，切完用 `Console::replay_text_buffer(cells, rows)` 画到帧缓冲。
2. **返回文本模式不能只关 dispi**。`kEnableDisabled` 只是关掉线性帧缓冲，CRTC/定序器/属性控制器
   还停在 VBE 那一套，0xB8000 读出来还是 `0xFFFF`，字形发生器（plane 2）里也是图形模式的残留，
   于是整屏变成竖条纹。现在 `vbe_set_mode(0x03)` 会重编程五组寄存器（SR/CRTC/GC/AC 标准 mode-3 值 +
   EGA 六位调色板），再把 8×16 ASCII 点阵重新写回 plane 2，最后 `blit_text()` 把快照贴回 0xB8000。
3. **栈顶压着 .bss**。v0.5 的静态数组把 `.bss` 顶到 `0xA4000`，而内核栈原来在 `0x90000` 往下长——
   `g_info`（VBE 信息）正好被栈啃掉，`gfx info` 打出 `vendor ?? / video 5457473 KiB`。
   栈改到 `0x00200000`（2 MiB），`.bss` 与栈彻底分开。

验证：`gfx on → demo → gfx off` 连打三轮，画面每次都能完整回来；文本模式与图形模式各注入 40 次
`mouse_move` 无残留。

## 9.1 v0.3 踩的新坑

1. **BIOS `int 10h` 真的不要碰**：unreal mode 跳板 + 16 位 stub 写了两版，`movw $imm,%ds` 非法、
   `ljmp $0x10` 用了数据段选择子（内核代码段是 `0x08`）、unreal 模式下 BIOS 段基址缓存成 4 GB 出现
   一串 `0xD88E01D0` 之类的地址、16 位 stub 放 `0x10000` 链接地址偏移越界、EBDA 与栈重叠……
   最后稳定死在 `int 10h` 内部三重故障。**改用 dispi 端口直接切模式，一次成功**。
2. **软驱不能等结果相**：`RECALIBRATE` 之后直接读结果 FIFO 永远超时（它根本不产生结果字节），
   必须发 `SENSE INTERRUPT` 取 ST0/PCN；ST0 判断也别用 `0xD0` 掩码去比，看 `(st0 & 0xC0) != 0 || !(st0 & 0x20)`。
3. **ATAPI 的 signature 靠不住**：QEMU 的 `ide-cd` 在 `0x14/0xEB` 那组寄存器上根本不报 ATAPI 签名，
   唯一可靠判据是 `IDENTIFY PACKET (0xA1)` 会不会被拒。另外 `PACKET` 命令前必须把 `devsel`
   设成实际设备（别按端口号猜 master/slave）。
4. **ISO 名字别乱删点**：把目录记录里所有 `.` 都删掉会把 `CDTEST.TXT` 变成 `CDTESTTXT`，
   只删末尾那一个；目录扫描要拿“命中项的 LBA != 0”当哨兵，否则永远命中第一扇区。
5. **minimp3 在 freestanding 下的两个小事**：它 `#include <stdlib.h>/<string.h>`，
   而 32 位 multilib 的 libstdc++ 头没装，于是给 `tools/shim/` 塞了两个最小垫片，
   并在 `mp3.cpp` 里自己实现 `memcpy/memset/memmove/memcmp`；另外 **不要用 64 位除法**（会拉 `__udivdi3`，
   而环境里没有 32 位 libgcc），`sound.cpp` 的毫秒估算改成了 32 位算。
6. **`.S` 和 `.cpp` 同名会互相覆盖**：`vbe.S` 与 `vbe.cpp` 都输出 `build/vbe.o`，
   现在汇编产物统一叫 `*.asm.o`；改完汇编/加新模块记得 `rm -rf build`，否则残留 `.o` 会 `multiple definition`。

## 9.2 v0.3 的驱动细节

**图形**：`vbe.cpp` 扫 PCI 找 class `0x030000`，从 BAR0 取帧缓冲（QEMU 上是 `0xFD000000`），
然后只跟 dispi 的索引端口打交道：`1 = XRES`、`2 = YRES`、`3 = BPP`、`4 = ENABLE`、
`6 = VIRT_WIDTH`、`7 = VIRT_HEIGHT`，写 `ENABLE=0x41` 进 LFB、写 `0x00` 退回 VGA 文本。
`Gfx` 只做最笨的事：一个 `uint32_t*` + pitch，`pixel(x,y)` 直接算地址；字体是
`tools/genfont.py` 用 PIL 把 DejaVuSansMono 烤成 8×16 位图（`size=13`，16 号在 8 像素宽会被裁字）。
控制台在图形模式下按 16 像素行搬移滚动，`sync_cursor()` 直接返回（图形模式没有硬件光标）。

**软盘**：8272/82077 的寄存器：DOR `0x3F2`、MSR `0x3F4`、FIFO `0x3F5`、CCR `0x3F7`。
复位 → 4 次 `SENSE INTERRUPT` → `CCR=0x00`（500 kbps）→ `SPECIFY(0x03, 0xDF, 0x02)` →
`RECALIBRATE(0x07)` + `SENSE INTERRUPT` → DOR 开马达和 DMA → `READ DATA (0xE6)`。
CHS 由 LBA 换算（18 扇区/道），DMA 用 ch2，bounce 缓冲固定在物理 `0x80000`（一个 18 扇区的传输
`0x2400` 字节，不跨 64 KiB 边界）。软盘是 superfloppy，`mount(&floppySectors, false)`。

**光盘**：四个 IDE 位置 `0x1F0/0x170 × 0xA0/0xB0` 全试一遍，`IDENTIFY PACKET` 通过才算有 ATAPI；
读数据用 `PACKET(0xA0)` + CDB `READ(12) (0xA8)`，一次 2048 字节，PIO 轮询 DRQ。
`SectorDevice` 把 2048 字节扇区包成 512 字节视图给 FAT/ISO 层复用。

**声卡**：SB16 的 reset 口 `0x226` 写 1 再写 0，然后读 `0x22E` 等 `0xAA`；mixer 在 `0x224/0x225`
（`0x80/0x81` 读版本，实测 `0x22`）；播放路径是 DMA ch1 + `0x14` 单周期 8-bit +
`0x41` 设采样率。每个 chunk 32 KiB，播完再 unmask/mask 下一块，
因而不需要 IRQ5 中断处理也能连续出声（代价是 chunk 之间有极小的间隙）。

## 9.3 JAFS 格式

```
block 0        超级块：magic "JAFS"、版本、块大小、总块数、inode 数、
               inode 表起始块、位图块、数据起始块、根 inode、卷标
block 1..18    inode 表：96 个 inode × 96 字节
block 19       块位图（1 bit 一块，2048 块正好 256 字节）
block 20..     数据区
```

inode 96 字节：`u16 type`（0 空闲 / 1 文件 / 2 目录）、`u16 links`、`u32 size`、
`u32 nblocks`、`u32 blocks[12]`（直接块号，所以单文件上限 6 KiB）、`u32 mtime`、
`char name[32]`（UTF-8，所以中文文件名是天生的，不用 8.3）。

目录就是「内容是 u32 inode 号的文件」，一个块能放 128 项；`resolve()` 逐段查目录项，
`find/ls/stat/cat` 都走它。写文件时先回收旧块，再按位图首次适配分配，
最后一次刷 inode + 位图；删除文件会把它的块和 inode 都标记空闲。

Python 侧的 `tools/jafs.py` 用同一套布局生成镜像（首次适配、目录项按名字排序），
所以「构建时放进去的文件」和「系统里 `jwrite` 出来的文件」完全兼容。

## 9.4 中文是怎么塞进 640 KiB 的

- **不做全字库**：`tools/genfont16.py` 扫描 `kernel/*.cpp`、`include/*.hpp`、`rootfs/`、
  `jafs/`、`floppy/`、`cdrom/` 里出现的所有 CJK / 全角标点（连文件名的字都扫），
  用 Noto Sans CJK 在 16 px 下渲染成 16×16 的 1bpp 位图，按码点排序后写成
  `include/font16x16.hpp`。现在一共 **220 个字形、约 13 KiB**，命中就画、没命中就显示 `?`。
- 排序数组 + 二分查找（`Gfx::draw_glyph16`），每个字占 **两个文本单元格**（16×16 像素）。
- 控制台的 `write()` 解 UTF-8：ASCII 走原来的 8×16 字体，其余码点交给 `put_wide()`；
  文本模式没有像素可用，就退化成 `?`（所以 `lang zh` 会先切图形模式）。
- 串口仍然镜像原始 UTF-8 字节，因此无头测试的日志里中文是可读的。

## 9.5 v0.4 的坑

1. **内核变胖了**：加字库和 JAFS 后 `.text+.rodata` 到了 111 KiB，超出原来 200 扇区（100 KiB）
   的加载窗口，`build.py` 直接拒绝构建；把 `KERNEL_SECTORS` 提到 400（200 KiB），
   引导扇区一次读一个扇区、段指针每次 +0x20，所以扩大窗口不改引导逻辑。
2. **切模式后第一屏有残影**：SeaBIOS 会把刚才的文本模式屏幕重绘进线性帧缓冲，
   紧跟模式切换打印的几行会和残影叠在一起。对策是切完模式先 `clear()` 两次，
   `lang` 成功后再 `clear()` 一次再输出提示。
3. **按字节打印中文＝一堆问号**：`cat`/`jcat` 原来逐字节 `con << ch`，每个 ≥0x80 的字节都会
   被当成非法字符。改成 `Console::write_utf8(ptr, len)` 整体解码，顺带统一处理 `\r` 和列宽
   （`kstd::display_width` 把非 ASCII 算 2 格，`ls` 的列才对得齐）。

## 10. 下一步（0.5 候选）

- **MP4 播放器**（0.3 明确推迟）：H.264 解码 + 音频轨 + YUV420→RGB 缩放
- FAT12 写入（新建/删除/覆盖），`rootfs` 支持子目录
- 用户态：TSS + ring 3 + `int 0x80`，`.jaj` 程序跑在 ring 3，崩溃只杀进程不杀内核
- 分页 + 简单堆（slab）
- `.jaj` 支持重定位/符号表，程序之间能互相调用库函数

## 11. 已知限制

- 无分页、无多核、无 ACPI 解析；`poweroff` 依赖 QEMU/Bochs 的 ACPI 端口
- 硬盘上已经没有 FAT12；FAT12 只读驱动只剩软盘镜像在用（根目录 8.3 名字，不支持子目录）
- `.jaj` 程序跑在内核态（ring 0），没有内存保护
- 图形只有 640×480×32 一种模式，没有双缓冲（画大图时能看见撕裂）
- MP3 一次只能读 48 KiB 进内存（约 3–5 秒），没有流式解码；MP4 未实现
- 中文只有字库里那 220 个字形（源码里用到的字），输入字库外的汉字会显示 `?`
- JAFS 单文件上限 8 MiB（11 直接 + 间接 + 双间接），整盘上限 32 MiB；没有 fsck、没有权限位
- 没有 IRQ5/DMA 完成中断，声音按 chunk 阻塞播放
- 只支持 VGA 文本/ASCII 和 8×16 点阵的 ASCII 字形，没有中文字库（图形模式下中文仍是空白）
- 只在 QEMU（SeaBIOS）上实测通过

---

**别把 `novaos.img` 写到真机硬盘上** —— 它只有 8 MiB，却会覆盖目标磁盘的引导记录。
只在 UTM / QEMU / VirtualBox 之类的虚拟机里玩。
