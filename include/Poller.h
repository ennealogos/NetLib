#pragma once

#include <vector>
#include <map>

#include "Timestamp.h"
#include "noncopyable.h"

//前置声明
class Channel;
class EventLoop;

class Poller: noncopyable {
public:
    using ChannelList = std::vector<Channel*>;

    //构造与析构
    Poller(EventLoop* loop);
    virtual ~Poller()=default;

    //监听是否有事件发生，相当于epoll_wait，当有事件发生，返回发生事件的Channel以及发生的时间
    virtual Timestamp poll(int timeoutMs, ChannelList* activeChannels)=0;
    virtual void updateChannel(Channel*)=0;
    virtual void removeChannel(Channel*)=0;

    //判断Channel是否已经加入epoll中
    bool hasChannel(Channel*) const;

    //提供给EventLoop获取默认IO多路复用的具体实现
    static Poller* newDefaultPoller(EventLoop*);

protected:
    //socketfd到Channel的映射，因为epoll_wait等函数返回的只是socketfd
    using ChannelMap = std::map<int, Channel*>;
   ChannelMap channels_;
private:
    EventLoop* ownerLoop_;
};