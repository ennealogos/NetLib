#pragma once
#include "Poller.h"

#ifdef __linux__
#include <sys/epoll.h>
#endif

class EventLoop;
class Channel;

class EPollPoller: public Poller {
public:
    EPollPoller(EventLoop*);
    ~EPollPoller()override;
    
    //重写基类的虚函数
    Timestamp poll(int timeoutMs, ChannelList* activeChannels);
    void updateChannel(Channel*);
    void removeChannel(Channel*);

private:
#ifdef __linux__
    static const int kInitEventListSize = 16;

    //填写活跃的连接
    void fillActiveChannel(int numEvents, ChannelList* channels);

    //真正调用epoll_ctl的函数
    void update(int operation, Channel* channel);

    using EventList = std::vector<struct epoll_event>;
    EventList events_; //用于存放epoll_wait返回的所有发生事件的文件描述符事件集

    int epollfd_;
#endif
};