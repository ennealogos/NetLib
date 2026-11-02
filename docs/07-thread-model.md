# 五、多线程模型 (EventLoopThread / ThreadPool / Thread)

## (一)、 主要功能

这组模块将 NetLib 从"单线程 Reactor"扩展为"多线程主从 Reactor"，使网络库能够利用多核 CPU 线性提升吞吐量。核心组件包括：

- **Thread**：对 POSIX 线程（`pthread_create`/`pthread_join`）的 RAII 封装。线程启动后记录 TID、线程名和全局创建计数。
- **EventLoopThread**：将一个线程和一个 EventLoop **绑定**为一个不可分割的单元。调用 `startLoop()` 启动线程并在其中创建 EventLoop，线程进入 `loop()` 事件循环直到主动退出。提供条件变量同步，确保调用方在 EventLoop 创建完成后才拿到指针。
- **EventLoopThreadPool**：管理多个 EventLoopThread 的**线程池**。TcpServer 通过它获取 subLoop 来分配新连接。核心接口 `getNextLoop()` 使用轮询（round-robin）将连接均匀分配到各线程。
- **CountDownLatch**：一次性线程同步原语。主线程等待直到 count 个线程全部完成初始化。
- **CurrentThread**：线程局部存储的线程信息缓存（TID、线程名），避免频繁系统调用。

从全局视角看，这组模块实现了 NetLib 最重要的架构承诺——**"One Loop Per Thread"**。每个 EventLoop 线程是独立的调度单元：有自己的 epoll 实例、自己的活跃连接集合、自己的 `pendingFunctors_` 队列。线程之间不共享 EventLoop 状态，通过 `runInLoop`/`queueInLoop` 进行显式的跨线程任务传递。这意味着**在 EventLoop 线程内部执行的代码天然是线程安全的，不需要任何锁**。

## (二)、 整个运行流程

### 1. 从单线程到多线程：TcpServer 的角色转换

```
用户调用 server.setThreadNum(4)
    → threadPool_->setThreadNum(4)  // 只是记录数字，尚未创建线程

server.start()
    ├─ threadPool_->start(threadInitCallback_)   // 实际创建线程
    │    ├─ for (i = 0; i < 4; ++i) {
    │    │    threads_.push_back(new EventLoopThread(cb, name));
    │    │    loops_.push_back(threads_[i]->startLoop());  // 阻塞等待
    │    │  }
    │    └─ 4 个线程已各就各位，各有一个 EventLoop 在 loop() 中运行
    │
    └─ baseLoop_->runInLoop(acceptor_->listen())  // 启动监听

此后每个新连接：
    EventLoop* subLoop = threadPool_->getNextLoop();  // 轮询
    → subLoop 处理 conn 的所有后续 I/O
```

### 2. EventLoopThread 的启动同步

```cpp
EventLoop* EventLoopThread::startLoop() {
    thread_.start();  // 创建线程，进入 threadFunc()

    // 阻塞等待 threadFunc 创建好 EventLoop
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (loop_ == nullptr) {
            cond_.wait(lock);  // ★ 等通知
        }
    }
    return loop_;  // 保证 loop_ 已非空
}

void EventLoopThread::threadFunc() {
    EventLoop loop;  // 在线程栈上创建

    if (callback_) { callback_(&loop); }  // 用户初始化回调

    {
        std::lock_guard<std::mutex> lock(mutex_);
        loop_ = &loop;
        cond_.notify_one();  // ★ 通知 startLoop()：我准备好了
    }

    loop.loop();  // ★ 进入事件循环，直到 quit()

    std::lock_guard<std::mutex> lock(mutex_);
    loop_ = nullptr;  // 标记为停止
}
```

**两阶段启动**是关键设计——第一阶段阻塞在 `startLoop()` 中等待 EventLoop 创建，第二阶段返回可靠的 `EventLoop*` 给线程池。这保证了在 `TcpServer::start()` 返回后，所有 subLoop 都已经就绪。

### 3. 连接分配的轮询策略

```cpp
EventLoop* EventLoopThreadPool::getNextLoop() {
    EventLoop* loop = baseLoop_;
    if (!loops_.empty()) {
        loop = loops_[next_];
        ++next_;
        if (static_cast<size_t>(next_) >= loops_.size()) {
            next_ = 0;  // 回到第一个
        }
    }
    return loop;
}
```

- `numThreads == 0`（默认）：不创建子线程，所有连接在 `baseLoop_` 上处理——单线程 Reactor
- `numThreads > 0`：创建 N 个子线程，连接按 0→1→2→...→N-1→0→... 轮询分配

连接 1 → subLoop[0]，连接 2 → subLoop[1]，...，连接 N+1 → subLoop[0]。对于典型的长时间保持连接（如 HTTP Keep-Alive），轮询可以做到统计意义上的负载均衡。

### 4. CurrentThread 的 TID 缓存

```cpp
namespace CurrentThread {
    extern __thread int t_cachedTid;          // 线程局部 TID 缓存
    extern __thread char t_tidString[32];      // TID 字符串缓存

    void cacheTid() {
        if (t_cachedTid == 0) {
            t_cachedTid = static_cast<pid_t>(::syscall(SYS_gettid));
            // ... 格式化到 t_tidString ...
        }
    }

    inline int tid() {
        if (__builtin_expect(t_cachedTid == 0, 0)) {  // 分支预测：通常已缓存
            cacheTid();
        }
        return t_cachedTid;
    }
}
```

`__thread` 存储使每个线程有自己的一份 TID 副本，首次调用 `tid()` 时通过 `syscall(SYS_gettid)` 获取并缓存，后续调用直接返回缓存的整数值。`__builtin_expect` 告诉编译器"t_cachedTid == 0 几乎不会发生"，优化分支预测。

## (三)、 核心优化特性

**1. One Loop Per Thread 的无锁并发**

每个 EventLoop 线程拥有独立的事件循环、独立的 epoll 实例、独立的活跃 Channel 列表。线程之间唯一的通信渠道是 `runInLoop`/`queueInLoop`——将任务投递到目标线程的 `pendingFunctors_` 队列，由目标线程在自身循环中安全取出执行。这个模型消除了传统多线程服务器中无处不在的锁——连接管理、数据收发、定时器全部在单线程内闭环。

**2. Round-Robin 的零状态负载均衡**

`getNextLoop()` 的轮询策略不需要维护每个线程的连接数或负载状态——只用一个原子计数器 `next_` 递增取模。统计上，足够多的连接会自然均匀分布。这种"无状态轮询"比"最少连接数"等复杂策略开销更低，且对大多数场景（连接处理时间相近）效果相当。

**3. condition_variable 的启动屏障**

`EventLoopThread::startLoop()` 使用条件变量等待子线程的 EventLoop 创建完成才返回。这保证了调用方拿到的 `EventLoop*` 是绝对有效的——不存在"线程还在初始化就被主线程使用"的竞态。这是典型的"happens-before"保证：子线程中 `loop_ = &loop`（写入）happens-before 主线程中 `return loop_`（读取），因为条件变量的 `notify → wait` 建立了同步关系。

**4. `__thread` TID 缓存的系统调用消除**

`CurrentThread::tid()` 在日志系统（每条日志都记录线程 ID）和调试断言中被频繁调用。通过 `__thread` 缓存 TID，将原本每次需要 `syscall(SYS_gettid)` 的系统调用替换为一次线程局部变量的读操作——从微秒级降到纳秒级。`__builtin_expect` 的分支预测提示进一步减少了 CPU 流水线停顿。

**5. 线程池的启动顺序保证**

`EventLoopThreadPool::start()` 使用 `CountDownLatch` 或逐个 `startLoop()` 等待（取决于实现），确保所有线程启动完毕后才返回。TcpServer 在 `start()` 中先启动线程池再 listen——这保证了当第一个连接到来时，所有 subLoop 都已准备就绪，不会出现"连接分配到一个尚未创建的线程"的问题。

**`__builtin_expect`**：编译优化提示，告诉编译器 `t_cachedTid == 0` 这个条件大概率不成立，优化分支预测。

## 设计要点

1. **One Loop Per Thread**：每个 EventLoop 独占一个线程，避免锁竞争
2. **条件变量同步**：确保 EventLoop 线程完成初始化后才被外部使用
3. **轮询负载均衡**：简单有效的连接分配策略
4. **线程 ID 缓存**：减少系统调用开销
5. **线程命名**：便于调试时通过 `top -H` 或 gdb 识别线程
