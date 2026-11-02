#pragma once
#include "Poller.h"
#include <vector>
#include <poll.h>

class PollPoller : public Poller {
public:
    PollPoller(EventLoop* loop);
    ~PollPoller() override;

    Timestamp poll(int timeoutMs, ChannelList* activeChannels) override;
    void updateChannel(Channel* channel) override;
    void removeChannel(Channel* channel) override;

private:
    void fillActiveChannels(int numEvents, ChannelList* activeChannels);

    // 将 Channel 的事件标志转换为 poll 事件标志
    static short toPollEvents(int channelEvents);
    // 将 poll 返回的事件转换为 Channel 事件标志
    static int fromPollRevents(short revents);

    /*
    struct pollfd
    {
        int fd; // File descriptor to poll.  
        short int events;   // Types of events poller cares about.  
        short int revents;  // Types of events that actually occurred.  
    };
    */

    using PollFdList = std::vector<struct pollfd>;
    PollFdList pollfds_;
};
