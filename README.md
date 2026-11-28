# miniOS

**中文** | [English](README_EN.md)

一个跑在终端里的「操作系统模拟器」：从 miniBIOS 自检开始，到一个能创建进程、调度时间片、管理内存、读写真实磁盘镜像的内核，再到 5 条可读的崩溃错误码。

不是玩具级 demo，也不是真操作系统——是一台**可以开机、可以崩、崩了会告诉你为什么**的机器。

> A terminal-based OS simulator: miniBIOS → scheduler → memory manager → on-disk file system, with readable crash codes.

```
miniBIOS (dev0.6) launched.
finding CPU...
CPU Found! CPU name: moto<R> 1A
F.D.Silicon co. All right reserved.
Disk Found! Disk name: FDisk theone<R> 1A
reading memory for OS...
OS found! name: miniOS.
launching....
MiniOS>
```

## 特性

- **miniBIOS 启动链**：CPU 探测 → 磁盘探测 → 读内存 → 找 OS → 启动，每一步都有输出
- **进程与调度**：时间片轮转，`slice = 3`；SYS 进程（PID 0）受保护，杀掉它 = Error 0
- **内存管理**：首次适配 + 相邻空闲块合并，`mem` 命令可视化内存布局
- **真实落盘的文件系统**：目录树 + 文件内容写进磁盘镜像文件，不是纯内存假象
- **多磁盘 / 多 RAM**：`input` 动态加盘、加内存，`direct` 切换活跃盘
- **lab 沙箱**：`create lab` 开独立内存与磁盘的隔离实验区，`lab.secure` / `lab.sandbox` 会改变它的行为
- **病毒机制**：`create virus` 会接管内核 → Error 3，且不会感染 BIOS（重启也救不回来时 `osAvailable` 变 false）
- **中英双语**：`lang` 切换，帮助文本两套都写全了
- **异常全部可读**：5 条错误码，每条都有 reason / solution / ps

## 直接下载运行

不想自己编译：到 [Releases](https://github.com/fanaid/miniOS/releases/tag/dev0.6) 下载 `miniOS.exe`，双击或在终端运行即可。

> 该版本标记为 **pre-release**，对应 `dev0.6` 开发中版本，不是稳定发布。

它是**静态链接**的单文件，不依赖 `libstdc++-6.dll`、`libgcc_s_seh-1.dll`、`libwinpthread-1.dll`——不会再出现「缺少 xxx.dll」的报错。

- 系统要求：Windows 10 / 11 x64（用到系统自带的 UCRT）
- 首次运行会在桌面生成 `miniOS.txt`（磁盘镜像），删掉即可重置

## 编译

源码用了 `<bits/stdc++.h>`、`<filesystem>`、`<thread>`，需要 **MinGW-w64（GCC 9+）或 Dev-C++**，不支持 MSVC。

```bash
g++ -std=c++17 -O2 miniOS.cpp -o miniOS.exe
```

想要**免运行库的单文件**（发布用，推荐）：

```bash
g++ -std=c++17 -O2 -static -static-libgcc -static-libstdc++ miniOS.cpp -o miniOS.exe
```

这样编出来的 exe 只依赖 `KERNEL32.dll` 和系统自带的 UCRT，可以单独发给别人运行。

> 源码是 **GBK** 编码。编辑器里如果中文乱码，把编码切到 GBK / 936 即可。
> 仓库里 `.gitattributes` 做了 `working-tree-encoding=GBK`，所以 GitHub 网页显示正常、本地文件也不用转码。

## 运行

```bash
./miniOS.exe
```

首次运行会走一遍 miniBIOS 自检（有几处 1 秒的 `sleep`，慢是故意的）。

## 命令

输入 `help` 看总表，`help <编号>` 看单条用法。

| # | 命令 | 作用 |
|---|---|---|
| 0 | `ps` | 列出所有进程（含 SYS） |
| 1 | `create` | 创建进程 `<名> <优先级> <内存KB> <时间>` |
| 2 | `kill` | 终止进程（杀 SYS 会重启） |
| 3 | `sleep` | 进程睡眠 `<pid> <ticks>` |
| 4 | `run` | 跑到所有进程结束 |
| 5 | `step` | 单步调度一个时间片 |
| 6 | `tick` | 只推进时钟 |
| 7 | `date` | 当前时间 |
| 8 | `uptime` | 运行时长 |
| 9 | `mem` | 内存布局 |
| 10 | `mkdir` | 建目录 |
| 11 | `touch` | 建空文件 |
| 12 | `write` | 覆盖写文件 |
| 13 | `cat` | 读文件 |
| 14 | `ls` | 列当前目录 |
| 15 | `clear` | 清屏 |
| 16 | `exit` | 退出 |
| 17 | `add` | 追加内容到文件 |
| 18 | `filelt` | 文件列表 + 磁盘占用 |
| 19 | `format` | 格式化硬盘（`format 0` 触发 Error 1） |
| 20 | `lang` | 中英切换 |
| 21 | `input` | 加硬盘 / 加 RAM |
| 22 | `disklt` | 列出所有硬盘 |
| 23 | `ramlt` | 列出 RAM |
| 24 | `shutdown` | 关机 / 定时关机 |
| 25 | `direct` | 切换活跃硬盘 |
| 26 | `del` | 删文件 |
| 27 | `deldir` | 删目录 |

## 错误码

整套设计的核心是：**没有「未知错误」**。

| 错误 | 触发条件 | reason | solution | ps |
|---|---|---|---|---|
| `Error 0` | `kill 0`（杀掉 SYS） | `SYS has been killed.` | `restart.` | Maybe next time, don't kill the thing that runs you. |
| `Error 1` | `format 0` | `Disk format requested.` | `restart.` | Restart. It fixes everything, even you. |
| `Error 2` | 磁盘写满 | `Disk is full.` | `Restart or use a larger disk.` | (Seriously though, no ads. We just mentioned the disk.) |
| `Error 3` | `create virus` 后内核被接管 | `The virus has taken over the kernel.` | `no` | Fortunately, viruses do not infect the BIOS. |
| `Error 4` | SYS 文件被改 / 移 / 删 | `The SYS file has been altered, moved, or deleted.` | `Contact the F.D.Silicon support team.` | Do not touch system files. They are not toys. |

`Error 3` 是唯一不可恢复的：内核丢了，重启时 BIOS 找不到 OS，程序直接退出。

## 磁盘镜像

「磁盘」是真的一个文件，默认位置按以下优先级：

1. 环境变量 `MINIOS_DISK`
2. `%USERPROFILE%\Desktop\miniOS.txt`（或 `OneDrive\Desktop\miniOS.txt`、桌面）
3. 当前目录 `miniOS.txt`

格式是纯文本，TAB 分隔，**可以手工编辑**，重启生效：

```
# MiniOS Disk Image v1
# 这个文件就是 miniOS 的磁盘: write/add/del/mkdir 等指令会写到这里
# 每段 [disk N] 是一块硬盘; D=目录 F=文件; 字段用 TAB 分隔; 可手工编辑,重启生效

[disk 0] name=disk0 size=1048576
```

想拿一份干净的盘，直接删掉这个文件重启即可。想换盘位测试，`set MINIOS_DISK=D:\test.txt`。

## 目录结构

```
miniOS/
├── miniOS.cpp          # 全部实现，单文件
├── miniOS.cpp.bak      # 历史备份（未入库）
├── miniOS.cpp.bak2
├── miniOS.exe          # 构建产物（未入库）
├── docs/
│   └── fd-silicon.html # 同人宣传页（虚构公司 F.D.Silicon）
├── .gitattributes
├── .gitignore
├── README.md           # 中文说明
└── README_EN.md        # English readme
```

`docs/fd-silicon.html` 是围绕这个项目写的世界观页面，纯静态、无外部依赖，直接双击就能看。

## 已知限制

- 单文件 2000+ 行，没有拆分模块
- 调度只有时间片轮转，无优先级抢占
- 文件系统没有权限、没有软链接、不支持大文件
- `sleep` 用 `this_thread::sleep_for(1s)`，测试自动化会很难受
- 磁盘 1 MB 上限是常量 `DISK_SIZE`，改它要重编

## AI 生成说明

本项目的部分文档与页面内容由 AI 辅助生成。

## License

未定。用之前先问作者。
