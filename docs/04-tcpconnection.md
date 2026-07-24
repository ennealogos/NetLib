# 04 — TcpConnection（TCP 连接）

## 概述

`TcpConnection` 封装了**单个 TCP 连接的全部生命周期管理**——缓冲区、套接字 I/O、回调分发、状态转换。

## 类设计

```cpp
class TcpConnection : noncopyable,
                      public std::enable_shared_from_this<TcpConnection> {
public:
    TcpConnection(EventLoop* loop, const std::string& name,
                  int sockfd, const InetAddress& localAddr,
                  const InetAddress& peerAddr);

    // I/O 操作
    void send(const void* data, size_t len);         // 线程安全
    void send(const std::string& message);
    void send(Buffer* message);
    void shutdown();                                  // 优雅关闭
    void forceClose();

    // 生命周期
    void connectionEstablished();                     // 由 TcpServer 调用
    void connectionDestroyed();                       // 清理 Channel
    void setContext(const std::any& context);         // 通用上下文（供上层使用）
    const std::any& getContext() const;

    // 回调设置
    void setConnectionCallback(const ConnectionCallback& cb);
    void setMessageCallback(const MessageCallback& cb);
    void setWriteCompleteCallback(const WriteCompleteCallback& cb);
    void setCloseCallback(const CloseCallback& cb);
    void setHighWaterMarkCallback(...);

private:
    enum StateE { kConnecting, kConnected,
                  kDisconnecting, kDisconnected };

    void handleRead(Timestamp receiveTime);
    void handleWrite();
    void handleClose();
    void handleError();
    void sendInLoop(const void* data, size_t len);
    void shutdownInLoop();
    void forceCloseInLoop();

    EventLoop* loop_;
    const std::string name_;
    StateE state_;
    std::unique_ptr<Socket> socket_;
    std::unique_ptr<Channel> channel_;
    const InetAddress localAddr_;
    const InetAddress peerAddr_;

    Buffer inputBuffer_;           // 读缓冲区
    Buffer outputBuffer_;          // 写缓冲区
    std::any context_;             // 上层可以设置的任意上下文

    // 回调
    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    WriteCompleteCallback writeCompleteCallback_;
    CloseCallback closeCallback_;
};
```

## 状态机

```
kConnecting ──► kConnected ──► kDisconnecting ──► kDisconnected
```

状态转换由以下事件触发：
- `connectionEstablished()`：`kConnecting → kConnected`
- `handleClose()`（对端关闭）：`kConnected → kDisconnected`
- `shutdown()`（主动关闭）：`kConnected → kDisconnecting → kDisconnected`

## 发送逻辑（核心实现）

```cpp
void TcpConnection::sendInLoop(const void* data, size_t len) {
    if (state_ == kDisconnected) return;

    ssize_t numWrote = 0;
    size_t remaining = len;
    bool faultError = false;

    // 优化：如果当前没有待发送数据且 Channel 未监听写事件，
    // 直接尝试 write，避免进入 outputBuffer_
    if (!channel_->isWriting() && outputBuffer_.readableBytes() == 0) {
        numWrote = ::write(channel_->fd(), data, len);
        if (numWrote >= 0) {
            remaining = len - numWrote;
            if (remaining == 0 && writeCompleteCallback_) {
                loop_->queueInLoop(
                    std::bind(writeCompleteCallback_, shared_from_this()));
            }
        }
    }

    // 未全部写完：追加到 outputBuffer_，启用写事件监听
    if (!faultError && remaining > 0) {
        size_t oldLen = outputBuffer_.readableBytes();
        // 水位检查
        if (oldLen + remaining >= highWaterMark_
            && oldLen < highWaterMark_
            && highWaterMarkCallback_) {
            loop_->queueInLoop(
                std::bind(highWaterMarkCallback_, shared_from_this(), ...));
        }
        outputBuffer_.append((char*)data + numWrote, remaining);
        if (!channel_->isWriting())
            channel_->enableWriting();
    }
}
```

**关键优化**：
1. **直接 write**：如果 outputBuffer 为空，直接尝试写 fd。这在大多数情况下避免了缓冲区操作
2. **水位回调**：当发送缓冲区超过高水位（默认 64MB）时触发回调，提醒上层降速
3. **零拷贝发送**：直接从用户 data 指针 write，不经过 outputBuffer 中转

### 线程安全发送

```cpp
void TcpConnection::send(const std::string& message) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(message.data(), message.size());
        } else {
            // 跨线程：通过 runInLoop 转到 subLoop 线程执行
            loop_->runInLoop(
                std::bind(&TcpConnection::sendInLoop, this, message));
        }
    }
}
```

`send()` 可以在任意线程调用，内部自动通过 `runInLoop` 转到 subLoop 线程执行真正的 I/O 操作。

## 读逻辑

```cpp
void TcpConnection::handleRead(Timestamp receiveTime) {
    int savedErrno = 0;
    ssize_t num = inputBuffer_.readFd(channel_->fd(), &savedErrno);

    if (num > 0) {
        messageCallback_(shared_from_this(), &inputBuffer_, receiveTime);
    } else if (num == 0) {
        handleClose();    // 对端正常关闭（EOF）
    } else {
        handleError();    // 读错误
    }
}
```

**`Buffer::readFd()`** 是关键：它使用 `readv()` 系统调用，配合栈上额外缓冲区，一次性读入尽可能多的数据。

## 优雅关闭

```cpp
void TcpConnection::shutdownInLoop() {
    if (!channel_->isWriting()) {
        socket_->shutdownWrite();  // 半关闭：只关写端，仍可读
    }
}
```

**半关闭策略**：
- 调用 `shutdown()` 时，如果 outputBuffer 还有数据，等到写完成后再 `shutdownWrite`
- `shutdownWrite` 是 TCP 半关闭（发送 FIN 但读端仍开），允许接收对端最后的响应

## 通用上下文（std::any）

```cpp
conn->setContext(HttpContext());   // httpserver 存储 HTTP 解析状态
// ...
auto& ctx = std::any_cast<HttpContext&>(conn->getContext());
```

`std::any` 允许上层框架（如 httpserver）在连接上附加任意类型的上下文对象，这是 NetLib 作为通用网络库的关键灵活性。

## 回调类型

| 回调 | 签名 | 触发时机 |
|------|------|---------|
| `ConnectionCallback` | `void(TcpConnectionPtr)` | 连接建立/断开 |
| `MessageCallback` | `void(TcpConnectionPtr, Buffer*, Timestamp)` | 数据到达 |
| `WriteCompleteCallback` | `void(TcpConnectionPtr)` | 数据全部发送 |
| `CloseCallback` | `void(TcpConnectionPtr)` | 连接关闭 |
| `HighWaterMarkCallback` | `void(TcpConnectionPtr, size_t)` | 发送缓冲区超过高水位 |

## 设计要点

1. **shared_from_this()**：回调中传递 `shared_from_this()` 防止在回调执行期间被析构
2. **状态机保护**：发送/关闭操作检查当前状态，防止在已关闭的连接上操作
3. **线程安全发送**：`send()` 自动跨线程调度到 subLoop
4. **通用上下文**：`std::any` 使库保持通用性，不绑定特定上层协议
5. **写缓冲区水位**：防止无限制的内存增长
