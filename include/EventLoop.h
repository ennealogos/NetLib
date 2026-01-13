# pragma once

class Channel;
class Poller;

class EventLoop: noncopyable {
public:
using Functor = std::function<void()>;

    EventLoop();
    ~EventLoop();

    // Channel 会调用这两个方法，暂时只声明它们
    void updateChannel(Channel* channel);
    void removeChannel(Channel* channel);

    bool isInLoopThread() const { return true; } // 假装都在当前线程

};