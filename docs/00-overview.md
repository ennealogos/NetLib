# NetLib 架构总览

## 项目定位

基于 **Reactor 模式** 的 C++ 非阻塞网络库，灵感来自陈硕的 muduo 网络库。采用 **"One Loop Per Thread"** 架构——每个 `EventLoop` 绑定一个线程，网络 I/O 通过 `epoll`（Linux）或 `poll`（跨平台后备）多路复用驱动。

## 架构图

```
┌─────────────────────────────────────────────────────────┐
│                    用户应用层                             │
│            (httpserver 等上层框架)                        │
└────────────────────────┬────────────────────────────────┘
                         │
┌────────────────────────▼────────────────────────────────┐
│                     TcpServer                             │
│  · 管理 Acceptor（监听）                                   │
│  · 管理 EventLoopThreadPool（工作线程池）                   │
│  · 分发 连接/消息/写完成 回调                               │
└──────────┬─────────────────────────┬────────────────────┘
           │                         │
    ┌──────▼──────┐          ┌───────▼──────────┐
    │  Acceptor   │          │  TcpConnection   │
    │  (仅监听)    │          │  · Buffer 读写    │
    │             │          │  · 状态机管理     │
    └──────┬──────┘          │  · 回调分发      │
           │                 └───────┬──────────┘
           │                         │
    ┌──────▼─────────────────────────▼──────────┐
    │              Channel                       │
    │  · fd + events + callbacks 的封装          │
    │  · tie() 所有者保护防止悬空指针             │
    └──────────────────┬────────────────────────┘
                       │
    ┌──────────────────▼────────────────────────┐
    │            EventLoop (One per Thread)       │
    │  · poll() → activeChannels → handleEvent   │
    │  · 跨线程回调队列 (pendingFunctors_)        │
    │  · wakeupFd 唤醒机制                        │
    └──────────────────┬────────────────────────┘
                       │
    ┌──────────────────▼────────────────────────┐
    │           Poller (抽象接口)                  │
    │  ┌──────────────┐  ┌───────────────────┐  │
    │  │ EPollPoller  │  │   PollPoller      │  │
    │  │ (Linux epoll)│  │ (跨平台 poll)      │  │
    │  └──────────────┘  └───────────────────┘  │
    └───────────────────────────────────────────┘
```

## 分层架构

| 层级 | 模块 | 职责 |
|------|------|------|
| **用户接口** | `TcpServer` | 服务器门面，管理连接、分发回调 |
| **连接抽象** | `TcpConnection` | 单个 TCP 连接的状态管理与 I/O 处理 |
| **事件驱动** | `EventLoop`, `Channel`, `Poller` | Reactor 核心 |
| **网络基础** | `Acceptor`, `Socket`, `InetAddress`, `Buffer` | 底层网络原语 |
| **线程模型** | `EventLoopThread`, `EventLoopThreadPool`, `Thread`, `CountDownLatch` | 线程管理与同步 |
| **工具** | `Logger`, `Timestamp`, `Callbacks`, `noncopyable`, `CurrentThread` | 基础设施 |

## 核心设计模式

### 1. Reactor 模式（One Loop Per Thread）

每个 `EventLoop` 绑定一个线程，在该线程中循环执行 `poll()` → 事件分发。多个 EventLoop 构成线程池，每个线程处理一部分连接。

```
Thread 1 (main Reactor):     Thread 2 (sub Reactor):    Thread 3 (sub Reactor):
  EventLoop (baseLoop_)        EventLoop                  EventLoop
    │                             │                          │
    ├─ Acceptor (listen fd)      ├─ conn1 (client fd)      ├─ conn3 (client fd)
    │                             ├─ conn2 (client fd)      ├─ conn4 (client fd)
    │                             │                          │
    └─ poll() → accept           └─ poll() → read/write    └─ poll() → read/write
```

### 2. 主从 Reactor 模型

- **main Reactor**（`baseLoop_`）：只处理 `accept` 新连接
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
