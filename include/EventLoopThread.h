#pragma once

#include "noncopyable.h"
#include "Thread.h"

#include <string>
#include <functional>
#include <mutex>
#include <condition_variable>

class EventLoop;

class EventLoopThread: noncopyable {
public:
    using ThreadInitCallback = std::function<void(EventLoop*)>;

    EventLoopThread(const ThreadInitCallback& cb = ThreadInitCallback(), const std::string& name = std::string());
    ~EventLoopThread();

    EventLoop* startLoop();

private:
    void threadFunc();

    Thread thread_;
    ThreadInitCallback callback_;
    std::mutex mutex_;
    std::condition_variable condition_;
    EventLoop* loop_;
    bool exiting_;
};