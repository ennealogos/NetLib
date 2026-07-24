# 08 — Logger 与工具类

## 概述

这组模块提供了 NetLib 的基础设施支持：
- **Logger**：异步日志系统
- **Timestamp**：高精度时间戳
- **Callbacks**：回调函数类型定义
- **noncopyable**：禁止拷贝的基类

## Logger（异步日志）

### 设计理念

使用**双缓冲 + 后台线程**模式实现异步日志，减少日志 I/O 对主线程的影响。

```
前端（多线程）                    后端（单线程）
┌──────────┐                   ┌──────────────┐
│ Thread 1 │──┐                │  LogThread   │
└──────────┘  │    ┌────────┐  │              │
              ├───►│ Buffer │──►│  flush → 文件 │
┌──────────┐  │    │  (A)   │  │              │
│ Thread 2 │──┘    └────────┘  └──────────────┘
└──────────┘         │
                ┌────▼───┐
                │ Buffer │  ← 当前满时交换
                │  (B)   │
                └────────┘
```

### 日志级别

```cpp
enum LogLevel { TRACE, DEBUG, INFO, WARN, ERROR, FATAL };
```

### 使用方式

```cpp
LOG_INFO << "Server started on port " << port;
LOG_WARN << "Connection refused from " << peerAddr;
LOG_ERROR << "Failed to open file: " << filename;
LOG_FATAL << "Another EventLoop exists in this thread";
```

**流式语法**：使用 `operator<<` 实现类似 `std::cout` 的日志接口，通过临时对象的析构自动提交日志行。

### 实现要点

- **行缓冲**：每个日志条目在 `operator<<` 中积累，在当前语句结束时（LogStream 析构）自动刷新
- **时间戳**：自动附加当前时间戳、线程 ID、日志级别
- **异步写入**：后台线程定期将缓冲区刷入磁盘

---

## Timestamp

```cpp
class Timestamp {
public:
    Timestamp();
    explicit Timestamp(int64_t microSecondsSinceEpoch);

    static Timestamp now();                     // 获取当前时间
    static Timestamp invalid();                 // 表示无效时间

    std::string toString() const;               // 格式化为可读字符串
    std::string toFormattedString(bool showMicroseconds = true) const;

    int64_t microSecondsSinceEpoch() const;
    time_t secondsSinceEpoch() const;

    bool valid() const;

    static const int kMicroSecondsPerSecond = 1000 * 1000;
};
```

**精度**：微秒级（`int64_t` 存储自 epoch 的微秒数）。

**性能优化**：
```cpp
Timestamp Timestamp::now() {
    struct timeval tv;
    ::gettimeofday(&tv, NULL);
    return Timestamp(tv.tv_sec * kMicroSecondsPerSecond + tv.tv_usec);
}
```
使用 `gettimeofday()` 获取系统时间，开销比 `std::chrono` 更小。

---

## Callbacks

```cpp
// 功能回调
using TimerCallback = std::function<void()>;

// TcpConnection 相关回调
using ConnectionCallback    = std::function<void(const TcpConnectionPtr&)>;
using CloseCallback         = std::function<void(const TcpConnectionPtr&)>;
using WriteCompleteCallback = std::function<void(const TcpConnectionPtr&)>;
using HighWaterMarkCallback = std::function<void(const TcpConnectionPtr&, size_t)>;
using MessageCallback       = std::function<void(const TcpConnectionPtr&, Buffer*, Timestamp)>;
```

**类型别名集中管理**：所有回调类型在 `Callbacks.h` 中统一定义，方便修改和引用。

---

## noncopyable

```cpp
class noncopyable {
protected:
    noncopyable() = default;
    ~noncopyable() = default;

    noncopyable(const noncopyable&) = delete;
    noncopyable& operator=(const noncopyable&) = delete;
};
```

**用途**：禁止拷贝的基类。所有 NetLib 核心类（`TcpServer`、`EventLoop`、`TcpConnection` 等）都继承自 `noncopyable`。

**为什么用继承而不是宏？**
- C++11 的 `= delete` 语法比传统的私有继承 + 不实现更清晰
- 编译错误信息更友好
- 适用于移动语义（只禁止拷贝，不禁止移动）

---

## 设计要点

1. **异步日志**：不阻塞主线程的日志写入
2. **流式接口**：`LOG_INFO << ...` 语法简洁
3. **时间戳优化**：微秒精度 + 缓存格式化，减少开销
4. **回调类型集中**：`Callbacks.h` 避免到处写 `std::function<...>` 长签名
5. **禁止拷贝**：`noncopyable` 防止意外拷贝导致的双重释放等问题
