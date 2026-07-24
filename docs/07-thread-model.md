# 07 — 线程模型

## 概述

NetLib 的线程模型基于 **"One Loop Per Thread"** 原则。这组模块提供了线程池、线程封装和同步原语。

## 模块组成

| 模块 | 职责 |
|------|------|
| `EventLoopThread` | 封装一个运行 EventLoop 的线程 |
| `EventLoopThreadPool` | 管理多个 EventLoopThread 的线程池 |
| `Thread` | 底层线程封装 |
| `CountDownLatch` | 线程同步原语 |
| `CurrentThread` | 当前线程信息（TID、名称等） |

## EventLoopThread

```cpp
class EventLoopThread : noncopyable {
public:
    using ThreadInitCallback = std::function<void(EventLoop*)>;

    EventLoopThread(const ThreadInitCallback& cb = ThreadInitCallback(),
                    const std::string& name = std::string());

    EventLoop* startLoop();  // 启动线程，返回 EventLoop 指针

private:
    void threadFunc();       // 线程入口函数
    EventLoop* loop_;
    Thread thread_;
    std::mutex mutex_;
    std::condition_variable cond_;
    ThreadInitCallback callback_;
};
```

### 启动流程

```cpp
EventLoop* EventLoopThread::startLoop() {
    thread_.start();  // 创建线程，执行 threadFunc()

    // 等待 threadFunc 创建好 EventLoop
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (loop_ == nullptr) {
            cond_.wait(lock);  // 等待通知
        }
    }
    return loop_;
}

void EventLoopThread::threadFunc() {
    EventLoop loop;

    if (callback_) {
        callback_(&loop);
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        loop_ = &loop;
        cond_.notify_one();  // 通知 startLoop()
    }

    loop.loop();  // 进入事件循环

    // loop() 返回后
    std::lock_guard<std::mutex> lock(mutex_);
    loop_ = nullptr;
}
```

**同步机制**：使用条件变量（`condition_variable`）确保 `startLoop()` 在 EventLoop 创建完成后才返回。

## EventLoopThreadPool

```cpp
class EventLoopThreadPool : noncopyable {
public:
    EventLoopThreadPool(EventLoop* baseLoop, const std::string& name);

    void setThreadNum(int numThreads);
    void start(const ThreadInitCallback& cb);
    EventLoop* getNextLoop();  // 轮询获取下一 EventLoop
    std::vector<EventLoop*> getAllLoops();

private:
    EventLoop* baseLoop_;
    std::string name_;
    int numThreads_;
    int next_;  // 轮询计数器
    std::vector<std::unique_ptr<EventLoopThread>> threads_;
    std::vector<EventLoop*> loops_;
};
```

### getNextLoop() — 轮询分配

```cpp
EventLoop* EventLoopThreadPool::getNextLoop() {
    EventLoop* loop = baseLoop_;  // 默认返回 baseLoop

    if (!loops_.empty()) {
        // 轮询（round-robin）
        loop = loops_[next_];
        ++next_;
        if (static_cast<size_t>(next_) >= loops_.size()) {
            next_ = 0;
        }
    }
    return loop;
}
```

**分配策略**：
- `numThreads == 0`：所有连接在 `baseLoop_` 上处理（单线程模式）
- `numThreads > 0`：新连接通过轮询均匀分配到各 subLoop

---

## Thread

```cpp
class Thread : noncopyable {
public:
    using ThreadFunc = std::function<void()>;

    explicit Thread(ThreadFunc, const std::string& name = std::string());
    ~Thread();

    void start();
    int join();

    bool started() const;
    pid_t tid() const;
    const std::string& name() const;
    static int numCreated();

private:
    bool started_;
    bool joined_;
    pthread_t pthreadId_;
    pid_t tid_;
    ThreadFunc func_;
    std::string name_;
    static std::atomic<int> numCreated_;
};
```

**底层实现**：使用 `pthread_create()` 创建线程，`pthread_join()` 等待结束。

---

## CountDownLatch

```cpp
class CountDownLatch : noncopyable {
public:
    explicit CountDownLatch(int count);

    void wait();       // 阻塞直到 count_ == 0
    void countDown();  // count_--，若为 0 则唤醒等待者

private:
    std::mutex mutex_;
    std::condition_variable cond_;
    int count_;
};
```

**用途**：确保主线程在其他线程初始化完成后再继续执行。

---

## CurrentThread

```cpp
namespace CurrentThread {
    // 线程局部存储
    extern __thread int t_cachedTid;         // 缓存的线程 ID
    extern __thread char t_tidString[32];    // 线程 ID 字符串
    extern __thread int t_tidStringLength;
    extern __thread const char* t_threadName;

    void cacheTid();                         // 缓存当前线程 ID

    inline int tid() {
        if (__builtin_expect(t_cachedTid == 0, 0)) {
            cacheTid();
        }
        return t_cachedTid;
    }
}
```

**优化**：`tid()` 使用 `__thread` 缓存线程 ID，避免频繁系统调用 `syscall(SYS_gettid)`。

**`__builtin_expect`**：编译优化提示，告诉编译器 `t_cachedTid == 0` 这个条件大概率不成立，优化分支预测。

## 设计要点

1. **One Loop Per Thread**：每个 EventLoop 独占一个线程，避免锁竞争
2. **条件变量同步**：确保 EventLoop 线程完成初始化后才被外部使用
3. **轮询负载均衡**：简单有效的连接分配策略
4. **线程 ID 缓存**：减少系统调用开销
5. **线程命名**：便于调试时通过 `top -H` 或 gdb 识别线程
