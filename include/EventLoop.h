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
    int createEventfd();
    void handleEventfdRead(Timestamp);
    void doPendingFunctors();

    using ChannelList = std::vector<Channel*>; 
    ChannelList activeChannels_;
    std::unique_ptr<Poller> poller_;
    const int eventfd_; //封装在wakeUpdaChannel中的fd，这里方便其余函数使用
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