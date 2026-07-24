# 01 — EventLoop 事件循环

## 概述

`EventLoop` 是 NetLib 的 **Reactor 核心调度器**。每个线程最多拥有一个 EventLoop，它负责：
- 调用 `Poller::poll()` 阻塞等待 I/O 事件
- 将就绪事件分发给对应的 `Channel`
- 管理跨线程回调队列

## 类设计

```cpp
class EventLoop : noncopyable {
public:
    EventLoop();
    ~EventLoop();

    void loop();                          // 启动事件循环（阻塞）
    void quit();                          // 退出循环
    void wakeUp();                        // 唤醒 poll 阻塞

    // 跨线程任务调度
    void runInLoop(Functor cb);           // 在本线程则立即执行，否则入队
    void queueInLoop(Functor cb);         // 入队 + 必要时唤醒
    bool isInLoopThread() const;          // 检查当前线程是否为此 loop 的线程

    // Channel 管理（委托给 Poller）
    void updateChannel(Channel*);
    void removeChannel(Channel*);
    bool hasChannel(Channel*);

    void assertInLoopThread();            // 调试断言

private:
    void doPendingFunctors();             // 执行回调队列
};
```

## One Loop Per Thread 机制

```cpp
__thread EventLoop* t_loopInThisThread = nullptr;  // 线程局部存储

EventLoop::EventLoop()
    : tid_(CurrentThread::tid())  // 记录创建线程的 TID
{
    if (t_loopInThisThread) {
        // 一个线程只能有一个 EventLoop
        LOG_FATAL << "Another EventLoop exists in this thread";
    }
    t_loopInThisThread = this;
}
```

**关键约束**：每个线程最多一个 EventLoop。通过 `__thread` 线程局部变量 `t_loopInThisThread` 强制执行。

## 主循环实现

```cpp
void EventLoop::loop() {
    assertInLoopThread();
    looping_ = true;
    quit_ = false;

    while (!quit_) {
        activeChannels_.clear();
        pollReturnTime_ = poller_->poll(timeoutMs_, &activeChannels_);

        // 分发事件
        for (Channel* channel : activeChannels_) {
            channel->handleEvent(pollReturnTime_);
        }

        // 执行跨线程回调
        doPendingFunctors();
    }
    looping_ = false;
}
```

**循环流程**：
1. `poll()` 阻塞等待，返回就绪的 Channel 列表
2. 遍历 activeChannels，调用 `handleEvent()` 分发事件
3. 执行跨线程任务队列 `pendingFunctors_`

## 跨线程回调队列

### 实现

```cpp
void EventLoop::doPendingFunctors() {
    callingPendingFunctors_ = true;
    std::vector<Functor> functors;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        functors.swap(pendingFunctors_);  // 交换后立即释放锁
    }  // 锁在此析构

    for (auto functor : functors) {
        functor();  // 在无锁状态下执行回调
    }

    callingPendingFunctors_ = false;
}
```

**关键设计**：
- **swap 技巧**：用 `swap` 取出队列内容后立即释放锁，在无锁状态下执行回调
- **减小锁竞争**：回调执行期间不持有锁，其他线程可以继续 `queueInLoop`
- **`callingPendingFunctors_` 标志**：防止回调中的 `queueInLoop` 产生不必要的唤醒

### 唤醒机制

```cpp
void EventLoop::wakeUp() {
    uint64_t one = 1;
    ssize_t n = ::write(wakeupFd_, &one, sizeof(one));
    // ...
}
```

**为什么需要唤醒？**
当其他线程通过 `queueInLoop` 添加回调时，EventLoop 可能正阻塞在 `epoll_wait` 中。写入 `wakeupFd_` 让 `epoll_wait` 立即返回，从而执行新加入的回调。

**平台适配**：
```cpp
// Linux: 使用 eventfd(2) — 专为事件通知设计的系统调用
#ifdef __linux__
    wakeupFd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
// 其他平台: 使用 pipe(2) — 更通用的方案
#else
    ::pipe(wakeupFds_);
#endif
```

- **eventfd**：Linux 特有，比 pipe 更高效（无需分配缓冲区，内核开销更小）
- **pipe**：跨平台后备，兼容 macOS 等系统

## 公共 API 详解

| 方法 | 行为 |
|------|------|
| `loop()` | 阻塞循环，直到 `quit()` 被调用 |
| `quit()` | 设置退出标志。若非 loop 线程调用，先 `wakeUp()` |
| `wakeUp()` | 向 wakeupFd 写入 8 字节，唤醒 poll 阻塞 |
| `runInLoop(cb)` | 若在 loop 线程 → 立即执行；否则 → `queueInLoop` |
| `queueInLoop(cb)` | 将回调入队 + 必要时唤醒 |
| `isInLoopThread()` | `return tid_ == CurrentThread::tid()` |

### `quit()` 的线程安全

```cpp
void EventLoop::quit() {
    quit_ = true;
    if (!isInLoopThread()) {
        wakeUp();  // 如果从其他线程调用，唤醒 loop 让它检查 quit_ 标志
    }
}
```

## 架构决策

1. **One Loop Per Thread**：简化并发模型——EventLoop 的所有操作都在同一线程中，无需额外同步
2. **平台抽象**：`eventfd` vs `pipe` 通过 `#ifdef` 编译时选择
3. **swap 技巧**：回调队列的 swap 模式是高性能网络库的常见做法（muduo、Netty 等都用此模式）
4. **poll 超时**：10 秒的 poll 超时保证即使没有事件也能定期处理 `pendingFunctors_`

## 与 httpserver 的互动

`httpserver` 的 `HttpServer` 构造时需要传入一个 `EventLoop*`（baseLoop），作为主 Reactor。所有 HTTP 请求处理都在该 EventLoop 或其线程池中的子 EventLoop 上完成。
