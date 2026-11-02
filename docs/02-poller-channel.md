# 已合并 → 01-eventloop.md

Poller（epoll/poll I/O 多路复用）和 Channel（fd + events + callbacks）已合并到 **[事件驱动核心](01-eventloop.md)** 文档中。

EventLoop、Poller、Channel 三者构成了 NetLib 的 Reactor 心脏，在同一文档中阅读它们的协作关系更为完整。
    int numEvents = ::epoll_wait(epollfd_, &*events_.begin(),
                                  events_.size(), timeoutMs);
    int savedErrno = errno;
    Timestamp now(Timestamp::now());

    if (numEvents > 0) {
        fillActiveChannel(numEvents, activeChannels);
        if (numEvents == events_.size())  // 按需扩容
            events_.resize(events_.size() * 2);
    }

    return now;
}
```

**关键细节**：
- `events_.size()` 动态扩容：当返回事件数等于数组容量时，下次扩容 2 倍
- 通过 `data.ptr` 获取 Channel 指针

### 事件分发

```cpp
void EPollPoller::fillActiveChannel(int numEvents, ChannelList* activeChannels) {
    for (int i = 0; i < numEvents; ++i) {
        Channel* channel = static_cast<Channel*>(events_[i].data.ptr);
        channel->set_revents(events_[i].events);  // 存储就绪事件
        activeChannels->push_back(channel);
    }
}
```

**epoll 的 `data.ptr` 机制**：在 `epoll_ctl(ADD/MOD)` 时将 Channel 指针存入 `epoll_event.data.ptr`，`epoll_wait` 返回时直接取出，避免了 fd → Channel 的查找开销（O(1) 而非 O(log n)）。

### updateChannel 实现

```cpp
void EPollPoller::updateChannel(Channel* channel) {
    int index = channel->index();
    if (index == kNew || index == kDeleted) {
        // 新增：epoll_ctl(ADD)
        int fd = channel->fd();
        if (index == kNew) channels_[fd] = channel;
        update(EPOLL_CTL_ADD, channel);
        channel->set_index(kAdded);
    } else {
        // 修改：epoll_ctl(MOD) 或 DEL
        if (channel->isNoneEvent()) {
            update(EPOLL_CTL_DEL, channel);
            channel->set_index(kDeleted);
        } else {
            update(EPOLL_CTL_MOD, channel);
        }
    }
}
```

**状态转换**：
```
kNew (-1)  ──ADD──►  kAdded (1)  ──DEL──►  kDeleted (2)
                       ▲  │                    │
                       │  └──MOD──             │
                       └───────────────────────┘
                              ADD
```

---

## PollPoller（poll）

### 核心实现

```cpp
class PollPoller : public Poller {
    using PollFdList = std::vector<struct pollfd>;
    PollFdList pollfds_;
};
```

### removeChannel 的 O(1) 技巧

```cpp
void PollPoller::removeChannel(Channel* channel) {
    int idx = channel->index();  // Channel 在 pollfds_ 中的位置
    // O(1) 删除：与最后一个元素交换，然后 pop_back
    if (idx != pollfds_.size() - 1) {
        int lastFd = pollfds_.back().fd;
        std::iter_swap(pollfds_.begin() + idx, pollfds_.end() - 1);
        // 更新被移动 Channel 的索引
        channels_[lastFd]->set_index(idx);
    }
    pollfds_.pop_back();
}
```

**为什么用 swap + pop？**
`std::vector` 中部删除是 O(n)，但末尾删除是 O(1)。通过 swap-and-pop 技巧将删除操作优化为 O(1)。

---

## Channel（事件通道）

### 核心设计

```cpp
class Channel : noncopyable {
public:
    using EventCallback = std::function<void()>;
    using ReadEventCallback = std::function<void(Timestamp)>;

    void handleEvent(Timestamp receiveTime);

    // 事件设置
    void setReadCallback(ReadEventCallback cb);
    void setWriteCallback(EventCallback cb);
    void setCloseCallback(EventCallback cb);
    void setErrorCallback(EventCallback cb);

    // 事件控制
    void enableReading()   { events_ |= kReadEvent;  update(); }
    void disableReading()  { events_ &= ~kReadEvent; update(); }
    void enableWriting()   { events_ |= kWriteEvent; update(); }
    void disableWriting()  { events_ &= ~kWriteEvent; update(); }
    void disableAll()      { events_ = kNoneEvent;   update(); }

    // 所有者保护
    void tie(const std::shared_ptr<void>&);

    int fd() const;
    int events() const;
    void set_revents(int revt) { revents_ = revt; }
    bool isWriting() const;
    bool isReading() const;

private:
    void update();  // → EventLoop::updateChannel → Poller::updateChannel

    const int fd_;
    int events_;     // 关心的事件
    int revents_;    // 就绪的事件（由 Poller 设置）
    int index_;      // 在 Poller 中的索引

    std::weak_ptr<void> tie_;   // 所有者弱引用
    bool tied_;
};
```

### 事件位标志

```cpp
static const int kReadEvent  = EPOLLIN | EPOLLPRI;   // 可读 + 带外数据
static const int kWriteEvent = EPOLLOUT;              // 可写
static const int kNoneEvent  = 0;
```

### 事件分发顺序

```cpp
void Channel::handleEventWithGuard(const Timestamp& time) {
    // 顺序很重要！
    if ((revents_ & EPOLLHUP) && !(revents_ & EPOLLIN))
        closeCallback_();       // 1. 先处理挂断（无数据时）
    if (revents_ & EPOLLERR)
        errorCallback_();       // 2. 错误
    if (revents_ & (EPOLLIN | EPOLLPRI | EPOLLHUP))
        readCallback_(time);    // 3. 可读（含挂断，可能有剩余数据）
    if (revents_ & EPOLLOUT)
        writeCallback_();       // 4. 可写
}
```

**分发顺序的设计原因**：
1. **错误/挂断优先**：如果连接已断开，不应该再尝试读写
2. **读优先于写**：先处理接收到的数据，再发送响应（符合请求-响应模型的自然顺序）

### tie() 所有者保护

```cpp
void Channel::tie(const std::shared_ptr<void>& owner) {
    tie_ = owner;  // 存储 weak_ptr
    tied_ = true;
}

void Channel::handleEvent(Timestamp receiveTime) {
    if (tied_) {
        std::shared_ptr<void> guard = tie_.lock();  // 尝试提升为 shared_ptr
        if (guard) handleEventWithGuard(receiveTime);
    } else {
        handleEventWithGuard(receiveTime);  // 无 tie 则直接处理
    }
}
```

**防止悬空指针**：在 Channel 的回调执行期间，如果 `TcpConnection` 被析构，Channel 的 fd 可能失效。`tie()` 让 Channel 持有一个 `weak_ptr`，在事件处理期间延长所有者（TcpConnection）的生命周期。

## 与其他模块的互动

| 模块 | 互动方式 |
|------|---------|
| `EventLoop` | 拥有 Poller，在 `loop()` 中调用 `poll()` |
| `TcpConnection` | 拥有 Channel，设置四个回调 |
| `Acceptor` | 拥有 listen fd 的 Channel |
