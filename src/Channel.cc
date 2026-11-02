#include "Channel.h"
#include "EventLoop.h"
#include "Logger.h"

#define EPOLLIN  0x001
#define EPOLLPRI 0x002
#define EPOLLOUT 0x004
#define EPOLLHUP 0x010
#define EPOLLERR 0x008

//全局变量
const int Channel::kReadEvent = EPOLLIN | EPOLLPRI; //EPOLLPRI表示有带外数据到达，也要视为可读事件
const int Channel::kWriteEvent = EPOLLOUT;
const int Channel::kNoneEvent = 0;

//构造函数
Channel::Channel(EventLoop* loop, int fd)
: loop_(loop)
, tied_(false)
, fd_(fd)
, events_(0)
, revents_(0)
, index_(-1) 
{}

Channel::~Channel() {
}

void Channel::remove() {
    loop_->removeChannel(this);
}

//设置回调对象保护
void Channel::tie(const std::shared_ptr<void>& owner) {
    tie_ = owner;
    tied_ = true;
}

//事件处理函数
void Channel::handleEvent(Timestamp receiveTime) {
    //如果绑定了owner
    if (tied_) {
        // lock() 方法检查 weak_ptr 指向的对象是否还存在，如果存在返回 该对象的 shared_ptr
        // 通过尝试获取tie_指向的owner的shared_ptr，延长其声明周期，至少保证在回调执行期间owner不被析构
        std::shared_ptr<void> guard = tie_.lock();
        //如果成功获取就执行回调
        if (guard) {
            handleEventWithGuard(receiveTime);
        }
    }
    else { //没绑定，直接执行, 一般是Accepter
        handleEventWithGuard(receiveTime);
    }
}

void Channel::update() {
    loop_->updateChannel(this);
}

void Channel::handleEventWithGuard(const Timestamp& time) {
    //调试信息
    LOG_DEBUG << "channel handleEvent revents: " << revents_;

    //分发事件
    //1. 处理断开
    if ((revents_ & EPOLLHUP) && !(revents_ & EPOLLIN)) {
        if (closeCallback_) closeCallback_();
    }
    //2. 处理错误
    if (revents_ & EPOLLERR) {
        if (errorCallback_) errorCallback_();
    }
    //3. 处理可读事件
    if ( revents_ &(EPOLLIN | EPOLLPRI | EPOLLHUP)) {
        if (readCallback_) readCallback_(time);
    }
    //4. 处理可写事件
    if (revents_ & EPOLLOUT) {
        if (writeCallback_) writeCallback_();
    }
}