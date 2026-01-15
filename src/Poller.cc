#include "Poller.h"
#include "EventLoop.h"
#include "Channel.h"

//构造函数
Poller::Poller (EventLoop* loop)
: ownerLoop_(loop)
{}

bool Poller::hasChannel(Channel* channel) const {
    auto iter = channels_.find(channel->fd());

    return iter != channels_.end() && iter->second == channel;
}