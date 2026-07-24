#include "PollPoller.h"
#include "Channel.h"
#include "Logger.h"

#include <errno.h>
#include <cstring>

// 在非 Linux 平台上，定义与 epoll 兼容的事件常量
// 这些值只需要在 Poller 内部唯一，EPollPoller（仅 Linux）会使用真正的 epoll 宏
#ifndef EPOLLIN
#define EPOLLIN  0x001
#define EPOLLPRI 0x002
#define EPOLLOUT 0x004
#define EPOLLHUP 0x010
#define EPOLLERR 0x008
#endif

PollPoller::PollPoller(EventLoop* loop)
    : Poller(loop)
{
}

PollPoller::~PollPoller() = default;

Timestamp PollPoller::poll(int timeoutMs, ChannelList* activeChannels)
{
    int numEvents = ::poll(pollfds_.data(), static_cast<nfds_t>(pollfds_.size()), timeoutMs);
    int savedErrno = errno;
    Timestamp now(Timestamp::now());

    if (numEvents > 0) {
        LOG_DEBUG << numEvents << " events happened";
        fillActiveChannels(numEvents, activeChannels);
    }
    else if (numEvents == 0) {
        LOG_DEBUG << "PollPoller::poll() timeout";
    }
    else {
        if (savedErrno != EINTR) {
            errno = savedErrno;
            LOG_ERROR << "PollPoller::poll() error";
        }
    }
    return now;
}

void PollPoller::fillActiveChannels(int numEvents, ChannelList* activeChannels)
{
    for (auto& pfd : pollfds_) {
        if (pfd.revents > 0) {
            // 通过 fd 查找对应的 Channel
            auto it = channels_.find(pfd.fd);
            if (it != channels_.end()) {
                Channel* channel = it->second;
                channel->set_revents(fromPollRevents(pfd.revents));
                activeChannels->push_back(channel);
                if (--numEvents <= 0) break;
            }
        }
    }
}

void PollPoller::updateChannel(Channel* channel)
{
    const int idx = channel->index();
    int fd = channel->fd();

    if (idx < 0) {
        // 新 Channel：添加到 pollfds_
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = toPollEvents(channel->events());
        pfd.revents = 0;
        pollfds_.push_back(pfd);
        channel->set_index(static_cast<int>(pollfds_.size()) - 1);
    }
    else {
        // 已存在的 Channel：更新事件
        if (static_cast<size_t>(idx) < pollfds_.size()) {
            pollfds_[idx].events = toPollEvents(channel->events());
            pollfds_[idx].revents = 0;
        }
    }
}

void PollPoller::removeChannel(Channel* channel)
{
    int idx = channel->index();
    if (idx < 0 || static_cast<size_t>(idx) >= pollfds_.size()) return;

    int fd = channel->fd();
    // 用最后一个元素替换被删除的元素（O(1) 删除）
    if (static_cast<size_t>(idx) != pollfds_.size() - 1) {
        int lastFd = pollfds_.back().fd;
        pollfds_[idx] = pollfds_.back();
        // 更新被移动 Channel 的 index
        auto it = channels_.find(lastFd);
        if (it != channels_.end()) {
            it->second->set_index(idx);
        }
    }
    pollfds_.pop_back();
    channel->set_index(-1);
}

short PollPoller::toPollEvents(int channelEvents)
{
    short events = 0;
    if (channelEvents & EPOLLIN)  events |= POLLIN;
    if (channelEvents & EPOLLPRI) events |= POLLPRI;
    if (channelEvents & EPOLLOUT) events |= POLLOUT;
    return events;
}

int PollPoller::fromPollRevents(short revents)
{
    int channelRevents = 0;
    if (revents & POLLIN)  channelRevents |= EPOLLIN;
    if (revents & POLLPRI) channelRevents |= EPOLLPRI;
    if (revents & POLLOUT) channelRevents |= EPOLLOUT;
    if (revents & POLLHUP) channelRevents |= EPOLLHUP;
    if (revents & POLLERR) channelRevents |= EPOLLERR;
    return channelRevents;
}
