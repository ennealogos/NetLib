#include "Poller.h"
#include "EpollPoller.h"

Poller* Poller::newDefaultPoller(EventLoop* loop) {
    if (::getenv("MUDUO_USE_POLL")) {
        //如果环境变量设置了MUDUO_USE_POLL，则使用poll，此处未实现
        return nullptr;
    }
    else {
        return new EPollPoller(loop);
    }
}