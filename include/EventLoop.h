# pragma once

#include "noncopyable.h"

#include <functional>
#include <memory>
#include <atomic>
#include <mutex>
#include <vector>
#include <sys/types.h>

class Channel;
class Poller;
class Timestamp;
class Poller;

/*
one loop per thread
*/

class EventLoop: noncopyable {
public:
using Functor = std::function<void()>;

    EventLoop();
    ~EventLoop();

    //开始循环
    void loop();
    //退出循环
    void quit();

    //唤醒被阻塞的IO线程
    void wakeUp();

    //在绑定的线程中执行回调函数
    void runInLoop(Functor cb);
    //提供给上层线程将回调函数放入pendingFunctors_中
    void queueInLoop(Functor cb);

    // Channel 会调用这两个方法，暂时只声明它们
    void updateChannel(Channel* channel);
    void removeChannel(Channel* channel);

    //每个loop对象都与一个进程绑定
    bool isInLoopThread() const; // 当前线程是否为Loop所在的进程

private:
#ifdef __linux__
    int createEventfd();
#else
    int createWakeupPipe();
#endif
    void handleWakeupRead(Timestamp);
    void doPendingFunctors();

    using ChannelList = std::vector<Channel*>; 
    ChannelList activeChannels_;
    std::unique_ptr<Poller> poller_;
    int wakeupFd_;         // 唤醒 fd（Linux: eventfd, macOS: pipe[0]）
#ifdef __linux__
    // Linux 上 eventfd 的读写是同一个 fd
#else
    int wakeupWriteFd_;    // macOS 上 pipe 的写端，用于 wakeUp() 写入
#endif
    std::unique_ptr<Channel> wakeupChannel_;
    std::atomic<bool> quit_;
    std::atomic<bool> looping_;
    const pid_t tid_; //EventLoop绑定的线程id

    //主线程收到新连接后，需要分发给子线程，但不能直接操作子线程EventLoop对象
    //会通过一个回调函数来实现，这个回调函数放在pendingFunctors_中
    using FunctorQueue = std::vector<Functor>;
    FunctorQueue pendingFunctors_;
    std::mutex mutex_;
    const int timeoutMs_;
    std::atomic<bool> callingPendingFunctors_; //当前线程是否有需要执行的回调函数
};