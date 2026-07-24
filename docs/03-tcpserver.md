# 03 — TcpServer（TCP 服务器）

## 概述

`TcpServer` 是用户面向的**服务端门面**。管理 acceptor（监听）、线程池、所有活跃连接，并将用户定义的回调传递给每个 `TcpConnection`。

## 类设计

```cpp
class TcpServer : noncopyable {
public:
    enum Option { kNoReusePort, kReusePort };

    TcpServer(EventLoop* loop, const InetAddress& listenAddr,
              const std::string& name, Option option = kNoReusePort);

    void setThreadNum(int numThreads);
    void start();

    // 用户回调
    void setConnectionCallback(const ConnectionCallback& cb);
    void setMessageCallback(const MessageCallback& cb);
    void setWriteCompleteCallback(const WriteCompleteCallback& cb);
    void setThreadInitCallback(const ThreadInitCallback& cb);

private:
    void newConnection(int sockfd, const InetAddress& peerAddr);
    void removeConnection(const TcpConnectionPtr& conn);
    void removeConnectionInLoop(const TcpConnectionPtr& conn);

    EventLoop* loop_;                          // baseLoop_（主 Reactor）
    const std::string ipPort_;
    const std::string name_;
    std::unique_ptr<Acceptor> acceptor_;       // 监听器
    std::shared_ptr<EventLoopThreadPool> threadPool_;  // 工作线程池
    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    WriteCompleteCallback writeCompleteCallback_;
    ThreadInitCallback threadInitCallback_;
    std::atomic<int> started_;                 // 防重复启动

    int nextConnId_;                           // 连接编号
    using ConnectionMap = std::map<std::string, TcpConnectionPtr>;
    ConnectionMap connections_;                // 所有活跃连接
};
```

## 构造与启动

```cpp
TcpServer::TcpServer(EventLoop* loop, const InetAddress& listenAddr,
                     const std::string& name, Option option)
    : loop_(loop),
      ipPort_(listenAddr.toIpPort()),
      name_(name),
      acceptor_(new Acceptor(loop, listenAddr, option == kReusePort)),
      threadPool_(new EventLoopThreadPool(loop, name_)),
      started_(0), nextConnId_(1)
{
    // 绑定 acceptor 的新连接回调 → TcpServer::newConnection
    acceptor_->setNewConnectionCallback(
        std::bind(&TcpServer::newConnection, this, _1, _2));
}

void TcpServer::start() {
    if (started_.fetch_add(1) == 0) {  // 原子操作，确保只启动一次
        threadPool_->start(threadInitCallback_);
        loop_->runInLoop(std::bind(&Acceptor::listen, acceptor_.get()));
    }
}
```

**启动流程**：
1. 原子检查 `started_`，确保只启动一次
2. 启动线程池（创建 sub Reactor 线程）
3. 在 baseLoop 中执行 `Acceptor::listen()`（确保在正确的线程中操作）

## 新连接处理

```cpp
void TcpServer::newConnection(int sockfd, const InetAddress& peerAddr) {
    // 1. 从线程池获取一个 subLoop（轮询）
    EventLoop* subLoop = threadPool_->getNextLoop();

    // 2. 生成连接名称
    char buf[64] = {0};
    snprintf(buf, sizeof(buf), "-%s#%d", ipPort_.c_str(), nextConnId_);
    ++nextConnId_;
    std::string connName = name_ + buf;

    // 3. 创建 TcpConnection
    TcpConnectionPtr conn(new TcpConnection(subLoop, connName, sockfd, ...));
    connections_[connName] = conn;

    // 4. 将用户回调向下传递
    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);
    conn->setCloseCallback(
        std::bind(&TcpServer::removeConnection, this, _1));

    // 5. 在 subLoop 线程中完成连接建立（绑定 Channel）
    subLoop->runInLoop(
        std::bind(&TcpConnection::connectionEstablished, conn));
}
```

**连接分配策略**：`getNextLoop()` 使用轮询（round-robin），将连接均匀分配到 sub Reactor 线程。

## 连接移除流程

```
TcpConnection::handleClose()  ← 对端关闭
    │
    └─ closeCallback_(conn)  ← TcpServer::removeConnection
        │
        └─ baseLoop_->runInLoop(removeConnectionInLoop)
            │                    ↑ 跳回 baseLoop
            ├─ connections_.erase(conn)
            └─ subLoop->queueInLoop(
                   connectionDestroyed)  ← 在 subLoop 中清理 Channel
```

**为什么需要"跳回 baseLoop"？**
`connections_` 映射表被 `removeConnectionInLoop` 和 `newConnection` 两个函数修改。`newConnection` 在 baseLoop 中执行，所以 `removeConnectionInLoop` 也必须在 baseLoop 中执行，保证单线程访问 `connections_`。

**为什么 connectionDestroyed 在 subLoop？**
Channel 的清理（`disableAll()`、`removeChannel()`）必须在 Channel 所属的 EventLoop 线程中执行。

## 公共 API

| 方法 | 描述 |
|------|------|
| `setThreadNum(int)` | 设置工作线程数（0 = 单线程，仅 baseLoop） |
| `start()` | 启动线程池与 acceptor |
| `setConnectionCallback(cb)` | 连接建立/断开时调用 |
| `setMessageCallback(cb)` | 数据到达时调用 `(conn, buffer, time)` |
| `setWriteCompleteCallback(cb)` | 数据全部发送完成后调用 |
| `setThreadInitCallback(cb)` | 每个工作线程启动后调用 |

## 架构决策

1. **主从 Reactor**：baseLoop 只处理 accept，subLoop 处理所有连接 I/O，避免 accept 被业务处理阻塞
2. **shared_ptr 管理连接**：使 TcpConnection 可以在回调执行期间保持存活
3. **原子防重入**：`started_++ == 0` 确保 `start()` 只生效一次
4. **双回调清理**：`removeConnection`（修改 connections_）在 baseLoop，`connectionDestroyed`（清理 Channel）在 subLoop

## 与 httpserver 的互动

`httpserver/HttpServer` 在构造时创建 `TcpServer`，并设置以下回调：

```cpp
server_->setConnectionCallback(onConnection);   // 创建 HttpContext
server_->setMessageCallback(onMessage);         // 解析 HTTP 请求
```

这体现了 NetLib 的设计哲学：**网络库只负责 I/O，业务逻辑完全由回调驱动**。
