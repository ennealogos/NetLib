# 二、TCP 服务抽象 (TcpServer / TcpConnection)

## (一)、 主要功能

这两个模块构成了 NetLib 面向用户的**TCP 编程接口**。它们的分工是：

- **TcpServer**：服务端门面（Facade）。它不直接处理任何 I/O，而是负责**组装** Acceptor（监听）、EventLoopThreadPool（工作线程池）、以及 TcpConnection 的连接管理。用户只需创建 TcpServer、设置回调、调用 start()，即可得到一个完整的多线程 TCP 服务器。TcpServer 的核心价值在于**把 Reactor 的各组件"装配"成一个开箱即用的服务器**。

- **TcpConnection**：单个 TCP 连接的**全生命周期封装**。每个 TcpConnection 对象对应一条真实的 TCP 连接，它持有该连接的 Socket（RAII 管理）、Channel（epoll 事件代理）、inputBuffer_/outputBuffer_（读写缓冲区）、以及用户注册的四个回调函数（消息到达、连接建立/断开、写完成、高水位告警）。它是"从 accept 到 close"这段生命周期的唯一管理者。

从全局视角看，TcpServer 和 TcpConnection 一起解决了**"如何让用户以回调方式处理 TCP 连接"**的问题——用户不接触 fd、不关心 epoll、不需要管理缓冲区，只需要实现"来了新连接我做什么、来了数据我做什么、数据发完了我做什么"三个问题。

## (二)、 整个运行流程

### 1. TcpServer 的构造与启动

```cpp
// 用户代码
TcpServer server(&loop, InetAddress(8080), "MyServer");
server.setConnectionCallback(onConn);
server.setMessageCallback(onMsg);
server.setThreadNum(4);  // 4 个子 Reactor 线程
server.start();
```

**构造阶段**：TcpServer 创建 Acceptor 并绑定 `newConnection` 回调，创建空的 EventLoopThreadPool（尚未启动线程），初始化回调为空。

**start() 阶段**：
1. 原子检查 `started_`（`++ == 0` 确保只启动一次）
2. `threadPool_->start(threadInitCallback_)` 创建指定数量的工作线程，每个线程创建一个 EventLoop（即 subLoop），进入各自的 `loop()` 循环
3. `baseLoop_->runInLoop(acceptor_->listen())` 在 baseLoop 线程中执行 `bind + listen + enableReading`，将 listen fd 注册到 baseLoop 的 epoll 中

### 2. 新连接建立 → TcpConnection 创建

```
客户端 connect() 到达
    │
    ▼
baseLoop 的 epoll 通知 listen fd 可读
    │
    ▼
Acceptor::handleRead()
    │  accept() → connfd
    ▼
TcpServer::newConnection(connfd, peerAddr)
    │
    ├─ ① threadPool_->getNextLoop()     → 轮询获取一个 subLoop
    ├─ ② new TcpConnection(subLoop, connfd, ...)  → 创建连接对象
    ├─ ③ conn->setConnectionCallback(用户回调)     → 向下传递回调
    ├─ ④ conn->setMessageCallback(用户回调)
    ├─ ⑤ conn->setCloseCallback(TcpServer::removeConnection) → 断开时通知服务器
    ├─ ⑥ connections_[connName] = conn   → 加入连接表
    │
    └─ ⑦ subLoop->runInLoop(conn->connectionEstablished)
            │ 在 subLoop 线程中执行：
            ├─ channel_->enableReading()  → 注册到 subLoop 的 epoll
            ├─ state_ = kConnected
            └─ connectionCallback_(shared_from_this())  → 通知用户"连接建立"
```

**getNextLoop() 的轮询策略**：每次调用时将内部计数器 `next_` 加 1，对线程池大小取模。这使得连接**均匀分布**到各 subLoop 线程——连接 1→线程 1，连接 2→线程 2，...，连接 N→线程 0。

### 3. 数据到达 → 读回调触发

```
客户端发送数据 → kernel socket buffer
    │
    ▼
subLoop epoll_wait 返回该 fd 的 EPOLLIN 事件
    │
    ▼
Channel::handleEvent() → readCallback_
    │
    ▼
TcpConnection::handleRead(receiveTime)
    │  inputBuffer_.readFd(channel_->fd(), &savedErrno)
    │  使用 readv 一次性读入尽可能多的数据
    ▼
    ├─ n > 0: messageCallback_(shared_from_this(), &inputBuffer_, receiveTime)
    │           ↑ 用户回调在此执行（如 httpserver 的 onMessage）
    ├─ n == 0: handleClose()  → 对端正常关闭（EOF）
    └─ n < 0: handleError()   → 读错误
```

**为什么通过 shared_from_this() 传递？** 在回调执行期间，用户可能在回调内部调用 `conn->shutdown()`。如果直接传裸 this，回调还没返回对象就被析构了。`shared_from_this()` 保证在本次回调执行期间 TcpConnection 不会被销毁。

### 4. 数据发送 → 写回调触发

```cpp
// 用户调用（可在任意线程）
conn->send(data, len);
    │
    ▼
TcpConnection::send(const void* data, size_t len)
    │  if (loop_->isInLoopThread()) → sendInLoop(data, len)  // 同线程直接发
    │  else → loop_->runInLoop(sendInLoop, ...)              // 跨线程入队
    ▼
TcpConnection::sendInLoop(data, len)
    │
    ├─ 如果 outputBuffer_ 为空 && Channel 未监听写事件：
    │    → 直接 ::write(fd, data, len)   // ★ 优化：绕过缓冲区直接写
    │    → 如果全部写完，触发 writeCompleteCallback_
    │
    ├─ 如果有剩余未写完：
    │    → outputBuffer_.append(data + nwrote, remaining)  // 剩余数据进发送缓冲区
    │    → channel_->enableWriting()                        // 注册 EPOLLOUT
    │    → 水位检查：超过 highWaterMark_ 触发降速告警
    │
    └─ 当 epoll 通知可写时：
         → Channel::handleEvent() → writeCallback_
         → TcpConnection::handleWrite()
             → ::write(fd, outputBuffer_.peek(), len)
             → 全部写完？disableWriting() + writeCompleteCallback_
             → 没写完？保留 EPOLLOUT 等待下次可写
```

**核心优化——"直接 write"**：如果发送时的 outputBuffer 刚好是空的，直接尝试 `::write(fd)`，仅在写不完时才进缓冲区。在 TCP 连接空闲时，这省去了"先入缓冲区再写出"的两次操作。

### 5. 连接关闭的完整路径

```
对端发送 FIN 或 RST
    │
    ▼
epoll 返回 EPOLLIN（read 返回 0 = EOF）或 EPOLLERR/EPOLLHUP
    │
    ▼
TcpConnection::handleClose()
    │  state_ = kDisconnected
    │
    ├─ channel_->disableAll()        → 停止监听此 fd
    ├─ connectionCallback_(conn)      → 通知用户"连接断开"
    │
    └─ closeCallback_(conn)           → TcpServer::removeConnection
         │
         ├─ baseLoop_->runInLoop(removeConnectionInLoop)
         │    ├─ connections_.erase(connName)     ← 从连接表移除
         │    └─ subLoop->queueInLoop(connectionDestroyed)
         │                                  ← 在 subLoop 清理 Channel
         └─ connectionDestroyed()
              └─ channel_->remove()  → poller->removeChannel → epoll_ctl(DEL)
```

**为什么需要"跳回 baseLoop 再跳回 subLoop"？** `connections_` 映射表的修改（`newConnection` 和 `removeConnection`）都在 baseLoop 中执行，保证**单线程写**，无需加锁。而 Channel 的清理（`disableAll`、`remove`）必须在 Channel 所属的 subLoop 中执行。这个"两跳"设计是用**线程亲和性**替代了**锁**——每个数据结构只在创建它的线程中被修改。

### 6. 连接状态机

```
kConnecting → kConnected → kDisconnecting → kDisconnected
     ↑             ↑              ↑               ↑
 构造完成    establish()    shutdown()       handleClose()
```

状态转换由以下事件驱动：
- 构造时初始为 `kConnecting`
- `connectionEstablished()` 将状态设为 `kConnected`
- 主动 `shutdown()` → `kDisconnecting`（等待 outputBuffer 中的数据全部发完）
- 写完成或对端关闭 → `kDisconnected`

在已断开连接上的操作（如 `send`）会直接 return，防止在无效 fd 上执行 I/O。

## (三)、 核心优化特性

**1. TcpConnection::send 的"直接 write"路径**

在 `sendInLoop` 中，如果 outputBuffer 为空，先尝试直接 `::write(fd)`。在大多数 TCP 连接空闲后首次发送的场景下，内核发送缓冲区有足够空间，直接写成功——完全绕过了 outputBuffer 的 append 和后续的 epoll 写事件处理。这是应用层最常用的"热路径优化"：常见情况（一次写完）极快，罕见情况（写不完）才走缓冲。

**2. shared_from_this 生命周期保护**

TcpConnection 继承自 `std::enable_shared_from_this<TcpConnection>`，回调传递时使用 `shared_from_this()` 而非裸 this。这确保了即使回调内部主动关闭连接（shutdown、forceClose），对象在整个回调执行期间仍然存活。shared_ptr 的引用计数在回调返回后才可能归零触发析构——杜绝了"在回调中杀死自己"导致的悬垂指针。

**3. 连接表在 baseLoop 中的单线程安全**

`connections_`（`std::map<string, TcpConnectionPtr>`）只在 baseLoop 线程中修改。`newConnection` 本身就在 baseLoop 回调中执行，`removeConnection` 通过 `baseLoop_->runInLoop` 强制跳转。这完全消除了对连接表的锁需求——多线程 Reactor 架构下，**并非所有共享数据都需要锁**，通过"线程亲和性"可以零开销地保持安全。

**4. 优雅的半关闭（shutdown）**

`shutdown()` 不会立即断开连接，而是先检查 outputBuffer 是否还有待发送数据。如果有，先保留写事件等数据发完；如果没有，执行 `shutdownWrite`（TCP 半关闭，发送 FIN 但保留读端）。这让对端可以完成最后的响应接收，避免了直接 `close` 导致的 RST。

**5. 高水位回调的流量控制**

outputBuffer 超过 `highWaterMark_`（默认 64MB）时触发 `highWaterMarkCallback_`。上层可以据此暂停数据生产（如暂停读取文件、降低生成速率），防止发送端无限堆积导致内存耗尽。这是一个"反向压力"（backpressure）通知机制——生产者和消费者之间的速率匹配。

**6. std::any 上下文的可扩展性**

TcpConnection 通过 `std::any context_` 允许上层框架在连接上附加任意类型的上下文。httpserver 用它存储 HttpContext（HTTP 解析状态），也可以存储 SSL 上下文、认证信息、连接统计等。这使得 NetLib 保持通用性——它不需要知道上层在连接上存了什么。

