# Socket 内核实现

## 1. Socket 的全貌

当你调用 `socket(AF_INET, SOCK_STREAM, 0)` 时，内核创建的不只是一个 fd，而是一整套网络栈数据结构：

```
用户态                           内核态
───────                         ─────────────────────────────────────

int fd =        ┌─→ fdtable[fd] ──→ struct file
socket()        │                    │  f_op = &socket_file_ops
                │                    │  private_data ──────────┐
                │                    └────────────────────────┤
                │                                              ▼
                │                              ┌───────────────────────────┐
                │                              │ struct socket             │
                │                              │   sk = struct sock* ────┐ │
                │                              │   type = SOCK_STREAM     │ │
                │                              │   ops = &inet_stream_ops│ │
                │                              └───────────────────────────┘ │
                │                                                           ▼
                │                              ┌───────────────────────────────────┐
                │                              │ struct sock (传输层核心)            │
                │                              │                                    │
                │                              │  ┌──────────────────────────────┐ │
                │                              │  │ sk_receive_queue (接收队列)     │ │
                │                              │  │  ┌──────┐ ┌──────┐ ┌──────┐ │ │
                │                              │  │  │sk_buff│→│sk_buff│→│sk_buff│ │ │
                │                              │  │  └──────┘ └──────┘ └──────┘ │ │
                │                              │  │  每个 sk_buff 是一个数据包    │ │
                │                              │  └──────────────────────────────┘ │
                │                              │                                    │
                │                              │  ┌──────────────────────────────┐ │
                │                              │  │ sk_write_queue (发送队列)      │ │
                │                              │  │  ┌──────┐ ┌──────┐          │ │
                │                              │  │  │sk_buff│→│sk_buff│→ ...     │ │
                │                              │  │  └──────┘ └──────┘          │ │
                │                              │  └──────────────────────────────┘ │
                │                              │                                    │
                │                              │  sk_rcvbuf = 212992  (接收缓冲区大小)│
                │                              │  sk_sndbuf = 212992  (发送缓冲区大小)│
                │                              │  sk_state  = TCP_ESTABLISHED      │
                │                              │  sk_wq     = 等待队列 (阻塞在这上面的│
                │                              │              进程列表)              │
                │                              └───────────────────────────────────┘
                │                                                    │
                │                                                    ▼
                │                              ┌───────────────────────────────────┐
                │                              │ 网络层 / 数据链路层 / 网卡驱动       │
                │                              │ (inet_connection_sock, 路由表, ...) │
                │                              └───────────────────────────────────┘
```

## 2. 核心结构体

### 2.1 `struct socket` — 通用 socket 层

```c
// include/linux/net.h (简化)
struct socket {
    socket_state            state;     // SS_UNCONNECTED / SS_CONNECTED / ...
    short                   type;      // SOCK_STREAM / SOCK_DGRAM / ...
    unsigned long           flags;
    struct file             *file;     // 反向指向 struct file
    struct sock             *sk;       // 指向传输层 sock ← 核心
    const struct proto_ops  *ops;      // 协议操作：bind/connect/listen/accept/...
};
```

### 2.2 `struct sock` — 传输层（TCP/UDP 通用）

这是整个网络栈里**最复杂**的结构体（`include/net/sock.h`，约 300 行），关键字段：

```c
struct sock {
    // ── 缓冲区 ──
    struct sk_buff_head sk_receive_queue;  // 接收队列（已收到但未读）
    struct sk_buff_head sk_write_queue;    // 发送队列（待发送）
    int         sk_rcvbuf;    // 接收缓冲区总量（默认约 208 KB，可调）
    int         sk_sndbuf;    // 发送缓冲区总量
    int         sk_wmem_queued; // 发送队列当前占用
    atomic_t    sk_rmem_alloc; // 接收队列当前占用
    
    // ── 等待队列 ──
    struct socket_wq __rcu *sk_wq;  // 等待此 socket 的进程列表
                                     // select/poll/epoll 正是把自己挂在这里
    
    // ── 协议状态 ──
    unsigned char   sk_state;       // TCP_CLOSE / TCP_LISTEN / TCP_ESTABLISHED / ...
    unsigned short  sk_protocol;    // IPPROTO_TCP / IPPROTO_UDP
    struct proto    *sk_prot;       // 协议特定操作（tcp_prot / udp_prot）
    
    // ── 地址 ──
    struct sockaddr_storage sk_saddr;  // 本地地址
    struct sockaddr_storage sk_daddr;  // 远端地址
    
    // ── 定时器 ──
    struct timer_list sk_timer;   // 重传 / keepalive / 零窗口探测
    
    // ── 拥塞控制 ──
    u32 sk_pacing_rate;
    // ...
};
```

### 2.3 `struct sk_buff` — 单个数据包

```c
// include/linux/skbuff.h (简化)
struct sk_buff {
    struct sk_buff *next, *prev;  // 链表节点（构成队列）
    
    ktime_t     tstamp;           // 到达时间
    struct sock *sk;              // 所属 socket
    
    char        cb[48];           // 协议私有数据（TCP 控制块复用了这个区域）
    
    unsigned int len;             // 有效数据长度
    unsigned int data_len;        
    __u16       mac_len, hdr_len;
    
    // 分段（fragmentation）支持
    skb_frag_t  frags[MAX_SKB_FRAGS];
    
    // 四层指针，指向 skb->head 缓冲区的不同位置
    unsigned char *head;          // 缓冲区起始
    unsigned char *data;          // 当前层有效数据起始（随协议栈上下移动）
    unsigned char *tail;          // 当前层有效数据末尾
    unsigned char *end;           // 缓冲区末尾
};
```

**`data` 指针如何移动**：

```
            head                                      end
             │                                         │
  ┌──────────┼─────────────────────────────────────────┼──────────┐
  │ headroom │            skb 线性缓冲区                 │ tailroom │
  └──────────┼─────────────────────────────────────────┼──────────┘
             │                                         │
          data                                      tail
             │←────────────  len  ─────────────────→│

数据从网卡上来时：
  MAC 头  ←  data 指这里
  IP 头   ←  data += MAC 头长度
  TCP 头  ←  data += IP 头长度
  payload ←  data += TCP 头长度  → 这就是 read() 读到的数据
```

## 3. 数据流：read() 到底发生了什么

```
用户调用 read(fd, buf, 1024)
        │
        ▼
sys_read()
  → fdtable[fd] → struct file
  → file->f_op->read()  即 socket_file_ops.read = sock_read_iter()
        │
        ▼
sock_read_iter()
  → sock_recvmsg()
    → sock->ops->recvmsg()  即 inet_stream_ops.recvmsg = tcp_recvmsg()
        │
        ▼
tcp_recvmsg()
  1. lock_sock(sk)  // 锁定 sock
  2. 从 sk_receive_queue 取 sk_buff
  3. 如果队列为空：
     a. 如果设了 O_NONBLOCK → 返回 -EAGAIN
     b. 否则 → sk_wait_data() → 把自己挂到 sk_wq 等待队列 → 调度出去（睡眠）
  4. 如果有数据：
     a. copy sk_buff 的 payload 到用户态 buf (copy_to_user)
     b. 更新 sk_buff 的 data 指针（如果没读完）
     c. 如果 sk_buff 全部读完，释放它
     d. 更新 sk_rmem_alloc
  5. release_sock(sk)
  6. 返回实际拷贝的字节数
```

## 4. 数据到达（接收侧）

```
网卡硬中断
  → NAPI 软中断 (NET_RX_SOFTIRQ)
    → 驱动收包，分配 sk_buff
      → netif_receive_skb()
        → ip_rcv()           // IP 层
          → tcp_v4_rcv()     // TCP 层
            → tcp_v4_do_rcv()
              → tcp_rcv_established()  // ESTABLISHED 状态的快速路径
                1. 检查序列号、ACK 标志
                2. sk_buff 排入 sk_receive_queue
                3. 更新 sk_rmem_alloc
                4. 调用 sk->sk_data_ready(sk)  ← 通知等待者
                   ↓
                   sock_def_readable()
                    → wake_up_interruptible_sync(&sk->sk_wq->wait)
                      → 唤醒所有在 sk_wq 上等待的进程
                      → 这些进程从 sk_wait_data() 醒来
                      → tcp_recvmsg() 继续执行
                      → copy_to_user() 返回数据给用户
```

## 5. 阻塞 vs 非阻塞的本质

```c
// 阻塞模式（默认）
int fd = socket(AF_INET, SOCK_STREAM, 0);
read(fd, buf, 1024);  // 如果没数据，进程被调度出去，CPU 让给别人
                      // 数据到达后，进程被唤醒，read 返回

// 非阻塞模式
fcntl(fd, F_SETFL, O_NONBLOCK);
read(fd, buf, 1024);  // 如果没数据，立即返回 -1，errno = EAGAIN
                      // 进程不会睡眠，可以去做别的事
```

**进程阻塞时的状态**（`ps` 可见）：

| 状态 | 含义 |
|------|------|
| `S` (interruptible sleep) | 等待数据到达，可以被信号唤醒 |
| `D` (uninterruptible sleep) | 等待磁盘 I/O，不可被信号唤醒 |

当 `ps` 显示进程状态为 `S` 且 wchan 是 `tcp_recvmsg` / `sk_wait_data`，就说明进程正阻塞在 socket 读取上。

## 6. 关键内核文件索引

| 文件 | 内容 |
|------|------|
| `include/linux/fs.h` | `struct file`, `struct file_operations` |
| `include/linux/fdtable.h` | `struct fdtable`, `struct files_struct` |
| `include/linux/net.h` | `struct socket`, `struct proto_ops` |
| `include/net/sock.h` | `struct sock` |
| `include/linux/skbuff.h` | `struct sk_buff` |
| `net/socket.c` | `sys_socket()` / `sys_read()` 等系统调用的入口 |
| `net/ipv4/tcp.c` | `tcp_recvmsg()` |
| `net/ipv4/tcp_input.c` | `tcp_v4_rcv()`, `tcp_rcv_established()` |
| `net/core/sock.c` | `sock_def_readable()`, `sk_wait_data()` |

## 7. 回到你的 select 代码

当你调用 `Selector::wait()` → `::select()` 时：

```
::select() 内核流程:
  1. 把用户传入的 fd_set copy 到内核
  2. 对 fd_set 中每个 fd，找到对应的 struct file
  3. 调用 file->f_op->poll(file, &wait_table)
     → socket_file_ops.poll = sock_poll()
       → 检查 sk_receive_queue 是否非空 → 可读
       → 检查 sk_sndbuf - sk_wmem_queued 是否有空间 → 可写
       → 如果都不就绪，把当前进程挂到 sk->sk_wq 上
  4. 调度出去（睡眠），直到：
     a. 某个 socket 有数据到达，唤醒本进程 → 重新 poll 所有 fd
     b. 超时到期 → 返回 0
  5. 构建返回的 fd_set（设置就绪的 fd 位）
  6. 返回就绪 fd 数量
```

这就是 select 的"挂起 - 唤醒 - 轮询"机制。下一篇文章 `select_mechanism.md` 展开讲。
