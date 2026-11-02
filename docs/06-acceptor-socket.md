# 四、网络基础原语 (Acceptor / Socket / InetAddress)

## (一)、 主要功能

这三个模块构成了 NetLib 最底层的网络抽象层，对操作系统的 socket API 进行 RAII 封装和语义增强：

- **InetAddress**：IPv4 地址和端口号的**值对象**封装。屏蔽了 `sockaddr_in` 结构体的字节序转换（`htons`/`ntohl`）和字符串转换细节，提供 `toIp()`、`toIpPort()` 等高层次接口。构造方式灵活——可通过端口号（+ loopback 标志）、IP 字符串 + 端口、或原生 `sockaddr_in` 来创建。
- **Socket**：socket 文件描述符的 **RAII 守卫**。封装了 fd 的生命周期（析构自动 `close`）和常见的 socket 选项设置（`TCP_NODELAY`、`SO_REUSEADDR`、`SO_REUSEPORT`、`SO_KEEPALIVE`）。注意 Socket 本身不负责 `socket()` 创建——创建由上层（Acceptor 或 TcpConnection）完成，Socket 只管理已创建的 fd。
- **Acceptor**：服务端**监听器**。封装了 `bind → listen → accept` 的完整流程，通过 Channel 将 listen fd 注册到 EventLoop 的 epoll 中。当新连接到达时，Acceptor 通过回调通知 TcpServer，由 TcpServer 完成 TcpConnection 的创建和分发。

从全局视角看，这三个模块完成了 **"TCP 连接的两个端点"** 的抽象——Acceptor 是服务端唯一、被动的"接客点"，Socket 是每个连接的"通信终端"，InetAddress 是"门牌号"。

## (二)、 整个运行流程

### 1. 从监听启动到 accept 回调

```
TcpServer::start()
    │
    └─ baseLoop_->runInLoop(acceptor_->listen())
         │
         ├─ acceptSocket_.bindAddress(listenAddr)   → ::bind()
         ├─ acceptSocket_.listen()                  → ::listen()
         └─ acceptChannel_.enableReading()          → epoll_ctl(ADD, EPOLLIN)
              │
         listen fd 进入 baseLoop 的 epoll 监听
              │
         客户端 connect() 到达
              │
         epoll_wait 返回 EPOLLIN on listen fd
              │
         Channel::handleEvent() → Acceptor::handleRead()
              │
              ├─ int connfd = acceptSocket_.accept(&peerAddr)  → ::accept4()
              │    返回的 connfd 已设置 SOCK_NONBLOCK | SOCK_CLOEXEC
              │
              └─ newConnectionCallback_(connfd, peerAddr)
                   → TcpServer::newConnection
```

### 2. idleFd：文件描述符耗尽防御

```cpp
void Acceptor::handleRead() {
    int connfd = acceptSocket_.accept(&peerAddr);
    if (connfd >= 0) {
        newConnectionCallback_(connfd, peerAddr);
    } else {
        if (errno == EMFILE) {
            // 进程 fd 已耗尽！
            ::close(idleFd_);                                    // ① 释放一个占位 fd
            idleFd_ = ::accept(acceptSocket_.fd(), NULL, NULL);   // ② accept（此时有空位）
            ::close(idleFd_);                                    // ③ 立即关闭这个连接
            idleFd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC); // ④ 重新占位
        }
    }
}
```

**问题场景**：当进程 fd 耗尽时（`EMFILE`），`accept()` 失败。但 listen fd 仍然是可读的，epoll 会**不断触发** EPOLLIN 事件 → 不断调用 handleRead → 不断 accept 失败 → **形成 CPU 100% 的 busy loop**。

**idleFd 解决方案**：预先打开 `/dev/null` 占用一个 fd 名额。当 accept 失败时先释放它 → accept 成功（此时有空位）→ 立即关闭这个无奈接受的连接 → 重新打开 `/dev/null` 恢复占位。这样既能正常处理 epoll 事件（不再 busy loop），又能在 fd 资源恢复后继续接受新连接。

### 3. Socket 选项的设置时机

```cpp
// 在 TcpConnection::connectionEstablished() 中
socket_->setTcpNoDelay(true);   // 禁用 Nagle 算法
socket_->setKeepAlive(true);    // 启用 TCP keep-alive

// 在 Acceptor 构造时
Socket acceptSocket_;  // 创建时已设置 reusePort（可选）
```

- **TCP_NODELAY**：禁用 Nagle 算法。Nagle 会延迟小包发送以合并数据，对实时性敏感的 HTTP 服务（尤其是小响应）会显著增加延迟
- **SO_REUSEADDR**：允许快速重启——服务端关闭后端口不会进入 TIME_WAIT，可立即重新 bind
- **SO_REUSEPORT**：允许多个进程/线程 bind 同一端口，内核自动负载均衡（配合多线程 accept 使用）

### 4. Socket 的 RAII 析构

```cpp
Socket::~Socket() {
    ::close(sockfd_);  // 自动关闭，防止 fd 泄漏
}
```

TcpConnection 持有 `unique_ptr<Socket>`，当 TcpConnection 析构时 Socket 自动析构 → fd 自动关闭。整个链路上没有手动 `close(fd)` 的代码——这正是 RAII 的价值。

## (三)、 核心优化特性

**1. accept4 的一次性非阻塞设置**

在 `Socket::accept()` 中使用 `::accept4(fd, addr, len, SOCK_NONBLOCK | SOCK_CLOEXEC)`，一步完成 accept + 设置非阻塞 + 设置 close-on-exec。相比传统的 `accept() + fcntl(O_NONBLOCK) + fcntl(FD_CLOEXEC)` 三步走，省去了两次系统调用。在高连接速率的场景下（短连接 burst），这个优化可观。

**2. idleFd 的 busy loop 防御**

如上所述，idleFd 机制解决了 fd 耗尽时的 CPU 空转问题。这是一个极易被忽视但后果严重（CPU 100%）的边界条件处理，体现了网络库的健壮性。`/dev/null` 作为占位符 fd——打开几乎不消耗资源，关闭也无副作用。

**3. InetAddress 的值语义**

InetAddress 是可拷贝的值对象（内部只有一个 `sockaddr_in` 结构体），可以在栈上创建、作为函数参数传递、存储在容器中。它封装了 `htonl/ntohs` 等字节序转换，用户永远不需要接触网络字节序。

**4. Socket 关注点分离**

Socket 只管理已创建 fd 的生命周期和选项，不负责创建。这个分离使得 Socket 可以被 Acceptor 和 TcpConnection 复用同一套逻辑——创建方式不同（一个是 socket+bind+listen，一个是 accept 返回），但管理方式是相同的（设置选项、关闭 fd）。

**5. Acceptor + Channel 的统一事件模型**

listen fd 被包装在 Channel 中，通过 epoll 事件驱动 accept。这与 client fd 的处理方式完全一致——Acceptor 仅有的特殊性是它在 TcpServer 的 newConnection 回调中创建 TcpConnection，其他方面（注册到 EventLoop、响应 epoll 事件）与普通连接无异。这种一致性使得框架的心智模型非常统一。
