# 三、应用层 I/O 缓冲区 (Buffer)

## (一)、 主要功能

Buffer 是 NetLib 为**非阻塞 I/O** 专门设计的应用层缓冲区。在非阻塞网络编程中，`read()` 和 `write()` 不能保证一次性完成——一次读可能只拿到半条消息（半包），也可能一次拿到多条消息（粘包）；一次写可能只发出部分数据。Buffer 位于用户代码和内核 socket 缓冲区之间，向上提供"读多少取多少"的流式读接口和"写多少存多少"的无限写接口，向下处理与 socket fd 的实际数据搬运。

从全局视角看，Buffer 解决的是**非阻塞 I/O 中"数据完整性与流控"的矛盾**：它既是一个无界的写缓冲（让发送方可以不管 socket 是否可写、持续生产数据），也是一个可回溯的读缓冲（让上层协议解析器可以反复尝试、处理半包后等待续传）。没有 Buffer，每个 TcpConnection 的上层都需要自行管理"没读完的数据"和"没发完的数据"，代码复杂度将成倍增长。

## (二)、 整个运行流程

### 1. 内存布局

Buffer 内部是一个 `std::vector<char>`，通过两个索引指针将内存划分为三个逻辑区域：

```
+-------------------+--------------------+-----------------------+
|  prependable      |     readable       |       writable        |
|  (prepend预留)     |   (已读入待消费)     |    (空闲可写入)         |
+-------------------+--------------------+-----------------------+
^                   ^                    ^                       ^
0              readerIndex_         writerIndex_          buffer_.size()
|<── kCheapPrepend──>|<── readableBytes──>|<── writableBytes────>|
                     (8 字节固定预留)
```

- **prependable 区域**：固定 8 字节预留，用于在数据前插入协议头（如消息长度字段）
- **readable 区域**：已从 socket 读入但尚未被上层消费的数据
- **writable 区域**：空闲空间，`readFd` 直接读入这里

### 2. 读数据：从 socket 到 Buffer

```cpp
ssize_t Buffer::readFd(int fd, int* savedErrno) {
    char extrabuf[65536];                           // 栈上 64KB 临时空间
    struct iovec vec[2];
    vec[0].iov_base = beginWrite();                 // Buffer 的 writable 区
    vec[0].iov_len  = writableBytes();
    vec[1].iov_base = extrabuf;                     // 栈上额外空间
    vec[1].iov_len  = sizeof(extrabuf);

    const ssize_t n = ::readv(fd, vec, 2);          // scatter/gather 读

    if (n <= writableBytes()) {
        writerIndex_ += n;                          // 全部在 vec[0]
    } else {
        writerIndex_ = buffer_.size();               // vec[0] 满了
        append(extrabuf, n - writableBytes());       // vec[1] 的部分追加
    }
    return n;
}
```

**readv 的巧妙之处**：使用 `readv`（scatter I/O）同时往两个缓冲区写入——Buffer 内部空间 + 栈上的 64KB 临时空间。如果数据量不超过 Buffer 的 writable 空间，全部落在 vec[0]，只需移动 `writerIndex_`；如果超过，超出的部分落在栈上的 extrabuf，再 `append` 到 Buffer（触发扩容或内部整理）。这样绝大多数场景下（数据量在 writable 内）是**零额外内存分配**的。

### 3. 写数据：从用户到 Buffer 再到 socket

```
用户调用 Buffer::append(data, len)
    │
    ├─ ensureWritableBytes(len)
    │    ├─ writable 空间足够 → 什么都不做
    │    ├─ prependable + writable 足够 → 内部整理（移动可读数据前移）
    │    └─ 都不够 → buffer_.resize(writerIndex_ + len)
    │
    └─ std::copy(data, data+len, beginWrite())
       writerIndex_ += len

上层（TcpConnection）调用 buffer->peek() 获取数据指针，调用 ::write(fd) 发送，
发送成功后调用 buffer->retrieve(n) 标记已发送
```

### 4. 数据消费：标记而非删除

```cpp
void Buffer::retrieve(size_t len) {
    if (len < readableBytes()) {
        readerIndex_ += len;   // 只移动读指针，不移动数据
    } else {
        retrieveAll();          // 全部读完则重置
    }
}

void Buffer::retrieveAll() {
    readerIndex_ = kCheapPrepend;
    writerIndex_ = kCheapPrepend;
}
```

`retrieve` 核心思路是**懒移动**——消费数据时不抹除内存，只前移 `readerIndex_`。数据实际上还在原处，直到需要腾空间时才通过 `ensureWritableBytes` 中的"内部整理"把可读数据整体前移。

### 5. 内部整理（makeSpace）

当 writable 空间不足但 prependable + writable 足够时，不扩容而是**整体前移**：

```
整理前：
[prepend 8B][readable 500B]                [writable 100B]
                                       需要写 200B，writable 不够

整理后：
[prepend 8B][readable 500B][writable 300B]           ← 前移腾出空间
```

具体操作：`std::copy(readable 区域的首字节, 末字节, kCheapPrepend)`，然后重置 readerIndex_ 和 writerIndex_。这比 `resize` 省掉了一次内存分配和数据拷贝。

## (三)、 核心优化特性

**1. readv + 栈缓冲区的零分配读**

使用 `readv` 配合栈上的 64KB `extrabuf`，在单次系统调用中将数据读入两个缓冲区。对于绝大多数消息（TCP 典型的 MSS 为 1460 字节，远小于 writable 空间），数据全部落在 vec[0] 的本体内存中，完全不需要分配额外内存。`extrabuf` 作为"安全网"只在数据量异常大时兜底。

**2. 懒移动的消费模型**

`retrieve()` 仅移动 `readerIndex_` 指针，不执行 `memmove` 或 `erase`。数据消费的代价退化为一个整数加法和赋值——O(1) 而非 O(n)。只有在 writable 空间不足时才触发一次性整理，多个小消费累积的成本被摊销在少量整理操作中。

**3. prepend 预留空间的设计**

Buffer 头部固定预留 `kCheapPrepend`（8 字节）。这为需要在数据前添加协议头的场景提供了便利——如某些二进制协议需要在消息体前写入长度字段（4 字节网络字节序整数），可以直接用 `prepend` 写入预留区，无需额外分配或数据位移。预留区虽小，但覆盖了绝大多数"添加短头部"的需求。

**4. 自增长与内部整理的策略选择**

`ensureWritableBytes` 中优先尝试内部整理（前移可读数据），仅在总空间不足时才 `resize`。这个策略平衡了内存增长和 CPU 开销：连接空闲时 Buffer 空间紧凑；连接繁忙时（大量数据来回）Buffer 自然增长到稳态大小，之后多靠内部整理维持。

**5. 基于 std::vector 的简洁实现**

Buffer 底层直接用 `std::vector<char>` 而非手动 `malloc/free`，省去了内存管理的复杂性和潜在泄漏。`vector` 的自动扩容、RAII 析构、以及 `resize` 的零初始化（对 char 而言开销可忽略）使 Buffer 的实现代码量大幅减少，而性能几乎没有损失。

**6. 与 TcpConnection 的无缝协作**

TcpConnection 的 `inputBuffer_` 和 `outputBuffer_` 都是 Buffer 实例。读路径：`inputBuffer_.readFd(fd)` → 用户通过 `buffer->peek()` 解析 → `buffer->retrieve(n)` 消费。写路径：用户 `outputBuffer_.append(data, len)` → `handleWrite()` 中 `::write(fd, outputBuffer_.peek(), len)` → `outputBuffer_.retrieve(n)` 标记。整个 I/O 路径中数据只拷贝一次（从 kernel 到 Buffer，或从用户到 Buffer），没有中间临时对象。

