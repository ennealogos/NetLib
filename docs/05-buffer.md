# 05 — Buffer（应用层缓冲区）

## 概述

`Buffer` 是 NetLib 的**应用层 I/O 缓冲区**。它封装了非阻塞 I/O 中常见的"粘包/拆包"处理逻辑，提供了高效的读写接口。

## 为什么需要 Buffer？

在非阻塞 I/O 中，`read()` 和 `write()` 不一定能一次性读完或写完所有数据：
- **TcpConnection::handleRead()** 被调用时，内核缓冲区可能有多帧数据（粘包）
- **TcpConnection::send()** 调用 `write()` 时，可能只写了部分数据（拆包）

Buffer 充当用户代码和内核缓冲区之间的中间层。

## 类设计

```cpp
class Buffer {
public:
    static const size_t kCheapPrepend = 8;   // 预留前置空间
    static const size_t kInitialSize = 1024; // 初始大小 1KB

    Buffer();

    // 容量信息
    size_t readableBytes() const;
    size_t writableBytes() const;
    size_t prependableBytes() const;

    // 读操作
    const char* peek() const;                // 查看可读数据
    char* beginWrite();                      // 可写起始位置
    void retrieve(size_t len);               // 标记已读
    void retrieveAll();
    std::string retrieveAsString(size_t len);
    std::string retrieveAllAsString();

    // 写操作
    void append(const char* data, size_t len);
    void append(const std::string& str);
    void prepend(const void* data, size_t len);  // 前置写入
    void ensureWritableBytes(size_t len);        // 确保有足够空间

    // I/O 操作
    ssize_t readFd(int fd, int* savedErrno);     // 从 fd 读入
    void swap(Buffer& rhs);

private:
    std::vector<char> buffer_;
    size_t readerIndex_;   // 读指针
    size_t writerIndex_;   // 写指针
};
```

## 内存布局

```
+---------------------------+--------------------------+---------------------+
| prependable  |  readable  |          writable         |                     |
|   bytes      |   bytes    |           bytes           |                     |
+---------------------------+--------------------------+---------------------+
|               |           |                          |                     |
0          readerIndex_  writerIndex_              buffer_.size()
|<──预留──>|<── 数据 ──>|<────── 空闲空间 ──────────>|
```

**三个区域**：
- **prependable**：预留空间（8 字节），用于在数据前面插入头部（如消息长度）
- **readable**：已写入尚未读取的数据
- **writable**：可以继续写入的空闲空间

## 核心操作

### readFd() — 从 socket 读数据

```cpp
ssize_t Buffer::readFd(int fd, int* savedErrno) {
    char extrabuf[65536];  // 栈上 64KB 额外缓冲区
    struct iovec vec[2];
    const size_t writable = writableBytes();

    // 准备两个缓冲区：内部 buffer_ + 栈上 extrabuf
    vec[0].iov_base = beginWrite();
    vec[0].iov_len = writable;
    vec[1].iov_base = extrabuf;
    vec[1].iov_len = sizeof(extrabuf);

    // 使用 readv 一次性读取
    const ssize_t n = ::readv(fd, vec, 2);

    if (n <= writable) {
        writerIndex_ += n;  // 全部在 vec[0] 中
    } else {
        writerIndex_ = buffer_.size();  // vec[0] 满了
        append(extrabuf, n - writable); // vec[1] 中的保留部分
    }
    return n;
}
```

**关键技巧 — readv + 栈缓冲区**：
- 使用 `readv()` 同时读入两个缓冲区：`buffer_` 的 writable 区域 + 栈上的 64KB 额外空间
- 如果数据量 ≤ writable：全部在 buffer_ 中，只需移动 writerIndex_
- 如果数据量 > writable：buffer_ 满 + extrabuf 为多余数据，两步写入

**为什么不用动态扩容？**
栈上的 64KB 缓冲区避免了每次读都可能触发的 `vector` 扩容（内存分配+拷贝）。只在真正需要时才扩容。

### append() — 追加数据

```cpp
void Buffer::append(const char* data, size_t len) {
    ensureWritableBytes(len);
    std::copy(data, data + len, beginWrite());
    writerIndex_ += len;
}
```

### retrieve() — 标记已读

```cpp
void Buffer::retrieve(size_t len) {
    if (len < readableBytes()) {
        readerIndex_ += len;  // 只移动读指针
    } else {
        retrieveAll();  // 全部读完，重置指针
    }
}

void Buffer::retrieveAll() {
    readerIndex_ = kCheapPrepend;
    writerIndex_ = kCheapPrepend;
}
```

**懒重置**：不是每次读完都移动数据，而是移动读指针。当读写指针相遇时才重置。

### ensureWritableBytes() — 自动扩容

```cpp
void Buffer::ensureWritableBytes(size_t len) {
    if (writableBytes() < len) {
        if (writableBytes() + prependableBytes() < len + kCheapPrepend) {
            // 空间不够，需要扩容
            buffer_.resize(writerIndex_ + len);
        } else {
            // 内部整理：将可读数据移到前面（腾出 writable 空间）
            size_t readable = readableBytes();
            std::copy(begin() + readerIndex_,
                      begin() + writerIndex_,
                      begin() + kCheapPrepend);
            readerIndex_ = kCheapPrepend;
            writerIndex_ = readerIndex_ + readable;
        }
    }
}
```

**内部整理的触发条件**：
- 当 prependable + writable 足够容纳新数据，但 writable 不够时
- 将可读数据前移到 kCheapPrepend 位置，释放 writable 空间
- 避免了无谓的内存扩容

## 应用模式

### httpserver 中的使用

```cpp
void HttpServer::onMessage(const TcpConnectionPtr& conn,
                           Buffer* buffer, Timestamp time) {
    // Buffer 中可能有多个 HTTP 请求的数据
    HttpContext* context = std::any_cast<HttpContext>(conn->getMutableContext());
    if (!context->parseRequest(buffer, receiveTime)) {
        conn->send("HTTP/1.1 400 Bad Request\r\n\r\n");
        conn->shutdown();
    }
    if (context->gotAll()) {
        onRequest(conn, context->request());
        context->reset();
    }
}
```

Buffer 中积累的数据被 `HttpContext` 逐步解析，解析后可通过 `retrieve()` 标记已消费。

## 设计要点

1. **readv 优化**：栈缓冲区 + scatter/gather I/O，减少内存分配
2. **懒移动**：读指针移动代替数据拷贝
3. **内部整理**：空间不够时优先移动数据而非扩容
4. **前置预留**：8 字节 reserved 空间用于协议头包装
5. **自增长**：自动扩容，无需预先分配固定大小
