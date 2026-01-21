#include "EventLoopThread.h"
#include "EventLoop.h"

EventLoopThread::EventLoopThread(const ThreadInitCallback& cb, const std::string& name) 
: thread_(std::bind(&EventLoopThread::threadFunc, this), name)
, callback_(cb)
, mutex_()
, condition_()
, loop_(nullptr)
, exiting_(false)
{}

EventLoopThread::~EventLoopThread() {
    exiting_ = true;
    if (loop_ != nullptr) {
        //退出循环
        loop_->quit();
        //等待子线程结束
        thread_.join();
    }
}

//主线程调用，启动子线程并阻塞等待子线程loop创建完成
EventLoop* EventLoopThread::startLoop() {
    thread_.start();
    EventLoop* loop = nullptr;
    {
        //使用互斥锁保护loop_
        std::unique_lock<std::mutex> lock(mutex_);
        while (loop_ == nullptr) {
            condition_.wait(lock); //等待子线程EventLoop对象的地址记录到loop_中
        }
        loop = loop_;
    }
    return loop;
}

//子线程执行，创建loop对象，唤醒主线程，开始循环
void EventLoopThread::threadFunc() {
    //在子线程栈上创建EventLoop对象，使得EventLoop对象生命周期与线程绑定
    //从而实现one loop per thread
    EventLoop loop;
    if (callback_) {
        callback_(&loop);
    }
    {//将子线程EventLoop对象的地址记录到主线程指针loop_中
        std::unique_lock<std::mutex> lock(mutex_);
        loop_ = &loop; //记录loop地址到主线程
        condition_.notify_one(); //唤醒主线程
    }

    loop.loop(); //开启循环，直到quit()被调用

    //循环结束，清理指针
    std::lock_guard<std::mutex> guard(mutex_);
    loop_ = nullptr;
}