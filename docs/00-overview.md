# NetLib 架构总览

## (一)、 主要功能

NetLib 是一个基于 **Reactor 模式**的 C++ 非阻塞网络库。它不是面向特定应用协议的网络框架，而是一个**通用的、可组合的 TCP 网络基础设施层**。其核心职责是将操作系统底层的 I/O 多路复用机制（epoll/poll）、非阻塞 socket 操作、以及多线程并发模型，封装为一套类型安全、事件驱动的 C++ 编程接口，使上层应用（如 httpserver）能以回调的方式处理 TCP 连接与数据流，而无需直接面对原始的文件描述符和系统调用。

从全局视角看，NetLib 解决的是网络编程中三个最根本的问题：

1. **"如何高效地同时等待成千上万个 socket 上的事件？"**——通过 `Poller`（epoll 封装）实现 I/O 多路复用，一个线程即可管理海量连接。
2. **"如何将网络事件转化为结构化的回调？"**——通过 `Channel`（fd + events + callbacks 的统一抽象）和 `EventLoop`（Reactor 调度器），将"某个 socket 可读/可写"翻译为 C++ 函数调用。
3. **"如何在多核 CPU 上线性扩展？"**——通过"One Loop Per Thread"模型和主从 Reactor 架构，每个工作线程独立运行一个 `EventLoop`，连接在各线程间均匀分发。

## (二)、 架构全景

```
┌──────────────────────────────────────────────────────────────────┐
│                        用户应用层                                 │
│                  (httpserver 等上层框架)                           │
└────────────────────────────┬─────────────────────────────────────┘
                             │
┌────────────────────────────▼─────────────────────────────────────┐
│                     TcpServer（服务端门面）                         │
│  · 持有 Acceptor（监听新连接）                                     │
│  · 持有 EventLoopThreadPool（工作线程池）                          │
│  · 将用户回调透明传递给每个 TcpConnection                           │
│  · 管理所有活跃连接的 shared_ptr                                  │
└────────┬───────────────────────────────────┬──────────────────────┘
         │                                   │
  ┌──────▼──────┐                    ┌───────▼──────────────────┐
  │  Acceptor   │                    │    TcpConnection         │
  │  (仅监听)    │                    │  · 持有 Socket + Channel │
  │  idleFd 防御 │                    │  · 持有 inputBuffer_    │
  └──────┬──────┘                    │    outputBuffer_ (Buffer)│
         │                           │  · 状态机管理             │
         │                           │  · 回调分发               │
         │                           │  · shared_from_this()   │
         │                           └───────┬──────────────────┘
         │                                   │
  ┌──────▼───────────────────────────────────▼──────────────────┐
  │                      Channel                                │
  │  · fd + events(EPOLLIN/OUT) + callbacks 的统一封装           │
  │  · tie() 机制防止回调执行时对象已析构                         │
  │  · index_ 标记在 epoll 中的状态 (new/added/deleted)          │
  └────────────────────────────┬────────────────────────────────┘
                               │
  ┌────────────────────────────▼────────────────────────────────┐
  │                EventLoop (One Per Thread)                    │
  │  · poll(activeChannels) → handleEvent → doPendingFunctors   │
  │  · wakeupFd (eventfd) 实现跨线程唤醒                         │
  │  · pendingFunctors_ 队列接收跨线程任务                       │
  │  · 每个线程最多一个 EventLoop（__thread 强制）                │
  └────────────────────────────┬────────────────────────────────┘
                               │
  ┌────────────────────────────▼────────────────────────────────┐
  │               Poller（I/O 多路复用抽象）                      │
  │  ┌─────────────────┐    ┌─────────────────┐                │
  │  │  EPollPoller    │    │  PollPoller     │                │
  │  │  epoll_create    │    │  poll(2)        │                │
  │  │  epoll_ctl       │    │                 │                │
  │  │  epoll_wait      │    │                 │                │
  │  └─────────────────┘    └─────────────────┘                │
  └─────────────────────────────────────────────────────────────┘
```

## (三)、 模块划分与依赖

| 层级 | 模块 | 文件 | 职责 |
|------|------|------|------|
| **服务入口** | TcpServer | `TcpServer.h/cc` | 服务器门面，组装线程池、Acceptor、连接管理 |
| **连接抽象** | TcpConnection | `TcpConnection.h/cc` | 单 TCP 连接的全生命周期，含读写缓冲区和状态机 |
| **事件驱动核心** | EventLoop, Poller, Channel | 多个文件 | Reactor 调度器 + I/O 复用 + fd 封装 |
| **应用层缓冲** | Buffer | `Buffer.h/cc` | 非阻塞 I/O 的读写缓冲区，readv 优化 |
| **网络基础原语** | Acceptor, Socket, InetAddress | 多个文件 | listen/accept、socket RAII、地址封装 |
| **线程模型** | EventLoopThread, EventLoopThreadPool, Thread, CountDownLatch | 多个文件 | "One Loop Per Thread" 实现 |
| **基础设施** | Logger, Timestamp, Callbacks, noncopyable | 多个文件 | 日志、时间戳、回调类型、禁止拷贝 |

## (四)、 核心设计原则

**1. Reactor 模式（事件驱动而非轮询）**

所有 I/O 操作由 epoll/poll 事件触发，线程在无事件时阻塞等待（`poll()`），不空转 CPU。事件到达后通过 Channel 分发到对应的 TcpConnection 处理。

**2. One Loop Per Thread**

每个线程独占一个 EventLoop，避免了在单个 EventLoop 内加锁。跨线程通信统一通过 `runInLoop` / `queueInLoop` 将任务投递到目标线程的 `pendingFunctors_` 队列，由目标线程在事件循环中安全地取出执行。

**3. 主从 Reactor 架构**

主 Reactor（baseLoop）只负责 accept 新连接，子 Reactor（subLoop，EventLoopThreadPool 中的 EventLoop）负责处理所有已建立连接的读写事件。accept 操作是极轻量的，不会因为业务 I/O 阻塞影响新连接的接收速率。

**4. RAII + shared_ptr 生命周期管理**

Socket、Channel、Poller 等资源通过 unique_ptr 保证自动释放；TcpConnection 通过 shared_ptr + enable_shared_from_this 确保在回调执行期间对象不会被意外析构。

**5. "库"而非"框架"**

NetLib 不定义 main 函数，不强制线程模型，不侵入业务逻辑。它只提供一组可以组合的类，由上层决定如何使用。httpserver 正是在此之上构建的 HTTP 框架——这正是"库"的灵活性体现。

- **sub Reactor**（线程池中的 EventLoop）：处理已建立连接的 I/O
- 新连接通过轮询（round-robin）分配给 sub Reactor

### 3. Channel 模式

每个文件描述符（fd）绑定一个 `Channel`，Channel 封装了：
- fd 关心的事件（`events_`：`EPOLLIN`/`EPOLLOUT`）
- 事件就绪时的回调（`readCallback_`/`writeCallback_`/`closeCallback_`/`errorCallback_`）
- Poller 中的索引状态

### 4. 跨线程回调队列

非 EventLoop 所在线程需要执行操作时（如 sub Reactor 收到新连接），通过 `runInLoop()` / `queueInLoop()` 将回调放入 `pendingFunctors_` 队列，EventLoop 在 poll 返回后执行。

### 5. shared_from_this() 生命周期管理

`TcpConnection` 继承 `enable_shared_from_this`，在回调执行期间通过 `shared_from_this()` 保持自身存活，防止在回调中被析构。`Channel::tie()` 进一步加强此保护。

## 数据流（一次完整的请求-响应）

```
1. TcpServer::start()
     └─ Acceptor::listen()  → 注册 listen fd 到 baseLoop_
     
2. 新连接到达
     └─ baseLoop_ poll 返回 → Acceptor::handleRead()
         └─ accept() 得到 connfd
             └─ newConnectionCallback_(connfd, peerAddr)
                 └─ TcpServer::newConnection()
                     ├─ 从线程池取一个 subLoop（round-robin）
                     ├─ 创建 TcpConnection(connfd, subLoop)
                     └─ subLoop->runInLoop(connectionEstablished)
                         └─ Channel::enableReading()
                             └─ epoll_ctl(ADD, connfd, EPOLLIN)

3. 数据到达
     └─ subLoop poll 返回 → Channel::handleEvent()
         └─ readCallback_ → TcpConnection::handleRead()
             └─ inputBuffer_.readFd(fd)
                 └─ messageCallback_(conn, &inputBuffer_, time)
                     └─ 用户回调 → 处理业务逻辑

4. 发送响应
     └─ TcpConnection::send(data)
         └─ subLoop->runInLoop(sendInLoop)
             ├─ 尝试直接 write(fd, data)
             ├─ 若未写完 → 追加到 outputBuffer_
             └─ Channel::enableWriting()
                 └─ epoll_ctl(MOD, connfd, EPOLLIN|EPOLLOUT)

5. 写完成
     └─ subLoop poll 返回 → Channel::handleEvent()
         └─ writeCallback_ → TcpConnection::handleWrite()
             └─ write(fd, outputBuffer_)
                 └─ 若全部写完 → Channel::disableWriting()
                     └─ writeCompleteCallback_()
```

## 模块依赖关系

```mermaid
graph TD
    TcpServer --> Acceptor
    TcpServer --> TcpConnection
    TcpServer --> EventLoopThreadPool
    EventLoopThreadPool --> EventLoopThread
    EventLoopThread --> EventLoop
    TcpConnection --> Channel
    TcpConnection --> Buffer
    TcpConnection --> Socket
    Acceptor --> Channel
    Acceptor --> Socket
    Acceptor --> InetAddress
    Channel --> EventLoop
    EventLoop --> Poller
    Poller --> EPollPoller
    Poller --> PollPoller
    EventLoop --> Channel
```

## 快速导航

| 文档 | 模块 | 核心功能 |
|------|------|---------|
| [01-eventloop](01-eventloop.md) | `EventLoop` | Reactor 核心调度器 |
| [02-poller-channel](02-poller-channel.md) | `Poller`/`Channel` | I/O 多路复用与事件分发 |
| [03-tcpserver](03-tcpserver.md) | `TcpServer` | 服务器门面 |
| [04-tcpconnection](04-tcpconnection.md) | `TcpConnection` | TCP 连接管理 |
| [05-buffer](05-buffer.md) | `Buffer` | 应用层缓冲区 |
| [06-acceptor-socket](06-acceptor-socket.md) | `Acceptor`/`Socket`/`InetAddress` | 网络基础层 |
| [07-thread-model](07-thread-model.md) | 线程相关 | 线程池与同步 |
| [08-logger-utils](08-logger-utils.md) | `Logger`/`Timestamp`/`Callbacks` | 日志与工具 |
