#ifdef _WIN32
extern "C" unsigned short __stdcall GetUserDefaultUILanguage(void);
typedef unsigned short LANGID;
#endif

#include <bits/stdc++.h>
#include <filesystem>          // 只用来探测桌面目录是否存在
using namespace std;

// ============================================================
//  MiniOS  开发版本 dev0.5
//  特性：miniBIOS + 真实时间 + SYS 进程保护 + 带编号 help
//        + 多硬盘 + 文件系统隔离 + direct 切换
//        + format 0 → Error 1
//        + 磁盘写满 → Error 2
//        + create virus → Error 3
//        + create lab 1 64 inf → lab 沙箱
//        + 系统文件保护 → Error 4
//        + 中英文双语 + lang 命令
//        + input disk/ram + disklt + ramlt
//        + shutdown 定时关机
//        + del / deldir 文件删除
//        + lab.secure / lab.sandbox 损坏影响 create lab
// ============================================================

// ---------- 全局常量 ----------
const string VERSION      = "dev0.6";
const string BIOS_VERSION = "dev0.6";
const int    DISK_SIZE    = 1024 * 1024;
const int    RAM_SIZE_INIT= 256;
const string DISK_NAME    = "FDisk theone<R> 1A";
const string CPU_NAME     = "moto<R> 1A";

const string SYS_FILE       = "SYS";
const string LAB_SECURE     = "lab.secure";
const string LAB_SANDBOX    = "lab.sandbox";

// 修复 #2:lab 占用的主内存块用一个具名 PID 标记,退出时必须显式释放
const int    LAB_PID        = 999;

// ---------- 真实磁盘镜像文件 ----------
// 优先级: 环境变量 MINIOS_DISK > 桌面 > 当前目录
// 程序启动时从这个 txt 恢复文件系统,write/add/del/mkdir 等指令会写回它
string diskImagePath() {
    if (const char* env = getenv("MINIOS_DISK"); env && *env) return string(env);
    const char* up = getenv("USERPROFILE");
    string base = (up && *up) ? string(up) : string();
    if (!base.empty()) {
        const char* cand[] = { "\\Desktop", "\\OneDrive\\Desktop", "\\桌面" };
        for (const char* sub : cand) {
            string dir = base + sub;
            std::error_code ec;
            if (std::filesystem::is_directory(dir, ec))
                return dir + "\\miniOS.txt";
        }
    }
    return "miniOS.txt";
}

// ---------- 语言系统 ----------
bool LANG_ZH = true;

inline string tr(const string& zh, const string& en) {
    return LANG_ZH ? zh : en;
}

void detectLanguage() {
#ifdef _WIN32
    LANGID langID = GetUserDefaultUILanguage();
    if (langID == 0x0804 || langID == 0x0404) LANG_ZH = true;
    else LANG_ZH = false;
#else
    LANG_ZH = false;
#endif
}

string languageName() {
    return LANG_ZH ? "中文" : "English";
}

inline bool isSystemFile(const string& name) {
    return name == SYS_FILE || name == LAB_SECURE || name == LAB_SANDBOX;
}

// ---------- 0. 时间系统 ----------
class Clock {
    long long ticks = 0;
    chrono::system_clock::time_point baseTime;
    const int msPerTick = 10;

public:
    Clock() { baseTime = chrono::system_clock::now(); }

    void tick() { ++ticks; }
    long long now() const { return ticks; }

    string dateStr() const {
        auto elapsedMs = chrono::milliseconds(ticks * msPerTick);
        auto current = baseTime + elapsedMs;
        time_t t = chrono::system_clock::to_time_t(current);

        tm tm_buf{};
#ifdef _WIN32
        localtime_s(&tm_buf, &t);
#else
        localtime_r(&t, &tm_buf);
#endif

        auto ms = chrono::duration_cast<chrono::milliseconds>(
                      current.time_since_epoch()).count() % 1000;

        char buf[64];
        snprintf(buf, sizeof(buf),
                 "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                 tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                 tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec,
                 (int)ms);
        return string(buf);
    }

    string uptimeStr() const {
        long long totalSec = ticks / 100;
        long long d = totalSec / 86400;
        long long h = (totalSec % 86400) / 3600;
        long long m = (totalSec % 3600) / 60;
        long long s = totalSec % 60;
        char buf[64];
        snprintf(buf, sizeof(buf), "%lldd %02lld:%02lld:%02lld (%.2fs)",
                 d, h, m, s, ticks / 100.0);
        return string(buf);
    }
};

// ---------- 1. 进程 ----------
enum class ProcessState { READY, RUNNING, SLEEPING, WAITING, TERMINATED };

struct Process {
    int pid;
    string name;
    ProcessState state;
    int priority;
    int memoryNeed;
    int runTimeLeft;
    int totalRunTime;
    long long wakeAtTick = -1;
    bool isSystem = false;
    bool isVirus  = false;

    string stateName() const {
        switch (state) {
            case ProcessState::READY:      return "READY";
            case ProcessState::RUNNING:    return "RUNNING";
            case ProcessState::SLEEPING:   return "SLEEPING";
            case ProcessState::WAITING:    return "WAITING";
            case ProcessState::TERMINATED: return "TERMINATED";
        }
        return "?";
    }
};

// ---------- 2. 内存管理 ----------
struct MemoryBlock {
    int start, size;
    bool free;
    int pid;
};

class MemoryManager {
    int totalSize;
    vector<MemoryBlock> blocks;
public:
    explicit MemoryManager(int size) : totalSize(size) {
        blocks.push_back({0, size, true, -1});
    }

    int allocate(int pid, int need) {
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (blocks[i].free && blocks[i].size >= need) {
                if (blocks[i].size == need) {
                    blocks[i].free = false;
                    blocks[i].pid = pid;
                } else {
                    MemoryBlock rest{blocks[i].start + need,
                                     blocks[i].size - need, true, -1};
                    blocks[i].size = need;
                    blocks[i].free = false;
                    blocks[i].pid = pid;
                    blocks.insert(blocks.begin() + i + 1, rest);
                }
                return blocks[i].start;
            }
        }
        return -1;
    }

    void freeByPid(int pid) {
        for (auto& b : blocks)
            if (!b.free && b.pid == pid) { b.free = true; b.pid = -1; }
        merge();
    }

    void merge() {
        vector<MemoryBlock> merged;
        for (auto& b : blocks) {
            if (!merged.empty() && merged.back().free && b.free)
                merged.back().size += b.size;
            else
                merged.push_back(b);
        }
        blocks = merged;
    }

    int freeSize() const {
        int s = 0;
        for (auto& b : blocks) if (b.free) s += b.size;
        return s;
    }

    int totalSizeGet() const { return totalSize; }

    void expand(int extraKB) {
        if (extraKB <= 0) return;
        int endAddr = totalSize;
        blocks.push_back({endAddr, extraKB, true, -1});
        totalSize += extraKB;
        merge();
    }

    void dump() const {
        cout << "  " << tr("[内存布局] 总 ", "[Memory] Total ")
             << totalSize << "KB, "
             << tr("空闲 ", "free ") << freeSize() << "KB\n";
        for (auto& b : blocks) {
            cout << "    " << tr("地址 ", "addr ") << setw(4) << b.start
                 << " | " << tr("大小 ", "size ") << setw(4) << b.size
                 << " | " << (b.free ? tr("空闲", "free")
                                     : ("PID=" + to_string(b.pid)))
                 << "\n";
        }
    }
};

// ---------- 3. 文件系统 ----------
enum class WriteResult  { OK, DISK_FULL, IS_DIR, SYS_TAMPERED, LAB_SECURE_TAMPERED, LAB_SANDBOX_TAMPERED };
enum class AppendResult { OK, NO_FILE, DISK_FULL, SYS_TAMPERED, LAB_SECURE_TAMPERED, LAB_SANDBOX_TAMPERED };
enum class TouchResult  { OK, EXISTS, RESERVED };
enum class MkdirResult  { OK, EXISTS, RESERVED };
enum class DelResult    { OK, NOT_FOUND, IS_DIR, SYS_TAMPERED, LAB_SECURE_TAMPERED, LAB_SANDBOX_TAMPERED };
enum class DelDirResult { OK, NOT_FOUND, IS_FILE, SYS_TAMPERED };

struct FileNode {
    string name;
    string content;
    bool isDir;
    string ctime;
    map<string, shared_ptr<FileNode>> children;

    FileNode(string n, bool dir, string t)
        : name(n), isDir(dir), ctime(t) {}

    int size() const { return isDir ? 0 : (int)content.size(); }
};

class FileSystem {
    shared_ptr<FileNode> root, cwd;
    Clock* clock;
    int diskSize;
    string imagePath;      // 镜像文件路径;为空表示纯内存(lab 沙箱不落盘)

    // ---- 文本记录转义:内容里可能出现反斜杠/制表符 ----
    static string esc(const string& s) {
        string o; o.reserve(s.size());
        for (char c : s) {
            switch (c) {
                case '\\': o += "\\\\"; break;
                case '\t': o += "\\t";  break;
                case '\n': o += "\\n";  break;
                case '\r': o += "\\r";  break;
                default:   o += c;
            }
        }
        return o;
    }
    static string unesc(const string& s) {
        string o; o.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                char n = s[++i];
                if      (n == 't') o += '\t';
                else if (n == 'n') o += '\n';
                else if (n == 'r') o += '\r';
                else               o += n;
            } else o += s[i];
        }
        return o;
    }
    // 前序遍历,把树压成一行一个节点的记录
    void dumpNode(const shared_ptr<FileNode>& n, const string& prefix, ostream& os) const {
        for (auto& [name, child] : n->children) {
            string full = prefix + "/" + name;
            if (child->isDir) {
                os << "D\t" << esc(full) << "\t" << child->ctime << "\r\n";
                dumpNode(child, full, os);
            } else {
                os << "F\t" << esc(full) << "\t" << child->ctime << "\t"
                   << esc(child->content) << "\r\n";
            }
        }
    }

    int usageOf(const shared_ptr<FileNode>& node) const {
        int total = node->size();
        for (auto& [k, child] : node->children)
            total += usageOf(child);
        return total;
    }

    shared_ptr<FileNode> findFile(const string& name) {
        auto it = cwd->children.find(name);
        if (it == cwd->children.end()) return nullptr;
        if (it->second->isDir) return nullptr;
        return it->second;
    }

public:
    explicit FileSystem(Clock* c, int diskBytes, const string& img = "")
        : clock(c), diskSize(diskBytes), imagePath(img) {
        root = make_shared<FileNode>("/", true, c->dateStr());
        cwd = root;
    }

    const string& imageFile() const { return imagePath; }

    // 把整棵目录树写成文本记录: D/F <TAB> 绝对路径 <TAB> 创建时间 [<TAB> 内容]
    void serialize(ostream& os) const { dumpNode(root, "", os); }

    // 读一行记录并在树上重建对应节点(供 Kernel 载入镜像时调用)
    void loadRecord(const string& line) {
        vector<string> f;
        size_t s = 0;
        while (true) {
            size_t t = line.find('\t', s);
            if (t == string::npos) { f.push_back(line.substr(s)); break; }
            f.push_back(line.substr(s, t - s));
            s = t + 1;
        }
        if (f.size() < 3) return;

        string path = unesc(f[1]);
        if (path.size() < 2 || path[0] != '/') return;

        vector<string> parts;
        string cur;
        for (size_t i = 1; i <= path.size(); ++i) {
            if (i == path.size() || path[i] == '/') {
                if (!cur.empty()) { parts.push_back(cur); cur.clear(); }
            } else cur += path[i];
        }
        if (parts.empty()) return;

        shared_ptr<FileNode> dir = root;
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            auto it = dir->children.find(parts[i]);
            if (it == dir->children.end() || !it->second->isDir)
                dir->children[parts[i]] = make_shared<FileNode>(parts[i], true, f[2]);
            dir = dir->children[parts[i]];
        }
        const string& leaf = parts.back();
        if (f[0] == "D") {
            if (!dir->children.count(leaf))
                dir->children[leaf] = make_shared<FileNode>(leaf, true, f[2]);
        } else if (f[0] == "F" && f.size() >= 4) {
            auto node = make_shared<FileNode>(leaf, false, f[2]);
            node->content = unesc(f[3]);
            dir->children[leaf] = node;
        }
    }

    int usedBytes() const { return usageOf(root); }
    int freeBytes() const { return diskSize - usedBytes(); }
    int totalBytes() const { return diskSize; }

    MkdirResult mkdir(const string& name) {
        if (isSystemFile(name)) return MkdirResult::RESERVED;
        if (cwd->children.count(name)) return MkdirResult::EXISTS;
        cwd->children[name] = make_shared<FileNode>(name, true, clock->dateStr());
        cout << "  " << tr("已创建目录 ", "Directory created: ")
             << name << "  (" << clock->dateStr() << ")\n";
        return MkdirResult::OK;
    }

    TouchResult touch(const string& name) {
        if (isSystemFile(name)) return TouchResult::RESERVED;
        if (cwd->children.count(name)) return TouchResult::EXISTS;
        cwd->children[name] = make_shared<FileNode>(name, false, clock->dateStr());
        cout << "  " << tr("已创建文件 ", "File created: ")
             << name << "  (" << clock->dateStr() << ")\n";
        return TouchResult::OK;
    }

    WriteResult write(const string& name, const string& content) {
        if (name == SYS_FILE)    return WriteResult::SYS_TAMPERED;
        if (name == LAB_SECURE)  return WriteResult::LAB_SECURE_TAMPERED;
        if (name == LAB_SANDBOX) return WriteResult::LAB_SANDBOX_TAMPERED;

        // 修复 #1:目标名是目录时必须报错,否则会把整个目录节点替换成文件(数据丢失)
        auto dirIt = cwd->children.find(name);
        if (dirIt != cwd->children.end() && dirIt->second->isDir)
            return WriteResult::IS_DIR;

        auto f = findFile(name);
        int oldSize = f ? f->size() : 0;
        int newSize = (int)content.size();
        int delta = newSize - oldSize;
        if (delta > 0 && delta > freeBytes()) return WriteResult::DISK_FULL;

        if (!f) {
            cwd->children[name] =
                make_shared<FileNode>(name, false, clock->dateStr());
            f = cwd->children[name];
        }
        f->content = content;
        cout << "  " << tr("已写入 ", "Written: ") << name
             << " (" << newSize << tr(" 字节", " bytes") << ")  ("
             << clock->dateStr() << ")\n";
        cout << "  " << tr("磁盘剩余: ", "Disk free: ")
             << freeBytes() << " / " << diskSize
             << tr(" 字节", " bytes") << "\n";
        return WriteResult::OK;
    }

    AppendResult append(const string& name, const string& content) {
        if (name == SYS_FILE)    return AppendResult::SYS_TAMPERED;
        if (name == LAB_SECURE)  return AppendResult::LAB_SECURE_TAMPERED;
        if (name == LAB_SANDBOX) return AppendResult::LAB_SANDBOX_TAMPERED;

        auto f = findFile(name);
        if (!f) return AppendResult::NO_FILE;
        int addSize = (int)content.size();
        if (addSize > freeBytes()) return AppendResult::DISK_FULL;

        f->content += content;
        cout << "  " << tr("已向 ", "Appended to ") << name
             << tr(" 追加 ", " + ") << addSize
             << tr(" 字节，当前大小 ", " bytes, current size ")
             << f->size() << tr(" 字节", " bytes") << "  ("
             << clock->dateStr() << ")\n";
        cout << "  " << tr("磁盘剩余: ", "Disk free: ")
             << freeBytes() << " / " << diskSize
             << tr(" 字节", " bytes") << "\n";
        return AppendResult::OK;
    }

    void read(const string& name) {
        if (isSystemFile(name)) {
            cout << "  " << tr("未知的格式。", "Unknown format.") << "\n";
            return;
        }

        if (!cwd->children.count(name)) {
            cout << "  " << tr("文件不存在", "File not found") << "\n";
            return;
        }
        auto f = cwd->children[name];
        cout << "  --- " << name << " (" << f->size()
             << tr(" 字节, 创建于 ", " bytes, created at ")
             << f->ctime << ") ---\n"
             << "  " << f->content << "\n";
    }

    void ls() {
        if (cwd->children.empty()) {
            cout << "  " << tr("(空目录)", "(empty directory)") << "\n";
            return;
        }
        for (auto& [name, node] : cwd->children)
            cout << (node->isDir ? "  [DIR]  " : "  [FILE] ")
                 << setw(12) << left << name << "  " << node->ctime << "\n";
    }

    void fileList() {
        cout << "  " << tr("磁盘名称: ", "Disk name: ") << DISK_NAME << "\n";
        cout << "  " << tr("磁盘总容量: ", "Total: ") << diskSize
             << tr(" 字节 (", " bytes (") << diskSize / 1024 << " KB)\n";
        cout << "  " << tr("已用: ", "Used: ") << usedBytes()
             << tr(" 字节, 剩余: ", " bytes, free: ")
             << freeBytes() << tr(" 字节", " bytes") << "\n";
        cout << "  ------------------------------------------\n";

        cout << "  " << tr("名称           类型    大小(字节)   创建时间",
                           "Name           Type    Size(bytes)  Created at")
             << "\n";

        cout << "  " << setw(14) << left << SYS_FILE
             << "SYS      " << setw(8) << (32 * 1024) << "   <system>\n";
        cout << "  " << setw(14) << left << LAB_SECURE
             << "SYS      " << setw(8) << (11 * 1024) << "   <system>\n";
        cout << "  " << setw(14) << left << LAB_SANDBOX
             << "SYS      " << setw(8) << (1 * 1024)  << "   <system>\n";

        for (auto& [name, node] : cwd->children) {
            cout << "  " << setw(14) << left << name
                 << (node->isDir ? "DIR " : "FILE") << "    "
                 << setw(8) << node->size() << "   "
                 << node->ctime << "\n";
        }
    }

    // 删除文件
    DelResult del(const string& name) {
        if (name == SYS_FILE)    return DelResult::SYS_TAMPERED;
        if (name == LAB_SECURE)  return DelResult::LAB_SECURE_TAMPERED;
        if (name == LAB_SANDBOX) return DelResult::LAB_SANDBOX_TAMPERED;

        auto it = cwd->children.find(name);
        if (it == cwd->children.end()) return DelResult::NOT_FOUND;
        if (it->second->isDir) return DelResult::IS_DIR;
        cwd->children.erase(it);
        return DelResult::OK;
    }

    // 删除目录（递归）
    DelDirResult deldir(const string& name) {
        if (name == SYS_FILE) return DelDirResult::SYS_TAMPERED;

        auto it = cwd->children.find(name);
        if (it == cwd->children.end()) return DelDirResult::NOT_FOUND;
        if (!it->second->isDir) return DelDirResult::IS_FILE;
        cwd->children.erase(it);
        return DelDirResult::OK;
    }

    void clear() {
        cwd->children.clear();
    }
};

// ---------- 4. 硬盘 / RAM 结构 ----------
struct DiskInfo {
    int pid;
    string name;
    int sizeKB;
};

// ---------- 5. 内核 ----------
class Kernel {
    Clock clock;
    vector<Process> processes;
    MemoryManager mem;
    deque<int> readyQueue;
    vector<int> sleepQueue;
    int nextPid = 1;
    bool running = false;
    bool reboot = false;
    bool fatal  = false;
    const int timeSlice = 3;

    // 多硬盘
    vector<DiskInfo> disks;
    map<int, unique_ptr<FileSystem>> diskFSs;
    int activeDiskPid = 0;

    // 真实磁盘镜像
    string imagePath;          // 桌面上的 miniOS.txt
    string imageCache;         // 上次成功写入的内容,用于判断是否需要落盘
    bool   saveWarned = false;

    int ramSize = RAM_SIZE_INIT;
    int nextDiskPid = 1;

    // 关机
    bool shutdownPending = false;
    long long shutdownAtTick = -1;

    // ★ 系统文件损坏标志
    bool labSecureDamaged  = false;
    bool labSandboxDamaged = false;

    // lab 沙箱
    bool labCreated = false;
    int  labMemory  = 0;
    unique_ptr<MemoryManager> labMem;
    unique_ptr<FileSystem>    labFS;
    int labNextPid = 1000;
    vector<Process> labProcesses;

    Process* find(int pid) {
        for (auto& p : processes)
            if (p.pid == pid) return &p;
        return nullptr;
    }

    FileSystem* activeFS() {
        auto it = diskFSs.find(activeDiskPid);
        if (it == diskFSs.end()) return nullptr;
        return it->second.get();
    }

    void createSystemProcess() {
        Process sys;
        sys.pid = 0;
        sys.name = "SYS";
        sys.state = ProcessState::RUNNING;
        sys.priority = 0;
        sys.memoryNeed = 16;
        sys.runTimeLeft = 999999999;
        sys.totalRunTime = 999999999;
        sys.isSystem = true;
        mem.allocate(0, 16);
        processes.push_back(sys);
    }

    void createDefaultDisk() {
        disks.push_back({0, "disk0", DISK_SIZE / 1024});
        diskFSs[0] = make_unique<FileSystem>(&clock, DISK_SIZE, imagePath);
        activeDiskPid = 0;
    }

    // ============================================================
    //  真实磁盘镜像: 读 / 写 桌面的 miniOS.txt
    // ============================================================
    string buildImageText() const {
        ostringstream os;
        os << "# MiniOS Disk Image v1\r\n";
        os << "# 这个文件就是 miniOS 的磁盘: write/add/del/mkdir 等指令会写到这里\r\n";
        os << "# 每段 [disk N] 是一块硬盘; D=目录 F=文件; 字段用 TAB 分隔; 可手工编辑,重启生效\r\n";
        for (auto& d : disks) {
            os << "\r\n[disk " << d.pid << "] name=" << d.name
               << " size=" << (d.sizeKB * 1024) << "\r\n";
            auto it = diskFSs.find(d.pid);
            if (it != diskFSs.end()) it->second->serialize(os);
        }
        return os.str();
    }

    // 启动时把 txt 读回来;文件不存在就新建一份空盘
    void loadDisks() {
        disks.clear();
        diskFSs.clear();

        ifstream in(imagePath, ios::binary);
        bool existed = (bool)in;
        int curPid = -1;
        string line;
        while (in && getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.empty() || line[0] == '#') continue;

            if (line.rfind("[disk ", 0) == 0) {
                int pid = atoi(line.c_str() + 6);
                string name = "disk" + to_string(pid);
                int bytes = DISK_SIZE;

                auto np = line.find("name=");
                if (np != string::npos) {
                    auto sp = line.find(' ', np);
                    name = line.substr(np + 5, (sp == string::npos ? line.size() : sp) - (np + 5));
                }
                auto zp = line.find("size=");
                if (zp != string::npos) {
                    int v = atoi(line.c_str() + zp + 5);
                    if (v > 0) bytes = v;
                }

                disks.push_back({pid, name, bytes / 1024});
                diskFSs[pid] = make_unique<FileSystem>(&clock, bytes, imagePath);
                if (pid >= nextDiskPid) nextDiskPid = pid + 1;
                curPid = pid;
            }
            else if (curPid >= 0) {
                diskFSs[curPid]->loadRecord(line);
            }
        }

        if (disks.empty()) createDefaultDisk();
        activeDiskPid = disks.front().pid;
        imageCache = buildImageText();       // 内容已与文件一致,不必回写
        if (!existed) writeImage(imageCache); // 首次运行:在桌面生成这份 txt
    }

    // 内容变了才落盘,避免每条命令都覆写文件
    void flushDisk() {
        if (imagePath.empty()) return;
        string text = buildImageText();
        if (text == imageCache) return;
        writeImage(text);
    }

    void writeImage(const string& text) {
        ofstream out(imagePath, ios::binary | ios::trunc);
        if (!out) {
            if (!saveWarned) {
                saveWarned = true;
                cout << "  " << tr("[警告] 无法写入磁盘镜像: ", "[WARN] Cannot write disk image: ")
                     << imagePath << "\n";
            }
            return;
        }
        out << text;
        imageCache = text;
    }

    int createProcess(const string& name, int priority, int memKB, int runTime) {
        int pid = nextPid++;
        Process p{pid, name, ProcessState::READY, priority, memKB,
                  runTime, runTime, -1, false, false};
        if (mem.allocate(pid, memKB) < 0) {
            cout << "  " << tr("[失败] 内存不足", "[FAIL] Out of memory") << "\n";
            return -1;
        }
        processes.push_back(p);
        readyQueue.push_back(pid);
        cout << "  " << tr("已创建进程 ", "Process created: ") << name
             << " (PID=" << pid
             << tr(", 优先级=", ", priority=") << priority
             << tr(", 内存=", ", memory=") << memKB
             << tr("KB, 时间=", "KB, time=") << runTime
             << tr(" ticks", " ticks")
             << ")  @" << clock.dateStr() << "\n";
        return pid;
    }

    void createVirusProcess() {
        int pid = nextPid++;
        Process v{pid, "virus", ProcessState::READY,
                  0, 10000, 999999999, 999999999, -1, false, true};

        mem.allocate(pid, 16);

        processes.push_back(v);
        readyQueue.push_back(pid);

        cout << "  " << tr("已创建进程 virus (PID=", "Process created: virus (PID=")
             << pid
             << tr(", 优先级=0, 内存=10000KB, 时间=infinite)",
                 ", priority=0, memory=10000KB, time=infinite)")
             << "\n";
        cout << "  @ " << clock.dateStr() << "\n";
        cout << "  ...\n";
        cout << "  " << tr("这个进程看起来不太对劲。",
                           "This process looks suspicious.")
             << "\n";
        cout << "\n";
        cout << "  ..t.i..c...k...1...0...0.0......\n";
    }

    void doTick() {
        clock.tick();
        vector<int> stillSleeping;
        for (int pid : sleepQueue) {
            auto p = find(pid);
            if (!p || p->state == ProcessState::TERMINATED) continue;
            if (clock.now() >= p->wakeAtTick) {
                p->state = ProcessState::READY;
                p->wakeAtTick = -1;
                readyQueue.push_back(pid);
                cout << "  " << tr("[时钟] 唤醒 PID=", "[Clock] Wake up PID=")
                     << pid << " (" << p->name
                     << ") @" << clock.dateStr() << "\n";
            } else {
                stillSleeping.push_back(pid);
            }
        }
        sleepQueue = stillSleeping;

        if (shutdownPending && clock.now() >= shutdownAtTick) {
            cout << "\n  " << tr("关机时间到。", "Shutdown time reached.") << "\n";
            cout << "  " << tr("正在关闭系统...", "Shutting down...") << "\n";
            running = false;
            shutdownPending = false;
        }
    }

    void sleepProcess(int pid, long long ticks) {
        auto p = find(pid);
        if (!p) {
            cout << "  " << tr("进程不存在", "Process not found") << "\n";
            return;
        }
        if (p->state == ProcessState::TERMINATED) {
            cout << "  " << tr("进程已结束", "Process already terminated") << "\n";
            return;
        }
        readyQueue.erase(remove(readyQueue.begin(), readyQueue.end(), pid),
                         readyQueue.end());
        p->state = ProcessState::SLEEPING;
        p->wakeAtTick = clock.now() + ticks;
        sleepQueue.push_back(pid);
        cout << "  " << tr("进程 ", "Process ") << p->name
             << tr(" 睡眠 ", " sleeps ") << ticks
             << tr(" ticks，将在 ", " ticks, will wake at tick ")
             << p->wakeAtTick << tr(" 时刻唤醒", "") << "\n";
    }

    void virusPayload() {
        auto pause = []() {
            this_thread::sleep_for(chrono::seconds(1));
        };

        cout << "\n";
        cout << "  ##########  VIRUS DETECTED  ##########\n\n";
        pause();

        cout <<
R"(
               _____
            .-'     '-.
           /           \
          |,  .-.  .-.  ,|
          | )(_o/  \o_)( |
          |/     /\     \|
          (_     ^^     _)
           \__|IIIIII|__/
            | \IIIIII/ |
            \          /
             `--------`
)";
        pause();

        cout << "\n";
        cout << "    ____  _____    _  _____ _   _ \n";
        cout << "   |  _ \\| ____|  / \\|_   _| | | |\n";
        cout << "   | | | |  _|   / _ \\ | | | |_| |\n";
        cout << "   | |_| | |___ / ___ \\| | |  _  |\n";
        cout << "   |____/|_____/_/   \\_\\_| |_| |_|\n";
        cout << "\n";
        pause();

        cout << "  ######################################\n";
        cout << "  #   S Y S T E M   C O M P R O M I S E D   #\n";
        cout << "  ######################################\n\n";
        pause();

        cout << "Error detected. Analyzing";
        cout.flush();
        for (int i = 0; i < 4; ++i) {
            pause();
            cout << ".";
            cout.flush();
        }
        cout << "\n";                       pause();

        cout << "Error 3\n";                pause();
        cout << "reason: The virus has taken over the kernel.\n"; pause();
        cout << "solution: no\n";           pause();
        cout << "ps: Fortunately, viruses do not infect the BIOS.\n"; pause();
        cout << "\n  " << tr("系统无法继续运行。", "The system cannot continue.")
             << "\n";
        pause();

        fatal = true;
        running = false;
    }

    void checkVirus() {
        for (auto& p : processes) {
            if (p.isVirus && !p.isSystem) {
                static bool triggered = false;
                if (!triggered && clock.now() >= 1000) {
                    triggered = true;
                    virusPayload();
                }
            }
        }
    }

    void crashDiskFull() {
        auto pause = []() {
            this_thread::sleep_for(chrono::seconds(1));
        };

        cout << "\n";
        cout << "Error detected. Analyzing";
        cout.flush();
        for (int i = 0; i < 4; ++i) {
            pause();
            cout << ".";
            cout.flush();
        }
        cout << "\n";                       pause();
        cout << "Error 2\n";                pause();
        cout << "reason: Disk is full.\n";  pause();
        cout << "solution: Restart or use a larger disk.\n"; pause();
        cout << "ps: (Seriously though, no ads. We just mentioned the disk.)\n"; pause();
        cout << "restarting now....\n";     pause();

        reboot = true;
        running = false;
    }

    void crashSysTampered() {
        auto pause = []() {
            this_thread::sleep_for(chrono::seconds(1));
        };

        cout << "\n";
        cout << "Error detected. Analyzing";
        cout.flush();
        for (int i = 0; i < 4; ++i) {
            pause();
            cout << ".";
            cout.flush();
        }
        cout << "\n";                       pause();

        cout << "Error 4\n";                pause();
        cout << "reason: The SYS file has been altered, moved, or deleted.\n"; pause();
        cout << "solution: The system cannot recover by itself.\n"; pause();
        cout << "solution: Contact the F.D.Silicon support team.\n"; pause();
        cout << "ps: Do not touch system files. They are not toys.\n"; pause();
        cout << "restarting now....\n";     pause();

        reboot = true;
        running = false;
    }

    // 修复 #2:lab 的销毁统一走这里,保证 PID=LAB_PID 占用的主内存被回收
    void destroyLab() {
        if (!labCreated) return;
        labCreated = false;
        labMem.reset();
        labFS.reset();
        labProcesses.clear();
        mem.freeByPid(LAB_PID);
    }

    // ============================================================
    //  lab 沙箱命令执行
    // ============================================================
    void executeInLab(const string& line) {
        istringstream iss(line);
        string cmd;
        iss >> cmd;

        if (cmd == "create") {
            string name;
            iss >> name;
            if (name == "virus") {
                cout << "\n  " << tr("检测到危险操作：create virus",
                                     "Dangerous operation detected: create virus")
                     << "\n";
                cout << "  " << tr("不要在家里尝试这项实验。",
                                   "Don't try this at home.") << "\n";
                cout << "  " << tr("lab 已退出。", "lab has exited.") << "\n\n";
                destroyLab();
                return;
            }
        }
        else if (cmd == "format") {
            int n; iss >> n;
            if (n == 0) {
                cout << "\n  " << tr("检测到危险操作：format 0",
                                     "Dangerous operation detected: format 0")
                     << "\n";
                cout << "  " << tr("不要在家里尝试这项实验。",
                                   "Don't try this at home.") << "\n";
                cout << "  " << tr("lab 已退出。", "lab has exited.") << "\n\n";
                destroyLab();
                return;
            }
        }

        if (cmd == "ps") {
            cout << "  " << tr("[lab] PID  名称        状态        优先级  剩余时间",
                               "[lab] PID  Name        State        Prio    Remain")
                 << "\n";
            for (auto& p : labProcesses) {
                cout << "        " << setw(4) << p.pid << "  "
                     << setw(10) << left << p.name << "  "
                     << setw(10) << left << p.stateName() << "  "
                     << setw(6) << p.priority << "  "
                     << p.runTimeLeft << "\n";
            }
        }
        else if (cmd == "create") {
            string name, timeStr;
            int prio, memKB;
            if (!(iss >> name >> prio >> memKB >> timeStr)) {
                cout << "  " << tr("用法: create <名> <优先级> <内存KB> <时间>",
                                   "Usage: create <name> <priority> <memKB> <ticks>")
                     << "\n";
            } else {
                int t = 0;
                if (timeStr == "inf" || timeStr == "INF" || timeStr == "Inf") {
                    t = 999999999;
                } else {
                    try { t = stoi(timeStr); } catch (...) { t = 0; }
                }
                if (t <= 0) {
                    cout << "  " << tr("[lab] 无效的时间", "[lab] Invalid duration") << "\n";
                } else {
                    int pid = labNextPid++;
                    Process p{pid, name, ProcessState::READY, prio, memKB,
                              t, t, -1, false, false};
                    if (labMem->allocate(pid, memKB) < 0) {
                        cout << "  " << tr("[lab] 内存不足", "[lab] Out of memory") << "\n";
                    } else {
                        labProcesses.push_back(p);
                        cout << "  " << tr("[lab] 已创建进程 ", "[lab] Process created: ")
                             << name << " (PID=" << pid << ")\n";
                    }
                }
            }
        }
        else if (cmd == "kill") {
            int pid;
            if (!(iss >> pid)) {
                cout << "  " << tr("用法: kill <pid>", "Usage: kill <pid>") << "\n";
            } else {
                bool found = false;
                for (auto& p : labProcesses) {
                    if (p.pid == pid) {
                        p.state = ProcessState::TERMINATED;
                        labMem->freeByPid(pid);
                        cout << "  " << tr("[lab] 已终止 PID=", "[lab] Terminated PID=")
                             << pid << "\n";
                        found = true;
                        break;
                    }
                }
                if (!found) cout << "  " << tr("[lab] 进程不存在", "[lab] Process not found") << "\n";
            }
        }
        else if (cmd == "mem") {
            labMem->dump();
        }
        else if (cmd == "mkdir") {
            string n; iss >> n;
            if (!n.empty()) {
                MkdirResult r = labFS->mkdir(n);
                if (r == MkdirResult::RESERVED)
                    cout << "  " << tr("该名称保留给系统。", "This name is reserved.") << "\n";
                else if (r == MkdirResult::EXISTS)
                    cout << "  " << tr("目录已存在", "Directory already exists") << "\n";
            } else cout << "  " << tr("用法: mkdir <名>", "Usage: mkdir <name>") << "\n";
        }
        else if (cmd == "touch") {
            string n; iss >> n;
            if (!n.empty()) {
                TouchResult r = labFS->touch(n);
                if (r == TouchResult::RESERVED)
                    cout << "  " << tr("该名称保留给系统。", "This name is reserved.") << "\n";
                else if (r == TouchResult::EXISTS)
                    cout << "  " << tr("文件已存在", "File already exists") << "\n";
            } else cout << "  " << tr("用法: touch <名>", "Usage: touch <name>") << "\n";
        }
        else if (cmd == "write") {
            string n, content;
            iss >> n;
            getline(iss, content);
            if (!content.empty() && content[0] == ' ') content = content.substr(1);
            if (n.empty()) {
                cout << "  " << tr("用法: write <名> <内容>", "Usage: write <name> <content>") << "\n";
            } else {
                WriteResult r = labFS->write(n, content);
                if (r == WriteResult::IS_DIR) {
                    cout << "  " << tr("[lab] 这是一个目录，不能当作文件写入。",
                                       "[lab] It's a directory, cannot be written as a file.")
                         << "\n";
                } else if (r == WriteResult::SYS_TAMPERED ||
                    r == WriteResult::LAB_SECURE_TAMPERED ||
                    r == WriteResult::LAB_SANDBOX_TAMPERED) {
                    cout << "  " << tr("该文件受系统保护，无法写入。",
                                       "This file is system-protected and cannot be written.")
                         << "\n";
                } else if (r == WriteResult::DISK_FULL) {
                    cout << "  " << tr("[lab] 磁盘空间不足（超过 lab 分配的内存）",
                                       "[lab] Disk full (exceeds lab memory)") << "\n";
                }
            }
        }
        else if (cmd == "add") {
            string n, content;
            iss >> n;
            getline(iss, content);
            if (!content.empty() && content[0] == ' ') content = content.substr(1);
            if (n.empty() || content.empty()) {
                cout << "  " << tr("用法: add <文件名> <内容>", "Usage: add <filename> <content>") << "\n";
            } else {
                AppendResult r = labFS->append(n, content);
                if (r == AppendResult::SYS_TAMPERED ||
                    r == AppendResult::LAB_SECURE_TAMPERED ||
                    r == AppendResult::LAB_SANDBOX_TAMPERED) {
                    cout << "  " << tr("该文件受系统保护，无法追加。",
                                       "This file is system-protected and cannot be appended.")
                         << "\n";
                } else if (r == AppendResult::NO_FILE) {
                    cout << "  " << tr("[lab] 文件不存在", "[lab] File not found") << "\n";
                } else if (r == AppendResult::DISK_FULL) {
                    cout << "  " << tr("[lab] 磁盘空间不足（超过 lab 分配的内存）",
                                       "[lab] Disk full (exceeds lab memory)") << "\n";
                }
            }
        }
        else if (cmd == "del") {
            string n; iss >> n;
            if (n.empty()) {
                cout << "  " << tr("用法: del <文件名>", "Usage: del <filename>") << "\n";
            } else {
                DelResult r = labFS->del(n);
                if (r == DelResult::SYS_TAMPERED ||
                    r == DelResult::LAB_SECURE_TAMPERED ||
                    r == DelResult::LAB_SANDBOX_TAMPERED) {
                    cout << "  " << tr("该文件受系统保护，无法删除。",
                                       "This file is system-protected and cannot be deleted.")
                         << "\n";
                } else if (r == DelResult::OK) {
                    cout << "  " << tr("[lab] 已删除文件 ", "[lab] File deleted: ")
                         << n << "\n";
                } else if (r == DelResult::IS_DIR) {
                    cout << "  " << tr("[lab] 这是一个目录，请用 deldir。",
                                       "[lab] It's a directory, use deldir.") << "\n";
                } else {
                    cout << "  " << tr("[lab] 文件不存在。", "[lab] File not found.") << "\n";
                }
            }
        }
        else if (cmd == "deldir") {
            string n; iss >> n;
            if (n.empty()) {
                cout << "  " << tr("用法: deldir <目录名>", "Usage: deldir <dirname>") << "\n";
            } else {
                DelDirResult r = labFS->deldir(n);
                if (r == DelDirResult::SYS_TAMPERED) {
                    cout << "  " << tr("该名称受系统保护，无法删除。",
                                       "This name is system-protected and cannot be deleted.")
                         << "\n";
                } else if (r == DelDirResult::OK) {
                    cout << "  " << tr("[lab] 已删除目录 ", "[lab] Directory deleted: ")
                         << n << "\n";
                } else if (r == DelDirResult::IS_FILE) {
                    cout << "  " << tr("[lab] 这是一个文件，请用 del。",
                                       "[lab] It's a file, use del.") << "\n";
                } else {
                    cout << "  " << tr("[lab] 目录不存在。", "[lab] Directory not found.") << "\n";
                }
            }
        }
        else if (cmd == "cat") {
            string n; iss >> n;
            if (!n.empty()) labFS->read(n);
            else cout << "  " << tr("用法: cat <名>", "Usage: cat <name>") << "\n";
        }
        else if (cmd == "ls") {
            labFS->ls();
        }
        else if (cmd == "filelt") {
            labFS->fileList();
        }
        else if (cmd == "date") {
            cout << "  " << tr("[lab] 系统时间: ", "[lab] System time: ")
                 << clock.dateStr() << "\n";
        }
        else if (cmd == "uptime") {
            cout << "  " << tr("[lab] 运行时长: ", "[lab] Uptime: ")
                 << clock.uptimeStr() << "\n";
        }
        else if (cmd == "help") {
            cout << "  " << tr("lab 支持所有 MiniOS 命令，用 lab. <命令> 调用。",
                               "lab supports all MiniOS commands, use 'lab. <cmd>'.")
                 << "\n";
        }
        else if (cmd == "exit") {
            cout << "  " << tr("退出 lab。", "Exiting lab.") << "\n";
            destroyLab();
            return;
        }
        else if (cmd.empty()) {
            cout << "  " << tr("lab 沙箱就绪。用法: lab. <命令>",
                               "lab sandbox ready. Usage: lab. <command>") << "\n";
        }
        else {
            cout << "  " << tr("[lab] 未知命令: ", "[lab] Unknown command: ")
                 << cmd << "\n";
        }

        cout << "  " << tr("ps: 没有什么危险的事情发生",
                           "ps: Nothing harmful happened.") << "\n";
    }

public:
    Kernel() : mem(RAM_SIZE_INIT) {
        imagePath = diskImagePath();
        loadDisks();
    }

    int start() {
        cout << "\n========== MiniOS " << tr("启动", "Booting") << " ==========\n";
        cout << tr("版本: ", "Version: ") << tr("开发版本 ", "dev build ") << VERSION << "\n";
        cout << tr("内存 ", "Memory ") << ramSize << "KB | "
             << tr("硬盘 ", "Disk ") << DISK_NAME << " ("
             << DISK_SIZE / 1024
             << tr(" KB) | 时间片轮转 slice=", " KB) | Round-Robin slice=")
             << timeSlice << tr(" | 时钟 1 tick=10ms", " | Clock 1 tick=10ms") << "\n";
        cout << tr("系统时间: ", "System time: ") << clock.dateStr() << "\n";
        cout << tr("系统语言: ", "System language: ") << languageName() << "\n";

        createSystemProcess();

        cout << tr("输入 help 查看命令", "Type 'help' for commands") << "\n\n";
        running = true;
        int result = shellLoop();
        cout << tr("系统已退出。", "System exited.") << "\n";
        return result;
    }

    int shellLoop() {
        string line;
        while (running) {
            cout << "MiniOS> ";
            if (!getline(cin, line)) break;
            if (line.empty()) continue;
            execute(line);

            checkVirus();
            if (fatal) return 2;
            if (reboot) return 1;
        }
        return 0;
    }

    // 命令入口:执行完把磁盘状态同步到真实 txt(仅主磁盘;lab 沙箱纯内存,不落盘)
    void execute(const string& line) {
        executeCore(line);
        flushDisk();
    }

    void executeCore(const string& line) {
        if (line.rfind("lab.", 0) == 0) {
            if (!labCreated) {
                cout << "  " << tr("lab 未创建。请先执行: create lab 1 64 inf",
                                   "lab not created. Run: create lab 1 64 inf")
                     << "\n";
                return;
            }
            string sub = line.substr(4);
            while (!sub.empty() && sub[0] == ' ') {
                sub = sub.substr(1);
            }
            executeInLab(sub);
            return;
        }

        istringstream iss(line);
        string cmd;
        iss >> cmd;

        if (cmd == "help") {
            int n;
            if (!(iss >> n)) {
                if (LANG_ZH) {
                    cout <<
R"(  命令列表 (输入 help <编号> 查看详情):
    [ 0]  ps                     显示所有进程（含 SYS）
    [ 1]  create                 创建进程
    [ 2]  kill                   终止进程
    [ 3]  sleep                  让进程睡眠
    [ 4]  run                    调度器一直运行
    [ 5]  step                   运行一个时间片
    [ 6]  tick                   只推进时钟
    [ 7]  date                   显示当前系统时间
    [ 8]  uptime                 显示运行时长
    [ 9]  mem                    显示内存布局
    [10]  mkdir                  创建目录
    [11]  touch                  创建文件
    [12]  write                  写文件（覆盖）
    [13]  cat                    读文件
    [14]  ls                     列出当前目录
    [15]  clear                  清屏
    [16]  exit                   退出
    [17]  add                    向文件追加内容
    [18]  filelt                 文件列表 + 磁盘占用
    [19]  format                 格式化硬盘（format 0 会重启）
    [20]  lang                   切换语言
    [21]  input                  添加硬盘 / RAM
    [22]  disklt                 列出所有硬盘
    [23]  ramlt                  列出 RAM
    [24]  shutdown               关机（可定时）
    [25]  direct                 切换活跃硬盘
    [26]  del                    删除文件
    [27]  deldir                 删除目录
    示例: help 26
)";
                } else {
                    cout <<
R"(  Command list (type 'help <number>' for details):
    [ 0]  ps                     Show all processes (incl. SYS)
    [ 1]  create                 Create a process
    [ 2]  kill                   Terminate a process
    [ 3]  sleep                  Make a process sleep
    [ 4]  run                    Run the scheduler until done
    [ 5]  step                   Run one time slice
    [ 6]  tick                   Advance clock only
    [ 7]  date                   Show current time
    [ 8]  uptime                 Show uptime
    [ 9]  mem                    Show memory layout
    [10]  mkdir                  Create directory
    [11]  touch                  Create file
    [12]  write                  Write file (overwrite)
    [13]  cat                    Read file
    [14]  ls                     List current directory
    [15]  clear                  Clear screen
    [16]  exit                   Exit
    [17]  add                    Append to file
    [18]  filelt                 File list + disk usage
    [19]  format                 Format disk (format 0 reboots)
    [20]  lang                   Switch language
    [21]  input                  Add disk / RAM
    [22]  disklt                 List all disks
    [23]  ramlt                  List RAM
    [24]  shutdown               Shutdown (with optional delay)
    [25]  direct                 Switch active disk
    [26]  del                    Delete file
    [27]  deldir                 Delete directory
    Example: help 26
)";
                }
            } else {
                if (LANG_ZH) {
                    switch (n) {
                        case 0:  cout << "  ps - 显示所有进程\n  用法: ps\n"; break;
                        case 1:  cout << "  create - 创建进程\n  用法: create <名> <优先级> <内存KB> <时间>\n"; break;
                        case 2:  cout << "  kill - 终止进程\n  注意: 杀掉 SYS (PID=0) 会重启！\n  用法: kill <pid>\n"; break;
                        case 3:  cout << "  sleep - 进程睡眠\n  用法: sleep <pid> <ticks>\n"; break;
                        case 4:  cout << "  run - 运行调度器\n  用法: run\n"; break;
                        case 5:  cout << "  step - 单步调度\n  用法: step\n"; break;
                        case 6:  cout << "  tick - 推进时钟\n  用法: tick <n>\n"; break;
                        case 7:  cout << "  date - 显示当前时间\n  用法: date\n"; break;
                        case 8:  cout << "  uptime - 显示运行时长\n  用法: uptime\n"; break;
                        case 9:  cout << "  mem - 内存布局\n  用法: mem\n"; break;
                        case 10: cout << "  mkdir - 创建目录\n  用法: mkdir <名称>\n"; break;
                        case 11: cout << "  touch - 创建文件\n  用法: touch <名称>\n"; break;
                        case 12: cout << "  write - 写文件\n  用法: write <文件名> <内容>\n"; break;
                        case 13: cout << "  cat - 读文件\n  用法: cat <文件名>\n"; break;
                        case 14: cout << "  ls - 列出目录\n  用法: ls\n"; break;
                        case 15: cout << "  clear - 清屏\n  用法: clear\n"; break;
                        case 16: cout << "  exit - 退出系统\n  用法: exit\n"; break;
                        case 17: cout << "  add - 向文件追加内容\n  用法: add <文件名> <内容>\n"; break;
                        case 18: cout << "  filelt - 文件列表\n  用法: filelt\n"; break;
                        case 19: cout << "  format - 格式化硬盘\n  用法: format <pid>\n  format 0 会触发 Error 1\n"; break;
                        case 20: cout << "  lang - 切换语言\n  用法: lang 0 / lang 1\n"; break;
                        case 21: cout << "  input - 添加硬件\n  用法: input disk <大小KB>\n        input ram <大小KB>\n"; break;
                        case 22: cout << "  disklt - 列出硬盘\n  用法: disklt\n"; break;
                        case 23: cout << "  ramlt - 列出 RAM\n  用法: ramlt\n"; break;
                        case 24: cout << "  shutdown - 关机\n  用法: shutdown\n        shutdown t <n>\n        shutdown cancel\n"; break;
                        case 25: cout << "  direct - 切换活跃硬盘\n  用法: direct <disk_pid>\n  示例: direct 1\n"; break;
                        case 26: cout << "  del - 删除文件\n  用法: del <文件名>\n  注意: 系统文件（SYS / lab.secure / lab.sandbox）不可删除。\n"; break;
                        case 27: cout << "  deldir - 删除目录\n  用法: deldir <目录名>\n  注意: 会递归删除目录里的所有内容。\n"; break;
                        default: cout << "  没有编号 " << n << " 的命令 (可用 0 ~ 27)\n";
                    }
                } else {
                    switch (n) {
                        case 0:  cout << "  ps - Show all processes\n  Usage: ps\n"; break;
                        case 1:  cout << "  create - Create a process\n  Usage: create <name> <priority> <memKB> <ticks>\n"; break;
                        case 2:  cout << "  kill - Terminate a process\n  Warning: killing SYS (PID=0) reboots!\n  Usage: kill <pid>\n"; break;
                        case 3:  cout << "  sleep - Make process sleep\n  Usage: sleep <pid> <ticks>\n"; break;
                        case 4:  cout << "  run - Run scheduler\n  Usage: run\n"; break;
                        case 5:  cout << "  step - Single-step scheduler\n  Usage: step\n"; break;
                        case 6:  cout << "  tick - Advance clock\n  Usage: tick <n>\n"; break;
                        case 7:  cout << "  date - Show current time\n  Usage: date\n"; break;
                        case 8:  cout << "  uptime - Show uptime\n  Usage: uptime\n"; break;
                        case 9:  cout << "  mem - Memory layout\n  Usage: mem\n"; break;
                        case 10: cout << "  mkdir - Create directory\n  Usage: mkdir <name>\n"; break;
                        case 11: cout << "  touch - Create file\n  Usage: touch <name>\n"; break;
                        case 12: cout << "  write - Write file\n  Usage: write <filename> <content>\n"; break;
                        case 13: cout << "  cat - Read file\n  Usage: cat <filename>\n"; break;
                        case 14: cout << "  ls - List directory\n  Usage: ls\n"; break;
                        case 15: cout << "  clear - Clear screen\n  Usage: clear\n"; break;
                        case 16: cout << "  exit - Exit system\n  Usage: exit\n"; break;
                        case 17: cout << "  add - Append to file\n  Usage: add <filename> <content>\n"; break;
                        case 18: cout << "  filelt - File list\n  Usage: filelt\n"; break;
                        case 19: cout << "  format - Format disk\n  Usage: format <pid>\n  format 0 triggers Error 1\n"; break;
                        case 20: cout << "  lang - Switch language\n  Usage: lang 0 / lang 1\n"; break;
                        case 21: cout << "  input - Add hardware\n  Usage: input disk <sizeKB>\n        input ram <sizeKB>\n"; break;
                        case 22: cout << "  disklt - List disks\n  Usage: disklt\n"; break;
                        case 23: cout << "  ramlt - List RAM\n  Usage: ramlt\n"; break;
                        case 24: cout << "  shutdown - Shutdown\n  Usage: shutdown\n        shutdown t <n>\n        shutdown cancel\n"; break;
                        case 25: cout << "  direct - Switch active disk\n  Usage: direct <disk_pid>\n  Example: direct 1\n"; break;
                        case 26: cout << "  del - Delete file\n  Usage: del <filename>\n  Note: system files (SYS / lab.secure / lab.sandbox) are protected.\n"; break;
                        case 27: cout << "  deldir - Delete directory\n  Usage: deldir <dirname>\n  Note: recursively deletes all contents.\n"; break;
                        default: cout << "  No command #" << n << " (0 ~ 27)\n";
                    }
                }
            }
        }
        else if (cmd == "ps") {
            cout << tr("  PID  名称        状态        优先级  剩余时间  唤醒时刻",
                       "  PID  Name        State        Prio    Remain    WakeAt")
                 << "\n";
            for (auto& p : processes) {
                cout << "  " << setw(4) << p.pid << "  "
                     << setw(10) << left << p.name << "  "
                     << setw(10) << left << p.stateName() << "  "
                     << setw(6) << p.priority << "  "
                     << setw(8) << p.runTimeLeft << "  ";
                if (p.wakeAtTick >= 0) cout << p.wakeAtTick;
                else cout << "-";
                if (p.isSystem) cout << "   " << tr("[系统进程]", "[SYSTEM]");
                else if (p.isVirus) cout << "   " << tr("[病毒]", "[VIRUS]");
                cout << "\n";
            }
        }
        else if (cmd == "create") {
            string name;
            iss >> name;

            if (name == "virus") {
                createVirusProcess();
                return;
            }

            if (name == "lab") {
                int prio, memKB;
                string timeStr;
                if (!(iss >> prio >> memKB >> timeStr)) {
                    cout << "  " << tr("用法: create lab 1 64 inf",
                                       "Usage: create lab 1 64 inf") << "\n";
                    return;
                }

                if (prio != 1) {
                    cout << "  " << tr("lab的权限级过低。",
                                       "lab's privilege level is too low.") << "\n";
                    return;
                }

                if (memKB < 64) {
                    cout << "  " << tr("你应该给lab至少分配64kb的内存。",
                                       "You should give lab at least 64KB of memory.")
                         << "\n";
                    return;
                }

                if (timeStr != "inf" && timeStr != "INF" && timeStr != "Inf") {
                    cout << "  " << tr("lab的时长太短。",
                                       "lab's duration is too short.") << "\n";
                    return;
                }

                // ★ 检查系统文件是否损坏
                if (labSecureDamaged) {
                    cout << "  " << tr("安全文件已损坏。为了系统安全性，我们不能创建lab。",
                                       "Security file is damaged. For system security, we cannot create lab.")
                         << "\n";
                    return;
                }
                if (labSandboxDamaged) {
                    cout << "  " << tr("沙箱文件损坏。无法创建沙箱",
                                       "Sandbox file is damaged. Cannot create sandbox.")
                         << "\n";
                    return;
                }

                if (mem.allocate(LAB_PID, memKB) < 0) {
                    cout << "  " << tr("[失败] 内存不足，无法创建 lab",
                                       "[FAIL] Out of memory, cannot create lab") << "\n";
                    return;
                }

                labCreated = true;
                labMemory  = memKB;
                labMem = make_unique<MemoryManager>(memKB);
                labFS  = make_unique<FileSystem>(&clock, memKB);
                labProcesses.clear();
                labNextPid = 1000;

                cout << "  " << tr("lab 沙箱已启动 (内存=", "lab sandbox started (memory=")
                     << memKB << tr("KB, 优先级=1, 时间=infinite)",
                                    "KB, priority=1, time=infinite)")
                     << "  @" << clock.dateStr() << "\n";
                cout << "  " << tr("所有命令用 lab. 前缀。",
                                   "Use 'lab. <cmd>' prefix for all commands.")
                     << "\n";
                return;
            }

            int prio, memKB, t;
            if (!(iss >> prio >> memKB >> t)) {
                cout << "  " << tr("用法: create <名> <优先级> <内存KB> <时间>",
                                   "Usage: create <name> <priority> <memKB> <ticks>")
                     << "\n";
            } else {
                createProcess(name, prio, memKB, t);
            }
        }
        else if (cmd == "kill") {
            int pid;
            if (!(iss >> pid)) {
                cout << "  " << tr("用法: kill <pid>", "Usage: kill <pid>") << "\n";
                return;
            }
            auto p = find(pid);
            if (!p) {
                cout << "  " << tr("进程不存在", "Process not found") << "\n";
                return;
            }

            if (p->isSystem) {
                auto pause = []() {
                    this_thread::sleep_for(chrono::seconds(1));
                };
                cout << "\n";
                cout << "Error detected. Analyzing";
                cout.flush();
                for (int i = 0; i < 4; ++i) { pause(); cout << "."; cout.flush(); }
                cout << "\n";                       pause();
                cout << "Error 0\n";                pause();
                cout << "reason: SYS has been killed.\n"; pause();
                cout << "solution: restart.\n";     pause();
                cout << "ps: Maybe next time, don't kill the thing that runs you.\n"; pause();
                cout << "restarting now....\n";     pause();
                reboot = true;
                running = false;
                return;
            }

            p->state = ProcessState::TERMINATED;
            p->wakeAtTick = -1;
            mem.freeByPid(pid);
            cout << "  " << tr("已终止 PID=", "Terminated PID=") << pid << "\n";
        }
        else if (cmd == "sleep") {
            int pid; long long t;
            if (!(iss >> pid >> t)) {
                cout << "  " << tr("用法: sleep <pid> <ticks>",
                                   "Usage: sleep <pid> <ticks>") << "\n";
            } else {
                sleepProcess(pid, t);
            }
        }
        else if (cmd == "step") {
            stepOne();
        }
        else if (cmd == "run") {
            while (!readyQueue.empty() || !sleepQueue.empty()) {
                stepOne();
                checkVirus();
                if (fatal) return;
            }
            cout << "  " << tr("所有进程运行完毕", "All processes finished") << "\n";
        }
        else if (cmd == "tick") {
            long long n;
            if (!(iss >> n)) {
                cout << "  " << tr("用法: tick <n>", "Usage: tick <n>") << "\n";
                return;
            }
            for (long long i = 0; i < n; ++i) doTick();
            cout << "  " << tr("时钟推进 ", "Clock advanced ")
                 << n << tr(" ticks，当前时间 ", " ticks, current time ")
                 << clock.dateStr() << "\n";
        }
        else if (cmd == "date") {
            cout << "  " << tr("系统时间: ", "System time: ") << clock.dateStr() << "\n";
        }
        else if (cmd == "uptime") {
            cout << "  " << tr("运行时长: ", "Uptime: ") << clock.uptimeStr()
                 << "  (" << tr("共 ", "total ") << clock.now() << " ticks)\n";
        }
        else if (cmd == "mem") {
            mem.dump();
        }
        else if (cmd == "mkdir") {
            string n; iss >> n;
            if (!n.empty()) {
                FileSystem* fs = activeFS();
                if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                              "Active disk missing.") << "\n"; return; }
                MkdirResult r = fs->mkdir(n);
                if (r == MkdirResult::RESERVED)
                    cout << "  " << tr("该名称保留给系统。", "This name is reserved.") << "\n";
                else if (r == MkdirResult::EXISTS)
                    cout << "  " << tr("目录已存在", "Directory already exists") << "\n";
            } else cout << "  " << tr("用法: mkdir <名>", "Usage: mkdir <name>") << "\n";
        }
        else if (cmd == "touch") {
            string n; iss >> n;
            if (!n.empty()) {
                FileSystem* fs = activeFS();
                if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                              "Active disk missing.") << "\n"; return; }
                TouchResult r = fs->touch(n);
                if (r == TouchResult::RESERVED)
                    cout << "  " << tr("该名称保留给系统。", "This name is reserved.") << "\n";
                else if (r == TouchResult::EXISTS)
                    cout << "  " << tr("文件已存在", "File already exists") << "\n";
            } else cout << "  " << tr("用法: touch <名>", "Usage: touch <name>") << "\n";
        }
        else if (cmd == "write") {
            string n, content;
            iss >> n;
            getline(iss, content);
            if (!content.empty() && content[0] == ' ') content = content.substr(1);
            if (n.empty()) {
                cout << "  " << tr("用法: write <名> <内容>", "Usage: write <name> <content>") << "\n";
            } else {
                FileSystem* fs = activeFS();
                if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                              "Active disk missing.") << "\n"; return; }
                WriteResult r = fs->write(n, content);
                if (r == WriteResult::IS_DIR) {
                    cout << "  " << tr("这是一个目录，不能当作文件写入（请用 deldir 或换个名字）。",
                                       "It's a directory, cannot be written as a file (use deldir or another name).")
                         << "\n";
                } else if (r == WriteResult::SYS_TAMPERED) {
                    crashSysTampered();
                } else if (r == WriteResult::LAB_SECURE_TAMPERED) {
                    labSecureDamaged = true;
                    cout << "  " << tr("检测到 lab.secure 被篡改。",
                                       "lab.secure has been tampered with.") << "\n";
                } else if (r == WriteResult::LAB_SANDBOX_TAMPERED) {
                    labSandboxDamaged = true;
                    cout << "  " << tr("检测到 lab.sandbox 被篡改。",
                                       "lab.sandbox has been tampered with.") << "\n";
                } else if (r == WriteResult::DISK_FULL) {
                    crashDiskFull();
                }
            }
        }
        else if (cmd == "add") {
            string n, content;
            iss >> n;
            getline(iss, content);
            if (!content.empty() && content[0] == ' ') content = content.substr(1);
            if (n.empty() || content.empty()) {
                cout << "  " << tr("用法: add <文件名> <内容>", "Usage: add <filename> <content>") << "\n";
            } else {
                FileSystem* fs = activeFS();
                if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                              "Active disk missing.") << "\n"; return; }
                AppendResult r = fs->append(n, content);
                if (r == AppendResult::SYS_TAMPERED) {
                    crashSysTampered();
                } else if (r == AppendResult::LAB_SECURE_TAMPERED) {
                    labSecureDamaged = true;
                    cout << "  " << tr("检测到 lab.secure 被篡改。",
                                       "lab.secure has been tampered with.") << "\n";
                } else if (r == AppendResult::LAB_SANDBOX_TAMPERED) {
                    labSandboxDamaged = true;
                    cout << "  " << tr("检测到 lab.sandbox 被篡改。",
                                       "lab.sandbox has been tampered with.") << "\n";
                } else if (r == AppendResult::NO_FILE) {
                    cout << "  " << tr("文件不存在（请先 touch 或 write）",
                                       "File not found (use touch or write first)") << "\n";
                } else if (r == AppendResult::DISK_FULL) {
                    crashDiskFull();
                }
            }
        }
        else if (cmd == "del") {
            string n; iss >> n;
            if (n.empty()) {
                cout << "  " << tr("用法: del <文件名>", "Usage: del <filename>") << "\n";
                return;
            }
            FileSystem* fs = activeFS();
            if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                          "Active disk missing.") << "\n"; return; }
            DelResult r = fs->del(n);
            if (r == DelResult::SYS_TAMPERED) {
                crashSysTampered();
            } else if (r == DelResult::LAB_SECURE_TAMPERED) {
                labSecureDamaged = true;
                cout << "  " << tr("检测到 lab.secure 被删除。",
                                   "lab.secure has been deleted.") << "\n";
            } else if (r == DelResult::LAB_SANDBOX_TAMPERED) {
                labSandboxDamaged = true;
                cout << "  " << tr("检测到 lab.sandbox 被删除。",
                                   "lab.sandbox has been deleted.") << "\n";
            } else if (r == DelResult::OK) {
                cout << "  " << tr("已删除文件 ", "File deleted: ") << n << "\n";
            } else if (r == DelResult::IS_DIR) {
                cout << "  " << tr("删除失败（这是一个目录，请用 deldir）。",
                                   "Delete failed (it's a directory, use deldir).") << "\n";
            } else {
                cout << "  " << tr("删除失败（文件不存在）。",
                                   "Delete failed (file not found).") << "\n";
            }
        }
        else if (cmd == "deldir") {
            string n; iss >> n;
            if (n.empty()) {
                cout << "  " << tr("用法: deldir <目录名>", "Usage: deldir <dirname>") << "\n";
                return;
            }
            FileSystem* fs = activeFS();
            if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                          "Active disk missing.") << "\n"; return; }
            DelDirResult r = fs->deldir(n);
            if (r == DelDirResult::SYS_TAMPERED) {
                crashSysTampered();
            } else if (r == DelDirResult::OK) {
                cout << "  " << tr("已删除目录 ", "Directory deleted: ") << n
                     << tr("（含其所有内容）", " (and all its contents)") << "\n";
            } else if (r == DelDirResult::IS_FILE) {
                cout << "  " << tr("删除失败（这是一个文件，请用 del）。",
                                   "Delete failed (it's a file, use del).") << "\n";
            } else {
                cout << "  " << tr("删除失败（目录不存在）。",
                                   "Delete failed (directory not found).") << "\n";
            }
        }
        else if (cmd == "filelt") {
            FileSystem* fs = activeFS();
            if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                          "Active disk missing.") << "\n"; return; }
            cout << "  " << tr("当前活跃硬盘: PID=", "Active disk: PID=")
                 << activeDiskPid << "\n";
            cout << "  " << tr("镜像文件: ", "Image file: ")
                 << (imagePath.empty() ? string("(memory)") : imagePath) << "\n";
            fs->fileList();
        }
        else if (cmd == "format") {
            int n;
            if (!(iss >> n)) {
                cout << "  " << tr("用法: format <pid>", "Usage: format <pid>") << "\n";
                cout << "  " << tr("format 0 会触发 Error 1", "format 0 triggers Error 1") << "\n";
                return;
            }

            if (n == 0) {
                auto pause = []() {
                    this_thread::sleep_for(chrono::seconds(1));
                };
                cout << "\n";
                cout << "Error detected. Analyzing";
                cout.flush();
                for (int i = 0; i < 4; ++i) { pause(); cout << "."; cout.flush(); }
                cout << "\n";                       pause();
                cout << "Error 1\n";                pause();
                cout << "reason: Disk format requested.\n"; pause();
                cout << "solution: restart.\n";     pause();
                cout << "ps: Restart. It fixes everything, even you.\n"; pause();
                cout << "restarting now....\n";     pause();
                reboot = true;
                running = false;
                return;
            }

            bool found = false;
            for (auto& d : disks) {
                if (d.pid == n) {
                    found = true;
                    auto it = diskFSs.find(n);
                    if (it != diskFSs.end()) it->second->clear();
                    cout << "  " << tr("已格式化硬盘 ", "Formatted disk ")
                         << d.name << " (PID=" << n << ")\n";
                    break;
                }
            }
            if (!found) {
                cout << "  " << tr("找不到 PID=", "No disk with PID=") << n << "\n";
            }
        }
        else if (cmd == "lang") {
            int n;
            if (!(iss >> n)) {
                cout << "  " << tr("用法: lang <0|1>", "Usage: lang <0|1>") << "\n";
                return;
            }
            if (n == 0) {
                LANG_ZH = false;
                cout << "  Language switched to: English\n";
            } else if (n == 1) {
                LANG_ZH = true;
                cout << "  语言已切换为: 中文\n";
            } else {
                cout << "  " << tr("只支持 lang 0 或 lang 1",
                                   "Only 'lang 0' or 'lang 1' is supported") << "\n";
            }
        }
        else if (cmd == "input") {
            string type;
            int size;
            if (!(iss >> type >> size)) {
                cout << "  " << tr("用法: input disk <大小KB>",
                                   "Usage: input disk <sizeKB>") << "\n";
                cout << "  " << tr("      input ram <大小KB>",
                                   "      input ram <sizeKB>") << "\n";
                return;
            }
            if (size <= 0) {
                cout << "  " << tr("大小必须 > 0", "Size must be > 0") << "\n";
                return;
            }

            if (type == "disk") {
                int pid = nextDiskPid++;
                string name = "disk" + to_string(pid);
                disks.push_back({pid, name, size});
                diskFSs[pid] = make_unique<FileSystem>(&clock, size * 1024, imagePath);
                cout << "  " << tr("已添加硬盘 ", "Disk added: ")
                     << name << " (PID=" << pid
                     << tr(", 大小=", ", size=") << size
                     << tr("KB)", "KB)") << "  @" << clock.dateStr() << "\n";
            }
            else if (type == "ram") {
                ramSize += size;
                mem.expand(size);
                cout << "  " << tr("已增加 RAM ", "RAM increased by ")
                     << size << tr("KB，当前 RAM=", "KB, current RAM=")
                     << ramSize << tr("KB", "KB")
                     << tr("（空闲内存 ", " (free memory ")
                     << mem.freeSize() << tr("KB）", "KB)")
                     << "  @" << clock.dateStr() << "\n";
            }
            else {
                cout << "  " << tr("未知类型: ", "Unknown type: ") << type << "\n";
                cout << "  " << tr("只支持 disk 或 ram",
                                   "Only 'disk' or 'ram' is supported") << "\n";
            }
        }
        else if (cmd == "disklt") {
            cout << "  " << tr("硬盘列表:", "Disk list:") << "\n";
            cout << "  PID  名称        大小(KB)   状态\n";
            int total = 0;
            for (auto& d : disks) {
                cout << "  " << setw(4) << d.pid << "  "
                     << setw(10) << left << d.name << "  "
                     << setw(8) << d.sizeKB << "   ";
                if (d.pid == activeDiskPid)
                    cout << tr("[活跃]", "[ACTIVE]");
                else
                    cout << "-";
                cout << "\n";
                total += d.sizeKB;
            }
            cout << "  " << tr("共 ", "Total ") << disks.size()
                 << tr(" 块硬盘, 总容量 ", " disk(s), total ") << total
                 << " KB (" << total / 1024 << " MB)\n";
        }
        else if (cmd == "ramlt") {
            cout << "  " << tr("RAM 信息:", "RAM info:") << "\n";
            cout << "  " << tr("初始 RAM: ", "Initial RAM: ") << RAM_SIZE_INIT << " KB\n";
            cout << "  " << tr("当前 RAM: ", "Current RAM: ") << ramSize << " KB\n";
            cout << "  " << tr("已用 RAM: ", "Used RAM: ")
                 << (ramSize - mem.freeSize()) << " KB\n";
            cout << "  " << tr("空闲 RAM: ", "Free RAM: ")
                 << mem.freeSize() << " KB\n";
        }
        else if (cmd == "shutdown") {
            string arg;
            if (!(iss >> arg)) {
                cout << "  " << tr("正在关闭系统...", "Shutting down...") << "\n";
                running = false;
                return;
            }

            if (arg == "cancel") {
                if (shutdownPending) {
                    shutdownPending = false;
                    shutdownAtTick = -1;
                    cout << "  " << tr("已取消关机计划。",
                                       "Shutdown canceled.") << "\n";
                } else {
                    cout << "  " << tr("没有待执行的关机计划。",
                                       "No pending shutdown.") << "\n";
                }
                return;
            }

            if (arg == "t") {
                long long n;
                if (!(iss >> n)) {
                    cout << "  " << tr("用法: shutdown t <ticks>",
                                       "Usage: shutdown t <ticks>") << "\n";
                    return;
                }
                if (n <= 0) {
                    cout << "  " << tr("时间必须 > 0", "Time must be > 0") << "\n";
                    return;
                }
                shutdownPending = true;
                shutdownAtTick = clock.now() + n;
                cout << "  " << tr("系统将在 ", "System will shutdown at tick ")
                     << shutdownAtTick << tr(" 时刻关机", "")
                     << " (" << tr("还剩 ", "in ") << n << tr(" ticks", " ticks") << ")\n";
                cout << "  " << tr("输入 shutdown cancel 可取消。",
                                   "Type 'shutdown cancel' to cancel.") << "\n";
                return;
            }

            cout << "  " << tr("用法: shutdown", "Usage: shutdown") << "\n";
            cout << "  " << tr("      shutdown t <ticks>",
                               "      shutdown t <ticks>") << "\n";
            cout << "  " << tr("      shutdown cancel",
                               "      shutdown cancel") << "\n";
        }
        else if (cmd == "direct") {
            int n;
            if (!(iss >> n)) {
                cout << "  " << tr("用法: direct <disk_pid>",
                                   "Usage: direct <disk_pid>") << "\n";
                cout << "  " << tr("当前活跃硬盘: PID=", "Current active disk: PID=")
                     << activeDiskPid << "\n";
                return;
            }
            auto it = diskFSs.find(n);
            if (it == diskFSs.end()) {
                cout << "  " << tr("找不到 PID=", "No disk with PID=") << n << "\n";
                return;
            }
            activeDiskPid = n;
            string name;
            for (auto& d : disks)
                if (d.pid == n) { name = d.name; break; }
            cout << "  " << tr("已切换到硬盘 ", "Switched to disk ")
                 << name << " (PID=" << n << ")\n";
            cout << "  " << tr("后续文件操作都会写在该盘上。",
                               "All subsequent file operations go to this disk.") << "\n";
        }
        else if (cmd == "cat") {
            string n; iss >> n;
            if (!n.empty()) {
                FileSystem* fs = activeFS();
                if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                              "Active disk missing.") << "\n"; return; }
                fs->read(n);
            } else cout << "  " << tr("用法: cat <名>", "Usage: cat <name>") << "\n";
        }
        else if (cmd == "ls") {
            FileSystem* fs = activeFS();
            if (!fs) { cout << "  " << tr("活跃硬盘不存在。",
                                          "Active disk missing.") << "\n"; return; }
            fs->ls();
        }
        else if (cmd == "clear") {
            for (int i = 0; i < 40; ++i) cout << "\n";
        }
        else if (cmd == "exit") {
            running = false;
        }
        else {
            cout << "  " << tr("未知命令: ", "Unknown command: ")
                 << cmd << " " << tr("(输入 help)", "(type 'help')") << "\n";
        }
    }

    void stepOne() {
        for (int i = 0; i < timeSlice; ++i) doTick();

        if (readyQueue.empty()) {
            if (sleepQueue.empty()) {
                cout << "  " << tr("[调度] 就绪队列为空", "[Sched] Ready queue is empty") << "\n";
                return;
            }
            cout << "  " << tr("[调度] 无就绪进程，CPU 空闲，等待唤醒...",
                               "[Sched] No ready process, CPU idle, waiting...") << "\n";
            long long target = -1;
            for (int pid : sleepQueue) {
                auto p = find(pid);
                if (p && p->wakeAtTick > 0)
                    target = (target < 0) ? p->wakeAtTick
                                          : min(target, p->wakeAtTick);
            }
            while (readyQueue.empty() && !sleepQueue.empty()) {
                doTick();
                if (target > 0 && clock.now() >= target) break;
            }
            if (readyQueue.empty()) return;
        }

        // 修复 #3:用循环跳过已终止的僵尸 PID;原先递归调用 stepOne() 会重复推进
        // timeSlice 个 tick(时钟被污染),且僵尸越多递归越深
        Process* p = nullptr;
        int pid = -1;
        while (!readyQueue.empty()) {
            int cand = readyQueue.front();
            readyQueue.pop_front();
            auto cp = find(cand);
            if (cp && cp->state != ProcessState::TERMINATED) { pid = cand; p = cp; break; }
        }
        if (!p) {
            cout << "  " << tr("[调度] 就绪队列中没有可运行进程",
                               "[Sched] No runnable process in ready queue") << "\n";
            return;
        }

        p->state = ProcessState::RUNNING;
        int run = min(timeSlice, p->runTimeLeft);
        p->runTimeLeft -= run;
        cout << "  " << tr("[调度] PID=", "[Sched] PID=") << pid
             << " (" << p->name << ") " << tr("运行 ", "ran ")
             << run << tr(" ticks, 剩余 ", " ticks, remaining ")
             << p->runTimeLeft
             << "  @" << clock.dateStr() << "\n";

        if (p->runTimeLeft <= 0) {
            p->state = ProcessState::TERMINATED;
            mem.freeByPid(pid);
            cout << "          " << tr("进程 ", "Process ") << p->name
                 << tr(" 结束，内存已回收", " finished, memory reclaimed") << "\n";
        } else {
            p->state = ProcessState::READY;
            readyQueue.push_back(pid);
        }
    }
};

// ---------- 6. miniBIOS ----------
bool runBIOS(bool osAvailable = true) {
    auto pause = []() {
        this_thread::sleep_for(chrono::seconds(1));
    };

    cout << "miniBIOS (" << BIOS_VERSION << ") launched.\n";
    cout << "finding CPU...\n";
    cout << "CPU Found! CPU name: " << CPU_NAME << "\n";
    cout << "F.D.Silicon co. All right reserved.\n";
    cout << "Disk Found! Disk name: " << DISK_NAME << "\n";
    cout << "reading memory for OS...\n";

    if (!osAvailable) {
        cout << "OS not found!\n";
        cout << "\n  No OS found.\n";
        cout << "  " << tr("系统已被病毒彻底摧毁，无法重启。",
                           "The system has been completely destroyed. Cannot reboot.")
             << "\n";
        pause();
        return false;
    }

    cout << "OS found! name: miniOS.\n";

    cout << "launching";
    cout.flush();
    for (int i = 0; i < 4; ++i) {
        pause();
        cout << ".";
        cout.flush();
    }
    cout << "\n";

    pause();
    return true;
}

// ---------- 7. main ----------
int main() {
    detectLanguage();

    bool osAvailable = true;

    while (true) {
        if (!runBIOS(osAvailable)) {
            break;
        }

        Kernel os;
        int result = os.start();

        if (result == 0) break;
        if (result == 2) {
            osAvailable = false;
        }
    }
    return 0;
}
