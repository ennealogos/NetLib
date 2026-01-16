#include "EventLoop.h"
#include "Poller.h"
#include "Logger.h"
#include "Channel.h"
#include "Timestamp.h"
#include "CurrentThread.h"

#include <sys/eventfd.h>
#include <unistd.h>

int EventLoop::createEventfd() {
        int eventfd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if ( eventfd == -1) {
            LOG_FATAL << "create eventfd failed!";
        }
    return eventfd;
}

EventLoop::EventLoop()
: poller_(Poller::newDefaultPoller(this)) 
, eventfd_(createEventfd())
, wakeupChannel_(new Channel(this, eventfd_))
, quit_(false)
, looping_(false)
, tid_(CurrentThread::tid())
, timeoutMs_(10000000)
, callingPendingFunctors_(false){
    /*  如何从poll阻塞中唤醒：创建一个eventfd，封装在wakeupChannel_中，并注册到epoll
        当需要唤醒阻塞在poll的线程时，向这个eventfd中写入8字节的数据即可

        1. 该添加什么函数？为什么不需要writeCallback？其他进程如何写？
        答：因为当我们需要唤醒阻塞线程时，一般会主动往eventfd中写入，而write是等待缓冲区空时再写入
        因此这里应该设置一个从eventfd读取的函数，如果不进行读取，当其他线程为了通过eventfd唤醒EventLoop绑定
        的线程时向eventfd中写入了数据，loop函数每次循环都会从poll函数中返回。
        2. 为什么不能直接传入handleEventRead函数？
        答：因为回调函数的签名为： void Channel::setReadCallback(ReadEventCallback cb)
        其中，参数类型展开为：using ReadEventCallback = std::function<void(Timestamp)>
        因此传入的函数应该只有一个Timestamp类型的参数，但实际上，handleEventfdRead函数为成员函数，
        其签名在编译器视角为：void EventLoop::handleEventfdRead(EventLoop*, Timestamp)，有两个参数
    */
    wakeupChannel_->setReadCallback([this](Timestamp receiveTime){ this->handleEventfdRead(receiveTime); }); 
    poller_->updateChannel(wakeupChannel_.get());
    wakeupChannel_->enableReading();
}

//析构函数
//wakeupChannel不再关注事件发生，并从poller中移除
EventLoop::~EventLoop() {
    wakeupChannel_->disableAll();
    wakeupChannel_->remove();
    ::close(eventfd_);
}

void EventLoop::handleEventfdRead(Timestamp receiveTime) {
    uint64_t buf = 1;
    ssize_t num = ::read(eventfd_, &buf, sizeof(buf));
    if ( num != sizeof(buf)) {
        LOG_ERROR << __FUNCTION__ << " read " << num << " bytes instead of 8.";
    }
}

void EventLoop::loop() {
    looping_ = true;
    quit_ = false;
    
    LOG_DEBUG << __FUNCTION__ << " started!";

    while(!quit_) {
        // 每一轮开始，清空活跃列表
        activeChannels_.clear();
        // 1. poll()监听channel事件,拿到发生事件的channel
        Timestamp receiveTime =  poller_->poll(timeoutMs_, &activeChannels_);
        // 3. 处理发生的事件
        // 这里传入的receiveTime应该是调用handleEvent的时间还是poll返回的从epoll_wait中返回时记录的时间？
        // 答：应该传入从poll返回的在调用epoll_wait时返回并记录的时间
        for (auto channel : activeChannels_) {
            channel->handleEvent(receiveTime);
        }
        // dopendingFunctors要做什么？
        doPendingFunctors();
    }
    looping_ = false;
    LOG_DEBUG << __FUNCTION__ << " ended!";
}

//退出循环
void EventLoop::quit() {
    quit_ = true;
    if (!isInLoopThread()) {
        wakeUp();
    }
}

//当前是否在EventLoop绑定的线程中执行
bool EventLoop::isInLoopThread() const {
    return CurrentThread::tid() == tid_;
}

//唤醒正在睡眠的EventrLoop绑定的线程
//通过向eventfd中写入固定数据来实现（eventfd被EventLoop中的poller监听中，发生事件会从poll()中返回）
void EventLoop::wakeUp() {
    //此时EventLoop绑定的线程应该正被阻塞
    //如何唤醒它？主动向eventfd中写入数据
    uint64_t buf = 1;
    ssize_t num = ::write(eventfd_, &buf, sizeof(buf));
    if (num != sizeof(buf)) {
        LOG_ERROR << __FUNCTION__ << " write" << num << " bytes instead of 8.";
    }
}

//执行回调
void EventLoop::runInLoop(Functor cb) {
    //调用的线程是绑定的线程
    if (isInLoopThread()) {
        cb();
    }
    else {
        //将回调函数放入待执行队列中
        queueInLoop(std::move(cb));
    }
}

//不在绑定的线程
//将回调函数放入待执行队列
void EventLoop::queueInLoop(Functor cb) {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        pendingFunctors_.emplace_back(std::move(cb));
    }//lock析构

    //如果不在绑定的线程上，且有需要执行的回调函数，唤醒它
    if (!isInLoopThread() || callingPendingFunctors_) {
        wakeUp();
    }
}

//
void EventLoop::doPendingFunctors() {
    callingPendingFunctors_ = true; //这里是为什么？
    std::vector<Functor> functors;
    {//为何要新开一个作用域？
        //加锁 又是为何？答：为了让释放锁
        std::unique_lock<std::mutex> lock(mutex_);
        functors.swap(pendingFunctors_);
    }//lock在此处析构，锁可被他人竞争,否则其他线程会在执行cb期间一直被阻塞

    //执行functor 这里难道切换线程了吗？怎么实现的分发任务？
    for (auto functor : functors) {
        functor();
    }
    callingPendingFunctors_ = false;
}

//更新Channel
//调用链：
//Channel->enableReading() => Channel->update() => EventLoop->updateChannel()
//=> Poller->updateChannel() -> ::epoll_ctl()
//目标是通过Poller中的updateChannel调用::epoll_ctl来更新Channel对应的socketfd的监听状态
//但Channel无法直接找到Poller，只持有EventLoop的指针，故通过EventLoop找到Poller
void EventLoop::updateChannel(Channel* channel) {
    poller_->updateChannel(channel);
}

//将Channel从epoll的监听集中移除
void EventLoop::removeChannel(Channel* channel) {
    poller_->removeChannel(channel);
}