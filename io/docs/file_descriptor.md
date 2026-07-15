# 文件描述符（File Descriptor）底层原理

## 1. 它是什么

**文件描述符（fd）就是一个非负整数**。在 C 代码里：

```c
int fd = open("/tmp/foo", O_RDONLY);
// fd == 3  ← 就一个 int，没了
```

这个整数是**进程打开文件表（per-process open file table）的索引**。你可以把它理解为内核给进程发的一张"门牌号"，进程拿着这个号码去内核办事。

## 2. 三个关键数据结构（Linux 内核）

当你调用 `open()` / `socket()` / `pipe()` 时，内核创建了 **三层结构**：

```
进程 A (pid=1000)                    进程 B (pid=2000)
┌─────────────────────┐              ┌─────────────────────┐
│ files_struct        │              │ files_struct        │
│   fdtable           │              │   fdtable           │
│   ┌───┬───────────┐ │              │   ┌───┬───────────┐ │
│   │ 0 │ → stdin   │ │              │   │ 0 │ → stdin   │ │
│   │ 1 │ → stdout  │ │              │   │ 1 │ → stdout  │ │
│   │ 2 │ → stderr  │ │              │   │ 2 │ → stderr  │ │
│   │ 3 │ → ────────┼─┼──────────┐   │   │ 3 │ → ────────┼─┼───┐
│   │ 4 │ → socket  │ │          │   │   │   │           │ │   │
│   └───┴───────────┘ │          │   │   └───┴───────────┘ │   │
└─────────────────────┘          │   └─────────────────────┘   │
                                 │                             │
              ┌──────────────────┘          ┌──────────────────┘
              ▼                              ▼
┌─────────────────────────────┐  ┌─────────────────────────────┐
│ struct file (打开文件描述)    │  │ struct file (同一个文件)      │
│   f_count = 1  (引用计数)    │  │   f_count = 1               │
│   f_pos   = 0  (当前偏移)    │  │   f_pos   = 1024            │
│   f_flags = O_RDONLY        │  │   f_flags = O_RDWR          │
│   f_inode ──────────────────┼──│── f_inode (指向同一个 inode)  │
│   f_op ─────────────────────┼──│── f_op (文件操作函数表)       │
└─────────────────────────────┘  └─────────────────────────────┘
              │                              │
              └──────────────┬───────────────┘
                             ▼
              ┌─────────────────────────────┐
              │ struct inode (文件本体)       │
              │   i_ino  = 654321 (inode号)  │
              │   i_size = 4096   (大小)     │
              │   i_mode = 0644   (权限)     │
              │   i_private → ext4 磁盘位置  │
              └─────────────────────────────┘
```

### 2.1 第一层：进程级 `fdtable`（`struct files_struct`）

```c
// include/linux/fdtable.h (简化)
struct files_struct {
    atomic_t count;              // 引用计数（线程共享）
    struct fdtable __rcu *fdt;   // 真正的 fd 数组
};

struct fdtable {
    unsigned int max_fds;        // 数组容量
    struct file __rcu **fd;      // fd[0], fd[1], ..., fd[max_fds-1]
                                 // 每个元素是指向 struct file 的指针
    unsigned long *close_on_exec;
    unsigned long *open_fds;     // 位图，标记哪些 fd 已分配
};
```

- `fd[3]` 就是文件描述符 3 对应的 `struct file*`
- 找 fd 是 O(1) 数组索引，不是遍历
- `open_fds` 是位图，分配新 fd 时找第一个 0 位

### 2.2 第二层：打开文件实例（`struct file`）

```c
// include/linux/fs.h (简化)
struct file {
    struct path     f_path;      // 文件路径 + 挂载点
    struct inode    *f_inode;    // 指向 inode
    const struct file_operations *f_op;  // 函数指针表 ← 关键！
    loff_t          f_pos;      // 当前读写位置
    fmode_t         f_mode;     // 读写模式
    atomic_long_t   f_count;    // 引用计数
    void            *private_data; // 驱动私有数据（socket 就是 struct socket*）
    // ...
};
```

**重点**：`fork()` 后父子进程的 fdtable 各自独立，但 `struct file` 共享（`f_count++`）。所以父子可以同时操作同一个文件偏移。

### 2.3 第三层：文件本体（`struct inode`）

inode 代表磁盘上真正的文件，包含大小、权限、磁盘块位置等。所有打开同一个文件的 `struct file` 共享同一个 inode。

## 3. 文件操作函数表（`f_op`）——"一切皆文件"的基石

```c
struct file_operations {
    struct module *owner;
    loff_t (*llseek) (struct file *, loff_t, int);
    ssize_t (*read)   (struct file *, char __user *, size_t, loff_t *);
    ssize_t (*write)  (struct file *, const char __user *, size_t, loff_t *);
    int (*open)   (struct inode *, struct file *);
    int (*release)(struct inode *, struct file *);
    int (*mmap)   (struct file *, struct vm_area_struct *);
    unsigned int (*poll) (struct file *, struct poll_table_struct *);  // ← select/poll 的核心
    // ...
};
```

**不同的文件类型，指向不同的 `file_operations`：**

```c
// 普通文件 (ext4)
file->f_op = &ext4_file_operations;
// ext4_file_operations.read  → 从磁盘块读取

// socket
file->f_op = &socket_file_ops;
// socket_file_ops.read → 从 socket 接收缓冲区读取

// pipe
file->f_op = &pipefifo_fops;
// pipefifo_fops.read → 从管道环形缓冲区读取
```

这就是"一切皆文件"的实现机制：**上层统一调用 `read(fd, buf, n)`，内核根据 `fd → struct file → f_op → read()` 分发到不同实现。**

## 4. 文件描述符的生命周期

```
用户调用                     内核行为
─────────────────────       ─────────────────────────────────
fd = open("/a.txt")    →    1. 找到 inode
                             2. 分配 struct file
                             3. 在 fdtable 找最小空闲位，指向该 file
                             4. 返回索引号（int fd）

read(fd, buf, 1024)    →    1. fdtable[fd] → struct file
                             2. file->f_op->read(file, buf, 1024, &file->f_pos)
                             3. file->f_pos += 实际读取字节数

close(fd)              →    1. fdtable[fd] = NULL
                             2. file->f_count--
                             3. 如果 f_count == 0，释放 struct file
                             4. 如果这是最后一个引用，可能 flush/释放 inode
```

## 5. 进程 fd 上限

```bash
# 查看当前进程的 fd 数量
ls -la /proc/self/fd/

# 查看软限制（ulimit -n）
ulimit -n          # 通常是 1024 或 256
ulimit -n 65536    # 调大

# 查看硬限制
cat /proc/sys/fs/file-max   # 系统级全局上限
```

**为什么默认是 1024？** 历史原因：早期的 `fd_set` 用 1024 位位图（`FD_SETSIZE`），select 只能处理 fd < 1024。这个限制和内核的 fdtable 容量是两码事——fdtable 可以动态扩容，只是 select 受限于 `FD_SETSIZE`。

## 6. 与 Windows 的关键差异

| | Linux / macOS | Windows |
|---|---|---|
| fd 类型 | `int` | `HANDLE` / `SOCKET`（不透明指针） |
| 文件 / socket 统一 | 是，共用 `read/write` | 否，`ReadFile` vs `recv` |
| fd 编号 | 递增分配最小可用 | 不透明句柄，不可做算术 |
| select 函数 | `::select()` | `::select()`（仅对 socket） |
| 关闭 | `close(fd)` | `CloseHandle(h)` / `closesocket(s)` |

Windows 的 `select()` **只能用于 socket**，不支持普通文件和管道——这是 `winsock2` 的 select 实现决定的。Linux 的 select 适用于任何 fd。

## 7. 关键命令

```bash
# 查看进程打开的 fd
ls -l /proc/<pid>/fd/
lsof -p <pid>

# 查看某个 fd 指向什么
readlink /proc/<pid>/fd/3     # → "socket:[12345]" 或 "/home/user/file"

# 查看 fd 的内核信息
cat /proc/<pid>/fdinfo/3
# pos:    0
# flags:  0100002
# mnt_id: 15
```

## 8. 回到你的代码

在你的 `Selector` 里：

```cpp
using socket_t = int;  // 这只是索引号

// 当你 write(fd, buf, len) 时：
// 内核: fdtable[fd] → struct file → f_op->write() → socket 层的 sendmsg()
//                                                      ↓
//                                               内核 socket 发送缓冲区
//                                                      ↓
//                                               TCP 协议栈 → 网卡
```

这个 `fd` 本身不存数据，它是你在用户态打开内核那扇门的钥匙。
