#include "EventLoopThread.h"
#include "EventLoop.h"

// 构造时准备线程但不启动
EventLoopThread::EventLoopThread(const ThreadInitCallback& cb, const std::string& name) 
: thread_(std::bind(&EventLoopThread::threadFunc, this), name)
, callback_(cb)
, mutex_()
, condition_()
, loop_(nullptr)
, loopOwner_(nullptr)
, exiting_(false)
, joined_(false)
{}

EventLoopThread::~EventLoopThread() {
    quit();
}

void EventLoopThread::quit() {
    std::unique_lock<std::mutex> lock(mutex_);
    if (joined_) {
        return;
    }

    exiting_ = true;
    if (loop_ != nullptr) {
        loop_->quit();
    }
    lock.unlock();

    if (thread_.started()) {
        thread_.join();
    }
    joined_ = true;
}

//主线程调用，启动子线程并阻塞等待子线程loop创建完成
EventLoop* EventLoopThread::startLoop() {
    thread_.start(); // 启动子线程
    EventLoop* loop = nullptr; // 返回给主线程的子线程loop指针
    {
        //使用互斥锁保护loop_
        std::unique_lock<std::mutex> lock(mutex_);
        /*
        td::condition_variable::wait 接收 unique_lock&，它的标准语义是：
        原子地做两件事：释放锁（unlock）+ 把当前线程挂起；
        被 notify_one() 唤醒（或伪唤醒）后，先重新获取锁，然后 wait 才返回。
        */
        while (loop_ == nullptr) {
            condition_.wait(lock); //等待子线程EventLoop对象的地址记录到loop_中
        }
        loop = loop_;
    }
    return loop;
}

//子线程执行，创建loop对象，唤醒主线程，开始循环
void EventLoopThread::threadFunc() {
    // EventLoop 由 EventLoopThread 持有，线程退出后对象仍然存活，
    // 避免其他线程在 join 之后析构 Channel 时访问已销毁的 EventLoop。
    auto loop = std::make_unique<EventLoop>();
    if (callback_) {
        callback_(loop.get());
    }
    {//将子线程EventLoop对象的地址记录到loop_中
        std::unique_lock<std::mutex> lock(mutex_);
        loop_ = loop.get();
        loopOwner_ = std::move(loop);
        condition_.notify_one(); //唤醒主线程，子线程 EventLoop 对象的地址已经记录到了loop_ 中，主线程可以获取了
    }

    loop_->loop(); //开启循环，直到quit()被调用
}