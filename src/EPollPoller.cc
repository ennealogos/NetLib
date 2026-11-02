#include "EPollPoller.h"
#include "Channel.h"
#include "Logger.h"
#include "Timestamp.h"

#include <unistd.h>
#include <errno.h>
#include <cstring>


const int kNew = -1; //socket还未加入epoll
const int kAdded = 1; //已经加入，epoll_ctl只能MOD
const int kDeleted = 2; //已经删除

//构造与析构函数
EPollPoller::EPollPoller (EventLoop* loop)
: Poller(loop)
, events_(kInitEventListSize)
, epollfd_(::epoll_create1(EPOLL_CLOEXEC))
{}

EPollPoller::~EPollPoller() {
    ::close(epollfd_);
}

/*
typedef union epoll_data {
	void *ptr; // 在向 epoll 注册某个需要监听的 socket 时，我们会将其对应的 Channel 指针挂在到这个 ptr 上
	int fd;
	uint32_t u32;
	uint64_t u64;
} epoll_data_t;

struct epoll_event {
	uint32_t events;  // 这里存放着 epoll 监听到的事件
	epoll_data_t data; 
} __EPOLL_PACKED;
针对如何分发epoll_wait监听到的事件：
EPollPoller->poll()调用了epoll_wait()，该函数会将监听到的事件存入EPollPoller::events_中。
而events_中每个元素都是epoll_event类型，他们都是在向epoll注册要监听的socket时传入的，
也就是在update函数中构造的epoll_event类型的局部变量event，我们在变量的data部分存入的是Channel指针（而不是对应的socketfd）
在EPollPoller->poll()更新了EPollPoller->events_后，我们通过EPollPoller->fillActiveChannel()来将evnets_中的事件更新
到对应的Channel中，具体来说就是，从EPollPoller->evnets.data.ptr拿到对应Channel的指针，然后调用Channel->set_revent()来将
返回事件更新到Channel，并将这个Channel的指针加入传入的std::vector<Channel*> activeChannels中。
*/
Timestamp EPollPoller::poll(int timeoutMs, ChannelList* activeChannels) {
    //调试日志，遇到高并发场景可关闭
    LOG_DEBUG << "func=" << __FUNCTION__ << ", total fd=" << channels_.size();

    //监听
    int numEvents = ::epoll_wait(epollfd_, &*events_.begin(), static_cast<int>(events_.size()), timeoutMs);
    //记录错误
    int savedErrno = errno;
    //记录时间
    Timestamp timeNow(Timestamp::now()); //error！可能出错！

    if (numEvents > 0) {
        //调试信息
        LOG_DEBUG << numEvents << " Events happend!";

        //把返回的发生事件（events_中）更新到对应的Channel
        fillActiveChannel(numEvents, activeChannels);
        //判断EventLists是否需要扩容
        if (numEvents == static_cast<int>(events_.size())) {
            events_.resize(events_.size() * 2);
        }
    }
    else if (numEvents == 0) {
        LOG_DEBUG << __FUNCTION__ << " timeout!";
    }
    else {
        if (savedErrno != EINTR) { //EINTR代表被信号中断的系统调用，这类不属于错误
            errno = savedErrno;
            LOG_ERROR << "EPollPoller::poll() error!";
        }
    }
    return timeNow;
}

//填写活跃的连接
void EPollPoller::fillActiveChannel(int numEvents, ChannelList* activeChannels) {
    for (int i = 0; i < numEvents; ++i) {
        Channel* channel = static_cast<Channel*>(events_[i].data.ptr);
        //在Channel中设置revents_
        channel->set_revents(events_[i].events);
        activeChannels->push_back(channel);
    }
}

void EPollPoller::updateChannel(Channel* channel) {
    const int idx = channel->index();
    LOG_DEBUG << __FUNCTION__ << "=>" << "fd=" << channel->fd() << " events=" << channel->events() << " index=" << channel->index();
    if (idx == kNew || idx == kDeleted) { //channel 没在poller中注册
        if (idx == kNew) {
            int fd = channel->fd();
            channels_[fd] = channel; //注册到poller
        }
        else {}
        //更新epoll实例中的状态并设置标志位
        channel->setIndex(kAdded);
        update(EPOLL_CTL_ADD, channel);
    }
    else {
        //channel已经在poller中注册过了
        update(EPOLL_CTL_MOD, channel);
    }
}

void EPollPoller::update(int operation, Channel* channel) {
    //需要对epoll实例进行修改，向其中添加/修改要监听的socket及其感兴趣的事件
    //将感兴趣的事件从channel中解包
    epoll_event event;
    ::memset(&event, 0, sizeof(event));

    int fd = channel->fd();
    event.data.ptr = channel; //将ptr设置为指向该channel的指针
    event.events = channel->events(); // 存入感兴趣的事件
    // 内核在返回时，会将 epoll_event 拷贝回用户态，但是在拷贝之前会将这个 event.events 设置为实际发生的事件

    /*
    这里我们传入的是socket对应的Channel对象的地址，它虽然被保存在局部变量event中，
    但是，我们通过epoll_ctl函数向内核中epoll实例注册该socket时，
    传入的epoll_event对象会被内核的epoll拷贝并存储到对应的节点中，
    因此，当从epoll_wait的执行返回时，events_实际上保存着Channel指针
    */
    if ((::epoll_ctl(epollfd_, operation, fd, &event)) < 0) {
        //返回值为-1表示出错，errno会被设置
        //如果为EPOLL_CTL_DEL出错，连接可以继续
        if (operation == EPOLL_CTL_DEL) {
            LOG_ERROR << "epoll_ctl error!" << errno;
        }
        else { //ADD 或 MOD 出错
            LOG_FATAL << "epoll_ctl add/mod error!" << errno;
        }
    }
}

//我们要从映射表channels_中清除这个channel，再从epoll中清除它，并设置这个Channel的index为kNew
void EPollPoller::removeChannel(Channel* channel) {
    int fd = channel->fd();
    channels_.erase(fd);

    int idx = channel->index();
    if (idx == kAdded) { //如果已经注册到epoll中了
        update(EPOLL_CTL_DEL, channel);
    }
    channel->setIndex(kNew);
}