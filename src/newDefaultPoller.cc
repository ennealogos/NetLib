#include "Poller.h"
#include "EPollPoller.h"
#include "PollPoller.h"

// 默认使用 epoll 如果设置了 "MUDUO_USE_POLL" 使用 poll
Poller* Poller::newDefaultPoller(EventLoop* loop) {
    if (::getenv("MUDUO_USE_POLL")) {
        return new PollPoller(loop);
    }
    else {
        return new EPollPoller(loop);
    }
}