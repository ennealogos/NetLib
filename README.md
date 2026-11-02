# 🔧 NetLib — 基于 Reactor 模式的 C++ 网络库

基于 **Reactor 模式** 的 C++ 非阻塞网络库，灵感来自陈硕的 muduo。采用 **"One Loop Per Thread"** 架构。

## 特性

- **多路复用**：epoll（Linux）/ poll（跨平台）自动选择
- **主从 Reactor**：主线程 Accept，子线程处理连接 I/O
- **线程池**：可配置线程数，轮询负载均衡
- **应用层 Buffer**：readv 优化、自动扩容、内部整理
- **优雅关闭**：半关闭（shutdownWrite）策略
- **水位回调**：发送缓冲区超过高水位时触发降速回调
- **同步日志**：流式接口 + 级别过滤（setLogLevel），实现简单实时可见
- **RAII 管理**：Socket fd、EventLoop 资源的自动管理

## 项目结构

```
NetLib/
├── include/
│   ├── EventLoop.h            # Reactor 核心调度器
│   ├── EpollPoller.h          # epoll I/O 多路复用
│   ├── PollPoller.h           # poll I/O 多路复用（跨平台后备）
│   ├── Poller.h               # I/O 多路复用抽象接口
│   ├── Channel.h              # fd + events + callbacks 封装
│   ├── TcpServer.h            # TCP 服务器门面
│   ├── TcpConnection.h        # TCP 连接管理
│   ├── Acceptor.h             # 新连接接收器
│   ├── Socket.h               # Socket RAII 封装
│   ├── InetAddress.h          # IP 地址封装
│   ├── Buffer.h               # 应用层 I/O 缓冲区
│   ├── EventLoopThread.h      # EventLoop + 线程
│   ├── EventLoopThreadPool.h  # 工作线程池
│   ├── Thread.h               # 底层线程封装
│   ├── CountDownLatch.h       # 线程同步原语
│   ├── Logger.h               # 同步日志（流式 + 级别过滤）
│   ├── Timestamp.h            # 高精度时间戳
│   ├── Callbacks.h            # 回调类型定义
│   ├── CurrentThread.h        # 当前线程信息
│   └── noncopyable.h          # 禁止拷贝基类
├── src/                       # 实现文件 (.cc)
├── tests/                     # 单元测试
├── docs/                      # 📚 详细文档
│   ├── 00-overview.md         # 架构总览
│   ├── 01-eventloop.md        # EventLoop 事件循环
│   ├── 02-poller-channel.md   # Poller 与 Channel
│   ├── 03-tcpserver.md        # TcpServer 服务器
│   ├── 04-tcpconnection.md    # TcpConnection 连接
│   ├── 05-buffer.md           # Buffer 缓冲区
│   ├── 06-acceptor-socket.md  # 网络基础层
│   ├── 07-thread-model.md     # 线程模型
│   └── 08-logger-utils.md     # 日志与工具
└── CMakeLists.txt
```

## 构建

```bash
mkdir build && cd build
cmake ..
make
```

### 依赖

- C++14 或更高
- Linux (epoll) 或 macOS (poll)
- CMake 3.10+

## 架构概览

```
           ┌──────────────┐
           │  TcpServer   │  用户接口
           └──────┬───────┘
                  │
     ┌────────────┼────────────┐
     ▼            ▼            ▼
┌─────────┐ ┌──────────┐ ┌──────────┐
│Acceptor │ │TcpConn-1 │ │TcpConn-2 │  ...
└────┬────┘ └────┬─────┘ └────┬─────┘
     │           │            │
     ▼           ▼            ▼
┌─────────────────────────────────────┐
│         Channel (fd + events)       │  事件抽象
└─────────────────┬───────────────────┘
                  ▼
┌─────────────────────────────────────┐
│   EventLoop (One per Thread)        │  Reactor 调度
│   ┌─────────────────────────────┐   │
│   │  Poller (epoll / poll)      │   │  I/O 多路复用
│   └─────────────────────────────┘   │
└─────────────────────────────────────┘
```

## 核心调用链

```
TcpServer::start()
  └─ Acceptor::listen()
       └─ Channel::enableReading()
            └─ epoll_ctl(ADD, listenFd, EPOLLIN)

新连接到达:
  epoll_wait → Channel::handleEvent()
    └─ Acceptor::handleRead()
         └─ accept() → newConnectionCallback
              └─ TcpServer::newConnection()
                   └─ subLoop → TcpConnection::connectionEstablished()

数据到达:
  epoll_wait → Channel::handleEvent()
    └─ TcpConnection::handleRead()
         └─ Buffer::readFd()
              └─ messageCallback_(conn, buffer, time)
```

## 使用示例

```cpp
#include <NetLib/TcpServer.h>
#include <NetLib/EventLoop.h>
#include <NetLib/InetAddress.h>

int main() {
    EventLoop loop;
    InetAddress listenAddr(8080);

    TcpServer server(&loop, listenAddr, "MyServer");

    server.setMessageCallback([](const TcpConnectionPtr& conn,
                                  Buffer* buffer, Timestamp time) {
        std::string msg = buffer->retrieveAllAsString();
        conn->send("HTTP/1.1 200 OK\r\n\r\nHello World\n");
    });

    server.setThreadNum(4);  // 4 个工作线程
    server.start();
    loop.loop();  // 进入事件循环
}
```

## 许可证

MIT
