# 06 — Acceptor、Socket 与 InetAddress

## 概述

这三个模块构成了 NetLib 的**网络基础层**：
- **InetAddress**：IP 地址 + 端口号的封装
- **Socket**：Socket 文件描述符的 RAII 封装
- **Acceptor**：服务端监听器，负责 `accept()` 新连接

## InetAddress

```cpp
class InetAddress {
public:
    explicit InetAddress(uint16_t port = 0, bool loopbackOnly = false);
    InetAddress(const std::string& ip, uint16_t port);
    explicit InetAddress(const struct sockaddr_in& addr);

    std::string toIp() const;
    std::string toIpPort() const;
    uint16_t toPort() const;
    const struct sockaddr_in& getSockAddrInet() const;
    void setSockAddrInet(const struct sockaddr_in& addr);

private:
    struct sockaddr_in addr_;
};
```

**功能**：
- 封装 IPv4 地址（`sockaddr_in`）
- 提供便捷的构造方式（端口号 + loopback / IP 字符串 + 端口号 / 原生 sockaddr_in）
- 字符串转换（`toIp()`、`toIpPort()`）

---

## Socket

```cpp
class Socket : noncopyable {
public:
    explicit Socket(int sockfd);
    ~Socket();

    int fd() const;

    // TCP 选项
    void bindAddress(const InetAddress& localaddr);
    void listen();
    int accept(InetAddress* peeraddr);

    void shutdownWrite();  // 半关闭
    void setTcpNoDelay(bool on);        // Nagle 算法
    void setReuseAddr(bool on);         // SO_REUSEADDR
    void setReusePort(bool on);         // SO_REUSEPORT
    void setKeepAlive(bool on);         // TCP Keep-Alive
};
```

### RAII 管理

```cpp
Socket::~Socket() {
    ::close(sockfd_);  // RAII: 析构时自动关闭 fd
}
```

### socket 创建（外部）

```cpp
// 在 Acceptor 或 TcpClient 中
int sockfd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
Socket socket(sockfd);
```

**为什么 `socket()` 不在 Socket 类中？**
- 服务端和客户端创建 socket 的方式不同（是否需要 bind/listen 等）
- Socket 类更关注已创建 socket 的生命周期管理和选项设置

### 常用 TCP 选项

| 选项 | 系统调用 | 作用 |
|------|---------|------|
| `TcpNoDelay` | `TCP_NODELAY` | 禁用 Nagle 算法，减少延迟 |
| `ReuseAddr` | `SO_REUSEADDR` | 允许快速重启监听同一端口 |
| `ReusePort` | `SO_REUSEPORT` | 多进程/线程绑定同一端口 |
| `KeepAlive` | `SO_KEEPALIVE` | TCP 层面的心跳检测 |

---

## Acceptor

```cpp
class Acceptor : noncopyable {
public:
    using NewConnectionCallback = std::function<void(int sockfd, const InetAddress&)>;

    Acceptor(EventLoop* loop, const InetAddress& listenAddr, bool reuseport);
    ~Acceptor();

    void setNewConnectionCallback(const NewConnectionCallback& cb);
    void listen();
    bool listening() const;

private:
    void handleRead();

    EventLoop* loop_;
    Socket acceptSocket_;
    Channel acceptChannel_;
    NewConnectionCallback newConnectionCallback_;
    bool listening_;
    int idleFd_;  // 预备 fd，用于处理 "文件描述符耗尽" 的情况
};
```

### accept 流程

```cpp
void Acceptor::handleRead() {
    InetAddress peerAddr;
    int connfd = acceptSocket_.accept(&peerAddr);

    if (connfd >= 0) {
        if (newConnectionCallback_) {
            newConnectionCallback_(connfd, peerAddr);
        } else {
            ::close(connfd);
        }
    } else {
        // accept 失败处理
        if (errno == EMFILE) {
            // 文件描述符耗尽：关闭 idleFd，accept，再关闭，再打开 idleFd
            ::close(idleFd_);
            idleFd_ = ::accept(acceptSocket_.fd(), nullptr, nullptr);
            ::close(idleFd_);
            idleFd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        }
    }
}
```

### idleFd 机制（"文件描述符耗尽"防御）

**问题**：当进程的文件描述符耗尽时（`errno == EMFILE`），`accept()` 返回错误，但 listen fd 仍然可读，导致 `epoll` 不断触发——形成**busy loop**。

**解决方案**：
1. 预先打开 `/dev/null` 获得一个 `idleFd_`
2. 当 accept 耗尽时：关闭 idleFd_ → accept（此时有空位） → 立即关闭新连接 → 重新打开 idleFd_
3. 这样保证了在 fd 耗尽时仍能正常处理 accept 事件

### listen() — 启动监听

```cpp
void Acceptor::listen() {
    acceptSocket_.bindAddress(listenAddr_);
    acceptSocket_.listen();
    acceptChannel_.enableReading();  // 注册 EPOLLIN
}
```

**调用时机**：在 baseLoop 的线程中执行（通过 `loop_->runInLoop`），确保 Channel 在正确的 EventLoop 中操作。

## 与其他模块的互动

| 模块 | 互动方式 |
|------|---------|
| `TcpServer` | 创建 Acceptor，设置 `newConnectionCallback` |
| `EventLoop` | Acceptor 的 Channel 注册在 baseLoop 上 |
| `TcpConnection` | accept 得到的 fd 用于创建 TcpConnection |

## 设计要点

1. **RAII**：Socket 析构时自动 close，防止 fd 泄漏
2. **idleFd 防御**：处理 fd 耗尽边缘情况，防止 busy loop
3. **SOCK_NONBLOCK**：socket 创建时直接设置非阻塞，无需额外 `fcntl` 调用
4. **acceptChannel**：listen fd 绑定到 Channel，统一事件分发模型
