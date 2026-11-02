# 一、事件驱动核心 (EventLoop / Poller / Channel)

## (一)、 主要功能

这三个模块共同构成了 NetLib 的 Reactor 心脏。它们的分工如下：

- **Poller**：对操作系统 I/O 多路复用机制（epoll / poll）的面向对象封装。向上提供统一的 `poll(activeChannels)` 接口，向下直接调用 `epoll_wait` / `epoll_ctl`。在编译期通过工厂方法自动选择最优实现（Linux 上默认 epoll），业务代码完全不感知底层是 epoll 还是 poll。
- **Channel**：一个文件描述符（fd）、其上感兴趣的事件（读/写/错误）、以及事件发生时的回调函数——三者的**绑定体**。每个 Channel 只属于一个 EventLoop，它不拥有 fd 的所有权（fd 由 Socket/Acceptor/TcpConnection 持有），只负责"代理"这个 fd 在 epoll 中的注册和事件分发。
- **EventLoop**：**Reactor 调度器**——一个线程独占一个 EventLoop，循环执行 `poll() → 事件分发 → 执行跨线程任务`。它是整个网络库的执行引擎：TcpServer 的 accept 事件、TcpConnection 的读写事件、上层跨线程投递的回调任务，全部经由 EventLoop 调度到正确的线程执行。

从全局视角看，这三个模块的协作形成了 NetLib 的**事件驱动总线**：Poller 负责"等待"，Channel 负责"翻译"，EventLoop 负责"调度"。

## (二)、 整个运行流程

### 1. 从 socket 到 Channel 的注册过程

当一个 TCP 连接建立时（无论是 listen fd 还是 accept 得到的 client fd），它的生命周期经历以下注册流程：

```
Socket 创建 (非阻塞, SOCK_NONBLOCK)
    │
    ▼
Channel 构造（绑定 fd 和 EventLoop）
    │  Channel(EventLoop* loop, int fd)
    │  初始状态: events_ = 0, index_ = -1 (未加入 epoll)
    ▼
Channel::enableReading()
    │  events_ |= kReadEvent
    │  update() → loop->updateChannel(channel) → poller->updateChannel(channel)
    ▼
EPollPoller::updateChannel()
    │  index_ == -1 ?
    │    YES → epoll_ctl(EPOLL_CTL_ADD) → index_ = kAdded(1)
    │    NO  → epoll_ctl(EPOLL_CTL_MOD)
    ▼
fd 正式被 epoll 监听
```

**`index_` 的三态机制**：Channel 用一个 `index_` 成员标记自己在 epoll 中的状态——`-1`（kNew，从未添加）、`1`（kAdded，已在 epoll 中）、`2`（kDeleted，已删除）。每次调用 `update()` 时，Poller 根据 `index_` 决定是 `EPOLL_CTL_ADD` 还是 `EPOLL_CTL_MOD`，避免无效的 epoll_ctl 调用。

### 2. EventLoop 主循环的完整周期

每一轮循环执行三个动作，严格顺序：

```
while (!quit_) {
    activeChannels_.clear();

    // ① poll：阻塞等待 I/O 事件，返回活跃 Channel 列表
    Timestamp receiveTime = poller_->poll(timeoutMs_, &activeChannels_);

    // ② 事件分发：遍历活跃 Channel，逐一调用 handleEvent
    for (Channel* channel : activeChannels_) {
        channel->handleEvent(receiveTime);
    }

    // ③ 执行跨线程任务：处理其他线程投递到 pendingFunctors_ 的回调
    doPendingFunctors();
}
```

**① poll 阶段**：调用 `epoll_wait`（或 `poll`），阻塞等待内核通知"哪些 fd 上有事件发生"。阻塞超时时间可配置，默认 10 秒。返回的活跃 Channel 列表中，每个 Channel 携带了 `revents_`（实际发生的事件类型，如 `EPOLLIN` / `EPOLLOUT` / `EPOLLERR`）。

**② 事件分发阶段**：遍历活跃 Channel，调用 `channel->handleEvent(receiveTime)`。handleEvent 内部根据 `revents_` 的位掩码，依次触发：
- `revents_ & EPOLLIN` → `readCallback_`（由 TcpConnection 设为 `handleRead`，读 socket 数据）
- `revents_ & EPOLLOUT` → `writeCallback_`（由 TcpConnection 设为 `handleWrite`，继续发送 outputBuffer 中剩余数据）
- `revents_ & (EPOLLERR | EPOLLHUP)` → `closeCallback_` 或 `errorCallback_`

**③ 跨线程任务阶段**：`doPendingFunctors()` 将 `pendingFunctors_` 队列中的所有回调取出并逐一执行。这是跨线程通信的关键——任何线程都可以通过 `loop->runInLoop(cb)` 或 `loop->queueInLoop(cb)` 将任务安全地投递到 EventLoop 所在线程执行。

### 3. 跨线程唤醒机制（wakeupFd）

当其他线程调用 `queueInLoop(cb)` 时，如果当前不在目标线程中，需要**唤醒**被 `poll()` 阻塞的目标线程。NetLib 使用 Linux 的 `eventfd` 实现：

```
线程 A（非 EventLoop 线程）:
    loop->queueInLoop(cb)
        → pendingFunctors_.push_back(cb)
        → loop->wakeUp() → ::write(wakeupFd_, &one, 8)

线程 B（EventLoop 线程，正阻塞在 poll）:
    epoll_wait 被 wakeupFd 上的事件唤醒
    → activeChannels_ 包含 wakeupChannel_
    → wakeupChannel_->handleEvent() → EventLoop::handleWakeupRead()
        → ::read(wakeupFd_, &buf, 8)  // 把 eventfd 里的数据读走（重置为未触发状态）
    → doPendingFunctors() → 执行 cb
```

`wakeupFd_`（一个 `eventfd`）被包装在 `wakeupChannel_` 中，注册到 epoll。向 eventfd 写入 8 字节即可触发 epoll 的读事件，从而唤醒阻塞线程。唤醒后立即读取这 8 字节以重置 eventfd，否则下一轮 poll 会立刻再次返回。

### 4. EPollPoller 的底层实现

```cpp
// 构造函数：创建 epoll 实例
epollfd_ = ::epoll_create1(EPOLL_CLOEXEC);

// poll()：等待事件
int numEvents = ::epoll_wait(epollfd_, events_.data(), events_.size(), timeoutMs);
fillActiveChannel(numEvents, activeChannels);  // 将 epoll_event 转为 Channel*

// updateChannel()：注册/修改监听
::epoll_ctl(epollfd_, operation, channel->fd(), &event);
```

`fillActiveChannel` 的核心工作是遍历 `epoll_wait` 返回的 `epoll_event` 数组，通过 `event.data.ptr`（存储 Channel*）找回对应的 Channel 对象，并将 `event.events` 设置到 Channel 的 `revents_` 中：

```cpp
void fillActiveChannel(int numEvents, ChannelList* activeChannels) {
    for (int i = 0; i < numEvents; ++i) {
        Channel* channel = static_cast<Channel*>(events_[i].data.ptr);
        channel->set_revents(events_[i].events);
        activeChannels->push_back(channel);
    }
}
```

**关键设计**：`epoll_event.data.ptr` 存储的是 `Channel*`。这样在 `epoll_wait` 返回后，可以**无查找地**直接从事件结构体中获取 Channel 指针——不需要从 fd 反查 map，O(1) 直接拿到目标对象。

### 5. Channel 的 tie() 保护机制

```cpp
void Channel::tie(const std::shared_ptr<void>& obj) {
    tie_ = obj;
    tied_ = true;
}
```

当 TcpConnection 创建 Channel 时，会调用 `channel->tie(shared_from_this())`。在 `handleEvent` 内部：

```cpp
void Channel::handleEventWithGuard(const Timestamp& time) {
    // 尝试将 weak_ptr 提升为 shared_ptr
    std::shared_ptr<void> guard = tie_.lock();
    if (guard) {
        handleEvent(time);  // 对象还活着，安全处理
    }
    // guard 提升失败 → 对象已析构 → 安全跳过
}
```

如果 TcpConnection 在事件到达前已被销毁，`tie_.lock()` 返回空，事件处理被安全跳过——避免了回调执行时访问已析构对象的悬垂指针问题。

## (三)、 核心优化特性

**1. 编译期选择最优 I/O 复用后端**

`Poller::newDefaultPoller()` 在编译期根据平台选择 EPollPoller 或 PollPoller，通过工厂方法返回 `unique_ptr<Poller>`。上层 EventLoop 只依赖 `Poller` 抽象接口，完全不需要知道底层是 epoll 还是 poll。epoll 的 O(1) 事件就绪通知和边缘触发模式，相比 poll 的 O(n) 线性扫描，在大并发场景下性能差距可达数量级。

**2. epoll_event.data.ptr 的零查找设计**

在 `EPollPoller::updateChannel()` 中，将 `Channel*` 直接存入 `epoll_event.data.ptr`。当 `epoll_wait` 返回时，通过指针直接获取 Channel 对象，无需在 `std::map<int, Channel*>` 中按 fd 二次查找。这一设计消除了从"就绪 fd"到"事件处理对象"之间的映射查找开销。

**3. eventfd 的无锁唤醒**

使用 Linux 特有的 `eventfd`（而非传统的 pipe）作为唤醒机制。eventfd 相比 pipe 的优势是：只需一个 fd（pipe 需要两个），内核开销更小（无需分配 pipe 缓冲区），语义更纯粹（就是一个"计数器 + 通知"）。8 字节的读写是固定开销，不会因为多次写入而累积。

**4. 跨线程任务的批量执行**

`doPendingFunctors()` 使用 `swap` 将 `pendingFunctors_` 的内容一次性交换到栈上的局部 vector，然后遍历执行。这样做有两个好处：减小了持锁时间（只在 swap 时加锁），避免了在执行回调期间持有锁导致的死锁风险（因为回调中可能再次调用 `queueInLoop`）。

**5. Channel 的感兴趣事件位掩码**

读写事件的注册和取消通过位操作（`events_ |= kReadEvent`、`events_ &= ~kReadEvent`）完成，而非 set/unset 标志变量。这使得"同时关注读和写"只需一次 `epoll_ctl(EPOLL_CTL_MOD)` 即可更新——`epoll_ctl` 更新的是整个 events 掩码，而非单独增删某个事件。Channel 内部只负责拼出正确的掩码，由 Poller 统一提交。

**6. index_ 三态避免冗余 epoll_ctl**

Channel 用 `index_` 跟踪自己在 epoll 中的添加状态。每次 `update()` 时，Poller 检查 `index_`：若为 -1 说明从未添加，执行 `EPOLL_CTL_ADD`；若为 1 说明已存在，执行 `EPOLL_CTL_MOD`。这种状态缓存避免了每次都走 `EPOLL_CTL_MOD` 路径（对新 fd 会失败），也避免了"先 DEL 再 ADD"的双重系统调用开销。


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

**唤醒方式**：
```cpp
// 使用 eventfd(2) — 专为事件通知设计的系统调用
wakeupFd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
```

- **eventfd**：比 pipe 更高效（无需分配缓冲区，内核开销更小）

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
2. **eventfd 唤醒**：使用 Linux eventfd 系统调用实现高效的跨线程唤醒
3. **swap 技巧**：回调队列的 swap 模式是高性能网络库的常见做法（muduo、Netty 等都用此模式）
4. **poll 超时**：10 秒的 poll 超时保证即使没有事件也能定期处理 `pendingFunctors_`

## 与 httpserver 的互动

`httpserver` 的 `HttpServer` 构造时需要传入一个 `EventLoop*`（baseLoop），作为主 Reactor。所有 HTTP 请求处理都在该 EventLoop 或其线程池中的子 EventLoop 上完成。
