# 六、基础设施 (Logger / Timestamp / Callbacks / noncopyable)

## (一)、 主要功能

这四个模块为 NetLib 提供了跨所有其他模块使用的通用基础设施：

- **Logger**：**同步**日志系统。每条日志在析构时同步 `std::cout << ... << std::flush` 输出到标准输出。支持级别过滤（`setLogLevel`，默认全量输出），提供 `LOG_INFO << ...` 的流式接口。当前实现为同步落盘（实时、简单、无丢日志风险）；若需高性能场景可扩展为 muduo 的"双缓冲 + 后台线程"异步日志。
- **Timestamp**：高精度时间戳封装。以微秒精度（`int64_t` 存储自 epoch 的微秒数）记录时间点，用于 TcpConnection 记录消息到达时间、EventLoop 记录 poll 返回时间。
- **Callbacks**：所有回调函数类型的**统一定义文件**。将 `std::function<void(TcpConnectionPtr, Buffer*, Timestamp)>` 等复杂类型简化为 `MessageCallback` 等语义化别名。
- **noncopyable**：禁止拷贝的基类。所有 NetLib 核心类（TcpServer、EventLoop、TcpConnection 等）均继承它，防止意外拷贝导致的 fd 双重关闭或状态共享。

从全局视角看，这组模块体现了"库"而非"框架"的设计哲学——每个组件都是独立可用的工具，不依赖其他 NetLib 模块。Logger 可以单独用于任何 C++ 项目，Timestamp 是纯值对象，noncopyable 是通用的编码规范约束。

## (二)、 整个运行流程

### 1. 日志系统：同步输出（当前实现）

```
线程 1：LOG_INFO << "received " << n << " bytes";
    │  LogStream 临时对象构造（格式化时间/TID/级别/内容）
    │
    ▼
析构 → std::cout << buf << std::flush   ← 同步输出并强制 flush
    │
    ▼
stdout（终端 / 重定向文件）

特点：实现简单、日志实时可见、无丢失；
代价：每次日志同步 flush，高 QPS 下日志会成为性能瓶颈
（压测时建议 setLogLevel(ERROR) 只保留错误日志）
```
    │  operator<< 逐段拼接字符串到内部缓冲区
    ▼
LogStream 析构（语句结束）
    │  日志行完整 → 析构时同步输出
    ▼
std::cout << buf << std::flush
    │
    ▼
磁盘文件 / 终端
```

**当前实现的特点**：同步、实时、简单。日志与网络处理在同一线程串行执行——写日志的瞬间若磁盘慢会阻塞该线程。因此在高 QPS 压测场景，建议用 `setLogLevel(ERROR)` 降低日志量。

> 📌 **可选优化（尚未实现）**：若需 muduo 的"异步双缓冲"架构，可扩展为——前端多线程把日志写入缓冲区（轻量锁），写满或定时后交换缓冲区，后台线程将缓冲区批量落盘。消除"日志写磁盘阻塞网络线程"的瓶颈。当前实现未引入该复杂度。

### 2. Timestamp 的时间获取

```cpp
Timestamp Timestamp::now() {
    struct timeval tv;
    ::gettimeofday(&tv, NULL);
    return Timestamp(tv.tv_sec * kMicroSecondsPerSecond + tv.tv_usec);
}
```

使用 `gettimeofday()` 而非 `std::chrono::system_clock::now()`，前者是纯系统调用，后者在某些标准库实现中涉及额外的抽象层开销。在网络库的高频路径（如每次 `poll` 返回记录时间）中，这个微优化会累积成可观的差异。

### 3. Callbacks 的类型别名

```cpp
// Callbacks.h
using ConnectionCallback    = std::function<void(const TcpConnectionPtr&)>;
using MessageCallback       = std::function<void(const TcpConnectionPtr&, Buffer*, Timestamp)>;
using WriteCompleteCallback = std::function<void(const TcpConnectionPtr&)>;
using CloseCallback         = std::function<void(const TcpConnectionPtr&)>;
using HighWaterMarkCallback = std::function<void(const TcpConnectionPtr&, size_t)>;
using TimerCallback         = std::function<void()>;
```

集中定义的好处：修改回调签名只需改一处；使用者不需要记得 `std::function` 的完整模板参数；IDE 的自动补全更友好。

### 4. noncopyable 的使用

```cpp
class TcpServer : noncopyable { ... };
class EventLoop : noncopyable { ... };
class TcpConnection : noncopyable { ... };
```

继承 `noncopyable` 后，编译器会拒绝任何拷贝操作（拷贝构造和拷贝赋值被 `= delete`）。NetLib 中的核心类语义上都是**独占资源**（EventLoop 独占线程、TcpConnection 独占 socket），拷贝没有意义且危险。

## (三)、 核心特性（按当前同步实现）

**1. 级别过滤避免性能陷阱**

提供 `setLogLevel(LOGLEVEL)` 全局开关：低于全局级别的日志在析构时直接丢弃（不执行输出）。默认 `DEBUG` 全量输出；高 QPS 生产/压测场景调为 `ERROR` 只保留错误，避免同步 flush 拖慢网络线程。这正是同步日志的最大权衡点——这也是为何压测基准服务器会调用 `setLogLevel(ERROR)`。

**2. 析构驱动的日志行输出**

`LOG_INFO << a << b << c;` 的执行分三步：构造临时 Logger 对象 → 多次 `operator<<` 拼接 → **语句结束时 Logger 析构**，在析构函数中将完整日志行输出（含级别过滤判断）。这个设计使得一行日志自然对应一条 C++ 语句，无需显式调用 `flush()` 或 `endl`。

**3. `__thread` + `__builtin_expect` 的 TID 快速访问**

参见线程模型文档中 CurrentThread 的说明。每次日志输出都需记录线程 ID，缓存后的 TID 访问从系统调用降为一次线程局部变量读取。

**4. Timestamp 的微秒精度与惰性格式化**

`Timestamp` 内部用 `int64_t` 存微秒数（而非分离的秒+微秒），比较和运算只需一次整数操作。字符串格式化（`toString()`）按需调用——大部分时间戳作为值传递和比较时不需要格式化，只在最终输出日志或 HTTP 头时才转字符串。

**5. noncopyable 的编译期安全**

使用 `= delete`（C++11）而非传统的"私有声明 + 不实现"：错误信息更清晰（直接提示"deleted function"而非"private within this context"），且即使类的成员函数中误用也会被编译器拦截——传统的私有声明允许类内部访问。
