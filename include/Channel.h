#pragma once

#include "noncopyable.h"
#include "Timestamp.h"
#include <functional>
#include <memory>

// 前置声明
class EventLoop;

class Channel : noncopyable {
public:
    using ReadEventCallback = std::function<void(Timestamp)>; //读事件需要通过传入事件发生时间到callback来计算时延
    using EventCallback = std::function<void()>;

    //构造函数
    Channel(EventLoop* loop, int fd);
    ~Channel();
    void remove();

    //设置回调对象保护，取得自己所属 TcpConnection 对象的 weak_ptr
    void tie(const std::shared_ptr<void>&);

    //事件处理函数
    void handleEvent(Timestamp receiveTime);

    //设置回调函数
    void setReadCallback(ReadEventCallback cb) { readCallback_ = std::move(cb); }
    void setWriteCallback(EventCallback cb) { writeCallback_ = std::move(cb); }
    void setCloseCallback(EventCallback cb) { closeCallback_ = std::move(cb); }
    void setErrorCallback(EventCallback cb) { errorCallback_ = std::move(cb); }

    //状态控制（即：感兴趣的事件以及返回的事件）
    void enableReading () { events_ |= kReadEvent; update();} //按位或，其中有一方为1（kReadEvent）events_就为1 update()用于更新epoll实例中对socket地监听状态
    void disableReading () { events_ &= ~kReadEvent; update(); } //~表示按位取反，kReadEvent代表的感兴趣事件位变为0，按位与后就成了不感兴趣
    void enableWriting () { events_ |= kWriteEvent; update(); }
    void disableWriting () { events_ &= ~kWriteEvent; update(); }
    void disableAll () { events_ = kNoneEvent; update(); }

    //提供给poller获取channel状态的外部接口
    int fd() const { return fd_; }
    int events() const { return events_; }
    //设置返回事件
    void set_revents(int revents) { revents_ = revents; }

    //返回fd当前的事件状态
    bool isNoneEvents() { return events_ == kNoneEvent; } //感兴趣的事件是否为空
    bool isWriting() { return events_ & kWriteEvent; } //是否在监听写事件
    bool isReading() { return events_ & kReadEvent; } //是否在监听读事件

    // index_操作
    const int& index() { return index_; }
    void setIndex(int idx) { index_ = idx; }

private:
    //调用loop->updateChannel()，更新epoll实例中socket的感兴趣事件
    //调用链：update() => loop->updateChannel() => poller->updateChannel() => epoll_ctl()
    void update();

    void handleEventWithGuard(const Timestamp& time);

    //状态控制常量，通过位操作来设置events_和revents_
    static const int kReadEvent; // 通过与其进行按位或来设置相应的位，表示对该事件感兴趣，用取反表示不再感兴趣
    static const int kWriteEvent;
    static const int kNoneEvent;

    std::weak_ptr<void> tie_;
    bool tied_; //是否绑定过

    //需要封装socketfd ，在socket上感兴趣的事件，发生的事件（由poller设置），所属的EventLoop
    EventLoop* loop_; // 所属的 loop / 线程
    int fd_; // 对应的 socket
    int events_; // 感兴趣的时间，固定的位上表示不同的事件
    int revents_; // epoll/poll 监听到的事件
    //在通过poller设置感兴趣的事件时，我们需要判断这个事件是应该EPOLL_CTL_ADD还是EPOLL_CTL_MOD
    /*  我们通过index_的值来判断，
        如果为-1则表示我们还未将这个socket加入epoll中，需要ADD，并将值设为1，
        如果是1则代表epoll中已经有这个socket，只需要进行MOD
    */
    int index_; 
    //回调函数
    ReadEventCallback readCallback_;
    EventCallback writeCallback_;
    EventCallback closeCallback_;
    EventCallback errorCallback_;
};