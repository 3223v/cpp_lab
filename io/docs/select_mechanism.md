# select() 内核实现原理

## 1. select 的调用栈

```
用户态:  ::select(nfds, &readfds, &writefds, &errorfds, &timeout)
           │
           ▼ 系统调用 (syscall number: 93 on x86_64)
内核态:  __x64_sys_select()          // arch/x86/kernel/sys_x86_64.c 或
         │                           // 对应 SYSCALL_DEFINE5(select, ...)
         ▼
        kern_select()                // fs/select.c
         │
         ▼
        core_sys_select(n, &readfds, &writefds, &errorfds, &end_time)
         │
         │  1. 分配内核栈上的 fd_set 副本（每个 128 字节 = 1024 位）
         │  2. copy_from_user: 把用户传入的 fd_set 拷到内核栈
         │  3. 调用 do_select(n, &fds, &end_time)
         │  4. copy_to_user: 把结果拷回用户态 fd_set
         │  5. 返回就绪 fd 数量
         ▼
        do_select(n, fds, end_time)
         │
         │  核心循环：遍历所有 fd，调用各驱动的 poll 函数
         │
         ▼
        遍历 fd 0..n-1
         │
         │  if (FD_ISSET(i, &readfds))
         │      file = fdtable[i]
         │      mask = file->f_op->poll(file, &poll_table)
         │      if (mask & POLLIN)    → 该 fd 就绪，计数 +1
         │      if (mask & POLLOUT)   → 该 fd 就绪，计数 +1
         │
         ▼
        如果就绪计数 > 0 → 跳出循环，返回
        如果就绪计数 = 0 → 把自己挂到等待队列 → 调度出去（睡眠）
```

## 2. `do_select()` 核心逻辑（简化版）

```c
// fs/select.c — 简化后的逻辑
static int do_select(int n, fd_set_bits *fds, struct timespec64 *end_time)
{
    int retval = 0;  // 就绪的 fd 总数

    for (;;) {  // 无限循环，直到有事件或超时
        unsigned long *rinp, *routp, *rexp, *inp, *outp, *exp;
        
        inp  = fds->in;   outp  = fds->out;   exp  = fds->ex;
        rinp = fds->res_in; routp = fds->res_out; rexp = fds->res_ex;
        // res_* 用于收集就绪结果

        // ── 扫描所有 fd ──
        for (int i = 0; i < n; ++rinp, ++routp, ++rexp) {
            unsigned long in, out, ex, all_bits;
            unsigned long res_in = 0, res_out = 0, res_ex = 0;

            // 一次处理 BITS_PER_LONG 个 fd（64 个，对应 unsigned long）
            in = *inp++;  out = *outp++;  ex = *exp++;
            all_bits = in | out | ex;

            // 如果这 64 个 fd 全都没被监听，快速跳过
            if (all_bits == 0) {
                i += BITS_PER_LONG;
                continue;
            }

            // 逐位检查这 64 个 fd
            for (int j = 0; j < BITS_PER_LONG; ++j, ++i, all_bits >>= 1) {
                if (!(all_bits & 1))
                    continue;  // 当前 fd 不在任何 fd_set 里

                struct file *file = fdtable[i];
                if (!file) continue;

                // ── 关键：调用驱动的 poll 函数 ──
                unsigned int mask = DEFAULT_POLLMASK;
                if (file->f_op->poll) {
                    wait_key_set(wait, in, out, bit, busy_flag);
                    mask = file->f_op->poll(file, &wait);  // ← 核心
                    // 返回的 mask 是一组 POLLIN | POLLOUT | POLLERR 等标志
                }

                // 收集就绪事件
                if ((mask & POLLIN_SET) && (in & bit)) {
                    res_in |= bit;
                    retval++;
                    wait->_qproc = NULL;  // 这个 fd 就绪了，不用再等
                }
                if ((mask & POLLOUT_SET) && (out & bit)) {
                    res_out |= bit;
                    retval++;
                    wait->_qproc = NULL;
                }
                if ((mask & POLLEX_SET) && (ex & bit)) {
                    res_ex |= bit;
                    retval++;
                    wait->_qproc = NULL;
                }
            }
        }

        // ── 有就绪的 fd，直接返回 ──
        if (retval)
            break;

        // ── 超时检查 ──
        if (timeout) {
            unsigned long slack = 1;
            if (end_time->tv_sec == 0 && end_time->tv_nsec == 0)
                break;  // 超时了，返回 0
            // 设置定时器
        }

        // ── 调度出去，等待唤醒 ──
        poll_schedule_timeout(&table, TASK_INTERRUPTIBLE,
                              timeout, slack);
        // 当被唤醒时（数据到达或超时），回到 for(;;) 开头重新扫描
    }

    return retval;
}
```

## 3. 驱动的 `poll()` —— select 如何知道 fd 就绪

每个 fd 对应的 `file->f_op->poll` 负责回答"这个 fd 现在可读/可写吗"以及"如果不可读/不可写，把我加到等待队列里"。

### 3.1 socket 的 poll

```c
// net/socket.c
static unsigned int sock_poll(struct file *file, poll_table *wait)
{
    struct socket *sock = file->private_data;

    // 调用协议层的 poll
    return sock->ops->poll(file, sock, wait);
}

// net/ipv4/tcp.c → tcp_poll()
unsigned int tcp_poll(struct file *file, struct socket *sock, poll_table *wait)
{
    struct sock *sk = sock->sk;
    unsigned int mask = 0;

    // ── 把自己加到 sock 的等待队列 ──
    poll_wait(file, sk_sleep(sk), wait);  // sk_sleep(sk) 返回 &sk->sk_wq->wait

    // ── 检查当前状态 ──

    // TCP_LISTEN 状态：有连接等待 accept → 可读
    if (sk->sk_state == TCP_LISTEN) {
        if (!list_empty(&sk->sk_ack_backlog))  // 有已完成三次握手的连接
            mask |= POLLIN | POLLRDNORM;
    }

    // 接收队列非空 → 可读
    if (!skb_queue_empty_lockless(&sk->sk_receive_queue))
        mask |= POLLIN | POLLRDNORM;

    // 发送缓冲区有空间 → 可写
    if (sk_stream_is_writeable(sk))  // 检查 sk_sndbuf - sk_wmem_queued
        mask |= POLLOUT | POLLWRNORM;

    // 连接已关闭 → 可读（read 返回 0 表示 EOF）
    if (sk->sk_shutdown & RCV_SHUTDOWN)
        mask |= POLLIN | POLLRDNORM | POLLRDHUP;

    // 出错
    if (sk->sk_err)
        mask |= POLLERR;

    return mask;
}
```

### 3.2 pipe 的 poll

```c
// fs/pipe.c
static unsigned int pipe_poll(struct file *filp, poll_table *wait)
{
    struct pipe_inode_info *pipe = filp->private_data;
    unsigned int mask = 0;

    poll_wait(filp, &pipe->rd_wait, wait);  // 加到管道读等待队列
    poll_wait(filp, &pipe->wr_wait, wait);  // 加到管道写等待队列

    // 管道缓冲区有数据 → 可读
    if (!pipe_empty(pipe->head, pipe->tail))
        mask |= POLLIN | POLLRDNORM;

    // 管道缓冲区有空位 → 可写
    if (!pipe_full(pipe->head, pipe->tail, pipe->max_usage))
        mask |= POLLOUT | POLLWRNORM;

    return mask;
}
```

## 4. 等待队列机制 —— 如何挂起和唤醒

### 4.1 `poll_wait` — 注册到等待队列

```c
// include/linux/poll.h
static inline void poll_wait(struct file *filp, wait_queue_head_t *wait_address,
                              poll_table *p)
{
    if (p && p->_qproc && wait_address)
        p->_qproc(filp, wait_address, p);
    // _qproc 类型是 void (*)(struct file *, wait_queue_head_t *, poll_table *)
    // select 用的是 __pollwait()
}

// fs/select.c
static void __pollwait(struct file *filp, wait_queue_head_t *wait_address,
                        poll_table *p)
{
    struct poll_wqueues *pwq = container_of(p, struct poll_wqueues, pt);
    struct poll_table_entry *entry;

    // 分配一个 entry
    entry = kmalloc(sizeof(*entry), GFP_KERNEL);
    entry->filp = filp;
    entry->wait_address = wait_address;

    // 初始化一个 wait_queue_entry，回调函数设为 pollwake()
    init_waitqueue_func_entry(&entry->wait, pollwake);
    entry->wait.private = pwq;

    // 把自己挂到等待队列上
    add_wait_queue(wait_address, &entry->wait);
}
```

### 4.2 `pollwake` — 被唤醒时的回调

```c
static int pollwake(wait_queue_entry_t *wait, unsigned mode, int sync, void *key)
{
    struct poll_wqueues *pwq = wait->private;

    // 只关心"数据到达"类事件
    if (key && !(key_to_poll(key) & (POLLIN | POLLOUT | POLLERR)))
        return 0;

    // 唤醒被阻塞的 select 进程
    return default_wake_function(wait, mode, sync, key);
}
```

### 4.3 完整唤醒链路

```
网卡收到数据包
  → tcp_v4_rcv()
    → tcp_rcv_established()
      → sk_buff 入队 sk_receive_queue
      → sk->sk_data_ready(sk)                    // 调用通知函数
        → sock_def_readable(sk)                  // net/core/sock.c
          → wake_up_interruptible_sync(sk->sk_wq) // 唤醒等待队列
            → 遍历 sk_wq 上的所有 wait_queue_entry
              → 调用每个 entry 的 func = pollwake()
                → default_wake_function()
                  → try_to_wake_up(tsk, TASK_NORMAL)
                    → 进程状态: TASK_INTERRUPTIBLE → TASK_RUNNING
                    → 进程回到调度器的就绪队列

被唤醒的 select 进程：
  → 继续执行 do_select() 的 for(;;) 循环
  → 重新扫描所有 fd
  → fd X 现在 sk_receive_queue != empty → POLLIN → 收集到结果
  → 返回用户态
```

## 5. select 的性能问题

### 5.1 O(n) 扫描

每次 `select()` 都要遍历**所有被监听的 fd**（即使事件发生在少数几个 fd 上）。如果有 1000 个 fd，每次 select 都要：

```
1. 内核 copy_from_user 3 个 fd_set → 3×128 = 384 字节
2. do_select 遍历 1000 个 fd → 1000 次 poll 调用
3. 内核 copy_to_user 3 个 fd_set → 384 字节
4. 用户态还要遍历 fd_set 找出就绪的 fd
```

### 5.2 FD_SETSIZE 硬限制

```c
// include/uapi/linux/posix_types.h
#define __FD_SETSIZE 1024

// fd_set 定义
typedef struct {
    unsigned long fds_bits[__FD_SETSIZE / (8 * sizeof(long))];
    // = unsigned long fds_bits[16]   // 16 × 64 = 1024 位
} fd_set;
```

`fd >= 1024` 时 `FD_SET` 会越界。**这是编译时确定的常量**，不能运行时修改（除非重新编译 glibc，生产环境不现实）。

### 5.3 每次都要重建 fd_set

select 返回后会**修改传入的 fd_set**（只保留就绪位），所以每次调用前必须重新 `FD_ZERO` + `FD_SET`，不能复用。

### 5.4 与 epoll 的对比

```
select:                           epoll:
┌──────────┐                      ┌──────────────┐
│ 每次 wait │                      │ epoll_create │  创建一次，返回 epfd
│  1. 重建  │  fd_set             │ epoll_ctl    │  增/删/改（支持上万个 fd）
│     fd_set │                     │ epoll_wait   │  只返回就绪的 fd（O(1) 就绪数）
│  2. copy   │──→ 内核             │              │  内核维护就绪队列，不用扫描
│     to user│──← 内核             │              │
│  3. 遍历   │  fd_set 找就绪 fd    │              │
└──────────┘                      └──────────────┘

fd 数量 10000 时性能对比：
  select 每次开销：10000 次 poll + 2 次 copy (128KB×2)
  epoll 每次开销：仅遍历就绪 fd 列表（通常 < 10 个）
```

## 6. macOS 的差异

macOS 的 `select()` 基于 **kqueue** 实现：

```
macOS:
  select() → 内部转换为 kqueue
           → kevent() 注册 EVFILT_READ / EVFILT_WRITE
           → 行为与 BSD 一致

Linux:
  select() → 独立的 poll 轮询实现
           → fs/select.c 中的 do_select()
```

主要差异：
- macOS 的 `timeval` 不会被 select 修改（Linux 可能会）
- macOS 的 `nfds` 参数行为与 Linux 一致
- macOS 的 `FD_SETSIZE` 也是 1024

## 7. 关键源码文件（Linux）

| 文件 | 内容 |
|------|------|
| `fs/select.c` | `core_sys_select()`, `do_select()`, `__pollwait()`, `pollwake()` |
| `include/linux/poll.h` | `poll_wait()`, `poll_table`, 事件标志定义 |
| `net/socket.c` | `sock_poll()` |
| `net/ipv4/tcp.c` | `tcp_poll()` |
| `net/core/sock.c` | `sock_def_readable()`, `sk_wait_data()` |
| `include/uapi/linux/posix_types.h` | `__FD_SETSIZE` |

## 8. 回到你的代码

理解了以上原理后，再看你的 `do_select()` 实现：

```cpp
// 你做的每一步对应的内核原因：
FD_ZERO(&readfds);  // 清空结果集，准备填入
FD_SET(fd, &readfds);  // 在用户态位图中标记此 fd，内核遍历时会检查它
::select(nfds, ...);  // 系统调用，走上面描述的整个内核流程
FD_ISSET(fd, &readfds);  // 检查内核是否在此位标记了就绪
```

你写的 `entries_` 和 `fd_set` 的关系：
- `entries_` 是用户态的**原始数据**（"我想要监听什么"），每次 `wait()` 不变
- `fd_set` 是**传递给内核的请求 + 结果**，每次 `wait()` 重新构建，返回后被内核修改

这就是为什么 `wait()` 里每次都要重新 `FD_ZERO` + `FD_SET`——因为上一次 select 已经把 `fd_set` 改掉了。
