# select — I/O 多路复用实现

## 1. 这是什么

**select** 是 POSIX 提供的最经典的 I/O 多路复用（I/O multiplexing）系统调用。它允许**单个线程同时监听多个文件描述符（fd）**，当其中任意一个 fd 变为可读 / 可写 / 异常状态时返回，从而在一个线程内处理多个连接，而不需要为每个连接创建一个线程。

本项目将这层 C 语言系统调用封装成一个现代 C++ 类 `select_lab::Selector`，提供类型安全、RAII 风格的接口。

### 核心概念

```
                  ┌──────────────┐
                  │   Selector   │
                  │              │
   fd_set  ──────▶│  fd  事件     │──────▶ wait() 阻塞，直到任一 fd 就绪
   (read/write/   │  0  READ     │
    error)        │  1  READ     │       返回就绪的 fd 列表
                  │  2  WRITE    │
                  │  3  READ     │
                  └──────────────┘
```

### select vs epoll vs poll

| 特性 | select | poll | epoll (Linux) |
|------|--------|------|---------------|
| 跨平台 | ✅ POSIX + Windows | ✅ POSIX | ❌ Linux only |
| fd 数量限制 | `FD_SETSIZE` (通常 1024) | 无硬限制 | 无硬限制 |
| 内核态开销 | O(n) 每次扫描全部 fd | O(n) | O(1) 事件驱动 |
| 适用场景 | 学习、小规模、跨平台 | 中等规模 | 高并发十万级 |

> **学习 select 的价值**：它是最基础的 I/O 多路复用原语。理解 select 后再学 epoll/kqueue/IOCP 会容易很多。

---

## 2. 项目目标

- [ ] 用 C++17 封装 `select()` 系统调用，提供 `Selector` 类
- [ ] 支持 **添加 / 修改 / 删除** 被监听的 fd
- [ ] 支持 **超时等待**（-1 无限等待、0 立即返回、>0 毫秒超时）
- [ ] 正确区分 **READ / WRITE / ERROR** 三种事件
- [ ] 跨平台：macOS ✅ / Linux ✅ / Windows（通过 `#ifdef` 预留接口）
- [ ] 附带 TCP Echo Server 示例，验证多连接场景
- [ ] 附带单元测试，覆盖边界条件

---

## 3. 项目结构

```
io/select/
├── CMakeLists.txt               # CMake 构建配置
├── README.md                    # ← 本文档
├── include/
│   └── select/
│       └── selector.h           # 公开头文件（API 声明 + 文档注释）
├── src/
│   └── selector.cpp             # 实现文件（你需要填写的部分）
├── examples/
│   └── tcp_echo_server.cpp      # TCP Echo 服务器（用 Selector 实战）
└── tests/
    └── test_selector.cpp        # 单元测试（8 个用例）
```

---

## 4. 构建与运行

### macOS / Linux

```bash
cd io/select
mkdir -p build && cd build
cmake ..
make

# 跑测试
ctest --output-on-failure
# 或直接
./test_selector

# 跑示例
./tcp_echo_server 8080
# 另开终端: nc localhost 8080
```

### Windows（预留）

```bash
cd io/select
mkdir build && cd build
cmake .. -G "Visual Studio 17 2022"
cmake --build . --config Release
```

---

## 5. API 速览

```cpp
#include "select/selector.h"

select_lab::Selector sel;

// 添加监听
sel.add(socket_fd, static_cast<int>(Selector::Event::READ));
sel.add(socket_fd, static_cast<int>(Selector::Event::READ) 
                 | static_cast<int>(Selector::Event::WRITE));  // 同时监听读写

// 修改监听事件
sel.modify(socket_fd, static_cast<int>(Selector::Event::WRITE));

// 移除
sel.remove(socket_fd);

// 等待事件（阻塞）
std::vector<Selector::ActiveEvent> events;
int n = sel.wait(events, 1000);  // 1 秒超时，-1 为无限等待
for (auto& ev : events) {
    if (ev.events & static_cast<int>(Selector::Event::READ)) {
        // fd 可读，调用 recv / read / accept
    }
    if (ev.events & static_cast<int>(Selector::Event::WRITE)) {
        // fd 可写
    }
}
```

---

## 6. 你需要实现什么

### 文件：`src/selector.cpp`

文件中每个函数都有 `// TODO` 注释指引你。以下是逐函数说明：

#### 6.1 `add(socket_t fd, int events)`

- **输入校验**：`fd < 0`（POSIX）或 `fd == INVALID_SOCKET`（Windows）应返回 `false`
- **去重**：如果 `fd` 已在 `entries_` 中，返回 `false`（要修改事件请用 `modify()`）
- **添加**：`entries_.push_back({fd, events})`

#### 6.2 `remove(socket_t fd)`

- 在 `entries_` 中查找 `fd`，找到则 erase，返回 `true`
- 找不到返回 `false`

#### 6.3 `modify(socket_t fd, int events)`

- 在 `entries_` 中查找 `fd`，更新其 `events` 字段，返回 `true`
- 找不到返回 `false`

#### 6.4 `contains(socket_t fd)` / `count()` / `clear()`

- 直接基于 `entries_` 实现即可

#### 6.5 `do_select(...)` — **核心函数**

这是整个项目的核心，按以下步骤实现：

```
步骤 1: 清空 out_events
步骤 2: 用 FD_ZERO 初始化 fd_set 读/写/异常集合
        fd_set readfds, writefds, errorfds;
        FD_ZERO(&readfds); FD_ZERO(&writefds); FD_ZERO(&errorfds);
步骤 3: 遍历 entries_，对每个 entry：
        - 如果 events & READ:  FD_SET(fd, &readfds)
        - 如果 events & WRITE: FD_SET(fd, &writefds)
        - 如果 events & ERROR: FD_SET(fd, &errorfds)
        - 跟踪 nfds = max(nfds, fd + 1)
步骤 4: 构造 struct timeval：
        timeout_ms == -1 → tv = nullptr（无限等待）
        timeout_ms ==  0 → tv = {0, 0}（立即返回 / poll）
        timeout_ms >   0 → tv = {ms/1000, (ms%1000)*1000}
步骤 5: 调用 ::select(nfds, &readfds, &writefds, &errorfds, tv)
步骤 6: 如果返回值 <= 0，直接返回（0 = 超时，-1 = 错误）
步骤 7: 如果返回值 > 0，再次遍历 entries_，对每个 entry：
        - FD_ISSET(fd, &readfds)  → push ActiveEvent{fd, READ}
        - FD_ISSET(fd, &writefds) → push ActiveEvent{fd, WRITE}
        - FD_ISSET(fd, &errorfds) → push ActiveEvent{fd, ERROR}
        注意：一个 fd 可能同时触发多个事件
步骤 8: 返回 out_events.size()
```

### 文件：`examples/tcp_echo_server.cpp`

- 代码框架已写好，关键部分被注释掉了（标记 `// TODO after implementing Selector`）
- 等你实现完 `Selector`，取消注释即可运行完整示例

---

## 7. 关键知识点 & 踩坑提醒

### 7.1 `FD_SETSIZE` 限制

默认 `FD_SETSIZE = 1024`，意味着 `select()` 最多监听 1024 个 fd。如果你的 fd 编号 ≥ 1024，**`FD_SET` 会越界写内存导致未定义行为**。生产代码需要做边界检查：

```cpp
if (fd >= FD_SETSIZE) {
    // 拒绝添加，或提示用户使用 poll / epoll
    return false;
}
```

### 7.2 `nfds` 参数（仅 POSIX）

`select(nfds, ...)` 的第一个参数是 **max(fd) + 1**，不是 fd 数量。Windows 忽略此参数（传什么都行），但 POSIX 必须正确。

### 7.3 `fd_set` 是值类型，每次都要重建

`select()` 返回时会**修改**传入的 `fd_set`（把未就绪的 fd 清除），所以**每次调用 `wait()` 前必须重新 FD_ZERO + FD_SET**。这就是为什么我们用 `entries_` 保存原始事件掩码。

### 7.4 `timeval` 也可能被修改

Linux 上 `select()` 可能会修改 `timeval`（写入剩余时间），macOS 不会。不要依赖返回值后的 `timeval` 值。

### 7.5 跨平台差异

| 细节 | macOS / Linux | Windows |
|------|-------------|---------|
| 头文件 | `<sys/select.h>` | `<winsock2.h>` |
| fd 类型 | `int` | `SOCKET`（`uint64_t`） |
| nfds 参数 | 必须正确 | 忽略 |
| close fd | `close(fd)` | `closesocket(fd)` |
| 网络初始化 | 无需 | `WSAStartup` / `WSACleanup` |
| `fd_set` 实现 | 位图数组 | 计数 + 数组 |

本项目头文件已用 `#ifdef PLATFORM_WINDOWS` 和 `socket_t` 类型别名处理了这些差异。

---

## 8. 验收标准

实现完成后，以下 8 个测试应全部通过：

```
=== Selector Tests ===
  [1] add + contains ... PASS
  [2] add duplicate fd should fail ... PASS
  [3] remove ... PASS
  [4] modify event mask ... PASS
  [5] clear all fds ... PASS
  [6] wait — detects readable fd ... PASS
  [7] wait — timeout returns 0 ... PASS
  [8] wait — detects writable fd ... PASS

=== Results ===
  Total:  8
  Passed: 8
  Failed: 0
```

以及 TCP Echo Server 可以同时处理多个 nc 客户端连接，echo 回任意输入。

---

## 9. 进阶（选做）

- [ ] 支持超过 `FD_SETSIZE` 的 fd（动态分配 `fd_set`？不行，select 不支持。提示用户切换到 poll）
- [ ] 封装成一个 **回调驱动** 的 `EventLoop` 类（注册回调 → wait → 触发回调）
- [ ] 实现 **Windows 版本**（WSAStartup/cleanup、closesocket）
- [ ] 性能对比：用 `dprintf`/`strace` 对比 select vs poll vs epoll 的系统调用开销
- [ ] 实现 `Selector::wait_until(deadline)` 支持 `std::chrono::time_point`

---

## 10. 底层知识文档（`docs/`）

| 文档 | 内容 |
|------|------|
| [`file_descriptor.md`](docs/file_descriptor.md) | 文件描述符的本质：fdtable → struct file → inode 三层结构，一切皆文件的实现机制 |
| [`socket_internals.md`](docs/socket_internals.md) | socket 内核实现：struct sock、sk_buff、收发缓冲区、read/write 的数据流 |
| [`select_mechanism.md`](docs/select_mechanism.md) | select 内核实现：do_select 循环、poll 回调、等待队列、唤醒链路、性能分析 |

## 11. 参考资源

- `man 2 select` — 官方手册页
- [Beej's Guide to Network Programming](https://beej.us/guide/bgnet/html/)
- [select_tut(2)](https://man7.org/linux/man-pages/man2/select_tut.2.html) — select 教程
- 《UNIX 网络编程 卷一》第 6 章 — I/O 复用
