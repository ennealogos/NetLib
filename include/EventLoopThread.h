#pragma once

#include "noncopyable.h"
#include "Thread.h"

#include <string>
#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>

class EventLoop;

class EventLoopThread: noncopyable {
public:
    using ThreadInitCallback = std::function<void(EventLoop*)>;

    EventLoopThread(const ThreadInitCallback& cb = ThreadInitCallback(), const std::string& name = std::string());
    ~EventLoopThread();

    EventLoop* startLoop();

    // 请求 loop 退出并等待线程结束；可重复调用
    // 注意：不要在该 loop 自己的线程里调用（join 自己会死锁）
    void quit();

private:
    void threadFunc();

    Thread thread_;
    ThreadInitCallback callback_;
    std::mutex mutex_;
    std::condition_variable condition_;
    EventLoop* loop_;
    // EventLoop 由本对象持有，线程退出后仍然存活到 EventLoopThread 析构，
    // 便于 RpcProvider 等在 join 之后安全地做资源清理。
    std::unique_ptr<EventLoop> loopOwner_;
    bool exiting_;
    bool joined_;
};