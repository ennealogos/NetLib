#include "Poller.h"
#include "EpollPoller.h"
#include "PollPoller.h"

Poller* Poller::newDefaultPoller(EventLoop* loop) {
#ifdef __linux__
    if (::getenv("MUDUO_USE_POLL")) {
        return new PollPoller(loop);
    }
    else {
        return new EPollPoller(loop);
    }
#else
    // macOS: 不支持 epoll，使用 poll
    return new PollPoller(loop);
#endif
}