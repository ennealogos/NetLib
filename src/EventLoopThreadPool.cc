#include "EventLoopThreadPool.h"

#include <EventLoopThread.h>

EventLoopThreadPool::EventLoopThreadPool(EventLoop* baseLoop, const std::string& name) 
: baseLoop_(baseLoop)
, name_(name)
, started_(false)
, numThread_(0)
, next_(0)
{}

EventLoopThreadPool::~EventLoopThreadPool() {
    //loops_中的指针不需要delete，EventLoop对象在线程栈上跟随线程销毁而销毁
    //threads使用的是unique_ptr也无需delete
}

void EventLoopThreadPool::start(const ThreadInitCallbcak& cb) {
    started_ = true;

    // 创建目标数量的线程,启动线程，将EventLoopThread对象指针和EventLoop指针加入对应的管理容器
    for (int i = 0; i < numThread_; ++i) {
        char buf[name_.size()+32];
        snprintf(buf, sizeof(buf), "%s%d", name_.c_str(), i); //设定线程名
        //创建线程对象
        EventLoopThread* th = new EventLoopThread(cb, buf);
        //加入管理容器
        threads_.push_back(std::unique_ptr<EventLoopThread>(th));
        //启动线程，获取线程的EventLoop指针
        loops_.push_back(th->startLoop()); //startLoop()会阻塞并等待子线程创建完成EventLoop对象，再返回对应指针
    }
    //服务端只有一个线程，运行baseLoop
    if (numThread_ == 0 && cb) {
        cb(baseLoop_);
    }
}

//轮询每个线程
EventLoop* EventLoopThreadPool::getNextLoop() {
    EventLoop* loop = baseLoop_;

    if (!loops_.empty()) { //如果有子线程
        loop = loops_[next_];
        ++next_;
        //轮询一遍，从头开始
        if (static_cast<size_t>(next_) >= loops_.size()) {
            next_ = 0;
        }
    }
    return loop;
}

//如果没有子线程就返回主线程的EventLoop对象指针
std::vector<EventLoop*> EventLoopThreadPool::getAllLoop() {
    if (loops_.empty()) {
        return std::vector<EventLoop*>(1, baseLoop_);
    }
    else {
        return loops_;
    }
}



