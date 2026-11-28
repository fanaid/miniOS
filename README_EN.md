# miniOS

[中文](README.md) | **English**

An "operating system simulator" that runs in a terminal: from the miniBIOS self-test, to a kernel that can spawn processes, schedule time slices, manage memory, and read/write a real on-disk image — plus 5 readable crash codes.

Not a toy demo, and not a real OS — it is a machine that **boots, can crash, and tells you why when it does**.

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

## Features

- **miniBIOS boot chain**: CPU probe → disk probe → read memory → find OS → launch, with output at every step
- **Processes and scheduling**: round-robin, `slice = 3`; the SYS process (PID 0) is protected — killing it is Error 0
- **Memory management**: first-fit with adjacent free-block merging; the `mem` command visualizes the layout
- **A file system that actually persists**: directory tree plus file contents are written to a disk image file, not just held in memory
- **Multiple disks / multiple RAM**: `input` adds a disk or RAM at runtime, `direct` switches the active disk
- **lab sandbox**: `create lab` opens an isolated area with its own memory and disk; `lab.secure` / `lab.sandbox` change its behaviour
- **Virus mechanism**: `create virus` takes over the kernel → Error 3, and it does not infect the BIOS (when recovery is impossible, `osAvailable` becomes false and the program exits)
- **Bilingual UI**: `lang` switches between Chinese and English; both help texts are complete
- **Every failure is readable**: 5 error codes, each with reason / solution / ps

## Download and run

Don't want to build it? Grab `miniOS.exe` from [Releases](https://github.com/fanaid/miniOS/releases/tag/dev0.6) and double-click it.

> This build is marked as a **pre-release**; it corresponds to the `dev0.6` development version, not a stable release.

It is a **statically linked** single file with no dependency on `libstdc++-6.dll`, `libgcc_s_seh-1.dll` or `libwinpthread-1.dll` — so you will not hit any "missing xxx.dll" error.

- Requirements: Windows 10 / 11 x64 (uses the system-provided UCRT)
- The first run creates `miniOS.txt` on your desktop (the disk image); delete it to reset

## Build

The source uses `<bits/stdc++.h>`, `<filesystem>` and `<thread>`, so it needs **MinGW-w64 (GCC 9+) or Dev-C++**. MSVC is not supported.

```bash
g++ -std=c++17 -O2 miniOS.cpp -o miniOS.exe
```

For a **dependency-free single file** (recommended for distribution):

```bash
g++ -std=c++17 -O2 -static -static-libgcc -static-libstdc++ miniOS.cpp -o miniOS.exe
```

The resulting exe only needs `KERNEL32.dll` plus the system UCRT, so it can be handed to anyone to run.

> The source file is **GBK**-encoded. If the editor shows garbled Chinese, switch its encoding to GBK / 936.
> `.gitattributes` in this repo sets `working-tree-encoding=GBK`, so GitHub renders the Chinese correctly and the local file stays untranscoded.

## Run

```bash
./miniOS.exe
```

The first run goes through the miniBIOS self-test (with a few deliberate one-second `sleep`s — the slowness is intentional).

## Commands

Type `help` for the full list, `help <number>` for a single command.

| # | Command | Description |
|---|---|---|
| 0 | `ps` | List all processes (including SYS) |
| 1 | `create` | Create a process `<name> <priority> <memKB> <ticks>` |
| 2 | `kill` | Terminate a process (killing SYS reboots) |
| 3 | `sleep` | Put a process to sleep `<pid> <ticks>` |
| 4 | `run` | Run until every process finishes |
| 5 | `step` | Run a single time slice |
| 6 | `tick` | Advance the clock only |
| 7 | `date` | Show the current time |
| 8 | `uptime` | Show uptime |
| 9 | `mem` | Show the memory layout |
| 10 | `mkdir` | Create a directory |
| 11 | `touch` | Create an empty file |
| 12 | `write` | Overwrite a file |
| 13 | `cat` | Read a file |
| 14 | `ls` | List the current directory |
| 15 | `clear` | Clear the screen |
| 16 | `exit` | Exit |
| 17 | `add` | Append to a file |
| 18 | `filelt` | File list plus disk usage |
| 19 | `format` | Format a disk (`format 0` triggers Error 1) |
| 20 | `lang` | Switch language |
| 21 | `input` | Add a disk / add RAM |
| 22 | `disklt` | List all disks |
| 23 | `ramlt` | List RAM |
| 24 | `shutdown` | Shut down / schedule a shutdown |
| 25 | `direct` | Switch the active disk |
| 26 | `del` | Delete a file |
| 27 | `deldir` | Delete a directory |

## Error codes

The core of the design: **there is no "unknown error"**.

| Error | Trigger | reason | solution | ps |
|---|---|---|---|---|
| `Error 0` | `kill 0` (killing SYS) | `SYS has been killed.` | `restart.` | Maybe next time, don't kill the thing that runs you. |
| `Error 1` | `format 0` | `Disk format requested.` | `restart.` | Restart. It fixes everything, even you. |
| `Error 2` | Disk full | `Disk is full.` | `Restart or use a larger disk.` | (Seriously though, no ads. We just mentioned the disk.) |
| `Error 3` | Kernel taken over after `create virus` | `The virus has taken over the kernel.` | `no` | Fortunately, viruses do not infect the BIOS. |
| `Error 4` | SYS file altered / moved / deleted | `The SYS file has been altered, moved, or deleted.` | `Contact the F.D.Silicon support team.` | Do not touch system files. They are not toys. |

`Error 3` is the only unrecoverable one: the kernel is gone, the BIOS cannot find an OS on reboot, and the program exits.

## Disk image

A "disk" is a real file. Lookup order:

1. the `MINIOS_DISK` environment variable
2. `%USERPROFILE%\Desktop\miniOS.txt` (or `OneDrive\Desktop\miniOS.txt`, or the desktop)
3. `miniOS.txt` in the current directory

The format is plain text, TAB-separated, and **can be edited by hand** — changes take effect on the next start:

```
# MiniOS Disk Image v1
# 这个文件就是 miniOS 的磁盘: write/add/del/mkdir 等指令会写到这里
# 每段 [disk N] 是一块硬盘; D=目录 F=文件; 字段用 TAB 分隔; 可手工编辑,重启生效

[disk 0] name=disk0 size=1048576
```

Want a clean disk? Delete the file and restart. Want to test another location? `set MINIOS_DISK=D:\test.txt`.

## Layout

```
miniOS/
├── miniOS.cpp          # entire implementation, single file
├── miniOS.cpp.bak      # historical backups (not tracked)
├── miniOS.cpp.bak2
├── miniOS.exe          # build artifact (not tracked)
├── docs/
│   └── fd-silicon.html # companion promo page (fictional company F.D.Silicon)
├── .gitattributes
├── .gitignore
└── README.md
```

`docs/fd-silicon.html` is the world-building page written around this project. It is pure static HTML with no external dependencies — just open it in a browser.

## Known limitations

- 2000+ lines in one file, no module split
- Only round-robin scheduling, no priority preemption
- The file system has no permissions, no symlinks, no large-file support
- `sleep` is implemented with `this_thread::sleep_for(1s)`, which makes automated testing painful
- The 1 MB disk cap is the constant `DISK_SIZE`; changing it requires a rebuild

## AI disclosure

Parts of this project's documentation and page content were generated with AI assistance.

## License

Undecided. Ask the author before using it.
